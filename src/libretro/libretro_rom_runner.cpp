#include "libretro.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstdint>
#include <charconv>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "dynamic_library.hpp"
#include <fstream>
#include <filesystem>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr unsigned WIDTH = 160;
constexpr unsigned HEIGHT = 144;
std::vector<uint32_t> lastFrame;
unsigned frameWidth = 0;
unsigned frameHeight = 0;
bool interactive = false;
int heldButton = -1;
std::string systemDirectory;
unsigned activePixelFormat = RETRO_PIXEL_FORMAT_0RGB1555;
unsigned videoFrameCount = 0;
size_t audioFrameCount = 0;
bool hasVideoFrame = false;
std::string callbackError;
unsigned currentFrame = 0;
std::ofstream frameSequence;
unsigned captureStartFrame = 0;
unsigned captureEndFrame = 0;
struct InputEvent { unsigned start, end, button; };
std::vector<InputEvent> inputEvents;
std::vector<retro_memory_descriptor> memoryDescriptors;

constexpr size_t MAX_PACKET_SIZE = 64 * 1024;
int networkPlayer = -1;
retro_netpacket_callback networkCallbacks{};
std::vector<std::vector<uint8_t>> incomingPackets;
bool packetWriteFailed = false;
bool networkCoreError = false;

void logNetworkCore(retro_log_level level, const char *format, ...) {
    networkCoreError |= level == RETRO_LOG_ERROR;
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
}

void sendPacket(int, const void *data, size_t size, uint16_t destination) try {
    if (!data || size == 0)
        return; // Flush hint. The worker emits each packet immediately.
    if (size > MAX_PACKET_SIZE ||
        (destination != RETRO_NETPACKET_BROADCAST && destination != 1 - networkPlayer)) {
        packetWriteFailed = true;
        return;
    }
    constexpr char digits[] = "0123456789abcdef";
    const auto *bytes = static_cast<const uint8_t *>(data);
    std::string packet(size * 2, '0');
    for (size_t i = 0; i < size; ++i) {
        packet[i * 2] = digits[bytes[i] >> 4];
        packet[i * 2 + 1] = digits[bytes[i] & 15];
    }
    std::cout << "packet " << packet << std::endl;
    packetWriteFailed |= !std::cout;
} catch (...) {
    packetWriteFailed = true;
}

void pollPackets() {
    auto packets = std::move(incomingPackets);
    incomingPackets.clear();
    for (const auto &packet : packets)
        networkCallbacks.receive(packet.data(), packet.size(),
                                 static_cast<uint16_t>(1 - networkPlayer));
}

void stagePacket(const std::string &hex) {
    if (hex.empty() || hex.size() % 2 || hex.size() / 2 > MAX_PACKET_SIZE)
        throw std::runtime_error("invalid netpacket size");
    std::vector<uint8_t> packet(hex.size() / 2);
    for (size_t i = 0; i < packet.size(); ++i) {
        const char *begin = hex.data() + i * 2;
        unsigned byte = 0;
        const auto parsed = std::from_chars(begin, begin + 2, byte, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != begin + 2)
            throw std::runtime_error("invalid netpacket hex");
        packet[i] = static_cast<uint8_t>(byte);
    }
    incomingPackets.push_back(std::move(packet));
}

bool environmentCallback(unsigned command, void *data) {
    if (command == RETRO_ENVIRONMENT_SET_MEMORY_MAPS && data) {
        const auto &map = *static_cast<const retro_memory_map *>(data);
        memoryDescriptors.clear();
        if (map.num_descriptors)
            memoryDescriptors.assign(map.descriptors, map.descriptors + map.num_descriptors);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE && networkPlayer >= 0 && data) {
        static_cast<retro_log_callback *>(data)->log = logNetworkCore;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE && networkPlayer >= 0 && data) {
        networkCallbacks = *static_cast<const retro_netpacket_callback *>(data);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY) {
        if (!data)
            return false;
        *static_cast<const char **>(data) =
            systemDirectory.empty() ? nullptr : systemDirectory.c_str();
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT) {
        if (!data)
            return false;
        const unsigned requested = *static_cast<unsigned *>(data);
        if (requested != RETRO_PIXEL_FORMAT_0RGB1555 &&
            requested != RETRO_PIXEL_FORMAT_XRGB8888 &&
            requested != RETRO_PIXEL_FORMAT_RGB565)
            return false;
        activePixelFormat = requested;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS)
        return true;
    if (command == RETRO_ENVIRONMENT_GET_VARIABLE) {
        if (!data)
            return false;
        auto *variable = static_cast<retro_variable *>(data);
        if (!variable->key)
            return false;
        const std::string environmentName =
            std::string("LOTUSGB_CORE_OPTION_") + variable->key;
        variable->value = std::getenv(environmentName.c_str());
        return variable->value != nullptr;
    }
    return false;
}

void videoRefreshCallback(const void *data, unsigned width, unsigned height,
                          size_t pitch) try {
    ++videoFrameCount;
    if (interactive && !data && hasVideoFrame && width == frameWidth && height == frameHeight)
        return;
    const size_t bytesPerPixel =
        activePixelFormat == RETRO_PIXEL_FORMAT_XRGB8888 ? 4 : 2;
    if (!data || width == 0 || height == 0 || width > 4096 || height > 4096 ||
        (!interactive && (width != WIDTH || height != HEIGHT)) ||
        pitch < width * bytesPerPixel || pitch > SIZE_MAX / height) {
        callbackError = "core returned an invalid video frame";
        return;
    }

    lastFrame.resize(static_cast<size_t>(width) * height);
    frameWidth = width;
    frameHeight = height;
    const auto *bytes = static_cast<const uint8_t *>(data);
    for (unsigned row = 0; row < height; ++row) {
        const uint8_t *sourceRow = bytes + row * pitch;
        for (unsigned column = 0; column < width; ++column) {
            uint32_t pixel = 0;
            if (activePixelFormat == RETRO_PIXEL_FORMAT_XRGB8888) {
                std::memcpy(&pixel, sourceRow + column * sizeof(uint32_t),
                            sizeof(pixel));
            } else {
                uint16_t packed = 0;
                std::memcpy(&packed, sourceRow + column * sizeof(packed),
                            sizeof(packed));
                if (activePixelFormat == RETRO_PIXEL_FORMAT_0RGB1555) {
                    const uint8_t red = (packed >> 10) & 0x1F;
                    const uint8_t green = (packed >> 5) & 0x1F;
                    const uint8_t blue = packed & 0x1F;
                    pixel = static_cast<uint32_t>(((red << 3) | (red >> 2)) << 16) |
                            static_cast<uint32_t>(((green << 3) | (green >> 2)) << 8) |
                            static_cast<uint32_t>((blue << 3) | (blue >> 2));
                } else {
                    const uint8_t red = (packed >> 11) & 0x1F;
                    const uint8_t green = (packed >> 5) & 0x3F;
                    const uint8_t blue = packed & 0x1F;
                    pixel = static_cast<uint32_t>(((red << 3) | (red >> 2)) << 16) |
                            static_cast<uint32_t>(((green << 2) | (green >> 4)) << 8) |
                            static_cast<uint32_t>((blue << 3) | (blue >> 2));
                }
            }
            lastFrame[row * width + column] = pixel;
        }
    }
    hasVideoFrame = true;
    const unsigned frameIndex = videoFrameCount - 1;
    if (frameSequence.is_open() && frameIndex >= captureStartFrame &&
        frameIndex < captureEndFrame) {
        for (uint32_t pixel : lastFrame) {
            const uint8_t rgb[] = {
                static_cast<uint8_t>((pixel >> 16) & 0xff),
                static_cast<uint8_t>((pixel >> 8) & 0xff),
                static_cast<uint8_t>(pixel & 0xff),
            };
            frameSequence.write(reinterpret_cast<const char *>(rgb), sizeof(rgb));
        }
        if (!frameSequence)
            callbackError = "failed writing captured frame sequence";
    }
} catch (...) {
    callbackError = "failed copying video frame";
}

size_t audioSampleBatchCallback(const int16_t *, size_t frames) {
    audioFrameCount += frames;
    return frames;
}

void inputPollCallback() {}

int16_t inputStateCallback(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port != 0 || device != RETRO_DEVICE_JOYPAD || index != 0)
        return 0;
    if (interactive)
        return heldButton >= 0 && id == static_cast<unsigned>(heldButton);
    for (const auto &event : inputEvents)
        if (event.button == id && currentFrame >= event.start && currentFrame < event.end)
            return 1;
    return 0;
}

unsigned buttonId(const std::string &button) {
    const std::array<std::pair<const char *, unsigned>, 12> buttons{{
        {"A", RETRO_DEVICE_ID_JOYPAD_A}, {"B", RETRO_DEVICE_ID_JOYPAD_B},
        {"START", RETRO_DEVICE_ID_JOYPAD_START}, {"SELECT", RETRO_DEVICE_ID_JOYPAD_SELECT},
        {"UP", RETRO_DEVICE_ID_JOYPAD_UP}, {"DOWN", RETRO_DEVICE_ID_JOYPAD_DOWN},
        {"LEFT", RETRO_DEVICE_ID_JOYPAD_LEFT}, {"RIGHT", RETRO_DEVICE_ID_JOYPAD_RIGHT},
        {"L", RETRO_DEVICE_ID_JOYPAD_L}, {"R", RETRO_DEVICE_ID_JOYPAD_R},
        {"X", RETRO_DEVICE_ID_JOYPAD_X}, {"Y", RETRO_DEVICE_ID_JOYPAD_Y}}};
    for (const auto &entry : buttons)
        if (button == entry.first)
            return entry.second;
    throw std::runtime_error("unknown input button: " + button);
}

void readInputScript(const std::string &path, unsigned frames) {
    std::ifstream file(path);
    if (!file)
        throw std::runtime_error("cannot open input script: " + path);
    std::string line;
    unsigned lineNumber = 0;
    while (std::getline(file, line)) {
        ++lineNumber;
        line = line.substr(0, line.find('#'));
        std::istringstream fields(line);
        fields >> std::ws;
        if (fields.eof()) continue;
        InputEvent event{};
        std::string button, extra;
        if (!(fields >> event.start >> event.end >> button) || fields >> extra ||
            event.start >= event.end || event.end > frames)
            throw std::runtime_error("invalid input interval at line " + std::to_string(lineNumber));
        event.button = buttonId(button);
        inputEvents.push_back(event);
    }
}

template <typename Function>
Function loadFunction(void *library, const char *name) {
    const auto symbol = dynamic_library::symbol(library, name);
    if (!symbol)
        throw std::runtime_error(std::string("missing core symbol: ") + name);

    Function function{};
    static_assert(sizeof(function) == sizeof(symbol),
                  "function and data pointers must have matching sizes");
    std::memcpy(&function, &symbol, sizeof(function));
    return function;
}

template <typename Function>
Function loadOptionalFunction(void *library, const char *name) {
    const auto symbol = dynamic_library::symbol(library, name);
    if (!symbol)
        return nullptr;
    Function function{};
    static_assert(sizeof(function) == sizeof(symbol),
                  "function and data pointers must have matching sizes");
    std::memcpy(&function, &symbol, sizeof(function));
    return function;
}

struct CoreApi {
    struct LibraryCloser {
        void operator()(void *handle) const noexcept {
            if (!dynamic_library::close(handle)) {
                std::cerr << "ROM runner error closing core: "
                          << dynamic_library::error() << '\n';
            }
        }
    };

    using SetEnvironment = void (*)(retro_environment_t);
    using SetVideoRefresh = void (*)(retro_video_refresh_t);
    using SetAudioSample = void (*)(retro_audio_sample_t);
    using SetAudioSampleBatch = void (*)(retro_audio_sample_batch_t);
    using SetInputPoll = void (*)(retro_input_poll_t);
    using SetInputState = void (*)(retro_input_state_t);
    using Init = void (*)(void);
    using Deinit = void (*)(void);
    using GetSystemInfo = void (*)(retro_system_info *);
    using LoadGame = bool (*)(const retro_game_info *);
    using Run = void (*)(void);
    using UnloadGame = void (*)(void);
    using GetMemoryData = void *(*)(unsigned);
    using GetMemorySize = size_t (*)(unsigned);
    using SerializeSize = size_t (*)(void);
    using Serialize = bool (*)(void *, size_t);
    using Unserialize = bool (*)(const void *, size_t);

    explicit CoreApi(const char *path) {
        library.reset(dynamic_library::open(path));
        if (!library)
            throw std::runtime_error(std::string("cannot load core: ") +
                                     dynamic_library::error());

        setEnvironment = loadFunction<SetEnvironment>(library.get(), "retro_set_environment");
        setVideoRefresh = loadFunction<SetVideoRefresh>(library.get(), "retro_set_video_refresh");
        setAudioSample = loadFunction<SetAudioSample>(library.get(), "retro_set_audio_sample");
        setAudioSampleBatch =
            loadFunction<SetAudioSampleBatch>(library.get(), "retro_set_audio_sample_batch");
        setInputPoll = loadFunction<SetInputPoll>(library.get(), "retro_set_input_poll");
        setInputState = loadFunction<SetInputState>(library.get(), "retro_set_input_state");
        init = loadFunction<Init>(library.get(), "retro_init");
        deinit = loadFunction<Deinit>(library.get(), "retro_deinit");
        getSystemInfo = loadFunction<GetSystemInfo>(library.get(), "retro_get_system_info");
        loadGame = loadFunction<LoadGame>(library.get(), "retro_load_game");
        run = loadFunction<Run>(library.get(), "retro_run");
        unloadGame = loadFunction<UnloadGame>(library.get(), "retro_unload_game");
        getMemoryData = loadFunction<GetMemoryData>(library.get(), "retro_get_memory_data");
        getMemorySize = loadFunction<GetMemorySize>(library.get(), "retro_get_memory_size");
        // Snapshot support is optional: cores without it still run, and the
        // snapshot commands report the missing capability instead.
        serializeSize = loadOptionalFunction<SerializeSize>(library.get(), "retro_serialize_size");
        serialize = loadOptionalFunction<Serialize>(library.get(), "retro_serialize");
        unserialize = loadOptionalFunction<Unserialize>(library.get(), "retro_unserialize");
    }

    ~CoreApi() {
        if (gameLoaded)
            unloadGame();
        if (initialized)
            deinit();
    }

    void initialize() {
        retro_system_info systemInfo{};
        getSystemInfo(&systemInfo);
        init();
        initialized = true;
    }

    bool load(const retro_game_info *game) {
        if (!loadGame(game))
            return false;
        gameLoaded = true;
        return true;
    }

    void unload() {
        if (!gameLoaded)
            return;
        unloadGame();
        gameLoaded = false;
    }

    void shutdown() {
        if (!initialized)
            return;
        deinit();
        initialized = false;
    }

    void close() {
        unload();
        shutdown();
        void *handle = library.release();
        if (handle && !dynamic_library::close(handle)) {
            throw std::runtime_error(std::string("cannot close core: ") +
                                     dynamic_library::error());
        }
    }

    std::unique_ptr<void, LibraryCloser> library;
    bool initialized = false;
    bool gameLoaded = false;
    SetEnvironment setEnvironment = nullptr;
    SetVideoRefresh setVideoRefresh = nullptr;
    SetAudioSample setAudioSample = nullptr;
    SetAudioSampleBatch setAudioSampleBatch = nullptr;
    SetInputPoll setInputPoll = nullptr;
    SetInputState setInputState = nullptr;
    Init init = nullptr;
    Deinit deinit = nullptr;
    GetSystemInfo getSystemInfo = nullptr;
    LoadGame loadGame = nullptr;
    Run run = nullptr;
    UnloadGame unloadGame = nullptr;
    GetMemoryData getMemoryData = nullptr;
    GetMemorySize getMemorySize = nullptr;
    SerializeSize serializeSize = nullptr;
    Serialize serialize = nullptr;
    Unserialize unserialize = nullptr;
};

std::vector<uint8_t> readBinary(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot open ROM: " + path);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                std::istreambuf_iterator<char>());
}

void writeRgb(const std::string &path, bool ppm = false) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
        throw std::runtime_error("cannot create frame output: " + path);

    if (ppm)
        file << "P6\n" << frameWidth << ' ' << frameHeight << "\n255\n";

    for (uint32_t pixel : lastFrame) {
        const uint8_t rgb[] = {
            static_cast<uint8_t>((pixel >> 16) & 0xff),
            static_cast<uint8_t>((pixel >> 8) & 0xff),
            static_cast<uint8_t>(pixel & 0xff),
        };
        file.write(reinterpret_cast<const char *>(rgb), sizeof(rgb));
    }
    file.close();
    if (!file)
        throw std::runtime_error("failed writing frame output: " + path);
}

void writeSaveRam(const std::string &path, const uint8_t *data, size_t size) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
        throw std::runtime_error("cannot create save RAM output: " + path);
    if (data && size > 0)
        file.write(reinterpret_cast<const char *>(data), size);
    if (!file)
        throw std::runtime_error("failed writing save RAM output: " + path);
}

unsigned parseFrames(const char *value) {
    size_t consumed = 0;
    const unsigned long frames = std::stoul(value, &consumed);
    if (value[consumed] != '\0' || frames == 0 || frames > 1000000)
        throw std::runtime_error("frame count must be between 1 and 1000000");
    return static_cast<unsigned>(frames);
}

unsigned parseFrameIndex(const char *value) {
    size_t consumed = 0;
    const unsigned long frame = std::stoul(value, &consumed);
    if (value[consumed] != '\0' || frame > 1000000)
        throw std::runtime_error("frame index must be between 0 and 1000000");
    return static_cast<unsigned>(frame);
}

unsigned parseRepetitions(const char *value) {
    size_t consumed = 0;
    const unsigned long repetitions = std::stoul(value, &consumed);
    if (value[consumed] != '\0' || repetitions == 0 || repetitions > 1000)
        throw std::runtime_error("repeat count must be between 1 and 1000");
    return static_cast<unsigned>(repetitions);
}

void connectCallbacks(CoreApi &core) {
    core.setEnvironment(environmentCallback);
    core.setVideoRefresh(videoRefreshCallback);
    core.setAudioSample(nullptr);
    core.setAudioSampleBatch(audioSampleBatchCallback);
    core.setInputPoll(inputPollCallback);
    core.setInputState(inputStateCallback);
}

// Named in-memory snapshots for search drivers (for example BFS over input
// branches): snapshot a node, try one branch, restore, try the next, without
// restarting the process or writing save-state files. Slots live only in
// this process and are bounded so a runaway search fails loudly instead of
// exhausting host memory.
struct SnapshotStore {
    struct Slot {
        // Trailing zero bytes are trimmed for storage and padded back to
        // serializedSize on restore, so cores that report a fixed maximum
        // state size do not cost that maximum per slot.
        std::vector<uint8_t> state;
        size_t serializedSize = 0;
        unsigned frame = 0;
        // Runner-side state that can affect later retro_run() calls or
        // how their callbacks are interpreted, captured with the core
        // state so a replayed branch is deterministic:
        // - heldButton feeds the input-state callback;
        // - activePixelFormat decides how video frames are decoded;
        // - memoryDescriptors decide what READ_CORE_MEMORY resolves to
        //   (a branch may have switched the bank a descriptor points at);
        // - lastFrame/frameWidth/frameHeight/hasVideoFrame back the
        //   duplicate-frame path, where the core publishes no new pixels
        //   and the runner keeps showing the previous frame;
        // - video/audio frame counts and callbackError are the runner's
        //   bookkeeping for frames already published.
        // Session constants (interactive, systemDirectory) and state
        // that only exists outside interactive mode (inputEvents,
        // frameSequence capture) cannot change between snapshot and
        // restore; netpacket state is excluded by rejecting snapshots
        // in --net-worker mode.
        int heldButton = -1;
        unsigned activePixelFormat = RETRO_PIXEL_FORMAT_0RGB1555;
        std::vector<retro_memory_descriptor> memoryDescriptors;
        std::vector<uint32_t> lastFrame;
        unsigned frameWidth = 0;
        unsigned frameHeight = 0;
        bool hasVideoFrame = false;
        unsigned videoFrameCount = 0;
        size_t audioFrameCount = 0;
        std::string callbackError;

        size_t footprint() const {
            return state.size() + lastFrame.size() * sizeof(uint32_t) +
                   memoryDescriptors.size() * sizeof(retro_memory_descriptor);
        }
    };

    static constexpr size_t MAX_SLOTS = 1024;
    static constexpr size_t MAX_TOTAL_BYTES = 256 * 1024 * 1024;
    // Bound the temporary serialization buffer as well as stored slots:
    // a core reporting an absurd size must be rejected before allocating,
    // not after trimming and checking the storage total.
    static constexpr size_t MAX_SERIALIZED_BYTES = MAX_TOTAL_BYTES;

    std::map<std::string, Slot> slots;
    size_t totalBytes = 0;

    static void validateName(const std::string &name) {
        const bool valid = !name.empty() && name.size() <= 64 &&
            name.find_first_not_of(
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") ==
                std::string::npos;
        if (!valid)
            throw std::runtime_error(
                "snapshot name must be 1-64 characters of [A-Za-z0-9_.-]: " + name);
    }

    void put(const std::string &name, Slot slot) {
        validateName(name);
        const auto existing = slots.find(name);
        const size_t replaced = existing == slots.end() ? 0 : existing->second.footprint();
        if (existing == slots.end() && slots.size() >= MAX_SLOTS)
            throw std::runtime_error("snapshot slot limit reached; drop a snapshot first");
        if (slot.footprint() > MAX_TOTAL_BYTES ||
            totalBytes - replaced > MAX_TOTAL_BYTES - slot.footprint())
            throw std::runtime_error("snapshot memory limit reached; drop a snapshot first");
        totalBytes = totalBytes - replaced + slot.footprint();
        slots[name] = std::move(slot);
    }

    const Slot &get(const std::string &name) const {
        validateName(name);
        const auto found = slots.find(name);
        if (found == slots.end())
            throw std::runtime_error("unknown snapshot: " + name);
        return found->second;
    }

    void drop(const std::string &name) {
        const auto found = slots.find(name);
        if (found == slots.end()) {
            validateName(name);
            throw std::runtime_error("unknown snapshot: " + name);
        }
        totalBytes -= found->second.footprint();
        slots.erase(found);
    }
};

void runInteractive(const char *corePath, const char *romPath, const char *restorePath) {
    interactive = true;
    const auto rom = readBinary(romPath);
    const retro_game_info game{romPath, rom.data(), rom.size(), nullptr};
    CoreApi core(corePath);
    connectCallbacks(core);
    core.initialize();
    if (!core.load(&game))
        throw std::runtime_error("core rejected ROM: " + std::string(romPath));

    if (restorePath) {
        const auto saved = readBinary(restorePath);
        void *ram = core.getMemoryData(RETRO_MEMORY_SAVE_RAM);
        if (!ram || saved.size() != core.getMemorySize(RETRO_MEMORY_SAVE_RAM))
            throw std::runtime_error("restored save size does not match cartridge RAM");
        std::memcpy(ram, saved.data(), saved.size());
    }
    if (networkPlayer >= 0) {
        if (!networkCallbacks.start || !networkCallbacks.receive)
            throw std::runtime_error("core did not register a netpacket interface");
        networkCallbacks.start(static_cast<uint16_t>(networkPlayer), sendPacket, pollPackets);
        if (networkPlayer == 0 && networkCallbacks.connected && !networkCallbacks.connected(1))
            throw std::runtime_error("core refused the netpacket peer");
        if (packetWriteFailed)
            throw std::runtime_error("could not send startup netpacket");
    }

    if (networkCoreError)
        throw std::runtime_error("core reported a netpacket worker error; see core log");
    std::cout << "ready frame=0" << std::endl;
    SnapshotStore snapshots;
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream fields(line);
        std::string command, argument, extra;
        if (!(fields >> command) || command.front() == '#')
            continue;
        if (command == "quit" && !(fields >> extra))
            break;
        if (networkPlayer >= 0 && command == "receive") {
            if (!(fields >> argument) || fields >> extra)
                throw std::runtime_error("usage: receive HEX");
            stagePacket(argument);
            std::cout << "queued" << std::endl;
            continue;
        }
        if (command == "READ_CORE_MEMORY") {
            size_t address = 0;
            size_t count = 0;
            if (!(fields >> std::hex >> address >> std::dec >> count) ||
                fields >> extra || count == 0 || count > 4096)
                throw std::runtime_error("usage: READ_CORE_MEMORY HEX_ADDRESS COUNT (1-4096)");
            const uint8_t *bytes = nullptr;
            // Read only canonical contiguous ranges published by the core.
            for (const auto &descriptor : memoryDescriptors) {
                if (descriptor.ptr && !descriptor.addrspace && address >= descriptor.start &&
                    count <= descriptor.len && address - descriptor.start <= descriptor.len - count) {
                    bytes = static_cast<const uint8_t *>(descriptor.ptr) +
                            descriptor.offset + (address - descriptor.start);
                    break;
                }
            }
            std::cout << "READ_CORE_MEMORY " << std::uppercase << std::hex << address;
            if (bytes) {
                for (size_t i = 0; i < count; ++i)
                    std::cout << ' ' << std::setw(2) << std::setfill('0') << unsigned(bytes[i]);
            } else {
                std::cout << " -1";
            }
            std::cout << std::dec << std::nouppercase << std::setfill(' ') << std::endl;
            continue;
        }
        if (command == "capture" || command == "save") {
            if (!(fields >> std::quoted(argument)) || argument.empty() || fields >> extra)
                throw std::runtime_error("expected one output path");
            if (std::filesystem::exists(argument))
                throw std::runtime_error("output destination already exists: " + argument);
            if (command == "capture") {
                if (!hasVideoFrame)
                    throw std::runtime_error("step at least one frame before capture");
                writeRgb(argument, true);
                std::cout << "captured frame=" << currentFrame
                          << " width=" << frameWidth << " height=" << frameHeight << std::endl;
            } else {
                const auto *ram = static_cast<const uint8_t *>(core.getMemoryData(RETRO_MEMORY_SAVE_RAM));
                const size_t size = core.getMemorySize(RETRO_MEMORY_SAVE_RAM);
                if (!ram || size == 0)
                    throw std::runtime_error("core did not expose cartridge save RAM");
                writeSaveRam(argument, ram, size);
                std::cout << "saved bytes=" << size << std::endl;
            }
            continue;
        }

        if (command == "snapshot" || command == "restore" ||
            command == "drop-snapshot" || command == "list-snapshots") {
            // Restoring one side of a netpacket session would desynchronize
            // the peer, whose packets and state cannot be rewound from here.
            if (networkPlayer >= 0)
                throw std::runtime_error(
                    "snapshots are not available in --net-worker mode");
            if (command == "list-snapshots") {
                if (fields >> extra)
                    throw std::runtime_error("usage: list-snapshots");
                std::cout << "snapshots count=" << snapshots.slots.size()
                          << " bytes=" << snapshots.totalBytes << " names=";
                bool first = true;
                for (const auto &entry : snapshots.slots) {
                    std::cout << (first ? "" : ",") << entry.first;
                    first = false;
                }
                std::cout << std::endl;
                continue;
            }
            if (!(fields >> argument) || fields >> extra)
                throw std::runtime_error("usage: " + command + " NAME");
            if (command == "snapshot") {
                SnapshotStore::validateName(argument);
                if (!core.serializeSize || !core.serialize)
                    throw std::runtime_error("core does not export retro_serialize");
                const size_t size = core.serializeSize();
                if (size == 0)
                    throw std::runtime_error(
                        "core does not support snapshots in this mode");
                if (size > SnapshotStore::MAX_SERIALIZED_BYTES)
                    throw std::runtime_error(
                        "core serialized state exceeds snapshot size limit");
                SnapshotStore::Slot slot;
                slot.state.resize(size);
                slot.serializedSize = size;
                slot.frame = currentFrame;
                slot.heldButton = heldButton;
                slot.activePixelFormat = activePixelFormat;
                slot.memoryDescriptors = memoryDescriptors;
                slot.lastFrame = lastFrame;
                slot.frameWidth = frameWidth;
                slot.frameHeight = frameHeight;
                slot.hasVideoFrame = hasVideoFrame;
                slot.videoFrameCount = videoFrameCount;
                slot.audioFrameCount = audioFrameCount;
                slot.callbackError = callbackError;
                if (!core.serialize(slot.state.data(), slot.state.size()))
                    throw std::runtime_error("core failed to serialize snapshot");
                while (!slot.state.empty() && slot.state.back() == 0)
                    slot.state.pop_back();
                const size_t stored = slot.state.size();
                snapshots.put(argument, std::move(slot));
                std::cout << "snapshot " << argument << " frame=" << currentFrame
                          << " bytes=" << size << " stored=" << stored
                          << " slots=" << snapshots.slots.size() << std::endl;
            } else if (command == "restore") {
                if (!core.unserialize)
                    throw std::runtime_error("core does not export retro_unserialize");
                const auto &slot = snapshots.get(argument);
                std::vector<uint8_t> padded(slot.serializedSize, 0);
                std::copy(slot.state.begin(), slot.state.end(), padded.begin());
                const auto descriptorsBefore = memoryDescriptors;
                if (!core.unserialize(padded.data(), padded.size()))
                    throw std::runtime_error("core failed to restore snapshot: " + argument);
                currentFrame = slot.frame;
                heldButton = slot.heldButton;
                activePixelFormat = slot.activePixelFormat;
                // A core that republishes its memory map during
                // unserialize has already pointed the descriptors at the
                // restored state; keep those. Otherwise the descriptors
                // still describe the abandoned branch (for example a
                // switched bank), so put back the snapshot-time ones.
                const bool republished =
                    descriptorsBefore.size() != memoryDescriptors.size() ||
                    (!descriptorsBefore.empty() &&
                     std::memcmp(descriptorsBefore.data(), memoryDescriptors.data(),
                                 descriptorsBefore.size() *
                                     sizeof(retro_memory_descriptor)) != 0);
                if (!republished)
                    memoryDescriptors = slot.memoryDescriptors;
                lastFrame = slot.lastFrame;
                frameWidth = slot.frameWidth;
                frameHeight = slot.frameHeight;
                hasVideoFrame = slot.hasVideoFrame;
                videoFrameCount = slot.videoFrameCount;
                audioFrameCount = slot.audioFrameCount;
                callbackError = slot.callbackError;
                std::cout << "restored " << argument << " frame=" << currentFrame
                          << std::endl;
            } else {
                snapshots.drop(argument);
                std::cout << "dropped " << argument
                          << " slots=" << snapshots.slots.size() << std::endl;
            }
            continue;
        }

        heldButton = -1;
        if (command == "press") {
            if (!(fields >> argument))
                throw std::runtime_error("usage: press BUTTON FRAMES");
            heldButton = static_cast<int>(buttonId(argument));
        } else if (command != "step") {
            throw std::runtime_error("unknown command: " + command);
        }
        if (!(fields >> argument) || fields >> extra)
            throw std::runtime_error("expected one frame count");
        const unsigned frames = parseFrames(argument.c_str());
        if (frames > 1000000 - currentFrame)
            throw std::runtime_error("session exceeds 1000000 frames");
        for (unsigned remaining = frames; remaining > 0; --remaining) {
            const unsigned previousVideoFrames = videoFrameCount;
            if (networkPlayer >= 0) {
                pollPackets();
                if (networkCallbacks.poll)
                    networkCallbacks.poll();
            }
            core.run();
            if (networkCoreError)
                throw std::runtime_error("core reported a netpacket worker error; see core log");
            if (packetWriteFailed)
                throw std::runtime_error("could not send netpacket");
            if (!callbackError.empty())
                throw std::runtime_error(callbackError);
            if (videoFrameCount != previousVideoFrames + 1)
                throw std::runtime_error("core did not publish one video frame per run");
            ++currentFrame;
        }
        std::cout << "frame=" << currentFrame << std::endl;
    }
    if (std::cin.bad())
        throw std::runtime_error("failed reading commands");
    if (networkPlayer >= 0 && networkCallbacks.stop)
        networkCallbacks.stop();
    core.close();
}

} // namespace

int main(int argc, char **argv) {
    if (const char *configuredSystemDirectory =
            std::getenv("LOTUSGB_SYSTEM_DIRECTORY")) {
        systemDirectory = configuredSystemDirectory;
        if (!systemDirectory.empty() &&
            !std::filesystem::is_directory(systemDirectory)) {
            std::cerr << "ROM runner error: system directory does not exist: "
                      << systemDirectory << '\n';
            return 2;
        }
    }

    if (argc >= 2 && (std::strcmp(argv[1], "--interactive") == 0 ||
                      std::strcmp(argv[1], "--net-worker") == 0)) {
        const bool network = std::strcmp(argv[1], "--net-worker") == 0;
        const int expected = network ? 5 : 4;
        if (argc < expected || argc > expected + 1 ||
            (network && std::strcmp(argv[4], "0") && std::strcmp(argv[4], "1"))) {
            std::cerr << "Usage: " << argv[0] << " --interactive CORE ROM [RESTORE.srm]\n"
                      << "       " << argv[0] << " --net-worker CORE ROM PLAYER_ID [RESTORE.srm]\n";
            return 2;
        }
        if (network)
            networkPlayer = argv[4][0] - '0';
        try {
            runInteractive(argv[2], argv[3], argc > expected ? argv[expected] : nullptr);
            return 0;
        } catch (const std::exception &error) {
            std::cerr << "ROM runner error: " << error.what() << '\n';
            return 1;
        }
    }

    try {
        const char *sequencePath = std::getenv("LOTUSGB_CAPTURE_SEQUENCE");
        const char *captureStart = std::getenv("LOTUSGB_CAPTURE_START");
        const char *captureEnd = std::getenv("LOTUSGB_CAPTURE_END");
        if (sequencePath || captureStart || captureEnd) {
            if (!sequencePath || !captureStart || !captureEnd)
                throw std::runtime_error(
                    "frame capture requires LOTUSGB_CAPTURE_SEQUENCE, "
                    "LOTUSGB_CAPTURE_START, and LOTUSGB_CAPTURE_END");
            captureStartFrame = parseFrameIndex(captureStart);
            captureEndFrame = parseFrameIndex(captureEnd);
            if (captureEndFrame <= captureStartFrame)
                throw std::runtime_error(
                    "capture end must be greater than capture start");
            frameSequence.open(sequencePath, std::ios::binary | std::ios::trunc);
            if (!frameSequence)
                throw std::runtime_error(std::string("cannot create frame sequence: ") +
                                         sequencePath);
        }
    } catch (const std::exception &error) {
        std::cerr << "ROM runner error: " << error.what() << '\n';
        return 2;
    }

    unsigned repetitions = 1;
    int contentArgc = argc;
    try {
        if (argc >= 8 && std::strcmp(argv[argc - 2], "--repeat") == 0) {
            repetitions = parseRepetitions(argv[argc - 1]);
            contentArgc -= 2;
        }
    } catch (const std::exception &error) {
        std::cerr << "ROM runner error: " << error.what() << '\n';
        return 2;
    }
    if (contentArgc < 6 || contentArgc > 8) {
        std::cerr << "Usage: " << argv[0]
                  << " CORE.so ROM.gb FRAMES OUTPUT.rgb OUTPUT.srm"
                  << " [INPUT.txt [RESTORE.srm]] [--repeat COUNT]\n";
        return 2;
    }

    try {
        const unsigned frames = parseFrames(argv[3]);
        if (contentArgc >= 7) readInputScript(argv[6], frames);
        if (contentArgc == 8) {
            for (int output : {4, 5})
                if (std::filesystem::exists(argv[output]) &&
                    std::filesystem::equivalent(argv[7], argv[output]))
                    throw std::runtime_error("output must not overwrite restored save");
        }
        const std::vector<uint8_t> rom = readBinary(argv[2]);
        const std::vector<uint8_t> saved =
            contentArgc == 8 ? readBinary(argv[7]) : std::vector<uint8_t>{};

        retro_game_info game{};
        game.data = rom.data();
        game.size = rom.size();
        game.path = argv[2];
        size_t finalSaveRamSize = 0;
        for (unsigned repetition = 0; repetition < repetitions; ++repetition) {
            videoFrameCount = 0;
            audioFrameCount = 0;
            hasVideoFrame = false;
            activePixelFormat = RETRO_PIXEL_FORMAT_0RGB1555;
            callbackError.clear();
            CoreApi core(argv[1]);
            connectCallbacks(core);
            core.initialize();
            if (!core.load(&game))
                throw std::runtime_error("core rejected ROM: " + std::string(argv[2]));

            if (contentArgc == 8) {
                void *ram = core.getMemoryData(RETRO_MEMORY_SAVE_RAM);
                if (!ram || saved.size() != core.getMemorySize(RETRO_MEMORY_SAVE_RAM))
                    throw std::runtime_error("restored save size does not match cartridge RAM");
                std::memcpy(ram, saved.data(), saved.size());
            }
            for (currentFrame = 0; currentFrame < frames; ++currentFrame)
                core.run();

            if (!callbackError.empty())
                throw std::runtime_error(callbackError);
            if (!hasVideoFrame || videoFrameCount != frames)
                throw std::runtime_error("core did not publish one video frame per run");

            if (repetition + 1 == repetitions) {
                writeRgb(argv[4]);
                const size_t saveRamSize = core.getMemorySize(RETRO_MEMORY_SAVE_RAM);
                const auto *saveRam = static_cast<const uint8_t *>(
                    core.getMemoryData(RETRO_MEMORY_SAVE_RAM));
                if (saveRamSize > 0 && !saveRam)
                    throw std::runtime_error("core reported save RAM size without a buffer");
                writeSaveRam(argv[5], saveRam, saveRamSize);
                finalSaveRamSize = saveRamSize;
            }
            core.close();
            if (repetition + 1 == repetitions) {
                std::cout << "frames_requested=" << frames
                          << " video_frames=" << videoFrameCount
                          << " audio_frames=" << audioFrameCount
                          << " save_ram_bytes=" << finalSaveRamSize
                          << " width=" << WIDTH << " height=" << HEIGHT;
                if (repetitions > 1)
                    std::cout << " repetitions=" << repetitions;
                std::cout << '\n';
            }
        }
    } catch (const std::exception &error) {
        std::cerr << "ROM runner error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
