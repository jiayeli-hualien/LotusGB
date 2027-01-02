#include "libretro.h"
#include "callback_exception_boundary.hpp"
#include "netpacket_protocol.hpp"
#include "party_block.hpp"
#include "pokemon_link.hpp"
#include "../../tests/include/lcd_cadence_rom.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <stdexcept>
#include <vector>
#include <thread>
#include "netpacket_test_platform.hpp"
namespace test_platform = netpacket_test_platform;
#include "../../tests/include/cgb_test_rom.hpp"
#include "../../tests/include/cgb_compat_rom.hpp"

#ifndef LOTUSGB_LIBRETRO_TEST_ASSET_DIR
#error LOTUSGB_LIBRETRO_TEST_ASSET_DIR must name the test ROM assets directory
#endif

namespace {

constexpr unsigned WIDTH = 160;
constexpr unsigned HEIGHT = 144;

unsigned inputPollCount = 0;
unsigned videoRefreshCount = 0;
unsigned observedPitch = 0;
std::string hardwareModelOption = "auto";
bool modelOptionAdvertised = false;
bool achievementsOptedOut = false;
std::string netpacketTraceOption = "off";
bool netpacketTraceOptionAdvertised = false;
bool throwDuringModelRegistration = false;
bool frontendAcceptsXrgb8888 = true;
bool upPressed = false;
bool latchUpOnPoll = false;
bool pendingUpPressed = false;
unsigned buttonsPressed = 0;
unsigned audioBatchCallCount = 0;
size_t audioFrameCount = 0;
size_t nonzeroAudioSampleCount = 0;
std::vector<size_t> audioBatchSizes;
std::vector<int16_t> latestAudio;
std::array<uint32_t, WIDTH * HEIGHT> observedFrame{};
std::vector<retro_memory_descriptor> observedMemoryDescriptors;
unsigned memoryMapPublishCount = 0;
std::vector<void *> bankedDescriptorPtrHistory;

void expect(bool condition, const char *message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

std::vector<uint8_t> readBinary(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    expect(static_cast<bool>(file), "test asset opens");
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                std::istreambuf_iterator<char>());
}

std::vector<std::string> logMessages;
std::vector<retro_log_level> logLevels;
std::string systemDirectory;
bool accelerometerAvailable = false;
bool accelerometerEnabled = false;
unsigned accelerometerEnableCalls = 0;
unsigned accelerometerDisableCalls = 0;
unsigned accelerometerReadCalls = 0;
float accelerometerX = 0.5f;
float accelerometerY = -0.25f;
bool rumbleInterfaceAvailable = true;
std::vector<uint16_t> rumbleRequests;

bool frontendSetSensorState(unsigned port, retro_sensor_action action,
                            unsigned rate) {
    expect(port == 0, "cartridge accelerometer uses the primary controller port");
    if (action == RETRO_SENSOR_ACCELEROMETER_ENABLE) {
        expect(rate == 60, "core requests a frame-rate accelerometer sample");
        if (!accelerometerAvailable)
            return false;
        accelerometerEnabled = true;
        ++accelerometerEnableCalls;
        return true;
    }
    if (action == RETRO_SENSOR_ACCELEROMETER_DISABLE) {
        accelerometerEnabled = false;
        ++accelerometerDisableCalls;
        return true;
    }
    return false;
}

float frontendGetSensorInput(unsigned port, unsigned id) {
    expect(port == 0 && accelerometerEnabled,
           "core samples only an enabled primary-port accelerometer");
    ++accelerometerReadCalls;
    if (id == RETRO_SENSOR_ACCELEROMETER_X)
        return accelerometerX;
    if (id == RETRO_SENSOR_ACCELEROMETER_Y)
        return accelerometerY;
    return 0;
}

bool frontendSetRumbleState(unsigned port, retro_rumble_effect effect,
                            uint16_t strength) {
    expect(port == 0 && effect == RETRO_RUMBLE_STRONG,
           "cartridge rumble uses the primary strong motor");
    rumbleRequests.push_back(strength);
    return true;
}

void frontendLog(retro_log_level level, const char *format, ...) {
    char buffer[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    logMessages.emplace_back(buffer);
    logLevels.push_back(level);
}

const retro_subsystem_info *linkSubsystem = nullptr;
const retro_netpacket_callback *netpacketInterface = nullptr;
unsigned mockSerialRequests = 0;
unsigned mockDisconnectPolls = 0;
test_platform::Socket processNetpacketSocket = test_platform::invalidSocket;
uint16_t processNetpacketPeerId = 0;
bool processNetpacketPeerArmed = false;
unsigned processNetpacketPacketsSent = 0;
constexpr uint8_t processNetpacketArmedMarker = 0x01;

void mockNetpacketSend(int flags, const void *data, size_t size, uint16_t clientId) {
    expect((flags & RETRO_NETPACKET_RELIABLE) != 0 &&
           (flags & RETRO_NETPACKET_FLUSH_HINT) != 0 &&
           clientId == RETRO_NETPACKET_BROADCAST,
           "serial link sends reliable broadcast byte packets immediately");
    const auto *request = static_cast<const uint8_t *>(data);
    expect(size == 13, "core sends a thirteen-byte serial packet");
    if (request[4] == 9) {
        // Party block both-on hello; answer with our own hello so
        // negotiation completes, then ignore it.
        std::array<uint8_t, 13> hello{};
        std::copy(request, request + size, hello.begin());
        netpacketInterface->receive(hello.data(), hello.size(), 0);
        return;
    }
    expect(request[4] == 4, "internal clock sends a clock request");
    ++mockSerialRequests;
    std::array<uint8_t, 13> peerByte{};
    std::copy(request, request + size, peerByte.begin());
    peerByte[4] = 5; // External clock reply.
    peerByte[10] = 0x3C;
    netpacketInterface->receive(peerByte.data(), peerByte.size(), 0);
}

void mockNetpacketSendWithoutReply(int, const void *, size_t, uint16_t);
unsigned mockSerialReplyBudget = 0;
void mockNetpacketSendWithReplyBudget(int flags, const void *data, size_t size,
                                      uint16_t clientId) {
    const auto *request = static_cast<const uint8_t *>(data);
    if (size == 13 && request[4] == 9)
        return; // Ignore party hello.
    mockNetpacketSendWithoutReply(flags, data, size, clientId);
    if (mockSerialReplyBudget == 0)
        return;
    --mockSerialReplyBudget;
    std::array<uint8_t, 13> peerByte{};
    std::copy(request, request + size, peerByte.begin());
    peerByte[4] = 5; // External clock reply.
    peerByte[10] = 0x3C;
    netpacketInterface->receive(peerByte.data(), peerByte.size(), 0);
}

void mockNetpacketPollReceive() {}

std::vector<std::array<uint8_t, 13>> capturedNetpacketPackets;

void captureNetpacketSend(int, const void *data, size_t size, uint16_t) {
    std::array<uint8_t, 13> packet{};
    expect(size == packet.size(), "captured Netpacket packet is thirteen bytes");
    std::copy_n(static_cast<const uint8_t *>(data), packet.size(), packet.begin());
    capturedNetpacketPackets.push_back(packet);
}

std::array<uint8_t, 13> partyHelloPacket(bool ack) {
    return {'L', 'G', 'B', 'L', 9, 0, 0, 0, 0,
            static_cast<uint8_t>(ack ? 1 : 0), 1};
}

bool isPartyHello(const std::array<uint8_t, 13> &packet, bool ack) {
    return packet[4] == 9 && packet[9] == (ack ? 1 : 0);
}

void mockNetpacketSendWithoutReply(int flags, const void *data, size_t size,
                                   uint16_t clientId) {
    expect((flags & RETRO_NETPACKET_RELIABLE) != 0 &&
               (flags & RETRO_NETPACKET_FLUSH_HINT) != 0 &&
               clientId == RETRO_NETPACKET_BROADCAST && data && size == 13 &&
               (static_cast<const uint8_t *>(data)[4] == 4 ||
                static_cast<const uint8_t *>(data)[4] == 5 ||
                static_cast<const uint8_t *>(data)[4] == 9),
           "core publishes a clock request or reply as a reliable byte packet");
    if (static_cast<const uint8_t *>(data)[4] == 4 ||
        static_cast<const uint8_t *>(data)[4] == 5)
        ++mockSerialRequests;
}

void mockNetpacketDisconnectDuringPoll() {
    ++mockDisconnectPolls;
    netpacketInterface->disconnected(1);
}

void processNetpacketSend(int flags, const void *data, size_t size,
                          uint16_t clientId) {
    expect((flags & RETRO_NETPACKET_RELIABLE) != 0 &&
               (flags & RETRO_NETPACKET_FLUSH_HINT) != 0 &&
               clientId == RETRO_NETPACKET_BROADCAST && data && size == 13 &&
               processNetpacketSocket != test_platform::invalidSocket,
           "two-process serial traffic uses reliable broadcast packets");
    const auto written = test_platform::sendPacket(processNetpacketSocket, data, size);
    expect(written >= 0 && static_cast<size_t>(written) == size,
           "two-process serial packet reaches the relay");
    ++processNetpacketPacketsSent;
}

void processNetpacketPollReceive() {
    std::array<uint8_t, 64 * 1024> packet{};
    while (true) {
        const auto size = test_platform::receivePacket(processNetpacketSocket, packet.data(),
                                                           packet.size(), true);
        if (size < 0 && errno == EINTR)
            continue;
        if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return;
        expect(size > 0, "two-process serial receive remains connected");
        if (size == 1 && packet[0] == processNetpacketArmedMarker) {
            processNetpacketPeerArmed = true;
            continue;
        }
        netpacketInterface->receive(packet.data(), static_cast<size_t>(size),
                                    processNetpacketPeerId);
    }
}

bool environmentCallback(unsigned command, void *data) {
    if (command == RETRO_ENVIRONMENT_SET_MEMORY_MAPS) {
        const auto &map = *static_cast<const retro_memory_map *>(data);
        observedMemoryDescriptors.assign(map.descriptors,
                                         map.descriptors + map.num_descriptors);
        ++memoryMapPublishCount;
        if (map.num_descriptors >= 2 &&
            (bankedDescriptorPtrHistory.empty() ||
             bankedDescriptorPtrHistory.back() != map.descriptors[1].ptr))
            bankedDescriptorPtrHistory.push_back(map.descriptors[1].ptr);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS) {
        achievementsOptedOut = !*static_cast<const bool *>(data);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO) {
        linkSubsystem = static_cast<const retro_subsystem_info *>(data);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE) {
        netpacketInterface = static_cast<const retro_netpacket_callback *>(data);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_VARIABLES) {
        if (throwDuringModelRegistration) throw std::runtime_error("model option registration failure");
        const auto *variables = static_cast<const retro_variable *>(data);
        for (; variables->key; ++variables) {
            if (std::string(variables->key) == "lotusgb_model") {
                modelOptionAdvertised = std::string(variables->value).find("auto|dmg|cgb") != std::string::npos;
            } else if (std::string(variables->key) == "lotusgb_netpacket_trace") {
                netpacketTraceOptionAdvertised =
                    std::string(variables->value).find("off|on") != std::string::npos;
            }
        }
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_VARIABLE) {
        auto *variable = static_cast<retro_variable *>(data);
        const std::string key(variable->key);
        if (key == "lotusgb_model" && !hardwareModelOption.empty()) {
            variable->value = hardwareModelOption.c_str(); return true;
        }
        if (key == "lotusgb_netpacket_trace" && !netpacketTraceOption.empty()) {
            variable->value = netpacketTraceOption.c_str(); return true;
        }
        return false;
    }
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE) {
        static_cast<retro_log_callback *>(data)->log = frontendLog;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_SENSOR_INTERFACE) {
        auto *sensor = static_cast<retro_sensor_interface *>(data);
        sensor->set_sensor_state = frontendSetSensorState;
        sensor->get_sensor_input = frontendGetSensorInput;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE) {
        if (!rumbleInterfaceAvailable)
            return false;
        static_cast<retro_rumble_interface *>(data)->set_rumble_state =
            frontendSetRumbleState;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT) {
        const unsigned pixelFormat = *static_cast<unsigned *>(data);
        expect(pixelFormat == RETRO_PIXEL_FORMAT_XRGB8888,
               "core requests XRGB8888 output");
        return frontendAcceptsXrgb8888;
    }
    if (command == RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS)
        return true;
    if (command == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY) {
        if (systemDirectory.empty())
            return false;
        *static_cast<const char **>(data) = systemDirectory.c_str();
        return true;
    }
    return false;
}

void inputPollCallback() {
    ++inputPollCount;
    if (latchUpOnPoll)
        upPressed = pendingUpPressed;
}

int16_t inputStateCallback(unsigned port, unsigned device, unsigned index,
                           unsigned id) {
    if (port == 0 && device == RETRO_DEVICE_JOYPAD && index == 0 && id < 16 &&
        (buttonsPressed & (1u << id)))
        return 1;
    if (port == 0 && device == RETRO_DEVICE_JOYPAD && index == 0 &&
        id == RETRO_DEVICE_ID_JOYPAD_UP && upPressed)
        return 1;
    return 0;
}

void videoRefreshCallback(const void *data, unsigned width, unsigned height,
                          size_t pitch) {
    ++videoRefreshCount;
    expect(data != nullptr, "core returns a video frame");
    expect(width == WIDTH && height == HEIGHT,
           "core returns native 160x144 dimensions");
    const size_t bytesPerPixel = frontendAcceptsXrgb8888 ? sizeof(uint32_t)
                                                       : sizeof(uint16_t);
    expect(pitch == WIDTH * bytesPerPixel,
           "core reports the negotiated video pitch in bytes");
    observedPitch = static_cast<unsigned>(pitch);
    const auto *pixels = static_cast<const uint8_t *>(data);
    if (frontendAcceptsXrgb8888) {
        std::memcpy(observedFrame.data(), pixels, sizeof(observedFrame));
    } else {
        for (size_t i = 0; i < observedFrame.size(); ++i) {
            uint16_t pixel = 0;
            std::memcpy(&pixel, pixels + i * sizeof(pixel), sizeof(pixel));
            const auto expand = [](unsigned channel) {
                return (channel << 3) | (channel >> 2);
            };
            observedFrame[i] = (expand((pixel >> 10) & 31) << 16) |
                              (expand((pixel >> 5) & 31) << 8) |
                               expand(pixel & 31);
        }
    }
}

size_t audioSampleBatchCallback(const int16_t *data, size_t frames) {
    ++audioBatchCallCount;
    latestAudio.assign(data, data + frames * 2);
    audioFrameCount += frames;
    audioBatchSizes.push_back(frames);
    for (size_t i = 0; i < frames * 2; ++i)
        nonzeroAudioSampleCount += data[i] != 0;
    return frames;
}

void testLibretroLoadsAcid2AndPublishesReferenceFrame() {
    const std::string assetDir = LOTUSGB_LIBRETRO_TEST_ASSET_DIR;
    const std::vector<uint8_t> rom = readBinary(assetDir + "/dmg-acid2/dmg-acid2.gb");
    const std::vector<uint8_t> expected =
        readBinary(assetDir + "/dmg-acid2/reference-shades.bin");

    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(!retro_load_game(nullptr), "core rejects missing game content");

    std::vector<uint8_t> unsupported = rom;
    unsupported[0x0147] = 0x20; // MBC6 remains unsupported.
    retro_game_info unsupportedGame{};
    unsupportedGame.data = unsupported.data();
    unsupportedGame.size = unsupported.size();
    expect(!retro_load_game(&unsupportedGame),
           "core rejects cartridge mappers it does not implement");

    expect(retro_load_game(&game), "core loads a ROM-only homebrew cartridge");
    for (unsigned frame = 0; frame < 10; ++frame)
        retro_run();

    expect(inputPollCount == 10,
           "core polls frontend input once per video frame");
    expect(videoRefreshCount == 10,
           "core publishes exactly one video frame per retro_run call");
    expect(observedPitch == WIDTH * sizeof(uint32_t),
           "core keeps a stable XRGB8888 video pitch");
    expect(expected.size() == observedFrame.size(),
           "reference frame has the expected pixel count");

    for (size_t i = 0; i < expected.size(); ++i) {
        const uint8_t gray = static_cast<uint8_t>(255 - expected[i] * 85);
        const uint32_t expectedPixel = (static_cast<uint32_t>(gray) << 16) |
                                       (static_cast<uint32_t>(gray) << 8) | gray;
        if (observedFrame[i] != expectedPixel) {
            std::cerr << "FAIL: libretro frame differs at pixel " << i
                      << ": got 0x" << std::hex << observedFrame[i]
                      << ", expected 0x" << expectedPixel << std::dec << '\n';
            std::exit(EXIT_FAILURE);
        }
    }
}

std::array<uint32_t, WIDTH * HEIGHT> runPongWithUpButton(
    const std::vector<uint8_t> &rom, bool holdUp) {
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game), "core loads the ROM-only Pong game");

    inputPollCount = 0;
    videoRefreshCount = 0;
    upPressed = holdUp;
    constexpr unsigned FRAMES = 60;
    for (unsigned frame = 0; frame < FRAMES; ++frame)
        retro_run();

    expect(inputPollCount == FRAMES,
           "Pong run polls input once for every frame");
    expect(videoRefreshCount == FRAMES,
           "Pong run publishes one frame for every retro_run call");
    const auto result = observedFrame;
    retro_unload_game();
    return result;
}

size_t countDarkPixels(const std::array<uint32_t, WIDTH * HEIGHT> &frame,
                       unsigned xBegin, unsigned xEnd,
                       unsigned yBegin, unsigned yEnd) {
    size_t count = 0;
    for (unsigned y = yBegin; y < yEnd; ++y) {
        for (unsigned x = xBegin; x < xEnd; ++x) {
            const uint32_t pixel = frame[y * WIDTH + x];
            const uint8_t red = static_cast<uint8_t>((pixel >> 16) & 0xFF);
            const uint8_t green = static_cast<uint8_t>((pixel >> 8) & 0xFF);
            const uint8_t blue = static_cast<uint8_t>(pixel & 0xFF);
            if (red < 250 || green < 250 || blue < 250)
                ++count;
        }
    }
    return count;
}

void testLibretroInputChangesPongGameplayFrame() {
    const std::string assetDir = LOTUSGB_LIBRETRO_TEST_ASSET_DIR;
    const std::vector<uint8_t> rom = readBinary(assetDir + "/gb-pong/gb-pong.gb");
    const auto neutralFrame = runPongWithUpButton(rom, false);
    const auto upFrame = runPongWithUpButton(rom, true);

    size_t differingPixels = 0;
    for (size_t i = 0; i < neutralFrame.size(); ++i)
        differingPixels += neutralFrame[i] != upFrame[i];
    expect(differingPixels > 0,
           "holding D-Pad Up changes the Pong gameplay frame");
    expect(countDarkPixels(neutralFrame, 4, 12, 50, 100) > 100 &&
               countDarkPixels(neutralFrame, 4, 12, 10, 40) < 16,
           "neutral Pong leaves the player's paddle in the middle of the screen");
    expect(countDarkPixels(upFrame, 4, 12, 10, 40) > 100 &&
               countDarkPixels(upFrame, 4, 12, 50, 100) < 16,
           "holding Up moves the player's paddle from the middle to the top");
}

void testLibretroPongInputResponse() {
    // Compare identical saved game states, restricting observations to the
    // player's paddle so ball/score animation cannot count as input response.
    const auto rom = readBinary(std::string(LOTUSGB_LIBRETRO_TEST_ASSET_DIR) +
                                "/gb-pong/gb-pong.gb");
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    constexpr unsigned WINDOW = 6;
    constexpr unsigned SAMPLES = 24;
    using Paddle = std::array<uint32_t, 8 * HEIGHT>;
    const auto paddle = [] {
        Paddle result{};
        for (unsigned y = 0; y < HEIGHT; ++y)
            std::copy_n(observedFrame.begin() + y * WIDTH + 4, 8,
                        result.begin() + y * 8);
        return result;
    };
    for (bool xrgb : {true, false}) {
        retro_unload_game();
        retro_deinit();
        frontendAcceptsXrgb8888 = xrgb;
        retro_init();
        expect(retro_load_game(&game), "Pong loads for input response measurement");
        logLevels.clear();
        latchUpOnPoll = true;
        pendingUpPressed = false;
        for (unsigned i = 0; i < 60; ++i) retro_run();
        std::array<unsigned, WINDOW + 1> pressHistogram{};
        std::array<unsigned, WINDOW + 1> releaseHistogram{};
        for (unsigned sample = 0; sample < SAMPLES; ++sample) {
            std::vector<uint8_t> saved(retro_serialize_size());
            expect(retro_serialize(saved.data(), saved.size()), "save neutral Pong checkpoint");
            std::array<std::array<Paddle, WINDOW>, 3> branches{};
            for (unsigned branch = 0; branch < branches.size(); ++branch) {
                expect(retro_unserialize(saved.data(), saved.size()), "restore input comparison checkpoint");
                for (unsigned frame = 0; frame < WINDOW; ++frame) {
                    // Neutral, held Up, and a one-poll Up pulse followed by release.
                    pendingUpPressed = branch == 1 || (branch == 2 && frame == 0);
                    const unsigned polls = inputPollCount;
                    const unsigned videos = videoRefreshCount;
                    retro_run();
                    expect(inputPollCount == polls + 1 && videoRefreshCount == videos + 1,
                           "input measurement receives one fresh poll and video per run");
                    branches[branch][frame] = paddle();
                }
            }
            unsigned press = 0, pulse = 0, release = 0;
            for (unsigned frame = 0; frame < WINDOW; ++frame) {
                if (!press && branches[1][frame] != branches[0][frame]) press = frame + 1;
                if (!pulse && branches[2][frame] != branches[0][frame]) pulse = frame + 1;
                if (frame > 0 && !release && branches[2][frame] != branches[1][frame])
                    release = frame; // Calls counted from the release poll.
            }
            expect(press > 0 && press <= 3, "Pong paddle responds within three calls including press");
            expect(pulse == press, "one-poll Up pulse is visible at the same time as held Up");
            expect(release > 0 && release <= 3, "Pong responds within three calls including release");
            ++pressHistogram[press];
            ++releaseHistogram[release];
            expect(retro_unserialize(saved.data(), saved.size()), "return to neutral sample timeline");
            pendingUpPressed = false;
            retro_run();
        }
        std::cout << "Pong input response (" << (xrgb ? "XRGB8888" : "0RGB1555")
                  << "): " << SAMPLES << " checkpoints, press/release call histograms:";
        for (unsigned call = 1; call <= WINDOW; ++call)
            std::cout << ' ' << call << '=' << pressHistogram[call] << '/'
                      << releaseHistogram[call];
        std::cout << "; one-poll pulses preserved\n";
        expect(std::find(logLevels.begin(), logLevels.end(), RETRO_LOG_ERROR) == logLevels.end(),
               "Pong input measurement executes without core errors");
        latchUpOnPoll = false;
        pendingUpPressed = upPressed = false;
        retro_unload_game();
    }
    retro_deinit();
    frontendAcceptsXrgb8888 = true;
    retro_init();
}

void testLibretroPublishesPulseChannelAudio() {
    std::vector<uint8_t> rom(0x8000, 0x00);
    const uint8_t program[] = {
        0x3E, 0xF0, 0xE0, 0x12, // NR12: enable channel 1 DAC at volume 15
        0x3E, 0x80, 0xE0, 0x11, // NR11: 50% duty
        0x3E, 0x77, 0xE0, 0x24, // NR50: full output volume
        0x3E, 0x11, 0xE0, 0x25, // NR51: route channel 1 left and right
        0x3E, 0x00, 0xE0, 0x13, // NR13: frequency low
        0x3E, 0x86, 0xE0, 0x14, // NR14: trigger channel 1
        0x18, 0xFE,             // loop forever
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    rom[0x147] = 0x00; // ROM-only cartridge

    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game), "core loads the pulse-channel test ROM");

    audioBatchCallCount = 0;
    audioFrameCount = 0;
    nonzeroAudioSampleCount = 0;
    audioBatchSizes.clear();
    retro_run();
    retro_run();

    expect(audioBatchCallCount == 2,
           "core submits one audio batch per video frame");
    expect(audioFrameCount > 0,
           "core submits audio frames to the frontend");
#ifndef LOTUSGB_TEST_FIXED_FRAME_STEP
    constexpr size_t FIRST_AUDIO_BATCH = 751, FIRST_TWO_TOTAL = 1555;
#else
    constexpr size_t FIRST_AUDIO_BATCH = 803, FIRST_TWO_TOTAL = 1607;
#endif
    expect(audioBatchSizes.size() == 2 && audioBatchSizes[0] == FIRST_AUDIO_BATCH &&
               audioBatchSizes[1] == 804 && audioFrameCount == FIRST_TWO_TOTAL,
           "audio sample batches follow the 48 kHz clock across video frames");
    expect(nonzeroAudioSampleCount > 0,
           "channel 1 ROM output reaches the frontend as non-silent PCM");
    constexpr uint64_t CALLS = 240, FRAME_T = 70224;
    for (unsigned call = 2; call < CALLS; ++call) {
        retro_run();
        expect(audioBatchSizes.back() == 803 || audioBatchSizes.back() == 804,
               "steady LCD-on callbacks keep the nominal 803/804 PCM cadence");
    }
#ifndef LOTUSGB_TEST_FIXED_FRAME_STEP
    constexpr uint64_t TOTAL_T = 65664 + (CALLS - 1) * FRAME_T;
#else
    constexpr uint64_t TOTAL_T = CALLS * FRAME_T;
#endif
    expect(audioBatchCallCount == CALLS && audioFrameCount == TOTAL_T * 48000 / 4194304,
           "longer audio run has no cumulative sample drift for its emulated time");
    std::cout << "Steady audio: " << CALLS << " callbacks, " << audioFrameCount
              << " stereo frames, exact 48 kHz clock total\n";
    retro_unload_game();
}

void testLibretroLcdRestartKeepsProgressAndCoherentCallbacks() {
    const auto rom = TestRom::lcdRestartCadence();
    retro_game_info game{}; game.data = rom.data(); game.size = rom.size();
    for (bool xrgb : {true, false}) {
        retro_deinit(); frontendAcceptsXrgb8888 = xrgb; retro_init();
        expect(retro_load_game(&game), "LCD restart cadence ROM loads");
        logLevels.clear(); audioFrameCount = 0;
        unsigned black = 0, white = 0;
        for (unsigned call = 0; call < 60; ++call) {
            const auto polls = inputPollCount, videos = videoRefreshCount;
            retro_run();
            expect(inputPollCount == polls + 1 && videoRefreshCount == videos + 1,
                   "LCD restart keeps one input poll and video callback per run");
            const auto color = observedFrame.front();
            expect((color == 0 || color == 0xFFFFFF) &&
                       std::all_of(observedFrame.begin(), observedFrame.end(),
                                   [color](uint32_t pixel) { return pixel == color; }),
                   "LCD restart never submits a mixed unfinished frame");
            black += color == 0; white += color == 0xFFFFFF;
        }
        const auto *ram = static_cast<const uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        expect(ram && ram[0] > 10 && white > 0,
               "LCD restart keeps CPU progress and observes LCD-off output");
        expect(std::find(logLevels.begin(), logLevels.end(), RETRO_LOG_ERROR) == logLevels.end(),
               "LCD restart does not fault emulation");
#ifndef LOTUSGB_TEST_FIXED_FRAME_STEP
        expect(black > 0, "VBlank stepping observes the completed black frames before LCD-off clears them");
        expect(audioFrameCount < 60 * 70224ULL * 48000 / 4194304,
               "VBlank restart exposes shorter time per callback instead of hiding it with padded PCM");
        expect(logLevels.empty(),
               "bounded presentation repeats during LCD restart are expected and produce no fault diagnostics");
#else
        // A fixed callback need not intersect the short interval between
        // completion and LCD-off clearing the snapshot. Record the observed
        // colors instead of asserting it sees each intermediate LCD state.
        expect(audioFrameCount == 60 * 70224ULL * 48000 / 4194304,
               "fixed stepping retains nominal audio/time cadence through LCD restart");
#endif
        std::cout << "LCD restart (" << (xrgb ? "XRGB8888" : "0RGB1555")
                  << "): 60 callbacks, " << audioFrameCount << " audio frames, "
                  << static_cast<unsigned>(ram[0]) << " restart iterations, black/white="
                  << black << '/' << white << '\n';
        retro_unload_game();
    }
    retro_deinit(); frontendAcceptsXrgb8888 = true; retro_init();
}

void testLibretroLoadsMaximumMbc5RomSize() {
    std::vector<uint8_t> rom(0x800000, 0x00);
    rom[0x0147] = 0x19; // MBC5
    rom[0x0148] = 0x08; // 8 MiB ROM
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();

    expect(retro_load_game(&game), "core loads an 8 MiB MBC5 ROM");
    retro_unload_game();

    rom.resize(0x804000);
    game.size = rom.size();
    expect(!retro_load_game(&game), "core rejects ROMs larger than 8 MiB");
}

void testLibretroExposesMbc1BatteryRam() {
    std::vector<uint8_t> rom(0x8000, 0x00);
    const uint8_t program[] = {
        0x3E, 0x0A,             // LD A, $0A
        0xEA, 0x00, 0x00,       // LD ($0000), A (enable cartridge RAM)
        0x3E, 0x5A,             // LD A, $5A
        0xEA, 0x00, 0xA0,       // LD ($A000), A
        0x18, 0xFE,             // loop forever
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x0100);
    rom[0x0147] = 0x03; // MBC1 + RAM + battery
    rom[0x0148] = 0x00; // 32 KiB ROM
    rom[0x0149] = 0x02; // 8 KiB external RAM

    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game),
           "core loads an original-header MBC1 battery cartridge");
    for (unsigned frame = 0; frame < 2; ++frame)
        retro_run();

    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x2000,
           "libretro reports the cartridge's declared external RAM size");
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr && saveRam[0] == 0x5A,
           "CPU writes to MBC1 RAM reach the libretro save RAM buffer");
    uint8_t *stableSaveRamPointer = saveRam;
    saveRam[0] = 0xA5;
    retro_reset();
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam == stableSaveRamPointer && saveRam[0] == 0xA5,
           "system reset keeps the frontend-owned save RAM buffer stable");
    expect(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM) == nullptr &&
               retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM) == 0,
           "core does not report an unsupported memory type");
    retro_unload_game();
}

void testLibretroExecutesMbc1BankAndRestoresBatteryRam() {
    auto makeRom = [](bool incrementSavedValue) {
        std::vector<uint8_t> rom(0x20000, 0x00); // Eight 16 KiB banks.
        const uint8_t bankZeroProgram[] = {
            0x3E, 0x0A,             // LD A, $0A
            0xEA, 0x00, 0x00,       // LD ($0000), A (enable cartridge RAM)
            0x3E, 0x02,             // LD A, bank 2
            0xEA, 0x00, 0x20,       // LD ($2000), A (select ROM bank 2)
            0xCD, 0x00, 0x40,       // CALL $4000 (execute bank 2)
            0x18, 0xFE,             // Loop forever after returning.
        };
        std::copy(std::begin(bankZeroProgram), std::end(bankZeroProgram),
                  rom.begin() + 0x0100);

        if (incrementSavedValue) {
            const uint8_t bankTwoProgram[] = {
                0xFA, 0x00, 0xA0,   // LD A, ($A000)
                0x3C,               // INC A
                0xEA, 0x00, 0xA0,   // LD ($A000), A
                0xC9,               // RET
            };
            std::copy(std::begin(bankTwoProgram), std::end(bankTwoProgram),
                      rom.begin() + 0x8000);
        } else {
            const uint8_t bankTwoProgram[] = {
                0x3E, 0xA5,         // LD A, $A5
                0xEA, 0x00, 0xA0,   // LD ($A000), A
                0xC9,               // RET
            };
            std::copy(std::begin(bankTwoProgram), std::end(bankTwoProgram),
                      rom.begin() + 0x8000);
        }

        rom[0x0147] = 0x03; // MBC1 + RAM + battery
        rom[0x0148] = 0x02; // 128 KiB ROM
        rom[0x0149] = 0x02; // 8 KiB external RAM
        return rom;
    };

    std::vector<uint8_t> rom = makeRom(false);
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game),
           "core loads an MBC1 game with multiple ROM banks");
    for (unsigned frame = 0; frame < 2; ++frame)
        retro_run();

    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x2000,
           "MBC1 game exposes its declared battery RAM");
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr && saveRam[0] == 0xA5,
           "CPU executes bank 2 and writes its result to MBC1 battery RAM");
    const std::vector<uint8_t> restoredSave(saveRam, saveRam + 0x2000);

    retro_unload_game();
    rom = makeRom(true);
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game),
           "core reloads a second MBC1 game instance");
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr,
           "reloaded MBC1 game exposes a writable save block");
    std::copy(restoredSave.begin(), restoredSave.end(), saveRam);
    for (unsigned frame = 0; frame < 2; ++frame)
        retro_run();
    expect(saveRam[0] == 0xA6,
           "banked MBC1 code reads restored SRAM, updates it, and writes it back");
    retro_unload_game();
}

void testLibretroExposesMbc2BatteryRam() {
    std::vector<uint8_t> rom(0x8000, 0x00);
    const uint8_t program[] = {
        0x3E, 0x0A,             // LD A, $0A
        0xEA, 0x00, 0x00,       // LD ($0000), A (enable MBC2 RAM)
        0xFA, 0x00, 0xA0,       // LD A, ($A000) (upper nibble reads as $F)
        0x3C,                   // INC A
        0xEA, 0x00, 0xA0,       // LD ($A000), A (store the incremented nibble)
        0x18, 0xFE,             // loop forever
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x0100);
    rom[0x0147] = 0x06; // MBC2 + battery
    rom[0x0148] = 0x00; // 32 KiB ROM
    rom[0x0149] = 0x00; // MBC2 RAM is built into the mapper

    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game),
           "core loads an original-header MBC2 battery cartridge");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x0200,
           "libretro reports MBC2 RAM as 512 bytes");
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr,
           "MBC2 battery cartridge exposes its save RAM buffer");
    saveRam[0] = 0x04; // Simulate a frontend restoring an existing .srm.
    retro_run();
    expect(saveRam[0] == 0x05,
           "MBC2 game reads restored progress and writes the updated nibble");

    const std::vector<uint8_t> frontendSave(saveRam, saveRam + 0x0200);
    uint8_t *stableSaveRamPointer = saveRam;
    retro_reset();
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam == stableSaveRamPointer && saveRam[0] == 0x05,
           "MBC2 system reset preserves the frontend-owned save buffer");

    retro_unload_game();
    expect(retro_load_game(&game),
           "core reloads the MBC2 battery cartridge after unloading it");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x0200,
           "reloaded MBC2 cartridge exposes the same 512-byte save RAM");
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr, "reloaded MBC2 cartridge exposes save RAM data");
    std::copy(frontendSave.begin(), frontendSave.end(), saveRam);
    expect(saveRam[0] == 0x05,
           "frontend can restore MBC2 progress before execution");
    retro_run();
    expect(saveRam[0] == 0x06,
           "reloaded MBC2 game reads and advances its restored progress");
    retro_unload_game();
}

void testMbc7LibretroSensorAndBatteryContract() {
    retro_unload_game();
    std::vector<uint8_t> rom(0x8000, 0x00);
    const uint8_t program[] = {
        0x3E, 0x0A,             // LD A, $0A
        0xEA, 0x00, 0x00,       // LD ($0000), A (MBC7 gate 1)
        0x3E, 0x48,             // LD A, $48 (register gate and rumble)
        0xEA, 0x00, 0x40,       // LD ($4000), A
        0x18, 0xFE,             // loop forever
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x0100);
    rom[0x0143] = 0x80;
    rom[0x0147] = 0x22;
    rom[0x0148] = 0;
    rom[0x0149] = 0;
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();

    accelerometerAvailable = true;
    accelerometerEnabled = false;
    const unsigned readsBefore = accelerometerReadCalls;
    const unsigned enablesBefore = accelerometerEnableCalls;
    const unsigned disablesBefore = accelerometerDisableCalls;
    rumbleRequests.clear();
    expect(retro_load_game(&game), "libretro accepts MBC7 cartridges");
    expect(accelerometerEnabled &&
               accelerometerEnableCalls == enablesBefore + 1,
           "MBC7 content enables the frontend accelerometer");
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam && retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x100,
           "libretro exposes the MBC7 EEPROM as a 256-byte battery block");
    retro_run();
    expect(accelerometerReadCalls == readsBefore + 2,
           "each MBC7 run samples both accelerometer axes");
    expect(rumbleRequests == std::vector<uint16_t>{0xFFFF},
           "MBC7 register bit 3 drives the frontend rumble motor");
    std::vector<uint8_t> snapshot(retro_serialize_size());
    expect(retro_serialize(snapshot.data(), snapshot.size()) && snapshot[8] == 13,
           "MBC7 sensor and rumble probe serialize in the current CGB state format");
    const uint32_t usedSize = static_cast<uint32_t>(snapshot[16]) |
        (static_cast<uint32_t>(snapshot[17]) << 8) |
        (static_cast<uint32_t>(snapshot[18]) << 16) |
        (static_cast<uint32_t>(snapshot[19]) << 24);
    expect(usedSize >= 42,
           "MBC7 snapshot includes its live cartridge sensor values");
    const size_t mbc7State = usedSize - 42;
    const uint16_t savedX = static_cast<uint16_t>(snapshot[mbc7State + 3] |
        (static_cast<uint16_t>(snapshot[mbc7State + 4]) << 8));
    const uint16_t savedY = static_cast<uint16_t>(snapshot[mbc7State + 5] |
        (static_cast<uint16_t>(snapshot[mbc7State + 6]) << 8));
    expect(savedX == 0x8198 && savedY == 0x81B4,
           "libretro acceleration maps rightward X negative and upward Y positive into MBC7 units");
    expect(snapshot[mbc7State + 1] == 0x48,
           "CGB snapshot preserves enabled MBC7 RAM gate and active rumble bit");
    retro_reset();
    expect(accelerometerEnabled,
           "system reset keeps the MBC7 frontend sensor enabled");
    expect(rumbleRequests == std::vector<uint16_t>({0xFFFF, 0}),
           "reset stops MBC7 rumble before replacing the cartridge instance");
    expect(retro_unserialize(snapshot.data(), snapshot.size()) &&
               rumbleRequests == std::vector<uint16_t>({0xFFFF, 0, 0xFFFF}),
           "restoring an active MBC7 snapshot restarts frontend rumble");
    retro_run();
    expect(accelerometerReadCalls == readsBefore + 4,
           "MBC7 samples resume after a system reset");
    retro_unload_game();
    expect(!accelerometerEnabled &&
               accelerometerDisableCalls == disablesBefore + 1,
           "unloading MBC7 disables its frontend accelerometer");
    expect(rumbleRequests == std::vector<uint16_t>({0xFFFF, 0, 0xFFFF, 0}),
           "unloading an MBC7 game stops the frontend rumble motor");

    accelerometerAvailable = false;
    logMessages.clear();
    expect(retro_load_game(&game),
           "MBC7 remains usable when the frontend has no accelerometer");
    expect(!accelerometerEnabled &&
               std::any_of(logMessages.begin(), logMessages.end(),
                   [](const std::string &message) {
                       return message.find("neutral sensor values") !=
                              std::string::npos;
                   }),
           "missing sensor support is reported with a neutral-value fallback");
    retro_run();
    expect(accelerometerReadCalls == readsBefore + 4,
           "neutral MBC7 fallback does not call unavailable sensor input");
    retro_unload_game();
    accelerometerAvailable = false;
}

void testLibretroPersistsMbc5BatteryRamAcrossFrontendReload() {
    std::vector<uint8_t> rom(0x8000, 0x00);
    const uint8_t program[] = {
        0x3E, 0x0A,             // LD A, $0A
        0xEA, 0x00, 0x00,       // LD ($0000), A (enable cartridge RAM)
        0xFA, 0x00, 0xA0,       // LD A, ($A000) (read loaded progress)
        0x3C,                   // INC A
        0xEA, 0x00, 0xA0,       // LD ($A000), A (update saved progress)
        0x18, 0xFE,             // loop forever
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x0100);
    rom[0x0147] = 0x1B; // MBC5 + RAM + battery
    rom[0x0148] = 0x00; // 32 KiB ROM
    rom[0x0149] = 0x02; // 8 KiB external RAM

    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game),
           "core loads an original-header MBC5 battery cartridge");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x2000,
           "libretro reports the MBC5 cartridge's declared RAM size");
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr, "MBC5 battery cartridge exposes save RAM data");
    saveRam[0] = 0x04; // Simulate a frontend restoring an existing .srm.
    retro_run();
    expect(saveRam[0] == 0x05,
           "MBC5 game reads restored progress and writes the updated value");

    const std::vector<uint8_t> frontendSave(saveRam, saveRam + 0x2000);
    retro_unload_game();
    expect(retro_load_game(&game),
           "core reloads the MBC5 battery cartridge after unloading it");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x2000,
           "reloaded MBC5 cartridge exposes the same save RAM size");
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr, "reloaded MBC5 cartridge exposes save RAM data");
    std::copy(frontendSave.begin(), frontendSave.end(), saveRam);
    retro_run();
    expect(saveRam[0] == 0x06,
           "reloaded MBC5 game reads and advances its restored progress");
    retro_unload_game();
}

void testLibretroMbc5RumbleAndSnapshotRestore() {
    std::vector<uint8_t> rom(0x8000, 0x00);
    const uint8_t program[] = {
        0x3E, 0x0A,             // LD A, $0A
        0xEA, 0x00, 0x00,       // LD ($0000), A (enable cartridge RAM)
        0x3E, 0x0B,             // LD A, $0B (rumble on, RAM bank 3)
        0xEA, 0x00, 0x40,       // LD ($4000), A
        0x18, 0xFE,             // loop forever
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x0100);
    rom[0x0147] = 0x1E; // MBC5 + rumble + RAM + battery
    rom[0x0148] = 0x00;
    rom[0x0149] = 0x03; // 32 KiB, four 8-KiB RAM banks

    rumbleRequests.clear();
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game), "core loads an original-header MBC5 rumble cartridge");
    std::vector<uint8_t> initial(retro_serialize_size());
    expect(retro_serialize(initial.data(), initial.size()),
           "save MBC5 rumble state before guest register writes");

    retro_run();
    expect(rumbleRequests == std::vector<uint16_t>{0xFFFF},
           "MBC5 motor bit requests strong rumble through the libretro interface");
    expect(retro_unserialize(initial.data(), initial.size()),
           "restore the MBC5 snapshot with its motor switched off");
    expect(rumbleRequests == std::vector<uint16_t>({0xFFFF, 0}),
           "state restore synchronizes the frontend motor to the saved bank register");

    retro_run();
    expect(rumbleRequests == std::vector<uint16_t>({0xFFFF, 0, 0xFFFF}),
           "guest rumble writes resume after restoring the pre-write snapshot");
    retro_unload_game();
    expect(rumbleRequests == std::vector<uint16_t>({0xFFFF, 0, 0xFFFF, 0}),
           "unloading an MBC5 rumble game turns the frontend motor off");
}

void testLibretroMbc5RumbleWithoutFrontendSupport() {
    retro_deinit();
    rumbleInterfaceAvailable = false;
    logMessages.clear();
    retro_init();

    std::vector<uint8_t> rom(0x8000, 0x00);
    const uint8_t program[] = {
        0x3E, 0x08,             // LD A, $08 (rumble on)
        0xEA, 0x00, 0x40,       // LD ($4000), A
        0x18, 0xFE,             // loop forever
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x0100);
    rom[0x0147] = 0x1C; // MBC5 + rumble, no RAM
    rom[0x0148] = 0x00;

    const size_t priorRequests = rumbleRequests.size();
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game),
           "rumble cartridge remains playable without the optional frontend interface");
    retro_run();
    expect(rumbleRequests.size() == priorRequests &&
               std::any_of(logMessages.begin(), logMessages.end(),
                   [](const std::string &message) {
                       return message.find("rumble is unavailable") != std::string::npos;
                   }),
           "missing frontend rumble is reported and gameplay continues without motor output");
    retro_unload_game();
    rumbleInterfaceAvailable = true;
}

void testLibretroPersistsMbc3BatteryRamAcrossFrontendReload() {
    std::vector<uint8_t> rom(0x8000, 0x00);
    const uint8_t program[] = {
        0x3E, 0x0A,             // LD A, $0A
        0xEA, 0x00, 0x00,       // LD ($0000), A (enable cartridge RAM)
        0x3E, 0x02,             // LD A, $02
        0xEA, 0x00, 0x40,       // LD ($4000), A (select RAM bank 2)
        0xFA, 0x00, 0xA0,       // LD A, ($A000) (read loaded progress)
        0x3C,                   // INC A
        0xEA, 0x00, 0xA0,       // LD ($A000), A (update saved progress)
        0x18, 0xFE,             // loop forever
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x0100);
    rom[0x0147] = 0x13; // MBC3 + RAM + battery
    rom[0x0148] = 0x00; // 32 KiB ROM
    rom[0x0149] = 0x03; // 32 KiB external RAM

    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game),
           "core loads an original-header MBC3 battery cartridge");

    const size_t saveRamSize = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    expect(saveRamSize == 0x8000,
           "libretro reports the MBC3 cartridge's declared external RAM size");
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr, "MBC3 battery cartridge exposes save RAM data");
    saveRam[0x4000] = 0x19;
    saveRam[0] = 0x44;
    retro_run();
    expect(saveRam[0x4000] == 0x1A,
           "MBC3 game reads restored progress and writes the updated value");
    expect(saveRam[0] == 0x44,
           "MBC3 game updates only the selected external RAM bank");

    const std::vector<uint8_t> frontendSave(saveRam, saveRam + saveRamSize);
    uint8_t *stableSaveRamPointer = saveRam;
    retro_reset();
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam == stableSaveRamPointer && saveRam[0x4000] == 0x1A,
           "MBC3 system reset preserves the frontend-owned save RAM buffer");

    retro_unload_game();
    expect(retro_load_game(&game),
           "core reloads the MBC3 battery cartridge after unloading it");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == saveRamSize,
           "reloaded MBC3 cartridge exposes the same save RAM size");
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr, "reloaded MBC3 cartridge exposes save RAM data");
    std::copy(frontendSave.begin(), frontendSave.end(), saveRam);
    expect(saveRam[0x4000] == 0x1A,
           "frontend can restore a saved MBC3 RAM bank before execution");
    retro_run();
    expect(saveRam[0x4000] == 0x1B,
           "reloaded MBC3 game reads and advances its restored progress");
    retro_unload_game();
}

void testLibretroExposesAndPreservesMbc3RtcMemory() {
    std::vector<uint8_t> rom(0x8000, 0);
    rom[0x0147] = 0x0F; // MBC3 + timer + battery
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();

    expect(retro_load_game(&game), "core loads an MBC3 timer cartridge");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0 &&
               retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == nullptr,
           "timer-only MBC3 cartridge has no save RAM block");
    expect(retro_get_memory_size(RETRO_MEMORY_RTC) == 24,
           "core exposes its versioned MBC3 RTC persistence block");
    auto *rtc = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_RTC));
    expect(rtc != nullptr, "MBC3 timer cartridge exposes RTC data");
    std::vector<uint8_t> savedRtc(rtc, rtc + 24);
    uint8_t *stableRtcPointer = rtc;

    retro_reset();
    rtc = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_RTC));
    expect(rtc == stableRtcPointer &&
               std::equal(savedRtc.begin(), savedRtc.end(), rtc),
           "system reset retains the frontend-owned RTC memory block");

    retro_unload_game();
    expect(retro_load_game(&game),
           "core reloads the MBC3 timer cartridge after unloading it");
    rtc = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_RTC));
    expect(rtc != nullptr, "reloaded MBC3 timer cartridge exposes RTC data");
    std::copy(savedRtc.begin(), savedRtc.end(), rtc);
    expect(std::equal(savedRtc.begin(), savedRtc.end(), rtc),
           "frontend can restore a saved MBC3 RTC block after load");
    retro_unload_game();

    rom[0x0147] = 0x10; // MBC3 + timer + RAM + battery
    rom[0x0149] = 0x02; // 8 KiB RAM
    expect(retro_load_game(&game),
           "core loads an MBC3 timer and RAM cartridge");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x2000 &&
               retro_get_memory_size(RETRO_MEMORY_RTC) == 24,
           "MBC3 timer and RAM cartridge exposes separate save blocks");
    retro_unload_game();
}

void testLibretroReportsLoadAndStoppedFrameDiagnostics() {
    logMessages.clear();
    logLevels.clear();
    expect(!retro_load_game(nullptr), "missing content fails with a diagnostic");
    expect(logMessages.size() == 1 && logLevels.back() == RETRO_LOG_ERROR,
           "frontend receives content error logging");

    std::vector<uint8_t> rom(0x8000, 0);
    rom[0x147] = 0x20;
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(!retro_load_game(&game), "unsupported mapper load fails");
    expect(logMessages.back().find("type=0x20 bytes=32768") != std::string::npos,
           "load diagnostic identifies mapper and ROM size");
    rom[0x147] = 0x03;
    rom[0x149] = 0xFF;
    expect(!retro_load_game(&game), "invalid mapper RAM header fails");
    expect(logMessages.back().find("unsupported MBC1 RAM size") != std::string::npos,
           "cartridge initialization error reaches frontend logging");

    rom[0x147] = 0;
    rom[0x149] = 0;
    rom[0x100] = 0x10; // STOP; ignore its zero padding byte.
    expect(retro_load_game(&game), "STOP diagnostic ROM loads");
    logMessages.clear();
    logLevels.clear();
    retro_run();
    retro_run();
    expect(logMessages.size() == 1 && logLevels.back() == RETRO_LOG_WARN &&
               logMessages.back().find("STOP") != std::string::npos,
           "stopped clock is reported once without flooding each frame");
    retro_reset();
    retro_run();
    expect(logMessages.size() == 2,
           "reset re-arms stopped-frame reporting for the new execution");
    retro_unload_game();

    rom[0x100] = 0x18; // JR -2: ordinary active execution.
    rom[0x101] = 0xFE;
    expect(retro_load_game(&game), "ordinary diagnostic ROM loads");
    logMessages.clear();
    retro_run();
    expect(logMessages.empty(), "normal complete frames produce no warnings");
    retro_unload_game();
}

void testLibretroIllegalOpcodeLocksWithoutFaultingFrontend() {
    std::vector<uint8_t> rom(0x8000, 0);
    rom[0x0147] = 0x00;
    rom[0x0100] = 0xD3;
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();

    expect(retro_load_game(&game), "illegal-opcode diagnostic ROM loads");
    logMessages.clear();
    logLevels.clear();
    retro_run();
    expect(logMessages.empty(),
           "hardware CPU lock-up does not become a frontend execution error");

    retro_run();
    expect(logMessages.empty(),
           "continued frontend callbacks remain free of lock-up error reports");

    retro_reset();
    logMessages.clear();
    retro_run();
    expect(logMessages.empty(),
           "frontend reset restarts execution without treating the illegal opcode as a core fault");
    retro_unload_game();
}

void testLibretroCallbackExceptionBoundaryFaultsOnce() {
    bool faulted = false;
    bool callbackRan = false;
    std::string diagnostic;
    const bool completed = LOTUSGB::LibretroInternal::invokeCallbackSafely(
        faulted,
        [&] {
            callbackRan = true;
            throw std::runtime_error("synthetic frame failure");
        },
        [&](const char *message) { diagnostic = message; });

    expect(callbackRan && !completed && faulted,
           "exception boundary catches a runtime callback failure and faults execution");
    expect(diagnostic == "synthetic frame failure",
           "exception boundary passes the exception message to the logger");

    bool retried = false;
    const bool retriedSuccessfully = LOTUSGB::LibretroInternal::invokeCallbackSafely(
        faulted, [&] { retried = true; }, [](const char *) {});
    expect(!retriedSuccessfully && !retried,
           "faulted execution does not re-enter the failing callback");

    bool unknownFaulted = false;
    std::string unknownDiagnostic;
    const bool unknownCompleted = LOTUSGB::LibretroInternal::invokeCallbackSafely(
        unknownFaulted, [] { throw 17; },
        [&](const char *message) { unknownDiagnostic = message; });
    expect(!unknownCompleted && unknownFaulted &&
               unknownDiagnostic == "unknown C++ exception",
           "exception boundary contains exceptions without a std::exception message");
}

void testLibretroReportsApiAndVideoTiming() {
    expect(retro_api_version() == RETRO_API_VERSION,
           "core reports the libretro API version");

    retro_system_info info{};
    retro_get_system_info(&info);
    expect(info.valid_extensions != nullptr &&
               std::string(info.valid_extensions) == "gb|gbc",
           "core advertises both Game Boy and Game Boy Color ROM content");
    expect(!info.need_fullpath,
           "core accepts frontend-provided in-memory ROM data");

    retro_system_av_info avInfo{};
    retro_get_system_av_info(&avInfo);
    expect(avInfo.geometry.base_width == WIDTH &&
               avInfo.geometry.base_height == HEIGHT,
           "core reports native Game Boy video geometry");
    expect(avInfo.timing.fps > 59.7 && avInfo.timing.fps < 59.8,
           "core reports the DMG frame rate");
    expect(avInfo.timing.sample_rate == 48000.0,
           "core reports the DMG audio output sample rate");
}

void testLibretroCgbCompatibilitySelection() {
    const auto directory = std::filesystem::temp_directory_path() /
        ("lotusgb-compat-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    const auto boot = LOTUSGB::Test::makeCgbCompatibilityBootRom();
    {
        std::ofstream file(directory / "cgb_boot.bin", std::ios::binary);
        file.write(reinterpret_cast<const char *>(boot.data()), boot.size());
        expect(bool(file), "write original compatibility bootstrap");
    }
    auto rom = LOTUSGB::Test::makeCgbCompatibilityRom();
    retro_game_info game{}; game.data = rom.data(); game.size = rom.size();
    for (bool xrgb : {true, false}) {
        retro_deinit(); frontendAcceptsXrgb8888 = xrgb; retro_init();
        logMessages.clear(); logLevels.clear();
        expect(modelOptionAdvertised, "frontend can choose automatic, DMG or CGB hardware");
        expect(netpacketTraceOptionAdvertised,
               "frontend can opt into detailed Netpacket bit tracing");
        hardwareModelOption = "cgb"; systemDirectory = directory.string();
        expect(retro_load_game(&game), "forced CGB loads a monochrome cartridge and CGB bootstrap");
        for (unsigned frame = 0; frame < 4; ++frame) retro_run();
        const uint32_t green = 0x0000FF00; // Callback normalizes both pixel formats to RGB888.
        expect(std::all_of(observedFrame.begin(), observedFrame.end(), [&](uint32_t x) { return x == green; }),
               "compatibility RGB555 palette reaches both frontend pixel formats");
        auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        expect(ram && ram[0] == 0x11 && ram[0x40] == 1 && ram[2] == 0xFF,
               "frontend compatibility cartridge executes and cannot access KEY1");
        std::vector<uint8_t> saved(retro_serialize_size()), future(saved.size()), replay(saved.size());
        expect(retro_serialize(saved.data(), saved.size()) && saved[8] == 13 && saved[12] == 2,
               "frontend exposes current CGB physical-model states for compatibility games");
        retro_run(); const auto video = observedFrame; const auto audio = latestAudio;
        expect(retro_serialize(future.data(), future.size()), "capture compatibility future");
        expect(retro_unserialize(saved.data(), saved.size()), "restore compatibility frontend state");
        retro_run(); expect(observedFrame == video && latestAudio == audio &&
            retro_serialize(replay.data(), replay.size()) && replay == future, "compatibility rewind restores exact video, audio and complete state");
        hardwareModelOption = "auto"; retro_reset(); // Changes apply on next content load.
        for (unsigned frame = 0; frame < 4; ++frame) retro_run();
        expect(retro_serialize(replay.data(), replay.size()) && replay[12] == 2 && observedFrame == video,
               "reset preserves selected physical hardware and repeats CGB compatibility bootstrap");
        retro_unload_game(); systemDirectory.clear();
        expect(retro_load_game(&game), "automatic model selection accepts monochrome content");
        expect(retro_serialize(replay.data(), replay.size()) && replay[12] == 1,
               "automatic selection still chooses actual DMG hardware for monochrome headers");
        retro_unload_game(); hardwareModelOption.clear();
        expect(retro_load_game(&game) && retro_serialize(replay.data(), replay.size()) && replay[12] == 1,
               "frontends without variables retain header-based model selection");
        retro_unload_game(); hardwareModelOption = "cgb";
        expect(retro_load_game(&game) && retro_serialize(replay.data(), replay.size()) && replay[12] == 2,
               "forced compatibility also supports no-BIOS synthetic startup");
        retro_unload_game(); hardwareModelOption = "dmg";
        rom[0x143] = 0x80;
        expect(retro_load_game(&game) && retro_serialize(replay.data(), replay.size()) && replay[12] == 1,
               "explicit DMG selection overrides a dual-mode cartridge header");
        retro_unload_game(); rom[0x143] = 0;
        expect(std::find(logLevels.begin(), logLevels.end(), RETRO_LOG_ERROR) == logLevels.end(), "compatibility frontend checks report no unexpected core errors");
        hardwareModelOption = "invalid";
        expect(!retro_load_game(&game), "invalid model values fail explicitly");
        hardwareModelOption = "auto"; logMessages.clear(); logLevels.clear();
    }
    std::filesystem::remove_all(directory);
    retro_deinit(); throwDuringModelRegistration = true;
    retro_init();
    expect(!retro_load_game(&game), "environment exceptions stay inside the C ABI and fault initialization");
    throwDuringModelRegistration = false;
    retro_deinit(); frontendAcceptsXrgb8888 = true; retro_init();
    expect(retro_load_game(&game), "reinitialization recovers from an environment callback failure");
    retro_unload_game(); logMessages.clear(); logLevels.clear();
}

void testLibretroCgbBootRenderingStateAndReset() {
    const auto directory = std::filesystem::temp_directory_path() /
        ("lotusgb-cgb-boot-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    systemDirectory = directory.string();
    std::vector<uint8_t> boot(0x900, 0);
    boot[0] = 0xC3; boot[1] = 0; boot[2] = 2; // Execute the second boot window.
    boot[0xFC] = 0x3E; boot[0xFD] = 0x11; boot[0xFE] = 0xE0; boot[0xFF] = 0x50;
    size_t at = 0x200;
    const auto emit = [&](std::initializer_list<uint8_t> bytes) { for (auto b : bytes) boot[at++] = b; };
    const auto io = [&](uint8_t port, uint8_t value) { emit({0x3E, value, 0xE0, port}); };
    emit({0xF3, 0x31, 0xFE, 0xFF, 0x3E, 0x0A, 0xEA, 0, 0});
    emit({0xFA, 0x43, 1, 0xEA, 0x20, 0xA0}); // Header hole remains cartridge data.
    io(0x68, 0x80); io(0x69, 0); io(0x69, 0x7C); io(0x40, 0x91);
    emit({0x06, 4});
    const size_t loop = at;
    emit({0xF0, 0x44, 0xFE, 0x90, 0x20, 0xFA});
    emit({0xF0, 0x44, 0xFE, 0, 0x20, 0xFA, 0x05});
    emit({0x20, static_cast<uint8_t>(loop - at - 2)});
    emit({0xC3, 0xFC, 0}); // Unmap from the first window at $FE; game starts at $100.
    const auto writeBoot = [&](const char *name, const std::vector<uint8_t> &bytes) {
        std::ofstream file(directory / name, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        expect(bool(file), "write original CGB boot fixture");
    };
    writeBoot("cgb_boot.bin", boot);
    auto rom = LOTUSGB::Test::makeCgbMbc1BatteryExerciseRom();
    retro_game_info game{}; game.data = rom.data(); game.size = rom.size();
    buttonsPressed = 0;
    expect(retro_load_game(&game), "native CGB loads optional boot image");
    auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(ram != nullptr, "CGB boot path exposes cartridge SRAM");
    retro_run();
    expect(observedFrame[80 * WIDTH + 80] == 0x0000FF && ram[0x20] == 0x80,
           "second CGB boot window renders a blue frame and reads cartridge header hole");
    std::vector<uint8_t> saved(retro_serialize_size());
    expect(retro_serialize(saved.data(), saved.size()), "serialize while CGB BIOS remains mapped");
    for (unsigned n = 0; n < 12; ++n) retro_run();
    expect(ram[0] == 0x11 && observedFrame[80 * WIDTH + 80] == 0xFF0000,
           "FF50 handoff reaches native CGB game startup and red gameplay");
    const auto frame = observedFrame; const auto audio = latestAudio;
    std::vector<uint8_t> future(saved.size());
    expect(retro_serialize(future.data(), future.size()), "serialize post-CGB-boot game state");
    expect(retro_unserialize(saved.data(), saved.size()), "restore mapped CGB BIOS checkpoint");
    for (unsigned n = 0; n < 12; ++n) retro_run();
    std::vector<uint8_t> replay(saved.size());
    expect(retro_serialize(replay.data(), replay.size()), "serialize boot handoff replay");
    expect(frame == observedFrame && audio == latestAudio && future == replay,
           "mapped CGB boot restore reproduces handoff, video, PCM and complete state");
    std::filesystem::remove(directory / "cgb_boot.bin");
    retro_reset(); retro_run();
    expect(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == ram && observedFrame[80 * WIDTH + 80] == 0x0000FF,
           "CGB reset reuses selected boot image and stable SRAM without rereading removed file");
    retro_unload_game();
    writeBoot("gbc_bios.bin", boot);
    expect(retro_load_game(&game), "CGB BIOS fallback filename loads");
    expect(retro_unserialize(saved.data(), saved.size()), "same CGB BIOS bytes under alias preserve snapshot identity");
    retro_unload_game();
    std::filesystem::remove(directory / "gbc_bios.bin");
    expect(retro_load_game(&game), "missing CGB BIOS uses fast startup");
    std::vector<uint8_t> fastBefore(saved.size()), fastAfter(saved.size());
    expect(retro_serialize(fastBefore.data(), fastBefore.size()), "save no-BIOS CGB state");
    expect(!retro_unserialize(saved.data(), saved.size()), "mapped CGB BIOS snapshot rejects different boot configuration");
    expect(retro_serialize(fastAfter.data(), fastAfter.size()) && fastBefore == fastAfter,
           "CGB BIOS identity mismatch leaves running fast-start game intact");
    retro_unload_game();
    writeBoot("gbc_bios.bin", boot);
    writeBoot("cgb_boot.bin", std::vector<uint8_t>(0x800, 0));
    logMessages.clear();
    expect(!retro_load_game(&game), "malformed preferred CGB BIOS does not silently fall through to a valid alias");
    expect(!logMessages.empty() && logLevels.back() == RETRO_LOG_ERROR &&
               logMessages.back().find("2304 bytes") != std::string::npos,
           "CGB BIOS size failure reaches frontend logging boundary");
    systemDirectory.clear(); std::filesystem::remove_all(directory);
    std::cout << "CGB optional BIOS rendering, handoff, state replay, reset and diagnostics passed\n";
}

void testLibretroLoadsOptionalBootRomFromSystemDirectory() {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto directory = std::filesystem::temp_directory_path() /
                           ("lotusgb-bootrom-" + std::to_string(nonce));
    std::filesystem::create_directories(directory);
    systemDirectory = directory.string();

    const auto bootRomPath = directory / "dmg_boot.bin";
    {
        std::ofstream file(bootRomPath, std::ios::binary);
        std::array<uint8_t, 0x100> bootRom{};
        file.write(reinterpret_cast<const char *>(bootRom.data()),
                   static_cast<std::streamsize>(bootRom.size()));
        expect(static_cast<bool>(file), "synthetic boot ROM fixture is written");
    }

    const std::vector<uint8_t> rom = readBinary(
        std::string(LOTUSGB_LIBRETRO_TEST_ASSET_DIR) + "/gb-pong/gb-pong.gb");
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    logMessages.clear();
    expect(retro_load_game(&game),
           "core loads content when a valid optional DMG boot ROM is present");
    expect(!logMessages.empty() &&
               logMessages.back().find("Using DMG boot ROM") != std::string::npos,
           "core reports the boot ROM selected from the system directory");
    retro_unload_game();

    {
        std::ofstream file(bootRomPath, std::ios::binary | std::ios::trunc);
        std::array<uint8_t, 0xFF> invalidBootRom{};
        file.write(reinterpret_cast<const char *>(invalidBootRom.data()),
                   static_cast<std::streamsize>(invalidBootRom.size()));
        expect(static_cast<bool>(file), "invalid boot ROM fixture is written");
    }

    logMessages.clear();
    expect(!retro_load_game(&game),
           "core rejects an invalid-size DMG boot ROM instead of hiding the error");
    expect(!logMessages.empty() && logLevels.back() == RETRO_LOG_ERROR &&
               logMessages.back().find("exactly 256 bytes") != std::string::npos,
           "core explains why an invalid boot ROM cannot load");
    retro_unload_game();

    systemDirectory.clear();
    std::filesystem::remove_all(directory);
}

std::vector<uint8_t> makeFrameCoherenceRom(uint16_t startupDelay) {
    // Original synthetic ROM: switch every BG color between black and white
    // only in VBlank. Every complete frame must therefore be uniform. Delay
    // LCD enable so a frontend callback can land inside a visible PPU frame.
    std::vector<uint8_t> rom(0x8000, 0);
    rom[0x100] = 0xC3; // JP $0150; leave the cartridge header intact.
    rom[0x101] = 0x50;
    rom[0x102] = 0x01;
    const std::vector<uint8_t> program = {
        0xF3,                         // DI
        0xF0, 0x44,                   // wait: LDH A, (LY)
        0xFE, 0x90,                   // CP 144
        0x38, 0xFA,                   // JR C, wait
        0xAF,                         // XOR A
        0xE0, 0x40,                   // LCDC = 0 (disable in VBlank)
        0xE0, 0x47,                   // BGP = 0 (all white)
        0x01, static_cast<uint8_t>(startupDelay),
              static_cast<uint8_t>(startupDelay >> 8), // LD BC, delay
        0x0B,                         // delay: DEC BC
        0x78,                         // LD A, B
        0xB1,                         // OR C
        0x20, 0xFB,                   // JR NZ, delay
        0x06, 0x00,                   // LD B, 0 (current palette)
        0x3E, 0x91,                   // LD A, $91 (LCD + BG; no objects)
        0xE0, 0x40,                   // LDH (LCDC), A
        0xF0, 0x44,                   // visible: LDH A, (LY)
        0xFE, 0x90,                   // CP 144
        0x30, 0xFA,                   // JR NC, visible
        0xF0, 0x44,                   // vblank: LDH A, (LY)
        0xFE, 0x90,                   // CP 144
        0x38, 0xFA,                   // JR C, vblank
        0x78,                         // LD A, B
        0xEE, 0xFF,                   // XOR $FF
        0x47,                         // LD B, A
        0xE0, 0x47,                   // LDH (BGP), A
        0x18, 0xEC,                   // JR visible
    };
    std::copy(program.begin(), program.end(), rom.begin() + 0x150);
    return rom;
}

std::vector<uint8_t> makeInputPaletteRom(uint16_t delay, bool vblankOnly) {
    // Original ROM, no external assets. JOYP Up selects white, release black.
    std::vector<uint8_t> rom(0x8000, 0);
    rom[0x100] = 0xC3;
    rom[0x101] = 0x50;
    rom[0x102] = 0x01;
    std::vector<uint8_t> program = {
        0xF3,                         // DI
        0xF0, 0x44, 0xFE, 0x90, 0x38, 0xFA, // wait for VBlank
        0xAF, 0xE0, 0x40,             // disable LCD
        0x3E, 0xFF, 0xE0, 0x47,       // neutral palette: all black
        0x3E, 0x20, 0xE0, 0x00,       // JOYP: select directions
        0x01, static_cast<uint8_t>(delay), static_cast<uint8_t>(delay >> 8),
        0x0B, 0x78, 0xB1, 0x20, 0xFB, // delay LCD startup
        0x3E, 0x91, 0xE0, 0x40,       // enable LCD + BG
    };
    if (vblankOnly) {
        const std::vector<uint8_t> wait = {
            0xF0, 0x44, 0xFE, 0x90, 0x30, 0xFA, // wait for visible frame
            0xF0, 0x44, 0xFE, 0x90, 0x38, 0xFA, // wait for VBlank
        };
        program.insert(program.end(), wait.begin(), wait.end());
    }
    const std::vector<uint8_t> sample = {
        0xF0, 0x00, 0xE6, 0x04,       // read Up (active low)
        0x28, 0x04,                   // JR Z, pressed
        0x3E, 0xFF, 0x18, 0x01,       // neutral: black; JR write
        0xAF,                         // pressed: white
        0xE0, 0x47,                   // write BGP
        0x18, static_cast<uint8_t>(vblankOnly ? -27 : -15),
    };
    program.insert(program.end(), sample.begin(), sample.end());
    std::copy(program.begin(), program.end(), rom.begin() + 0x150);
    return rom;
}

void testLibretroInputPulseAcrossLcdPhases() {
    for (bool xrgb : {true, false}) {
        retro_unload_game();
        retro_deinit();
        frontendAcceptsXrgb8888 = xrgb;
        retro_init();
        latchUpOnPoll = true;
        for (bool vblankOnly : {false, true}) {
            std::array<unsigned, 3> pressHistogram{}, releaseHistogram{};
            for (uint16_t delay : {1, 127, 512, 1024, 2047}) {
                const auto rom = makeInputPaletteRom(delay, vblankOnly);
                retro_game_info game{};
                game.data = rom.data();
                game.size = rom.size();
                expect(retro_load_game(&game), "input palette probe loads");
                logLevels.clear();
                pendingUpPressed = false;
                for (unsigned i = 0; i < 10; ++i) retro_run();
                expect(std::all_of(observedFrame.begin(), observedFrame.end(),
                                  [](uint32_t p) { return p == 0; }),
                       "neutral input probe settles to black");
                unsigned press = 0, release = 0;
                // A single poll of Up, immediately followed by neutral polls.
                for (unsigned call = 1; call <= 4; ++call) {
                    pendingUpPressed = call == 1;
                    retro_run();
                    const bool white = std::any_of(observedFrame.begin(), observedFrame.end(),
                                                  [](uint32_t p) { return p != 0; });
                    if (!press && white) press = call;
                    if (press && !release && !white) release = call - 1;
                }
                expect(press > 0 && press <= 2, "one-poll input reaches video within two calls including press");
                expect(release > 0 && release <= 2, "input release reaches video within two calls including release");
                ++pressHistogram[press];
                ++releaseHistogram[release];
                expect(std::find(logLevels.begin(), logLevels.end(), RETRO_LOG_ERROR) == logLevels.end(),
                       "input probe executes without core errors");
                retro_unload_game();
            }
            std::cout << "Input palette response (" << (xrgb ? "XRGB8888" : "0RGB1555")
                      << ", " << (vblankOnly ? "VBlank" : "continuous")
                      << "): press calls 1/2=" << pressHistogram[1] << '/' << pressHistogram[2]
                      << ", release calls 1/2=" << releaseHistogram[1] << '/' << releaseHistogram[2] << '\n';
        }
        latchUpOnPoll = false;
        pendingUpPressed = upPressed = false;
    }
    retro_deinit();
    frontendAcceptsXrgb8888 = true;
    retro_init();
}

void testLibretroPublishesCoherentFramesAcrossLcdStartupPhases() {
    constexpr std::array<uint16_t, 5> STARTUP_DELAYS = {1, 127, 512, 1024, 2047};
    constexpr unsigned FRAMES_PER_DELAY = 40;
    for (const bool xrgb8888 : {true, false}) {
        retro_unload_game();
        retro_deinit();
        frontendAcceptsXrgb8888 = xrgb8888;
        retro_init();

        for (const uint16_t delay : STARTUP_DELAYS) {
            const auto rom = makeFrameCoherenceRom(delay);
            retro_game_info game{};
            game.data = rom.data();
            game.size = rom.size();
            logMessages.clear();
            logLevels.clear();
            expect(retro_load_game(&game), "frame-coherence probe loads");

            unsigned blackFrames = 0;
            unsigned whiteFrames = 0;
            for (unsigned frame = 0; frame < FRAMES_PER_DELAY; ++frame) {
                const unsigned previousVideoCount = videoRefreshCount;
                retro_run();
                expect(videoRefreshCount == previousVideoCount + 1,
                       "frame-coherence probe receives one callback per run");
                const uint32_t color = observedFrame.front();
                const auto mismatch = std::find_if(
                    observedFrame.begin(), observedFrame.end(),
                    [color](uint32_t pixel) { return pixel != color; });
                if (mismatch != observedFrame.end()) {
                    const size_t pixel = static_cast<size_t>(
                        mismatch - observedFrame.begin());
                    std::cerr << "Frame coherence mismatch: delay=" << delay
                              << " format=" << (xrgb8888 ? "XRGB8888" : "0RGB1555")
                              << " callback=" << frame << " pixel=("
                              << pixel % WIDTH << ',' << pixel / WIDTH << ")\n";
                }
                expect(mismatch == observedFrame.end(),
                       "video callback never mixes rows from alternating frames");
                expect(color == 0 || color == 0xFFFFFF,
                       "probe publishes only its programmed black/white palettes");
                blackFrames += color == 0;
                whiteFrames += color == 0xFFFFFF;
            }
            expect(blackFrames >= 10 && whiteFrames >= 10,
                   "uniform output must keep alternating, not freeze on one frame");
            expect(std::find(logLevels.begin(), logLevels.end(), RETRO_LOG_ERROR) ==
                       logLevels.end(),
                   "frame-coherence probe executes without core errors");
            retro_unload_game();
        }
    }
    retro_deinit();
    frontendAcceptsXrgb8888 = true;
    retro_init();
    std::cout << "Frame coherence: 400 callbacks across 5 LCD startup delays "
                 "and 2 pixel formats passed\n";
}

}

namespace {
void testLibretroSaveStateRoundTrip() {
    expect(retro_serialize_size() == 0, "no snapshot without content");
    expect(!retro_serialize(nullptr, 0) && !retro_unserialize(nullptr, 0), "null snapshot buffers rejected");
    const auto rom = readBinary(std::string(LOTUSGB_LIBRETRO_TEST_ASSET_DIR) + "/gb-pong/gb-pong.gb");
    retro_game_info game{}; game.data = rom.data(); game.size = rom.size();
    for (bool xrgb : {true, false}) {
        frontendAcceptsXrgb8888 = xrgb;
        retro_deinit(); retro_init();
        expect(retro_load_game(&game), "Pong loads for snapshot regression");
        upPressed = false;
        const auto size = retro_serialize_size();
        std::vector<uint8_t> initial(size);
        expect(size > 0 && retro_serialize(initial.data(), initial.size()), "save before first frame");
        for (unsigned i = 0; i < 90; ++i) retro_run();
        std::vector<uint8_t> saved(size);
        expect(retro_serialize(saved.data(), saved.size()), "save Pong mid-game");
        std::vector<std::array<uint32_t, WIDTH * HEIGHT>> frames;
        std::vector<std::vector<int16_t>> pcm;
        upPressed = true;
        for (unsigned i = 0; i < 30; ++i) {
            retro_run(); frames.push_back(observedFrame); pcm.push_back(latestAudio);
        }
        std::vector<uint8_t> expected(size);
        expect(retro_serialize(expected.data(), expected.size()), "save expected future");
        expect(expected != saved, "game state advances after checkpoint");
        expect(retro_serialize_size() == size, "libretro serialization size remains fixed");
        // Fresh content load reconstructs all pointers and decoder instances.
        retro_unload_game();
        expect(retro_load_game(&game), "reload same ROM before restoring snapshot");
        expect(retro_unserialize(saved.data(), saved.size()), "restore Pong in fresh system");
        for (unsigned i = 0; i < 30; ++i) {
            retro_run();
            expect(observedFrame == frames[i], "Pong restored video matches every subsequent frame");
            expect(latestAudio == pcm[i], "Pong restored PCM matches every subsequent batch");
        }
        std::vector<uint8_t> actual(size);
        expect(retro_serialize(actual.data(), actual.size()) && actual == expected,
               "Pong restored complete state matches expected future");
        auto bad = saved; bad.back() = 1;
        expect(!retro_unserialize(bad.data(), bad.size()), "nonzero snapshot padding rejected");
        expect(!retro_unserialize(saved.data(), 100), "truncated libretro snapshot rejected");
        expect(!retro_serialize(actual.data(), size - 1), "undersized output rejected");
        expect(retro_serialize(actual.data(), actual.size()) && actual == expected,
               "failed snapshot operations preserve running game");
        const auto logsBefore = logMessages.size();
        retro_run();
        expect(logMessages.size() == logsBefore, "rejected state does not fault next frame");
        expect(retro_unserialize(initial.data(), initial.size()), "restore pre-first-frame snapshot");
        expect(retro_serialize(actual.data(), actual.size()) && actual == initial, "initial state restored exactly");
        retro_unload_game();
    }
    frontendAcceptsXrgb8888 = true; upPressed = false;
    retro_deinit(); retro_init();
}
}

void testLibretroRepeatedRewindReplay() {
    const auto rom = readBinary(std::string(LOTUSGB_LIBRETRO_TEST_ASSET_DIR) + "/gb-pong/gb-pong.gb");
    retro_game_info game{}; game.data = rom.data(); game.size = rom.size();
    for (bool xrgb : {true, false}) {
        retro_deinit(); frontendAcceptsXrgb8888 = xrgb; retro_init();
        expect(retro_load_game(&game), "Pong loads for rewind protocol regression");
        upPressed = false;
        for (unsigned i = 0; i < 60; ++i) retro_run();
        const auto save = [] {
            std::vector<uint8_t> state(retro_serialize_size());
            expect(!state.empty() && retro_serialize(state.data(), state.size()), "rewind checkpoint saves");
            return state;
        };
        const auto input = [](unsigned frame) {
            return (frame >= 5 && frame < 9) || (frame >= 15 && frame < 19) ||
                   (frame >= 22 && frame < 25);
        };
        std::vector<std::vector<uint8_t>> history;
        std::vector<std::array<uint32_t, WIDTH * HEIGHT>> frames;
        std::vector<std::vector<int16_t>> pcm;
        for (unsigned frame = 0; frame < 30; ++frame) {
            history.push_back(save());
            upPressed = input(frame); retro_run();
            frames.push_back(observedFrame); pcm.push_back(latestAudio);
        }
        const auto future = save();
        for (unsigned target : {20, 10, 0, 25}) {
            expect(retro_unserialize(history[target].data(), history[target].size()),
                   "rewind restores a non-monotonic history checkpoint");
            for (unsigned frame = target; frame < 30; ++frame) {
                upPressed = input(frame); retro_run();
                expect(observedFrame == frames[frame] && latestAudio == pcm[frame],
                       "rewind/replay reproduces every video frame and PCM batch");
            }
            expect(save() == future, "repeated rewind/replay reaches the identical final state");
        }
        // Resume with new input instead of replaying recorded input.
        std::vector<std::array<uint32_t, WIDTH * HEIGHT>> neutral;
        upPressed = false;
        for (unsigned frame = 0; frame < 4; ++frame) { retro_run(); neutral.push_back(observedFrame); }
        expect(retro_unserialize(future.data(), future.size()), "restore before new post-rewind input");
        upPressed = true;
        bool paddleMoved = false;
        for (unsigned frame = 0; frame < 4; ++frame) {
            retro_run();
            for (unsigned y = 0; y < HEIGHT; ++y)
                for (unsigned x = 4; x < 12; ++x)
                    paddleMoved |= observedFrame[y * WIDTH + x] != neutral[frame][y * WIDTH + x];
        }
        expect(paddleMoved, "new directional input controls the paddle after repeated rewind");
        retro_unload_game();
    }
    retro_deinit(); frontendAcceptsXrgb8888 = true; upPressed = false; retro_init();
    std::cout << "Rewind protocol: 4 history restores/replays, exact video/PCM/state, "
                 "and resumed input passed in both pixel formats\n";
}

void testLibretroCgbColorInputStateAndReset() {
    const auto acid = readBinary(std::string(LOTUSGB_LIBRETRO_TEST_ASSET_DIR)+"/cgb-acid2/cgb-acid2.gbc");
    const auto expected = readBinary(std::string(LOTUSGB_LIBRETRO_TEST_ASSET_DIR)+"/cgb-acid2/reference-rgb555.bin");
    for (bool xrgb : {true,false}) {
        frontendAcceptsXrgb8888=xrgb;
        retro_deinit(); retro_init();
        buttonsPressed=0; upPressed=false;
        retro_game_info game{}; game.path="test.gbc"; game.data=acid.data(); game.size=acid.size();
        expect(retro_load_game(&game),"core loads CGB acid2 through .gbc content path");
        for(unsigned i=0;i<20;++i) retro_run();
        expect(expected.size()==observedFrame.size()*2,"CGB reference is a full color frame");
        for(size_t i=0;i<observedFrame.size();++i) {
            const unsigned c=expected[i*2]|(expected[i*2+1]<<8);
            const auto expand=[](unsigned v) { return (v<<3)|(v>>2); };
            const unsigned rgb=(expand(c&31)<<16)|(expand((c>>5)&31)<<8)|expand((c>>10)&31);
            expect(observedFrame[i]==rgb,"CGB acid2 pixels match in both negotiated output formats");
        }
        retro_unload_game();
        auto rom=LOTUSGB::Test::makeCgbExerciseRom();
        game.path="dual.gb"; game.data=rom.data(); game.size=rom.size();
        expect(retro_load_game(&game),"CGB header selects color hardware even with .gb extension");
        for(unsigned i=0;i<6;++i) retro_run();
        auto *ram=static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        expect(ram && ram[0]==0x11 && ram[1]==0x33 && ram[2]==0xFE,"libretro executes CGB startup, DMA and speed switch");
        expect(observedFrame[80*WIDTH+80]==0xFF0000,"CGB neutral frame is red");
        auto save=[] {
            std::vector<uint8_t> state(retro_serialize_size());
            expect(!state.empty() && retro_serialize(state.data(),state.size()),"CGB libretro checkpoint serializes");
            return state;
        };
        const auto saved=save();
        std::vector<std::array<uint32_t,WIDTH*HEIGHT>> video;
        std::vector<std::vector<int16_t>> audio;
        for(unsigned i=0;i<12;++i) {
            buttonsPressed=i>=2 ? 1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT : 0;
            retro_run(); video.push_back(observedFrame); audio.push_back(latestAudio);
        }
        expect(observedFrame[80*WIDTH+80]==0x0000FF,"RetroArch joypad input changes CGB output to blue");
        const auto future=save();
        for(unsigned replay=0;replay<3;++replay) {
            expect(retro_unserialize(saved.data(),saved.size()),"CGB rewind restores earlier checkpoint");
            expect(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM)==ram,"CGB restore keeps SRAM address stable");
            for(unsigned i=0;i<12;++i) {
                buttonsPressed=i>=2 ? 1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT : 0;
                retro_run();
                expect(observedFrame==video[i] && latestAudio==audio[i],"CGB rewind replays exact video and PCM");
            }
            expect(save()==future,"CGB repeated rewind reaches identical complete state");
        }
        ram[0x123]=0xA5; buttonsPressed=0;
        retro_reset();
        expect(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM)==ram && ram[0x123]==0xA5,"CGB reset preserves SRAM contents and pointers");
        for(unsigned i=0;i<6;++i) retro_run();
        expect(ram[0]==0x11 && observedFrame[80*WIDTH+80]==0xFF0000,"CGB reset retains model, speed and color startup");
        retro_unload_game();
    }
    frontendAcceptsXrgb8888=true;
    retro_deinit(); retro_init();
    std::cout<<"CGB libretro: acid2 color, .gb/.gbc header detection, input, reset and exact state/rewind pass in both formats\n";
}

void testLibretroCgbMbc5HighBankGameplay() {
    constexpr size_t progress = 15 * 0x2000 + 0x10;
    for (bool xrgb : {true, false}) {
        retro_deinit();
        frontendAcceptsXrgb8888 = xrgb;
        retro_init();
        for (uint16_t bank : {uint16_t(0x100), uint16_t(0x1FF)}) {
            auto rom = LOTUSGB::Test::makeCgbMbc5HighBankExerciseRom(bank);
            retro_game_info game{};
            game.path = "original-cgb-mbc5-high-bank.gbc";
            game.data = rom.data(); game.size = rom.size();
            buttonsPressed = 0;
            expect(retro_load_game(&game), "load 8-MiB native CGB MBC5 game");
            auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
            expect(ram && retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x20000,
                   "MBC5 exposes all 128 KiB of battery RAM");
            std::fill_n(ram, 0x20000, 0);
            // Distinct untouched bytes catch upper/lower SRAM aliasing.
            for (unsigned b = 0; b < 16; ++b) ram[b * 0x2000 + 123] = 0x80 + b;
            ram[progress] = 40;
            for (unsigned n = 0; n < 6; ++n) retro_run();
            expect(ram[0] == 0x11 && ram[progress] > 40 &&
                       ram[progress + 1] == static_cast<uint8_t>(bank) &&
                       ram[progress + 2] == 1,
                   "CGB CPU executes bank $100/$1FF and advances SRAM bank 15");
            expect(observedFrame[80 * WIDTH + 80] == 0xFF0000,
                   "high-bank CGB game renders its neutral scene");
            const auto save = [] {
                std::vector<uint8_t> bytes(retro_serialize_size());
                expect(retro_serialize(bytes.data(), bytes.size()), "serialize high-bank CGB game");
                return bytes;
            };
            const auto saved = save();
            const auto battery = std::vector<uint8_t>(ram, ram + 0x20000);
            const uint8_t before = ram[progress];
            buttonsPressed = 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
            std::vector<std::array<uint32_t, WIDTH * HEIGHT>> video;
            std::vector<std::vector<int16_t>> pcm;
            for (unsigned n = 0; n < 4; ++n) {
                retro_run(); video.push_back(observedFrame); pcm.push_back(latestAudio);
            }
            expect(ram[progress] > before && observedFrame[80 * WIDTH + 80] == 0x0000FF,
                   "high-bank code keeps running while CGB input changes the scene");
            const auto future = save();
            expect(retro_unserialize(saved.data(), saved.size()), "restore MBC5 ninth ROM bank bit");
            expect(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == ram,
                   "MBC5 state restore preserves published battery pointer");
            for (unsigned n = 0; n < 4; ++n) {
                retro_run();
                expect(observedFrame == video[n] && latestAudio == pcm[n],
                       "MBC5 high-bank replay matches every video and PCM callback");
            }
            expect(save() == future, "MBC5 high-bank replay matches complete end state");
            retro_unload_game();
            expect(retro_load_game(&game), "reload MBC5 game for fresh battery import");
            ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
            expect(ram && retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == battery.size(),
                   "fresh MBC5 instance exposes full battery import destination");
            std::copy(battery.begin(), battery.end(), ram);
            buttonsPressed = 0;
            for (unsigned n = 0; n < 6; ++n) retro_run();
            expect(ram[progress] > before && observedFrame[80 * WIDTH + 80] == 0xFF0000,
                   "fresh game resumes and advances imported upper-bank progress");
            for (unsigned b = 0; b < 16; ++b)
                expect(ram[b * 0x2000 + 123] == 0x80 + b,
                       "all sixteen SRAM banks retain independent battery bytes");
            retro_unload_game();
        }
    }
    retro_deinit(); frontendAcceptsXrgb8888 = true; buttonsPressed = 0; retro_init();
    std::cout << "CGB MBC5 high ROM/SRAM banks, input, battery resume and exact replay passed in both formats\n";
}

void testLibretroMbc30BatteryAndState() {
    for(size_t bytes : {size_t(0x200000),size_t(0x400000)}) {
        auto rom=LOTUSGB::Test::makeCgbMbc30ExerciseRom();rom.resize(bytes);
        rom[0x148]=bytes==0x200000?6:7;
        retro_game_info game{};game.path="original-mbc30.gbc";game.data=rom.data();game.size=rom.size();
        buttonsPressed=0;
        expect(retro_load_game(&game),"libretro accepts 2/4-MiB MBC30 with 64-KiB SRAM");
        for(unsigned frame=0;frame<6;++frame)retro_run();
        auto *ram=static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        auto *rtc=static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_RTC));
        expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM)==65536 && retro_get_memory_size(RETRO_MEMORY_RTC)==24 && ram && rtc,
               "frontend receives full MBC30 SRAM and separate RTC storage");
        expect(ram[0]==0x11 && ram[4]==(bytes==0x400000?0x80:0) && ram[7*0x2000]==0x77,
               "CPU accesses MBC30 ROM bank $80 and SRAM bank 7 without aliasing classic MBC3");
        ram[6*0x2000+123]=0x6C;
        const std::vector<uint8_t> battery(ram,ram+65536),clock(rtc,rtc+24);
        std::vector<uint8_t> saved(retro_serialize_size());
        expect(retro_serialize(saved.data(),saved.size()),"MBC30 bank $80 snapshot serializes");
        buttonsPressed=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
        for(unsigned frame=0;frame<4;++frame)retro_run();
        const auto frame=observedFrame;const auto pcm=latestAudio;
        std::vector<uint8_t> future(saved.size());expect(retro_serialize(future.data(),future.size()),"MBC30 future state saves");
        expect(retro_unserialize(saved.data(),saved.size()),"MBC30 snapshot restores high ROM bank");
        expect(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM)==ram && retro_get_memory_data(RETRO_MEMORY_RTC)==rtc,
               "MBC30 restore preserves SRAM and RTC pointers");
        for(unsigned n=0;n<4;++n)retro_run();
        std::vector<uint8_t> replay(saved.size());expect(retro_serialize(replay.data(),replay.size()),"MBC30 replay state saves");
        expect(frame==observedFrame && pcm==latestAudio && replay==future,"MBC30 replay has exact color, audio and hardware state");
        retro_unload_game();
        expect(retro_load_game(&game),"MBC30 reloads for frontend battery import");
        ram=static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));rtc=static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_RTC));
        std::copy(battery.begin(),battery.end(),ram);std::copy(clock.begin(),clock.end(),rtc);
        buttonsPressed=0;for(unsigned n=0;n<6;++n)retro_run();
        expect(ram[6*0x2000+123]==0x6C,"MBC30 upper-bank battery data survives a fresh content load");
        expect(retro_unserialize(saved.data(),saved.size()),"MBC30 snapshot loads after fresh content load");
        retro_unload_game();
    }
    buttonsPressed=0;
    std::cout<<"MBC30 libretro ROM/RAM/RTC, battery reload and state replay passed\n";
}

void runLibretroCgbBatteryGameProgressReload(std::vector<uint8_t> rom) {
    retro_game_info game{};
    game.path = "cgb-battery-game.gb";
    game.data = rom.data();
    game.size = rom.size();

    frontendAcceptsXrgb8888 = true;
    buttonsPressed = 0;
    upPressed = false;
    latchUpOnPoll = false;
    expect(retro_load_game(&game),
           "core loads a CGB-compatible battery game fixture");
    for (unsigned frame = 0; frame < 6; ++frame)
        retro_run();

    const size_t saveRamSize = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    expect(saveRamSize == 0x2000,
           "CGB game exposes its declared 8-KiB battery RAM");
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr && saveRam[0] == 0x11 &&
               saveRam[1] == 0x33 && saveRam[2] == 0xFE,
           "CGB game startup writes its expected cartridge progress signature");
    expect(observedFrame[80 * WIDTH + 80] == 0xFF0000,
           "CGB game renders its neutral color scene");
    const uint8_t initialProgress = saveRam[0x10];

    buttonsPressed = 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
    for (unsigned frame = 0; frame < 4; ++frame)
        retro_run();
    expect(observedFrame[80 * WIDTH + 80] == 0x0000FF,
           "CGB game input changes the visible color scene");
    expect(saveRam[0x10] > initialProgress,
           "CGB game advances progress in battery RAM while playing");

    const uint8_t savedProgress = saveRam[0x10];
    const std::vector<uint8_t> savedRam(saveRam, saveRam + saveRamSize);
    retro_unload_game();

    buttonsPressed = 0;
    expect(retro_load_game(&game),
           "frontend can start a fresh CGB content instance");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == saveRamSize,
           "fresh CGB instance exposes the same battery RAM size");
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr,
           "fresh CGB instance exposes its battery RAM buffer");
    std::copy(savedRam.begin(), savedRam.end(), saveRam);
    expect(saveRam[0x10] == savedProgress,
           "frontend restores CGB game progress before execution");
    for (unsigned frame = 0; frame < 6; ++frame)
        retro_run();
    expect(saveRam[0x10] > savedProgress,
           "reloaded CGB game reads and advances the restored progress");
    expect(observedFrame[80 * WIDTH + 80] == 0xFF0000,
           "reloaded CGB game returns to its neutral color scene");

    buttonsPressed = 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
    for (unsigned frame = 0; frame < 4; ++frame)
        retro_run();
    expect(observedFrame[80 * WIDTH + 80] == 0x0000FF,
           "reloaded CGB game still responds to directional input");
    retro_unload_game();
    buttonsPressed = 0;
}

void testLibretroCgbMbc1AndMbc5BatteryGameProgressReload() {
    runLibretroCgbBatteryGameProgressReload(
        LOTUSGB::Test::makeCgbMbc1BatteryExerciseRom());
    runLibretroCgbBatteryGameProgressReload(
        LOTUSGB::Test::makeCgbMbc5BatteryExerciseRom());
    std::cout << "CGB MBC1/MBC5 gameplay and battery SRAM reload passed\n";
}

void testLibretroCgbMbc3RtcGameplayAndBatteryReload() {
    auto rom = LOTUSGB::Test::makeCgbMbc3RtcExerciseRom();
    retro_game_info game{};
    game.path = "cgb-mbc3-rtc.gbc";
    game.data = rom.data();
    game.size = rom.size();

    buttonsPressed = 0;
    expect(retro_load_game(&game), "core loads a CGB-compatible MBC3+RTC game");
    expect(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0x8000 &&
               retro_get_memory_size(RETRO_MEMORY_RTC) == 24,
           "CGB MBC3 game exposes separate 32-KiB SRAM and RTC blocks");

    auto *rtc = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_RTC));
    expect(rtc != nullptr, "CGB MBC3 game exposes importable RTC data");
    std::fill(rtc, rtc + 24, 0);
    rtc[0] = 'L'; rtc[1] = 'G'; rtc[2] = 'R'; rtc[3] = 'T';
    rtc[4] = 1;       // Versioned persistence payload.
    rtc[5] = 37;      // Live seconds.
    rtc[9] = 0x40;    // Halt the clock so the test is independent of wall time.
    rtc[10] = 37;     // Latched seconds returned by the guest-visible register.
    rtc[14] = 0x40;   // Latched day-high register also records the halt bit.
    rtc[15] = 0xFF;   // Permit the guest's 0 -> 1 latch edge.

    for (unsigned frame = 0; frame < 2; ++frame)
        retro_run();
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr && saveRam[0x30] == 38,
           "CGB guest reads, increments and writes the MBC3 RTC seconds register");
    expect(rtc[5] == 38 && rtc[10] == 38 && (rtc[9] & 0x40) != 0,
           "RTC live and latched state reflect the guest register write");

    const std::vector<uint8_t> savedRam(saveRam, saveRam + 0x8000);
    const std::vector<uint8_t> savedRtc(rtc, rtc + 24);
    retro_unload_game();

    expect(retro_load_game(&game),
           "frontend can reload the CGB MBC3+RTC content instance");
    saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    rtc = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_RTC));
    expect(saveRam != nullptr && rtc != nullptr,
           "fresh CGB MBC3 instance exposes both importable battery blocks");
    std::copy(savedRam.begin(), savedRam.end(), saveRam);
    std::copy(savedRtc.begin(), savedRtc.end(), rtc);
    for (unsigned frame = 0; frame < 2; ++frame)
        retro_run();
    expect(saveRam[0x30] == 39 && rtc[5] == 39 && rtc[10] == 39,
           "reloaded CGB guest resumes from imported MBC3 RTC and SRAM state");
    retro_unload_game();
    std::cout << "CGB MBC3 RTC guest registers and frontend battery reload passed\n";
}

void testLibretroCgbRtcOfflineProgression() {
    auto rom = LOTUSGB::Test::makeCgbRtcOfflineResumeRom();
    retro_game_info game{};
    game.path = "cgb-rtc-offline.gbc";
    game.data = rom.data();
    game.size = rom.size();
    buttonsPressed = 0;
    expect(retro_load_game(&game), "load running-RTC offline-resume fixture");
    auto *rtc = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_RTC));
    expect(rtc && retro_get_memory_size(RETRO_MEMORY_RTC) == 24,
           "running RTC exposes the versioned battery block");
    std::fill_n(rtc, 24, 0);
    std::copy_n("LGRT", 4, rtc);
    rtc[4] = 1;
    rtc[5] = 58; rtc[6] = 59; rtc[7] = 23; rtc[8] = 255; rtc[9] = 1;
    rtc[15] = 0xFF;
    const auto unixNow = [] {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    };
    const uint64_t savedAt = unixNow() - 125;
    for (unsigned i = 0; i < 8; ++i)
        rtc[16 + i] = static_cast<uint8_t>(savedAt >> (8 * i));
    for (unsigned i = 0; i < 2; ++i) retro_run();
    auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(ram != nullptr, "offline-resume fixture exposes SRAM observations");
    uint64_t frozenAt = 0;
    for (unsigned i = 0; i < 8; ++i)
        frozenAt |= static_cast<uint64_t>(rtc[16 + i]) << (8 * i);
    expect(frozenAt >= savedAt + 125 && frozenAt <= unixNow(),
           "guest halt records the current host time after offline import");
    // Bound elapsed time by host observations rather than requiring execution
    // within one wall-clock second. No sleeps or arbitrary timing tolerance.
    std::array<uint8_t, 5> expected{};
    std::copy_n(ram + 0x30, 5, expected.begin());
    const uint64_t observed = expected[0] + 60ULL * expected[1] +
        3600ULL * expected[2] + 86400ULL *
        (expected[3] | (static_cast<unsigned>(expected[4] & 1) << 8));
    expect(expected[0] < 60 && expected[1] < 60 && expected[2] < 24 &&
               expected[4] == 0xC0 && observed >= 123 &&
               observed <= frozenAt - savedAt - 2,
           "guest sees offline seconds/minutes/day rollover and sticky carry");
    expect(std::equal(expected.begin(), expected.end(), rtc + 5) &&
               std::equal(expected.begin(), expected.end(), rtc + 10),
           "battery live/latched clock matches all five guest observations");
    const std::vector<uint8_t> battery(ram, ram + 0x8000), clock(rtc, rtc + 24);
    retro_unload_game();
    expect(retro_load_game(&game), "reload offline-resume content in a fresh instance");
    ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    rtc = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_RTC));
    expect(ram && rtc, "fresh instance exposes both battery import destinations");
    std::copy(battery.begin(), battery.end(), ram);
    std::copy(clock.begin(), clock.end(), rtc);
    std::fill_n(ram + 0x30, 5, 0); // Require new guest reads, not stale SRAM.
    for (unsigned i = 0; i < 2; ++i) retro_run();
    expect(std::equal(expected.begin(), expected.end(), ram + 0x30),
           "fresh guest reads restored halted clock without adding offline time twice");
    retro_unload_game();
    std::cout << "CGB RTC offline progression, rollover and battery resume passed\n";
}

void measureTobuInput(const std::string &romPath, const std::filesystem::path &output, bool deluxe = false) {
    const unsigned firstCheckpoint = deluxe ? 1780 : 1840;
    const auto rom = readBinary(romPath);
    expect(rom.size() == 0x40000, "Tobu measurement expects the pinned 256 KiB ROM");
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    expect(retro_load_game(&game), "Tobu Tobu Girl loads for input measurement");
    logLevels.clear();
    const auto button = [](unsigned id) { return 1u << id; };
    for (unsigned frame = 0; frame < firstCheckpoint; ++frame) {
        buttonsPressed = 0;
        if (deluxe) {
            if ((frame >= 900 && frame < 904) || (frame >= 1200 && frame < 1204) || (frame >= 1500 && frame < 1504))
                buttonsPressed = button(RETRO_DEVICE_ID_JOYPAD_START);
        } else {
            if (frame >= 180 && frame < 1445 && frame % 180 < 5)
                buttonsPressed = button(RETRO_DEVICE_ID_JOYPAD_START);
            if ((frame >= 1620 && frame < 1625) || (frame >= 1800 && frame < 1805))
                buttonsPressed = button(RETRO_DEVICE_ID_JOYPAD_A);
        }
        retro_run();
    }
    std::filesystem::create_directories(output);
    const auto writeFrame = [&](const std::string &name,
                                const std::array<uint32_t, WIDTH * HEIGHT> &frame) {
        std::ofstream file(output / (name + ".ppm"), std::ios::binary);
        file << "P6\n160 144\n255\n";
        for (auto pixel : frame) {
            const char rgb[] = {static_cast<char>(pixel >> 16),
                                static_cast<char>(pixel >> 8), static_cast<char>(pixel)};
            file.write(rgb, 3);
        }
        expect(static_cast<bool>(file), "Tobu evidence frame writes successfully");
    };
    const auto differs = [](const auto &a, const auto &b) {
        // Central playfield around the character; exclude the right-hand HUD.
        for (unsigned y = 40; y < 136; ++y)
            for (unsigned x = 40; x < 120; ++x)
                if (a[y * WIDTH + x] != b[y * WIDTH + x]) return true;
        return false;
    };
    struct Case { const char *name; unsigned mask; };
    const std::array<Case, 6> cases{{
        {"left", button(RETRO_DEVICE_ID_JOYPAD_LEFT)},
        {"right", button(RETRO_DEVICE_ID_JOYPAD_RIGHT)},
        {"a-no-direction", button(RETRO_DEVICE_ID_JOYPAD_A)},
        {"flap-b", button(RETRO_DEVICE_ID_JOYPAD_B)},
        {"right-dash", button(RETRO_DEVICE_ID_JOYPAD_RIGHT) | button(RETRO_DEVICE_ID_JOYPAD_A)},
        {"right-flap", button(RETRO_DEVICE_ID_JOYPAD_RIGHT) | button(RETRO_DEVICE_ID_JOYPAD_B)},
    }};
    constexpr unsigned WINDOW = 8, SAMPLES = 12;
    using Sequence = std::array<std::array<uint32_t, WIDTH * HEIGHT>, WINDOW>;
    // Heap storage avoids multi-megabyte test-stack allocations.
    auto neutral = std::make_unique<Sequence>();
    auto pulse = std::make_unique<Sequence>();
    auto held = std::make_unique<Sequence>();
    auto rightPulse = std::make_unique<Sequence>();
    auto leftPulse = std::make_unique<Sequence>();
    std::ofstream report(output / "measurements.json");
    report << "{\"first_checkpoint\":" << firstCheckpoint << ",\"samples\":12,\"window\":8,"
              "\"roi\":[40,40,120,136],\"step_mode\":\""
#ifndef LOTUSGB_TEST_FIXED_FRAME_STEP
           << "vblank-presentation"
#else
           << "fixed-tcycles"
#endif
           << "\",\"results\":[\n";
    bool first = true;
    for (unsigned sample = 0; sample < SAMPLES; ++sample) {
        std::vector<uint8_t> saved(retro_serialize_size());
        expect(!saved.empty() && retro_serialize(saved.data(), saved.size()), "save Tobu checkpoint");
        if (sample == 0) {
            writeFrame("before", observedFrame);
            if (deluxe) {
                std::ofstream stateFile(output / "gameplay.state",std::ios::binary);
                stateFile.write(reinterpret_cast<const char *>(saved.data()),saved.size());
                expect(static_cast<bool>(stateFile),"Deluxe gameplay state writes for a fresh frontend session");
            }
        }
        std::vector<std::vector<int16_t>> branchPcm;
        std::vector<uint8_t> branchState(saved.size());
        const auto runBranch = [&](unsigned mask, bool onePoll, Sequence &frames) {
            branchPcm.clear();
            expect(retro_unserialize(saved.data(), saved.size()), "restore Tobu comparison checkpoint");
            for (unsigned frame = 0; frame < WINDOW; ++frame) {
                buttonsPressed = !onePoll || frame == 0 ? mask : 0;
                const auto polls = inputPollCount, videos = videoRefreshCount;
                retro_run();
                expect(inputPollCount == polls + 1 && videoRefreshCount == videos + 1,
                       "Tobu comparison gets one input poll and video callback per run");
                frames[frame] = observedFrame;
                branchPcm.push_back(latestAudio);
            }
            expect(retro_serialize(branchState.data(),branchState.size()),"Tobu branch end state saves");
        };
        runBranch(0, false, *neutral);
        const auto neutralPcm=branchPcm;
        const auto neutralState=branchState;
        // Repeated neutral replay must be identical before attributing differences to input.
        runBranch(0, false, *pulse);
        expect(*neutral == *pulse && neutralPcm==branchPcm && neutralState==branchState,
               "Tobu neutral replay reproduces exact frames, PCM and full state");
        for (const auto &item : cases) {
            runBranch(item.mask, true, *pulse);
            runBranch(item.mask, false, *held);
            if (item.mask == button(RETRO_DEVICE_ID_JOYPAD_LEFT)) *leftPulse = *pulse;
            if (item.mask == button(RETRO_DEVICE_ID_JOYPAD_RIGHT)) {
                *rightPulse = *pulse;
                expect(*leftPulse != *rightPulse, "Tobu Left and Right produce distinct responses");
            }
            unsigned press = 0, tap = 0, release = 0;
            unsigned compoundEffect = 0;
            for (unsigned frame = 0; frame < WINDOW; ++frame) {
                if (!press && differs((*held)[frame], (*neutral)[frame])) press = frame + 1;
                if (!tap && differs((*pulse)[frame], (*neutral)[frame])) tap = frame + 1;
                if (frame > 0 && !release && differs((*pulse)[frame], (*held)[frame])) release = frame;
                if ((item.mask & button(RETRO_DEVICE_ID_JOYPAD_RIGHT)) &&
                    item.mask != button(RETRO_DEVICE_ID_JOYPAD_RIGHT) &&
                    !compoundEffect && differs((*pulse)[frame], (*rightPulse)[frame]))
                    compoundEffect = frame + 1;
                if (sample == 0) {
                    writeFrame(std::string(item.name) + "-pulse-" + std::to_string(frame + 1), (*pulse)[frame]);
                    writeFrame(std::string(item.name) + "-held-" + std::to_string(frame + 1), (*held)[frame]);
                }
            }
            const bool directionalOrFlap = item.mask != button(RETRO_DEVICE_ID_JOYPAD_A);
            if (directionalOrFlap && (!press || !tap))
                std::cerr << "Tobu checkpoint=" << firstCheckpoint + sample << " action=" << item.name
                          << " held=" << press << " pulse=" << tap << '\n';
            // A without a direction is diagnostic: do not equate absence of a
            // directionless dash with lost input. Direction+A is tested below.
            expect(!directionalOrFlap || (press > 0 && tap > 0),
                   "Tobu movement, flap and directional dash visibly respond to held and one-poll input");
            if ((item.mask & button(RETRO_DEVICE_ID_JOYPAD_RIGHT)) &&
                item.mask != button(RETRO_DEVICE_ID_JOYPAD_RIGHT))
                expect(compoundEffect > 0, "Tobu direction plus A/B differs from direction alone");
            if (!first) report << ",\n";
            first = false;
            report << "{\"checkpoint\":" << firstCheckpoint + sample << ",\"action\":\"" << item.name
                   << "\",\"held_press_call\":" << press << ",\"pulse_press_call\":" << tap
                   << ",\"release_difference_call\":" << release
                   << ",\"compound_effect_call\":" << compoundEffect << '}';
        }
        if (sample == 0)
            for (unsigned frame = 0; frame < WINDOW; ++frame)
                writeFrame("neutral-" + std::to_string(frame + 1), (*neutral)[frame]);
        expect(retro_unserialize(saved.data(), saved.size()), "restore neutral Tobu timeline");
        buttonsPressed = 0;
        retro_run();
    }
    expect(std::find(logLevels.begin(), logLevels.end(), RETRO_LOG_ERROR) == logLevels.end(),
           "Tobu input measurement reports no core errors");
    report << "\n]}\n";
    report.close();
    expect(static_cast<bool>(report), "Tobu measurement report writes successfully");
    std::cout << "Tobu input measurement: 12 checkpoints x 6 actions; neutral replay, "
                 "held input and one-poll response checks passed\n";
}

void testLibretroLinkSubsystem() {
    expect(linkSubsystem && std::string(linkSubsystem->ident) == "gb_link_2p" &&
           linkSubsystem->num_roms == 2, "core advertises a two-ROM link subsystem");
    auto serialRom = [](uint8_t value, uint8_t control) {
        std::vector<uint8_t> rom(0x8000);
        rom[0x147] = 0x03;
        rom[0x149] = 0x02;
        const uint8_t code[] = {
            0x3E, 0x0A, 0xEA, 0, 0,   // Enable SRAM.
            0x3E, value, 0xE0, 0x01,   // Set SB.
            0x3E, control, 0xE0, 0x02, // Start the transfer.
            0xF0, 0x02, 0xCB, 0x7F,   // Wait until SC bit 7 clears.
            0x20, 0xFA,
            0xF0, 0x01, 0xEA, 0, 0xA0, // Record received SB in SRAM.
            0x18, 0xFE,
        };
        std::copy(std::begin(code), std::end(code), rom.begin() + 0x100);
        return rom;
    };
    const auto first = serialRom(0xA5, 0x81);
    const auto second = serialRom(0x3C, 0x80);
    const retro_game_info games[] = {
        {"same.gb", first.data(), first.size(), nullptr},
        {"same.gb", second.data(), second.size(), nullptr},
    };
    const auto &firstSave = linkSubsystem->roms[0].memory[0];
    const auto &secondSave = linkSubsystem->roms[1].memory[0];
    expect(std::string(firstSave.extension) != secondSave.extension,
           "identical content basenames have separate save paths");
    expect(!retro_load_game_special(linkSubsystem->id, games, 1),
           "link requires both ROMs");
    expect(retro_load_game_special(linkSubsystem->id, games, 2), "both link ROMs load");
    auto *firstRam = static_cast<uint8_t *>(retro_get_memory_data(firstSave.type));
    auto *secondRam = static_cast<uint8_t *>(retro_get_memory_data(secondSave.type));
    expect(firstRam && secondRam && firstRam != secondRam &&
           retro_get_memory_size(firstSave.type) == 8192 &&
           retro_get_memory_size(secondSave.type) == 8192,
           "both battery regions are independently exposed");
    expect(retro_serialize_size() == 0, "single-system snapshots are disabled during local link");
    retro_set_video_refresh([](const void *data, unsigned width, unsigned height, size_t pitch) {
        expect(data && width == 2 * WIDTH && height == HEIGHT &&
               pitch == width * sizeof(uint32_t), "link outputs two screens side by side");
    });
    retro_run();
    expect(firstRam[0] == 0x3C && secondRam[0] == 0xA5, "both CPUs store the peer's byte");
    retro_reset();
    expect(firstRam == retro_get_memory_data(firstSave.type) &&
           secondRam == retro_get_memory_data(secondSave.type),
           "link reset preserves both frontend save pointers");
    firstRam[0] = secondRam[0] = 0;
    retro_run();
    expect(firstRam[0] == 0x3C && secondRam[0] == 0xA5, "link is rewired after reset");
    retro_unload_game();
    expect(retro_get_memory_data(secondSave.type) == nullptr, "link unload releases peer memory");
    retro_set_video_refresh(videoRefreshCallback);
}


void testPartyBlockCodecDetectorAndValidator() {
    using namespace LOTUSGB::PartyBlock;
    // Block codec round trip, checksum failure and length bounds.
    BlockPacket block;
    block.phaseId = 7;
    block.startSequence = 1234;
    block.payload.assign(kGen2PhaseLength, 0x42);
    const auto encoded = encodeBlockPacket(block);
    const auto decoded = decodeBlockPacket(encoded.data(), encoded.size());
    expect(decoded && decoded->phaseId == 7 &&
               decoded->startSequence == 1234 &&
               decoded->payload == block.payload,
           "party block codec round-trips phase, sequence and payload");
    auto corrupted = encoded;
    corrupted[kBlockHeaderSize + 10] ^= 0xFF;
    expect(!decodeBlockPacket(corrupted.data(), corrupted.size()),
           "party block checksum failure is rejected");
    expect(!decodeBlockPacket(encoded.data(), encoded.size() - 1),
           "truncated party block is rejected");
    BlockPacket oversized;
    oversized.payload.assign(kMaxBlockBytes + 1, 0);
    const auto oversizedEncoded = encodeBlockPacket(oversized);
    expect(!decodeBlockPacket(oversizedEncoded.data(),
                              oversizedEncoded.size()),
           "oversized party block exceeds the bounded queue limit");

    // Bidirectional detector: one-sided synchronisation never confirms;
    // both directions plus the preamble byte starts the phase.
    Gen2Detector detector;
    for (int i = 0; i < 8; ++i) detector.observeOutgoing(0x75);
    for (int i = 0; i < 8; ++i) detector.observeOutgoing(0x76);
    expect(!detector.confirmed(),
           "one-sided sync pattern does not confirm a party phase");
    expect(!detector.observeOutgoing(kPreambleByte),
           "preamble without confirmation does not start a phase");
    detector.reset();
    for (int i = 0; i < 8; ++i) {
        detector.observeOutgoing(0x75);
        detector.observeIncoming(0x75);
    }
    for (int i = 0; i < 5; ++i) detector.observeOutgoing(0x00);
    for (int i = 0; i < 8; ++i) {
        detector.observeOutgoing(0x76);
        detector.observeIncoming(0x76);
    }
    expect(detector.confirmed(),
           "bidirectional sync pattern confirms a party phase");
    expect(detector.observeOutgoing(kPreambleByte),
           "first preamble byte after confirmation starts the phase");
    expect(!detector.observeOutgoing(kPreambleByte),
           "phase start fires exactly once");
    expect(detector.mode() == Gen2Detector::Mode::Trade &&
               detector.phaseLength() == kGen2PhaseLength,
           "trade sync actions select the trade phase length");

    Gen2Detector delayed;
    const auto repeatAction = [&](uint8_t action, unsigned n) {
        for (unsigned i = 0; i < n; ++i) {
            delayed.observeOutgoing(action);
            delayed.observeIncoming(action);
        }
    };
    repeatAction(0x76, 4);
    repeatAction(0x75, 3);
    expect(!delayed.confirmed(), "old second actions cannot confirm a new sync");
    repeatAction(0, 2);
    repeatAction(0x76, 1);
    expect(!delayed.confirmed(), "a single second action is insufficient");
    repeatAction(0x76, 2);
    expect(delayed.confirmed(), "short ordered sync runs work on delayed links");

    // Colosseum sync actions (0x85/0x86) select the battle phase:
    // same segments without mail.
    Gen2Detector battleDetector;
    for (int i = 0; i < 8; ++i) {
        battleDetector.observeOutgoing(0x85);
        battleDetector.observeIncoming(0x85);
    }
    for (int i = 0; i < 8; ++i) {
        battleDetector.observeOutgoing(0x86);
        battleDetector.observeIncoming(0x86);
    }
    expect(battleDetector.confirmed() &&
               battleDetector.mode() == Gen2Detector::Mode::Battle &&
               battleDetector.phaseLength() == kGen2BattlePhaseLength,
           "battle sync actions confirm the battle party phase");
    std::vector<uint8_t> battleCollected = {0x86, 0x00};
    const auto appendBattle = [&battleCollected](size_t run, size_t payload,
                                                 uint8_t fill) {
        battleCollected.insert(battleCollected.end(), run, kPreambleByte);
        battleCollected.insert(battleCollected.end(), payload, fill);
    };
    appendBattle(8, 10, 0x11);
    appendBattle(6, 447, 0x22);
    appendBattle(4, 197, 0x33);
    battleCollected.push_back(0x80);
    const auto battleCanonical = canonicalizeCloneStream(
        battleCollected, gen2BattleSegments());
    expect(battleCanonical &&
               battleCanonical->size() == kGen2BattlePhaseLength &&
               validateCloneStream(*battleCanonical, gen2BattleSegments()),
           "battle clone stream canonicalizes without mail");

    // The first FD can lead by a byte. Both endpoints must keep that
    // crossing, the paired preamble and the timing-sensitive seed on wire.
    PairedWindow early, late;
    const auto pair = [&](uint8_t a, uint8_t b) {
        early.observe(a, b);
        late.observe(b, a);
    };
    pair(0xFD, 0x00);
    expect(!early.segment && !late.segment, "one-sided FD stays on the byte stream");
    for (int i = 0; i < 7; ++i) pair(0xFD, 0xFD);
    for (int i = 0; i < 10; ++i) pair(0x11, 0x11);
    size_t a = 0, b = 0;
    const auto &layout = gen2BattleSegments();
    expect(early.segment == 1 && !early.offer(*battleCanonical, layout, 0x11, a),
           "the seed segment never offers a block");
    for (int i = 0; i < 6; ++i) pair(0xFD, 0xFD);
    pair(0x22, 0xFD);
    for (int i = 0; i < 12; ++i) pair(0x22, 0x22);
    const auto left = early.offer(*battleCanonical, layout, 0x22, a);
    const auto right = late.offer(*battleCanonical, layout, 0x22, b);
    expect(left == 433 && right == 434 && a == b + 1 &&
               a + std::min(left, right) == 470,
           "unequal preambles align at the shorter payload suffix");
    expect(!late.offer(*battleCanonical, layout, 0x33, b),
           "divergent real output cannot advertise a block");
    early.consumed = true;
    pair(0x22, 0x22);
    expect(!early.offer(*battleCanonical, layout, 0x22, a),
           "ordinary tail bytes cannot re-offer an audited block");

    // Gen 1: 0x60 sync repeats while one player waits, so the runs
    // are asymmetric (real Netplay measured 4:12 and 47:2). Sync
    // evidence from both directions only raises a candidate; the
    // first paired preamble confirms, on the same pair that starts
    // the seed segment.
    const auto gen1Sync = [](Gen1Detector &detector, unsigned out,
                             unsigned in) {
        // Interleave like paired transfers: the waiting side repeats
        // while the other side mostly sends other traffic.
        unsigned sentOut = 0, sentIn = 0;
        while (sentOut < out || sentIn < in) {
            if (sentOut < out) {
                detector.observeOutgoing(0x60);
                ++sentOut;
            } else {
                detector.observeOutgoing(0xD0);
            }
            if (sentIn < in) {
                detector.observeIncoming(0x60);
                ++sentIn;
            }
        }
    };
    Gen1Detector gen1Detector;
    gen1Sync(gen1Detector, 47, 0);
    expect(!gen1Detector.candidate() && !gen1Detector.confirmed() &&
               !gen1Detector.confirmPairedPreamble(),
           "one-sided Gen 1 sync never confirms, even at the preamble");
    gen1Detector.reset();
    gen1Sync(gen1Detector, 1, 1);
    expect(!gen1Detector.candidate() &&
               !gen1Detector.confirmPairedPreamble(),
           "a single Gen 1 sync byte each way is not a candidate");
    gen1Detector.reset();
    gen1Sync(gen1Detector, 47, 2);
    expect(gen1Detector.candidate() && !gen1Detector.confirmed(),
           "asymmetric 47:2 Gen 1 sync raises a candidate only");
    expect(!gen1Detector.observeOutgoing(kPreambleByte) &&
               !gen1Detector.confirmed(),
           "one-sided preamble does not confirm a Gen 1 candidate");
    expect(gen1Detector.confirmPairedPreamble() &&
               gen1Detector.confirmed() &&
               gen1Detector.phaseLength() == kGen1PhaseLength &&
               !gen1Detector.confirmPairedPreamble(),
           "paired preamble confirms asymmetric 47:2 Gen 1 sync once");
    gen1Detector.reset();
    gen1Sync(gen1Detector, 2, 47);
    expect(gen1Detector.candidate() && !gen1Detector.confirmed() &&
               gen1Detector.confirmPairedPreamble() &&
               gen1Detector.confirmed(),
           "paired preamble confirms asymmetric 2:47 Gen 1 sync");
    gen1Detector.reset();
    gen1Sync(gen1Detector, 4, 12);
    expect(gen1Detector.confirmed() &&
               gen1Detector.observeOutgoing(kPreambleByte),
           "symmetric Gen 1 sync still confirms before the preamble");
    // Player timing: the late side's sync bytes arrive after long
    // stretches of menu/room traffic, refreshed by the waiting
    // side's repeats in the other direction.
    gen1Detector.reset();
    for (int i = 0; i < 40; ++i) {
        gen1Detector.observeOutgoing(0xD0);
        gen1Detector.observeIncoming(0x60);
    }
    gen1Detector.observeOutgoing(0x60);
    for (int i = 0; i < 18; ++i) {
        gen1Detector.observeOutgoing(0xD0);
        gen1Detector.observeIncoming(0x60);
    }
    gen1Detector.observeOutgoing(0x60);
    expect(gen1Detector.candidate() && !gen1Detector.confirmed() &&
               gen1Detector.confirmPairedPreamble(),
           "late Gen 1 sync bytes still confirm at the paired preamble");
    // Room entry: candidate sync followed by room traffic and a
    // one-sided preamble must not confirm or launch a clone; a
    // candidate left without sync activity expires.
    gen1Detector.reset();
    gen1Sync(gen1Detector, 47, 2);
    for (int i = 0; i < 32; ++i) gen1Detector.observeOutgoing(0xD0);
    expect(gen1Detector.candidate() && !gen1Detector.confirmed(),
           "Gen 1 room traffic does not confirm a candidate");
    for (int i = 0; i < 5000; ++i) gen1Detector.observeOutgoing(0xD0);
    expect(!gen1Detector.candidate() &&
               !gen1Detector.confirmPairedPreamble(),
           "stale Gen 1 candidate expires without sync activity");
    PairedWindow gen1Window;
    for (int i = 0; i < 32; ++i)
        gen1Window.observe(0xD0, 0xD0);
    gen1Window.observe(kPreambleByte, 0);
    expect(!gen1Window.seedStarted(), "Gen 1 room traffic cannot launch a clone");
    gen1Window.observe(kPreambleByte, kPreambleByte);
    expect(gen1Window.seedStarted() && gen1Window.prefix.size() == 1 &&
               gen1Window.prefix.front() == kPreambleByte,
           "Gen 1 clone starts with the first paired seed byte");
    // Asymmetric candidate plus window: confirmation and the seed
    // start land on the same paired preamble byte, so the clone
    // snapshot prefix is exactly that byte.
    gen1Detector.reset();
    gen1Sync(gen1Detector, 2, 47);
    PairedWindow gen1CandidateWindow;
    gen1CandidateWindow.observe(kPreambleByte, 0);
    expect(gen1Detector.candidate() && !gen1Detector.confirmed() &&
               !gen1CandidateWindow.seedStarted(),
           "Gen 1 candidate waits through a one-sided preamble");
    gen1CandidateWindow.observe(kPreambleByte, kPreambleByte);
    expect(gen1CandidateWindow.seedStarted() &&
               gen1Detector.confirmPairedPreamble() &&
               gen1CandidateWindow.prefix.size() == 1,
           "Gen 1 candidate confirms on the first paired seed byte");
    std::vector<uint8_t> gen1Collected = {0x60, 0x00};
    const auto appendGen1 = [&gen1Collected](size_t run, size_t payload,
                                             uint8_t fill) {
        gen1Collected.insert(gen1Collected.end(), run, kPreambleByte);
        gen1Collected.insert(gen1Collected.end(), payload, fill);
    };
    appendGen1(8, 10, 0x11);
    appendGen1(6, 418, 0x22);
    appendGen1(4, 197, 0x33);
    gen1Collected.push_back(0x60);
    const auto gen1Canonical =
        canonicalizeCloneStream(gen1Collected, gen1Segments());
    expect(gen1Canonical && gen1Canonical->size() == kGen1PhaseLength &&
               validateCloneStream(*gen1Canonical, gen1Segments()),
           "Gen 1 clone stream canonicalizes");

    // Clone stream structural validation.
    std::vector<uint8_t> stream(kGen2PhaseLength, 0x11);
    std::fill(stream.begin(), stream.begin() + 7, kPreambleByte);
    std::fill(stream.begin() + kGen2RnSegment,
              stream.begin() + kGen2RnSegment + 6, kPreambleByte);
    std::fill(stream.begin() + kGen2RnSegment + kGen2PartySegment,
              stream.begin() + kGen2RnSegment + kGen2PartySegment + 3,
              kPreambleByte);
    std::fill(stream.begin() + kGen2RnSegment + kGen2PartySegment +
                  kGen2PatchSegment,
              stream.begin() + kGen2RnSegment + kGen2PartySegment +
                  kGen2PatchSegment + 5,
              kMailPreambleByte);
    expect(validateGen2CloneStream(stream),
           "canonical clone stream validates");
    stream[100] = 0xFE;
    expect(!validateGen2CloneStream(stream),
           "no-data sentinel in clone payload is rejected");
    stream[100] = 0x11;
    stream[kGen2RnSegment] = 0x00;
    expect(!validateGen2CloneStream(stream),
           "missing segment preamble is rejected");
    std::vector<uint8_t> collected = {0x00, 0x76, 0x76, 0x00};
    collected.insert(collected.end(), stream.begin(), stream.end());
    expect(findPhaseStart(collected) == 4,
           "phase start is the first preamble run in a clone stream");

    // Variable preamble runs (sender repeats while waiting) canonicalize
    // back to the fixed layout; a payload starting with the preamble
    // byte must not be eaten by the run.
    std::vector<uint8_t> variable = {0x76, 0x76, 0x00};
    const auto appendSegment = [&variable](uint8_t preamble, size_t run,
                                           size_t payload, uint8_t fill) {
        variable.insert(variable.end(), run, preamble);
        variable.insert(variable.end(), payload, fill);
    };
    appendSegment(0xFD, 9, 10, 0x11);
    variable.back() = 0x12;
    // Run lengths are at least the buffer preamble length (repeats
    // while synchronising only add more), so use the canonical run.
    appendSegment(0xFD, 6, 447, 0x22);
    variable[variable.size() - 447] = 0xFD;
    appendSegment(0xFD, 5, 197, 0x33);
    appendSegment(0x20, 6, 385, 0x44);
    variable.push_back(0x70);
    const auto canonical = canonicalizeGen2CloneStream(variable);
    expect(canonical && canonical->size() == kGen2PhaseLength &&
               validateGen2CloneStream(*canonical),
           "variable preamble clone stream canonicalizes");
    expect(canonical &&
               (*canonical)[kGen2RnSegment + 6] == 0xFD,
           "payload preamble byte survives canonicalization");
    for (int i = 0; i < 8; ++i)
        variable.pop_back();
    expect(!canonicalizeGen2CloneStream(variable),
           "truncated clone stream does not canonicalize");
}


void testLibretroPartyHelloHandshakeIsReliable() {
    // Client side: the hello sent from start() can be lost before the
    // host is ready, so it is resent periodically until the peer hello
    // arrives. Every received hello is answered with an ack even though
    // we already sent ours; acks and duplicates stay idempotent.
    capturedNetpacketPackets.clear();
    netpacketInterface->start(1, captureNetpacketSend, mockNetpacketPollReceive);
    expect(capturedNetpacketPackets.size() == 1 &&
               isPartyHello(capturedNetpacketPackets[0], false),
           "client sends one party hello at session start");
    netpacketInterface->start(1, captureNetpacketSend, mockNetpacketPollReceive);
    netpacketInterface->poll();
    expect(capturedNetpacketPackets.size() == 1,
           "refreshing callbacks does not restart the Hello handshake");
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    netpacketInterface->poll();
    expect(capturedNetpacketPackets.size() == 2 &&
               isPartyHello(capturedNetpacketPackets[1], false),
           "unacknowledged party hello is resent after the interval");
    const auto peerHello = partyHelloPacket(false);
    netpacketInterface->receive(peerHello.data(), peerHello.size(), 0);
    expect(capturedNetpacketPackets.size() == 3 &&
               isPartyHello(capturedNetpacketPackets[2], true),
           "received party hello is answered with an ack hello");
    netpacketInterface->receive(peerHello.data(), peerHello.size(), 0);
    expect(capturedNetpacketPackets.size() == 4 &&
               isPartyHello(capturedNetpacketPackets[3], true),
           "duplicate party hello is acked again without side effects");
    const auto peerAck = partyHelloPacket(true);
    netpacketInterface->receive(peerAck.data(), peerAck.size(), 0);
    for (int i = 0; i < 10; ++i)
        netpacketInterface->poll();
    expect(capturedNetpacketPackets.size() == 4,
           "acks are not answered and resending stops once the peer hello arrives");
    netpacketInterface->stop();

    // Host side: a hello that arrives before the connected callback
    // registers the client id is dropped by the receive filter. The
    // client's periodic resend then completes the handshake.
    capturedNetpacketPackets.clear();
    netpacketInterface->start(0, captureNetpacketSend, mockNetpacketPollReceive);
    netpacketInterface->receive(peerHello.data(), peerHello.size(), 1);
    expect(capturedNetpacketPackets.empty(),
           "host drops a party hello from an unregistered client id");
    expect(netpacketInterface->connected(1), "host accepts the test client");
    expect(capturedNetpacketPackets.size() == 1 &&
               isPartyHello(capturedNetpacketPackets[0], false),
           "host sends its party hello when the client connects");
    netpacketInterface->receive(peerHello.data(), peerHello.size(), 1);
    expect(capturedNetpacketPackets.size() == 2 &&
               isPartyHello(capturedNetpacketPackets[1], true),
           "resent client hello completes the host handshake with an ack");
    netpacketInterface->stop();
}

void testLibretroNetpacketSerialExchange() {
    expect(netpacketInterface && netpacketInterface->start &&
           netpacketInterface->receive && netpacketInterface->stop &&
           netpacketInterface->poll && netpacketInterface->protocol_version &&
           std::string(netpacketInterface->protocol_version) ==
               LOTUSGB_NETPACKET_PROTOCOL_VERSION,
           "core registers a versioned RetroArch Netpacket interface");
    netpacketTraceOption = "off";
    logMessages.clear();
    logLevels.clear();
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0, 0xEA, 0, 0xA0,      // Clear the received-byte location.
        0x3E, 0xA5, 0xE0, 1,          // Load SB.
        0x3E, 0x81, 0xE0, 2,          // Start internal-clock transfer.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,       // Store received byte.
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket.gb", rom.data(), rom.size(), nullptr};
    expect(retro_load_game(&game), "single-ROM link game loads for Netpacket");
    mockSerialRequests = 0;
    netpacketInterface->start(1, mockNetpacketSend, mockNetpacketPollReceive);
    expect(std::any_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find(
                   "RetroArch serial Netpacket started as client; protocol=" LOTUSGB_NETPACKET_PROTOCOL_VERSION) !=
                   std::string::npos;
           }),
           "Netpacket startup log identifies the client protocol version");
    retro_run();
    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(mockSerialRequests == 1 && saveRam && saveRam[0] == 0x3C,
           "one reliable Netpacket exchange delivers a complete peer byte to the game");
    expect(std::none_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find("Serial byte pair:") != std::string::npos;
           }),
           "per-byte Netpacket logging stays disabled by default");
    netpacketInterface->stop();
    retro_unload_game();

    logMessages.clear();
    logLevels.clear();
    netpacketTraceOption = "on";
    expect(retro_load_game(&game), "debug-trace serial ROM reloads with byte trace enabled");
    mockSerialRequests = 0;
    netpacketInterface->start(1, mockNetpacketSend, mockNetpacketPollReceive);
    retro_run();
    const auto hasInfoSerialState = [](const char *event) {
        const std::string prefix = std::string("Serial state (") + event + ")";
        for (size_t index = 0; index < logMessages.size(); ++index) {
            const std::string &message = logMessages[index];
            if (logLevels[index] != RETRO_LOG_INFO ||
                message.find(prefix) == std::string::npos)
                continue;
            const char *fields[] = {"cpu_tcycles=", "PC=", "SB=", "SC=",
                                    "IF=", "IE=", "IME=", "HALT=", "STOP="};
            return std::all_of(std::begin(fields), std::end(fields),
                               [&message](const char *field) {
                                   return message.find(field) != std::string::npos;
                               });
        }
        return false;
    };
    expect(hasInfoSerialState("transfer-start") &&
               hasInfoSerialState("after-byte-pair"),
           "opt-in Netpacket trace records CPU and serial state before and after byte pairing at INFO level");
    expect(std::any_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find("Serial byte pair:") != std::string::npos;
           }) && std::find(logLevels.begin(), logLevels.end(), RETRO_LOG_DEBUG) != logLevels.end(),
           "opt-in Netpacket trace also records detailed paired-byte data at DEBUG level");
    netpacketInterface->stop();
    retro_unload_game();
    netpacketTraceOption = "off";
}

void testLibretroNetpacketExternalEdgeDiagnostics() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0x00, 0xE0, 1,          // Clear SB.
        0x3E, 0x80, 0xE0, 2,          // Start external-clock transfer.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,       // Store the received byte.
        0x3E, 0x00, 0xE0, 1,          // Prepare a second byte.
        0x3E, 0x80, 0xE0, 2,          // Start the next external transfer.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 1, 0xA0,       // Store the queued peer byte.
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-external-clock.gb", rom.data(),
                               rom.size(), nullptr};
    netpacketTraceOption = "off";
    logMessages.clear();
    logLevels.clear();
    expect(retro_load_game(&game), "external-clock diagnostic ROM loads");
    mockSerialRequests = 0;
    netpacketInterface->start(1, mockNetpacketSendWithoutReply,
                              mockNetpacketPollReceive);
    retro_run();

    expect(mockSerialRequests == 0,
           "arming an external port does not send a byte or supply a clock");

    const std::array<uint8_t, 13> peerByte{
        'L', 'G', 'B', 'L', 4, 0, 0, 0, 0, 1, 0x3C};
    netpacketInterface->receive(peerByte.data(), peerByte.size(), 0);
    retro_run();
    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam && saveRam[0] == 0x3C && mockSerialRequests == 1,
           "a peer clock request completes the external transfer and emits one reply");

    netpacketInterface->receive(peerByte.data(), peerByte.size(), 0);
    auto secondPeerByte = peerByte;
    secondPeerByte[9] = 2;
    secondPeerByte[10] = 0x96;
    netpacketInterface->receive(secondPeerByte.data(), secondPeerByte.size(), 0);
    retro_run();
    expect(saveRam && saveRam[1] == 0x96,
           "the next peer byte is paired from the ordered receive queue");
    netpacketInterface->stop();
    expect(std::any_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find("Received the first peer serial byte") !=
                      std::string::npos;
           }),
           "diagnostics identify the first peer byte");
    expect(std::any_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find("Serial byte paired:") !=
                      std::string::npos;
           }),
           "diagnostics identify an ordered byte pair");
    expect(std::any_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find("bytes_sent=2 peer_bytes_received=3 bytes_paired=2 sequence_errors=0 duplicate_peer_bytes=1") !=
                      std::string::npos;
           }),
           "Netpacket summary counts paired bytes and duplicate peer packets");
    expect(std::any_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find("Netpacket diagnostics (frontend stopped Netpacket") !=
                          std::string::npos &&
                      message.find("session_us=") != std::string::npos;
           }),
           "Netpacket summary includes monotonic elapsed time from session start");
    retro_unload_game();
}

void checkFailedHostIsolation();

void testSerialAdmissionFailures() {
    std::vector<uint8_t> rom(0x8000);
    const retro_game_info game{"serial-admission.gb", rom.data(), rom.size(), nullptr};
    expect(retro_load_game(&game), "serial admission probe loads");
    expect(std::string(netpacketInterface->protocol_version) == "LotusGB-serial-stream-v7",
           "frontend advertises the v7 wire format");
    using Packet = std::vector<uint8_t>;
    const Packet first{'L', 'G', 'B', 'L', 4, 0, 0, 0, 0, 1, 0x42, 0, 0};
    auto bad = [&](Packet packet, bool queueFirst = false) {
        netpacketInterface->start(0, captureNetpacketSend, mockNetpacketPollReceive);
        expect(netpacketInterface->connected(1), "fresh session accepts same peer ID");
        auto send = [](const Packet &bytes) {
            netpacketInterface->receive(bytes.data(), bytes.size(), 1);
        };
        // Only the registered peer can terminate the session.
        netpacketInterface->receive(packet.data(), packet.size(), 2);
        if (queueFirst) {
            send(first);
            send(first);
        }
        capturedNetpacketPackets.clear();
        const auto hello = partyHelloPacket(false);
        netpacketInterface->receive(hello.data(), hello.size(), 1);
        expect(capturedNetpacketPackets.size() == 1, "session live before invalid packet");
        const auto before = logMessages.size();
        send(packet);
        expect(logMessages.size() > before && logLevels.back() == RETRO_LOG_WARN,
               "inconsistent packet warns before isolation");
        checkFailedHostIsolation();
        netpacketInterface->stop();
    };
    auto packet = first;
    packet[4] = 5;
    bad(packet); // No pending request.
    packet[9] = 2;
    bad(packet, true); // Future reply.
    packet[4] = 4;
    bad(packet); // Missing first byte.
    packet[9] = 3;
    bad(packet, true); // Gap after queued first byte.
    packet = first;
    packet[10] ^= 1;
    bad(packet, true);
    packet = first;
    packet[12] = 1;
    bad(packet, true);
    packet = first;
    packet[9] = 0;
    bad(packet);
    packet = first;
    packet[5] = 1;
    bad(packet);
    packet = first;
    packet[4] = 10;
    bad(packet);
    packet = first;
    packet[11] = 9;
    bad(packet);
    packet = first;
    packet.resize(19); // Legacy v6 request.
    bad(packet);
    packet.resize(12);
    bad(packet);
    packet = first;
    packet[0] = 0;
    bad(packet);
    packet = first;
    packet[4] = 9;
    bad(packet); // Hello with a non-boolean value.
    packet[10] = 1;
    packet[9] = 2;
    bad(packet); // Invalid ACK marker.
    packet[9] = 0;
    packet[12] = 1;
    bad(packet); // Hello cannot reserve a block.
    retro_unload_game();
}

void testLibretroNetpacketClockNegotiationUsesCurrentSerialData() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0xAF, 0xEA, 0x00, 0xA0,       // Clear the test gate.
        0x3E, 0x02, 0xE0, 1,          // Advertise the external role.
        0x3E, 0x80, 0xE0, 2,          // Arm without providing a clock.
        0xFA, 0x00, 0xA0, 0xA7, 0x28, 0xFA, // Wait for the test to allow negotiation.
        0x3E, 0x01, 0xE0, 1,          // Switch to the internal role.
        0x3E, 0x81, 0xE0, 2,
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 1, 0xA0,       // Record the peer's role byte.
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-clock-negotiation.gb", rom.data(),
                               rom.size(), nullptr};
    expect(retro_load_game(&game), "clock negotiation ROM loads");
    mockSerialRequests = 0;
    netpacketInterface->start(
        1, +[](int, const void *data, size_t size, uint16_t) {
            const auto *bytes = static_cast<const uint8_t *>(data);
            if (size == 13 && bytes[4] == 9)
                return; // Party block hello, not a clock request.
            expect(size == 13 && bytes[4] == 4 && bytes[9] == 1 && bytes[10] == 0x01,
                   "the first clock request sends the current internal role byte");
            ++mockSerialRequests;
            const std::array<uint8_t, 13> reply{
                'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, 1, 0x02};
            netpacketInterface->receive(reply.data(), reply.size(), 0);
        }, mockNetpacketPollReceive);
    retro_run();
    netpacketInterface->poll();
    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam && mockSerialRequests == 0,
           "the initial external role never publishes a clock request");
    saveRam[0] = 1;
    retro_run();
    expect(mockSerialRequests == 1 && saveRam[1] == 0x02,
           "switching to internal clock exchanges complementary role bytes");
    netpacketInterface->stop();
    retro_unload_game();
}

void testSerialCompatibility() {
    using namespace LOTUSGB;
    std::vector<uint8_t> rom(0x8000);
    const auto profile = [&](const char *title) {
        std::fill_n(rom.begin() + 0x134, 15, 0);
        std::memcpy(rom.data() + 0x134, title, std::strlen(title));
        return PokemonLink::identify(rom);
    };
    expect(profile("POKEMON RED").partyGeneration == 1 &&
           profile("POKEMON BLUE").partyGeneration == 1 &&
           profile("POKEMON YELLOW").partyGeneration == 1 &&
           profile("POKEMON_GLDAAUE").partyGeneration == 2 &&
           profile("POKEMON_SLVAAXE").partyGeneration == 2 &&
           profile("PM_CRYSTAL").partyGeneration == 2, "existing party gates");
    for (auto title : {"POKEMON GREEN", "POKEMON_GLDAAUJ", "POKEMON_SLVAAXJ"}) {
        const auto jp = profile(title);
        expect(jp.roleHandshake && !jp.partyGeneration && !jp.mobileInit,
               "handshake support does not enable additional predictors");
    }
    expect(!profile("POKEMON_GLDAAUX").roleHandshake, "unrecognised game code");
    profile("PM_CRYSTAL");
    std::memcpy(rom.data() + 0x13F, "BXTJ", 4);
    expect(PokemonLink::identify(rom).mobileInit, "mobile driver revision recognised");
    rom[0x14C] = 1;
    expect(!PokemonLink::identify(rom).mobileInit, "other revisions keep ordinary cable flow");
    const auto game = profile("POKEMON RED");
    using Serial::Kind;
    expect(PokemonLink::incomingByte(game, true, {Kind::Request, 1}, {Kind::Block, 1}) == 1,
           "block bytes bypass role arbitration");
}

enum class BlockCase { Duplicate, Disable, First, Last, Zero, Prefix, WrongPhase, Reset };

uint8_t *loadSerialStream() {
    // The guest streams SRAM to SB and records each completion separately.
    // Mutating its source after snapshot tests the real clone and audit paths.
    std::vector<uint8_t> rom(0x8000);
    std::memcpy(rom.data() + 0x134, "POKEMON RED", 11);
    rom[0x147] = 3;
    rom[0x149] = 2;
    const uint8_t program[] = {
        0x3E, 10, 0xEA, 0, 0, 0x21, 0, 0xA0, 0x11, 0, 0xA4,
        0x2A, 0xE0, 1, 0x3E, 0x81, 0xE0, 2, // SB = *HL++, start
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0x12, 0x13, 0x18, 0xED,   // *DE++ = SB
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"block.gb", rom.data(), rom.size(), nullptr};
    expect(retro_load_game(&game), "block probe loads");
    auto *source = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(source && retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) >= 0x800, "block probe SRAM");
    return source;
}

void testNetplayStates() {
    for (uint16_t local = 0; local < 2; ++local) {
        auto *ram = loadSerialStream();
        const uint16_t peer = local ? 0 : 1;
        std::vector<uint8_t> saved(retro_serialize_size()), output(saved.size());
        ram[0] = 0x31;
        expect(retro_serialize(saved.data(), saved.size()), "standalone checkpoint");
        ram[0] = 0x62;
        auto blocked = [&] {
            expect(retro_serialize_size() == saved.size() &&
                   !retro_serialize(output.data(), output.size()) &&
                   !retro_unserialize(saved.data(), saved.size()) && ram[0] == 0x62,
                   "Netplay rejects both snapshot operations without restoring SRAM");
        };
        netpacketInterface->start(local, captureNetpacketSend, mockNetpacketPollReceive);
        blocked();
        if (!local)
            expect(netpacketInterface->connected(peer), "host accepts peer");
        auto ack = partyHelloPacket(true);
        netpacketInterface->receive(ack.data(), ack.size(), peer);
        retro_reset();
        capturedNetpacketPackets.clear();
        retro_run();
        blocked();
        expect(capturedNetpacketPackets.size() == 1, "pre-transfer reset preserves session");
        auto reply = capturedNetpacketPackets.front();
        expect(reply[4] == 4 && reply[9] == 1 && reply[10] == 0x62, "first request after reset");
        reply[4] = 5;
        reply[10] = 0x47;
        netpacketInterface->receive(reply.data(), reply.size(), peer);
        retro_run();
        expect(ram[0x400] == 0x47, "guest receives first reply after reset");
        if (!local)
            netpacketInterface->disconnected(peer);
        else {
            reply[9] = 9; // Invalid future reply fails the joining player.
            netpacketInterface->receive(reply.data(), reply.size(), peer);
        }
        blocked();
        netpacketInterface->stop();
        expect(retro_serialize(output.data(), output.size()) &&
               retro_unserialize(saved.data(), saved.size()) && ram[0] == 0x31,
               "stop restores standalone save and load");
        retro_unload_game();
    }

    loadSerialStream();
    netpacketInterface->start(0, captureNetpacketSend, mockNetpacketPollReceive);
    expect(netpacketInterface->connected(1), "peer connects before unload");
    retro_run();
    retro_unload_game();
    loadSerialStream();
    checkFailedHostIsolation();
    std::vector<uint8_t> state(retro_serialize_size());
    expect(!retro_serialize(state.data(), state.size()), "unload does not imply frontend stop");
    netpacketInterface->stop();
    expect(retro_serialize(state.data(), state.size()), "delayed stop releases snapshot gate");
    retro_unload_game();
}

void checkSerialBlock(BlockCase scenario) {
    using namespace LOTUSGB::PartyBlock;
    auto *source = loadSerialStream();
    auto *received = source + 0x400;
    std::fill_n(received, 0x400, 0xEE);
    std::fill_n(source, 4, 0x60);
    auto *out = source + 4;
    for (const auto &segment : gen1Segments()) {
        out = std::fill_n(out, segment.canonicalPreamble, segment.preamble);
        out = std::fill_n(out, segment.payload, 0x33);
    }
    // Four sync bytes, seed, six markers and thirteen matching party bytes.
    constexpr uint8_t n = 4 + kGen1SeedSegment + 6 + 13;
    source[n] = 1;
    source[n + 1] = 2;
    source[n + 2] = 3;
    static std::vector<BlockPacket> blocks;
    blocks.clear();
    capturedNetpacketPackets.clear();
    logMessages.clear();
    netpacketInterface->start(0, +[](int flags, const void *data, size_t size, uint16_t peer) {
        if (auto block = decodeBlockPacket(data, size))
            blocks.push_back(*block);
        else
            captureNetpacketSend(flags, data, size, peer);
    }, mockNetpacketPollReceive);
    expect(netpacketInterface->connected(1), "block peer connects");
    auto inject = [](const auto &packet) {
        netpacketInterface->receive(packet.data(), packet.size(), 1);
    };
    auto logged = [](const char *text) {
        return std::any_of(logMessages.begin(), logMessages.end(),
            [text](const auto &line) { return line.find(text) != std::string::npos; });
    };
    auto hello = partyHelloPacket(true);
    inject(hello);
    capturedNetpacketPackets.clear();
    for (unsigned id = 1; id <= n; ++id) {
        retro_run();
        expect(capturedNetpacketPackets.size() == id, "one ordinary publication per ID");
        auto reply = capturedNetpacketPackets.back();
        expect(reply[4] == 4 && reply[9] == id && reply[10] == source[id - 1],
               "ordinary stream matches SRAM");
        if (id == 6) {
            for (int i = 0; i < 120 && !logged("stream ready and validated"); ++i)
                retro_run();
            expect(logged("stream ready and validated") && received[6] == 0xEE,
                   "clone validates without writing guest SRAM");
            if (scenario == BlockCase::Prefix)
                source[n - 2] ^= 1;
            if (scenario == BlockCase::First || scenario == BlockCase::Last)
                source[n + (scenario == BlockCase::First ? 0 : 2)] ^= 1;
        }
        const unsigned offer = 256u * reply[11] + reply[12];
        expect(offer == (id == n && scenario != BlockCase::Prefix ? 405u : 0u),
               "only a matching prefix offers its suffix");
        if (id == n && scenario == BlockCase::Disable) {
            hello[10] = 0;
            inject(hello);
        }
        reply[4] = 5;
        reply[11] = 0;
        reply[12] = id == n && scenario != BlockCase::Zero ? 3 : 0;
        inject(reply);
    }
    if (scenario == BlockCase::Zero || scenario == BlockCase::Prefix) {
        retro_run();
        expect(blocks.empty() && capturedNetpacketPackets.size() == n + 1 &&
               capturedNetpacketPackets.back()[9] == n + 1, "zero offer keeps ordinary IDs");
    } else {
        expect(blocks.size() == 1 && blocks[0].phaseId == 1 &&
               blocks[0].startSequence == n + 1 &&
               blocks[0].payload == std::vector<uint8_t>({1, 2, 3}), "send shorter agreed suffix");
        const bool wrong = scenario == BlockCase::WrongPhase;
        const auto packet = encodeBlockPacket({wrong ? 2u : 1u, n + 1, {1, 0x42, 0x43}});
        inject(packet);
        if (scenario == BlockCase::Duplicate)
            inject(packet);
        std::array<uint8_t, 13> next{'L','G','B','L',4,0,0,0,0,n + 4,0x44};
        inject(next);
        if (scenario == BlockCase::Reset) {
            received[0] = 0xEE;
            retro_reset();
            inject(packet);
            inject(next);
        }
        retro_run();
        if (scenario == BlockCase::Reset) {
            expect(logged("Reset interrupted serial exchange") &&
                   received[0] == 0xEE && received[n] == 0xEE &&
                   capturedNetpacketPackets.size() == n && blocks.size() == 1,
                   "reset retires queued block and ignores late traffic");
            checkFailedHostIsolation();
        } else if (wrong || scenario == BlockCase::First || scenario == BlockCase::Last) {
            const bool last = scenario == BlockCase::Last;
            expect(logged(wrong ? "Unexpected serial block" : "outgoing byte differs"),
                   "bad phase or audit terminates");
            inject(packet);
            retro_run();
            expect(received[n] == (last ? 1 : 0xEE) && received[n + 1] == (last ? 0x42 : 0xEE) &&
                   received[n + 2] == 0xEE && capturedNetpacketPackets.size() == n,
                   "failure stops at mismatched byte and ignores late data");
        } else {
            inject(packet); // The whole previous phase has retired.
            expect(!logged("Unexpected serial block") && received[n] == 1 && received[n + 1] == 0x42 && received[n + 2] == 0x43 &&
                   received[n + 3] == 0x44 && capturedNetpacketPackets.size() >= n + 1 &&
                   capturedNetpacketPackets[n][9] == n + 4, "raw block then queued ordinary request");
        }
    }
    netpacketInterface->stop();
    retro_unload_game();
}

void testSerialBlocks() {
    for (auto scenario : {BlockCase::Zero, BlockCase::Prefix, BlockCase::First, BlockCase::Last,
                          BlockCase::WrongPhase, BlockCase::Disable, BlockCase::Duplicate})
        checkSerialBlock(scenario);
}

void testSerialRoles() {
    // Run one transfer, then let the guest report the delivered SB and IF.
    struct Case {
        const char *title;
        uint16_t player;
        uint8_t outgoing, incoming, expected;
        bool external = false;
        bool peerReply = false;
        bool switchRole = false;
    };
    const Case cases[] = {
        {"", 0, 0xA5, 0x3C, 0x3C}, {"", 1, 0xA5, 0x3C, 0x3C},
        {"", 0, 1, 1, 1}, {"POKEMON RED", 0, 1, 1, 2},
        {"POKEMON GREEN", 1, 1, 1, 1}, {"POKEMON_GLDAAUJ", 0, 1, 1, 2},
        {"POKEMON_SLVAAXJ", 0, 1, 1, 2, false, false, true},
        {"POKEMON RED", 0, 0, 1, 1}, {"POKEMON RED", 0, 1, 0, 0},
        {"POKEMON RED", 0, 0, 0, 0}, {"POKEMON RED", 0, 1, 1, 1, true},
        {"POKEMON RED", 0, 1, 1, 1, false, true}
    };
    for (const auto &c : cases) {
        std::vector<uint8_t> rom(0x8000);
        std::memcpy(rom.data() + 0x134, c.title, std::strlen(c.title));
        rom[0x143] = 0x80;
        rom[0x147] = 3;
        rom[0x149] = 2;
        rom[0x100] = 0xC3;
        rom[0x101] = 0x50;
        rom[0x102] = 1;
        std::vector<uint8_t> program{
            0x3E, 0x0A, 0xEA, 0, 0, 0xAF, 0xE0, 0x0F,
            0x3E, 0xB4, 0xE0, 1, 0x3E, 0x80, 0xE0, 2,
            0xAF, 0xE0, 2, 0x3E, c.outgoing, 0xE0, 1,
            0x3E, static_cast<uint8_t>(c.external ? 0x80 : 0x81), 0xE0, 2
        };
        if (c.switchRole)
            program.insert(program.end(), {
                0x06, 0x40, 0x05, 0x20, 0xFD, // Wait past first clock edge.
                0xAF, 0xE0, 2, 0x3E, 0x55, 0xE0, 1, 0x3E, 0x80, 0xE0, 2,
                0xEA, 2, 0xA0 // Mark external restart.
            });
        program.insert(program.end(), {
            0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
            0xF0, 1, 0xEA, 0, 0xA0, 0xF0, 0x0F, 0xEA, 1, 0xA0, 0x18, 0xFE
        });
        std::copy(program.begin(), program.end(), rom.begin() + 0x150);
        const retro_game_info game{"roles.gb", rom.data(), rom.size(), nullptr};
        expect(retro_load_game(&game), "role probe loads");
        auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        expect(ram != nullptr, "role probe SRAM available");
        std::fill_n(ram, 3, 0);
        netpacketInterface->start(c.player, captureNetpacketSend, mockNetpacketPollReceive);
        if (!c.player)
            expect(netpacketInterface->connected(1), "host accepts test peer");
        capturedNetpacketPackets.clear();
        retro_run();
        netpacketInterface->poll();
        expect(capturedNetpacketPackets.size() == (c.external ? 0u : 1u) && !ram[1],
               "external without peer clock waits, internal publishes once");
        if (c.switchRole)
            expect(ram[2] == 0x80, "guest changed SB and restarted as external");
        const std::array<uint8_t, 13> peer{
            'L', 'G', 'B', 'L', static_cast<uint8_t>(c.peerReply ? 5 : 4),
            0, 0, 0, 0, 1, c.incoming};
        netpacketInterface->receive(peer.data(), peer.size(), 1 - c.player);
        retro_run();
        expect(ram[0] == c.expected && (ram[1] & 8), "role result and serial IRQ");
        expect(capturedNetpacketPackets.size() == 1, "one publication per exchange");
        const auto &sent = capturedNetpacketPackets.front();
        expect(sent[4] == (c.external ? 5 : 4) && sent[9] == 1 &&
               sent[10] == c.outgoing && !sent[11] && !sent[12],
               "original role and outgoing value are preserved");
        netpacketInterface->stop();
        retro_unload_game();
    }
}

void testLibretroNetpacketQueuesPeerByteBeforeLocalStart() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0xA5, 0xE0, 1,          // Load the local byte.
        0x3E, 0x80, 0xE0, 2,          // Arm the external-clock transfer later.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,       // Store the queued peer byte.
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-prequeued-peer-byte.gb", rom.data(),
                               rom.size(), nullptr};
    netpacketTraceOption = "off";
    expect(retro_load_game(&game), "prequeued-byte diagnostic ROM loads");
    mockSerialRequests = 0;
    netpacketInterface->start(1, mockNetpacketSendWithoutReply,
                              mockNetpacketPollReceive);

    const std::array<uint8_t, 13> earlyPeerByte{
        'L', 'G', 'B', 'L', 4, 0, 0, 0, 0, 1, 0x3C};
    netpacketInterface->receive(earlyPeerByte.data(), earlyPeerByte.size(), 0);
    retro_run();
    netpacketInterface->poll();
    retro_run();

    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam && saveRam[0] == 0x3C && mockSerialRequests == 1,
           "a peer byte arriving before SC start is queued and paired when the external port arms");
    netpacketInterface->stop();
    retro_unload_game();
}

void testLibretroNetpacketExternalArmDoesNotSampleSentinel() {
    // Gen 2 serial flow: the completion ISR re-arms external clock with
    // the 0xFE no-data sentinel in SB, and the main loop queues the
    // real next byte into SB while the port stays armed. A peer clock
    // request that is already queued at arm time must not pair inside
    // the SC write: that samples the sentinel instead of the byte the
    // main loop is about to queue (and, during party-block audit,
    // fails the outgoing-byte check and kills the session). Pairing
    // is paced like a real internal-clock peer instead.
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0xFE, 0xE0, 1,          // ISR sentinel in SB.
        0x3E, 0x80, 0xE0, 2,          // Arm external clock.
        0x06, 0xC8, 0x05, 0x20, 0xFD, // Main loop takes a while.
        0x3E, 0x75, 0xE0, 1,          // Queue the real byte in SB.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,       // Store the received byte.
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-external-arm-sentinel.gb",
                               rom.data(), rom.size(), nullptr};
    expect(retro_load_game(&game), "external-arm sentinel ROM loads");
    capturedNetpacketPackets.clear();
    netpacketInterface->start(1, captureNetpacketSend,
                              mockNetpacketPollReceive);
    const std::array<uint8_t, 13> earlyPeerByte{
        'L', 'G', 'B', 'L', 4, 0, 0, 0, 0, 1, 0x76};
    netpacketInterface->receive(earlyPeerByte.data(), earlyPeerByte.size(), 0);
    for (int frame = 0; frame < 4; ++frame) {
        retro_run();
        netpacketInterface->poll();
    }
    const auto reply = std::find_if(
        capturedNetpacketPackets.begin(), capturedNetpacketPackets.end(),
        [](const std::array<uint8_t, 13> &packet) { return packet[4] == 5; });
    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(std::count_if(capturedNetpacketPackets.begin(), capturedNetpacketPackets.end(),
                         [](const auto &packet) { return packet[4] == 5; }) == 1,
           "the early request gets exactly one reply across repeated polls");
    expect(reply != capturedNetpacketPackets.end() && (*reply)[10] == 0x75 &&
               saveRam && saveRam[0] == 0x76,
           "a queued peer request pairs with the byte queued after the external arm, not the 0xFE sentinel");
    netpacketInterface->stop();
    retro_unload_game();
}

// Refreshing callbacks with the same ID must not revive a failed host.
void checkFailedHostIsolation() {
    capturedNetpacketPackets.clear();
    netpacketInterface->start(0, captureNetpacketSend, mockNetpacketPollReceive);
    const size_t before = logMessages.size();
    auto packet = partyHelloPacket(false);
    netpacketInterface->receive(packet.data(), packet.size(), 1);
    packet[4] = 4; // Late clock request.
    packet[9] = 1;
    netpacketInterface->receive(packet.data(), packet.size(), 1);
    packet[4] = 5; // Late reply.
    netpacketInterface->receive(packet.data(), packet.size(), 1);
    const auto block = LOTUSGB::PartyBlock::encodeBlockPacket({1, 2, {0x34}});
    netpacketInterface->receive(block.data(), block.size(), 1);
    netpacketInterface->poll();
    netpacketInterface->disconnected(1);
    expect(capturedNetpacketPackets.empty() && logMessages.size() == before,
           "failed host ignores late traffic and repeated disconnect without ACK or processing");
    expect(!netpacketInterface->connected(2), "failed host rejects a replacement peer");
}

void testLibretroNetpacketStopAndFatalIsolation() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0xAF, 0xE0, 0x0F,             // Clear IF.
        0x3E, 0x55, 0xE0, 1,
        0x3E, 0x81, 0xE0, 2,          // Internal, normal speed.
        0x06, 0x40, 0x05, 0x20, 0xFD, // After first edge, before eight edges.
        0xF0, 2, 0xEA, 0, 0xA0,
        0xF0, 0x0F, 0xEA, 1, 0xA0,
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 2, 0xA0,
        0xF0, 0x0F, 0xEA, 3, 0xA0,
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-end.gb", rom.data(), rom.size(), nullptr};
    enum class End { PollFailure, FutureReply, Stop };
    for (auto reason : {End::PollFailure, End::FutureReply, End::Stop}) {
        const bool stop = reason == End::Stop;
        expect(retro_load_game(&game), "session end ROM loads");
        auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        expect(ram != nullptr, "session end SRAM is available");
        std::fill_n(ram, 4, 0);
        capturedNetpacketPackets.clear();
        netpacketInterface->start(0, captureNetpacketSend, stop
            ? +[] { netpacketInterface->stop(); } : mockNetpacketPollReceive);
        expect(netpacketInterface->connected(1), "fresh session accepts a peer");
        retro_run();
        expect(capturedNetpacketPackets.size() == 2 &&
               capturedNetpacketPackets[1][4] == 4 && capturedNetpacketPackets[1][9] == 1,
               "fresh session publishes only hello and first request");
        expect((ram[0] & 0x80) && !(ram[1] & 8), "no immediate FF or IRQ on first edge");
        if (stop) {
            expect(ram[2] == 0xFF && (ram[3] & 8),
                   "after stop the internal clock naturally shifts in idle bits");
            netpacketInterface->poll();
            expect(capturedNetpacketPackets.size() == 2, "stop retires callbacks");
        } else {
            if (reason == End::FutureReply) {
                auto reply = capturedNetpacketPackets[1];
                reply[4] = 5;
                reply[9] = 2;
                netpacketInterface->receive(reply.data(), reply.size(), 1);
            } else {
                // Trigger the frontend poll exception path with a live Pending.
                netpacketInterface->start(0, captureNetpacketSend,
                    [] { throw std::runtime_error("synthetic poll failure"); });
                netpacketInterface->poll();
                expect(!logMessages.empty() && logMessages.back().find("Failed to poll") != std::string::npos,
                       "frontend poll failure ends communication");
            }
            checkFailedHostIsolation();
            retro_run();
            expect(!ram[2] && !ram[3] && capturedNetpacketPackets.empty(),
                   "fatal failure neither completes the pending byte nor resumes communication");
            netpacketInterface->stop();
        }
        retro_unload_game();
    }
}

void testLibretroNetpacketDisconnectKeepsFrontendResponsive() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0xA5, 0xE0, 1,          // Load SB.
        0x3E, 0x81, 0xE0, 2,          // Start internal-clock transfer.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-disconnect.gb", rom.data(),
                               rom.size(), nullptr};
    expect(retro_load_game(&game), "disconnect test serial ROM loads");
    logMessages.clear();
    logLevels.clear();
    mockSerialRequests = 0;
    mockDisconnectPolls = 0;
    netpacketInterface->start(0, mockNetpacketSendWithoutReply,
                              mockNetpacketDisconnectDuringPoll);
    expect(std::any_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find(
                   "RetroArch serial Netpacket started as host; protocol=" LOTUSGB_NETPACKET_PROTOCOL_VERSION) !=
                   std::string::npos;
           }),
           "Netpacket startup log identifies the host protocol version");
    expect(netpacketInterface->connected(1),
           "disconnect test host accepts its peer");

    const unsigned videoBefore = videoRefreshCount;
    const unsigned audioBefore = audioBatchCallCount;
    retro_run();
    const bool loggedDisconnect = std::any_of(
        logMessages.begin(), logMessages.end(), [](const std::string &message) {
            return message.find("peer disconnected") != std::string::npos;
        });
    expect(mockSerialRequests == 1 && mockDisconnectPolls == 1 && loggedDisconnect,
           "peer disconnect is recorded while the guest transfer keeps running");
    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam && saveRam[0] == 0xFF &&
               videoRefreshCount > videoBefore && audioBatchCallCount > audioBefore,
           "a disconnected internal transfer completes with open-line bits without freezing A/V");
    std::vector<uint8_t> state(retro_serialize_size());
    expect(!state.empty() && !retro_serialize(state.data(), state.size()),
           "snapshots remain disabled until Netplay stops");
    expect(!netpacketInterface->connected(2),
           "host rejects a new peer after a disconnect instead of reusing a failed serial session");
    expect(std::any_of(logMessages.begin(), logMessages.end(), [](const std::string &message) {
               return message.find("Rejected Netpacket peer reconnect") !=
                      std::string::npos;
           }),
           "reconnect rejection explains that the content and multiplayer session must restart");

    checkFailedHostIsolation();
    netpacketInterface->stop();
    retro_unload_game();
}


void checkNormalToFastRestart() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x143] = 0xC0;
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0x81, 0xE0, 2,          // Normal internal clock.
        0xFA, 0, 0xA0, 0xA7, 0x28, 0xFA, // Wait for request 1.
        0xAF, 0xE0, 2,                // Clear SC.
        0x3E, 1, 0xEA, 1, 0xA0,       // Signal pause.
        0xFA, 2, 0xA0, 0xA7, 0x28, 0xFA, // Wait for poll.
        0x3E, 0x83, 0xE0, 2,          // Restart fast.
        0xF0, 2, 0xEA, 3, 0xA0,       // Expose SC while waiting.
        0xCB, 0x7F, 0x20, 0xF7,
        0xF0, 1, 0xEA, 4, 0xA0,
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"normal-fast.gb", rom.data(), rom.size(), nullptr};
    expect(retro_load_game(&game), "normal-to-fast ROM loads");
    auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(ram != nullptr, "normal-to-fast SRAM available");
    std::fill_n(ram, 5, 0);
    logMessages.clear();
    logLevels.clear();
    mockSerialRequests = 0;
    netpacketInterface->start(1, mockNetpacketSendWithoutReply, mockNetpacketPollReceive);
    retro_run();
    expect(mockSerialRequests == 1, "normal request published before pause");
    ram[0] = 1;
    retro_run();
    expect(ram[1] == 1, "SC cleared before poll");
    netpacketInterface->poll();
    ram[2] = 1;
    retro_run();
    expect((ram[3] & 0x83) == 0x83, "fast internal restart observed");
    for (unsigned frame = 0; frame < 65; ++frame) {
        retro_run();
        netpacketInterface->poll();
    }
    auto logged = [](const char *needle) {
        return std::any_of(logMessages.begin(), logMessages.end(),
            [needle](const std::string &s) { return s.find(needle) != std::string::npos; });
    };
    const bool idle = logged("idle-line bits");
    const bool waiting = (ram[3] & 0x80) != 0;
    const unsigned requests = mockSerialRequests;
    expect(logged("Timed out waiting for a peer serial byte"), "restart reached timeout");
    const std::array<uint8_t, 13> reply{
        'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, 1, 0x3C};
    netpacketInterface->receive(reply.data(), reply.size(), 0);
    retro_run();
    std::cout << "Normal to fast: requests=" << requests << " idle=" << idle
              << " waiting=" << waiting << " after late reply=" << unsigned(ram[4]) << '\n';
    expect(requests == 1 && !idle && waiting && !(ram[3] & 0x80) && ram[4] == 0x3C,
           "original normal request survives fast restart and accepts late reply");
    netpacketInterface->stop();
    retro_unload_game();
}

void runNetpacketTimeoutCase(bool cgb, uint8_t sc,
                             const char *label) {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    if (cgb)
        rom[0x143] = 0xC0; // CGB-only cartridge: native CGB mode.
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0xEE, 0xEA, 0, 0xA0,    // Marker until a byte lands.
        0x3E, 0xA5, 0xE0, 1,          // Load SB.
        // sc==0: cancel fast, restart normal (stale fast must not idle).
        0x3E, static_cast<uint8_t>(sc ? sc : 0x83), 0xE0, 2,
        0x3E, 0x00, 0xE0, 2,
        0x3E, static_cast<uint8_t>(sc ? 0xA5 : 0x5A), 0xE0, 1,
        0x3E, static_cast<uint8_t>(sc ? sc : 0x81), 0xE0, 2,
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-timeout.gb", rom.data(),
                               rom.size(), nullptr};
    expect(retro_load_game(&game), label);
    logMessages.clear();
    logLevels.clear();
    mockSerialRequests = 0;
    netpacketInterface->start(1, mockNetpacketSendWithoutReply,
                              mockNetpacketPollReceive);
    const unsigned videoBefore = videoRefreshCount;
    const unsigned audioBefore = audioBatchCallCount;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(10);
    bool loggedTimeout = false;
    while (std::chrono::steady_clock::now() < deadline) {
        retro_run();
        netpacketInterface->poll();
        loggedTimeout = std::any_of(
            logMessages.begin(), logMessages.end(), [](const std::string &message) {
                return message.find("Timed out waiting for a peer serial byte") !=
                       std::string::npos;
            });
        if (loggedTimeout)
            break;
    }
    expect(mockSerialRequests == 1 && loggedTimeout, label);
    expect(videoRefreshCount > videoBefore && audioBatchCallCount > audioBefore,
           "frames and audio keep being published during an unanswered serial byte");
    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    const bool loggedIdle = std::any_of(
        logMessages.begin(), logMessages.end(), [](const std::string &message) {
            return message.find("idle-line bits") != std::string::npos;
        });
    expect(saveRam && saveRam[0] == 0xEE && !loggedIdle, label);
    const std::array<uint8_t, 13> latePeerByte{
        'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, 1, 0x3C};
    netpacketInterface->receive(latePeerByte.data(), latePeerByte.size(), 0);
    retro_run();
    expect(saveRam && saveRam[0] == 0x3C, label);
    std::vector<uint8_t> state(retro_serialize_size());
    expect(!state.empty() && !retro_serialize(state.data(), state.size()),
           "snapshots remain disabled until Netplay stops");
    netpacketInterface->stop();
    retro_unload_game();
}

void testMobileInitialization() {
    // Synthetic command data only. The guest sets up the two transmit
    // descriptors, samples SB and IF per byte, then starts a fast cable byte.
    std::vector<uint8_t> rom(0x200000);
    std::memcpy(rom.data() + 0x134, "PM_CRYSTAL", 10);
    std::memcpy(rom.data() + 0x13F, "BXTJ", 4);
    rom[0x143] = 0xC0;
    rom[0x147] = 0x10;
    rom[0x148] = 6;
    rom[0x149] = 2;
    rom[0x100] = 0xC3;
    rom[0x101] = 0x50;
    rom[0x102] = 1;
    size_t pc = 0x150;
    auto emit = [&](std::initializer_list<uint8_t> code) {
        for (auto op : code)
            rom[pc++] = op;
    };
    auto setDriver = [&](uint8_t offset, uint8_t value) {
        emit({0x3E, value, 0xEA, offset, 0xC8});
    };
    emit({0x3E, 0x0A, 0xEA, 0, 0});
    setDriver(0x6A, 1);
    setDriver(0, 1);
    setDriver(0x22, 2);
    setDriver(2, 0);
    setDriver(4, 0x60);
    setDriver(0x1B, 0);
    setDriver(0x1D, 0x60);
    for (uint8_t i = 0; i <= 19; ++i) {
        // Last transfer reuses the wake byte and descriptor after driver exit.
        const uint8_t pos = i == 19 ? 0 : i;
        const auto value = static_cast<uint8_t>(0x41 + pos);
        rom[0x112000u + pos] = value;
        if (i == 19)
            setDriver(0, 0);
        setDriver(7, pos ? 5 : 1);
        setDriver(0x1C, pos ? 1 : 0);
        setDriver(0x1A, pos ? 18 : 1);
        setDriver(1, pos ? static_cast<uint8_t>(19 - pos) : 1);
        setDriver(3, static_cast<uint8_t>(pos + 1));
        emit({0xAF, 0xE0, 0x0F, 0x3E, value, 0xE0, 1, 0x3E, 0x83, 0xE0, 2,
              0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
              0xF0, 1, 0xEA, i, 0xA0,
              0xF0, 0x0F, 0xEA, static_cast<uint8_t>(20 + i), 0xA0});
    }
    emit({0x18, 0xFE});
    const retro_game_info game{"synthetic-mobile.gbc", rom.data(), rom.size(), nullptr};
    enum class Case { Complete, EarlyRequest, Mismatch, OtherRegion };
    for (auto scenario : {Case::Complete, Case::EarlyRequest, Case::Mismatch, Case::OtherRegion}) {
        rom[0x142] = scenario == Case::OtherRegion ? 'E' : 'J';
        rom[0x112009] = scenario == Case::Mismatch ? 0xA5 : 0x4A;
        expect(retro_load_game(&game), "synthetic mobile fixture loads");
        auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        expect(ram != nullptr, "mobile fixture SRAM");
        std::fill_n(ram, 40, 0);
        capturedNetpacketPackets.clear();
        netpacketInterface->start(1, captureNetpacketSend, mockNetpacketPollReceive);
        const bool early = scenario == Case::EarlyRequest;
        if (early) {
            const std::array<uint8_t, 13> request{
                'L', 'G', 'B', 'L', 4, 0, 0, 0, 0, 1, 0x39};
            netpacketInterface->receive(request.data(), request.size(), 0);
        }
        retro_run();
        const unsigned local = scenario == Case::OtherRegion ? 0 :
                               scenario == Case::Mismatch ? 9 : 19;
        for (unsigned i = 0; i < local; ++i)
            expect(ram[i] == 0xFF && (ram[20 + i] & 8), "local byte completes with idle bits and IRQ");
        expect(capturedNetpacketPackets.size() == 2 &&
               isPartyHello(capturedNetpacketPackets.front(), false) &&
               capturedNetpacketPackets.back()[4] == 4 && capturedNetpacketPackets.back()[9] == 1 &&
               capturedNetpacketPackets.back()[10] == (scenario == Case::Mismatch ? 0x4A : 0x41),
               "only the first cable byte publishes request 1");
        if (!early) {
            expect(!ram[local] && !ram[20 + local], "first cable byte waits for peer");
            const std::array<uint8_t, 13> reply{
                'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, 1, 0x39};
            netpacketInterface->receive(reply.data(), reply.size(), 0);
            retro_run();
        }
        expect(ram[local] == 0x39 && (ram[20 + local] & 8), "first cable byte consumes peer byte 1");
        netpacketInterface->stop();
        retro_unload_game();
    }
}

void testLibretroNetpacketTimeoutKeepsFramesRunningAndAcceptsLateReply() {
    runNetpacketTimeoutCase(false, 0x81,
                            "DMG normal-clock transfer does not idle-complete");
    runNetpacketTimeoutCase(true, 0x81,
                            "CGB normal-clock transfer does not idle-complete");
    runNetpacketTimeoutCase(true, 0x83,
                            "ordinary CGB fast clock keeps its first request");
    runNetpacketTimeoutCase(true, 0x00,
                            "cancel fast restart normal does not idle-complete");
}

void testLibretroNetpacketRearmKeepsPairedStreamRequest() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    rom[0x143] = 0xC0;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0x83, 0xE0, 2,          // First fast transfer.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0x3E, 0x55, 0xE0, 1,
        0x3E, 0x83, 0xE0, 2,          // Publish request #2.
        0x06, 0x10, 0x05, 0x20, 0xFD, // Wait past the first divider edge.
        0xAF, 0xE0, 2,                // Clear SC and retry the same byte.
        0x3E, 0x83, 0xE0, 2,
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-rearm.gb", rom.data(), rom.size(), nullptr};
    expect(retro_load_game(&game), "re-arm test ROM loads");
    mockSerialRequests = 0;
    netpacketInterface->start(1, mockNetpacketSendWithoutReply, mockNetpacketPollReceive);
    retro_run();
    for (uint8_t seq = 1; seq <= 2; ++seq) {
        const std::array<uint8_t, 13> reply{
            'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, seq, 0x3C};
        netpacketInterface->receive(reply.data(), reply.size(), 0);
        retro_run();
    }
    auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(mockSerialRequests == 2 && ram && ram[0] == 0x3C,
           "mid-exchange SC re-arm preserves request #2 and accepts its delayed reply");
    netpacketInterface->stop();
    retro_unload_game();
}

enum class ReplyTiming { AfterRestart, AfterPollAndRestart, WhileStopped, WithNextRequest };

// Extend the adjacent SC retry above with a guest-controlled pause. The host
// releases the SRAM gate only after the desired packets have been injected.
bool checkPausedSerialRequest(ReplyTiming timing, uint8_t restartSC = 0x83,
                              uint8_t restartSB = 0x55, uint8_t third = 0x63) {
    std::vector<uint8_t> rom(0x8000);
    rom[0x143] = 0xC0;
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0x83, 0xE0, 2,          // First exchange establishes the stream.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0x3E, 0x55, 0xE0, 1,
        0x3E, 0x83, 0xE0, 2,          // Publish request #2.
        0x06, 0x10, 0x05, 0x20, 0xFD,
        0xAF, 0xE0, 2, 0xE0, 0x0F,    // Clear SC and IF.
        0x3E, 1, 0xEA, 0, 0xA0,       // Tell the host SC is clear.
        0xFA, 1, 0xA0, 0xA7, 0x28, 0xFA, // Wait for host release.
        0xF0, 0x0F, 0xEA, 2, 0xA0,    // Record IF before restarting.
        0x3E, restartSB, 0xE0, 1,
        0x3E, restartSC, 0xE0, 2,
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 3, 0xA0,       // Result #2.
        0x3E, 0x77, 0xE0, 1,
        0x3E, 0x80, 0xE0, 2,          // External for request #3.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 4, 0xA0,       // Result #3.
        0x18, 0xFE,
    };
    rom[0x100] = 0xC3; // JP $0150, past the cartridge header.
    rom[0x101] = 0x50;
    rom[0x102] = 0x01;
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x150);
    const retro_game_info game{"netpacket-pause.gb", rom.data(), rom.size(), nullptr};
    expect(retro_load_game(&game), "paused serial ROM loads");
    auto *ram = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(ram != nullptr, "paused serial SRAM is available");
    std::fill_n(ram, 5, 0);
    capturedNetpacketPackets.clear();
    netpacketInterface->start(1, captureNetpacketSend, mockNetpacketPollReceive);
    auto receive = [](uint8_t type, uint8_t id, uint8_t value) {
        const std::array<uint8_t, 13> packet{
            'L', 'G', 'B', 'L', type, 0, 0, 0, 0, id, value};
        netpacketInterface->receive(packet.data(), packet.size(), 0);
    };
    retro_run();
    receive(5, 1, 0x3C);
    retro_run();
    expect(ram[0] == 1, "guest reached the SC pause after request #2");
    const bool early = timing == ReplyTiming::WithNextRequest;
    const bool stopped = timing == ReplyTiming::WhileStopped || early;
    if (stopped)
        receive(5, 2, 0x42);
    if (early)
        receive(4, 3, third);
    if (timing == ReplyTiming::AfterPollAndRestart)
        netpacketInterface->poll();
    retro_run();
    ram[1] = 1;
    retro_run();
    if (!stopped)
        receive(5, 2, 0x42);

    // External delivery can occur at the frame boundary, before the guest
    // has stored SB. Zero marks an unwritten result in this fixture.
    auto waitForResult = [&](unsigned slot) {
        constexpr unsigned frameLimit = 8;
        for (unsigned frame = 0; ram[slot] == 0 && frame < frameLimit; ++frame)
            retro_run();
    };
    if (!early) {
        waitForResult(3);
        if (ram[3] == 0x42)
            receive(4, 3, third);
    }
    if (early || ram[3] == 0x42)
        waitForResult(4);
    std::vector<std::array<uint8_t, 13>> serial;
    for (const auto &packet : capturedNetpacketPackets)
        if (packet[4] == 4 || packet[4] == 5)
            serial.push_back(packet);
    const bool ok = !(ram[2] & 8) && ram[3] == 0x42 && ram[4] == third &&
        serial.size() == 3 && serial[0][4] == 4 && serial[0][9] == 1 &&
        serial[1][4] == 4 && serial[1][9] == 2 && serial[1][10] == 0x55 &&
        serial[2][4] == 5 && serial[2][9] == 3 && serial[2][10] == 0x77;
    if (!ok) {
        std::cerr << "Paused serial: poll=" << (timing == ReplyTiming::AfterPollAndRestart)
                  << " stopped=" << stopped << " early=" << early << " SC=" << unsigned(restartSC)
                  << " SB=" << unsigned(restartSB) << " received=" << unsigned(ram[3])
                  << ',' << unsigned(ram[4]) << " sent type/id:";
        for (const auto &packet : serial)
            std::cerr << ' ' << unsigned(packet[4]) << '/' << unsigned(packet[9]);
        std::cerr << '\n';
    }
    netpacketInterface->stop();
    retro_unload_game();
    return ok;
}

bool checkPausedSerialRequests() {
    bool ok = checkPausedSerialRequest(ReplyTiming::AfterRestart);
    ok &= checkPausedSerialRequest(ReplyTiming::AfterPollAndRestart);
    ok &= checkPausedSerialRequest(ReplyTiming::WhileStopped);
    ok &= checkPausedSerialRequest(ReplyTiming::WhileStopped, 0x83, 0x66);
    ok &= checkPausedSerialRequest(ReplyTiming::WhileStopped, 0x80);
    ok &= checkPausedSerialRequest(ReplyTiming::WithNextRequest);
    ok &= checkPausedSerialRequest(ReplyTiming::WithNextRequest, 0x83, 0x55, 0x42);
    return ok;
}

void testLibretroNetpacketIgnoresStaleReply() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    rom[0x143] = 0xC0;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0xEE, 0xEA, 1, 0xA0,    // Marker for the second byte.
        0x3E, 0xA5, 0xE0, 1,          // Load SB.
        0x3E, 0x83, 0xE0, 2,          // First fast-clock request.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,       // Store first received byte.
        0x3E, 0x5A, 0xE0, 1,          // Load SB again.
        0x3E, 0x81, 0xE0, 2,          // Second, normal-clock transfer.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 1, 0xA0,       // Store second received byte.
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-stale-reply.gb", rom.data(),
                               rom.size(), nullptr};
    expect(retro_load_game(&game), "stale-reply test serial ROM loads");
    logMessages.clear();
    logLevels.clear();
    mockSerialRequests = 0;
    netpacketInterface->start(1, mockNetpacketSendWithoutReply,
                              mockNetpacketPollReceive);
    retro_run();
    const std::array<uint8_t, 13> firstReply{
        'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, 1, 0x42};
    netpacketInterface->receive(firstReply.data(), firstReply.size(), 0);
    retro_run();
    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(mockSerialRequests == 2 && saveRam && saveRam[0] == 0x42,
           "ordinary fast request completes before normal request starts");
    // A completed ID cannot answer the next request.
    const std::array<uint8_t, 13> staleReply{
        'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, 1, 0x3C};
    netpacketInterface->receive(staleReply.data(), staleReply.size(), 0);
    retro_run();
    expect(saveRam && saveRam[1] == 0xEE,
           "stale reply to a completed request does not complete the next transfer");
    const std::array<uint8_t, 13> realReply{
        'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, 2, 0x5A};
    netpacketInterface->receive(realReply.data(), realReply.size(), 0);
    retro_run();
    expect(saveRam && saveRam[1] == 0x5A,
           "reply correlated with the current request completes it");
    netpacketInterface->stop();
    retro_unload_game();
}

void testLibretroNetpacketMidExchangeStallIsNotIdleCompleted() {
    std::vector<uint8_t> rom(0x8000);
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t program[] = {
        0x3E, 0x0A, 0xEA, 0, 0,       // Enable SRAM.
        0x3E, 0xEE, 0xEA, 1, 0xA0,    // Marker for the second byte.
        0x3E, 0xA5, 0xE0, 1,          // Load SB.
        0x3E, 0x81, 0xE0, 2,          // First internal-clock transfer.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 0, 0xA0,       // Store first received byte.
        0x3E, 0x5A, 0xE0, 1,          // Load SB again.
        0x3E, 0x81, 0xE0, 2,          // Second internal-clock transfer.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA,
        0xF0, 1, 0xEA, 1, 0xA0,       // Store second received byte.
        0x18, 0xFE,
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x100);
    const retro_game_info game{"netpacket-mid-exchange-stall.gb", rom.data(),
                               rom.size(), nullptr};
    expect(retro_load_game(&game), "mid-exchange stall test serial ROM loads");
    logMessages.clear();
    logLevels.clear();
    mockSerialRequests = 0;
    mockSerialReplyBudget = 1; // Only the first transfer gets a peer byte.
    netpacketInterface->start(1, mockNetpacketSendWithReplyBudget,
                              mockNetpacketPollReceive);
    for (int frame = 0; frame < 700; ++frame) {
        retro_run();
        netpacketInterface->poll();
    }
    auto *saveRam = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(std::count_if(logMessages.begin(), logMessages.end(), [](const auto &message) {
               return message.find("Timed out waiting for a peer serial byte") != std::string::npos;
           }) == 1, "a paired request warns only once across multiple timeout intervals");
    expect(mockSerialRequests == 2 && saveRam && saveRam[0] == 0x3C &&
               saveRam[1] == 0xEE,
           "a stall after pairing has begun is not idle-completed with fabricated data");
    const std::array<uint8_t, 13> latePeerByte{
        'L', 'G', 'B', 'L', 5, 0, 0, 0, 0, 2, 0x5A};
    netpacketInterface->receive(latePeerByte.data(), latePeerByte.size(), 0);
    retro_run();
    expect(saveRam && saveRam[1] == 0x5A,
           "a late peer byte still resumes a mid-exchange transfer");
    netpacketInterface->stop();
    retro_unload_game();
}

enum class NetpacketSerialMode { Dmg, CgbNormal, CgbFast };

constexpr auto kNetpacketTestIdleBudget = std::chrono::seconds(10);
constexpr auto kNetpacketTestEndpointBudget = std::chrono::minutes(3);
constexpr auto kNetpacketTestRelayBudget = kNetpacketTestEndpointBudget +
                                          kNetpacketTestIdleBudget;

[[noreturn]] void runNetpacketPairEndpoint(
    unsigned player, bool providesClock, test_platform::Socket socket, unsigned transferCount,
    std::chrono::milliseconds frontendFramePace, NetpacketSerialMode mode,
    bool simultaneousInternal = false) {
    processNetpacketSocket = socket;
    processNetpacketPeerId = player == 0 ? 1 : 0;
    retro_deinit();
    retro_init();

    std::vector<uint8_t> rom(0x8000);
    const bool cgb = mode != NetpacketSerialMode::Dmg;
    if (simultaneousInternal) {
        const std::string title = cgb ? "POKEMON_GLDAAUE" : "POKEMON RED";
        std::copy(title.begin(), title.end(), rom.begin() + 0x134);
    }
    if (cgb)
        rom[0x143] = 0xC0; // CGB-only cartridge.
    rom[0x147] = 0x03;
    rom[0x149] = 0x02;
    const uint8_t internalControl = mode == NetpacketSerialMode::CgbFast ? 0x83 : 0x81;
    // After a simultaneous internal-clock collision the host supplies the
    // clock for the payload stream and the client stays external.
    const bool payloadProvidesClock =
        simultaneousInternal ? player == 0 : providesClock;
    const uint8_t control = payloadProvidesClock ? internalControl : 0x80;
    std::vector<uint8_t> program{
        0x3E, 0x0A, 0xEA, 0, 0, // Enable SRAM.
        0xAF, 0xEA, 1, 0xB0,    // Clear host-controlled negotiation gate.
        0xAF, 0xE0, 0x0F,       // Clear pending interrupts before arming serial.
        0x3E, 0x02, 0xE0, 1,    // Both games start with external role byte.
        0x3E, 0x80, 0xE0, 2,    // Arm external clock without starting any transfer.
        0xF0, 2, 0xE6, 0x83,    // Read SC and mask off the unused bits.
        0xEA, 2, 0xB0,          // Record the armed external clock state.
    };
    if (providesClock || simultaneousInternal) {
        program.insert(program.end(), {
            0xFA, 1, 0xB0, 0xA7, 0x28, 0xFA, // Wait until both external ports are armed.
        });
        program.insert(program.end(), {
            0x3E, 0x01, 0xE0, 1,              // Replace the external role byte.
            0x3E, internalControl, 0xE0, 2,              // Start with internal clock.
        });
    }
    program.insert(program.end(), {
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA, // Wait for the role exchange.
        0xF0, 1, 0xEA, 0, 0xB0,          // Record the actual peer role byte.
        0xF0, 2, 0xE6, 0x83, 0xEA, 3, 0xB0, // Record SC after role exchange.
        0xF0, 0x0F, 0xE6, 0x08, 0xEA, 4, 0xB0, // Record the serial IRQ flag.
        0x21, 0x00, 0xA0,       // HL = first byte of SRAM receive log.
        0x01, static_cast<uint8_t>(transferCount),
        static_cast<uint8_t>(transferCount >> 8), // BC = transferCount.
        0x16, static_cast<uint8_t>(player == 0 ? 0xA5 : 0x3C), // D = outgoing byte.
    });
    const size_t transferLoop = program.size();
    program.insert(program.end(), {
        0x7A, 0xE0, 1,             // Write D to SB.
        0x3E, control, 0xE0, 2,    // Keep the negotiated serial clock role.
        0xF0, 2, 0xCB, 0x7F, 0x20, 0xFA, // Wait for SC transfer completion.
        0xF0, 1, 0x22,             // Save received SB to SRAM and advance HL.
        0x7A, 0xC6, static_cast<uint8_t>(player == 0 ? 11 : 7), 0x57, // Advance byte pattern.
        0x0B, 0x78, 0xB1,          // DEC BC; A = B | C.
        0x20, 0,                   // Loop until all 4096 transfers finish.
    });
    const size_t loopBranchOffset = program.size() - 1;
    program[loopBranchOffset] = static_cast<uint8_t>(
        static_cast<int>(transferLoop) - static_cast<int>(program.size()));
    program.insert(program.end(), {0x18, 0xFE}); // Remain in the completed test ROM.
    expect(program.size() < rom.size() - 0x150,
           "stress ROM program fits after the cartridge header");
    rom[0x100] = 0xC3; // JP $0150, past the cartridge header.
    rom[0x101] = 0x50;
    rom[0x102] = 0x01;
    std::copy(program.begin(), program.end(), rom.begin() + 0x150);
    const retro_game_info game{player == 0 ? "host.gb" : "client.gb",
                               rom.data(), rom.size(), nullptr};
    expect(retro_load_game(&game), "process-pair serial ROM loads");

    netpacketInterface->start(static_cast<uint16_t>(player),
                              processNetpacketSend,
                              processNetpacketPollReceive);
    if (player == 0)
        expect(netpacketInterface->connected(1),
               "process-pair host accepts its client");

    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    expect(saveRam != nullptr, "process-pair save RAM is available");
    const auto expectedPeerByte = [player](unsigned i) {
        return static_cast<uint8_t>(player == 0 ? 0x3C + i * 7
                                                : 0xA5 + i * 11);
    };
    // An unwritten SRAM byte must never look like a completed transfer.
    for (unsigned i = 0; i < transferCount; ++i)
        saveRam[i] = static_cast<uint8_t>(expectedPeerByte(i) ^ 0xFF);
    const auto transferDeadline = std::chrono::steady_clock::now() +
                                  kNetpacketTestEndpointBudget;
    const auto armDeadline = std::chrono::steady_clock::now() + kNetpacketTestIdleBudget;
    for (unsigned i = 0; i < 3; ++i) {
        retro_run();
        netpacketInterface->poll();
    }
    const uint8_t externalControl = cgb ? 0x80 : 0x82;
    // The only packets so far are the party block hello sent at
    // session start and possibly its ack of the peer hello; no serial
    // byte has been offered or completed.
    expect(saveRam[0x1002] == externalControl && saveRam[0x1000] == 0xFF &&
               processNetpacketPacketsSent >= 1 &&
               processNetpacketPacketsSent <= 2,
           "an armed external port waits without sending or completing a transfer");
    expect(test_platform::sendPacket(socket, &processNetpacketArmedMarker, 1) == 1,
           "external clock readiness reaches the relay");
    if (providesClock || simultaneousInternal) {
        while (!processNetpacketPeerArmed &&
               std::chrono::steady_clock::now() < armDeadline) {
            netpacketInterface->poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(processNetpacketPeerArmed, "both games armed external clock");
        saveRam[0x1001] = 1;
    }
    unsigned verifiedPrefix = 0;
    auto idleDeadline = std::chrono::steady_clock::now() + kNetpacketTestIdleBudget;
    while (verifiedPrefix < transferCount &&
           std::chrono::steady_clock::now() < std::min(idleDeadline, transferDeadline)) {
        retro_run();
        netpacketInterface->poll();
        const unsigned previousPrefix = verifiedPrefix;
        while (verifiedPrefix < transferCount &&
               saveRam[verifiedPrefix] == expectedPeerByte(verifiedPrefix))
            ++verifiedPrefix;
        if (verifiedPrefix != previousPrefix)
            idleDeadline = std::chrono::steady_clock::now() + kNetpacketTestIdleBudget;
        // Exercise peers whose frontends advance at different wall-clock
        // rates (for example, a background window that is being throttled).
        std::this_thread::sleep_for(frontendFramePace);
    }
    if (verifiedPrefix != transferCount) {
        std::cerr << "Netpacket endpoint " << player << " timed out: "
                  << (idleDeadline <= transferDeadline ? "no byte progress" : "total budget")
                  << ", received_prefix=" << verifiedPrefix << '/' << transferCount
                  << " sent_packets=" << processNetpacketPacketsSent << '\n';
    }
    // Recheck the whole buffer in case a later transfer overwrote an earlier byte.
    bool allTransfersCompleted = verifiedPrefix == transferCount;
    for (unsigned i = 0; i < transferCount && allTransfersCompleted; ++i)
        allTransfersCompleted = saveRam[i] == expectedPeerByte(i);
    expect(allTransfersCompleted,
           transferCount == 4096
               ? "separate core processes exchange 4096 ordered bytes in both directions"
               : "separate core processes exchange 64 ordered bytes in both directions");
    const uint8_t expectedRoleByte =
        simultaneousInternal ? (player == 0 ? 0x02 : 0x01)
                             : (providesClock ? 0x02 : 0x01);
    expect(saveRam[0x1000] == expectedRoleByte,
           "both games receive complementary serial role bytes");
    // The recorded SC is from the role exchange: in the simultaneous
    // case both games started it with internal clock, whatever payload
    // role arbitration assigned afterwards.
    const uint8_t roleControl = simultaneousInternal ? internalControl : control;
    const uint8_t completedControl = (roleControl & 0x03) | (cgb ? 0 : 0x02);
    expect(saveRam[0x1003] == completedControl,
           "role exchange clears SC start and preserves the selected clock");
    expect(saveRam[0x1004] == 0x08, "role exchange requests a serial interrupt");

    netpacketInterface->stop();
    retro_unload_game();
    retro_deinit();
    test_platform::closeSocket(socket);
    test_platform::exitChild(EXIT_SUCCESS);
}

void testLibretroNetpacketTwoProcessExchange(unsigned transferCount,
                                            bool useLatencyProfile,
                                            bool hostProvidesClock,
                                            NetpacketSerialMode mode,
                                            bool simultaneousInternal = false) {
    test_platform::Socket sockets[2][2]{};
    expect(test_platform::makeDatagramPair(sockets[0]) == 0,
           "host-to-relay Netpacket socket opens");
    if (test_platform::makeDatagramPair(sockets[1]) != 0) {
        test_platform::closeSocket(sockets[0][0]);
        test_platform::closeSocket(sockets[0][1]);
        expect(false, "relay-to-client Netpacket socket opens");
    }
    for (const auto &pair : sockets)
        for (const auto socket : pair)
            expect(test_platform::configureSocket(socket),
                   "configure relay socket");

#ifdef _WIN32
    const auto launch = [&](unsigned player, bool clock, unsigned pace) {
        const unsigned relayPort = test_platform::localPort(sockets[player][0]);
        const unsigned childPort = test_platform::localPort(sockets[player][1]);
        expect(relayPort && childPort &&
                   test_platform::connectSocket(sockets[player][0], childPort),
               "connect relay UDP socket to its reserved child port");
        test_platform::closeSocket(sockets[player][1]);
        return test_platform::startChild(
            L"--netpacket-child " + std::to_wstring(player) + L" " +
            std::to_wstring(clock) + L" " + std::to_wstring(childPort) + L" " +
            std::to_wstring(relayPort) + L" " + std::to_wstring(transferCount) +
            L" " + std::to_wstring(pace) + L" " +
            std::to_wstring(static_cast<unsigned>(mode)) + L" " +
            std::to_wstring(simultaneousInternal ? 1 : 0));
    };
    const auto host = launch(0, hostProvidesClock, useLatencyProfile ? 17 : 0);
    expect(host != nullptr, "launch host libretro process");
    const auto client = launch(1, !hostProvidesClock, useLatencyProfile ? 33 : 0);
    if (!client) {
        int status = -1;
        test_platform::terminateChild(host);
        test_platform::reapChild(host, &status);
        test_platform::releaseChild(host);
        expect(false, "launch client libretro process");
    }
#else
    const test_platform::Process host = test_platform::startChild();
    expect(host >= 0, "fork host libretro process");
    if (host == 0) {
        test_platform::closeSocket(sockets[0][0]);
        test_platform::closeSocket(sockets[1][0]);
        test_platform::closeSocket(sockets[1][1]);
        runNetpacketPairEndpoint(
            0, hostProvidesClock, sockets[0][1], transferCount,
            useLatencyProfile ? std::chrono::milliseconds(17)
                              : std::chrono::milliseconds(0),
            mode, simultaneousInternal);
    }

    const test_platform::Process client = test_platform::startChild();
    if (client < 0) {
        test_platform::terminateChild(host);
        test_platform::reapChild(host, nullptr);
        expect(false, "fork client libretro process");
    }
    if (client == 0) {
        test_platform::closeSocket(sockets[0][0]);
        test_platform::closeSocket(sockets[0][1]);
        test_platform::closeSocket(sockets[1][0]);
        runNetpacketPairEndpoint(
            1, !hostProvidesClock, sockets[1][1], transferCount,
            useLatencyProfile ? std::chrono::milliseconds(33)
                              : std::chrono::milliseconds(0),
            mode, simultaneousInternal);
    }

    test_platform::closeSocket(sockets[0][1]);
    test_platform::closeSocket(sockets[1][1]);
#endif
    const test_platform::Process children[] = {host, client};
    bool finished[] = {false, false};
    int statuses[] = {-1, -1};
    bool relayEndpointClosed[] = {false, false};
    bool armed[] = {false, false};
    unsigned relayedPackets = 0;
    constexpr unsigned rolePackets = 2;
    // Each side sends one party block hello at session start and one
    // ack hello answering the peer hello.
    constexpr unsigned helloPackets = 4;
    const unsigned expectedPackets =
        2 * transferCount + rolePackets + helloPackets;
    bool relaySucceeded = true;
    const auto relayStart = std::chrono::steady_clock::now();
    const auto deadline = relayStart + kNetpacketTestRelayBudget;
    auto idleDeadline = relayStart + kNetpacketTestIdleBudget;

    while ((!finished[0] || !finished[1]) &&
           std::chrono::steady_clock::now() < std::min(idleDeadline, deadline)) {
        test_platform::PollDescriptor descriptors[] = {
            test_platform::observe(relayEndpointClosed[0] ? test_platform::invalidSocket : sockets[0][0]),
            test_platform::observe(relayEndpointClosed[1] ? test_platform::invalidSocket : sockets[1][0]),
        };
        const int ready = test_platform::waitReadable(descriptors, 10);
        if (ready < 0 && errno != EINTR) {
            relaySucceeded = false;
            break;
        }
        for (unsigned source = 0; source < 2; ++source) {
            if (!test_platform::ready(descriptors[source]))
                continue;
            std::array<uint8_t, 64 * 1024> packet{};
            const auto size = test_platform::receivePacket(sockets[source][0], packet.data(), packet.size());
            if (size == 0) {
                relayEndpointClosed[source] = true;
                // A completed endpoint may close after receiving its final
                // peer byte while its final outgoing packet is still queued
                // on the other relay socket. The final count and guest SRAM
                // checks decide whether that packet was delivered.
                continue;
            }
            if (size < 0 && errno == EINTR)
                continue;
            if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                continue;
            if (size <= 0) {
                if (relayedPackets == expectedPackets) {
                    // The completed client may close its datagram endpoint
                    // before the host process has returned from the final
                    // serial callback.
                    relayEndpointClosed[source] = true;
                    continue;
                }
                if (errno == ECONNREFUSED || errno == EPIPE) {
                    relayEndpointClosed[source] = true;
                    continue;
                }
                std::cerr << "Netpacket relay endpoint " << source
                          << " closed before all packets were forwarded; recv="
                          << size << " errno=" << errno << '\n';
                relaySucceeded = false;
                continue;
            }
            if (size == 1 && packet[0] == processNetpacketArmedMarker) {
                if (!armed[source])
                    idleDeadline = std::chrono::steady_clock::now() + kNetpacketTestIdleBudget;
                armed[source] = true;
                if (armed[0] && armed[1]) {
                    const bool first = test_platform::sendPacket(sockets[0][0], packet.data(), 1) == 1;
                    const bool second = test_platform::sendPacket(sockets[1][0], packet.data(), 1) == 1;
                    relaySucceeded = first && second;
                }
                if (!relaySucceeded)
                    break;
                continue;
            }
            // The short stream exercises 200 ms and up-to-400 ms RTT profiles
            // at asymmetric 60/30 FPS cadence. The long stream uses bounded
            // 100/200/300 us packet jitter to finish quickly while still
            // checking every byte beyond the real game's observed 3202 pairs.
            const auto packetDelay = useLatencyProfile
                ? relayedPackets < 16
                    ? std::chrono::microseconds(100'000)
                    : std::chrono::microseconds(50'000 + 100'000 * (relayedPackets % 3))
                : std::chrono::microseconds(100 + 100 * (relayedPackets % 3));
            std::this_thread::sleep_for(packetDelay);
            const unsigned target = 1 - source;
            const auto written = test_platform::sendPacket(sockets[target][0], packet.data(), static_cast<size_t>(size));
            if (written != size)
                relaySucceeded = false;
            else {
                ++relayedPackets;
                if (relayedPackets <= expectedPackets)
                    idleDeadline = std::chrono::steady_clock::now() + kNetpacketTestIdleBudget;
            }
        }
        for (unsigned i = 0; i < 2; ++i) {
            if (finished[i])
                continue;
            const int result = test_platform::reapChild(children[i], &statuses[i], true);
            if (result == 1)
                finished[i] = true;
            else if (result < 0 && errno != EINTR) {
                relaySucceeded = false;
                finished[i] = true;
            }
        }
        const bool failedHost = finished[0] &&
            !test_platform::exitedSuccessfully(statuses[0]);
        const bool failedClient = finished[1] &&
            !test_platform::exitedSuccessfully(statuses[1]);
        if (!relaySucceeded || failedHost || failedClient)
            break;
    }

    const auto relayEnd = std::chrono::steady_clock::now();
    if (relaySucceeded && (!finished[0] || !finished[1]) &&
        relayEnd >= std::min(idleDeadline, deadline)) {
        std::cerr << "Netpacket relay timed out: "
                  << (idleDeadline <= deadline ? "no packet progress" : "total budget")
                  << ", packets=" << relayedPackets << '/' << expectedPackets << '\n';
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (!finished[i]) {
            test_platform::terminateChild(children[i]);
            test_platform::reapChild(children[i], &statuses[i]);
            finished[i] = true;
        }
        test_platform::releaseChild(children[i]);
        test_platform::closeSocket(sockets[i][0]);
    }
    const bool bothSucceeded = finished[0] && finished[1] &&
        test_platform::exitedSuccessfully(statuses[0]) &&
        test_platform::exitedSuccessfully(statuses[1]);
    const auto relayElapsed = std::chrono::steady_clock::now() - relayStart;
    if (!relaySucceeded || !bothSucceeded ||
        relayedPackets != expectedPackets ||
        (useLatencyProfile && relayElapsed < std::chrono::seconds(3))) {
        std::cerr << "Netpacket relay diagnostic: relay=" << relaySucceeded
                  << " host_finished=" << finished[0]
                  << " host_status=" << statuses[0]
                  << " client_finished=" << finished[1]
                  << " client_status=" << statuses[1]
                  << " packets=" << relayedPackets << '/' << expectedPackets
                  << " elapsed_ms="
                  << std::chrono::duration_cast<std::chrono::milliseconds>(
                         relayElapsed).count()
                  << '\n';
    }
    expect(relaySucceeded && bothSucceeded &&
               relayedPackets == expectedPackets &&
               (!useLatencyProfile || relayElapsed >= std::chrono::seconds(3)),
           simultaneousInternal
               ? "core processes arbitrate simultaneous internal-clock requests and exchange ordered bytes"
               : useLatencyProfile
                     ? "core processes at asymmetric 60/30 FPS exchange 64 bytes across 200 ms and up-to-400 ms RTT profiles"
                     : "core processes exchange 4096 ordered bytes with bounded per-packet jitter");
}

void testLibretroPublishesBankedWorkRamWindow() {
    // Original synthetic CGB program: mark bank 1, switch to bank 3 and
    // mark it, switch back to bank 1, then spin.
    std::vector<uint8_t> rom(0x8000, 0);
    rom[0x100] = 0xC3; rom[0x101] = 0x50; rom[0x102] = 0x01;
    rom[0x143] = 0xC0; // CGB only.
    const uint8_t program[] = {
        0xF3,                   // DI
        0x31, 0xFE, 0xFF,       // LD SP,FFFE
        0x3E, 0x11,             // LD A,11
        0xEA, 0x00, 0xD0,       // LD (D000),A   ; bank 1 marker
        0x3E, 0x03, 0xE0, 0x70, // SVBK=3
        0x3E, 0x33,             // LD A,33
        0xEA, 0x00, 0xD0,       // LD (D000),A   ; bank 3 marker
        0x3E, 0x01, 0xE0, 0x70, // SVBK=1
        0x18, 0xFE,             // JR -2
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 0x150);
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    const unsigned publishesBeforeLoad = memoryMapPublishCount;
    expect(retro_load_game(&game), "synthetic CGB banked-WRAM ROM loads");
    expect(memoryMapPublishCount > publishesBeforeLoad,
           "loading publishes a memory map");
    expect(observedMemoryDescriptors.size() == 2,
           "CGB publishes fixed and banked WRAM descriptors");
    const auto &fixed = observedMemoryDescriptors[0];
    const auto &banked = observedMemoryDescriptors[1];
    expect(fixed.start == 0xC000 && fixed.len == 0x1000 && fixed.ptr,
           "fixed WRAM descriptor covers 0xC000 bank 0");
    expect(banked.start == 0xD000 && banked.len == 0x1000 && banked.ptr &&
               banked.ptr != fixed.ptr,
           "banked WRAM descriptor covers the 0xD000 window");
    expect(fixed.flags == RETRO_MEMDESC_SYSTEM_RAM &&
               banked.flags == RETRO_MEMDESC_SYSTEM_RAM,
           "WRAM descriptors are writable SYSTEM_RAM, not CONST");
    const unsigned publishesBeforeRun = memoryMapPublishCount;
    void *const bank1Ptr = observedMemoryDescriptors[1].ptr;
    const size_t historyBeforeRun = bankedDescriptorPtrHistory.size();
    for (int frame = 0; frame < 10; ++frame)
        retro_run();
    expect(memoryMapPublishCount >= publishesBeforeRun + 2,
           "SVBK bank switches republish the memory map");
    // The program switches SVBK 1 -> 3 -> 1, so the republished banked
    // descriptor must point at bank 3 in between, then back at bank 1.
    const auto &history = bankedDescriptorPtrHistory;
    expect(history.size() >= historyBeforeRun + 2 &&
               history[historyBeforeRun] != bank1Ptr &&
               history[historyBeforeRun + 1] == bank1Ptr,
           "banked descriptor follows SVBK 1 -> 3 -> 1");
    expect(static_cast<const uint8_t *>(history[historyBeforeRun])[0] == 0x33,
           "bank 3 descriptor points at the bank marked 0x33");
    expect(observedMemoryDescriptors.size() == 2 &&
               observedMemoryDescriptors[1].ptr == bank1Ptr &&
               static_cast<const uint8_t *>(observedMemoryDescriptors[1].ptr)[0] == 0x11,
           "republished banked descriptor points at bank 1 after SVBK=1");
    retro_unload_game();
    expect(observedMemoryDescriptors.empty(),
           "unloading publishes an empty memory map");
}

void testSerialSession() {
    testLibretroPartyHelloHandshakeIsReliable();
    testLibretroNetpacketSerialExchange();
    testLibretroNetpacketExternalEdgeDiagnostics();
    testSerialAdmissionFailures();
    testLibretroNetpacketQueuesPeerByteBeforeLocalStart();
    testLibretroNetpacketStopAndFatalIsolation();
    testLibretroNetpacketIgnoresStaleReply();
}

void testSerialAdapter() {
    testSerialCompatibility();
    testSerialRoles();
    testLibretroNetpacketClockNegotiationUsesCurrentSerialData();
    testLibretroNetpacketExternalArmDoesNotSampleSentinel();
}

void testSerialLifecycle() {
    testNetplayStates();
    checkSerialBlock(BlockCase::Reset);
    testMobileInitialization();
}

void testLibretroCore() {
    testLibretroReportsApiAndVideoTiming();
    testLibretroLoadsOptionalBootRomFromSystemDirectory();
    testLibretroLoadsAcid2AndPublishesReferenceFrame();
    testLibretroLoadsMaximumMbc5RomSize();
    testLibretroInputChangesPongGameplayFrame();
    testLibretroPongInputResponse();
    testLibretroPublishesPulseChannelAudio();
    testLibretroLcdRestartKeepsProgressAndCoherentCallbacks();
    testLibretroExposesMbc1BatteryRam();
    testLibretroExecutesMbc1BankAndRestoresBatteryRam();
    testLibretroExposesMbc2BatteryRam();
    testMbc7LibretroSensorAndBatteryContract();
    testLibretroPersistsMbc5BatteryRamAcrossFrontendReload();
    testLibretroMbc5RumbleAndSnapshotRestore();
    testLibretroPersistsMbc3BatteryRamAcrossFrontendReload();
    testLibretroExposesAndPreservesMbc3RtcMemory();
    testLibretroReportsLoadAndStoppedFrameDiagnostics();
    testLibretroIllegalOpcodeLocksWithoutFaultingFrontend();
    testLibretroCallbackExceptionBoundaryFaultsOnce();
    testLibretroPublishesCoherentFramesAcrossLcdStartupPhases();
    testLibretroInputPulseAcrossLcdPhases();
    testLibretroSaveStateRoundTrip();
    testLibretroRepeatedRewindReplay();
    testLibretroCgbColorInputStateAndReset();
    testLibretroPublishesBankedWorkRamWindow();
    testLibretroCgbBootRenderingStateAndReset();
    testLibretroCgbMbc1AndMbc5BatteryGameProgressReload();
    testLibretroCgbMbc3RtcGameplayAndBatteryReload();
    testLibretroCgbRtcOfflineProgression();
    testLibretroMbc30BatteryAndState();
    testLibretroCgbMbc5HighBankGameplay();
    testLibretroCgbCompatibilitySelection();
    testLibretroMbc5RumbleWithoutFrontendSupport();
    testLibretroLinkSubsystem();
    testPartyBlockCodecDetectorAndValidator();
    testSerialBlocks();
    testSerialLifecycle();
    testSerialSession();
    testSerialAdapter();
    testLibretroNetpacketDisconnectKeepsFrontendResponsive();
    testLibretroNetpacketTimeoutKeepsFramesRunningAndAcceptsLateReply();
    testLibretroNetpacketRearmKeepsPairedStreamRequest();
    expect(checkPausedSerialRequests(),
           "SC pauses preserve the pending request and the next reply ID");
    testLibretroNetpacketMidExchangeStallIsNotIdleCompleted();
}

// The latency profiles deliberately wait in real time. Keep the long transfer
// and the two families of short transfers independently runnable in CI.
void testLibretroPairExchanges(const std::string &group) {
    const bool all = group.empty();
    if (all || group == "--pair-dmg")
        testLibretroNetpacketTwoProcessExchange(64, true, true, NetpacketSerialMode::Dmg);
    if (all || group == "--pair-long")
        testLibretroNetpacketTwoProcessExchange(4096, false, false, NetpacketSerialMode::Dmg);
    if (all || group == "--pair-cgb") {
        testLibretroNetpacketTwoProcessExchange(64, true, true, NetpacketSerialMode::CgbNormal);
        testLibretroNetpacketTwoProcessExchange(64, true, false, NetpacketSerialMode::CgbFast);
        // Both games arm external clock with role byte 02, then both switch to
        // internal clock with 01 at the same gate, as in a synchronous
        // Gold/Silver trade confirmation. Arbitration must still deliver
        // complementary 02/01 role bytes and an ordered payload stream.
        testLibretroNetpacketTwoProcessExchange(64, true, true,
                                                NetpacketSerialMode::CgbNormal, true);
        testLibretroNetpacketTwoProcessExchange(64, false, true,
                                                NetpacketSerialMode::CgbFast, true);
    }
    // Gen 1 uses the same simultaneous role rule.
    if (all || group == "--pair-dmg")
        testLibretroNetpacketTwoProcessExchange(64, true, true,
                                                NetpacketSerialMode::Dmg, true);
}

int main(int argc, char **argv) {
    retro_set_environment(environmentCallback);
    retro_set_video_refresh(videoRefreshCallback);
    retro_set_audio_sample_batch(audioSampleBatchCallback);
    retro_set_input_poll(inputPollCallback);
    retro_set_input_state(inputStateCallback);
    retro_init();
    expect(achievementsOptedOut,
           "core opts out of RetroAchievements support");

#ifdef _WIN32
    expect(test_platform::initialize(), "initialize Winsock");
    if (argc == 10 && std::string(argv[1]) == "--netpacket-child") {
        const auto player = std::stoul(argv[2]);
        const auto clock = std::stoul(argv[3]);
        const auto local = std::stoul(argv[4]);
        const auto peer = std::stoul(argv[5]);
        const auto count = std::stoul(argv[6]);
        const auto pace = std::stoul(argv[7]);
        const auto mode = std::stoul(argv[8]);
        const auto simultaneous = std::stoul(argv[9]);
        expect(player <= 1 && clock <= 1 && local > 0 && local <= 65535 &&
                   peer > 0 && peer <= 65535 && (count == 64 || count == 4096) &&
                   (pace == 0 || pace == 17 || pace == 33) && mode <= 2 &&
                   simultaneous <= 1,
               "valid Netpacket child arguments");
        const auto socket = test_platform::openChildSocket(local, peer);
        expect(socket != test_platform::invalidSocket, "open child loopback UDP socket");
        runNetpacketPairEndpoint(player, clock != 0, socket, count,
                                 std::chrono::milliseconds(pace),
                                 static_cast<NetpacketSerialMode>(mode),
                                 simultaneous != 0);
    }
#endif
    if (argc == 2) {
        const std::string option = argv[1];
        if (option == "--core" || option == "--pair-dmg" ||
            option == "--pair-cgb" || option == "--pair-long") {
            if (option == "--core")
                testLibretroCore();
            else
                testLibretroPairExchanges(option);
            retro_unload_game();
            retro_deinit();
            std::cout << "Libretro adapter test group passed: " << option << '\n';
            return EXIT_SUCCESS;
        }
        bool ok = true;
        if (option == "--check-serial-d1") {
            testSerialSession();
            ok = checkPausedSerialRequests();
        } else if (option == "--check-serial-d2") {
            testSerialAdapter();
            ok = checkPausedSerialRequests();
        } else if (option == "--check-serial-d3") {
            testSerialBlocks();
        } else if (option == "--check-serial-d4") {
            testSerialLifecycle();
        } else if (option == "--check-mobile-init") {
            testMobileInitialization();
        } else if (option == "--check-normal-to-fast") {
            checkNormalToFastRestart();
        } else if (option == "--check-paused-reply") {
            ok = checkPausedSerialRequests();
        } else {
            std::cerr << "Unknown test option: " << option << '\n';
            ok = false;
        }
        retro_deinit();
        return ok ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc != 1) {
        expect(argc == 4 && (std::string(argv[1]) == "--tobu-input" || std::string(argv[1]) == "--tobudx-check"),
               "usage: libretro_core_test [--tobu-input|--tobudx-check ROM OUTPUT_DIR]");
        try {
            measureTobuInput(argv[2], argv[3], std::string(argv[1]) == "--tobudx-check");
        } catch (const std::exception &error) {
            std::cerr << "Tobu input measurement failed: " << error.what() << '\n';
            retro_unload_game();
            retro_deinit();
            return EXIT_FAILURE;
        }
        retro_unload_game();
        retro_deinit();
        return EXIT_SUCCESS;
    }

    testLibretroCore();
    testLibretroPairExchanges("");

    retro_unload_game();
    retro_deinit();
    std::cout << "Libretro adapter tests passed\n";
}
