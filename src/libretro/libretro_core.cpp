#include "libretro.h"

// Set by src/core_version.mk from the release tag; next release
// version when a
// build bypasses the Makefiles or has no release version.
#ifndef LOTUS_CORE_VERSION
#define LOTUS_CORE_VERSION "0.3.0"
#endif

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <chrono>
#include <optional>
#include <deque>
#include <exception>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

#include "game_boy_system.hpp"
#include "callback_exception_boundary.hpp"
#include "netpacket_protocol.hpp"
#include "party_block.hpp"

namespace {

// Frame-based peer-byte timeout: deterministic in headless runs and
// independent of frontend pacing. 300 frames is about five seconds at
// the DMG frame rate, matching the previous wall-clock timeout. A
// wall-clock floor also applies before idle completion (below), so a
// fast-forwarding frontend cannot outrun a peer byte that is still
// in flight over a high-latency link.
#ifdef LOTUSGB_LIBRETRO_TEST_TIMEOUT_MS
// Keep the test frame budget small: sanitizer builds run each frame
// slowly, and the timeout test sleeps between frames, so a large
// budget can exceed its wall-clock deadline before timing out.
constexpr uint64_t kNetpacketByteTimeoutFrames = 60;
constexpr auto kNetpacketIdleWallFloor =
    std::chrono::milliseconds(LOTUSGB_LIBRETRO_TEST_TIMEOUT_MS);
#else
constexpr uint64_t kNetpacketByteTimeoutFrames = 300;
constexpr auto kNetpacketIdleWallFloor = std::chrono::seconds(1);
#endif

using LOTUSGB::GameBoySystem;
using LOTUSGB::JoypadButton;

constexpr unsigned VIDEO_WIDTH = LOTUSGB::DmgPpu::FRAME_WIDTH;
constexpr unsigned VIDEO_HEIGHT = LOTUSGB::DmgPpu::FRAME_HEIGHT;
constexpr size_t VIDEO_PIXEL_COUNT = VIDEO_WIDTH * VIDEO_HEIGHT;
constexpr double DMG_FRAME_RATE = 4194304.0 / GameBoySystem::DMG_FRAME_T_CYCLES;

retro_environment_t environmentCallback = nullptr;
retro_log_printf_t logCallback = nullptr;
retro_sensor_interface sensorInterface{};
bool sensorInterfaceAvailable = false;
void logMessage(retro_log_level level, const char *message);
retro_rumble_interface rumbleInterface{};
bool rumbleInterfaceAvailable = false;
bool frontendRumbleState = false;
bool rumbleUnsupportedReported = false;
bool cartridgeSensorEnabled = false;
bool loadedCartridgeHasMbc7 = false;
bool invalidSensorValueReported = false;
bool frameProblemReported = false;
bool emulationFaulted = false;
bool initializationFaulted = false;
LOTUSGB::HardwareModel loadedHardwareModel = LOTUSGB::HardwareModel::Dmg;
const retro_variable CORE_VARIABLES[] = {
    {"lotusgb_model", "Hardware model (reload content); auto|dmg|cgb"},
    {"lotusgb_netpacket_trace", "Netpacket byte trace (reload content); off|on"},
    {"lotusgb_party_block", "Pokémon party-phase block acceleration (reload content); on|off"},
    {nullptr, nullptr}
};
LOTUSGB::HardwareModel selectHardwareModel(const std::vector<uint8_t> &rom) {
    retro_variable option{"lotusgb_model", nullptr};
    // Frontends without core-variable support keep the header-based default.
    if (environmentCallback && environmentCallback(RETRO_ENVIRONMENT_GET_VARIABLE, &option) && option.value) {
        if (std::strcmp(option.value, "dmg") == 0) return LOTUSGB::HardwareModel::Dmg;
        if (std::strcmp(option.value, "cgb") == 0) return LOTUSGB::HardwareModel::CgbE;
        if (std::strcmp(option.value, "auto") != 0) throw std::runtime_error("Invalid lotusgb_model core option");
    }
    return (rom[0x143] & 0x80) ? LOTUSGB::HardwareModel::CgbE : LOTUSGB::HardwareModel::Dmg;
}

bool selectNetpacketDebugTrace() {
    retro_variable option{"lotusgb_netpacket_trace", nullptr};
    if (!environmentCallback ||
        !environmentCallback(RETRO_ENVIRONMENT_GET_VARIABLE, &option) ||
        !option.value)
        return false;
    if (std::strcmp(option.value, "on") == 0)
        return true;
    if (std::strcmp(option.value, "off") == 0)
        return false;
    logMessage(RETRO_LOG_WARN,
               "Invalid Netpacket byte trace option; using off");
    return false;
}

enum class PartyBlockMode { On, Off };

PartyBlockMode selectPartyBlockMode() {
    retro_variable option{"lotusgb_party_block", nullptr};
    if (!environmentCallback ||
        !environmentCallback(RETRO_ENVIRONMENT_GET_VARIABLE, &option) ||
        !option.value)
        return PartyBlockMode::On;
    if (std::strcmp(option.value, "off") == 0)
        return PartyBlockMode::Off;
    if (std::strcmp(option.value, "on") != 0)
        logMessage(RETRO_LOG_WARN,
                   "Invalid party block option; using on");
    return PartyBlockMode::On;
}

// Passive detection logging is a debug facility, not a player option.
bool partyObserveDebugEnabled() {
    const char *value = std::getenv("LOTUSGB_PARTY_OBSERVE");
    return value && std::strcmp(value, "1") == 0;
}

void logMessage(retro_log_level level, const char *message) {
    if (logCallback)
        logCallback(level, "[LotusGB] %s\n", message);
    else
        std::fprintf(stderr, "[LotusGB] %s\n", message);
}

void setFrontendRumble(bool active) {
    if (frontendRumbleState == active)
        return;
    if (!rumbleInterfaceAvailable || !rumbleInterface.set_rumble_state) {
        frontendRumbleState = active;
        if (active && !rumbleUnsupportedReported) {
            logMessage(RETRO_LOG_INFO,
                       "Frontend rumble is unavailable; cartridge motor output is ignored");
            rumbleUnsupportedReported = true;
        }
        return;
    }
    try {
        if (!rumbleInterface.set_rumble_state(
                0, RETRO_RUMBLE_STRONG, active ? 0xFFFF : 0)) {
            rumbleInterfaceAvailable = false;
            frontendRumbleState = active;
            if (!rumbleUnsupportedReported) {
                logMessage(RETRO_LOG_INFO,
                           "Frontend declined rumble; cartridge motor output is ignored");
                rumbleUnsupportedReported = true;
            }
            return;
        }
        frontendRumbleState = active;
    } catch (const std::exception &error) {
        rumbleInterfaceAvailable = false;
        frontendRumbleState = active;
        char message[256];
        std::snprintf(message, sizeof(message),
                      "Frontend rumble callback failed: %s", error.what());
        logMessage(RETRO_LOG_ERROR, message);
    } catch (...) {
        rumbleInterfaceAvailable = false;
        frontendRumbleState = active;
        logMessage(RETRO_LOG_ERROR,
                   "Frontend rumble callback failed with an unknown error");
    }
}

void bindCartridgeRumble(GameBoySystem &system) {
    system.setCartridgeRumbleCallback(
        [](bool active) { setFrontendRumble(active); });
}

std::vector<uint8_t> loadOptionalBootRom(LOTUSGB::HardwareModel model) {
    if (!environmentCallback)
        return {};

    const char *systemDirectory = nullptr;
    if (!environmentCallback(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY,
                             &systemDirectory) ||
        !systemDirectory || systemDirectory[0] == '\0') {
        logMessage(RETRO_LOG_INFO,
                   "No RetroArch system directory; using fast post-boot startup");
        return {};
    }

    const bool cgb = model == LOTUSGB::HardwareModel::CgbE;
    const std::string label = cgb ? "CGB" : "DMG";
    const size_t expectedSize = cgb ? 0x900 : 0x100;
    const std::filesystem::path directory(systemDirectory);
    const char *const candidates[] = {cgb ? "cgb_boot.bin" : "dmg_boot.bin",
                                      cgb ? "gbc_bios.bin" : "gb_bios.bin"};
    for (const char *filename : candidates) {
        const auto path = directory / filename;
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            std::error_code error;
            const bool exists = std::filesystem::exists(path, error);
            if (error)
                throw std::runtime_error("Could not inspect " + label + " boot ROM path: " +
                                         path.string() + ": " + error.message());
            if (exists)
                throw std::runtime_error("Could not read " + label + " boot ROM: " +
                                         path.string());
            continue;
        }

        std::vector<uint8_t> bootRom(std::istreambuf_iterator<char>(file), {});
        if (file.bad())
            throw std::runtime_error("Error while reading " + label + " boot ROM: " +
                                     path.string());
        if (bootRom.size() != expectedSize)
            throw std::runtime_error(label + " boot ROM must be exactly " +
                                     std::to_string(expectedSize) + " bytes: " +
                                     path.string());

        const std::string message = "Using " + label + " boot ROM: " + path.string();
        logMessage(RETRO_LOG_INFO, message.c_str());
        return bootRom;
    }

    const std::string missing = "No " + label + " boot ROM found in the system directory; using fast post-boot startup";
    logMessage(RETRO_LOG_INFO, missing.c_str());
    return {};
}

retro_video_refresh_t videoRefreshCallback = nullptr;
retro_audio_sample_t audioSampleCallback = nullptr;
retro_audio_sample_batch_t audioSampleBatchCallback = nullptr;
retro_input_poll_t inputPollCallback = nullptr;
retro_input_state_t inputStateCallback = nullptr;

std::vector<uint8_t> loadedRom;
std::vector<uint8_t> loadedBootRom;
std::unique_ptr<GameBoySystem> emulatorSystem;

void publishWorkRamMap() {
    if (!environmentCallback)
        return;
    // Libretro descriptors are static address-to-pointer entries, so the
    // CGB banked window (0xD000) is republished whenever SVBK changes the
    // visible bank. DMG work RAM is one flat 8 KiB descriptor.
    std::array<retro_memory_descriptor, 2> descriptors{};
    unsigned count = 0;
    if (emulatorSystem) {
        auto &fixed = descriptors[count++];
        fixed.flags = RETRO_MEMDESC_SYSTEM_RAM;
        fixed.ptr = emulatorSystem->getFixedWorkRamData();
        fixed.start = 0xC000;
        fixed.len = emulatorSystem->getFixedWorkRamSize();
        if (uint8_t *banked = emulatorSystem->getBankedWorkRamData()) {
            auto &window = descriptors[count++];
            window.flags = RETRO_MEMDESC_SYSTEM_RAM;
            window.ptr = banked;
            window.start = 0xD000;
            window.len = 0x1000;
        }
    }
    retro_memory_map map{descriptors.data(), count};
    environmentCallback(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
}

void bindWorkRamMapRepublish(GameBoySystem &system) {
    system.setBankedWorkRamChangedCallback([] { publishWorkRamMap(); });
}
std::unique_ptr<GameBoySystem> linkPeer;
std::vector<uint8_t> peerRom;
std::vector<uint8_t> peerBootRom;
std::array<uint64_t, 2> linkTime{};
uint64_t linkFrameEnd = 0;

retro_netpacket_send_t netpacketSend = nullptr;
retro_netpacket_poll_receive_t netpacketPollReceive = nullptr;
uint16_t netpacketLocalId = 0;
uint16_t netpacketPeerId = 0;
bool netpacketStarted = false;
bool netpacketConnected = false;
bool netpacketHost = false;
bool netpacketFailed = false;
bool netpacketDebugTraceEnabled = false;
uint32_t netpacketSequence = 0;
uint32_t netpacketLocalTransferSequence = 0;
uint8_t netpacketLocalOutgoingByte = 0xFF;
struct ExternalClockOffer {
    uint64_t cycle;
    uint8_t value;
};
std::optional<ExternalClockOffer> netpacketExternalOffer;
// Elapsed T-cycles when the guest last armed external clock. Pairing a
// queued peer request is paced from this point (see
// pairAvailableNetworkByte), never done inside the arm itself.
std::optional<uint64_t> netpacketExternalArmCycle;
std::optional<uint8_t> netpacketLocalTransferOffer;
bool netpacketLocalTransferActive = false;
bool netpacketLocalInternalClock = false;
bool netpacketLocalFastClock = false;
uint32_t netpacketLocalReplyTo = 0;
// Local request sequences completed as idle probes. A peer reply to
// one of these may already be in flight when ProbeWithdraw is sent;
// it must not complete a later transfer.
std::vector<uint32_t> netpacketWithdrawnSequences;
bool netpacketLocalByteSent = false;
bool netpacketPeerByteTimedOut = false;
std::chrono::steady_clock::time_point netpacketTransferStarted{};
uint64_t netpacketFrameCount = 0;
uint64_t netpacketTransferStartedFrame = 0;
struct PeerSerialByte {
    uint32_t sequence = 0;
    uint8_t value = 0xFF;
    bool internalClock = false;
    std::optional<uint8_t> externalOffer;
    uint16_t offer = 0;
    uint32_t replyTo = 0;
};
std::deque<PeerSerialByte> netpacketPeerByteQueue;
uint32_t netpacketLastReceivedPeerSequence = 0;
bool netpacketHasReceivedPeerSequence = false;
struct NetpacketDiagnostics {
    uint64_t bytesSent = 0;
    uint64_t peerBytesReceived = 0;
    uint64_t bytesPaired = 0;
    uint64_t sequenceErrors = 0;
    uint64_t duplicatePeerBytes = 0;
    uint64_t totalWaitUs = 0;
    uint64_t maxWaitUs = 0;
    uint32_t pendingSequence = 0;
    std::chrono::steady_clock::time_point sessionStarted{};
    std::chrono::steady_clock::time_point lastSlowRunLog{};
};
NetpacketDiagnostics netpacketDiagnostics;

// Party-phase block acceleration state (see party_block.hpp). The
// detector observes both directions passively; clone generation and
// outgoing suppression only run for gated cartridges in On mode.
PartyBlockMode partyBlockMode = PartyBlockMode::On;
bool partyBlockCartridgeGate = false;
// 0 = no party pattern group, 1 = Gen 1, 2 = Gen 2.
int partyGeneration = 0;
bool partyBlockFailed = false;
LOTUSGB::PartyBlock::Gen2Detector partyDetector;
LOTUSGB::PartyBlock::Gen1Detector partyGen1Detector;

bool partyDetectorConfirmed() {
    return partyGeneration == 1 ? partyGen1Detector.confirmed()
                                : partyDetector.confirmed();
}
bool partyClonePending = false;
struct PartyClone {
    std::unique_ptr<GameBoySystem> system;
    std::vector<uint8_t> collected;
    std::vector<uint8_t> stream;
    bool externalPending = false;
    bool externalRole = false;
    uint8_t externalValue = 0;
    uint64_t externalArmCycle = 0;
    bool internalByteRecorded = false;
    // Clone incoming feed: a synthetic preamble byte first, then the
    // clone's own outgoing stream delayed by one byte. Pure mirror
    // loopback deadlocks the game's ignoring-until-preamble loop when
    // the segment buffer does not start with the preamble byte: the
    // sender repeats its first byte until the peer preamble arrives.
    uint8_t currentOutgoing = 0;
    uint8_t currentIncoming = 0xFD;
    bool preambleSeen = false;
    size_t receivedPreamble = 0;
    size_t receivedOther = 0;
    size_t noDataOffers = 0;
    std::optional<uint8_t> previousOutgoing;
    bool ready = false;
    bool battle = false;
    int generation = 2;
    uint64_t cyclesStepped = 0;
};
std::unique_ptr<PartyClone> partyClone;
bool partyPhaseActive = false;
uint32_t partyPhaseId = 0;
uint32_t partyBlockStartSequence = 0;
size_t partyAuditOffset = 0;
size_t partyRemaining = 0;
uint16_t partyOffer = 0;
LOTUSGB::PartyBlock::PairedWindow partyWindow;
uint32_t netpacketExpectedPeerSequence = 1;
bool peerBlockActive = false;
uint32_t peerBlockEndSequence = 0;
uint32_t peerBlockPhaseId = 0;
// Both-on negotiation: acceleration only runs when both peers have
// the option on. Each side announces its option state in a hello
// packet at session start; until the peer hello arrives (or if it
// says off) no clone is generated and nothing is suppressed.
bool partyHelloSent = false;
bool partyPeerHelloReceived = false;
bool partyPeerEnabled = false;
// partyHelloSent only records an attempt: the first hello can
// be lost before the peer is ready (a client sends from start(), when
// the host may not have run its connected callback yet, and the host
// drops packets from a client id it has not registered), so the hello
// is resent periodically until the peer hello arrives, and every
// received hello is answered with an ack hello. Sequence 0 is a hello,
// sequence 1 is its ack; acks are never answered, so this cannot loop.
std::chrono::steady_clock::time_point partyHelloLastSentAt{};
// Long enough that a hello still in flight over a high-latency relay
// is not resent needlessly, short enough to recover a lost one before
// the players reach the trade menu. Wall clock, not poll count: poll
// cadence is the frontend's business.
constexpr auto kPartyHelloResendInterval = std::chrono::seconds(2);

uint64_t netpacketSessionElapsedUs() {
    if (netpacketDiagnostics.sessionStarted.time_since_epoch().count() == 0)
        return 0;
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() -
            netpacketDiagnostics.sessionStarted).count());
}


enum class LinkPacketType : uint8_t {
    ClockRequest = 4,
    ClockReply = 5,
    PartyHello = 9,
    // Sender completed a pre-exchange probe with idle-line bits and
    // withdraws its queued clock request (sequence = withdrawn byte).
    ProbeWithdraw = 10
};

struct LinkBytePacket {
    LinkPacketType type;
    uint32_t sequence;
    uint8_t value;
    std::optional<uint8_t> externalOffer;
    uint16_t offer = 0;
    // ClockReply only: sequence of the peer clock request this reply
    // answers, so a delayed reply to a withdrawn probe can be told
    // apart from a reply to the current transfer.
    uint32_t replyTo = 0;
};

std::array<uint8_t, 19> encodeLinkPacket(const LinkBytePacket &packet) {
    return {'L', 'G', 'B', 'L', static_cast<uint8_t>(packet.type),
            0,
            static_cast<uint8_t>(packet.sequence >> 24),
            static_cast<uint8_t>(packet.sequence >> 16),
            static_cast<uint8_t>(packet.sequence >> 8),
            static_cast<uint8_t>(packet.sequence), packet.value,
            static_cast<uint8_t>(packet.externalOffer.has_value()),
            packet.externalOffer.value_or(0), static_cast<uint8_t>(packet.offer >> 8),
            static_cast<uint8_t>(packet.offer),
            static_cast<uint8_t>(packet.replyTo >> 24),
            static_cast<uint8_t>(packet.replyTo >> 16),
            static_cast<uint8_t>(packet.replyTo >> 8),
            static_cast<uint8_t>(packet.replyTo)};
}

std::optional<LinkBytePacket> decodeLinkPacket(const void *data, size_t size) {
    if (!data || size != 19)
        return std::nullopt;
    const auto *bytes = static_cast<const uint8_t *>(data);
    if (bytes[0] != 'L' || bytes[1] != 'G' || bytes[2] != 'B' ||
        bytes[3] != 'L' || bytes[5] != 0 || bytes[11] > 1 ||
        (!bytes[11] && bytes[12] != 0))
        return std::nullopt;
    const auto type = static_cast<LinkPacketType>(bytes[4]);
    if (type != LinkPacketType::ClockRequest &&
        type != LinkPacketType::ClockReply &&
        type != LinkPacketType::PartyHello &&
        type != LinkPacketType::ProbeWithdraw)
        return std::nullopt;
    if (type == LinkPacketType::ClockReply && bytes[11])
        return std::nullopt;
    const uint32_t sequence = (static_cast<uint32_t>(bytes[6]) << 24) |
                              (static_cast<uint32_t>(bytes[7]) << 16) |
                              (static_cast<uint32_t>(bytes[8]) << 8) | bytes[9];
    const uint32_t replyTo = (static_cast<uint32_t>(bytes[15]) << 24) |
                             (static_cast<uint32_t>(bytes[16]) << 16) |
                             (static_cast<uint32_t>(bytes[17]) << 8) | bytes[18];
    if (type != LinkPacketType::ClockReply && replyTo != 0)
        return std::nullopt;
    return LinkBytePacket{type, sequence, bytes[10],
                          bytes[11] ? std::optional<uint8_t>{bytes[12]} : std::nullopt,
                          static_cast<uint16_t>((bytes[13] << 8) | bytes[14]),
                          replyTo};
}

void sendLinkPacket(const LinkBytePacket &packet) {
    if (!netpacketSend)
        throw std::runtime_error("RetroArch Netpacket is not active");
    const auto bytes = encodeLinkPacket(packet);
    netpacketSend(RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT,
                  bytes.data(), bytes.size(), RETRO_NETPACKET_BROADCAST);
}

void finishLocalNetworkTransfer();

bool partyAccelerationEnabled() {
    return partyBlockMode == PartyBlockMode::On &&
           partyPeerHelloReceived && partyPeerEnabled;
}

void sendPartyHello(bool ack) {
    partyHelloSent = true;
    partyHelloLastSentAt = std::chrono::steady_clock::now();
    sendLinkPacket({LinkPacketType::PartyHello, ack ? 1u : 0u,
                    static_cast<uint8_t>(
                        partyBlockMode == PartyBlockMode::On &&
                        partyBlockCartridgeGate ? 1 : 0),
                    std::nullopt});
}

void maybeSendPartyHello() {
    if (partyHelloSent || !netpacketSend || !netpacketConnected)
        return;
    sendPartyHello(false);
}

void resetPartyBlockPhase() {
    partyDetector.reset();
    partyGen1Detector.reset();
    partyClonePending = false;
    partyClone.reset();
    partyPhaseActive = false;
    partyWindow = {};
    partyOffer = 0;
    partyRemaining = 0;
    partyAuditOffset = 0;
}

void failPartyBlock(const char *reason) {
    // Before suppression starts, failure simply disables acceleration
    // and the byte stream continues. After suppression, the peer is
    // waiting for a block that will never arrive: treat it as a pulled
    // link cable and let the game see the disconnect.
    char message[256];
    std::snprintf(message, sizeof(message),
                  "Party block acceleration failed: %s", reason);
    logMessage(RETRO_LOG_WARN, message);
    partyBlockFailed = true;
    const bool wasSuppressing = partyPhaseActive;
    resetPartyBlockPhase();
    if (wasSuppressing) {
        peerBlockActive = false;
        netpacketPeerByteQueue.clear();
        netpacketFailed = true;
        if (netpacketLocalTransferActive && emulatorSystem &&
            emulatorSystem->getSerialBitsTransferred() == 0)
            emulatorSystem->completeSerialNetworkByte(0xFF);
        finishLocalNetworkTransfer();
    }
}

void sendPartyBlock() {
    LOTUSGB::PartyBlock::BlockPacket block;
    block.phaseId = partyPhaseId;
    block.startSequence = partyBlockStartSequence;
    const auto first = partyClone->stream.begin() + partyAuditOffset;
    block.payload.assign(first, first + partyRemaining);
    const auto bytes = LOTUSGB::PartyBlock::encodeBlockPacket(block);
    netpacketSend(RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT,
                  bytes.data(), bytes.size(), RETRO_NETPACKET_BROADCAST);

    char message[192];
    std::snprintf(message, sizeof(message),
                  "Party block sent: phase=%u start_sequence=%u bytes=%zu",
                  partyPhaseId, partyBlockStartSequence,
                  block.payload.size());
    logMessage(RETRO_LOG_INFO, message);
}

void createPartyClone() {
    partyClonePending = false;
    if (!emulatorSystem || partyClone || partyBlockFailed)
        return;
    try {
        auto clone = std::make_unique<PartyClone>();
        clone->system = emulatorSystem->createSnapshotClone();
        PartyClone *raw = clone.get();
        if (partyGeneration == 1) {
            // The Gen 1 snapshot follows the first paired preamble.
            // Preserve the observed local prefix for canonicalization.
            raw->collected = partyWindow.prefix;
            raw->preambleSeen = true;
            raw->previousOutgoing = LOTUSGB::PartyBlock::kPreambleByte;
        }
        // Mirror loopback: the clone receives its own outgoing byte.
        // Its received buffers therefore hold its own party data, which
        // passes the game's own validation, while the outgoing stream
        // is exactly what the main machine will produce. Clone audio,
        // video, rumble and save writes are discarded with the clone.
        raw->system->setSerialClockCallback([raw](bool) {
            const unsigned bits = raw->system->getSerialBitsTransferred();
            if (bits == 0 && !raw->internalByteRecorded) {
                raw->currentOutgoing = raw->system->getSerialData();
                if (raw->currentOutgoing == 0xFE)
                    ++raw->noDataOffers;
                if (raw->currentOutgoing != 0xFE)
                    raw->collected.push_back(raw->currentOutgoing);
                raw->internalByteRecorded = true;
                if (raw->currentOutgoing ==
                    LOTUSGB::PartyBlock::kPreambleByte)
                    raw->preambleSeen = true;
                // Before the bulk phase, pure-mirror the outgoing
                // byte: sync actions (0x75/0x76) satisfy the clone's
                // wait-for-peer-action loop, and the 0xFE no-data
                // default is tolerated by the game exactly as a real
                // peer's would be. Feeding preamble bytes here poisons
                // the action check (wrong high nybble) and the clone
                // never leaves the sync phase. Once the clone itself
                // sends the preamble, delayed-mirror its stream.
                raw->currentIncoming =
                    raw->preambleSeen
                        ? raw->previousOutgoing.value_or(
                              LOTUSGB::PartyBlock::kPreambleByte)
                        : raw->currentOutgoing;
            }
            const bool incomingBit =
                bits < 8 && (raw->currentIncoming & (0x80 >> bits)) != 0;
            if (bits == 7) {
                raw->internalByteRecorded = false;
                raw->previousOutgoing = raw->currentOutgoing;
                const uint8_t received = static_cast<uint8_t>(
                    (raw->system->getSerialData() << 1) |
                    (incomingBit ? 1 : 0));
                if (received == LOTUSGB::PartyBlock::kPreambleByte)
                    ++raw->receivedPreamble;
                else
                    ++raw->receivedOther;
            }
            return std::optional<bool>(incomingBit);
        });
        // Link clock ownership is negotiated by the games independently
        // of the frontend host ID. Use the last sync transfer.
        raw->externalRole = !netpacketLocalInternalClock;
        raw->system->setSerialExternalArmCallback([raw] {
            // The internal-clock side also arms external briefly during
            // role arbitration and offers the no-data sentinel; those
            // offers must not be completed or collected.
            if (!raw->externalRole)
                return;
            raw->externalValue = raw->system->getSerialData();
            raw->externalPending = true;
            raw->externalArmCycle = raw->cyclesStepped;
        });
        for (const auto button :
             {JoypadButton::Up, JoypadButton::Down, JoypadButton::Left,
              JoypadButton::Right, JoypadButton::A, JoypadButton::B,
              JoypadButton::Select, JoypadButton::Start})
            raw->system->setButtonState(button, false);
        if (raw->externalRole &&
            (raw->system->getSerialControl() & 0x81) == 0x80) {
            raw->externalValue = raw->system->getSerialData();
            raw->externalPending = true;
        }
        clone->battle = partyDetector.mode() ==
                        LOTUSGB::PartyBlock::Gen2Detector::Mode::Battle;
        clone->generation = partyGeneration;
        partyClone = std::move(clone);
        logMessage(RETRO_LOG_INFO, "Party clone created from local state");
    } catch (const std::exception &error) {
        failPartyBlock(error.what());
    } catch (...) {
        failPartyBlock("unknown clone creation error");
    }
}

void stepPartyClone() {
    if (!partyClone || partyClone->ready)
        return;
    PartyClone *clone = partyClone.get();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(8);
    try {
        while (std::chrono::steady_clock::now() < deadline) {
            for (unsigned i = 0; i < 4096; ++i) {
                const auto step = clone->system->stepOneCycle();
                clone->cyclesStepped +=
                    clone->system->baseClocksPerMCycle();
                if (!step.success) {
                    failPartyBlock("clone CPU failed");
                    return;
                }
                if (clone->externalPending &&
                    (clone->system->getSerialControl() & 0x81) != 0x80) {
                    // The game armed external clock briefly and then
                    // switched to internal clock (role arbitration);
                    // the internal callback owns this transfer.
                    clone->externalPending = false;
                }
                // Pace external completions like a real internal-clock
                // peer (one byte per 4096 T-cycles at 8192 Hz).
                // Completing the instant the game arms external clock
                // chains serial interrupts back to back: the ISR
                // re-arms with the 0xFE no-data default before the
                // main loop can queue the next data byte, so the
                // clone offers 0xFE forever and never progresses.
                if (clone->externalPending &&
                    clone->cyclesStepped - clone->externalArmCycle >=
                        4096) {
                    if (clone->externalValue ==
                        LOTUSGB::PartyBlock::kPreambleByte)
                        clone->preambleSeen = true;
                    // Pure-mirror before the bulk phase, delayed
                    // mirror after it (see the internal-clock feed).
                    const uint8_t incoming =
                        clone->preambleSeen
                            ? clone->previousOutgoing.value_or(
                                  LOTUSGB::PartyBlock::kPreambleByte)
                            : clone->externalValue;
                    // Completion can fail when the snapshot caught a
                    // transfer mid-byte; keep the offer pending and
                    // retry instead of collecting duplicates.
                    if (clone->system->completeSerialNetworkByte(
                            incoming)) {
                        clone->externalPending = false;
                        if (incoming == LOTUSGB::PartyBlock::kPreambleByte)
                            ++clone->receivedPreamble;
                        else
                            ++clone->receivedOther;
                        // 0xFE is the no-data sentinel offered while
                        // waiting for the peer segment; it is not part
                        // of the outgoing stream.
                        if (clone->externalValue == 0xFE)
                            ++clone->noDataOffers;
                        if (clone->externalValue != 0xFE) {
                            clone->collected.push_back(
                                clone->externalValue);
                            clone->previousOutgoing =
                                clone->externalValue;
                        }
                    }
                }
            }
            clone->system->takeAudioSamples();
            if (auto canonical =
                    LOTUSGB::PartyBlock::canonicalizeCloneStream(
                        clone->collected,
                        clone->generation == 1
                            ? LOTUSGB::PartyBlock::gen1Segments()
                            : clone->battle
                                  ? LOTUSGB::PartyBlock::gen2BattleSegments()
                                  : LOTUSGB::PartyBlock::gen2TradeSegments())) {
                clone->stream = *canonical;
                clone->ready = true;
                char message[192];
                std::snprintf(message, sizeof(message),
                              "Party clone stream ready and validated: "
                              "collected=%zu cycles=%llu",
                              clone->collected.size(),
                              static_cast<unsigned long long>(
                                  clone->cyclesStepped));
                logMessage(RETRO_LOG_INFO, message);
                return;
            }
            if (clone->collected.size() > 8192 ||
                clone->noDataOffers > 30000 ||
                clone->cyclesStepped >
                    20000ull * GameBoySystem::DMG_FRAME_T_CYCLES) {
                size_t sync5 = 0, sync6 = 0, preamble = 0, zero = 0,
                       action = 0, ff = 0, fe = 0, space = 0, room = 0, other = 0;
                for (uint8_t value : clone->collected) {
                    if (value == 0x75)
                        ++sync5;
                    else if (value == 0x76)
                        ++sync6;
                    else if (value == 0xFD)
                        ++preamble;
                    else if (value == 0x00)
                        ++zero;
                    else if (value >= 0x70 && value <= 0x7F)
                        ++action;
                    else if (value == 0xFF)
                        ++ff;
                    else if (value == 0xFE)
                        ++fe;
                    else if (value == 0x20)
                        ++space;
                    else if (value >= 0xD0 && value <= 0xDF)
                        ++room;
                    else
                        ++other;
                }
                char message[512];
                auto regs = clone->system->getCpuRegisters();
                std::snprintf(message, sizeof(message),
                              "Party clone produced no stream: "
                              "external=%d pc=%04X sc=%02X sb=%02X nodata=%zu "
                              "collected=%zu cycles=%llu sync75=%zu "
                              "sync76=%zu preamble=%zu zero=%zu action=%zu ff=%zu fe=%zu space=%zu room=%zu other=%zu recv_preamble=%zu recv_other=%zu",
                              clone->externalRole ? 1 : 0,
                              static_cast<unsigned>(regs.getRefPC()),
                              clone->system->getSerialControl(),
                              clone->system->getSerialData(),
                              clone->noDataOffers,
                              clone->collected.size(),
                              static_cast<unsigned long long>(
                                  clone->cyclesStepped),
                              sync5, sync6, preamble, zero, action, ff, fe, space,
                              room, other,
                              clone->receivedPreamble,
                              clone->receivedOther);
                logMessage(RETRO_LOG_WARN, message);
                failPartyBlock("clone did not produce a party stream");
                return;
            }
        }
    } catch (const std::exception &error) {
        failPartyBlock(error.what());
    } catch (...) {
        failPartyBlock("unknown clone stepping error");
    }
}

void logNetpacketDiagnostics(const char *event) {
    char message[384];
    const uint64_t averageWaitUs = netpacketDiagnostics.bytesPaired
        ? netpacketDiagnostics.totalWaitUs /
              netpacketDiagnostics.bytesPaired
        : 0;
    std::snprintf(
        message, sizeof(message),
        "Netpacket diagnostics (%s, %s): session_us=%llu bytes_sent=%llu peer_bytes_received=%llu bytes_paired=%llu "
        "sequence_errors=%llu duplicate_peer_bytes=%llu avg_wait_us=%llu max_wait_us=%llu pending=%u",
        event, netpacketHost ? "host" : "client",
        static_cast<unsigned long long>(netpacketSessionElapsedUs()),
        static_cast<unsigned long long>(netpacketDiagnostics.bytesSent),
        static_cast<unsigned long long>(netpacketDiagnostics.peerBytesReceived),
        static_cast<unsigned long long>(netpacketDiagnostics.bytesPaired),
        static_cast<unsigned long long>(netpacketDiagnostics.sequenceErrors),
        static_cast<unsigned long long>(netpacketDiagnostics.duplicatePeerBytes),
        static_cast<unsigned long long>(averageWaitUs),
        static_cast<unsigned long long>(netpacketDiagnostics.maxWaitUs),
        netpacketDiagnostics.pendingSequence);
    logMessage(RETRO_LOG_INFO, message);
}

void logSerialDiagnosticState(const char *event, uint32_t sequence,
                             retro_log_level level = RETRO_LOG_DEBUG,
                             bool force = false) {
    if ((!force && !netpacketDebugTraceEnabled) || !emulatorSystem ||
        !logCallback)
        return;
    const LOTUSGB::SerialDiagnosticState state =
        emulatorSystem->getSerialDiagnosticState();
    char message[320];
    std::snprintf(
        message, sizeof(message),
        "Serial state (%s): session_us=%llu sequence=%u cpu_tcycles=%llu "
        "PC=%04X SB=%02X SC=%02X IF=%02X IE=%02X IME=%u HALT=%u STOP=%u",
        event,
        static_cast<unsigned long long>(netpacketSessionElapsedUs()), sequence,
        static_cast<unsigned long long>(state.elapsedTCycles),
        static_cast<unsigned>(state.programCounter),
        static_cast<unsigned>(state.serialData),
        static_cast<unsigned>(state.serialControl),
        static_cast<unsigned>(state.interruptFlags),
        static_cast<unsigned>(state.interruptEnable),
        static_cast<unsigned>(state.interruptMasterEnable),
        static_cast<unsigned>(state.halted),
        static_cast<unsigned>(state.stopped));
    logMessage(level, message);
}

void beginLocalNetworkTransfer(bool internalClock) {
    if (!netpacketLocalTransferActive) {
        netpacketLocalTransferActive = true;
        netpacketLocalInternalClock = internalClock;
        // SC bit 1 is the CGB fast-clock select, but DmgSerial::read
        // forces unused SC bits high on DMG (and in DMG-compatibility
        // mode), so the bit alone would misclassify every DMG
        // normal-clock transfer as fast. Require native CGB mode.
        netpacketLocalFastClock =
            emulatorSystem->getHardwareModel() ==
                LOTUSGB::HardwareModel::CgbE &&
            !emulatorSystem->isDmgCompatibilityMode() &&
            (emulatorSystem->getSerialControl() & 0x02) != 0;
        netpacketLocalTransferSequence = ++netpacketSequence;
        netpacketLocalOutgoingByte = emulatorSystem->getSerialData();
        netpacketLocalTransferOffer.reset();
        const uint64_t now = emulatorSystem->getElapsedTCycles();
        // Allow the SC mode-switch instructions and the first divider edge.
        constexpr uint64_t kExternalOfferMaxAge = 1024;
        if (internalClock && netpacketExternalOffer &&
            now >= netpacketExternalOffer->cycle &&
            now - netpacketExternalOffer->cycle <= kExternalOfferMaxAge)
            netpacketLocalTransferOffer = netpacketExternalOffer->value;
        netpacketExternalOffer.reset();
        netpacketLocalByteSent = false;
        netpacketPeerByteTimedOut = false;
        netpacketTransferStarted = std::chrono::steady_clock::now();
        netpacketTransferStartedFrame = netpacketFrameCount;
        netpacketDiagnostics.pendingSequence = netpacketLocalTransferSequence;
        logSerialDiagnosticState("transfer-start",
                                 netpacketLocalTransferSequence,
                                 RETRO_LOG_INFO);
    }
}

void finishLocalNetworkTransfer() {
    netpacketDiagnostics.pendingSequence = 0;
    netpacketPeerByteTimedOut = false;
    if (!netpacketLocalTransferActive)
        return;
    netpacketLocalTransferActive = false;
    netpacketLocalByteSent = false;
}

void markPendingNetworkByteTimedOut() {
    if (netpacketPeerByteTimedOut)
        return;
    netpacketPeerByteTimedOut = true;
    logMessage(RETRO_LOG_WARN,
               "Timed out waiting for a peer serial byte; emulation continues and a late byte can resume the transfer");
    logSerialDiagnosticState("peer-byte-timeout",
                             netpacketLocalTransferSequence,
                             RETRO_LOG_WARN, true);
    logNetpacketDiagnostics("serial byte timeout");
}

// Some games probe the serial port with an internal-clock transfer
// before any link exchange has happened (observed at boot in the
// Japanese Crystal cartridge; the English release does not probe).
// On real hardware an idle peer leaves the serial input high, so the
// transfer completes with 0xFF. The connected byte-pairing path used
// to wait forever for a peer byte that a non-probing peer never
// sends, hanging the game at a white screen. After the frame timeout,
// complete such a pre-exchange probe with idle-line bits. This is
// deliberately restricted to fast-clock transfers before the first
// paired byte of the session: the boot probe uses the fast clock,
// while the Cable Club readiness check uses the normal clock and
// must keep waiting for a peer that is still walking through its
// dialogue. A stall in the middle of an exchange must stay visible
// (timeout log, late byte can still resume) instead of being silently
// completed with fabricated data.
bool completeIdleProbeTransfer() {
    if (!netpacketLocalTransferActive || !netpacketLocalInternalClock ||
        !netpacketLocalFastClock ||
        !emulatorSystem || netpacketDiagnostics.bytesPaired != 0 ||
        !netpacketPeerByteQueue.empty() ||
        emulatorSystem->getSerialBitsTransferred() != 0 ||
        // Re-check current SC: game may cancel fast transfer and
        // restart normal; stale fast flag must not qualify it.
        (emulatorSystem->getSerialControl() & 0x83) != 0x83 ||
        emulatorSystem->getHardwareModel() != LOTUSGB::HardwareModel::CgbE ||
        emulatorSystem->isDmgCompatibilityMode())
        return false;
    if (!emulatorSystem->completeSerialNetworkByte(0xFF))
        return false;
    // Do not advance the expected peer sequence: the peer's sequence
    // stream is independent, and its first real byte must still pair
    // with a later local transfer.
    // Tell the peer to drop our queued probe request; otherwise a
    // game that probes repeatedly fills the peer's byte queue until
    // its safety limit kills the session.
    netpacketWithdrawnSequences.push_back(netpacketLocalTransferSequence);
    sendLinkPacket({LinkPacketType::ProbeWithdraw,
                    netpacketLocalTransferSequence, 0xFF, std::nullopt, 0});
    // The idle-line byte is not peer traffic, so the party detector
    // does not observe it.
    logMessage(RETRO_LOG_WARN,
               "Completed pre-exchange serial probe with idle-line bits (0xFF); peer sent no byte");
    logSerialDiagnosticState("idle-probe-complete",
                             netpacketLocalTransferSequence,
                             RETRO_LOG_WARN, true);
    finishLocalNetworkTransfer();
    return true;
}

void publishLocalNetworkByte() {
    if (!netpacketLocalTransferActive || netpacketLocalByteSent)
        return;
    const uint8_t outgoing = netpacketLocalOutgoingByte;
    const bool phaseStart =
        partyGeneration == 1
            ? partyGen1Detector.observeOutgoing(outgoing)
            : partyDetector.observeOutgoing(outgoing);
    // Snapshot once the sync pattern is confirmed both ways. Taking
    // the clone at sync-candidate time leaves it to replay the whole
    // action/ack exchange, where it stalls offering the no-data
    // sentinel; after confirmation only the ack/clock-sync tail and
    // the bulk segments remain.
    if (partyGeneration != 1 && partyDetectorConfirmed() &&
        partyAccelerationEnabled() && partyBlockCartridgeGate &&
        !partyBlockFailed && !partyClone && !partyPhaseActive)
        partyClonePending = true;
    if (phaseStart && partyGeneration != 0 &&
        partyObserveDebugEnabled())
        logMessage(RETRO_LOG_INFO,
                   "Party phase pattern detected (observe mode)");
    const bool done = partyGeneration == 1
        ? partyGen1Detector.state() == LOTUSGB::PartyBlock::Gen1Detector::State::Done
        : partyDetector.state() == LOTUSGB::PartyBlock::Gen2Detector::State::Done;
    if (done && !partyPhaseActive)
        resetPartyBlockPhase();
    partyOffer = 0;
    if (partyPhaseActive) {
        // Advance the audit cursor only after a successful byte pair.
        if (outgoing != partyClone->stream[partyAuditOffset]) {
            failPartyBlock("outgoing byte differs from predicted segment");
            return;
        }
        netpacketLocalByteSent = true;
        return;
    }
    if (partyClone && partyClone->ready && partyDetectorConfirmed() &&
        partyAccelerationEnabled()) {
        using namespace LOTUSGB::PartyBlock;
        const auto &layout = partyGeneration == 1 ? gen1Segments() :
            partyClone->battle ? gen2BattleSegments() : gen2TradeSegments();
        partyOffer = static_cast<uint16_t>(partyWindow.offer(
            partyClone->stream, layout, outgoing, partyAuditOffset));
    }
    netpacketLocalByteSent = true;
    ++netpacketDiagnostics.bytesSent;
    sendLinkPacket({netpacketLocalInternalClock ? LinkPacketType::ClockRequest
                                              : LinkPacketType::ClockReply,
                    netpacketLocalTransferSequence,
                    netpacketLocalOutgoingByte, netpacketLocalTransferOffer, partyOffer,
                    netpacketLocalInternalClock ? 0 : netpacketLocalReplyTo});
}

bool completeLocalNetworkTransferFromQueue() {
    if (!netpacketLocalTransferActive || netpacketPeerByteQueue.empty() ||
        !emulatorSystem)
        return false;
    if (!(emulatorSystem->getSerialControl() & 0x80)) {
        finishLocalNetworkTransfer();
        return false;
    }
    if (emulatorSystem->getSerialBitsTransferred() != 0) {
        logMessage(RETRO_LOG_WARN,
                   "Queued peer byte arrived after local serial shifting began");
        return false;
    }

    while (!netpacketPeerByteQueue.empty() &&
           netpacketPeerByteQueue.front().sequence <
               netpacketExpectedPeerSequence) {
        char message[192];
        std::snprintf(message, sizeof(message),
                      "Dropping stale peer byte: expected_sequence=%u peer_sequence=%u",
                      netpacketExpectedPeerSequence,
                      netpacketPeerByteQueue.front().sequence);
        logMessage(RETRO_LOG_WARN, message);
        ++netpacketDiagnostics.sequenceErrors;
        netpacketPeerByteQueue.pop_front();
    }
    if (netpacketPeerByteQueue.empty() ||
        netpacketPeerByteQueue.front().sequence !=
            netpacketExpectedPeerSequence)
        return false;

    const PeerSerialByte peerByte = netpacketPeerByteQueue.front();
    if (!netpacketLocalInternalClock && !peerByte.internalClock)
        return false;
    logSerialDiagnosticState("before-byte-pair",
                             netpacketLocalTransferSequence);
    // If both CGB peers changed from external to internal within the same
    // transfer, use the host as the clock source and the client's sampled
    // external byte. This selects a real guest-provided value at both ends.
    const bool arbitrate = netpacketLocalInternalClock && peerByte.internalClock &&
                           netpacketLocalTransferOffer && peerByte.externalOffer;
    const uint8_t incoming = arbitrate && netpacketHost ? *peerByte.externalOffer : peerByte.value;
    const uint8_t outgoing = arbitrate && !netpacketHost ? *netpacketLocalTransferOffer
                                                       : netpacketLocalOutgoingByte;
    if (!emulatorSystem->completeSerialNetworkByte(incoming))
        return false;
    logSerialDiagnosticState("after-byte-pair",
                             netpacketLocalTransferSequence,
                             RETRO_LOG_INFO);
    netpacketPeerByteQueue.pop_front();
    ++netpacketExpectedPeerSequence;
    if (peerBlockActive &&
        netpacketExpectedPeerSequence > peerBlockEndSequence)
        peerBlockActive = false;
    if (partyGeneration == 1)
        partyGen1Detector.observeIncoming(incoming);
    else
        partyDetector.observeIncoming(incoming);
    // Snapshot once the sync pattern is confirmed both ways. Taking
    // the clone at sync-candidate time leaves it to replay the whole
    // action/ack exchange, where it stalls offering the no-data
    // sentinel; after confirmation only the ack/clock-sync tail and
    // the bulk segments remain.
    if (partyGeneration != 1 && partyDetectorConfirmed() &&
        partyAccelerationEnabled() && partyBlockCartridgeGate &&
        !partyBlockFailed && !partyClone && !partyPhaseActive)
        partyClonePending = true;
    bool startBlock = false;
    if (partyPhaseActive) {
        ++partyAuditOffset;
        if (--partyRemaining == 0) {
            partyPhaseActive = false;
            const size_t last = partyGeneration == 1 || partyClone->battle ? 3 : 4;
            if (partyWindow.segment == last)
                resetPartyBlockPhase();
            logMessage(RETRO_LOG_INFO, "Party segment audited; resuming byte stream");
        }
    } else if ((partyDetectorConfirmed() ||
                (partyGeneration == 1 &&
                 partyGen1Detector.candidate())) &&
               partyAccelerationEnabled() && partyBlockCartridgeGate &&
               !partyBlockFailed) {
        partyWindow.observe(outgoing, incoming);
        // Gen 1 also exchanges 0x60 on room entry, and its sync runs
        // are asymmetric when one player confirms earlier. A sync
        // candidate therefore only arms the window; the first paired
        // seed preamble confirms the phase and schedules the clone on
        // that same pair, before the seed segment can be missed.
        if (partyGeneration == 1 && partyWindow.seedStarted() &&
            !partyClone &&
            (partyGen1Detector.confirmPairedPreamble() ||
             partyGen1Detector.confirmed()))
            partyClonePending = true;
        if (partyDetectorConfirmed() && partyOffer && peerByte.offer) {
            partyWindow.consumed = true;
            partyRemaining = std::min(partyOffer, peerByte.offer);
            partyBlockStartSequence = netpacketLocalTransferSequence + 1;
            ++partyPhaseId;
            partyPhaseActive = true;
            startBlock = true;
        }
    }
    ++netpacketDiagnostics.bytesPaired;
    const uint64_t waitUs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - netpacketTransferStarted).count());
    netpacketDiagnostics.totalWaitUs += waitUs;
    netpacketDiagnostics.maxWaitUs =
        std::max(netpacketDiagnostics.maxWaitUs, waitUs);

    if (netpacketDebugTraceEnabled && logCallback) {
        char message[240];
        std::snprintf(message, sizeof(message),
                      "Serial byte pair: session_us=%llu local_sequence=%u peer_sequence=%u "
                      "local=0x%02X peer=0x%02X wait_us=%llu",
                      static_cast<unsigned long long>(netpacketSessionElapsedUs()),
                      netpacketLocalTransferSequence, peerByte.sequence,
                      static_cast<unsigned>(outgoing),
                      static_cast<unsigned>(incoming),
                      static_cast<unsigned long long>(waitUs));
        logMessage(RETRO_LOG_DEBUG, message);
    }
    if (netpacketLocalTransferSequence == 1 ||
        netpacketLocalTransferSequence % 16 == 0 || waitUs >= 100000) {
        char message[240];
        std::snprintf(message, sizeof(message),
                      "Serial byte paired: session_us=%llu local_sequence=%u peer_sequence=%u "
                      "local=0x%02X peer=0x%02X wait_us=%llu",
                      static_cast<unsigned long long>(netpacketSessionElapsedUs()),
                      netpacketLocalTransferSequence, peerByte.sequence,
                      static_cast<unsigned>(outgoing),
                      static_cast<unsigned>(incoming),
                      static_cast<unsigned long long>(waitUs));
        logMessage(waitUs >= 100000 ? RETRO_LOG_WARN : RETRO_LOG_INFO,
                   message);
        logNetpacketDiagnostics("serial byte progress");
    }
    finishLocalNetworkTransfer();
    if (startBlock)
        sendPartyBlock();
    return true;
}

bool pairAvailableNetworkByte() {
    // An armed external port can update SB while waiting. Sample it only
    // when the peer actually supplies a clock request, and pace the
    // pairing like a real internal-clock peer (one byte per 4096
    // T-cycles at 8192 Hz): the game's completion ISR re-arms external
    // clock with the 0xFE no-data sentinel in SB, and the main loop
    // queues the real next byte into SB afterwards. Pairing a queued
    // request the instant the port arms samples the sentinel instead
    // of that byte; during party-block audit the sentinel also fails
    // the outgoing-byte check and kills the session. This mirrors the
    // pacing the party clone already applies to its external port.
    constexpr uint64_t kExternalBytePeriodTCycles = 4096;
    const uint64_t elapsed = emulatorSystem
        ? emulatorSystem->getElapsedTCycles() : 0;
    const bool armPaced =
        !netpacketExternalArmCycle || elapsed < *netpacketExternalArmCycle ||
        elapsed - *netpacketExternalArmCycle >= kExternalBytePeriodTCycles;
    if (!netpacketLocalTransferActive && emulatorSystem && armPaced &&
        (emulatorSystem->getSerialControl() & 0x81) == 0x80 &&
        !netpacketPeerByteQueue.empty() &&
        netpacketPeerByteQueue.front().internalClock &&
        netpacketPeerByteQueue.front().sequence ==
            netpacketExpectedPeerSequence) {
        netpacketLocalReplyTo = netpacketPeerByteQueue.front().sequence;
        beginLocalNetworkTransfer(false);
        publishLocalNetworkByte();
    }
    return completeLocalNetworkTransferFromQueue();
}

void serviceNetworkSerialTransfer() {
    if (!netpacketStarted || !netpacketConnected || netpacketFailed ||
        !netpacketSend || !netpacketPollReceive)
        return;

    // Netpacket polling drains already available data and does not wait for a
    // response. A peer byte can be queued before this game starts its transfer.
    netpacketPollReceive();
    pairAvailableNetworkByte();

    if (netpacketLocalTransferActive && !netpacketPeerByteTimedOut &&
        netpacketFrameCount - netpacketTransferStartedFrame >=
            kNetpacketByteTimeoutFrames)
        markPendingNetworkByteTimedOut();
    if (netpacketLocalTransferActive && netpacketPeerByteTimedOut &&
        std::chrono::steady_clock::now() - netpacketTransferStarted >=
            kNetpacketIdleWallFloor)
        completeIdleProbeTransfer();
}

std::optional<bool> exchangeNetworkBit(bool outgoing) {
    if (!netpacketStarted || !netpacketConnected)
        return true;
    (void)outgoing;
    if (!netpacketFailed) {
        beginLocalNetworkTransfer(true);
        publishLocalNetworkByte();
    }
    serviceNetworkSerialTransfer();
    return std::nullopt;
}

void bindNetworkSerial(GameBoySystem &system) {
    netpacketExternalOffer.reset();
    netpacketExternalArmCycle.reset();
    system.setSerialClockCallback(exchangeNetworkBit);
    // Capture the external-clock offer on every model, including DMG and
    // DMG-compatibility cartridges: Gen 1 link establishment arms external
    // clock with role byte 02 and immediately switches to internal clock
    // with 01 on both ends, so arbitration needs the DMG side's offer too.
    // This callback runs synchronously inside the guest's SC write, so
    // it must not pair a queued peer byte here: completing the transfer
    // inside the write samples SB before the main loop can replace the
    // ISR's 0xFE sentinel with the real next byte. Record the arm time
    // and let pairAvailableNetworkByte pace the pairing from the poll,
    // receive and frame-boundary paths.
    system.setSerialExternalArmCallback([&system] {
        netpacketExternalArmCycle = system.getElapsedTCycles();
        if (netpacketConnected && !netpacketFailed)
            netpacketExternalOffer = {system.getElapsedTCycles(), system.getSerialData()};
    });
    system.setSerialTransferCancelCallback([] {
        if (!netpacketLocalTransferActive || !netpacketLocalInternalClock)
            return;
        netpacketWithdrawnSequences.push_back(netpacketLocalTransferSequence);
        if (netpacketConnected && !netpacketFailed && netpacketSend)
            sendLinkPacket({LinkPacketType::ProbeWithdraw,
                            netpacketLocalTransferSequence, 0xFF, std::nullopt, 0});
        finishLocalNetworkTransfer();
    });
}

void netpacketStart(uint16_t clientId, retro_netpacket_send_t send,
                    retro_netpacket_poll_receive_t pollReceive) {
    const bool existingSession = netpacketStarted && netpacketLocalId == clientId;
    netpacketLocalId = clientId;
    netpacketSend = send;
    netpacketPollReceive = pollReceive;
    if (existingSession)
        return;

    netpacketHost = clientId == 0;
    netpacketPeerId = 0;
    netpacketStarted = true;
    netpacketConnected = !netpacketHost;
    netpacketFailed = false;
    netpacketSequence = 0;
    netpacketLocalTransferSequence = 0;
    netpacketLocalOutgoingByte = 0xFF;
    netpacketExternalOffer.reset();
    netpacketExternalArmCycle.reset();
    netpacketLocalTransferOffer.reset();
    netpacketLocalTransferActive = false;
    netpacketLocalByteSent = false;
    netpacketPeerByteTimedOut = false;
    netpacketTransferStarted = {};
    netpacketPeerByteQueue.clear();
    netpacketWithdrawnSequences.clear();
    netpacketLocalReplyTo = 0;
    netpacketLastReceivedPeerSequence = 0;
    netpacketHasReceivedPeerSequence = false;
    netpacketExpectedPeerSequence = 1;
    peerBlockActive = false;
    peerBlockEndSequence = 0;
    peerBlockPhaseId = 0;
    partyPhaseId = 0;
    partyBlockFailed = false;
    partyHelloSent = false;
    partyPeerHelloReceived = false;
    partyPeerEnabled = false;
    partyHelloLastSentAt = {};
    resetPartyBlockPhase();
    netpacketDiagnostics = {};
    netpacketDiagnostics.sessionStarted = std::chrono::steady_clock::now();
    char startMessage[160];
    std::snprintf(startMessage, sizeof(startMessage),
                  "RetroArch serial Netpacket started as %s; protocol=%s",
                  clientId == 0 ? "host" : "client",
                  LOTUSGB_NETPACKET_PROTOCOL_VERSION);
    logMessage(RETRO_LOG_INFO, startMessage);
    maybeSendPartyHello();
}

void netpacketStop() {
    if (netpacketStarted)
        logNetpacketDiagnostics("frontend stopped Netpacket");
    netpacketSend = nullptr;
    netpacketPollReceive = nullptr;
    netpacketStarted = false;
    netpacketConnected = false;
    netpacketFailed = true;
    netpacketLocalTransferActive = false;
    netpacketLocalByteSent = false;
    netpacketPeerByteTimedOut = false;
    netpacketPeerByteQueue.clear();
    netpacketDiagnostics.pendingSequence = 0;
    peerBlockActive = false;
    resetPartyBlockPhase();
}

void netpacketPoll() {
    if (!netpacketStarted || !netpacketSend || !netpacketPollReceive)
        return;
    try {
        if (netpacketConnected && !partyPeerHelloReceived &&
            std::chrono::steady_clock::now() - partyHelloLastSentAt >=
                kPartyHelloResendInterval)
            sendPartyHello(false);
        if (netpacketLocalTransferActive && emulatorSystem &&
            !(emulatorSystem->getSerialControl() & 0x80))
            finishLocalNetworkTransfer();
        serviceNetworkSerialTransfer();
    } catch (...) {
        netpacketFailed = true;
        logMessage(RETRO_LOG_ERROR,
                   "Failed to poll the RetroArch serial Netpacket transport");
    }
}

void netpacketReceive(const void *data, size_t size, uint16_t clientId) {
    if (!netpacketStarted ||
        (netpacketHost ? clientId != netpacketPeerId : clientId != 0))
        return;
    // Party block packet (protocol v5): queue the whole guest stream.
    // One outstanding block per phase bounds the queue; bytes already
    // paired are never replaced.
    if (const auto block =
            LOTUSGB::PartyBlock::decodeBlockPacket(data, size)) {
        try {
            const uint32_t endSequence =
                block->startSequence +
                static_cast<uint32_t>(block->payload.size()) - 1;
            if (peerBlockActive && block->phaseId == peerBlockPhaseId &&
                endSequence <= peerBlockEndSequence) {
                ++netpacketDiagnostics.duplicatePeerBytes;
                return;
            }
            if (!partyPhaseActive || block->phaseId != partyPhaseId ||
                block->startSequence != netpacketExpectedPeerSequence ||
                block->payload.size() != partyRemaining) {
                failPartyBlock("unexpected block range");
                return;
            }
            if (netpacketPeerByteQueue.size() + block->payload.size() >
                LOTUSGB::PartyBlock::kMaxBlockBytes + 64) {
                netpacketFailed = true;
                logMessage(RETRO_LOG_ERROR,
                           "Peer block queue exceeded its safety limit");
                return;
            }
            for (size_t i = 0; i < block->payload.size(); ++i) {
                const uint32_t sequence =
                    block->startSequence + static_cast<uint32_t>(i);
                if (sequence < netpacketExpectedPeerSequence)
                    continue;
                netpacketPeerByteQueue.push_back(
                    {sequence, block->payload[i], true, std::nullopt});
            }
            peerBlockActive = true;
            peerBlockPhaseId = block->phaseId;
            peerBlockEndSequence = endSequence;
            netpacketHasReceivedPeerSequence = true;
            netpacketLastReceivedPeerSequence =
                std::max(netpacketLastReceivedPeerSequence, endSequence);
            netpacketDiagnostics.peerBytesReceived += block->payload.size();
            char message[192];
            std::snprintf(message, sizeof(message),
                          "Party block received: phase=%u start_sequence=%u bytes=%zu",
                          block->phaseId, block->startSequence,
                          block->payload.size());
            logMessage(RETRO_LOG_INFO, message);
            pairAvailableNetworkByte();
        } catch (...) {
            netpacketFailed = true;
            logMessage(RETRO_LOG_ERROR,
                       "Failed to process a party block packet");
        }
        return;
    }
    const auto packet = decodeLinkPacket(data, size);
    if (!packet) {
        if (partyPhaseActive)
            failPartyBlock("invalid packet during negotiated block");
        return;
    }
    if (packet->type == LinkPacketType::PartyHello) {
        const bool ack = packet->sequence != 0;
        const bool enabled = packet->value != 0;
        if (!partyPeerHelloReceived || enabled != partyPeerEnabled) {
            partyPeerHelloReceived = true;
            partyPeerEnabled = enabled;
            logMessage(RETRO_LOG_INFO,
                       partyPeerEnabled
                           ? "Peer party block acceleration is on"
                           : "Peer party block acceleration is off; "
                             "keeping the byte stream");
            if (!partyPeerEnabled && !partyPhaseActive)
                resetPartyBlockPhase();
        }
        // Always answer a hello with an ack, even if we already sent
        // our hello: that first attempt may have been lost before the
        // peer was ready, and the peer resends until it hears from us.
        // Acks are not answered, so duplicate hellos stay idempotent.
        if (!ack && netpacketSend && netpacketConnected)
            sendPartyHello(true);
        return;
    }

    if (packet->type == LinkPacketType::ProbeWithdraw) {
        // The peer completed this probe locally with idle-line bits.
        // Drop its queued request so it is not paired with a later
        // local transfer, and advance past its sequence.
        while (!netpacketPeerByteQueue.empty() &&
               netpacketPeerByteQueue.front().sequence <= packet->sequence)
            netpacketPeerByteQueue.pop_front();
        if (netpacketExpectedPeerSequence <= packet->sequence)
            netpacketExpectedPeerSequence = packet->sequence + 1;
        return;
    }

    try {
        ++netpacketDiagnostics.peerBytesReceived;
        if (netpacketHasReceivedPeerSequence &&
            packet->sequence <= netpacketLastReceivedPeerSequence) {
            ++netpacketDiagnostics.duplicatePeerBytes;
            return;
        }
        const uint32_t expectedPeerSequence = netpacketHasReceivedPeerSequence
            ? netpacketLastReceivedPeerSequence + 1
            : 1;
        if (packet->sequence != expectedPeerSequence) {
            char message[224];
            std::snprintf(message, sizeof(message),
                          "Peer serial byte sequence discontinuity: session_us=%llu got=%u expected=%u; dropping byte",
                          static_cast<unsigned long long>(netpacketSessionElapsedUs()),
                          packet->sequence,
                          expectedPeerSequence);
            logMessage(RETRO_LOG_WARN, message);
            ++netpacketDiagnostics.sequenceErrors;
            return;
        }
        // Every packet consumes a peer sequence, including a clock reply that
        // cannot complete the current local request. Advance the ordered stream
        // before validating whether this reply is still useful locally; otherwise
        // one stale reply makes every later peer byte look like a sequence gap.
        netpacketHasReceivedPeerSequence = true;
        netpacketLastReceivedPeerSequence = packet->sequence;
        if (packet->type == LinkPacketType::ClockReply &&
            (std::find(netpacketWithdrawnSequences.begin(),
                       netpacketWithdrawnSequences.end(),
                       packet->replyTo) != netpacketWithdrawnSequences.end() ||
             packet->replyTo != netpacketLocalTransferSequence)) {
            // Delayed reply to a withdrawn probe (or to some other
            // request): ProbeWithdraw cannot retract a reply already
            // sent, so correlation is what keeps it from completing
            // the current transfer with stale data.
            ++netpacketDiagnostics.sequenceErrors;
            if (packet->sequence == netpacketExpectedPeerSequence)
                ++netpacketExpectedPeerSequence;
            logMessage(RETRO_LOG_WARN, "Ignoring a serial clock reply to a withdrawn or non-current request");
            return;
        }
        if (packet->type == LinkPacketType::ClockReply &&
            (!netpacketLocalTransferActive || !netpacketLocalInternalClock)) {
            ++netpacketDiagnostics.sequenceErrors;
            if (packet->sequence == netpacketExpectedPeerSequence)
                ++netpacketExpectedPeerSequence;
            logMessage(RETRO_LOG_WARN, "Ignoring a serial clock reply without a matching local request");
            return;
        }
        if (!peerBlockActive && netpacketPeerByteQueue.size() >= 16) {
            netpacketFailed = true;
            logMessage(RETRO_LOG_ERROR,
                       "Peer serial byte queue exceeded its safety limit");
            return;
        }
        netpacketPeerByteQueue.push_back(
            {packet->sequence, packet->value,
             packet->type == LinkPacketType::ClockRequest, packet->externalOffer, packet->offer,
             packet->replyTo});

        const bool paired = pairAvailableNetworkByte();
        if (!paired && netpacketLocalTransferActive &&
            !netpacketPeerByteQueue.empty() &&
            netpacketPeerByteQueue.front().sequence >
                netpacketExpectedPeerSequence) {
            char message[192];
            std::snprintf(message, sizeof(message),
                          "Peer byte stream is ahead: expected_sequence=%u peer_sequence=%u",
                          netpacketExpectedPeerSequence,
                          netpacketPeerByteQueue.front().sequence);
            logMessage(RETRO_LOG_WARN, message);
        }

        if (netpacketDebugTraceEnabled && logCallback) {
            char message[256];
            std::snprintf(message, sizeof(message),
                          "Serial byte RX: session_us=%llu peer_sequence=%u local_sequence=%u "
                          "peer=0x%02X local=0x%02X paired=%s queued=%zu",
                          static_cast<unsigned long long>(netpacketSessionElapsedUs()),
                          packet->sequence, netpacketLocalTransferSequence,
                          static_cast<unsigned>(packet->value),
                          static_cast<unsigned>(netpacketLocalOutgoingByte),
                          paired ? "yes" : "no",
                          netpacketPeerByteQueue.size());
            logMessage(RETRO_LOG_DEBUG, message);
        }
        if (packet->sequence == 1)
            logMessage(RETRO_LOG_INFO, "Received the first peer serial byte");
    } catch (...) {
        netpacketFailed = true;
        logMessage(RETRO_LOG_ERROR, "Failed to process a serial link network packet");
    }
}

bool netpacketConnectedClient(uint16_t clientId) {
    if (netpacketConnected)
        return false;
    if (netpacketFailed) {
        logMessage(RETRO_LOG_WARN,
                   "Rejected Netpacket peer reconnect; restart the content and multiplayer session before reconnecting");
        return false;
    }
    netpacketPeerId = clientId;
    netpacketConnected = true;
    maybeSendPartyHello();
    char message[144];
    std::snprintf(message, sizeof(message),
                  "RetroArch serial link peer connected: session_us=%llu",
                  static_cast<unsigned long long>(netpacketSessionElapsedUs()));
    logMessage(RETRO_LOG_INFO, message);
    return true;
}

void netpacketDisconnectedClient(uint16_t clientId) {
    if (clientId == netpacketPeerId) {
        logNetpacketDiagnostics("peer disconnected");
        netpacketConnected = false;
        netpacketFailed = true;
        if (netpacketLocalTransferActive && emulatorSystem &&
            emulatorSystem->getSerialBitsTransferred() == 0)
            emulatorSystem->completeSerialNetworkByte(0xFF);
        finishLocalNetworkTransfer();
        netpacketPeerByteQueue.clear();
        peerBlockActive = false;
        resetPartyBlockPhase();
    }
}

const retro_netpacket_callback NETPACKET_CALLBACKS = {
    netpacketStart, netpacketReceive, netpacketStop, netpacketPoll,
    netpacketConnectedClient, netpacketDisconnectedClient,
    LOTUSGB_NETPACKET_PROTOCOL_VERSION};

constexpr unsigned LINK_SUBSYSTEM = 0x100;
constexpr unsigned LINK_SRAM[] = {0x100, 0x102};
constexpr unsigned LINK_RTC[] = {0x101, 0x103};
const retro_subsystem_memory_info LINK_MEMORY[][2] = {
    {{"srm", LINK_SRAM[0]}, {"rtc", LINK_RTC[0]}},
    {{"srm.2", LINK_SRAM[1]}, {"rtc.2", LINK_RTC[1]}},
};
const retro_subsystem_rom_info LINK_ROMS[] = {
    {"Player 1 Game Boy ROM", "gb|gbc", false, false, true, LINK_MEMORY[0], 2},
    {"Player 2 Game Boy ROM", "gb|gbc", false, false, true, LINK_MEMORY[1], 2},
};
const retro_subsystem_info SUBSYSTEMS[] = {
    {"Game Boy Link (2 Players)", "gb_link_2p", LINK_ROMS, 2, LINK_SUBSYSTEM},
    {},
};

void wireLink(GameBoySystem &first, GameBoySystem &second) {
    auto connect = [](GameBoySystem &source, GameBoySystem &target) {
        source.setSerialClockCallback([&target](bool outgoing) {
            const bool incoming = target.getSerialOutgoingBit();
            target.clockSerialExternalBit(outgoing);
            return incoming;
        });
    };
    connect(first, second);
    connect(second, first);
}

void stepLinkFrame() {
    linkFrameEnd += GameBoySystem::DMG_FRAME_T_CYCLES;
    const std::array<GameBoySystem *, 2> systems{emulatorSystem.get(), linkPeer.get()};
    while (true) {
        const uint64_t firstEnd = linkTime[0] + systems[0]->baseClocksPerMCycle();
        const uint64_t secondEnd = linkTime[1] + systems[1]->baseClocksPerMCycle();
        // Order by the end of each M-cycle, where the serial edge is sampled.
        const size_t slot = firstEnd <= secondEnd ? 0 : 1;
        const uint64_t end = std::min(firstEnd, secondEnd);
        if (end > linkFrameEnd)
            return;
        const auto step = systems[slot]->stepOneCycle();
        if (!step.success)
            throw std::runtime_error(slot == 0 ? "Link player 1 CPU failed" : "Link player 2 CPU failed");
        // A stopped CPU consumes no guest clocks. Keep its place on the
        // cable timeline so the other machine can continue.
        linkTime[slot] = end;
    }
}

void clearLink() {
    linkPeer.reset();
    peerRom.clear();
    peerBootRom.clear();
    linkTime = {};
    linkFrameEnd = 0;
}
bool useXrgb8888 = false;
std::array<uint32_t, 2 * VIDEO_PIXEL_COUNT> xrgb8888Frame{};
std::array<uint16_t, 2 * VIDEO_PIXEL_COUNT> rgb1555Frame{};

class AudioDiagnostics {
public:
    void capture(const std::vector<int16_t> &samples, size_t submittedFrames,
                 size_t processedFrames) {
        initializeIfNeeded();
        if (outputPath.empty() || pcmSamples.size() >= MAX_CAPTURE_SAMPLES)
            return;

        const size_t remainingSamples = MAX_CAPTURE_SAMPLES - pcmSamples.size();
        const size_t capturedSamples = std::min(remainingSamples, samples.size());
        pcmSamples.insert(pcmSamples.end(), samples.begin(),
                          samples.begin() + capturedSamples);
        batches.emplace_back(submittedFrames, processedFrames,
                             capturedSamples / 2);
    }

    void flush() {
        if (outputPath.empty() || pcmSamples.empty()) {
            reset();
            return;
        }

        std::ofstream pcmFile(outputPath, std::ios::binary | std::ios::trunc);
        for (int16_t sample : pcmSamples) {
            const uint16_t bits = static_cast<uint16_t>(sample);
            pcmFile.put(static_cast<char>(bits & 0xff));
            pcmFile.put(static_cast<char>((bits >> 8) & 0xff));
        }

        std::ofstream batchFile(outputPath + ".frames.csv",
                                std::ios::trunc);
        batchFile << "submitted_frames,processed_frames,captured_frames\n";
        for (const auto &[submitted, processed, captured] : batches)
            batchFile << submitted << ',' << processed << ',' << captured << '\n';

        reset();
    }

private:
    static constexpr size_t MAX_CAPTURE_SAMPLES = 48000 * 2 * 30;

    void initializeIfNeeded() {
        if (initialized)
            return;
        initialized = true;
        const char *configuredPath = std::getenv("LOTUSGB_AUDIO_DUMP");
        if (configuredPath)
            outputPath = configuredPath;
    }

    void reset() {
        initialized = false;
        outputPath.clear();
        pcmSamples.clear();
        batches.clear();
    }

    bool initialized = false;
    std::string outputPath;
    std::vector<int16_t> pcmSamples;
    std::vector<std::tuple<size_t, size_t, size_t>> batches;
};

AudioDiagnostics audioDiagnostics;

struct ButtonBinding {
    unsigned retroButton;
    JoypadButton gbButton;
};

constexpr ButtonBinding BUTTON_BINDINGS[] = {
    {RETRO_DEVICE_ID_JOYPAD_UP, JoypadButton::Up},
    {RETRO_DEVICE_ID_JOYPAD_DOWN, JoypadButton::Down},
    {RETRO_DEVICE_ID_JOYPAD_LEFT, JoypadButton::Left},
    {RETRO_DEVICE_ID_JOYPAD_RIGHT, JoypadButton::Right},
    {RETRO_DEVICE_ID_JOYPAD_A, JoypadButton::A},
    {RETRO_DEVICE_ID_JOYPAD_B, JoypadButton::B},
    {RETRO_DEVICE_ID_JOYPAD_SELECT, JoypadButton::Select},
    {RETRO_DEVICE_ID_JOYPAD_START, JoypadButton::Start},
};

retro_input_descriptor INPUT_DESCRIPTORS[] = {
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "D-Pad Up"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "D-Pad Down"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "D-Pad Left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Game Boy A"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Game Boy B"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "D-Pad Up"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "D-Pad Down"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "D-Pad Left"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Game Boy A"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Game Boy B"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start"},
    {0, 0, 0, 0, nullptr},
};

bool isSupportedRom(const std::vector<uint8_t> &rom) {
    constexpr size_t MINIMUM_HEADER_SIZE = 0x150;
    constexpr size_t MAX_BANKED_ROM_SIZE = 0x200000;
    constexpr size_t CARTRIDGE_TYPE_OFFSET = 0x0147;
    if (rom.size() < MINIMUM_HEADER_SIZE)
        return false;

    const uint8_t type = rom[CARTRIDGE_TYPE_OFFSET];
    if (type == 0x00)
        return rom.size() <= 0x8000;
    if (type == 0x05 || type == 0x06)
        return rom.size() >= 0x8000 && rom.size() <= 0x40000 &&
               rom.size() % 0x4000 == 0;
    if (type >= 0x19 && type <= 0x1E)
        return rom.size() >= 0x8000 && rom.size() <= 0x800000 &&
               rom.size() % 0x4000 == 0;
    if (type >= 0x0F && type <= 0x13)
        return rom.size() >= 0x8000 && rom.size() <= 0x400000 &&
               rom.size() % 0x4000 == 0;
    if (type == 0x22)
        return rom.size() >= 0x8000 && rom.size() <= MAX_BANKED_ROM_SIZE &&
               rom.size() % 0x4000 == 0;
    const bool supportedBankedType =
        type == 0x01 || type == 0x02 || type == 0x03;
    return supportedBankedType && rom.size() >= 0x8000 &&
           rom.size() <= MAX_BANKED_ROM_SIZE &&
           rom.size() % 0x4000 == 0;
}

void disableCartridgeSensor() noexcept {
    if (!cartridgeSensorEnabled || !sensorInterface.set_sensor_state) {
        cartridgeSensorEnabled = false;
        return;
    }
    try {
        sensorInterface.set_sensor_state(
            0, RETRO_SENSOR_ACCELEROMETER_DISABLE, 0);
    } catch (const std::exception &error) {
        logMessage(RETRO_LOG_WARN,
                   (std::string("Could not disable cartridge accelerometer: ") +
                    error.what()).c_str());
    } catch (...) {
        logMessage(RETRO_LOG_WARN,
                   "Could not disable cartridge accelerometer");
    }
    cartridgeSensorEnabled = false;
}

bool enableCartridgeSensor() noexcept {
    if (!sensorInterfaceAvailable || !sensorInterface.set_sensor_state)
        return false;
    try {
        return sensorInterface.set_sensor_state(
            0, RETRO_SENSOR_ACCELEROMETER_ENABLE, 60);
    } catch (const std::exception &error) {
        logMessage(RETRO_LOG_WARN,
                   (std::string("Could not enable cartridge accelerometer: ") +
                    error.what()).c_str());
    } catch (...) {
        logMessage(RETRO_LOG_WARN,
                   "Could not enable cartridge accelerometer");
    }
    return false;
}

uint16_t mbc7AxisValue(float acceleration, bool invert) {
    if (!std::isfinite(acceleration)) {
        if (!invalidSensorValueReported) {
            logMessage(RETRO_LOG_WARN,
                       "Frontend returned a non-finite accelerometer value; using neutral axis value");
            invalidSensorValueReported = true;
        }
        return 0x81D0;
    }
    constexpr double CENTER = 0x81D0;
    constexpr double REGISTER_UNITS_PER_G = 112.0;
    const double direction = invert ? -1.0 : 1.0;
    const double raw = std::clamp(
        CENTER + direction * static_cast<double>(acceleration) * REGISTER_UNITS_PER_G,
        0.0, 65535.0);
    return static_cast<uint16_t>(std::lround(raw));
}

void pollInput() {
    if (inputPollCallback)
        inputPollCallback();

    if (!emulatorSystem)
        return;

    for (const ButtonBinding &binding : BUTTON_BINDINGS) {
        const bool pressed = inputStateCallback &&
            inputStateCallback(0, RETRO_DEVICE_JOYPAD, 0, binding.retroButton) != 0;
        emulatorSystem->setButtonState(binding.gbButton, pressed);
    }
    if (linkPeer) {
        for (const ButtonBinding &binding : BUTTON_BINDINGS) {
            const bool pressed = inputStateCallback &&
                inputStateCallback(1, RETRO_DEVICE_JOYPAD, 0, binding.retroButton) != 0;
            linkPeer->setButtonState(binding.gbButton, pressed);
        }
    }
    if (loadedCartridgeHasMbc7) {
        uint16_t x = 0x81D0;
        uint16_t y = 0x81D0;
        if (cartridgeSensorEnabled && sensorInterface.get_sensor_input) {
            x = mbc7AxisValue(
                sensorInterface.get_sensor_input(0, RETRO_SENSOR_ACCELEROMETER_X),
                true);
            y = mbc7AxisValue(
                sensorInterface.get_sensor_input(0, RETRO_SENSOR_ACCELEROMETER_Y),
                false);
        }
        emulatorSystem->setCartridgeAccelerometerData(x, y);
    }
}

void renderScreen(const GameBoySystem &system, unsigned slot, unsigned width) {
    const auto &shades = system.getCompletedFrameBuffer();
    const bool color = system.getHardwareModel() == LOTUSGB::HardwareModel::CgbE;
    const auto &colors = system.getCompletedColorFrameBuffer();
    for (size_t i = 0; i < shades.size(); ++i) {
        const uint8_t shade = std::min<uint8_t>(shades[i], 3);
        const uint8_t gray = static_cast<uint8_t>(255 - shade * 85);
        const uint16_t rgb = colors[i];
        const auto expand = [](unsigned x) { return (x << 3) | (x >> 2); };
        const uint8_t red = color ? static_cast<uint8_t>(expand(rgb & 31)) : gray;
        const uint8_t green = color ? static_cast<uint8_t>(expand((rgb >> 5) & 31)) : gray;
        const uint8_t blue = color ? static_cast<uint8_t>(expand((rgb >> 10) & 31)) : gray;
        const size_t pixel = (i / VIDEO_WIDTH) * width + slot * VIDEO_WIDTH + i % VIDEO_WIDTH;
        if (useXrgb8888) {
            xrgb8888Frame[pixel] = (static_cast<uint32_t>(red) << 16) |
                               (static_cast<uint32_t>(green) << 8) | blue;
        } else {
            rgb1555Frame[pixel] = static_cast<uint16_t>(((red >> 3) << 10) |
                                                    ((green >> 3) << 5) | (blue >> 3));
        }
    }

}

void renderFrame() {
    if (!emulatorSystem || !videoRefreshCallback)
        return;

    const unsigned width = linkPeer ? 2 * VIDEO_WIDTH : VIDEO_WIDTH;
    renderScreen(*emulatorSystem, 0, width);
    if (linkPeer)
        renderScreen(*linkPeer, 1, width);

    if (useXrgb8888) {
        videoRefreshCallback(xrgb8888Frame.data(), width, VIDEO_HEIGHT,
                             width * sizeof(uint32_t));
    } else {
        videoRefreshCallback(rgb1555Frame.data(), width, VIDEO_HEIGHT,
                             width * sizeof(uint16_t));
    }
}

void submitAudio() {
    if (!emulatorSystem)
        return;

    const std::vector<int16_t> samples = emulatorSystem->takeAudioSamples();
    const size_t frameCount = samples.size() / 2;
    if (frameCount == 0)
        return;

    if (audioSampleBatchCallback) {
        const size_t processedFrames =
            audioSampleBatchCallback(samples.data(), frameCount);
        audioDiagnostics.capture(samples, frameCount, processedFrames);
    } else if (audioSampleCallback) {
        for (size_t frame = 0; frame < frameCount; ++frame)
            audioSampleCallback(samples[frame * 2], samples[frame * 2 + 1]);
        audioDiagnostics.capture(samples, frameCount, frameCount);
    }
}

// While a peer party block is queued, digest it faster than real time:
// step extra guest frames per frontend frame, discarding intermediate
// audio. Presentation resumes at normal speed once the queue drains,
// which is the recovery point after the party phase.
void fastForwardPartyDigestion() {
    if (!emulatorSystem || linkPeer || !peerBlockActive ||
        netpacketPeerByteQueue.empty())
        return;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(6);
    while (peerBlockActive && !netpacketPeerByteQueue.empty() &&
           std::chrono::steady_clock::now() < deadline) {
        // External-clock transfers normally advance from frontend polls.
        // Drain queued clocks here too, once per emulated presentation.
        pairAvailableNetworkByte();
        if (!peerBlockActive || netpacketFailed)
            break;
        const auto step = emulatorSystem->stepForPresentation();
        if (step.reason == LOTUSGB::PresentationReason::CpuFailure) {
            emulationFaulted = true;
            return;
        }
        if (peerBlockActive && !netpacketPeerByteQueue.empty())
            emulatorSystem->takeAudioSamples();
    }
}

} // namespace

extern "C" {

void retro_set_environment(retro_environment_t callback) {
    environmentCallback = callback;
    LOTUSGB::LibretroInternal::invokeCallbackSafely(initializationFaulted, [] {
        if (environmentCallback) {
            // Not a RetroAchievements-supported core: opt out explicitly so
            // the frontend does not unlock achievements with this core.
            const bool supportAchievements = false;
            environmentCallback(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS,
                                const_cast<bool *>(&supportAchievements));
        }
        if (environmentCallback)
            environmentCallback(RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO,
                                const_cast<retro_subsystem_info *>(SUBSYSTEMS));
        if (environmentCallback)
            environmentCallback(RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE,
                                const_cast<retro_netpacket_callback *>(&NETPACKET_CALLBACKS));
    }, [](const char *error) { logMessage(RETRO_LOG_ERROR, error); });
}

void retro_set_video_refresh(retro_video_refresh_t callback) {
    videoRefreshCallback = callback;
}

void retro_set_audio_sample(retro_audio_sample_t callback) {
    audioSampleCallback = callback;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) {
    audioSampleBatchCallback = callback;
}

void retro_set_input_poll(retro_input_poll_t callback) {
    inputPollCallback = callback;
}

void retro_set_input_state(retro_input_state_t callback) {
    inputStateCallback = callback;
}

unsigned retro_api_version(void) {
    return RETRO_API_VERSION;
}

void retro_init(void) {
    if (frontendRumbleState)
        setFrontendRumble(false);
    useXrgb8888 = false;
    logCallback = nullptr;
    frameProblemReported = false;
    emulationFaulted = false;
    initializationFaulted = false;
    netpacketDebugTraceEnabled = false;
    rumbleInterface = {};
    rumbleInterfaceAvailable = false;
    rumbleUnsupportedReported = false;
    LOTUSGB::LibretroInternal::invokeCallbackSafely(initializationFaulted, [] {
        if (!environmentCallback) return;
        retro_log_callback logging{};
        if (environmentCallback(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging)) logCallback = logging.log;
        sensorInterface = {};
        sensorInterfaceAvailable =
            environmentCallback(RETRO_ENVIRONMENT_GET_SENSOR_INTERFACE,
                                &sensorInterface) &&
            sensorInterface.set_sensor_state &&
            sensorInterface.get_sensor_input;
        rumbleInterface = {};
        rumbleInterfaceAvailable =
            environmentCallback(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE,
                                &rumbleInterface) &&
            rumbleInterface.set_rumble_state;
        // Core variables are optional. Unsupported frontends fall back to the
        // header-based default when GET_VARIABLE is unavailable.
        environmentCallback(RETRO_ENVIRONMENT_SET_VARIABLES, const_cast<retro_variable *>(CORE_VARIABLES));
        unsigned pixelFormat = RETRO_PIXEL_FORMAT_XRGB8888;
        useXrgb8888 = environmentCallback(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &pixelFormat);
        environmentCallback(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, INPUT_DESCRIPTORS);
    }, [](const char *error) { logMessage(RETRO_LOG_ERROR, error); });
    emulationFaulted = initializationFaulted;
}

void retro_deinit(void) {
    setFrontendRumble(false);
    disableCartridgeSensor();
    logCallback = nullptr;
    audioDiagnostics.flush();
    emulatorSystem.reset();
    publishWorkRamMap();
    clearLink();
    resetPartyBlockPhase();
    loadedRom.clear();
    loadedBootRom.clear();
    loadedCartridgeHasMbc7 = false;
    sensorInterface = {};
    sensorInterfaceAvailable = false;
    rumbleInterface = {};
    rumbleInterfaceAvailable = false;
    frontendRumbleState = false;
    rumbleUnsupportedReported = false;
    frameProblemReported = false;
    emulationFaulted = false;
}

void retro_get_system_info(retro_system_info *info) {
    if (!info)
        return;
    info->library_name = "LotusGB";
    info->library_version = LOTUS_CORE_VERSION;
    info->valid_extensions = "gb|gbc";
    info->need_fullpath = false;
    info->block_extract = false;
}

void retro_get_system_av_info(retro_system_av_info *info) {
    if (!info)
        return;
    const unsigned width = linkPeer ? 2 * VIDEO_WIDTH : VIDEO_WIDTH;
    info->geometry.base_width = width;
    info->geometry.base_height = VIDEO_HEIGHT;
    info->geometry.max_width = width;
    info->geometry.max_height = VIDEO_HEIGHT;
    info->geometry.aspect_ratio = static_cast<float>(width) / VIDEO_HEIGHT;
    info->timing.fps = DMG_FRAME_RATE;
    info->timing.sample_rate = 48000.0;
}

void retro_set_controller_port_device(unsigned, unsigned) {}

void retro_reset(void) {
    if (initializationFaulted || loadedRom.empty())
        return;
    try {
        const auto saveRam = emulatorSystem
                                 ? emulatorSystem->getSaveRamStorage()
                                 : nullptr;
        const auto saveRtc = emulatorSystem
                                 ? emulatorSystem->getRtcStorage()
                                 : nullptr;
        auto newSystem =
            std::make_unique<GameBoySystem>(loadedRom, loadedHardwareModel,
                saveRam, saveRtc, loadedBootRom);
        if (!linkPeer)
            bindNetworkSerial(*newSystem);
        bindCartridgeRumble(*newSystem);
        bindWorkRamMapRepublish(*newSystem);
        if (linkPeer) {
            auto newPeer = std::make_unique<GameBoySystem>(peerRom, linkPeer->getHardwareModel(),
                linkPeer->getSaveRamStorage(), linkPeer->getRtcStorage(), peerBootRom);
            wireLink(*newSystem, *newPeer);
            linkPeer = std::move(newPeer);
            linkTime = {};
            linkFrameEnd = 0;
        }
        emulatorSystem = std::move(newSystem);
        frameProblemReported = false;
        emulationFaulted = false;
    } catch (const std::exception &error) {
        logMessage(RETRO_LOG_ERROR, error.what());
        emulatorSystem.reset();
    } catch (...) {
        logMessage(RETRO_LOG_ERROR, "Unexpected error resetting the core");
        emulatorSystem.reset();
    }
    publishWorkRamMap();
}

void retro_run(void) {
    if (!emulatorSystem)
        return;
    ++netpacketFrameCount;

    const bool measureNetpacketRun = netpacketConnected;
    const auto runStarted = measureNetpacketRun
                                ? std::chrono::steady_clock::now()
                                : std::chrono::steady_clock::time_point{};
    LOTUSGB::LibretroInternal::invokeCallbackSafely(
        emulationFaulted,
        [] {
            pollInput();
            if (partyClonePending && !linkPeer)
                createPartyClone();
            if (linkPeer) {
                stepLinkFrame();
                renderFrame();
                // Present player 1 audio and drain player 2's PCM each frame.
                linkPeer->takeAudioSamples();
                submitAudio();
                return;
            }
#ifdef LOTUSGB_TEST_FIXED_FRAME_STEP
            // Fixed-duration diagnostic baseline; not the distributed default.
            const auto step = emulatorSystem->stepFrame();
            const bool success = step.success;
            const bool stopped = step.success && !step.frameCompleted;
#else
            const auto step = emulatorSystem->stepForPresentation();
            const bool success = step.reason != LOTUSGB::PresentationReason::CpuFailure;
            const bool stopped = step.reason == LOTUSGB::PresentationReason::CpuStopped;
#endif
            // A bounded Repeat is expected while LCD is off/restarting. It
            // still submits one frame and the PCM generated by actual clocks.
            if (!success || stopped) {
                if (!frameProblemReported) {
                    char message[192];
                    auto registers = emulatorSystem->getCpuRegisters();
                    std::snprintf(message, sizeof(message),
                                  "%s; PC=0x%04X frame_tcycles=%llu",
                                  success
                                      ? "CPU clock stopped before frame completion (STOP)"
                                      : "CPU execution failed before frame completion",
                                  static_cast<unsigned>(registers.getRefPC()),
                                  static_cast<unsigned long long>(step.tCyclesElapsed));
                    logMessage(success ? RETRO_LOG_WARN : RETRO_LOG_ERROR,
                               message);
                }
                frameProblemReported = true;
                if (!success)
                    emulationFaulted = true;
            } else {
                frameProblemReported = false;
            }
            // A peer clock request queued before the guest armed its
            // external port (the peer reached its readiness check
            // first) pairs at this frame boundary even if the
            // frontend's netpacket poll cadence stalls; the pacing
            // gate in pairAvailableNetworkByte keeps it from sampling
            // SB before the main loop queues the real byte.
            if (netpacketStarted && netpacketConnected &&
                !netpacketFailed && netpacketSend)
                pairAvailableNetworkByte();
            stepPartyClone();
            fastForwardPartyDigestion();
            renderFrame();
            submitAudio();
        },
        [](const char *error) {
            char message[256];
            std::snprintf(message, sizeof(message),
                          "Exception during retro_run: %s", error);
            logMessage(RETRO_LOG_ERROR, message);
        });

    if (measureNetpacketRun) {
        const auto runFinished = std::chrono::steady_clock::now();
        const auto runTime = runFinished - runStarted;
        const auto minimumTraceInterval = std::chrono::seconds(1);
        if (runTime >= std::chrono::milliseconds(100) &&
            (netpacketDiagnostics.lastSlowRunLog.time_since_epoch().count() == 0 ||
             runFinished - netpacketDiagnostics.lastSlowRunLog >=
                 minimumTraceInterval)) {
            netpacketDiagnostics.lastSlowRunLog = runFinished;
            char message[256];
            std::snprintf(message, sizeof(message),
                          "Long retro_run during Netpacket session: session_us=%llu elapsed_ms=%llu bytes_sent=%llu "
                          "peer_bytes_received=%llu pending=%u",
                          static_cast<unsigned long long>(netpacketSessionElapsedUs()),
                          static_cast<unsigned long long>(
                              std::chrono::duration_cast<std::chrono::milliseconds>(runTime).count()),
                          static_cast<unsigned long long>(netpacketDiagnostics.bytesSent),
                          static_cast<unsigned long long>(netpacketDiagnostics.peerBytesReceived),
                          netpacketDiagnostics.pendingSequence);
            logMessage(RETRO_LOG_WARN, message);
        }
    }
}

size_t retro_serialize_size(void) {
    return emulatorSystem && !linkPeer ? GameBoySystem::MAX_STATE_SIZE : 0;
}

bool retro_serialize(void *data, size_t size) {
    if (!emulatorSystem || linkPeer || emulationFaulted || !data || size < GameBoySystem::MAX_STATE_SIZE)
        return false;
    // Snapshot failures are recoverable: the running system is not mutated.
    bool snapshotFailed = false;
    return LOTUSGB::LibretroInternal::invokeCallbackSafely(
        snapshotFailed, [&] {
            const auto state = emulatorSystem->saveState();
            std::memset(data, 0, size);
            std::memcpy(data, state.data(), state.size());
        }, [](const char *error) { logMessage(RETRO_LOG_ERROR, error); });
}

bool retro_unserialize(const void *data, size_t size) {
    if (!emulatorSystem || linkPeer || !data)
        return false;
    bool snapshotFailed = false;
    return LOTUSGB::LibretroInternal::invokeCallbackSafely(
        snapshotFailed, [&] {
            emulatorSystem->loadState(data, size);
            publishWorkRamMap();
            setFrontendRumble(emulatorSystem->isCartridgeRumbleActive());
            // A valid snapshot may recover a machine faulted after the save.
            emulationFaulted = false;
            frameProblemReported = false;
        }, [](const char *error) { logMessage(RETRO_LOG_ERROR, error); });
}

void retro_cheat_reset(void) {}

void retro_cheat_set(unsigned, bool, const char *) {}

static bool loadContent(const retro_game_info *game, const retro_game_info *secondGame) {
    if (initializationFaulted) {
        logMessage(RETRO_LOG_ERROR, "Core initialization failed; reinitialize before loading content");
        return false;
    }
    constexpr size_t MINIMUM_ROM_SIZE = 0x150;
    constexpr size_t MAXIMUM_ROM_SIZE = 0x800000;
    if (!game || !game->data || game->size < MINIMUM_ROM_SIZE ||
        game->size > MAXIMUM_ROM_SIZE) {
        logMessage(RETRO_LOG_ERROR, "Missing ROM content or ROM size outside 336 bytes to 8 MiB");
        return false;
    }

    const auto *data = static_cast<const uint8_t *>(game->data);
    try {
        std::vector<uint8_t> rom(data, data + game->size);
        if (!isSupportedRom(rom)) {
            char message[128];
            std::snprintf(message, sizeof(message),
                          "Unsupported cartridge type/ROM size: type=0x%02X bytes=%zu",
                          static_cast<unsigned>(rom[0x147]), rom.size());
            logMessage(RETRO_LOG_ERROR, message);
            return false;
        }
        const auto model = selectHardwareModel(rom);
        std::vector<uint8_t> bootRom = loadOptionalBootRom(model);
        if (model == LOTUSGB::HardwareModel::CgbE)
            logMessage(RETRO_LOG_INFO, (rom[0x143] & 0x80) ? "CGB hardware: native cartridge" : "CGB hardware: monochrome compatibility cartridge");
        std::unique_ptr<GameBoySystem> newSystem =
            std::make_unique<GameBoySystem>(rom, model, nullptr, nullptr, bootRom);
        std::vector<uint8_t> secondRom;
        std::vector<uint8_t> secondBootRom;
        std::unique_ptr<GameBoySystem> secondSystem;
        if (secondGame) {
            if (!secondGame->data || secondGame->size < MINIMUM_ROM_SIZE ||
                secondGame->size > MAXIMUM_ROM_SIZE)
                throw std::invalid_argument("Missing or invalid player 2 ROM size");
            const auto *secondData = static_cast<const uint8_t *>(secondGame->data);
            secondRom.assign(secondData, secondData + secondGame->size);
            if (!isSupportedRom(secondRom))
                throw std::invalid_argument("Unsupported player 2 cartridge");
            const auto secondModel = selectHardwareModel(secondRom);
            secondBootRom = loadOptionalBootRom(secondModel);
            secondSystem = std::make_unique<GameBoySystem>(secondRom, secondModel, nullptr, nullptr, secondBootRom);
            wireLink(*newSystem, *secondSystem);
        } else
            bindNetworkSerial(*newSystem);
        bindCartridgeRumble(*newSystem);
        bindWorkRamMapRepublish(*newSystem);
        const bool hasMbc7Sensor = rom[0x0147] == 0x22;
        disableCartridgeSensor();
        const bool sensorEnabled = hasMbc7Sensor && enableCartridgeSensor();
        if (hasMbc7Sensor && !sensorEnabled)
            logMessage(RETRO_LOG_INFO,
                       "No frontend accelerometer available; MBC7 starts at neutral sensor values");
        loadedHardwareModel = model;
        netpacketDebugTraceEnabled = !secondGame && selectNetpacketDebugTrace();
        partyBlockMode = selectPartyBlockMode();
        partyGeneration =
            secondGame ? 0
                       : LOTUSGB::PartyBlock::isGen1Cartridge(rom) ? 1
                       : LOTUSGB::PartyBlock::isGen2Cartridge(rom) ? 2
                                                                   : 0;
        partyBlockCartridgeGate =
            !secondGame &&
            (LOTUSGB::PartyBlock::isGen2Cartridge(rom) ||
             LOTUSGB::PartyBlock::isGen1Cartridge(rom));
        partyBlockFailed = false;
        resetPartyBlockPhase();
        loadedRom = std::move(rom);
        loadedBootRom = std::move(bootRom);
        emulatorSystem = std::move(newSystem);
        clearLink();
        peerRom = std::move(secondRom);
        peerBootRom = std::move(secondBootRom);
        linkPeer = std::move(secondSystem);
        publishWorkRamMap();
        loadedCartridgeHasMbc7 = hasMbc7Sensor;
        cartridgeSensorEnabled = sensorEnabled;
        invalidSensorValueReported = false;
        frameProblemReported = false;
        emulationFaulted = false;
        if (netpacketDebugTraceEnabled)
            logMessage(RETRO_LOG_INFO,
                       "Netpacket byte DEBUG trace is enabled for this content");
    } catch (const std::exception &error) {
        logMessage(RETRO_LOG_ERROR, error.what());
        return false;
    } catch (...) {
        logMessage(RETRO_LOG_ERROR, "Unexpected error loading cartridge");
        return false;
    }
    return true;
}

bool retro_load_game(const retro_game_info *game) {
    return loadContent(game, nullptr);
}

bool retro_load_game_special(unsigned type, const retro_game_info *games, size_t count) {
    if (type != LINK_SUBSYSTEM || !games || count != 2)
        return false;
    return loadContent(&games[0], &games[1]);
}

void retro_unload_game(void) {
    setFrontendRumble(false);
    disableCartridgeSensor();
    netpacketDebugTraceEnabled = false;
    audioDiagnostics.flush();
    emulatorSystem.reset();
    publishWorkRamMap();
    clearLink();
    resetPartyBlockPhase();
    loadedRom.clear();
    loadedBootRom.clear();
    loadedCartridgeHasMbc7 = false;
    frameProblemReported = false;
    emulationFaulted = false;
}

unsigned retro_get_region(void) {
    return RETRO_REGION_NTSC;
}

void *retro_get_memory_data(unsigned id) {
    if (!emulatorSystem)
        return nullptr;
    if (linkPeer) {
        if (id == LINK_SRAM[0]) return emulatorSystem->getSaveRamData();
        if (id == LINK_RTC[0]) return emulatorSystem->getRtcData();
        if (id == LINK_SRAM[1]) return linkPeer->getSaveRamData();
        if (id == LINK_RTC[1]) return linkPeer->getRtcData();
    }
    if (id == RETRO_MEMORY_SAVE_RAM)
        return emulatorSystem->getSaveRamData();
    if (id == RETRO_MEMORY_RTC)
        return emulatorSystem->getRtcData();
    return nullptr;
}

size_t retro_get_memory_size(unsigned id) {
    if (!emulatorSystem)
        return 0;
    if (linkPeer) {
        if (id == LINK_SRAM[0]) return emulatorSystem->getSaveRamSize();
        if (id == LINK_RTC[0]) return emulatorSystem->getRtcSize();
        if (id == LINK_SRAM[1]) return linkPeer->getSaveRamSize();
        if (id == LINK_RTC[1]) return linkPeer->getRtcSize();
    }
    if (id == RETRO_MEMORY_SAVE_RAM)
        return emulatorSystem->getSaveRamSize();
    if (id == RETRO_MEMORY_RTC)
        return emulatorSystem->getRtcSize();
    return 0;
}

} // extern "C"
