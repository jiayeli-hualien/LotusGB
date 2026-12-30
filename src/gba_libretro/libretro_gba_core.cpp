#include "libretro.h"

// Set by src/core_version.mk from the release tag; next release
// version when a
// build bypasses the Makefiles or has no release version.
#ifndef LOTUS_CORE_VERSION
#define LOTUS_CORE_VERSION "0.3.1"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "gba_system.hpp"

namespace {

using LOTUSGBA::GbaSystem;

constexpr uint64_t GBA_CLOCK_HZ = 16777216;
constexpr double GBA_FPS = static_cast<double>(GBA_CLOCK_HZ) /
                           GbaSystem::CYCLES_PER_FRAME;
constexpr unsigned WIDTH = GbaSystem::SCREEN_WIDTH;
constexpr unsigned HEIGHT = GbaSystem::SCREEN_HEIGHT;
constexpr size_t PIXELS = GbaSystem::PIXEL_COUNT;
constexpr unsigned LINK_SUBSYSTEM = 0x100;
constexpr unsigned LINK_SRAM[] = {0x100, 0x102};
constexpr unsigned LINK_RTC[] = {0x101, 0x103};
const retro_subsystem_memory_info LINK_MEMORY[][2] = {
    {{"srm", LINK_SRAM[0]}, {"rtc", LINK_RTC[0]}},
    {{"srm.2", LINK_SRAM[1]}, {"rtc.2", LINK_RTC[1]}},
};
const retro_subsystem_rom_info LINK_ROMS[] = {
    {"Player 1 GBA ROM", "gba", false, false, true, LINK_MEMORY[0], 2},
    {"Player 2 GBA ROM", "gba", false, false, true, LINK_MEMORY[1], 2},
};
const retro_subsystem_info SUBSYSTEMS[] = {
    {"Game Boy Advance Link (2 Players)", "gba_link_2p", LINK_ROMS, 2, LINK_SUBSYSTEM},
    {},
};

retro_environment_t environmentCallback = nullptr;
retro_log_printf_t logCallback = nullptr;
retro_video_refresh_t videoCallback = nullptr;
retro_audio_sample_t audioCallback = nullptr;
retro_audio_sample_batch_t audioBatchCallback = nullptr;
retro_input_poll_t inputPollCallback = nullptr;
retro_input_state_t inputStateCallback = nullptr;
std::unique_ptr<GbaSystem> gbaSystem;
std::unique_ptr<GbaSystem> linkChild;
retro_memory_descriptor gbaMemoryDescriptors[3]{};
retro_memory_map gbaMemoryMap{gbaMemoryDescriptors, 0};
std::vector<uint8_t> loadedRom;
std::vector<uint8_t> loadedBios;
std::array<uint32_t, 2 * PIXELS> xrgbFrame{};
std::array<uint16_t, 2 * PIXELS> rgb1555Frame{};
bool useXrgb8888 = false;
bool coreFaulted = false;

void updateMemoryMap(GbaSystem *system) {
    if (!environmentCallback)
        return;

    if (!system) {
        gbaMemoryDescriptors[0] = {
            0,
            nullptr,
            0,
            0,
            0xFFFFFFFF,
            0,
            0,
            nullptr,
        };
        gbaMemoryMap.num_descriptors = 1;
        environmentCallback(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &gbaMemoryMap);
        return;
    }

    constexpr uint64_t systemRam = RETRO_MEMDESC_SYSTEM_RAM;
    gbaMemoryDescriptors[0] = {
        systemRam,
        system->getExternalWorkRamData(),
        0,
        0x02000000,
        0xFF000000,
        0x00FC0000,
        system->getExternalWorkRamSize(),
        nullptr,
    };
    gbaMemoryDescriptors[1] = {
        systemRam,
        system->getInternalWorkRamData(),
        0,
        0x03000000,
        0xFF000000,
        0x00FF8000,
        system->getInternalWorkRamSize(),
        nullptr,
    };
    gbaMemoryDescriptors[2] = {
        0,
        nullptr,
        0,
        0,
        0xFFFFFFFF,
        0,
        0,
        nullptr,
    };
    gbaMemoryMap.num_descriptors = 3;
    environmentCallback(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &gbaMemoryMap);
}

enum class BiosStartupMode {
    Automatic,
    RequireExternal,
    SkipExternal,
};

constexpr const char *BIOS_MODE_OPTION = "lotusgba_bios_mode";
constexpr const char *LINK_DEVICE_OPTION = "lotusgba_link_device";
constexpr const char *ALLOW_UNVERIFIED_OPTION =
    "lotusgba_allow_unverified_cartridges";
enum class LinkDevice : uint8_t { WirelessAdapter, LinkCable };
LinkDevice loadedLinkDevice = LinkDevice::LinkCable;
bool loadedAllowUnverified = false;

void registerCoreOptions() {
    if (!environmentCallback)
        return;
    // Keep persisted values stable for existing configs and headless runners.
    // Older frontends display the raw values through SET_VARIABLES below.
    unsigned version = 0;
    if (environmentCallback(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version) && version >= 1) {
        static retro_core_option_definition definitions[] = {
            {BIOS_MODE_OPTION, "GBA BIOS startup (restart content to apply)", nullptr,
             {{"Automatic", nullptr}, {"Use BIOS", nullptr}, {"Skip BIOS", nullptr}}, "Automatic"},
            {LINK_DEVICE_OPTION, "Link device (restart content to apply)",
             "Both players must use the same device. Choose Wireless Adapter Only for wireless play.",
             {{"Link Cable", nullptr}, {"Wireless Adapter", "Wireless Adapter Only"}}, "Link Cable"},
            {ALLOW_UNVERIFIED_OPTION,
             "Allow unverified cartridges (restart content to apply)",
             "Experimental: lets recognized but unverified cartridges (currently Japanese Gen 3) attempt link play. Both players must enable it. Unverified pairings are not supported; back up your save and use at your own risk.",
             {{"Disabled", nullptr}, {"Enabled", nullptr}}, "Disabled"},
            {},
        };
        if (environmentCallback(RETRO_ENVIRONMENT_SET_CORE_OPTIONS, definitions))
            return;
    }
    retro_variable options[] = {
        {BIOS_MODE_OPTION,
         "GBA BIOS startup (restart content to apply); Automatic|Use BIOS|Skip BIOS"},
        {LINK_DEVICE_OPTION,
         "Link device (restart content to apply); Link Cable|Wireless Adapter"},
        {ALLOW_UNVERIFIED_OPTION,
         "Allow unverified cartridges (restart content to apply); Disabled|Enabled"},
        {nullptr, nullptr},
    };
    environmentCallback(RETRO_ENVIRONMENT_SET_VARIABLES, options);
}

void logMessage(retro_log_level level, const char *message) {
    if (logCallback)
        logCallback(level, "[LotusGBA] %s\n", message);
    else
        std::fprintf(stderr, "[LotusGBA] %s\n", message);
}

BiosStartupMode readBiosStartupMode() {
    if (!environmentCallback)
        return BiosStartupMode::Automatic;

    retro_variable option{BIOS_MODE_OPTION, nullptr};
    if (!environmentCallback(RETRO_ENVIRONMENT_GET_VARIABLE, &option) ||
        !option.value || std::string(option.value) == "Automatic")
        return BiosStartupMode::Automatic;
    if (std::string(option.value) == "Use BIOS")
        return BiosStartupMode::RequireExternal;
    if (std::string(option.value) == "Skip BIOS")
        return BiosStartupMode::SkipExternal;

    logMessage(RETRO_LOG_WARN,
               "Unknown BIOS startup option; using Automatic mode");
    return BiosStartupMode::Automatic;
}

LinkDevice readLinkDevice() {
    retro_variable option{LINK_DEVICE_OPTION, nullptr};
    if (!environmentCallback || !environmentCallback(RETRO_ENVIRONMENT_GET_VARIABLE, &option) ||
        !option.value || std::string(option.value) == "Link Cable")
        return LinkDevice::LinkCable;
    if (std::string(option.value) == "Wireless Adapter")
        return LinkDevice::WirelessAdapter;
    throw std::runtime_error("Unknown GBA link device option");
}

bool readAllowUnverified() {
    retro_variable option{ALLOW_UNVERIFIED_OPTION, nullptr};
    if (!environmentCallback || !environmentCallback(RETRO_ENVIRONMENT_GET_VARIABLE, &option) ||
        !option.value || std::string(option.value) == "Disabled")
        return false;
    if (std::string(option.value) == "Enabled")
        return true;
    logMessage(RETRO_LOG_WARN,
               "Unknown unverified-cartridge option; keeping it disabled");
    return false;
}

std::vector<uint8_t> loadBios(BiosStartupMode mode) {
    if (mode == BiosStartupMode::SkipExternal) {
        logMessage(RETRO_LOG_INFO,
                   "Skipping external BIOS; using initialized HLE cartridge startup");
        return {};
    }

    if (!environmentCallback) {
        if (mode == BiosStartupMode::RequireExternal)
            throw std::runtime_error(
                "GBA BIOS startup is set to Use BIOS, but RetroArch has no system directory");
        logMessage(RETRO_LOG_INFO,
                   "No RetroArch system directory; using HLE BIOS startup");
        return {};
    }

    const char *systemDirectory = nullptr;
    if (!environmentCallback(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY,
                             &systemDirectory) ||
        !systemDirectory || systemDirectory[0] == '\0') {
        if (mode == BiosStartupMode::RequireExternal)
            throw std::runtime_error(
                "GBA BIOS startup is set to Use BIOS, but RetroArch has no system directory");
        logMessage(RETRO_LOG_INFO,
                   "No RetroArch system directory; using HLE BIOS startup");
        return {};
    }

    const std::filesystem::path directory(systemDirectory);
    constexpr const char *filenames[] = {"gba_bios.bin", "bios.bin"};
    for (const char *filename : filenames) {
        const auto path = directory / filename;
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            std::error_code error;
            const bool exists = std::filesystem::exists(path, error);
            if (error)
                throw std::runtime_error("Could not inspect GBA BIOS path: " +
                                         path.string() + ": " + error.message());
            if (exists)
                throw std::runtime_error("Could not read GBA BIOS: " +
                                         path.string());
            continue;
        }

        std::vector<uint8_t> bios(std::istreambuf_iterator<char>(file), {});
        if (file.bad())
            throw std::runtime_error("Error while reading GBA BIOS: " +
                                     path.string());
        if (bios.size() != 0x4000)
            throw std::runtime_error("GBA BIOS must be exactly 16 KiB: " +
                                     path.string());

        const std::string message = "Using GBA BIOS: " + path.string();
        logMessage(RETRO_LOG_INFO, message.c_str());
        return bios;
    }

    if (mode == BiosStartupMode::RequireExternal)
        throw std::runtime_error(
            "GBA BIOS startup is set to Use BIOS, but gba_bios.bin or bios.bin was not found");
    logMessage(RETRO_LOG_INFO,
               "No GBA BIOS found; using HLE BIOS startup");
    return {};
}

uint32_t expand5(uint32_t value) {
    value &= 31;
    return (value << 3) | (value >> 2);
}

void submitVideo() {
    if (!videoCallback || !gbaSystem)
        return;
    const unsigned width = linkChild ? 2 * WIDTH : WIDTH;
    const auto draw = [width](const GbaSystem &source, unsigned screenOffset) {
        const auto &pixels = source.completedFrameBuffer();
        for (unsigned y = 0; y < HEIGHT; ++y) {
            for (unsigned x = 0; x < WIDTH; ++x) {
                const uint16_t color = pixels[y * WIDTH + x];
                const size_t destination = y * width + x + screenOffset;
                if (useXrgb8888) {
                    const uint32_t red = expand5(color);
                    const uint32_t green = expand5(color >> 5);
                    const uint32_t blue = expand5(color >> 10);
                    xrgbFrame[destination] = (red << 16) | (green << 8) | blue;
                } else {
                    const uint16_t red = color & 0x1F;
                    const uint16_t green = (color >> 5) & 0x1F;
                    const uint16_t blue = (color >> 10) & 0x1F;
                    rgb1555Frame[destination] =
                        static_cast<uint16_t>((red << 10) | (green << 5) | blue);
                }
            }
        }
    };
    draw(*gbaSystem, 0);
    if (linkChild)
        draw(*linkChild, WIDTH);
    if (useXrgb8888)
        videoCallback(xrgbFrame.data(), width, HEIGHT, width * sizeof(uint32_t));
    else
        videoCallback(rgb1555Frame.data(), width, HEIGHT, width * sizeof(uint16_t));
}

void submitAudio() {
    if (!gbaSystem)
        return;
    // Keep player 1 audible and drain player 2's queue each frame.
    if (linkChild)
        linkChild->takeAudioSamples();
    const std::vector<int16_t> samples = gbaSystem->takeAudioSamples();
    const size_t frames = samples.size() / 2;
    if (audioBatchCallback) {
        audioBatchCallback(samples.data(), frames);
    } else if (audioCallback) {
        for (size_t i = 0; i < frames; ++i)
            audioCallback(samples[i * 2], samples[i * 2 + 1]);
    }
}

uint16_t readPressedButtons(unsigned port) {
    if (!inputStateCallback)
        return 0;
    struct Binding {
        unsigned retroId;
        uint16_t gbaMask;
    };
    constexpr Binding bindings[] = {
        {RETRO_DEVICE_ID_JOYPAD_A, 1u << 0},
        {RETRO_DEVICE_ID_JOYPAD_B, 1u << 1},
        {RETRO_DEVICE_ID_JOYPAD_SELECT, 1u << 2},
        {RETRO_DEVICE_ID_JOYPAD_START, 1u << 3},
        {RETRO_DEVICE_ID_JOYPAD_RIGHT, 1u << 4},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, 1u << 5},
        {RETRO_DEVICE_ID_JOYPAD_UP, 1u << 6},
        {RETRO_DEVICE_ID_JOYPAD_DOWN, 1u << 7},
        {RETRO_DEVICE_ID_JOYPAD_R, 1u << 8},
        {RETRO_DEVICE_ID_JOYPAD_L, 1u << 9},
    };
    uint16_t pressed = 0;
    for (const Binding &binding : bindings) {
        if (inputStateCallback(port, RETRO_DEVICE_JOYPAD, 0, binding.retroId))
            pressed |= binding.gbaMask;
    }
    return pressed;
}

constexpr char NETPACKET_PROTOCOL_VERSION[] = "LotusGBA-pokemon-link-v16";
constexpr uint8_t PACKET_MAGIC[] = {'L', 'G', 'B', 'A'};
enum class PacketType : uint8_t {
    Startup, Ready, TransferStart, TransferWord, FrameProgress, DataBlock,
    RfuAdvertisement, RfuConnectionRequest, RfuConnectionResult, RfuData,
    RfuDataAccepted, RfuDisconnect, DataBlockAccepted
};

// RFU data retains a bounded immutable pipeline. Transport credits mean
// adapter admission, not peer or game completion; neither kind of credit
// synthesizes a guest NI ACK.
constexpr size_t RFU_DATA_WINDOW = LOTUSGBA::GbaRfuDataChannel::MAX_QUEUED_MESSAGES;
constexpr size_t DATA_BLOCK_WINDOW = 32;
constexpr uint64_t POKEMON_EMERALD_US_ROM_FINGERPRINT = 0xf2380811e03f0662ull;
constexpr size_t EMERALD_LINK_TRACE_CAPACITY = 48;

void pollActiveLink();
void clearRfuSendWindow();

struct RemoteNetplay {
    retro_netpacket_send_t send = nullptr;
    retro_netpacket_poll_receive_t pollReceive = nullptr;
    uint16_t localId = 0;
    uint16_t peerId = 0;
    bool connected = false;
    bool failed = false;
    bool sentStartup = false;
    bool receivedStartup = false;
    bool linkConfigured = false;
    bool rfuConfigured = false;
    bool peerReadyKnown = false;
    bool peerReady = false;
    bool localReadyKnown = false;
    bool localReady = false;
    int64_t epoch = 0;
    size_t peerSaveSize = 0;
    size_t peerRtcSize = 0;
    uint64_t peerReadyFrame = 0;
    uint64_t peerFrame = 0;
    bool sioStateKnown = false;
    uint16_t lastSioControl = 0;
    uint16_t lastSioRc = 0;
    std::deque<uint32_t> inFlightRfuData;
    std::deque<uint32_t> inFlightDataBlocks;
    struct DeferredRfuData {
        uint32_t sequence;
        uint8_t payloadBytes;
        std::vector<uint32_t> frameWords;
    };
    std::deque<DeferredRfuData> deferredRfuData;
    uint32_t expectedRfuDataAccepted = 1;
    struct DeferredDataBlock {
        uint32_t sequence;
        GbaSystem::MultiplayerDataWords words;
        uint16_t checksum;
    };
    std::deque<DeferredDataBlock> deferredDataBlocks;
    uint32_t expectedDataBlockAccepted = 1;
    unsigned sioStateLogCount = 0;
    uint64_t packetsSent = 0;
    uint64_t bytesSent = 0;
    uint64_t packetsReceived = 0;
    uint64_t bytesReceived = 0;
    uint64_t transferStartsSent = 0;
    uint64_t transferStartsReceived = 0;
    uint64_t transferWordsSent = 0;
    uint64_t transferWordsReceived = 0;
    uint64_t dataBlocksSent = 0;
    uint64_t dataBlocksReceived = 0;
    uint64_t rfuMessagesSent = 0;
    uint64_t rfuMessagesReceived = 0;
    std::chrono::steady_clock::time_point guestFrameMeasurementStart{};
    bool guestFrameMeasurementStarted = false;
    std::chrono::steady_clock::time_point guestFpsWindowStart{};
    uint64_t guestFpsWindowFrameStart = 0;
    bool guestFpsWindowStarted = false;
    bool statisticsLogged = false;
    struct EmeraldLinkTraceSample {
        uint64_t guestFrame = 0;
        uint64_t guestCycles = 0;
        uint64_t sioTransfers = 0;
        uint32_t linkStatus = 0;
        uint32_t errorBufferStatus = 0;
        uint32_t linkHeader = 0;
        uint32_t linkCounters = 0;
        uint32_t linkErrors = 0;
        uint32_t callback2 = 0;
        uint16_t sioControl = 0;
        uint16_t sioSend = 0;
        uint16_t sioMulti0 = 0;
        uint16_t sioMulti1 = 0;
        uint16_t remoteCommand = 0;
        uint8_t errorOccurred = 0;
        uint8_t lastRecvQueue = 0;
        uint8_t lastSendQueue = 0;
        uint8_t disconnected = 0;
        uint8_t vblanksWithoutSerial = 0;
        uint8_t mainState = 0;
        uint16_t linkPlayerWaitTimer = 0;
        uint8_t linkPlayerWaitActive = 0;
        uint8_t receivedLinkPlayers = 0;
        uint8_t savedLinkPlayerCount = 0;
        uint8_t bufferedActive = 0;
    };
    std::array<EmeraldLinkTraceSample, EMERALD_LINK_TRACE_CAPACITY>
        emeraldLinkTrace{};
    size_t emeraldLinkTraceNext = 0;
    size_t emeraldLinkTraceSize = 0;
    bool emeraldTraceEligibilityKnown = false;
    bool emeraldTraceEligible = false;
    bool emeraldTraceDumped = false;
    bool emeraldPreCloseErrorLogged = false;
    uint32_t emeraldLastLinkPhase = 0xFFFFFFFF;
    unsigned emeraldPhaseLogCount = 0;

    bool host() const { return localId == 0; }
};

RemoteNetplay net;

void logRemoteSioState() {
    if (!net.linkConfigured || !gbaSystem)
        return;
    constexpr uint32_t SIOCNT = 0x04000128;
    constexpr uint32_t RCNT = 0x04000134;
    const uint16_t control = gbaSystem->read16(SIOCNT);
    const uint16_t rc = gbaSystem->read16(RCNT);
    if (net.sioStateKnown && control == net.lastSioControl &&
        rc == net.lastSioRc)
        return;
    net.sioStateKnown = true;
    net.lastSioControl = control;
    net.lastSioRc = rc;
    if (net.sioStateLogCount++ >= 128)
        return;
    char message[160];
    std::snprintf(message, sizeof(message),
                  "GBA Netplay SIO state: mode=%u SIOCNT=%04X RCNT=%04X data=%08X send=%04X",
                  (control >> 12) & 3, control, rc,
                  gbaSystem->read32(0x04000120),
                  gbaSystem->read16(0x0400012A));
    logMessage(RETRO_LOG_INFO, message);
}

void logRemoteGuestFrameRate() {
    if (!net.linkConfigured || net.failed || !gbaSystem)
        return;
    const auto now = std::chrono::steady_clock::now();
    if (!net.guestFpsWindowStarted) {
        net.guestFpsWindowStart = now;
        net.guestFpsWindowFrameStart = gbaSystem->remoteGuestFrameCount();
        net.guestFpsWindowStarted = true;
        return;
    }
    const double elapsed = std::chrono::duration<double>(
        now - net.guestFpsWindowStart).count();
    if (elapsed < 5.0)
        return;
    const uint64_t frames = gbaSystem->remoteGuestFrameCount() -
                            net.guestFpsWindowFrameStart;
    char message[160];
    std::snprintf(message, sizeof(message),
                  "GBA Netplay guest throughput: frames=%llu seconds=%.2f fps=%.2f",
                  static_cast<unsigned long long>(frames), elapsed,
                  static_cast<double>(frames) / elapsed);
    logMessage(RETRO_LOG_INFO, message);
    net.guestFpsWindowStart = now;
    net.guestFpsWindowFrameStart = gbaSystem->remoteGuestFrameCount();
}

using namespace LOTUSGBA::PokemonLink;

uint64_t cartridgeIdentity() {
    return LOTUSGBA::PokemonLink::cartridgeIdentity(loadedRom);
}

void logEmeraldLinkErrorTrace() {
    if (!net.linkConfigured || net.rfuConfigured || !gbaSystem ||
        net.emeraldTraceDumped)
        return;
    if (!net.emeraldTraceEligibilityKnown) {
        net.emeraldTraceEligible =
            romFingerprint(loadedRom) == POKEMON_EMERALD_US_ROM_FINGERPRINT;
        net.emeraldTraceEligibilityKnown = true;
        if (net.emeraldTraceEligible)
            logMessage(RETRO_LOG_INFO,
                       "GBA Emerald cable diagnostic enabled for matching US ROM");
    }
    if (!net.emeraldTraceEligible)
        return;

    // Addresses come from the matching English Emerald symbol map. The ROM
    // fingerprint gate above prevents interpreting unrelated games' RAM.
    constexpr uint32_t LINK_STATUS = 0x030030E0;
    constexpr uint32_t LINK_ERROR_OCCURRED = 0x0300306C;
    constexpr uint32_t LINK_ERROR_BUFFER = 0x02022B00;
    constexpr uint32_t LINK_STRUCT = 0x03003170;
    constexpr uint32_t VBLANKS_WITHOUT_SERIAL = 0x03000D6C;
    constexpr uint32_t MAIN_CALLBACK2 = 0x030022C4;
    constexpr uint32_t MAIN_STATE = 0x030026F8;
    constexpr uint32_t RECV_COMMANDS = 0x03003090;
    constexpr uint32_t SIOCNT = 0x04000128;
    constexpr uint32_t SIOMLT_SEND = 0x0400012A;
    constexpr uint32_t SIOMULTI0 = 0x04000120;
    constexpr uint32_t TASKS = 0x03005E00;
    constexpr uint32_t WAIT_FOR_LINK_PLAYERS = 0x080B3A30;

    auto &sample = net.emeraldLinkTrace[net.emeraldLinkTraceNext];
    sample.guestFrame = gbaSystem->remoteGuestFrameCount();
    sample.guestCycles = gbaSystem->emulatedCycles();
    sample.sioTransfers = gbaSystem->remoteSioTransferCount();
    sample.linkStatus = gbaSystem->read32(LINK_STATUS);
    sample.errorBufferStatus = gbaSystem->read32(LINK_ERROR_BUFFER);
    sample.linkHeader = gbaSystem->read32(LINK_STRUCT);
    sample.linkCounters = gbaSystem->read32(LINK_STRUCT + 0x0C);
    sample.linkErrors = gbaSystem->read32(LINK_STRUCT + 0x10);
    sample.callback2 = gbaSystem->read32(MAIN_CALLBACK2) & ~uint32_t{1};
    sample.sioControl = gbaSystem->read16(SIOCNT);
    sample.sioSend = gbaSystem->read16(SIOMLT_SEND);
    sample.sioMulti0 = gbaSystem->read16(SIOMULTI0);
    sample.sioMulti1 = gbaSystem->read16(SIOMULTI0 + 2);
    sample.errorOccurred = gbaSystem->read8(LINK_ERROR_OCCURRED);
    sample.lastRecvQueue = gbaSystem->read8(LINK_ERROR_BUFFER + 4);
    sample.lastSendQueue = gbaSystem->read8(LINK_ERROR_BUFFER + 5);
    sample.disconnected = gbaSystem->read8(LINK_ERROR_BUFFER + 6);
    sample.vblanksWithoutSerial = gbaSystem->read8(VBLANKS_WITHOUT_SERIAL);
    sample.mainState = gbaSystem->read8(MAIN_STATE);
    sample.bufferedActive = gbaSystem->remoteMultiplayerBufferedProtocolActive();
    sample.receivedLinkPlayers = gbaSystem->read8(0x03003124);
    sample.savedLinkPlayerCount = gbaSystem->read8(0x03003100);
    sample.linkPlayerWaitActive = 0;
    sample.linkPlayerWaitTimer = 0;
    // The matched ROM has 16 tasks of 40 bytes; data[0] at offset 8 is
    // Task_WaitForLinkPlayerConnection's update counter. This is read-only.
    for (uint32_t task = 0; task < 16; ++task) {
        const uint32_t address = TASKS + task * 40;
        if (gbaSystem->read8(address + 4) &&
            (gbaSystem->read32(address) & ~uint32_t{1}) == WAIT_FOR_LINK_PLAYERS) {
            sample.linkPlayerWaitActive = 1;
            sample.linkPlayerWaitTimer = gbaSystem->read16(address + 8);
            break;
        }
    }
    const uint32_t phase = ((sample.linkHeader >> 8) & 0xFFu) |
        ((sample.linkHeader >> 16) & 0xFF00u) |
        (static_cast<uint32_t>(sample.bufferedActive) << 16) |
        (static_cast<uint32_t>(sample.linkPlayerWaitActive) << 17);
    if (phase != net.emeraldLastLinkPhase) {
        net.emeraldLastLinkPhase = phase;
        if (net.emeraldPhaseLogCount++ < 160) {
            char message[256];
            std::snprintf(message, sizeof(message),
                "GBA Emerald phase: role=%s frame=%llu sio_tx=%llu state=%u players=%u buffered=%u wait_active=%u wait_timer=%u received_players=%u",
                net.host() ? "netplay-host" : "netplay-client",
                static_cast<unsigned long long>(sample.guestFrame),
                static_cast<unsigned long long>(sample.sioTransfers),
                static_cast<unsigned>((sample.linkHeader >> 8) & 0xFF),
                static_cast<unsigned>(sample.linkHeader >> 24),
                static_cast<unsigned>(sample.bufferedActive),
                static_cast<unsigned>(sample.linkPlayerWaitActive),
                static_cast<unsigned>(sample.linkPlayerWaitTimer),
                static_cast<unsigned>(sample.receivedLinkPlayers));
            logMessage(RETRO_LOG_INFO, message);
        }
    }
    const uint8_t localId = static_cast<uint8_t>(sample.linkHeader >> 16);
    if (localId < 2)
        sample.remoteCommand = gbaSystem->read16(
            RECV_COMMANDS + ((1u - localId) * 0x10));

    net.emeraldLinkTraceNext =
        (net.emeraldLinkTraceNext + 1) % EMERALD_LINK_TRACE_CAPACITY;
    net.emeraldLinkTraceSize = std::min(
        net.emeraldLinkTraceSize + 1, EMERALD_LINK_TRACE_CAPACITY);

    const uint32_t guestErrorBits = (sample.linkStatus >> 12) & 0x7F;
    const uint32_t savedErrorBits = (sample.errorBufferStatus >> 12) & 0x7F;
    const bool onLinkErrorScreen = sample.callback2 == 0x0800AF30 ||
                                   sample.callback2 == 0x0800B1A0;
    if (guestErrorBits == 0 && savedErrorBits == 0 &&
        !sample.errorOccurred && !onLinkErrorScreen)
        return;

    char header[192];
    std::snprintf(header, sizeof(header),
                  "GBA Emerald cable error trace: role=%s live=%u saved=%u gLinkErrorOccurred=%u callback2=%08X",
                  net.host() ? "netplay-host" : "netplay-client",
                  static_cast<unsigned>(guestErrorBits),
                  static_cast<unsigned>(savedErrorBits),
                  static_cast<unsigned>(sample.errorOccurred),
                  static_cast<unsigned>(sample.callback2));
    logMessage(RETRO_LOG_ERROR, header);

    const size_t first = (net.emeraldLinkTraceNext + EMERALD_LINK_TRACE_CAPACITY -
                          net.emeraldLinkTraceSize) % EMERALD_LINK_TRACE_CAPACITY;
    for (size_t index = 0; index < net.emeraldLinkTraceSize; ++index) {
        const auto &entry = net.emeraldLinkTrace[
            (first + index) % EMERALD_LINK_TRACE_CAPACITY];
        const uint8_t master = static_cast<uint8_t>(entry.linkHeader);
        const uint8_t state = static_cast<uint8_t>(entry.linkHeader >> 8);
        const uint8_t local = static_cast<uint8_t>(entry.linkHeader >> 16);
        const uint8_t players = static_cast<uint8_t>(entry.linkHeader >> 24);
        const uint8_t serialInterrupts = static_cast<uint8_t>(entry.linkCounters >> 8);
        const uint8_t hardwareError = static_cast<uint8_t>(entry.linkErrors);
        const uint8_t badChecksum = static_cast<uint8_t>(entry.linkErrors >> 8);
        const uint8_t queueFull = static_cast<uint8_t>(entry.linkErrors >> 16);
        const uint8_t lag = static_cast<uint8_t>(entry.linkErrors >> 24);
        char line[480];
        std::snprintf(line, sizeof(line),
                      "Emerald trace: frame=%llu cycles=%llu sio_tx=%llu status=%08X errbuf=%08X flags=%02X/%02X/%02X/%02X master=%u state=%u id=%u players=%u irq_count=%d no_serial_vblanks=%u cmd=%04X siocnt=%04X send=%04X multi=%04X/%04X q=%u/%u/%u callback2=%08X main_state=%u wait_active=%u wait_timer=%u received_players=%u saved_players=%u",
                      static_cast<unsigned long long>(entry.guestFrame),
                      static_cast<unsigned long long>(entry.guestCycles),
                      static_cast<unsigned long long>(entry.sioTransfers),
                      static_cast<unsigned>(entry.linkStatus),
                      static_cast<unsigned>(entry.errorBufferStatus),
                      static_cast<unsigned>(hardwareError),
                      static_cast<unsigned>(badChecksum),
                      static_cast<unsigned>(queueFull),
                      static_cast<unsigned>(lag),
                      static_cast<unsigned>(master),
                      static_cast<unsigned>(state),
                      static_cast<unsigned>(local),
                      static_cast<unsigned>(players),
                      static_cast<int8_t>(serialInterrupts),
                      static_cast<unsigned>(entry.vblanksWithoutSerial),
                      static_cast<unsigned>(entry.remoteCommand),
                      static_cast<unsigned>(entry.sioControl),
                      static_cast<unsigned>(entry.sioSend),
                      static_cast<unsigned>(entry.sioMulti0),
                      static_cast<unsigned>(entry.sioMulti1),
                      static_cast<unsigned>(entry.lastRecvQueue),
                      static_cast<unsigned>(entry.lastSendQueue),
                      static_cast<unsigned>(entry.disconnected),
                      static_cast<unsigned>(entry.callback2),
                      static_cast<unsigned>(entry.mainState),
                      static_cast<unsigned>(entry.linkPlayerWaitActive),
                      static_cast<unsigned>(entry.linkPlayerWaitTimer),
                      static_cast<unsigned>(entry.receivedLinkPlayers),
                      static_cast<unsigned>(entry.savedLinkPlayerCount));
        logMessage(RETRO_LOG_ERROR, line);
    }
    net.emeraldTraceDumped = true;
}

void appendInteger(std::vector<uint8_t> &packet, uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i)
        packet.push_back(static_cast<uint8_t>(value >> (i * 8)));
}

uint64_t readInteger(const uint8_t *data, unsigned bytes) {
    uint64_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= uint64_t{data[i]} << (i * 8);
    return value;
}

std::vector<uint8_t> makePacket(PacketType type) {
    return {PACKET_MAGIC[0], PACKET_MAGIC[1], PACKET_MAGIC[2],
            PACKET_MAGIC[3], static_cast<uint8_t>(type)};
}

void sendPacket(const std::vector<uint8_t> &packet) {
    if (!net.send || !net.connected)
        throw std::runtime_error("GBA Netplay packet sender is not connected");
    net.send(RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT,
             packet.data(), packet.size(), net.peerId);
    ++net.packetsSent;
    net.bytesSent += packet.size();
    if (packet.size() > 4) {
        switch (static_cast<PacketType>(packet[4])) {
        case PacketType::TransferStart: ++net.transferStartsSent; break;
        case PacketType::TransferWord: ++net.transferWordsSent; break;
        case PacketType::DataBlock: ++net.dataBlocksSent; break;
        case PacketType::DataBlockAccepted: break;
        case PacketType::RfuAdvertisement:
        case PacketType::RfuConnectionRequest:
        case PacketType::RfuConnectionResult:
        case PacketType::RfuData: {
            ++net.rfuMessagesSent;
            if (net.rfuMessagesSent <= 32 || net.rfuMessagesSent % 256 == 0) {
                char message[128];
                std::snprintf(message, sizeof(message),
                              "GBA Netplay RFU packet sent: type=%u size=%zu count=%llu",
                              packet[4], packet.size(),
                              static_cast<unsigned long long>(net.rfuMessagesSent));
                logMessage(RETRO_LOG_INFO, message);
            }
            break;
        }
        default: break;
        }
    }
}

void logNetplayStatistics(const char *event) {
    if (net.statisticsLogged ||
        (net.packetsSent == 0 && net.packetsReceived == 0))
        return;
    net.statisticsLogged = true;
    const uint64_t guestFrames = gbaSystem
        ? gbaSystem->remoteGuestFrameCount() : 0;
    double guestFps = 0.0;
    if (net.guestFrameMeasurementStarted) {
        const auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() -
            net.guestFrameMeasurementStart).count();
        if (elapsed > 0.0)
            guestFps = static_cast<double>(guestFrames) / elapsed;
    }
    char message[512];
    std::snprintf(
        message, sizeof(message),
        "GBA Netplay statistics (%s, %s): guest_frames=%llu guest_fps=%.2f packets_tx=%llu bytes_tx=%llu packets_rx=%llu bytes_rx=%llu sio_start_tx=%llu sio_start_rx=%llu sio_word_tx=%llu sio_word_rx=%llu data_blocks_tx=%llu data_blocks_rx=%llu",
        event, net.host() ? "host" : "client",
        static_cast<unsigned long long>(guestFrames), guestFps,
        static_cast<unsigned long long>(net.packetsSent),
        static_cast<unsigned long long>(net.bytesSent),
        static_cast<unsigned long long>(net.packetsReceived),
        static_cast<unsigned long long>(net.bytesReceived),
        static_cast<unsigned long long>(net.transferStartsSent),
        static_cast<unsigned long long>(net.transferStartsReceived),
        static_cast<unsigned long long>(net.transferWordsSent),
        static_cast<unsigned long long>(net.transferWordsReceived),
        static_cast<unsigned long long>(net.dataBlocksSent),
        static_cast<unsigned long long>(net.dataBlocksReceived));
    logMessage(RETRO_LOG_INFO, message);
}

void failNetplay(const char *reason) {
    if (net.failed)
        return;
    net.failed = true;
    logMessage(RETRO_LOG_ERROR, reason);
    logNetplayStatistics("failed");
    if (net.rfuConfigured && gbaSystem)
        gbaSystem->disconnectRemoteRfuLink();
    else if (net.linkConfigured && gbaSystem)
        gbaSystem->setRemoteMultiplayerConnected(false);
}

void sendStartup() {
    const auto save = gbaSystem->getSaveRamStorage();
    const auto rtc = gbaSystem->getRtcStorage();
    auto packet = makePacket(PacketType::Startup);
    appendInteger(packet, cartridgeIdentity(), 8);
    appendInteger(packet, static_cast<uint64_t>(net.epoch), 8);
    appendInteger(packet, save ? save->size() : 0, 4);
    appendInteger(packet, rtc ? rtc->size() : 0, 1);
    packet.push_back(static_cast<uint8_t>(loadedLinkDevice));
    sendPacket(packet);
    net.sentStartup = true;
}

// Cartridge classification is one profile table keyed by cartridge
// identity. Compatibility and error-message logic judge profile fields
// only; adding a game or language is a table row, not new predicates.
// Unknown cartridges have no profile (nullptr) and cannot link except
// against an identical identity, as before.
enum class CartridgeLanguage { English, Japanese };
enum class CartridgeFamily { Hoenn, Kanto };

struct CartridgeProfile {
    uint64_t identity;
    const char *name;
    CartridgeLanguage language;
    CartridgeFamily family;
    bool wireless;   // original game supports the Wireless Adapter
    bool needsOptIn; // unverified; requires Allow unverified cartridges
};

// English Ruby/Sapphire identities are whole-ROM fingerprints, one per
// revision. English FireRed/LeafGreen Rev 1 and the Japanese profiles
// use canonical header identities from gba_system.hpp (game code in the
// row comment); their numeric values are part of the startup protocol
// and must not change.
constexpr uint64_t RUBY_US_REV0 = 0xcff61b38c824bd22ull;
constexpr uint64_t SAPPHIRE_US_REV0 = 0xfc62ecce9a06f5d8ull;
constexpr uint64_t RUBY_EN_REV1 = 0x6253154425543409ull;
constexpr uint64_t RUBY_EN_REV2 = 0x519b296bb6175813ull;
constexpr uint64_t SAPPHIRE_EN_REV1 = 0x9a9b1d57395d72d0ull;
constexpr uint64_t SAPPHIRE_EN_REV2 = 0xadcf097637292a76ull;

constexpr uint32_t fourcc(const char (&code)[5]) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(code[0])) << 24) |
        (static_cast<uint32_t>(static_cast<uint8_t>(code[1])) << 16) |
        (static_cast<uint32_t>(static_cast<uint8_t>(code[2])) << 8) |
        static_cast<uint32_t>(static_cast<uint8_t>(code[3]));
}

// Japanese canonical identities are synthetic values, not fourcc-packed,
// so map the game code to the existing constant instead of deriving a
// new numeric identity from the code.
constexpr uint64_t japaneseProfileIdentity(const char (&code)[5]) {
    return fourcc(code) == fourcc("AXVJ") ? RUBY_JP
        : fourcc(code) == fourcc("AXPJ") ? SAPPHIRE_JP
        : fourcc(code) == fourcc("BPEJ") ? EMERALD_JP
        : fourcc(code) == fourcc("BPRJ") ? FIRERED_JP
        : fourcc(code) == fourcc("BPGJ") ? LEAFGREEN_JP
                                          : 0;
}

constexpr CartridgeProfile CARTRIDGE_PROFILES[] = {
    // English Hoenn: Ruby/Sapphire have no Wireless Adapter support.
    {RUBY_US_REV0, "English Ruby/Sapphire",
     CartridgeLanguage::English, CartridgeFamily::Hoenn, false, false},
    {RUBY_EN_REV1, "English Ruby/Sapphire",
     CartridgeLanguage::English, CartridgeFamily::Hoenn, false, false},
    {RUBY_EN_REV2, "English Ruby/Sapphire",
     CartridgeLanguage::English, CartridgeFamily::Hoenn, false, false},
    {SAPPHIRE_US_REV0, "English Ruby/Sapphire",
     CartridgeLanguage::English, CartridgeFamily::Hoenn, false, false},
    {SAPPHIRE_EN_REV1, "English Ruby/Sapphire",
     CartridgeLanguage::English, CartridgeFamily::Hoenn, false, false},
    {SAPPHIRE_EN_REV2, "English Ruby/Sapphire",
     CartridgeLanguage::English, CartridgeFamily::Hoenn, false, false},
    {POKEMON_EMERALD_US_ROM_FINGERPRINT, "English Emerald",
     CartridgeLanguage::English, CartridgeFamily::Hoenn, true, false},
    // English Kanto.
    {FIRERED_US_REV0, "English FireRed/LeafGreen",
     CartridgeLanguage::English, CartridgeFamily::Kanto, true, false},
    {FIRERED_US_REV1, "English FireRed/LeafGreen",
     CartridgeLanguage::English, CartridgeFamily::Kanto, true, false}, // BPRE rev 1
    {LEAFGREEN_US_REV0, "English FireRed/LeafGreen",
     CartridgeLanguage::English, CartridgeFamily::Kanto, true, false},
    {LEAFGREEN_US_REV1, "English FireRed/LeafGreen",
     CartridgeLanguage::English, CartridgeFamily::Kanto, true, false}, // BPGE rev 1
    // Japanese Gen 3: unverified, opt-in required for mixed pairings.
    {japaneseProfileIdentity("AXVJ"), "Japanese Ruby (AXVJ)",
     CartridgeLanguage::Japanese, CartridgeFamily::Hoenn, false, true},
    {japaneseProfileIdentity("AXPJ"), "Japanese Sapphire (AXPJ)",
     CartridgeLanguage::Japanese, CartridgeFamily::Hoenn, false, true},
    {japaneseProfileIdentity("BPEJ"), "Japanese Emerald (BPEJ)",
     CartridgeLanguage::Japanese, CartridgeFamily::Hoenn, true, true},
    {japaneseProfileIdentity("BPRJ"), "Japanese FireRed (BPRJ)",
     CartridgeLanguage::Japanese, CartridgeFamily::Kanto, true, true},
    {japaneseProfileIdentity("BPGJ"), "Japanese LeafGreen (BPGJ)",
     CartridgeLanguage::Japanese, CartridgeFamily::Kanto, true, true},
};

constexpr const CartridgeProfile *cartridgeProfile(uint64_t id) {
    for (const auto &profile : CARTRIDGE_PROFILES)
        if (profile.identity == id) return &profile;
    return nullptr;
}

constexpr bool isJapaneseProfile(const CartridgeProfile *profile) {
    return profile && profile->language == CartridgeLanguage::Japanese;
}

// Japanese Ruby/Sapphire: the only Japanese Hoenn profiles without
// Wireless Adapter support in the original games.
constexpr bool isJapaneseRubySapphireProfile(const CartridgeProfile *profile) {
    return isJapaneseProfile(profile) &&
        profile->family == CartridgeFamily::Hoenn && !profile->wireless;
}

// Discovery probe progress is a per-cartridge measured behavior, not a
// family trait: only Emerald hosts with a measured 0xB9A0 probe qualify.
// Japanese Emerald additionally requires the unverified opt-in. Other
// Gen 3 hosts stay off until measured (separate generalization work).
constexpr bool emeraldProbeProgressHost(uint64_t id, bool allowUnverified) {
    return id == POKEMON_EMERALD_US_ROM_FINGERPRINT ||
        (allowUnverified && id == EMERALD_JP);
}

constexpr bool compatibleCartridges(LinkDevice device, uint64_t local, uint64_t peer,
                                    bool allowUnverified = false) {
    const auto *localProfile = cartridgeProfile(local);
    const auto *peerProfile = cartridgeProfile(peer);
    // Permanent incompatibility first: Japanese Ruby/Sapphire have no
    // Wireless Adapter support, even against an identical cartridge.
    if (device == LinkDevice::WirelessAdapter &&
        (isJapaneseRubySapphireProfile(localProfile) ||
         isJapaneseRubySapphireProfile(peerProfile)))
        return false;
    if (local == peer) return true;
    if (!localProfile || !peerProfile) return false;
    // Mixed pairings stay within one language. Verified (English)
    // profiles link freely; unverified (Japanese) profiles require the
    // opt-in. Wireless additionally requires both original games to
    // support the Wireless Adapter.
    if (localProfile->language != peerProfile->language) return false;
    if (device == LinkDevice::WirelessAdapter &&
        !(localProfile->wireless && peerProfile->wireless))
        return false;
    if (device != LinkDevice::WirelessAdapter &&
        device != LinkDevice::LinkCable)
        return false;
    return (!localProfile->needsOptIn && !peerProfile->needsOptIn) ||
        allowUnverified;
}

// Actionable rejection reason for an incompatible pair. Permanent
// incompatibilities take priority; the unverified opt-in is only
// recommended when enabling it can actually resolve the rejection.
constexpr const char *cartridgeCompatibilityError(LinkDevice device,
                                                  uint64_t local,
                                                  uint64_t peer,
                                                  bool allowUnverified) {
    const auto *localProfile = cartridgeProfile(local);
    const auto *peerProfile = cartridgeProfile(peer);
    // Cross-language first: suggesting Link Cable for Japanese
    // Ruby/Sapphire Wireless would still not link against English.
    const bool japaneseEnglish =
        (isJapaneseProfile(localProfile) && peerProfile &&
         peerProfile->language == CartridgeLanguage::English) ||
        (localProfile &&
         localProfile->language == CartridgeLanguage::English &&
         isJapaneseProfile(peerProfile));
    if (japaneseEnglish)
        return "Japanese and English cartridges cannot link with each other.";
    if (device == LinkDevice::WirelessAdapter &&
        (isJapaneseRubySapphireProfile(localProfile) ||
         isJapaneseRubySapphireProfile(peerProfile)))
        return "Japanese Ruby/Sapphire do not support the Wireless "
               "Adapter. Use Link Cable.";
    if (!allowUnverified && isJapaneseProfile(localProfile) &&
        isJapaneseProfile(peerProfile) &&
        compatibleCartridges(device, local, peer, true))
        return "GBA Netplay Japanese cartridge pairing is unverified; enable "
               "'Allow unverified cartridges' in Core Options on both peers "
               "and reload the game to attempt it at your own save risk";
    return "Unsupported cartridge compatibility: GBA Netplay requires "
           "identical ROMs or a supported cartridge pair";
}

// Each peer owns its own RTC. Kanto cartridges have none, unlike Hoenn.
// RTC presence is an auxiliary identification check only: mismatches are
// logged, never blocking (see logStorageDiagnostics).
constexpr std::optional<size_t> expectedRtcSize(uint64_t id) {
    const auto *profile = cartridgeProfile(id);
    if (!profile) return std::nullopt;
    return profile->family == CartridgeFamily::Kanto
        ? std::optional<size_t>{0}
        : std::optional<size_t>{LOTUSGBA::GbaCartridgeRtc::STORAGE_SIZE};
}

const char *cartridgeProfileName(uint64_t id) {
    const auto *profile = cartridgeProfile(id);
    return profile ? profile->name : "unknown cartridge";
}

// RTC and peer save-size differences are diagnostics, not gates: each peer
// keeps its own save and clock, and a legitimate cross-version pair can
// differ (Kanto has no RTC, Hoenn does). A known cartridge whose own RTC
// size is anomalous for its profile is a Warning; everything else is Info.
void logStorageDiagnostics(uint64_t local, uint64_t peer, size_t localSaveSize,
                           size_t peerSaveSize, size_t localRtcSize,
                           size_t peerRtcSize) {
    const auto isEepromSize = [](size_t size) {
        return size == GbaSystem::EEPROM512_SIZE || size == GbaSystem::EEPROM_SIZE;
    };
    if (peerSaveSize != localSaveSize &&
        !(isEepromSize(peerSaveSize) && isEepromSize(localSaveSize))) {
        char message[160];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay peer save size differs (local %zu, peer %zu); continuing, each peer keeps its own save",
                      localSaveSize, peerSaveSize);
        logMessage(RETRO_LOG_INFO, message);
    }
    const auto warnAnomalousRtc = [](uint64_t id, size_t size, const char *side) {
        const auto expected = expectedRtcSize(id);
        if (!expected || size == *expected) return;
        char message[192];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay %s RTC size %zu is anomalous for %s (expected %zu); continuing",
                      side, size, cartridgeProfileName(id), *expected);
        logMessage(RETRO_LOG_WARN, message);
    };
    warnAnomalousRtc(local, localRtcSize, "local");
    warnAnomalousRtc(peer, peerRtcSize, "peer");
    if (localRtcSize != peerRtcSize) {
        char message[160];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay peer RTC sizes differ (local %zu, peer %zu); continuing, each peer keeps its own clock",
                      localRtcSize, peerRtcSize);
        logMessage(RETRO_LOG_INFO, message);
    }
}

// Profile table coverage: every known identity resolves with the
// expected fields, unknown identities have no profile, and no identity
// appears twice (a duplicate row would shadow the later one).
constexpr bool cartridgeProfilesAreUnique() {
    for (const auto &a : CARTRIDGE_PROFILES)
        for (const auto &b : CARTRIDGE_PROFILES)
            if (&a != &b && a.identity == b.identity) return false;
    return true;
}
static_assert(cartridgeProfilesAreUnique());
static_assert([] {
    for (const auto &profile : CARTRIDGE_PROFILES)
        if (!profile.name || !profile.name[0]) return false;
    return true;
}(), "Each cartridge profile needs a diagnostic name");
static_assert(cartridgeProfile(0) == nullptr);
static_assert(cartridgeProfile(0xdeadbeefdeadbeefull) == nullptr);
static_assert(cartridgeProfile(RUBY_US_REV0) &&
              !cartridgeProfile(RUBY_US_REV0)->wireless &&
              !cartridgeProfile(RUBY_US_REV0)->needsOptIn);
static_assert(cartridgeProfile(SAPPHIRE_EN_REV2) &&
              cartridgeProfile(SAPPHIRE_EN_REV2)->family ==
                  CartridgeFamily::Hoenn);
static_assert(cartridgeProfile(POKEMON_EMERALD_US_ROM_FINGERPRINT) &&
              cartridgeProfile(POKEMON_EMERALD_US_ROM_FINGERPRINT)->wireless);
static_assert(cartridgeProfile(FIRERED_US_REV0) &&
              cartridgeProfile(FIRERED_US_REV0)->family ==
                  CartridgeFamily::Kanto);
static_assert(cartridgeProfile(LEAFGREEN_US_REV1) &&
              cartridgeProfile(LEAFGREEN_US_REV1)->wireless &&
              !cartridgeProfile(LEAFGREEN_US_REV1)->needsOptIn);
static_assert(cartridgeProfile(RUBY_JP) &&
              cartridgeProfile(RUBY_JP)->needsOptIn &&
              !cartridgeProfile(RUBY_JP)->wireless);
static_assert(cartridgeProfile(SAPPHIRE_JP) &&
              isJapaneseRubySapphireProfile(cartridgeProfile(SAPPHIRE_JP)));
static_assert(cartridgeProfile(EMERALD_JP) &&
              cartridgeProfile(EMERALD_JP)->wireless &&
              cartridgeProfile(EMERALD_JP)->needsOptIn);
static_assert(cartridgeProfile(FIRERED_JP) &&
              cartridgeProfile(FIRERED_JP)->family ==
                  CartridgeFamily::Kanto);
static_assert(cartridgeProfile(LEAFGREEN_JP) &&
              cartridgeProfile(LEAFGREEN_JP)->language ==
                  CartridgeLanguage::Japanese);
// Game-code mapping must reproduce the existing canonical identities.
static_assert(japaneseProfileIdentity("AXVJ") == RUBY_JP);
static_assert(japaneseProfileIdentity("AXPJ") == SAPPHIRE_JP);
static_assert(japaneseProfileIdentity("BPEJ") == EMERALD_JP);
static_assert(japaneseProfileIdentity("BPRJ") == FIRERED_JP);
static_assert(japaneseProfileIdentity("BPGJ") == LEAFGREEN_JP);
static_assert(japaneseProfileIdentity("XXXX") == 0);

static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, RUBY_US_REV0, LEAFGREEN_US_REV0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, FIRERED_US_REV0, LEAFGREEN_US_REV0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, LEAFGREEN_US_REV0, FIRERED_US_REV0));
static_assert(compatibleCartridges(LinkDevice::WirelessAdapter, FIRERED_US_REV0, LEAFGREEN_US_REV0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, FIRERED_US_REV0, RUBY_US_REV0));
static_assert(!compatibleCartridges(LinkDevice::LinkCable, LEAFGREEN_US_REV0, 0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, FIRERED_US_REV1, LEAFGREEN_US_REV1));
static_assert(compatibleCartridges(LinkDevice::LinkCable, FIRERED_US_REV1, LEAFGREEN_US_REV0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, LEAFGREEN_US_REV1, POKEMON_EMERALD_US_ROM_FINGERPRINT));
static_assert(compatibleCartridges(LinkDevice::LinkCable, RUBY_US_REV0, FIRERED_US_REV1));
static_assert(compatibleCartridges(LinkDevice::WirelessAdapter, FIRERED_US_REV1, LEAFGREEN_US_REV0));

static_assert(compatibleCartridges(LinkDevice::LinkCable, RUBY_US_REV0, SAPPHIRE_US_REV0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, SAPPHIRE_US_REV0, RUBY_US_REV0));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, RUBY_US_REV0, SAPPHIRE_US_REV0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, RUBY_US_REV0, POKEMON_EMERALD_US_ROM_FINGERPRINT));
static_assert(compatibleCartridges(LinkDevice::LinkCable, SAPPHIRE_US_REV0, POKEMON_EMERALD_US_ROM_FINGERPRINT));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, RUBY_US_REV0, POKEMON_EMERALD_US_ROM_FINGERPRINT));
static_assert(!compatibleCartridges(LinkDevice::LinkCable, RUBY_US_REV0, 0));

static_assert(compatibleCartridges(LinkDevice::LinkCable, RUBY_EN_REV1, SAPPHIRE_US_REV0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, POKEMON_EMERALD_US_ROM_FINGERPRINT, RUBY_EN_REV1));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, RUBY_EN_REV1, SAPPHIRE_US_REV0));
static_assert(compatibleCartridges(LinkDevice::LinkCable, RUBY_EN_REV2, SAPPHIRE_EN_REV1));
static_assert(compatibleCartridges(LinkDevice::LinkCable, SAPPHIRE_EN_REV2, POKEMON_EMERALD_US_ROM_FINGERPRINT));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, RUBY_EN_REV2, SAPPHIRE_EN_REV1));

static_assert(compatibleCartridges(LinkDevice::WirelessAdapter, LEAFGREEN_US_REV1, POKEMON_EMERALD_US_ROM_FINGERPRINT));

// Japanese profiles require the unverified opt-in and stay Japanese-only.
static_assert(!compatibleCartridges(LinkDevice::LinkCable, RUBY_JP, SAPPHIRE_JP));
static_assert(compatibleCartridges(LinkDevice::LinkCable, RUBY_JP, SAPPHIRE_JP, true));
static_assert(compatibleCartridges(LinkDevice::LinkCable, FIRERED_JP, EMERALD_JP, true));
static_assert(!compatibleCartridges(LinkDevice::LinkCable, RUBY_JP, POKEMON_EMERALD_US_ROM_FINGERPRINT, true));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, FIRERED_JP, LEAFGREEN_JP));
static_assert(compatibleCartridges(LinkDevice::WirelessAdapter, FIRERED_JP, EMERALD_JP, true));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, RUBY_JP, EMERALD_JP, true));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, FIRERED_JP, POKEMON_EMERALD_US_ROM_FINGERPRINT, true));
static_assert(!compatibleCartridges(LinkDevice::LinkCable, RUBY_JP, 0, true));
// Japanese Emerald Wireless predates the opt-in: canonical profile identity
// matches regardless of whole-ROM fingerprint, option off included.
static_assert(compatibleCartridges(LinkDevice::WirelessAdapter, EMERALD_JP, EMERALD_JP));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, EMERALD_JP, FIRERED_JP));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, EMERALD_JP, LEAFGREEN_JP));
static_assert(compatibleCartridges(LinkDevice::WirelessAdapter, EMERALD_JP, FIRERED_JP, true));
static_assert(compatibleCartridges(LinkDevice::WirelessAdapter, EMERALD_JP, LEAFGREEN_JP, true));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, EMERALD_JP, POKEMON_EMERALD_US_ROM_FINGERPRINT));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, EMERALD_JP, POKEMON_EMERALD_US_ROM_FINGERPRINT, true));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, RUBY_JP, RUBY_JP));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, RUBY_JP, RUBY_JP, true));
static_assert(!compatibleCartridges(LinkDevice::WirelessAdapter, EMERALD_JP, SAPPHIRE_JP, true));
static_assert(expectedRtcSize(FIRERED_JP) == std::optional<size_t>{0});
static_assert(expectedRtcSize(EMERALD_JP) ==
              std::optional<size_t>{LOTUSGBA::GbaCartridgeRtc::STORAGE_SIZE});
static_assert(expectedRtcSize(0) == std::nullopt);

// Probe progress: US Emerald always, Japanese Emerald only with the
// unverified opt-in, other Japanese Gen 3 hosts never (unmeasured).
static_assert(emeraldProbeProgressHost(POKEMON_EMERALD_US_ROM_FINGERPRINT, false));
static_assert(!emeraldProbeProgressHost(EMERALD_JP, false));
static_assert(emeraldProbeProgressHost(EMERALD_JP, true));
static_assert(!emeraldProbeProgressHost(RUBY_JP, true));
static_assert(!emeraldProbeProgressHost(SAPPHIRE_JP, true));
static_assert(!emeraldProbeProgressHost(FIRERED_JP, true));
static_assert(!emeraldProbeProgressHost(LEAFGREEN_JP, true));

void receiveStartup(const uint8_t *data, size_t size) {
    if (size != 22 || net.receivedStartup)
        throw std::runtime_error("Invalid GBA Netplay startup");
    const auto local = cartridgeIdentity();
    const auto peer = readInteger(data, 8);
    // Device agreement first: cartridge guidance (including the opt-in)
    // is misleading when the peers selected different link devices.
    if (data[21] != static_cast<uint8_t>(loadedLinkDevice)) {
        const auto deviceName = [](uint8_t device) {
            return device == static_cast<uint8_t>(LinkDevice::LinkCable)
                ? "Link Cable"
                : device == static_cast<uint8_t>(LinkDevice::WirelessAdapter)
                      ? "Wireless Adapter" : "an unknown link device";
        };
        char message[224];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay link device mismatch (local %s, peer %s); "
                      "both players must select the same link device in "
                      "Core Options and reload the game",
                      deviceName(static_cast<uint8_t>(loadedLinkDevice)),
                      deviceName(data[21]));
        throw std::runtime_error(message);
    }
    if (!compatibleCartridges(loadedLinkDevice, local, peer, loadedAllowUnverified))
        throw std::runtime_error(cartridgeCompatibilityError(
            loadedLinkDevice, local, peer, loadedAllowUnverified));
    if (loadedAllowUnverified &&
        (isJapaneseProfile(cartridgeProfile(local)) ||
         isJapaneseProfile(cartridgeProfile(peer)))) {
        char message[224];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay unverified Japanese pairing: %s <-> %s via %s; not a Verified combination, save risk is the player's",
                      cartridgeProfileName(local), cartridgeProfileName(peer),
                      loadedLinkDevice == LinkDevice::LinkCable
                          ? "Link Cable" : "Wireless Adapter");
        logMessage(RETRO_LOG_WARN, message);
    }
    const uint64_t epoch = readInteger(data + 8, 8);
    // Restrict the shared startup timestamp to the cartridge's supported era.
    if (epoch < 946684800 || epoch >= 4102444800 ||
        (net.host() && epoch != static_cast<uint64_t>(net.epoch)))
        throw std::runtime_error("Invalid GBA Netplay session clock");
    net.epoch = static_cast<int64_t>(epoch);
    net.peerSaveSize = static_cast<size_t>(readInteger(data + 16, 4));
    net.peerRtcSize = data[20];
    // Log-only: RTC / peer save-size mismatches never block the session.
    logStorageDiagnostics(local, peer, gbaSystem->getSaveRamSize(),
                          net.peerSaveSize, gbaSystem->getRtcSize(),
                          net.peerRtcSize);
    net.receivedStartup = true;
}

[[maybe_unused]] void sendRemoteReady(bool ready) {
    if (!net.localReadyKnown || net.localReady != ready) {
        logMessage(RETRO_LOG_INFO,
                   ready ? "GBA Netplay local SIO entered multiplayer mode"
                         : "GBA Netplay local SIO left multiplayer mode");
        net.localReadyKnown = true;
        net.localReady = ready;
    }
    auto packet = makePacket(PacketType::Ready);
    packet.push_back(ready ? 1 : 0);
    appendInteger(packet, gbaSystem ? gbaSystem->remoteFrameCount() : 0, 8);
    sendPacket(packet);
}

[[maybe_unused]] void sendRemoteFrameProgress(uint64_t frame) {
    auto packet = makePacket(PacketType::FrameProgress);
    appendInteger(packet, frame, 8);
    sendPacket(packet);
}

[[maybe_unused]] void sendRemoteTransferStart(uint32_t sequence,
                             uint16_t parentWord, uint8_t baudIndex,
                             uint64_t elapsedCycles) {
    if (sequence <= 32 || sequence % 256 == 0) {
        char message[128];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay SIO start sent: seq=%u word=%04X baud=%u",
                      sequence, parentWord, baudIndex);
        logMessage(RETRO_LOG_INFO, message);
    }
    auto packet = makePacket(PacketType::TransferStart);
    appendInteger(packet, sequence, 4);
    appendInteger(packet, parentWord, 2);
    packet.push_back(baudIndex);
    appendInteger(packet, elapsedCycles, 8);
    sendPacket(packet);
}

[[maybe_unused]] void sendRemoteTransferWord(uint32_t sequence,
                                             uint16_t childWord) {
    if (sequence <= 32 || sequence % 256 == 0) {
        char message[128];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay SIO reply sent: seq=%u word=%04X",
                      sequence, childWord);
        logMessage(RETRO_LOG_INFO, message);
    }
    auto packet = makePacket(PacketType::TransferWord);
    appendInteger(packet, sequence, 4);
    appendInteger(packet, childWord, 2);
    sendPacket(packet);
}

[[maybe_unused]] bool sendRemoteDataBlock(
    uint32_t sequence, const GbaSystem::MultiplayerDataWords &words,
    uint16_t checksum) {
    if (net.inFlightDataBlocks.size() >= DATA_BLOCK_WINDOW)
        return false;
    if (sequence <= 16 || sequence % 256 == 0) {
        char message[128];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay Emerald block sent: seq=%u checksum=%04X cmd=%04X",
                      sequence, checksum, words[0]);
        logMessage(RETRO_LOG_INFO, message);
    }
    auto packet = makePacket(PacketType::DataBlock);
    appendInteger(packet, sequence, 4);
    for (uint16_t word : words)
        appendInteger(packet, word, 2);
    appendInteger(packet, checksum, 2);
    net.inFlightDataBlocks.push_back(sequence);
    sendPacket(packet);
    return true;
}

void sendDataBlockAccepted(uint32_t sequence) {
    auto packet = makePacket(PacketType::DataBlockAccepted);
    appendInteger(packet, sequence, 4);
    sendPacket(packet);
}

void receiveDataBlockAccepted(const uint8_t *data, size_t size) {
    if (size != 4 || !net.linkConfigured)
        throw std::runtime_error("Invalid GBA Netplay data-block admission ACK");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    if (sequence < net.expectedDataBlockAccepted)
        return;
    if (net.inFlightDataBlocks.empty() ||
        net.inFlightDataBlocks.front() != sequence ||
        sequence != net.expectedDataBlockAccepted)
        throw std::runtime_error("Unexpected GBA Netplay data-block admission ACK");
    net.inFlightDataBlocks.pop_front();
    ++net.expectedDataBlockAccepted;
}

void drainDeferredDataBlocks();

void sendRfuAdvertisement(uint32_t sequence, uint16_t id,
                          const GbaSystem::RfuAdvertisement &data) {
    auto packet = makePacket(PacketType::RfuAdvertisement);
    appendInteger(packet, sequence, 4);
    appendInteger(packet, id, 2);
    for (uint32_t word : data)
        appendInteger(packet, word, 4);
    sendPacket(packet);
}

void sendRfuConnectionRequest(uint32_t sequence, uint16_t sourceId,
                              uint16_t targetId) {
    auto packet = makePacket(PacketType::RfuConnectionRequest);
    appendInteger(packet, sequence, 4);
    appendInteger(packet, sourceId, 2);
    appendInteger(packet, targetId, 2);
    sendPacket(packet);
}

void sendRfuConnectionResult(uint32_t sequence, uint16_t targetId,
                             uint8_t slot, bool accepted) {
    auto packet = makePacket(PacketType::RfuConnectionResult);
    appendInteger(packet, sequence, 4);
    appendInteger(packet, targetId, 2);
    packet.push_back(slot);
    packet.push_back(accepted ? 1 : 0);
    sendPacket(packet);
}

bool sendRfuData(uint32_t sequence, uint8_t payloadBytes,
                 const std::vector<uint32_t> &frameWords) {
    if (payloadBytes > 127 ||
        frameWords.size() != static_cast<size_t>((payloadBytes + 3) / 4) ||
        frameWords.size() + 1 >
            LOTUSGBA::GbaRfuRequestDecoder::MAX_PAYLOAD_WORDS)
        throw std::runtime_error("GBA RFU message exceeds adapter capacity");
    if (net.inFlightRfuData.size() >= RFU_DATA_WINDOW)
        return false;
    auto packet = makePacket(PacketType::RfuData);
    appendInteger(packet, sequence, 4);
    packet.push_back(payloadBytes);
    packet.push_back(static_cast<uint8_t>(frameWords.size()));
    for (uint32_t word : frameWords)
        appendInteger(packet, word, 4);
    net.inFlightRfuData.push_back(sequence);
    sendPacket(packet);
    return true;
}

void clearRfuSendWindow() {
    uint32_t nextExpected = net.expectedRfuDataAccepted;
    if (!net.inFlightRfuData.empty())
        nextExpected = std::max(nextExpected,
                                net.inFlightRfuData.back() + 1);
    net.inFlightRfuData.clear();
    net.expectedRfuDataAccepted = nextExpected;
}

void sendRfuDisconnect();
void sendRfuDataAccepted(uint32_t sequence);

void drainDeferredRfuData() {
    if (!gbaSystem || !net.rfuConfigured)
        return;
    while (!net.deferredRfuData.empty()) {
        auto &pending = net.deferredRfuData.front();
        const auto result = gbaSystem->receiveRemoteRfuData(
            pending.sequence, pending.payloadBytes, pending.frameWords);
        if (result == GbaSystem::RfuDataReceiveResult::QueueFull)
            return;
        if (result == GbaSystem::RfuDataReceiveResult::DroppedDisconnected) {
            sendRfuDataAccepted(pending.sequence);
            net.deferredRfuData.pop_front();
            continue;
        }
        if (result == GbaSystem::RfuDataReceiveResult::Accepted) {
            net.deferredRfuData.pop_front();
            continue;
        }

        logMessage(RETRO_LOG_ERROR,
                   "GBA RFU deferred receive became invalid; disconnecting RFU session");
        net.deferredRfuData.clear();
        sendRfuDisconnect();
        gbaSystem->receiveRemoteRfuDisconnect();
        return;
    }
}

void sendRfuDataAccepted(uint32_t sequence) {
    auto packet = makePacket(PacketType::RfuDataAccepted);
    appendInteger(packet, sequence, 4);
    sendPacket(packet);
}

void sendRfuDisconnect() {
    clearRfuSendWindow();
    // Drain outstanding RX through DroppedDisconnected to preserve sequence.
    sendPacket(makePacket(PacketType::RfuDisconnect));
}

void receiveRfuDataAccepted(const uint8_t *data, size_t size) {
    if (size != 4 || !net.rfuConfigured)
        throw std::runtime_error("Invalid GBA RFU data-accepted message");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    if (sequence < net.expectedRfuDataAccepted)
        return; // Late/duplicate admission ACK from a cleared RFU send window.
    if (net.inFlightRfuData.empty() ||
        net.inFlightRfuData.front() != sequence ||
        sequence != net.expectedRfuDataAccepted)
        throw std::runtime_error("Unexpected GBA RFU data-accepted sequence");
    net.inFlightRfuData.pop_front();
    ++net.expectedRfuDataAccepted;

}

bool hasPokemonRfuProfile() {
    return gbaSystem && gbaSystem->hasPokemonRfuProfile();
}

void startRemoteEmulation() {
    const bool cable = loadedLinkDevice == LinkDevice::LinkCable;
    const bool englishEmerald = loadedRom.size() > 0xAF &&
        std::equal(loadedRom.begin() + 0xAC, loadedRom.begin() + 0xB0, "BPEE");
    const auto id = cartridgeIdentity();
    const auto *profile = cartridgeProfile(id);
    const bool japanese = isJapaneseProfile(profile);
    const bool cableAllowed = englishEmerald ||
        (profile && profile->language == CartridgeLanguage::English) ||
        (loadedAllowUnverified && japanese);
    if ((cable && !cableAllowed) || (!cable && !hasPokemonRfuProfile())) {
        // Permanent incompatibility first: the opt-in cannot give
        // Japanese Ruby/Sapphire Wireless Adapter support.
        if (!cable && isJapaneseRubySapphireProfile(profile))
            failNetplay("Japanese Ruby/Sapphire do not support the "
                        "Wireless Adapter. Use Link Cable.");
        else if (japanese && !loadedAllowUnverified)
            failNetplay("Japanese cartridge link play is unverified; enable "
                        "'Allow unverified cartridges' in Core Options on "
                        "both peers and reload the game to attempt it at "
                        "your own save risk");
        else
            failNetplay(cable ? "Unsupported cartridge compatibility: "
                                "unsupported Pokemon Link Cable cartridge"
                             : "Unsupported cartridge compatibility: "
                               "Wireless Adapter requires a supported "
                               "Pokemon RFU profile");
        return;
    }
    if (japanese && loadedAllowUnverified) {
        char message[224];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay unverified Japanese cartridge profile: %s revision %u via %s; not a Verified combination",
                      cartridgeProfileName(id),
                      loadedRom.size() > 0xBC ? loadedRom[0xBC] : 0,
                      cable ? "Link Cable" : "Wireless Adapter");
        logMessage(RETRO_LOG_WARN, message);
    }
    auto local = std::make_unique<GbaSystem>(
        loadedRom, loadedBios, gbaSystem->getSaveRamStorage(),
        gbaSystem->getRtcStorage(), net.epoch);
    // RetroArch retains pointers into the mapped system's RAM.
    updateMemoryMap(local.get());
    gbaSystem = std::move(local);
    gbaSystem->setRfuAdapterEnabled(!cable);
    gbaSystem->setAllowUnverifiedCartridges(loadedAllowUnverified);
    if (cable) {
        // SIO readiness does not guarantee the peer guest has published its
        // handshake word. Use the real response; pacing raw handshake frames
        // bounds the guest-time skew caused by network round trips.
        gbaSystem->configureRemoteMultiplayerLink(!net.host(), true,
            sendRemoteTransferStart, sendRemoteTransferWord, sendRemoteReady,
            sendRemoteFrameProgress, {}, sendRemoteDataBlock);
        gbaSystem->setRemoteMultiplayerBufferedProtocol(true);
        gbaSystem->setRemoteMultiplayerEventPump(pollActiveLink);
        if (net.host() && emeraldProbeProgressHost(id, loadedAllowUnverified)) {
            gbaSystem->setEmeraldProbeProgress(true);
            logMessage(RETRO_LOG_INFO, id == EMERALD_JP
                ? "Japanese Emerald cable host (unverified opt-in): discovery probe progress enabled (6 frames)"
                : "Emerald cable host: discovery probe progress enabled (6 frames)");
        }
        if (id == POKEMON_EMERALD_US_ROM_FINGERPRINT) {
            // The game's child can need another local handshake callback
            // after the real peer pair, before it accepts the player count.
            constexpr uint32_t LINK_STATE = 0x03003171;
            gbaSystem->setRemoteBufferedChildHandshakeReady([] {
                return gbaSystem->read8(LINK_STATE) == 4;
            });
            constexpr uint32_t MAIN_CALLBACK2 = 0x030022C4;
            constexpr uint32_t LINK_STATUS = 0x030030E0;
            constexpr uint32_t LINK_ERROR_CALLBACK = 0x0800AF30;
            constexpr uint32_t LINK_ERROR_CALLBACK_ALT = 0x0800B1A0;
            gbaSystem->setMemoryWriteObserver(
                [](uint32_t address, uint32_t value, uint8_t width) {
                    if (net.emeraldPreCloseErrorLogged || width != 4 ||
                        address != MAIN_CALLBACK2)
                        return;
                    value &= ~uint32_t{1};
                    if (value != LINK_ERROR_CALLBACK &&
                        value != LINK_ERROR_CALLBACK_ALT)
                        return;

                    net.emeraldPreCloseErrorLogged = true;
                    char message[256];
                    std::snprintf(message, sizeof(message),
                        "GBA Emerald pre-close error: role=%s callback2=%08X status=%08X sio_tx=%llu siocnt=%04X send=%04X multi=%04X/%04X",
                        net.host() ? "netplay-host" : "netplay-client",
                        static_cast<unsigned>(value),
                        static_cast<unsigned>(gbaSystem->read32(LINK_STATUS)),
                        static_cast<unsigned long long>(gbaSystem->remoteSioTransferCount()),
                        static_cast<unsigned>(gbaSystem->read16(0x04000128)),
                        static_cast<unsigned>(gbaSystem->read16(0x0400012A)),
                        static_cast<unsigned>(gbaSystem->read16(0x04000120)),
                        static_cast<unsigned>(gbaSystem->read16(0x04000122)));
                    logMessage(RETRO_LOG_ERROR, message);
                });
        }
        net.linkConfigured = true;
        net.guestFrameMeasurementStart = std::chrono::steady_clock::now();
        net.guestFrameMeasurementStarted = true;
        logMessage(RETRO_LOG_INFO, englishEmerald
            ? "GBA Netplay started buffered Pokemon cable (English Emerald)"
            : japanese
                ? "GBA Netplay started buffered Pokemon cable (unverified Japanese profile)"
                : profile && profile->family == CartridgeFamily::Kanto
                    ? "GBA Netplay started buffered Pokemon cable (English FireRed/LeafGreen)"
                    : "GBA Netplay started buffered Pokemon cable (English Ruby/Sapphire)");
        return;
    }
    const bool kanto = profile && profile->family == CartridgeFamily::Kanto;
    const auto rfuId = [](uint16_t clientId) {
        return clientId == 0xFFFF ? uint16_t{1}
                                  : static_cast<uint16_t>(clientId + 1);
    };
    gbaSystem->configureRemoteRfuLink(
        rfuId(net.localId), rfuId(net.peerId), sendRfuAdvertisement,
        sendRfuConnectionRequest, sendRfuData, sendRfuDataAccepted,
        sendRfuDisconnect);
    gbaSystem->setRemoteRfuEventPump(pollActiveLink);
    const char *detailedTrace = std::getenv("LOTUSGBA_RFU_TRACE");
    gbaSystem->setRfuDiagnosticLogger([](const std::string &message) {
        logMessage(RETRO_LOG_INFO, message.c_str());
    }, detailedTrace && std::string(detailedTrace) == "1");
    net.guestFrameMeasurementStart = std::chrono::steady_clock::now();
    net.guestFrameMeasurementStarted = true;
    net.linkConfigured = true;
    net.rfuConfigured = true;
    logMessage(RETRO_LOG_INFO, loadedBios.empty()
        ? "GBA Netplay startup uses HLE BIOS"
        : "GBA Netplay startup uses the loaded external BIOS");
    logMessage(RETRO_LOG_INFO,
               kanto ? "GBA Netplay started experimental FireRed/LeafGreen RFU link"
                     : "GBA Netplay started independent-clock Emerald RFU link");
}

void receiveReady(const uint8_t *data, size_t size) {
    if (size != 9 || data[0] > 1)
        throw std::runtime_error("Invalid GBA Netplay readiness packet");
    const bool ready = data[0] != 0;
    const uint64_t peerFrame = readInteger(data + 1, 8);
    if (!net.peerReadyKnown || net.peerReady != ready)
        logMessage(RETRO_LOG_INFO,
                   ready ? "GBA Netplay peer SIO entered multiplayer mode"
                         : "GBA Netplay peer SIO left multiplayer mode");
    net.peerReadyKnown = true;
    net.peerReady = ready;
    net.peerReadyFrame = peerFrame;
    net.peerFrame = std::max(net.peerFrame, peerFrame);
    if (net.linkConfigured)
        gbaSystem->setRemoteMultiplayerReady(net.peerReady, peerFrame);
    if (net.linkConfigured &&
        !gbaSystem->receiveRemoteMultiplayerFrame(net.peerFrame))
        throw std::runtime_error("Invalid GBA Netplay readiness watermark");
}

void receiveFrameProgress(const uint8_t *data, size_t size) {
    if (size != 8)
        throw std::runtime_error("Invalid GBA Netplay frame watermark");
    const uint64_t frame = readInteger(data, 8);
    if (frame < net.peerFrame)
        throw std::runtime_error("GBA Netplay frame watermark moved backwards");
    net.peerFrame = frame;
    if (net.linkConfigured &&
        !gbaSystem->receiveRemoteMultiplayerFrame(frame))
        throw std::runtime_error("GBA rejected remote frame watermark");
}

void receiveTransferStart(const uint8_t *data, size_t size) {
    if (size != 15 || net.host() || !net.linkConfigured)
        throw std::runtime_error("Unexpected GBA Netplay transfer start");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    const uint16_t parentWord = static_cast<uint16_t>(readInteger(data + 4, 2));
    const uint8_t baudIndex = data[6];
    const uint64_t elapsedCycles = readInteger(data + 7, 8);
    if (!gbaSystem->receiveRemoteMultiplayerStart(sequence, parentWord,
                                                  baudIndex, elapsedCycles))
        throw std::runtime_error("GBA rejected remote SIO transfer start");
    ++net.transferStartsReceived;
    if (sequence <= 32 || sequence % 256 == 0) {
        char message[128];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay SIO start received: seq=%u word=%04X baud=%u",
                      sequence, parentWord, baudIndex);
        logMessage(RETRO_LOG_INFO, message);
    }
}

void receiveTransferWord(const uint8_t *data, size_t size) {
    if (size != 6 || !net.host() || !net.linkConfigured)
        throw std::runtime_error("Unexpected GBA Netplay transfer word");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    const uint16_t childWord = static_cast<uint16_t>(readInteger(data + 4, 2));
    if (!gbaSystem->receiveRemoteMultiplayerWord(sequence, childWord))
        throw std::runtime_error("GBA rejected remote SIO transfer word: " +
                                 gbaSystem->remoteWordRejection());
    ++net.transferWordsReceived;
    if (sequence <= 32 || sequence % 256 == 0) {
        char message[128];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay SIO reply received: seq=%u word=%04X",
                      sequence, childWord);
        logMessage(RETRO_LOG_INFO, message);
    }
}

void receiveDataBlock(const uint8_t *data, size_t size) {
    constexpr size_t EXPECTED_SIZE = 4 + 8 * 2 + 2;
    if (size != EXPECTED_SIZE || !net.linkConfigured)
        throw std::runtime_error("Invalid GBA Netplay Emerald data block");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    GbaSystem::MultiplayerDataWords words{};
    for (size_t index = 0; index < words.size(); ++index)
        words[index] = static_cast<uint16_t>(readInteger(data + 4 + index * 2, 2));
    const uint16_t checksum = static_cast<uint16_t>(
        readInteger(data + 4 + words.size() * 2, 2));
    if (!net.deferredDataBlocks.empty()) {
        const uint32_t expected = net.deferredDataBlocks.back().sequence + 1;
        if (sequence != expected ||
            net.deferredDataBlocks.size() >= DATA_BLOCK_WINDOW)
            throw std::runtime_error("GBA Netplay deferred data-block window overflow or sequence gap");
        net.deferredDataBlocks.push_back({sequence, words, checksum});
        return;
    }
    const auto result = gbaSystem->receiveRemoteMultiplayerDataBlockDetailed(
        sequence, words, checksum);
    if (result.reason == GbaSystem::RemoteMultiplayerDataBlockRejectReason::QueueFull) {
        net.deferredDataBlocks.push_back({sequence, words, checksum});
        return;
    }
    if (!result.accepted()) {
        const char *reason = "unknown";
        switch (result.reason) {
        case GbaSystem::RemoteMultiplayerDataBlockRejectReason::None:
            reason = "none";
            break;
        case GbaSystem::RemoteMultiplayerDataBlockRejectReason::LinkNotConfigured:
            reason = "link-not-configured";
            break;
        case GbaSystem::RemoteMultiplayerDataBlockRejectReason::LinkDisconnected:
            reason = "link-disconnected";
            break;
        case GbaSystem::RemoteMultiplayerDataBlockRejectReason::
                 BufferedProtocolNotRequested:
            reason = "buffered-protocol-not-requested";
            break;
        case GbaSystem::RemoteMultiplayerDataBlockRejectReason::SequenceMismatch:
            reason = "sequence-mismatch";
            break;
        case GbaSystem::RemoteMultiplayerDataBlockRejectReason::QueueFull:
            reason = "queue-full";
            break;
        case GbaSystem::RemoteMultiplayerDataBlockRejectReason::ChecksumMismatch:
            reason = "payload-checksum-mismatch";
            break;
        }
        char message[256];
        std::snprintf(message, sizeof(message),
                      "GBA rejected Emerald data block: reason=%s seq=%u expected=%u queue=%zu/%zu active=%u checksum=%04X calculated=%04X",
                      reason, sequence, result.expectedSequence,
                      result.queuedBlocks,
                      GbaSystem::REMOTE_MULTIPLAYER_DATA_BLOCK_QUEUE_LIMIT,
                      result.activeBlock ? 1u : 0u, checksum,
                      result.calculatedChecksum);
        throw std::runtime_error(message);
    }
    sendDataBlockAccepted(sequence);
    ++net.dataBlocksReceived;
    if (sequence <= 16 || sequence % 256 == 0) {
        char message[128];
        std::snprintf(message, sizeof(message),
                      "GBA Netplay Emerald block received: seq=%u checksum=%04X cmd=%04X",
                      sequence, checksum, words[0]);
        logMessage(RETRO_LOG_INFO, message);
    }
}

void drainDeferredDataBlocks() {
    if (!gbaSystem || !net.linkConfigured)
        return;
    while (!net.deferredDataBlocks.empty()) {
        const auto &pending = net.deferredDataBlocks.front();
        const auto result = gbaSystem->receiveRemoteMultiplayerDataBlockDetailed(
            pending.sequence, pending.words, pending.checksum);
        if (result.reason == GbaSystem::RemoteMultiplayerDataBlockRejectReason::QueueFull)
            return;
        if (!result.accepted())
            throw std::runtime_error("GBA rejected deferred Emerald data block");
        sendDataBlockAccepted(pending.sequence);
        ++net.dataBlocksReceived;
        net.deferredDataBlocks.pop_front();
    }
}

void receiveRfuAdvertisement(const uint8_t *data, size_t size) {
    constexpr size_t EXPECTED_SIZE = 4 + 2 + 6 * 4;
    if (size != EXPECTED_SIZE || !net.linkConfigured ||
        !hasPokemonRfuProfile())
        throw std::runtime_error("Invalid GBA RFU advertisement");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    const uint16_t id = static_cast<uint16_t>(readInteger(data + 4, 2));
    GbaSystem::RfuAdvertisement advertisement{};
    for (size_t index = 0; index < advertisement.size(); ++index)
        advertisement[index] = static_cast<uint32_t>(
            readInteger(data + 6 + index * 4, 4));
    if (!gbaSystem->receiveRemoteRfuAdvertisement(sequence, id,
                                                   advertisement))
        throw std::runtime_error("GBA rejected remote RFU advertisement");
    ++net.rfuMessagesReceived;
}

void receiveRfuConnectionRequest(const uint8_t *data, size_t size) {
    if (size != 8 || !net.linkConfigured || !hasPokemonRfuProfile())
        throw std::runtime_error("Invalid GBA RFU connection request");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    const uint16_t sourceId = static_cast<uint16_t>(readInteger(data + 4, 2));
    const uint16_t targetId = static_cast<uint16_t>(readInteger(data + 6, 2));
    // Settle stale credits before a new connection can admit data.
    drainDeferredRfuData();
    const bool accepted = gbaSystem->receiveRemoteRfuConnectionRequest(
        sequence, sourceId, targetId);
    sendRfuConnectionResult(sequence, sourceId, 0, accepted);
    ++net.rfuMessagesReceived;
}

void receiveRfuConnectionResult(const uint8_t *data, size_t size) {
    if (size != 8 || data[7] > 1 || data[6] > 3 || !net.linkConfigured ||
        !hasPokemonRfuProfile())
        throw std::runtime_error("Invalid GBA RFU connection result");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    const uint16_t targetId = static_cast<uint16_t>(readInteger(data + 4, 2));
    drainDeferredRfuData();
    if (!gbaSystem->receiveRemoteRfuConnectionResult(
            sequence, targetId, data[6], data[7] != 0))
        throw std::runtime_error("GBA rejected RFU connection result");
    ++net.rfuMessagesReceived;
}

void receiveRfuData(const uint8_t *data, size_t size) {
    if (size < 6 || !net.linkConfigured || !hasPokemonRfuProfile())
        throw std::runtime_error("Invalid GBA RFU data message");
    const uint32_t sequence = static_cast<uint32_t>(readInteger(data, 4));
    const uint8_t payloadBytes = data[4];
    const uint8_t wordCount = data[5];
    if (payloadBytes > 127 ||
        wordCount != (payloadBytes + 3) / 4 ||
        wordCount + 1 > LOTUSGBA::GbaRfuRequestDecoder::MAX_PAYLOAD_WORDS ||
        size != 6 + static_cast<size_t>(wordCount) * 4)
        throw std::runtime_error("Invalid GBA RFU data message length");
    std::vector<uint32_t> frameWords;
    frameWords.reserve(wordCount);
    for (size_t index = 0; index < wordCount; ++index)
        frameWords.push_back(static_cast<uint32_t>(
            readInteger(data + 6 + index * 4, 4)));
    if (!net.deferredRfuData.empty()) {
        if (sequence != net.deferredRfuData.back().sequence + 1) {
            throw std::runtime_error("Out-of-order GBA RFU packet behind deferred data");
        }
        if (net.deferredRfuData.size() >= RFU_DATA_WINDOW) {
            logMessage(RETRO_LOG_ERROR,
                       "GBA RFU deferred receive window exhausted; disconnecting RFU session");
            net.deferredRfuData.clear();
            sendRfuDisconnect();
            gbaSystem->receiveRemoteRfuDisconnect();
            ++net.rfuMessagesReceived;
            return;
        }
        net.deferredRfuData.push_back(
            {sequence, payloadBytes, std::move(frameWords)});
        ++net.rfuMessagesReceived;
        return;
    }

    const auto result = gbaSystem->receiveRemoteRfuData(
        sequence, payloadBytes, frameWords);
    if (result == GbaSystem::RfuDataReceiveResult::DroppedDisconnected) {
        // The peer may have sent this before it observed our RFU reset. Drop
        // the stale payload but return its credit so its bounded send window
        // cannot deadlock while the games search for the adapter again.
        sendRfuDataAccepted(sequence);
        ++net.rfuMessagesReceived;
        return;
    }
    if (result != GbaSystem::RfuDataReceiveResult::Accepted) {
        if (result == GbaSystem::RfuDataReceiveResult::QueueFull) {
            net.deferredRfuData.push_back(
                {sequence, payloadBytes, std::move(frameWords)});
            ++net.rfuMessagesReceived;
            return;
        }
        const char *reason = "unknown";
        switch (result) {
        case GbaSystem::RfuDataReceiveResult::LinkDisabled:
            reason = "RFU link is disabled";
            break;
        case GbaSystem::RfuDataReceiveResult::NotConnected:
            reason = "RFU connection is not established";
            break;
        case GbaSystem::RfuDataReceiveResult::DroppedDisconnected:
            break;
        case GbaSystem::RfuDataReceiveResult::UnexpectedSequence:
            reason = "RFU data sequence is out of order";
            break;
        case GbaSystem::RfuDataReceiveResult::PayloadTooLarge:
            reason = "RFU data payload exceeds adapter capacity";
            break;
        case GbaSystem::RfuDataReceiveResult::QueueFull:
            reason = "RFU receive queue is full";
            break;
        case GbaSystem::RfuDataReceiveResult::Accepted:
            break;
        }
        char message[160];
        std::snprintf(message, sizeof(message),
                      "GBA rejected remote RFU data: seq=%u words=%u (%s)",
                      sequence, wordCount, reason);
        throw std::runtime_error(message);
    }
    ++net.rfuMessagesReceived;
}

void receiveRfuDisconnect(const uint8_t *, size_t size) {
    if (size != 0 || !net.rfuConfigured || !gbaSystem)
        throw std::runtime_error("Invalid GBA RFU disconnect message");
    clearRfuSendWindow();
    gbaSystem->queueRemoteRfuDisconnect(net.deferredRfuData.size());
    ++net.rfuMessagesReceived;
    logMessage(RETRO_LOG_INFO,
               "GBA Netplay peer reset the RFU adapter link");
}

void netpacketStart(uint16_t clientId, retro_netpacket_send_t send,
                    retro_netpacket_poll_receive_t pollReceive) try {
    if (net.send && net.localId == clientId) {
        net.send = send;
        net.pollReceive = pollReceive;
        return;
    }
    net = {};
    net.localId = clientId;
    net.send = send;
    net.pollReceive = pollReceive;
    net.connected = !net.host();
    logMessage(RETRO_LOG_INFO,
               net.host() ? "GBA Netplay packet transport started as host"
                          : "GBA Netplay packet transport started as client");
    if (linkChild)
        failNetplay("Start GBA Netplay with one ROM per device");
} catch (...) {
    failNetplay("Could not start GBA Netplay");
}

void clearPeerSession(const char *event) {
    logNetplayStatistics(event);
    if (net.rfuConfigured && gbaSystem)
        gbaSystem->disconnectRemoteRfuLink();
    else if (net.linkConfigured && gbaSystem)
        gbaSystem->disconnectRemoteMultiplayerLink();
    net = {};
}

void netpacketStop() {
    clearPeerSession("stopped");
}

void netpacketReceive(const void *data, size_t size, uint16_t clientId) try {
    if (!net.send || !net.connected || net.failed || !gbaSystem || clientId != net.peerId)
        return;
    ++net.packetsReceived;
    net.bytesReceived += size;
    const auto *bytes = static_cast<const uint8_t *>(data);
    if (!bytes || size < 5 || !std::equal(std::begin(PACKET_MAGIC),
                                         std::end(PACKET_MAGIC), bytes))
        throw std::runtime_error("Invalid GBA Netplay packet");
    const auto packetType = static_cast<PacketType>(bytes[4]);
    if (packetType == PacketType::RfuAdvertisement ||
        packetType == PacketType::RfuConnectionRequest ||
        packetType == PacketType::RfuConnectionResult ||
        packetType == PacketType::RfuData ||
        packetType == PacketType::RfuDataAccepted ||
        packetType == PacketType::RfuDisconnect) {
        const uint64_t count = net.rfuMessagesReceived + 1;
        if (count <= 32 || count % 256 == 0) {
            char message[128];
            std::snprintf(message, sizeof(message),
                          "GBA Netplay RFU packet received: type=%u size=%zu count=%llu",
                          bytes[4], size,
                          static_cast<unsigned long long>(count));
            logMessage(RETRO_LOG_INFO, message);
        }
    }
    switch (packetType) {
    case PacketType::Startup: receiveStartup(bytes + 5, size - 5); break;
    case PacketType::Ready: receiveReady(bytes + 5, size - 5); break;
    case PacketType::TransferStart:
        receiveTransferStart(bytes + 5, size - 5);
        break;
    case PacketType::TransferWord:
        receiveTransferWord(bytes + 5, size - 5);
        break;
    case PacketType::FrameProgress:
        receiveFrameProgress(bytes + 5, size - 5);
        break;
    case PacketType::DataBlock:
        receiveDataBlock(bytes + 5, size - 5);
        break;
    case PacketType::DataBlockAccepted:
        receiveDataBlockAccepted(bytes + 5, size - 5);
        break;
    case PacketType::RfuAdvertisement:
        receiveRfuAdvertisement(bytes + 5, size - 5);
        break;
    case PacketType::RfuConnectionRequest:
        receiveRfuConnectionRequest(bytes + 5, size - 5);
        break;
    case PacketType::RfuConnectionResult:
        receiveRfuConnectionResult(bytes + 5, size - 5);
        break;
    case PacketType::RfuData:
        receiveRfuData(bytes + 5, size - 5);
        break;
    case PacketType::RfuDataAccepted:
        receiveRfuDataAccepted(bytes + 5, size - 5);
        break;
    case PacketType::RfuDisconnect:
        receiveRfuDisconnect(bytes + 5, size - 5);
        break;
    default: throw std::runtime_error("Unknown GBA Netplay packet");
    }
} catch (const std::exception &error) {
    failNetplay(error.what());
} catch (...) {
    failNetplay("Could not process GBA Netplay packet");
}

void pollActiveLink() try {
    if (net.send && net.pollReceive && net.connected && !net.failed)
        net.pollReceive();
    drainDeferredRfuData();
    drainDeferredDataBlocks();
} catch (...) {
    failNetplay("Could not poll GBA Netplay");
}

void netpacketPoll() try {
    // The in-frame event pumps only service the active link. A new
    // handshake can replace gbaSystem, so run it outside GbaSystem::runFrame.
    pollActiveLink();
    if (net.send && net.connected && !net.failed) {
        if (!net.sentStartup && (net.host() || net.receivedStartup))
            sendStartup();
        if (net.sentStartup && net.receivedStartup && !net.linkConfigured)
            startRemoteEmulation();
    }
} catch (...) {
    failNetplay("Could not poll GBA Netplay");
}

bool netpacketConnected(uint16_t clientId) {
    if (!net.send || !net.host() || !gbaSystem || linkChild ||
        net.connected || net.failed)
        return false;
    net.peerId = clientId;
    net.epoch = static_cast<int64_t>(std::time(nullptr));
    net.connected = true;
    return true;
}

void netpacketDisconnected(uint16_t clientId) try {
    if (!net.connected || clientId != net.peerId)
        return;
    if (!net.host()) {
        failNetplay("GBA Netplay peer disconnected");
        return;
    }

    // RetroArch keeps the host transport open between clients. Drop the
    // handshake, queues and timing windows even if the same peer ID returns.
    const auto send = net.send;
    const auto pollReceive = net.pollReceive;
    clearPeerSession("disconnected");
    net.send = send;
    net.pollReceive = pollReceive;
    logMessage(RETRO_LOG_INFO, "GBA Netplay peer disconnected; waiting for a new peer");
} catch (...) {
    failNetplay("Could not clear GBA Netplay peer session");
}

const retro_netpacket_callback NETPACKET_CALLBACKS = {
    netpacketStart, netpacketReceive, netpacketStop, netpacketPoll,
    netpacketConnected, netpacketDisconnected, NETPACKET_PROTOCOL_VERSION};

} // namespace

extern "C" {

unsigned retro_api_version(void) { return RETRO_API_VERSION; }

void retro_set_environment(retro_environment_t callback) {
    environmentCallback = callback;
    if (environmentCallback) {
        // Not a RetroAchievements-supported core: opt out explicitly so
        // the frontend does not unlock achievements with this core.
        const bool supportAchievements = false;
        environmentCallback(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS,
                            const_cast<bool *>(&supportAchievements));
        bool noGame = false;
        environmentCallback(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
        registerCoreOptions();
        environmentCallback(RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO,
                            const_cast<retro_subsystem_info *>(SUBSYSTEMS));
    }
}

void retro_set_video_refresh(retro_video_refresh_t callback) { videoCallback = callback; }
void retro_set_audio_sample(retro_audio_sample_t callback) { audioCallback = callback; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) { audioBatchCallback = callback; }
void retro_set_input_poll(retro_input_poll_t callback) { inputPollCallback = callback; }
void retro_set_input_state(retro_input_state_t callback) { inputStateCallback = callback; }

void retro_init(void) {
    coreFaulted = false;
    if (environmentCallback) {
        if (!environmentCallback(
                RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE,
                const_cast<retro_netpacket_callback *>(&NETPACKET_CALLBACKS)))
            logMessage(RETRO_LOG_INFO,
                       "Frontend does not provide the GBA Netpacket interface");
        retro_log_callback logging{};
        if (environmentCallback(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging))
            logCallback = logging.log;
        enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
        useXrgb8888 = environmentCallback(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format);
        if (!useXrgb8888) {
            format = RETRO_PIXEL_FORMAT_0RGB1555;
            environmentCallback(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format);
        }
    }
}

void retro_deinit(void) {
    retro_unload_game();
    logCallback = nullptr;
    coreFaulted = false;
}

void retro_get_system_info(retro_system_info *info) {
    if (!info)
        return;
    info->library_name = "LotusGBA";
    info->library_version = LOTUS_CORE_VERSION;
    info->valid_extensions = "gba";
    info->need_fullpath = false;
    info->block_extract = false;
}

void retro_get_system_av_info(retro_system_av_info *info) {
    if (!info)
        return;
    info->geometry.base_width = linkChild ? 2 * WIDTH : WIDTH;
    info->geometry.base_height = HEIGHT;
    info->geometry.max_width = info->geometry.base_width;
    info->geometry.max_height = HEIGHT;
    info->geometry.aspect_ratio = static_cast<float>(info->geometry.base_width) / HEIGHT;
    info->timing.fps = GBA_FPS;
    info->timing.sample_rate = GbaSystem::AUDIO_SAMPLE_RATE;
}

void retro_set_controller_port_device(unsigned, unsigned) {}

void retro_reset(void) {
    if (!gbaSystem)
        return;
    if (net.send) {
        logMessage(RETRO_LOG_WARN, "End GBA Netplay before resetting");
        return;
    }
    try {
        gbaSystem->reset();
        if (linkChild)
            linkChild->reset();
        coreFaulted = false;
    } catch (const std::exception &error) {
        logMessage(RETRO_LOG_ERROR, error.what());
        coreFaulted = true;
    } catch (...) {
        logMessage(RETRO_LOG_ERROR, "Unexpected exception resetting LotusGBA");
        coreFaulted = true;
    }
}

void retro_run(void) {
    if (!gbaSystem || coreFaulted)
        return;
    try {
        netpacketPoll();
        if (inputPollCallback)
            inputPollCallback();
        if (net.send && net.connected && !net.linkConfigured && !net.failed) {
            submitVideo();
            return;
        }
        const auto result = [&]() {
            gbaSystem->setPressedButtons(readPressedButtons(0));
            if (linkChild) {
                linkChild->setPressedButtons(readPressedButtons(1));
                return gbaSystem->runLinkedFrame();
            }
            return gbaSystem->runFrame();
        }();
        logRemoteSioState();
        logRemoteGuestFrameRate();
        logEmeraldLinkErrorTrace();
        if (!result.success) {
            const auto &fault = linkChild && gbaSystem->fault().empty()
                ? linkChild->fault() : gbaSystem->fault();
            logMessage(RETRO_LOG_ERROR, fault.c_str());
            coreFaulted = true;
            return;
        }
        submitVideo();
        submitAudio();
    } catch (const std::exception &error) {
        logMessage(RETRO_LOG_ERROR, error.what());
        coreFaulted = true;
    } catch (...) {
        logMessage(RETRO_LOG_ERROR, "Unexpected exception during retro_run");
        coreFaulted = true;
    }
}

size_t retro_serialize_size(void) { return 0; }
bool retro_serialize(void *, size_t) { return false; }
bool retro_unserialize(const void *, size_t) { return false; }
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned, bool, const char *) {}

static bool validGame(const retro_game_info *game) {
    if (!game || !game->data || game->size < 0xC4 || game->size > 32 * 1024 * 1024) {
        logMessage(RETRO_LOG_ERROR, "GBA content must contain at least 0xC4 bytes and be at most 32 MiB");
        return false;
    }
    // Extension only (issue #58): a .gb/.gbc path is Game Boy content
    // loaded into the wrong core. No path (or no extension) keeps the
    // size check above as the only gate; the header is not inspected,
    // so homebrew with a zeroed/invalid header still loads.
    if (game->path && *game->path) {
        const std::string path(game->path);
        const size_t slash = path.find_last_of("/\\");
        const size_t dot = path.find_last_of('.');
        if (dot != std::string::npos &&
            (slash == std::string::npos || dot > slash) &&
            dot + 1 < path.size()) {
            std::string extension = path.substr(dot + 1);
            for (char &c : extension)
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            if (extension == "gb" || extension == "gbc") {
                logMessage(RETRO_LOG_ERROR,
                           "Game Boy content is not supported by LotusGBA; "
                           "load it with the LotusGB core");
                return false;
            }
        }
    }
    return true;
}

static std::vector<uint8_t> copyRom(const retro_game_info &game) {
    const auto *begin = static_cast<const uint8_t *>(game.data);
    return {begin, begin + game.size};
}

bool retro_load_game(const retro_game_info *game) {
    if (!validGame(game))
        return false;
    try {
        auto candidate = copyRom(*game);
        auto candidateBios = loadBios(readBiosStartupMode());
        const LinkDevice candidateDevice = readLinkDevice();
        const bool candidateAllowUnverified = readAllowUnverified();
        std::shared_ptr<std::vector<uint8_t>> candidateSaveFlash;
        std::shared_ptr<std::vector<uint8_t>> candidateRtc;
        if (gbaSystem && loadedRom == candidate) {
            candidateSaveFlash = gbaSystem->getSaveRamStorage();
            candidateRtc = gbaSystem->getRtcStorage();
        }
        auto candidateSystem = std::make_unique<GbaSystem>(
            candidate, candidateBios, std::move(candidateSaveFlash),
            std::move(candidateRtc));
        candidateSystem->setRfuAdapterEnabled(candidateDevice == LinkDevice::WirelessAdapter);
        candidateSystem->setAllowUnverifiedCartridges(candidateAllowUnverified);
        updateMemoryMap(candidateSystem.get());
        linkChild.reset();
        loadedRom = std::move(candidate);
        loadedBios = std::move(candidateBios);
        gbaSystem = std::move(candidateSystem);
        loadedLinkDevice = candidateDevice;
        loadedAllowUnverified = candidateAllowUnverified;
        coreFaulted = false;
        if (net.sentStartup || net.receivedStartup)
            failNetplay("GBA content changed during Netplay. Restart the session.");
    } catch (const std::exception &error) {
        logMessage(RETRO_LOG_ERROR, error.what());
        return false;
    } catch (...) {
        logMessage(RETRO_LOG_ERROR, "Unexpected error loading GBA content");
        return false;
    }
    return true;
}

bool retro_load_game_special(unsigned type, const retro_game_info *games, size_t count) {
    if (type != LINK_SUBSYSTEM || !games || count != 2) {
        logMessage(RETRO_LOG_ERROR, "GBA Link requires two ROMs");
        return false;
    }
    if (!validGame(&games[0]) || !validGame(&games[1]))
        return false;
    try {
        const auto bios = loadBios(readBiosStartupMode());
        const LinkDevice device = readLinkDevice();
        const bool allowUnverified = readAllowUnverified();
        auto parent = std::make_unique<GbaSystem>(copyRom(games[0]), bios);
        auto child = std::make_unique<GbaSystem>(copyRom(games[1]), bios);
        parent->setRfuAdapterEnabled(device == LinkDevice::WirelessAdapter);
        child->setRfuAdapterEnabled(device == LinkDevice::WirelessAdapter);
        parent->setAllowUnverifiedCartridges(allowUnverified);
        child->setAllowUnverifiedCartridges(allowUnverified);
        parent->connectLinkChild(*child);
        retro_unload_game();
        gbaSystem = std::move(parent);
        linkChild = std::move(child);
        updateMemoryMap(gbaSystem.get());
        loadedLinkDevice = device;
        loadedAllowUnverified = allowUnverified;
        return true;
    } catch (const std::exception &error) {
        logMessage(RETRO_LOG_ERROR, error.what());
    } catch (...) {
        logMessage(RETRO_LOG_ERROR, "Unexpected error loading the GBA Link subsystem");
    }
    return false;
}

void retro_unload_game(void) {
    netpacketStop();
    updateMemoryMap(nullptr);
    linkChild.reset();
    gbaSystem.reset();
    loadedRom.clear();
    loadedBios.clear();
    coreFaulted = false;
}
unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }
static GbaSystem *systemForMemory(unsigned id) {
    if (id == RETRO_MEMORY_SYSTEM_RAM)
        return gbaSystem.get();
    if (id == RETRO_MEMORY_SAVE_RAM || id == RETRO_MEMORY_RTC)
        return linkChild ? nullptr : gbaSystem.get();
    if (!linkChild)
        return nullptr;
    if (id == LINK_SRAM[0] || id == LINK_RTC[0])
        return gbaSystem.get();
    if (id == LINK_SRAM[1] || id == LINK_RTC[1])
        return linkChild.get();
    return nullptr;
}

void *retro_get_memory_data(unsigned id) {
    auto *system = systemForMemory(id);
    if (!system)
        return nullptr;
    if (id == RETRO_MEMORY_SYSTEM_RAM)
        return system->getExternalWorkRamData();
    return id == RETRO_MEMORY_RTC || id == LINK_RTC[0] || id == LINK_RTC[1]
        ? system->getRtcData() : system->getSaveRamData();
}

size_t retro_get_memory_size(unsigned id) {
    auto *system = systemForMemory(id);
    if (!system)
        return 0;
    if (id == RETRO_MEMORY_SYSTEM_RAM)
        return system->getExternalWorkRamSize();
    return id == RETRO_MEMORY_RTC || id == LINK_RTC[0] || id == LINK_RTC[1]
        ? system->getRtcSize() : system->getSaveRamSize();
}

} // extern "C"
