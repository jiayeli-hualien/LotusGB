// These tests use assert for both setup and verification.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "gba_test_header.hpp"
#include "libretro.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "gba_boot_rom.hpp"
#include "gba_system.hpp"

namespace NetplayTest {
LOTUSGBA::GbaSystem &system();
size_t pending();
void advanceStartupWaitToWarning();
}

namespace {

bool videoReceived = false;
unsigned videoRefreshCount = 0;
unsigned receivedWidth = 0;
unsigned receivedHeight = 0;
std::vector<uint32_t> receivedPixels;
std::vector<int16_t> receivedAudio;
enum retro_pixel_format selectedFormat = RETRO_PIXEL_FORMAT_0RGB1555;
bool acceptXrgb8888 = true;
uint16_t pressedJoypad = 0;
uint16_t secondJoypad = 0;
const retro_subsystem_info *linkSubsystem = nullptr;
const retro_netpacket_callback *netpacket = nullptr;
std::vector<std::vector<uint8_t>> sentNetpackets;
// Synthetic peer replies explicitly select a device; real client replies are replayed as-is.
void receiveStartupReply(std::vector<uint8_t> startup, int selected = -1) {
    assert(startup.size() == 36 && startup[4] == 0);
    startup[34] = selected < 0 ? startup.back() : static_cast<uint8_t>(selected);
    netpacket->receive(startup.data(), startup.size(), 1);
}
std::vector<std::string> logMessages;
std::vector<std::string> frontendMessages;
bool optionsUpdated = false;
bool extendedMessages = true;
std::string systemDirectoryPath;
std::string biosStartupMode = "Automatic";
bool biosOptionRegistered = false;
const char *linkDeviceOption = "Wireless Adapter";
bool linkDeviceOptionRegistered = false;
bool labeledOptionsRegistered = false;
unsigned optionsVersion = 0;
bool achievementsOptedOut = false;

void inputPoll() {}

void testLog(retro_log_level, const char *format, ...) {
    char message[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    logMessages.emplace_back(message);
}

size_t audioBatch(const int16_t *samples, size_t frames) {
    if (frames != 0) {
        assert(samples != nullptr);
        receivedAudio.insert(receivedAudio.end(), samples, samples + frames * 2);
    }
    return frames;
}

int16_t inputState(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port > 1 || device != RETRO_DEVICE_JOYPAD || index != 0 || id >= 16)
        return 0;
    return ((port == 0 ? pressedJoypad : secondJoypad) & (1u << id)) != 0 ? 1 : 0;
}

std::vector<uint8_t> readFile(const std::string &path) {
    std::ifstream input(path, std::ios::binary);
    assert(input.good());
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(input),
                                 std::istreambuf_iterator<char>());
}

uint32_t expectedPixelForBgr555(uint16_t color);
uint32_t expectedSolidRedPixel();
void runUntilSolidRed(unsigned additionalFrames = 16);

std::vector<uint8_t> makeFlash1mMode3Rom() {
    std::vector<uint8_t> rom = makeGbaMode3BootRom();
    constexpr char marker[] = "FLASH1M_V103";
    rom.insert(rom.end(), marker, marker + sizeof(marker) - 1);
    return rom;
}

std::vector<uint8_t> makeSaveMarkerMode3Rom(const char *marker) {
    std::vector<uint8_t> rom = makeGbaMode3BootRom();
    const size_t length = std::char_traits<char>::length(marker);
    rom.insert(rom.end(), marker, marker + length);
    return rom;
}

bool environment(unsigned command, void *data) {
    if (command == RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS) {
        achievementsOptedOut = !*static_cast<const bool *>(data);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE) {
        netpacket = static_cast<const retro_netpacket_callback *>(data);
        assert(std::string(netpacket->protocol_version) == "LotusGBA-pokemon-link-v18");
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO) {
        linkSubsystem = static_cast<const retro_subsystem_info *>(data);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION) {
        *static_cast<unsigned *>(data) = optionsVersion;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_CORE_OPTIONS) {
        const auto *options = static_cast<const retro_core_option_definition *>(data);
        assert(std::string(options[0].key) == "lotusgba_bios_mode");
        assert(std::string(options[0].default_value) == "Automatic");
        const auto &link = options[1];
        assert(std::string(link.key) == "lotusgba_link_device");
        assert(std::string(link.default_value) == "Link Cable");
        assert(std::string(link.values[0].value) == "Link Cable");
        assert(std::string(link.values[1].value) == "Wireless Adapter");
        assert(std::string(link.values[1].label) == "Wireless Adapter First");
        assert(!link.values[2].value);
        assert(!options[2].key);
        labeledOptionsRegistered = true;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_VARIABLES) {
        const auto *options = static_cast<const retro_variable *>(data);
        for (size_t index = 0; options[index].key; ++index) {
            biosOptionRegistered |=
                std::string(options[index].key) == "lotusgba_bios_mode";
            if (std::string(options[index].key) == "lotusgba_link_device") {
                assert(std::string(options[index].value) == "Link device (next Netplay peer); Link Cable|Wireless Adapter First");
                linkDeviceOptionRegistered = true;
            }
        }
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE) {
        static_cast<retro_log_callback *>(data)->log = testLog;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE) {
        *static_cast<bool *>(data) = optionsUpdated;
        optionsUpdated = false;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_MESSAGE_EXT) {
        if (!extendedMessages)
            return false;
        frontendMessages.emplace_back(static_cast<const retro_message_ext *>(data)->msg);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_MESSAGE) {
        frontendMessages.emplace_back(static_cast<const retro_message *>(data)->msg);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_VARIABLE) {
        auto *option = static_cast<retro_variable *>(data);
        if (option && option->key && std::string(option->key) == "lotusgba_link_device") {
            option->value = linkDeviceOption;
            return linkDeviceOption != nullptr;
        }
        if (option && option->key &&
            std::string(option->key) == "lotusgba_bios_mode") {
            option->value = biosStartupMode.c_str();
            return true;
        }
    }
    if (command == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY) {
        if (systemDirectoryPath.empty())
            return false;
        *static_cast<const char **>(data) = systemDirectoryPath.c_str();
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT) {
        selectedFormat = *static_cast<retro_pixel_format *>(data);
        return selectedFormat == RETRO_PIXEL_FORMAT_XRGB8888
                   ? acceptXrgb8888
                   : selectedFormat == RETRO_PIXEL_FORMAT_0RGB1555;
    }
    return false;
}

// Original ARM entry and Thumb payload. Each endpoint waits for its own
// controller, polls serial IF, then records both words and its role in SRAM.
std::vector<uint8_t> makeMultiplayerProbe(uint16_t color, uint16_t button,
                                          uint16_t outgoing, uint16_t control) {
    std::vector<uint8_t> rom(0xC0, 0);
    rom[0] = 0x2E;
    rom[3] = 0xEA; // B $080000C0
    const auto emit16 = [&rom](uint16_t word) {
        rom.push_back(static_cast<uint8_t>(word));
        rom.push_back(static_cast<uint8_t>(word >> 8));
    };
    const auto emit32 = [&emit16](uint32_t word) {
        emit16(static_cast<uint16_t>(word));
        emit16(static_cast<uint16_t>(word >> 16));
    };
    emit32(0xE59F0000); // LDR r0, [pc]
    emit32(0xE12FFF10); // BX r0
    emit32(0x080000CD); // Thumb entry
    const uint16_t code[] = {
        0x4818, 0x4919, 0x4A19, 0x800A, 0x2200, 0x8002, // Set backdrop color.
        0x4818, 0x4919, 0x4A19, 0x880B, 0x4213, 0xD1FC, // Wait for key.
        0x4A18, 0x8142, 0x2200, 0x8282, 0x4A17, 0x8102, // SEND, RCNT, SIOCNT.
        0x4D17, 0x4E18, 0x2702, // IF, save output and two rounds.
        0x8903, 0x2404, 0x4223, 0xD105, // Child skips START.
        0x2408, 0x4223, 0xD0F8, 0x2480, 0x4323, 0x8103, // Parent awaits SD.
        0x882B, 0x2480, 0x4223, 0xD0FB, 0x802C, // Poll and acknowledge IF.
        0x8803, 0x7033, 0x0A1B, 0x7073, // Store parent word as bytes.
        0x8843, 0x70B3, 0x0A1B, 0x70F3, // Store child word as bytes.
        0x8903, 0x7133, 0x3605, 0x3F01, 0xD1E3, 0xE7FE, // Role, next round.
    };
    for (uint16_t word : code)
        emit16(word);
    const uint32_t literals[] = {0x04000000, 0x05000000, color, 0x04000120,
        0x04000130, button, outgoing, control, 0x04000202, 0x0E000000};
    for (uint32_t word : literals)
        emit32(word);
    constexpr char saveMarker[] = "SRAM_V";
    rom.insert(rom.end(), saveMarker, saveMarker + sizeof(saveMarker));
    return rom;
}

void runMultiplayerBusCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t multi0 = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    constexpr uint32_t rcnt = 0x04000134;
    constexpr uint32_t irq = 0x04000202;
    GbaSystem parent(makeGbaMode3BootRom());
    {
        GbaSystem child(makeGbaMode3BootRom());
        parent.connectLinkChild(child);
        parent.write16(control, 0x6000);
        assert((parent.read16(control) & 8) == 0);
        parent.write8(control, 0x80); // Unready peer.
        assert((parent.read16(control) & 0xC0) == 0x40);
        assert((parent.read16(irq) & 0x80) == 0);

        child.write16(rcnt, 0x8000);
        child.write16(control, 0x2000);
        assert((parent.read16(control) & 8) == 0);
        child.write16(rcnt, 0);
        assert((parent.read16(control) & 0x3C) == 0x08);
        assert((child.read16(control) & 0x3C) == 0x1C);
        child.write8(control, 0xFC); // Status bits and child START are read-only.
        assert((child.read16(control) & 0xFC) == 0x1C);

        parent.write16(send, 0x4321);
        child.write16(send, 0xABCD);
        parent.write32(control, 0x43216080);
        assert((parent.read16(control) & 0xC0) == 0x80);
        assert((child.read16(control) & 0x80) == 0x80);
        assert((parent.read16(rcnt) & 1) == 0);
        assert(parent.read32(multi0) == 0xFFFFFFFF);
        assert(child.read32(multi0) == 0xFFFFFFFF);
        assert((parent.read16(irq) & 0x80) == 0);
        child.write16(send, 0x9876); // Next round's word.
        assert(parent.runLinkedFrame().success);
        for (GbaSystem *endpoint : {&parent, &child}) {
            assert(endpoint->read32(multi0) == 0xABCD4321);
            assert(endpoint->read32(multi0 + 4) == 0xFFFFFFFF);
            assert((endpoint->read16(control) & 0xC0) == 0);
            assert((endpoint->read16(rcnt) & 1) == 1);
        }
        assert((parent.read16(irq) & 0x80) != 0);
        assert((child.read16(irq) & 0x80) == 0);
        parent.write16(irq, 0x80);

        parent.write8(control, 0x80);
        child.write16(rcnt, 0x8000);
        assert((parent.read16(control) & 0xC8) == 0x40);
        assert(parent.runLinkedFrame().success);
        assert((parent.read16(irq) & 0x80) == 0);

        child.write16(rcnt, 0);
        parent.write8(control, 0x80);
        child.reset();
        assert((parent.read16(control) & 0xC8) == 0x40);
        child.write16(control, 0x2000);
        parent.write8(control, 0x80);
        assert(parent.runLinkedFrame().success);
        assert((parent.read16(control) & 0xC8) == 8);
        parent.write8(control, 0x80); // Destruction cancels an in-flight round.
    }
    assert((parent.read16(control) & 0xC8) == 0x40);
    assert(parent.runFrame().success);
}

void runMultiplayerTimingCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t expectedCycles[] = {62915, 15729, 10486, 5243};
    for (unsigned baud = 0; baud < 4; ++baud) {
        std::vector<uint8_t> rom(0xC0, 0);
        rom[0] = 0x2E;
        rom[3] = 0xEA; // ARM cartridge entry.
        const uint32_t code[] = {
            0xE59F0038, 0xE59F1030, 0xE1C010B0, // Select multiplayer.
            0xE59F2030, 0xE3A03502, 0xE5823000, // Run Timer 3 at CPU clock.
            0xE3811080, 0xE1C010B0, // Start the round.
            0xE1D010B0, 0xE3110080, 0x1AFFFFFC, // Poll SIOCNT busy.
            0xE1D230B0, 0xE3A00402, 0xE1C030B0, // Store Timer 3 in EWRAM.
            0xEAFFFFFE, 0x6000 | baud, 0x04000128, 0x0400010C,
        };
        for (uint32_t word : code)
            for (unsigned byte = 0; byte < 4; ++byte)
                rom.push_back(static_cast<uint8_t>(word >> (8 * byte)));
        GbaSystem parent(std::move(rom));
        GbaSystem child(makeGbaMode3BootRom());
        parent.connectLinkChild(child);
        child.write16(0x04000128, 0x2000);
        assert(parent.runLinkedFrame().success);
        const uint16_t measured = parent.read16(0x02000000);
        // Includes the instructions before START and after the last busy read.
        assert(measured >= expectedCycles[baud] && measured < expectedCycles[baud] + 64);
    }
}

void runRemoteMultiplayerLinkCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t multi0 = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    constexpr uint32_t irq = 0x04000202;
    GbaSystem parent(makeGbaMode3BootRom());
    GbaSystem child(makeGbaMode3BootRom());
    parent.configureRemoteMultiplayerLink(
        false, true,
        [&child](uint32_t sequence, uint16_t word, uint8_t baudIndex, uint64_t) {
            assert(baudIndex == 3);
            assert(child.receiveRemoteMultiplayerStart(sequence, word,
                                                       baudIndex));
        },
        {},
        [&child](bool ready) { child.setRemoteMultiplayerReady(ready); });
    child.configureRemoteMultiplayerLink(
        true, true, {},
        [&parent](uint32_t sequence, uint16_t word) {
            assert(parent.receiveRemoteMultiplayerWord(sequence, word));
        },
        [&parent](bool ready) { parent.setRemoteMultiplayerReady(ready); });

    parent.write16(control, 0x2000);
    child.write16(control, 0x2001);
    assert((parent.read16(control) & 0x08) != 0);
    assert((child.read16(control) & 0x08) != 0);
    assert((parent.read16(control) & 0x10) == 0);
    assert((child.read16(control) & 0x10) != 0);
    // Emerald's CheckMasterOrSlave tests SI/SD in SIOCNT and requires ID 0
    // with SD high to recognize the master.
    constexpr uint16_t sioMultiSiSd = 0x000C;
    constexpr uint16_t sioMultiSd = 0x0008;
    constexpr uint16_t sioMultiId = 0x0030;
    const auto isEmeraldMaster = [](uint16_t status) {
        return (status & sioMultiSiSd) == sioMultiSd &&
            (status & sioMultiId) == 0;
    };
    assert(isEmeraldMaster(parent.read16(control)));
    assert(!isEmeraldMaster(child.read16(control)));
    assert((child.read16(control) & 0x0004) != 0); // SI identifies the slave.

    parent.write16(send, 0x1234);
    child.write16(send, 0xABCD);
    parent.write16(control, 0x6083);
    assert((parent.read16(control) & 0x80) != 0);
    assert((child.read16(control) & 0x80) == 0);
    assert(parent.runFrame().success);
    assert(child.runFrame().success);
    assert(parent.read32(multi0) == 0xABCD1234);
    assert(child.read32(multi0) == 0xABCD1234);
    assert((parent.read16(control) & 0x80) == 0);
    assert((child.read16(control) & 0x80) == 0);
    assert((parent.read16(irq) & 0x80) != 0);
    assert((child.read16(irq) & 0x80) == 0);

    // The Pokémon link protocol repeatedly elects and checks the same parent.
    // Keep the simulated role/ready lines stable after one completed round,
    // then prove the next SIO start can complete on independently advanced
    // endpoint clocks too.
    const auto assertRolesReadyAndIdle = [&] {
        assert((parent.read16(control) & 0x3C) == 0x08);
        assert((child.read16(control) & 0x3C) == 0x1C);
        assert((parent.read16(0x04000134) & 0x0F) == 0x0B);
        assert((child.read16(0x04000134) & 0x0F) == 0x0F);
    };
    assertRolesReadyAndIdle();
    parent.write16(send, 0x5678);
    child.write16(send, 0xDCBA);
    parent.write16(control, 0x6083);
    assert(parent.runFrame().success);
    assert(child.runFrame().success);
    assert(parent.read32(multi0) == 0xDCBA5678);
    assert(child.read32(multi0) == 0xDCBA5678);
    assert((parent.read16(control) & 0x80) == 0);
    assert((child.read16(control) & 0x80) == 0);
    assertRolesReadyAndIdle();

    assert(!child.receiveRemoteMultiplayerStart(4, 0xFFFF, 3));
    assert((child.read16(control) & 0x40) != 0);
}

void runRemoteBufferedEmeraldLinkCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    constexpr uint32_t irqEnable = 0x04000200;
    constexpr uint32_t irqFlags = 0x04000202;

    GbaSystem parent(makeGbaMode3BootRom());
    GbaSystem child(makeGbaMode3BootRom());
    std::vector<GbaSystem::MultiplayerDataWords> parentBlocks;
    std::vector<GbaSystem::MultiplayerDataWords> childBlocks;
    std::vector<uint16_t> parentChecksums;
    std::vector<uint16_t> childChecksums;

    parent.configureRemoteMultiplayerLink(
        false, true,
        [&child](uint32_t sequence, uint16_t word, uint8_t baud,
                 uint64_t elapsed) {
            assert(child.receiveRemoteMultiplayerStart(sequence, word, baud,
                                                        elapsed));
        },
        {},
        [&child](bool ready) { child.setRemoteMultiplayerReady(ready); },
        [&child](uint64_t frame) {
            assert(child.receiveRemoteMultiplayerFrame(frame));
        }, {},
        [&child, &parentBlocks, &parentChecksums](
            uint32_t sequence, const GbaSystem::MultiplayerDataWords &words,
            uint16_t checksum) {
            parentBlocks.push_back(words);
            parentChecksums.push_back(checksum);
            assert(child.receiveRemoteMultiplayerDataBlock(sequence, words,
                                                           checksum));
            return true;
        });
    child.configureRemoteMultiplayerLink(
        true, true, {},
        [&parent](uint32_t sequence, uint16_t word) {
            assert(parent.receiveRemoteMultiplayerWord(sequence, word));
        },
        [&parent](bool ready) { parent.setRemoteMultiplayerReady(ready); },
        [&parent](uint64_t frame) {
            assert(parent.receiveRemoteMultiplayerFrame(frame));
        }, {},
        [&parent, &childBlocks, &childChecksums](
            uint32_t sequence, const GbaSystem::MultiplayerDataWords &words,
            uint16_t checksum) {
            childBlocks.push_back(words);
            childChecksums.push_back(checksum);
            assert(parent.receiveRemoteMultiplayerDataBlock(sequence, words,
                                                           checksum));
            return true;
        });
    parent.setRemoteMultiplayerBufferedProtocol(true);
    child.setRemoteMultiplayerBufferedProtocol(true);
    parent.setRemoteMultiplayerEventPump([] {});
    child.setRemoteMultiplayerEventPump([] {});

    parent.write16(control, 0x2000);
    child.write16(control, 0x6001);
    parent.write16(send, 0x8FFF);
    child.write16(send, 0xB9A0);
    parent.write16(irqEnable, 0x0080);
    child.write16(irqEnable, 0x0080);
    parent.write16(control, 0x6083);
    assert(parent.runFrame().success); // Stops at the raw handshake reply.
    assert(child.runFrame().success);  // Completes raw handshake and switches.
    assert(parent.runFrame().success); // Consumes the handshake reply/switches.
    assert(parent.remoteMultiplayerBufferedProtocolActive());
    assert(child.remoteMultiplayerBufferedProtocolActive());

    parent.write16(send, 0);
    child.write16(send, 0);
    const uint64_t childTransfersBefore = child.remoteSioTransferCount();
    for (unsigned phase = 0; phase < 9; ++phase) {
        // This fixture has no serial callback. Publish each next word just as
        // the guest's DoSend would, after consuming the previous result.
        child.write16(send, 0);
        const auto before = child.remoteSioTransferCount();
        for (unsigned frame = 0; frame < 3 && child.remoteSioTransferCount() == before; ++frame)
            assert(child.runFrame().success);
        assert(child.remoteSioTransferCount() == before + 1);
    }
    assert(child.remoteSioTransferCount() == childTransfersBefore + 9);
    assert((child.read16(irqFlags) & 0x0080) != 0);
    assert((child.read16(control) & 0x40) == 0);
    assert(childBlocks.empty()); // Local idle IRQ groups are not network messages.

    const GbaSystem::MultiplayerDataWords outgoing =
        {1, 2, 3, 4, 5, 6, 7, 8};
    const uint16_t expectedChecksum = 36;
    const std::array<uint16_t, 9> transferWords =
        {0, 1, 2, 3, 4, 5, 6, 7, 8};
    const uint64_t childFrameCountBeforeParentStream = child.remoteFrameCount();
    const uint64_t parentFrameCountBeforeStream = parent.remoteFrameCount();
    for (uint16_t word : transferWords) {
        parent.write16(send, word);
        parent.write16(control, 0x6083);
        const auto parentFrame = parent.runFrame();
        assert(parentFrame.success);
        assert(parentFrame.cycles >= GbaSystem::CYCLES_PER_FRAME);
        assert((parent.read16(control) & 0x80) == 0);
    }
    assert(child.remoteFrameCount() == childFrameCountBeforeParentStream);
    assert(parent.remoteFrameCount() >= parentFrameCountBeforeStream + 9);
    assert(!parentBlocks.empty());
    assert(parentBlocks.back() == outgoing);
    assert(parentChecksums.back() == expectedChecksum);
    assert((parent.read16(control) & 0x40) == 0);
    assert((child.read16(control) & 0x40) == 0);

    GbaSystem invalid(makeGbaMode3BootRom());
    invalid.configureRemoteMultiplayerLink(false, true, {}, {}, {}, {}, {});
    invalid.setRemoteMultiplayerBufferedProtocol(true);
    invalid.write16(control, 0x2000);
    GbaSystem::MultiplayerDataWords corrupt = outgoing;
    assert(!invalid.receiveRemoteMultiplayerDataBlock(1, corrupt, 35));
    assert((invalid.read16(control) & 0x40) != 0);
}

void runRemoteBufferedPredictedHandshakeCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    constexpr uint32_t multi0 = 0x04000120;

    GbaSystem parent(makeGbaMode3BootRom());
    GbaSystem child(makeGbaMode3BootRom());
    uint32_t parentSequence = 0;
    parent.configureRemoteMultiplayerLink(
        false, true,
        [&child, &parentSequence](uint32_t sequence, uint16_t word,
                                  uint8_t baud, uint64_t elapsed) {
            parentSequence = sequence;
            assert(child.receiveRemoteMultiplayerStart(sequence, word, baud,
                                                        elapsed));
        },
        {}, {}, {},
        [](uint32_t, uint16_t localWord) -> std::optional<uint16_t> {
            if (localWord == 0x8FFF)
                return 0xB9A0;
            return std::nullopt;
        });
    child.configureRemoteMultiplayerLink(
        true, true, {},
        [&parent](uint32_t sequence, uint16_t word) {
            assert(parent.receiveRemoteMultiplayerWord(sequence, word));
        }, {}, {});
    parent.setRemoteMultiplayerBufferedProtocol(true);
    child.setRemoteMultiplayerBufferedProtocol(true);
    parent.setRemoteMultiplayerReady(true);
    child.setRemoteMultiplayerReady(true);
    parent.setRemoteMultiplayerEventPump([] {});
    child.setRemoteMultiplayerEventPump([] {});

    parent.write16(control, 0x2000);
    child.write16(control, 0x6001);
    parent.write16(send, 0x8FFF);
    child.write16(send, 0xB9A0);
    parent.write16(control, 0x6083);

    // The parent finishes its local serial transaction before the child has
    // run the queued transfer or supplied its real word.
    assert(parent.runFrame().success);
    assert(parentSequence == 1);
    assert((parent.read16(control) & 0x80) == 0);
    assert(parent.read32(multi0) == 0xB9A08FFF);
    assert(parent.remoteMultiplayerBufferedProtocolActive());

    const GbaSystem::MultiplayerDataWords earlyBlock =
        {0x1234, 2, 3, 4, 5, 6, 7, 8};
    assert(child.receiveRemoteMultiplayerDataBlock(
        1, earlyBlock, 0x1257));

    // The child's real response arrives later, validates the prediction, and
    // activates the same buffered phase on the child. A block sent just after
    // the predicted handoff remains queued until that local transition.
    assert(child.runFrame().success);
    assert(child.remoteMultiplayerBufferedProtocolActive());
    assert(parent.remoteMultiplayerBufferedProtocolActive());
    assert((parent.read16(control) & 0x40) == 0);
    assert((child.read16(control) & 0x40) == 0);

    const uint64_t beforePrefetchedGroup = child.remoteSioTransferCount();
    child.write16(send, 0);
    for (unsigned frame = 0; frame < 3 &&
         child.remoteSioTransferCount() == beforePrefetchedGroup; ++frame)
        assert(child.runFrame().success);
    assert(child.remoteSioTransferCount() == beforePrefetchedGroup + 1);
    assert(child.read16(multi0) == 0); // Initial guest checksum phase.

    child.write16(send, 0);
    for (unsigned frame = 0; frame < 3 &&
         child.remoteSioTransferCount() == beforePrefetchedGroup + 1; ++frame)
        assert(child.runFrame().success);
    assert(child.remoteSioTransferCount() == beforePrefetchedGroup + 2);
    assert(child.read16(multi0) == earlyBlock[0]);
}

void runLocalMultiplayerProbeRomCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr size_t saveSize = 32 * 1024;
    const auto parentSave = std::make_shared<std::vector<uint8_t>>(saveSize, 0);
    const auto childSave = std::make_shared<std::vector<uint8_t>>(saveSize, 0);
    GbaSystem parent(makeMultiplayerProbe(0x001F, 1, 0x1234, 0x6003), {},
                     parentSave);
    GbaSystem child(makeMultiplayerProbe(0x7C00, 2, 0xABCD, 0x6003), {},
                    childSave);
    parent.connectLinkChild(child);

    parent.setPressedButtons(1);
    child.setPressedButtons(2);
    for (unsigned frame = 0; frame < 120; ++frame) {
        if (frame != 0) {
            parent.setPressedButtons(0);
            child.setPressedButtons(0);
        }
        if (!parent.runLinkedFrame().success)
            throw std::runtime_error(parent.fault().empty() ? child.fault()
                                                            : parent.fault());
    }

    // The homebrew probe waits for each local controller, performs two
    // multiplayer transfers, and writes both received words plus its role to
    // SRAM. This exercises guest SIO writes, completion, and IRQ handling.
    const uint8_t parentResult[] = {0x34, 0x12, 0xCD, 0xAB, 0x0B};
    const uint8_t childResult[] = {0x34, 0x12, 0xCD, 0xAB, 0x1F};
    assert(std::equal(std::begin(parentResult), std::end(parentResult),
                      parentSave->begin()));
    assert(std::equal(std::begin(childResult), std::end(childResult),
                      childSave->begin()));
    assert((parent.read16(0x04000128) & 0x3C) == 0x08);
    assert((child.read16(0x04000128) & 0x3C) == 0x1C);
}

void runRemoteMultiplayerProbeRomLatencyCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t control = 0x04000128;
    constexpr size_t saveSize = 32 * 1024;
    constexpr uint8_t parentResult[] = {0x34, 0x12, 0xCD, 0xAB, 0x0B};
    constexpr uint8_t childResult[] = {0x34, 0x12, 0xCD, 0xAB, 0x1F};

    struct Event {
        enum class Type { Ready, Start, Word, Frame } type;
        unsigned dueFrame;
        bool ready = false;
        bool toParent = false;
        uint32_t sequence = 0;
        uint16_t word = 0;
        uint8_t baud = 0;
        uint64_t frame = 0;
        uint64_t startCycle = 0;
    };

    // Three frames each way is about 100 ms RTT; six is about 200 ms RTT.
    for (const unsigned oneWayDelayFrames : {0u, 3u, 6u}) {
        const auto parentSave =
            std::make_shared<std::vector<uint8_t>>(saveSize, 0);
        const auto childSave =
            std::make_shared<std::vector<uint8_t>>(saveSize, 0);
        GbaSystem parent(
            makeMultiplayerProbe(0x001F, 1, 0x1234, 0x6003), {}, parentSave);
        GbaSystem child(
            makeMultiplayerProbe(0x7C00, 2, 0xABCD, 0x6003), {}, childSave);

        unsigned frame = 0;
        unsigned starts = 0;
        unsigned replies = 0;
        std::deque<Event> packets;
        const auto queuePacket = [&](Event event) {
            event.dueFrame = frame + oneWayDelayFrames;
            packets.push_back(event);
        };
        parent.configureRemoteMultiplayerLink(
            false, true,
            [&](uint32_t sequence, uint16_t word, uint8_t baud,
                uint64_t elapsedCycles) {
                ++starts;
                Event event{Event::Type::Start, 0, false, false,
                            sequence, word, baud};
                event.startCycle = elapsedCycles;
                queuePacket(event);
            }, {},
            [&](bool ready) {
                Event event{Event::Type::Ready, 0, ready, false};
                event.frame = parent.remoteFrameCount();
                queuePacket(event);
            },
            [&](uint64_t progress) {
                Event event{Event::Type::Frame, 0, false, false};
                event.frame = progress;
                queuePacket(event);
            });
        child.configureRemoteMultiplayerLink(
            true, true, {},
            [&](uint32_t sequence, uint16_t word) {
                ++replies;
                queuePacket({Event::Type::Word, 0, false, false,
                             sequence, word});
            },
            [&](bool ready) {
                Event event{Event::Type::Ready, 0, ready, true};
                event.frame = child.remoteFrameCount();
                queuePacket(event);
            },
            [&](uint64_t progress) {
                Event event{Event::Type::Frame, 0, false, true};
                event.frame = progress;
                queuePacket(event);
            });

        const auto deliver = [&](bool toChild) {
            for (auto packet = packets.begin(); packet != packets.end();) {
                const bool packetToChild =
                    packet->type == Event::Type::Start ||
                    ((packet->type == Event::Type::Ready ||
                      packet->type == Event::Type::Frame) &&
                     !packet->toParent);
                if (packet->dueFrame > frame || packetToChild != toChild) {
                    ++packet;
                    continue;
                }
                const Event event = *packet;
                packet = packets.erase(packet);
                switch (event.type) {
                case Event::Type::Ready:
                    (event.toParent ? parent : child)
                        .setRemoteMultiplayerReady(event.ready, event.frame);
                    break;
                case Event::Type::Start:
                    assert(child.receiveRemoteMultiplayerStart(
                        event.sequence, event.word, event.baud,
                        event.startCycle));
                    break;
                case Event::Type::Word:
                    assert(parent.receiveRemoteMultiplayerWord(
                        event.sequence, event.word));
                    break;
                case Event::Type::Frame:
                    assert((toChild ? child : parent)
                               .receiveRemoteMultiplayerFrame(event.frame));
                    break;
                }
            }
        };

        bool completed = false;
        for (frame = 1; frame <= 1200 && !completed; ++frame) {
            parent.setPressedButtons(frame == 1 ? 1 : 0);
            child.setPressedButtons(frame == 1 ? 2 : 0);
            assert(parent.runFrame().success);
            deliver(true);
            assert(child.runFrame().success);
            deliver(false);
            completed = starts == 2 && replies == 2 &&
                std::equal(std::begin(parentResult), std::end(parentResult),
                           parentSave->begin()) &&
                std::equal(std::begin(childResult), std::end(childResult),
                           childSave->begin());
        }

        if (!completed) {
            std::cerr << "remote latency probe stalled: delay="
                      << oneWayDelayFrames << " frame=" << frame
                      << " starts=" << starts << " replies=" << replies
                      << " parentFrames=" << parent.remoteFrameCount()
                      << " childFrames=" << child.remoteFrameCount()
                      << " parentCycles=" << parent.emulatedCycles()
                      << " childCycles=" << child.emulatedCycles()
                      << " queued=" << packets.size() << '\n';
        }
        assert(completed);
        assert(starts == 2 && replies == 2);
        assert((parent.read16(control) & 0x40) == 0);
        assert((child.read16(control) & 0x40) == 0);
    }
}

void runRemoteMultiplayerLatencyCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t multi0 = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    for (const unsigned oneWayDelayFrames : {6u, 12u}) {
        GbaSystem parent(makeGbaMode3BootRom());
        GbaSystem child(makeGbaMode3BootRom());
        uint32_t starts = 0;
        uint32_t words = 0;
        uint32_t parentSequence = 0;
        uint16_t parentWord = 0;
        uint16_t childWord = 0;
        uint8_t baudIndex = 0;
        uint64_t parentStartCycle = 0;
        parent.configureRemoteMultiplayerLink(
            false, true,
            [&](uint32_t sequence, uint16_t word, uint8_t baud,
                uint64_t elapsedCycles) {
                ++starts;
                parentSequence = sequence;
                parentWord = word;
                baudIndex = baud;
                parentStartCycle = elapsedCycles;
            },
            {},
            [&child](bool ready) { child.setRemoteMultiplayerReady(ready); });
        child.configureRemoteMultiplayerLink(
            true, true, {},
            [&](uint32_t sequence, uint16_t word) {
                ++words;
                assert(sequence == words);
                childWord = word;
            },
            [&parent](bool ready) { parent.setRemoteMultiplayerReady(ready); });

        parent.write16(control, 0x2000);
        child.write16(control, 0x2001);
        parent.write16(send, 0x1234);
        child.write16(send, 0xABCD);
        parent.write16(control, 0x6083);
        assert(starts == 1 && parentSequence == 1 && parentWord == 0x1234);
        assert(baudIndex == 3);

        // The parent stops at the end of the local SIO duration while the
        // transfer packet is in transit. Let the child's independent clock
        // advance several frames before delivering the start event.
        for (unsigned frame = 0; frame < oneWayDelayFrames; ++frame)
            assert(parent.runFrame().success);
        assert((parent.read16(control) & 0x80) != 0);
        const uint64_t childBeforeStart = child.emulatedCycles();
        for (unsigned frame = 0; frame < oneWayDelayFrames; ++frame)
            assert(child.runFrame().success);
        assert(child.emulatedCycles() > childBeforeStart);
        assert(child.receiveRemoteMultiplayerStart(parentSequence, parentWord,
                                                  baudIndex, parentStartCycle));
        assert(words == 0);
        assert(child.runFrame().success);
        assert(words == 1 && childWord == 0xABCD);
        assert((child.read16(control) & 0x80) == 0);

        // The parent has reached its transfer boundary and waits for the
        // child's reply; receiving it lets the same frame continue.
        assert((parent.read16(control) & 0x80) != 0);
        assert(parent.receiveRemoteMultiplayerWord(parentSequence, childWord));
        assert((parent.read16(control) & 0x80) == 0);
        assert(parent.read32(multi0) == 0xABCD1234);
        assert(child.read32(multi0) == 0xABCD1234);
        assert(child.emulatedCycles() > parent.emulatedCycles());

    }
}

void runRemoteMultiplayerWaitCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t multi0 = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    constexpr uint32_t keyInput = 0x04000130;

    GbaSystem parent(makeGbaMode3BootRom());
    uint32_t sequence = 0;
    parent.configureRemoteMultiplayerLink(
        false, true,
        [&sequence](uint32_t nextSequence, uint16_t, uint8_t, uint64_t) {
            sequence = nextSequence;
        }, {}, {});
    parent.write16(control, 0x2000);
    parent.setRemoteMultiplayerReady(true);
    parent.write16(send, 0x1234);
    parent.write16(control, 0x6083);
    assert(sequence == 1);

    for (unsigned frame = 0; frame < 3; ++frame) {
        const auto pendingFrame = parent.runFrame();
        assert(pendingFrame.success &&
               pendingFrame.cycles >= GbaSystem::CYCLES_PER_FRAME);
    }
    const uint64_t stalledCycles = parent.emulatedCycles();
    const auto stalledFrame = parent.runFrame();
    assert(stalledFrame.success);
    assert(stalledFrame.cycles == 0);
    assert(parent.emulatedCycles() == stalledCycles);
    parent.setPressedButtons(1);
    assert((parent.read16(keyInput) & 1) == 0);
    parent.setPressedButtons(0);
    assert((parent.read16(keyInput) & 1) == 0);

    assert(parent.receiveRemoteMultiplayerWord(sequence, 0xABCD));
    assert(parent.receiveRemoteMultiplayerFrame(1));
    const auto resumedFrame = parent.runFrame();
    assert(resumedFrame.success);
    assert(resumedFrame.cycles >= GbaSystem::CYCLES_PER_FRAME);
    assert(parent.read32(multi0) == 0xABCD1234);
    assert((parent.read16(keyInput) & 1) == 1);
}

void runRemoteFramePacingCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    constexpr uint32_t multi0 = 0x04000120;
    GbaSystem parent(makeGbaMode3BootRom());
    GbaSystem child(makeGbaMode3BootRom());
    uint32_t sequence = 0;
    uint16_t parentWord = 0;
    uint8_t baud = 0;
    uint16_t childWord = 0;
    uint64_t parentStartCycle = 0;
    parent.configureRemoteMultiplayerLink(
        false, true,
        [&](uint32_t next, uint16_t word, uint8_t baudIndex,
            uint64_t elapsedCycles) {
            sequence = next;
            parentWord = word;
            baud = baudIndex;
            parentStartCycle = elapsedCycles;
        }, {},
        [&](bool ready) {
            child.setRemoteMultiplayerReady(ready, parent.remoteFrameCount());
        },
        [&](uint64_t frame) {
            assert(child.receiveRemoteMultiplayerFrame(frame));
        });
    child.configureRemoteMultiplayerLink(
        true, true, {},
        [&](uint32_t, uint16_t word) { childWord = word; },
        [&](bool ready) {
            parent.setRemoteMultiplayerReady(ready, child.remoteFrameCount());
        },
        [&](uint64_t frame) {
            assert(parent.receiveRemoteMultiplayerFrame(frame));
        });

    parent.write16(control, 0x2000);
    child.write16(control, 0x2001);
    for (unsigned frame = 0; frame < 6; ++frame)
        assert(parent.runFrame().cycles != 0);
    assert(parent.remoteFrameCount() == 6);
    assert(child.remoteFrameCount() == 0);

    // The remote master may be several frames ahead while no SIO transfer is
    // active. The virtual cable only paces the pair after link traffic starts.
    parent.write16(send, 0x1234);
    parent.write16(control, 0x6083);
    assert(sequence == 1 && parentWord == 0x1234 && baud == 3);
    for (unsigned frame = 0; frame < 3; ++frame) {
        const auto pendingFrame = parent.runFrame();
        assert(pendingFrame.success &&
               pendingFrame.cycles >= GbaSystem::CYCLES_PER_FRAME);
    }
    assert(parent.remoteFrameCount() == 9);
    const uint64_t parentCycles = parent.emulatedCycles();
    const auto pacedParent = parent.runFrame();
    assert(pacedParent.success && pacedParent.cycles == 0);
    assert(parent.emulatedCycles() == parentCycles);

    parent.setPressedButtons(1);
    assert((parent.read16(0x04000130) & 1) == 0);
    parent.setPressedButtons(0);
    assert((parent.read16(0x04000130) & 1) == 0);

    assert(child.receiveRemoteMultiplayerStart(sequence, parentWord, baud,
                                               parentStartCycle));
    child.write16(send, 0xABCD);
    for (unsigned frame = 0; frame < 8 && childWord == 0; ++frame)
        assert(child.runFrame().cycles != 0);
    assert(childWord == 0xABCD);
    assert(child.remoteFrameCount() >= 1);

    assert(parent.receiveRemoteMultiplayerWord(sequence, childWord));
    assert(parent.runFrame().success);
    assert(parent.remoteFrameCount() == 10);
    assert((parent.read16(0x04000130) & 1) == 1);
    // The child may have advanced its independent clock to the timestamped
    // start while the parent was waiting for the reply, so the parent is
    // allowed to resume here if it is now behind the bounded frame window.
    assert(parent.runFrame().success);
    assert(parent.read32(multi0) == 0xABCD1234);
    assert(child.read32(multi0) == 0xABCD1234);
    assert((parent.read16(control) & 0x40) == 0);
    assert((child.read16(control) & 0x40) == 0);
}

void runRemoteSioPredictionCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t multi0 = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    constexpr uint32_t irq = 0x04000202;

    GbaSystem system(makeGbaMode3BootRom());
    uint32_t sequence = 0;
    system.configureRemoteMultiplayerLink(
        false, true,
        [&](uint32_t next, uint16_t, uint8_t, uint64_t) {
            sequence = next;
        }, {}, {}, {},
        [](uint32_t, uint16_t localWord) -> std::optional<uint16_t> {
            if (localWord == 0xB9A0)
                return 0xB9A0;
            return std::nullopt;
        });
    system.write16(control, 0x2000);
    system.setRemoteMultiplayerReady(true, 0);
    assert(system.receiveRemoteMultiplayerFrame(0));
    system.write16(send, 0xB9A0);
    system.write16(control, 0x6083);
    assert(sequence == 1);
    assert(system.runFrame().success);
    assert((system.read16(control) & 0x80) == 0);
    assert(system.read32(multi0) == 0xB9A0B9A0);
    assert((system.read16(irq) & 0x80) != 0);
    for (unsigned frame = 0; frame < 4; ++frame) {
        const auto nextFrame = system.runFrame();
        assert(nextFrame.success && nextFrame.cycles != 0);
    }
    assert(system.remoteFrameCount() == 5);

    // The late network word is only discarded after it confirms the exact
    // predicted value. A different peer word is surfaced as an SIO error.
    assert(system.receiveRemoteMultiplayerWord(sequence, 0xB9A0));
    system.write16(send, 0xB9A0);
    system.write16(control, 0x6083);
    assert(system.runFrame().success);
    assert(!system.receiveRemoteMultiplayerWord(sequence, 0x2222));
    assert(system.remoteWordRejection().find("reason=prediction_mismatch") != std::string::npos);
    assert(system.remoteWordRejection().find("word=2222") != std::string::npos);
    assert((system.read16(control) & 0x40) != 0);
}

void runRemoteSioEventPumpCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t multi0 = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;

    GbaSystem system(makeGbaMode3BootRom());
    uint32_t sequence = 0;
    unsigned polls = 0;
    system.configureRemoteMultiplayerLink(
        false, true,
        [&sequence](uint32_t next, uint16_t, uint8_t, uint64_t) {
            sequence = next;
        }, {}, {}, {});
    system.setRemoteMultiplayerEventPump([&] {
        ++polls;
        assert((system.read16(control) & 0x80) != 0);
        assert(system.receiveRemoteMultiplayerWord(sequence, 0xABCD));
    });
    system.write16(control, 0x2000);
    system.setRemoteMultiplayerReady(true, 0);
    assert(system.receiveRemoteMultiplayerFrame(0));
    system.write16(send, 0x1234);
    system.write16(control, 0x6083);
    assert(sequence == 1);

    const auto completedFrame = system.runFrame();
    assert(completedFrame.success);
    assert(completedFrame.cycles >= GbaSystem::CYCLES_PER_FRAME);
    assert(polls == 1);
    assert(system.remoteFrameCount() == 1);
    assert((system.read16(control) & 0x80) == 0);
    assert(system.read32(multi0) == 0xABCD1234);

    GbaSystem waiting(makeGbaMode3BootRom());
    uint32_t waitingSequence = 0;
    unsigned waitingPolls = 0;
    waiting.configureRemoteMultiplayerLink(
        false, true,
        [&waitingSequence](uint32_t next, uint16_t, uint8_t, uint64_t) {
            waitingSequence = next;
        }, {}, {}, {});
    waiting.setRemoteMultiplayerEventPump([&] { ++waitingPolls; });
    waiting.write16(control, 0x2000);
    waiting.setRemoteMultiplayerReady(true, 0);
    assert(waiting.receiveRemoteMultiplayerFrame(0));
    waiting.write16(send, 0x1234);
    waiting.write16(control, 0x6083);

    using namespace std::chrono_literals;
    using Clock = GbaSystem::RemoteWaitClock::Clock;
    Clock::time_point now{};
    const GbaSystem::RemoteWaitClock clock{
        [&] { return now; },
        [&](Clock::duration delay) {
            assert(delay > 0us && delay <= 100us);
            now += delay;
        }};
    const auto stalledFrame = waiting.runFrameWithRemoteWaitClock(clock);
    assert(stalledFrame.success);
    assert(stalledFrame.cycles > 0 &&
           stalledFrame.cycles < GbaSystem::CYCLES_PER_FRAME);
    assert(waitingPolls == 20);
    assert(now.time_since_epoch() == 2ms);
    assert(waiting.remoteFrameCount() == 0);
    assert((waiting.read16(control) & 0x80) != 0);

    // A new frontend call replenishes the budget even on a stalled guest
    // frame. Spend 400 us polling and 50 us in the callback, then start
    // another transfer. Only 1550 us remain, including a final 50 us sleep.
    waitingPolls = 0;
    waiting.setRemoteMultiplayerEventPump([&] {
        if (++waitingPolls == 5) {
            now += 50us;
            assert(waiting.receiveRemoteMultiplayerWord(waitingSequence, 0xABCD));
            waiting.write16(control, 0x6083);
        }
    });
    const auto secondStall = waiting.runFrameWithRemoteWaitClock(clock);
    assert(secondStall.success && secondStall.cycles > 0);
    assert(waitingSequence == 2);
    assert(waitingPolls == 5 + 16);
    assert(now.time_since_epoch() == 4ms);
    assert(waiting.remoteFrameCount() == 0);
    assert((waiting.read16(control) & 0x80) != 0);
    assert(waiting.receiveRemoteMultiplayerWord(waitingSequence, 0xABCD));
    assert(waiting.runFrame().success);
    assert(waiting.remoteFrameCount() == 1);
    assert((waiting.read16(control) & 0x80) == 0);
    assert(waiting.read32(multi0) == 0xABCD1234);

    // A reply arriving a few polls into the bounded wait completes the
    // transfer inside the same frontend frame instead of costing a whole
    // extra frame (the Issue #105 quantization).
    GbaSystem delayed(makeGbaMode3BootRom());
    uint32_t delayedSequence = 0;
    unsigned delayedPolls = 0;
    delayed.configureRemoteMultiplayerLink(
        false, true,
        [&delayedSequence](uint32_t next, uint16_t, uint8_t, uint64_t) {
            delayedSequence = next;
        }, {}, {}, {});
    delayed.setRemoteMultiplayerEventPump([&] {
        if (++delayedPolls == 5)
            assert(delayed.receiveRemoteMultiplayerWord(delayedSequence,
                                                        0xABCD));
    });
    delayed.write16(control, 0x2000);
    delayed.setRemoteMultiplayerReady(true, 0);
    assert(delayed.receiveRemoteMultiplayerFrame(0));
    delayed.write16(send, 0x1234);
    delayed.write16(control, 0x6083);
    const auto before = now;
    const auto delayedFrame = delayed.runFrameWithRemoteWaitClock(clock);
    assert(now - before == 400us);
    assert(delayedFrame.success);
    assert(delayedFrame.cycles >= GbaSystem::CYCLES_PER_FRAME);
    assert(delayedPolls == 5);
    assert(delayed.remoteFrameCount() == 1);
    assert((delayed.read16(control) & 0x80) == 0);
    assert(delayed.read32(multi0) == 0xABCD1234);
}

void runRemoteSioQueuedWordCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t multi0 = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;

    GbaSystem system(makeGbaMode3BootRom());
    uint32_t sequence = 0;
    unsigned polls = 0;
    system.configureRemoteMultiplayerLink(
        false, true,
        [&sequence](uint32_t next, uint16_t, uint8_t, uint64_t) {
            sequence = next;
        }, {}, {}, {});
    system.setRemoteMultiplayerEventPump([&] {
        ++polls;
        assert((system.read16(control) & 0x80) != 0);
        assert(system.receiveRemoteMultiplayerWord(sequence, 0xABCD));
        // A frontend packet poll may drain the next reliable reply before the
        // guest has started its matching SIO transfer.
        assert(system.receiveRemoteMultiplayerWord(sequence + 1, 0xDCBA));
    });
    system.write16(control, 0x2000);
    system.setRemoteMultiplayerReady(true, 0);
    assert(system.receiveRemoteMultiplayerFrame(0));

    system.write16(send, 0x1234);
    system.write16(control, 0x6083);
    assert(sequence == 1);
    assert(system.runFrame().success);
    assert(system.read32(multi0) == 0xABCD1234);
    assert((system.read16(control) & 0x80) == 0);

    system.write16(send, 0x5678);
    system.write16(control, 0x6083);
    assert(sequence == 2);
    assert(system.runFrame().success);
    assert(polls == 1);
    assert(system.read32(multi0) == 0xDCBA5678);
    assert((system.read16(control) & 0x40) == 0);
}

void runRemoteMultiplayerQueuedStartsCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t multi0 = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t send = 0x0400012A;
    constexpr uint64_t interTransferCycles = 18'528;

    GbaSystem child(makeGbaMode3BootRom());
    struct Reply {
        uint32_t sequence;
        uint16_t word;
        uint64_t cycle;
    };
    std::vector<Reply> replies;
    child.configureRemoteMultiplayerLink(
        true, true, {},
        [&](uint32_t sequence, uint16_t word) {
            replies.push_back({sequence, word, child.emulatedCycles()});
        }, {}, {});
    child.setRemoteMultiplayerReady(true, 0);
    child.write16(send, 0xABCD);
    child.write16(control, 0x2001);
    for (unsigned frame = 0; frame < 5; ++frame)
        assert(child.runFrame().success);

    // Both reliable start packets can arrive in one frontend poll. They must
    // remain ordered and keep their cycle spacing even if their original
    // timestamps are already behind the independently advancing client.
    assert(child.receiveRemoteMultiplayerStart(1, 0x1234, 3, 0));
    assert(child.receiveRemoteMultiplayerStart(2, 0x5678, 3,
                                                interTransferCycles));
    assert(child.runFrame().success);
    assert(replies.size() == 2);
    assert(replies[0].sequence == 1 && replies[0].word == 0xABCD);
    assert(replies[1].sequence == 2 && replies[1].word == 0xABCD);
    assert(replies[1].cycle > replies[0].cycle);
    const uint64_t observedGap = replies[1].cycle - replies[0].cycle;
    assert(observedGap >= interTransferCycles - 64 &&
           observedGap <= interTransferCycles + 64);
    assert(child.read32(multi0) == 0xABCD5678);
    assert((child.read16(control) & 0x40) == 0);
}

void runUnconnectedNormalSioCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t data = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t irq = 0x04000202;

    for (const uint16_t mode : {uint16_t{0x4081}, uint16_t{0x5081}}) {
        GbaSystem system(makeGbaMode3BootRom());
        system.write32(data, 0x12345678);
        system.write16(control, mode);
        assert((system.read16(control) & 0x80) != 0);
        assert(system.runFrame().success);
        assert((system.read16(control) & 0x80) == 0);
        if (mode & 0x1000)
            assert(system.read32(data) == 0xFFFFFFFF);
        else
            assert(system.read8(0x0400012A) == 0xFF);
        assert((system.read16(irq) & (1u << 7)) != 0);
    }

    GbaSystem externalClock(makeGbaMode3BootRom());
    externalClock.write32(data, 0x12345678);
    externalClock.write16(control, 0x5080);
    assert(externalClock.runFrame().success);
    assert((externalClock.read16(control) & 0x80) != 0);
    assert(externalClock.read32(data) == 0x12345678);
    assert((externalClock.read16(irq) & (1u << 7)) == 0);
    externalClock.write16(0x04000134, 0x8000);
    assert((externalClock.read16(control) & 0x80) == 0);
}

void setRev1Header(std::vector<uint8_t>& rom, const char *code) {
    rom.resize(16u * 1024u * 1024u, 0);
    setTestHeader(rom, code, 1);
}

void runRfuBootstrapCheck(const char *kanto = nullptr) {
    using LOTUSGBA::GbaSystem;
    using LOTUSGBA::GbaRfuLogin;
    constexpr uint32_t serialData = 0x04000120;
    constexpr uint32_t serialControl = 0x04000128;
    constexpr uint32_t remoteControl = 0x04000134;
    constexpr uint32_t frameCycles = GbaSystem::CYCLES_PER_FRAME;

    auto probeRom = makeGbaMode3BootRom();
    probeRom.resize(0xC4, 0);
    if (kanto) setRev1Header(probeRom, kanto);
    else setTestHeader(probeRom, "BPEJ");
    GbaSystem system(std::move(probeRom));
    assert(system.hasPokemonRfuProfile());

    system.write16(remoteControl, 0x8000);
    system.write16(remoteControl, 0x80A0);
    system.write16(remoteControl, 0x80A2); // RFU reset pulse.
    system.write16(remoteControl, 0x80A0);
    system.write16(serialControl, 0x5003);
    system.write16(remoteControl, 0);

    constexpr uint32_t guestWords[] = {
        0x7FFF494E, 0xFFFF494E, 0xB6B1494E, 0xB6B1544E,
        0xABB1544E, 0xABB14E45, 0xB1BA4E45, 0xB1BA4F44,
        0xB0BB4F44, 0xB0BB8001};
    constexpr uint32_t adapterWords[] = {
        0x00000000, 0x494EB6B1, 0x494EB6B1, 0x544EB6B1,
        0x544EABB1, 0x4E45ABB1, 0x4E45B1BA, 0x4F44B1BA,
        0x4F44B0BB, 0x8001B0BB};
    for (unsigned index = 0; index < GbaRfuLogin::TRANSFER_COUNT; ++index) {
        system.write32(serialData, guestWords[index]);
        system.write16(serialControl, 0x5083);
        const auto frame = system.runFrame();
        assert(frame.success && frame.cycles >= frameCycles);
        assert(system.read32(serialData) == adapterWords[index]);
    }
    assert(system.hasPokemonRfuProfile());
    assert((system.read16(serialControl) & 0x04) != 0);

    system.write32(serialData,
                    LOTUSGBA::makeGbaRfuCommandHeader(0x10, 0));
    system.write16(serialControl, 0x5083);
    assert(system.runFrame().success);
    assert(system.read32(serialData) == 0x80000000);
    system.write32(serialData, 0x80000000);
    system.write16(serialControl, 0x5083);
    assert(system.runFrame().success);
    assert(system.read32(serialData) == 0x99660090);

    // SIOCNT bit 2 is the adapter's ready input and follows the guest's SO
    // output in the opposite phase between RFU word transfers.
    system.write16(serialControl, 0x500B);
    assert((system.read16(serialControl) & 0x04) == 0);

    GbaSystem otherGame(makeGbaMode3BootRom());
    assert(!otherGame.hasPokemonRfuProfile());
    otherGame.write16(remoteControl, 0x80A2);
    otherGame.write16(remoteControl, 0);
    otherGame.write16(serialControl, 0x5003);
    otherGame.write32(serialData, guestWords[0]);
    otherGame.write16(serialControl, 0x5083);
    assert(otherGame.runFrame().success);
    assert(otherGame.read32(serialData) == 0xFFFFFFFF);
}

std::vector<uint8_t> makeJapaneseEmeraldProfileProbeRom() {
    auto rom = makeGbaMode3BootRom();
    // Preserve the complete test ROM's instruction loop and literal pool.
    setTestHeader(rom, "BPEJ");
    return rom;
}

uint32_t runRfuTransfer(LOTUSGBA::GbaSystem &system, uint32_t word) {
    constexpr uint32_t SERIAL_DATA = 0x04000120;
    constexpr uint32_t SERIAL_CONTROL = 0x04000128;
    system.write32(SERIAL_DATA, word);
    system.write16(SERIAL_CONTROL, 0x5083);
    assert(system.runFrame().success);
    return system.read32(SERIAL_DATA);
}

void bootRfuAdapter(LOTUSGBA::GbaSystem &system) {
    constexpr uint32_t REMOTE_CONTROL = 0x04000134;
    constexpr uint32_t SERIAL_CONTROL = 0x04000128;
    system.write16(REMOTE_CONTROL, 0x8000);
    system.write16(REMOTE_CONTROL, 0x80A0);
    system.write16(REMOTE_CONTROL, 0x80A2);
    system.write16(REMOTE_CONTROL, 0x80A0);
    system.write16(SERIAL_CONTROL, 0x5003);
    system.write16(REMOTE_CONTROL, 0);
    constexpr uint32_t guestWords[] = {
        0x7FFF494E, 0xFFFF494E, 0xB6B1494E, 0xB6B1544E,
        0xABB1544E, 0xABB14E45, 0xB1BA4E45, 0xB1BA4F44,
        0xB0BB4F44, 0xB0BB8001};
    constexpr uint32_t adapterWords[] = {
        0x00000000, 0x494EB6B1, 0x494EB6B1, 0x544EB6B1,
        0x544EABB1, 0x4E45ABB1, 0x4E45B1BA, 0x4F44B1BA,
        0x4F44B0BB, 0x8001B0BB};
    for (size_t index = 0; index < std::size(guestWords); ++index)
        assert(runRfuTransfer(system, guestWords[index]) ==
               adapterWords[index]);
}

struct RfuCommandResult {
    uint32_t acknowledgement = 0;
    std::vector<uint32_t> response;
};

RfuCommandResult runRfuCommand(LOTUSGBA::GbaSystem &system,
                               uint8_t command,
                               const std::vector<uint32_t> &parameters = {}) {
    assert(parameters.size() <= LOTUSGBA::GbaRfuRequestDecoder::MAX_PAYLOAD_WORDS);
    assert(runRfuTransfer(system,
        LOTUSGBA::makeGbaRfuCommandHeader(
            command, static_cast<uint8_t>(parameters.size()))) == 0x80000000);
    for (uint32_t parameter : parameters)
        assert(runRfuTransfer(system, parameter) == 0x80000000);

    RfuCommandResult result;
    result.acknowledgement = runRfuTransfer(system, 0x80000000);
    const uint8_t responseWords = static_cast<uint8_t>(
        (result.acknowledgement >> 8) & 0xFF);
    if ((result.acknowledgement & 0xFFFF0000) == 0x99660000) {
        // A rejected command (0xEE) still carries its one error word; drain
        // it so the next command starts on a clean session boundary.
        for (uint8_t index = 0; index < responseWords; ++index)
            result.response.push_back(runRfuTransfer(system, 0x80000000));
    }
    return result;
}

std::vector<uint32_t> makeExpectedRfuReceivePacket(
    const std::vector<uint32_t> &frame, uint8_t payloadBytes = 1,
    bool receivingAsParent = true) {
    std::vector<uint32_t> packet = {receivingAsParent
        ? static_cast<uint32_t>(payloadBytes) << 8 : payloadBytes};
    packet.insert(packet.end(), frame.begin(), frame.end());
    return packet;
}

void runEmeraldRfuAdapterClockAckCheck() {
    using LOTUSGBA::GbaSystem;
    constexpr uint32_t data = 0x04000120;
    constexpr uint32_t control = 0x04000128;
    constexpr uint32_t irq = 0x04000202;
    constexpr uint16_t serialIrq = 1u << 7;

    // Exercise the public SIO registers, including the guest's ready-line
    // handshake. A completed external transfer must consume an ACK already
    // present in that word, without requiring another dummy transfer.
    for (bool sameTransferAck : {true, false}) {
        GbaSystem system(makeJapaneseEmeraldProfileProbeRom());
        bootRfuAdapter(system);
        for (unsigned round = 0; round < 2; ++round) {
            assert(runRfuCommand(system, 0x27).acknowledgement == 0x996600A7);
            system.write16(control, 0x500B);
            assert((system.read16(control) & 4) == 0);
            system.write16(control, 0x5002);
            assert((system.read16(control) & 4) == 0);
            system.write16(irq, serialIrq);
            system.write32(data, sameTransferAck ? 0x996600A8 : 0x80000000);
            system.write16(control, 0x5082);
            assert((system.read16(control) & 0x80) != 0);
            assert(system.runFrame().success);
            assert((system.read16(control) & 0x80) == 0);
            assert((system.read16(irq) & serialIrq) != 0);
            assert(system.read32(data) == 0x99660028);
            assert((system.read16(control) & 4) == 0);
            system.write16(control, 0x500A);
            assert((system.read16(control) & 4) != 0);
            if (!sameTransferAck) {
                // Public RFU traces normally use a second reverse-clocked
                // word for A8, while the adapter shifts the idle word back.
                // A mismatched ACK must not hand clock ownership back.
                system.write16(control, 0x5002);
                system.write32(data, 0x996600A7);
                system.write16(irq, serialIrq);
                system.write16(control, 0x5082);
                assert(system.runFrame().success);
                assert(system.read32(data) == 0xFFFFFFFF);
                assert((system.read16(control) & 0x80) == 0);
                assert((system.read16(irq) & serialIrq) != 0);
                system.write16(control, 0x500A);
                assert((system.read16(control) & 4) != 0);
                system.write16(control, 0x5002);
                system.write32(data, 0x996600A8);
                system.write16(irq, serialIrq);
                system.write16(control, 0x5082);
                assert(system.runFrame().success);
                assert(system.read32(data) == 0x80000000);
                assert((system.read16(control) & 0x80) == 0);
                assert((system.read16(irq) & serialIrq) != 0);
                assert((system.read16(control) & 4) == 0);
                system.write16(control, 0x500A);
                assert((system.read16(control) & 4) != 0);
            }

            // After A8 there is no adapter clock for another external word.
            // It must stay busy and must not raise a serial IRQ.
            system.write16(control, 0x5002);
            system.write16(irq, serialIrq);
            system.write32(data, 0x11223344);
            system.write16(control, 0x5082);
            assert(system.runFrame().success);
            assert((system.read16(control) & 0x80) != 0);
            assert(system.read32(data) == 0x11223344);
            assert((system.read16(irq) & serialIrq) == 0);
            system.write16(control, 0x5003); // Cancel and resume guest clock.
            assert((system.read16(control) & 4) != 0);
            assert(runRfuCommand(system, 0x26).acknowledgement == 0x996600A6);
            assert(runRfuCommand(system, 0x13).response ==
                   std::vector<uint32_t>{0});
        }
    }

    // A network loss while the adapter owns SIO must reach Emerald through
    // the documented 0x29 request body and A9 ACK before guest clock resumes.
    GbaSystem disconnected(makeJapaneseEmeraldProfileProbeRom());
    bootRfuAdapter(disconnected);
    disconnected.configureRemoteRfuLink(
        1, 2,
        [](uint32_t, uint16_t, const GbaSystem::RfuAdvertisement &) {},
        [](uint32_t, uint16_t, uint16_t) {},
        [](uint32_t, uint8_t, const std::vector<uint32_t> &) { return true; });
    assert(runRfuCommand(disconnected, 0x19).acknowledgement == 0x99660099);
    assert(disconnected.receiveRemoteRfuConnectionRequest(1, 2, 1));
    assert(runRfuCommand(disconnected, 0x27).acknowledgement == 0x996600A7);
    disconnected.receiveRemoteRfuDisconnect();

    const auto adapterClockedTransfer = [&](uint32_t guestWord) {
        disconnected.write16(control, 0x5002);
        disconnected.write32(data, guestWord);
        disconnected.write16(control, 0x5082);
        assert(disconnected.runFrame().success);
        const uint32_t adapterWord = disconnected.read32(data);
        disconnected.write16(control, 0x500A);
        return adapterWord;
    };
    disconnected.write16(control, 0x500B);
    assert((disconnected.read16(control) & 4) == 0);
    disconnected.write16(control, 0x5002);
    assert(adapterClockedTransfer(0x80000000) == 0x99660129);
    assert(adapterClockedTransfer(0x80000000) == 1); // Slot 0, disconnected.
    assert(adapterClockedTransfer(0x996600A8) == 0xFFFFFFFF);
    assert((disconnected.read16(control) & 4) != 0);
    assert(adapterClockedTransfer(0x996600A9) == 0x80000000);
    assert((disconnected.read16(control) & 4) != 0);
    disconnected.write16(control, 0x5002);
    disconnected.write16(irq, serialIrq);
    disconnected.write32(data, 0x11223344);
    disconnected.write16(control, 0x5082);
    assert(disconnected.runFrame().success);
    assert((disconnected.read16(control) & 0x80) != 0);
    assert(disconnected.read32(data) == 0x11223344);
    assert((disconnected.read16(irq) & serialIrq) == 0);
    disconnected.write16(control, 0x5003);
}

void runEmeraldRfuRadioProgressCheck() {
    using LOTUSGBA::GbaSystem;
    GbaSystem system(makeJapaneseEmeraldProfileProbeRom());
    bootRfuAdapter(system);
    system.configureRemoteRfuLink(1, 2,
        [](uint32_t, uint16_t, const GbaSystem::RfuAdvertisement &) {},
        [](uint32_t, uint16_t, uint16_t) {},
        [](uint32_t, uint8_t, const std::vector<uint32_t> &) { return true; });
    assert(runRfuCommand(system, 0x19).acknowledgement == 0x99660099);
    assert(system.receiveRemoteRfuConnectionRequest(1, 2, 1));
    constexpr uint32_t data = 0x04000120, control = 0x04000128;
    constexpr uint32_t irq = 0x04000202;
    const auto clockAdapterWord = [&](uint32_t guestWord) {
        system.write16(control, 0x500A);
        system.write16(control, 0x5002);
        system.write32(data, guestWord);
        system.write16(control, 0x5082);
        assert(system.runFrame().success);
        return system.read32(data);
    };
    for (uint32_t sequence = 1; sequence <= 2; ++sequence) {
        // Transport ownership completes the parent send locally: the event
        // carries an explicit slot mask and the guest CPU keeps progressing
        // without waiting for a peer reply. That completion fabricates no
        // peer data; RX is published independently when it actually arrives.
        assert(runRfuCommand(system, 0x26).response.empty());
        assert(runRfuCommand(system, 0x25, {1, 0xA0u + sequence})
                   .acknowledgement == 0x996600A5);
        system.write32(data, 0x80000000);
        system.write16(irq, 1u << 7);
        system.write16(control, 0x5082);
        assert(system.runFrame().success);
        assert((system.read16(control) & 0x80) == 0);
        assert((system.read16(irq) & (1u << 7)) != 0);
        assert(system.read32(data) == 0x99660128);
        assert(clockAdapterWord(0x80000000) == 1); // Slot 0 mask.
        assert(clockAdapterWord(0x996600A8) == 0x80000000);
        system.write16(control, 0x500A);
        system.write16(control, 0x5003);
        assert(runRfuCommand(system, 0x26).response.empty());
        assert(system.receiveRemoteRfuData(sequence, 1, {sequence}) ==
               GbaSystem::RfuDataReceiveResult::Accepted);
        assert(runRfuCommand(system, 0x26).response ==
               makeExpectedRfuReceivePacket({sequence}));
    }
}

void runEmeraldRfuChildSnapshotCheck() {
    using LOTUSGBA::GbaSystem;
    GbaSystem child(makeJapaneseEmeraldProfileProbeRom());
    bootRfuAdapter(child);
    bool credit = false;
    std::vector<std::vector<uint32_t>> replies;
    std::vector<uint32_t> admissions;
    child.configureRemoteRfuLink(2, 1,
        [](uint32_t, uint16_t, const GbaSystem::RfuAdvertisement &) {},
        [&](uint32_t seq, uint16_t source, uint16_t) {
            assert(child.receiveRemoteRfuConnectionResult(seq, source, 0, true));
        }, [&](uint32_t seq, uint8_t count, const std::vector<uint32_t> &data) {
            assert(seq == replies.size() + 1);
            assert(count == data.size() * 4);
            if (!credit) return false;
            replies.push_back(data);
            return true;
        }, [&](uint32_t seq) { admissions.push_back(seq); });
    assert(child.receiveRemoteRfuAdvertisement(1, 1, {}));
    assert(runRfuCommand(child, 0x1C).acknowledgement == 0x9966009C);
    assert(runRfuCommand(child, 0x1F, {1}).acknowledgement == 0x9966009F);
    // The child uplink is one immutable pending write. Until transport
    // admits it, a second write cannot replace it and new RX cannot be
    // admitted over it (so no admission credit is falsely emitted).
    assert(runRfuCommand(child, 0x24, {4u << 8, 0x11111111}).acknowledgement == 0x996600A4);
    assert(replies.empty());
    assert(child.receiveRemoteRfuData(1, 1, {0}) == GbaSystem::RfuDataReceiveResult::QueueFull);
    assert(admissions.empty());
    const auto rejected = runRfuCommand(child, 0x24, {4u << 8, 0x22222222});
    assert(rejected.acknowledgement == 0x996601EE);
    assert(rejected.response == std::vector<uint32_t>{1});
    credit = true;
    assert(child.runFrame().success);
    assert(replies == std::vector<std::vector<uint32_t>>{{0x11111111}});
    assert(child.runFrame().success);
    assert(replies.size() == 1); // Dispatched exactly once.

    constexpr uint32_t data = 0x04000120, control = 0x04000128;
    const auto finishChildEvent = [&] {
        assert(runRfuCommand(child, 0x27).acknowledgement == 0x996600A7);
        child.write16(control, 0x5002);
        child.write32(data, 0x80000000);
        child.write16(control, 0x5082);
        assert(child.runFrame().success);
        assert(child.read32(data) == 0x99660028);
        child.write16(control, 0x500A);
        child.write16(control, 0x5002);
        child.write32(data, 0x996600A8);
        child.write16(control, 0x5082);
        assert(child.runFrame().success);
        assert(child.read32(data) == 0x80000000);
        child.write16(control, 0x500A);
        child.write16(control, 0x5003);
    };
    for (uint32_t sequence = 1; sequence <= 3; ++sequence) {
        if (sequence == 2) {
            // With credit available the next uplink is admitted at once,
            // independently of any parent exchange.
            assert(runRfuCommand(child, 0x24, {4u << 8, 0x22222222}).acknowledgement == 0x996600A4);
            assert(replies.size() == 2 && replies.back() == std::vector<uint32_t>{0x22222222});
        }
        assert(child.receiveRemoteRfuData(sequence, 1, {0}) ==
               GbaSystem::RfuDataReceiveResult::Accepted);
        assert(admissions.size() == sequence); // Credit at admission, not at 0x26.
        // Receiving parent data never synthesizes a child reply, empty or
        // otherwise: only guest writes enter the uplink stream.
        assert(replies.size() == (sequence == 1 ? 1u : 2u));
        assert(runRfuCommand(child, 0x26).response ==
               makeExpectedRfuReceivePacket({0}, 1, false));
        assert(admissions.size() == sequence); // ROM consumption emits no credit.
        finishChildEvent();
    }
}

void runEmeraldRfuTransmitBackpressureCheck() {
    using LOTUSGBA::GbaSystem;
    GbaSystem system(makeJapaneseEmeraldProfileProbeRom());
    bootRfuAdapter(system);
    bool hasSendCredit = false;
    std::vector<std::vector<uint32_t>> snapshots;
    std::vector<uint32_t> admissions;
    system.configureRemoteRfuLink(1, 2,
        [](uint32_t, uint16_t, const GbaSystem::RfuAdvertisement &) {},
        [](uint32_t, uint16_t, uint16_t) {},
        [&](uint32_t sequence, uint8_t count, const std::vector<uint32_t> &data) {
            assert(sequence == snapshots.size() + 1);
            assert(count == 4 && data.size() == 1);
            if (!hasSendCredit) return false;
            snapshots.push_back(data);
            return true;
        }, [&](uint32_t sequence) { admissions.push_back(sequence); });
    assert(runRfuCommand(system, 0x19).acknowledgement == 0x99660099);
    assert(system.receiveRemoteRfuConnectionRequest(1, 2, 1));
    assert(runRfuCommand(system, 0x24, {4, 0x11111111}).acknowledgement == 0x996600A4);
    for (unsigned i = 0; i < 16; ++i) assert(system.runFrame().success);
    assert(snapshots.empty());
    // A not-yet-admitted write is immutable: it cannot be updated in place,
    // so a second write is rejected as backpressure instead of replacing it.
    const auto rejected = runRfuCommand(system, 0x24, {4, 0x22222222});
    assert(rejected.acknowledgement == 0x996601EE);
    assert(rejected.response == std::vector<uint32_t>{1});
    hasSendCredit = true;
    assert(system.runFrame().success);
    assert(snapshots == std::vector<std::vector<uint32_t>>{{0x11111111}});
    assert(system.runFrame().success);
    assert(snapshots.size() == 1);
    // The next write is admitted independently; it does not wait for a peer
    // reply to the previous packet.
    assert(runRfuCommand(system, 0x24, {4, 0x33333333}).acknowledgement == 0x996600A4);
    assert(snapshots.size() == 2 && snapshots.back() == std::vector<uint32_t>{0x33333333});
    assert(system.runFrame().success);
    assert(snapshots.size() == 2);
    assert(system.receiveRemoteRfuData(1, 0, {}) == GbaSystem::RfuDataReceiveResult::Accepted);
    assert(admissions == std::vector<uint32_t>{1});
    assert(system.receiveRemoteRfuData(2, 0, {}) == GbaSystem::RfuDataReceiveResult::Accepted);
    assert(runRfuCommand(system, 0x26).response.empty());
    assert(admissions == (std::vector<uint32_t>{1, 2}));

    // A clock-changing send held by backpressure completes locally, with an
    // explicit slot mask, once transport admits it. Peer data is still only
    // readable after it actually arrives.
    hasSendCredit = false;
    assert(runRfuCommand(system, 0x25, {4, 0x44444444}).acknowledgement == 0x996600A5);
    constexpr uint32_t data = 0x04000120, control = 0x04000128;
    system.write16(control, 0x5002);
    system.write32(data, 0x80000000);
    system.write16(control, 0x5082);
    for (unsigned i = 0; i < 16; ++i) assert(system.runFrame().success);
    assert((system.read16(control) & 0x80) != 0); // Unowned TX gets no success.
    hasSendCredit = true;
    assert(system.runFrame().success);
    assert(snapshots.size() == 3);
    assert((system.read16(control) & 0x80) == 0);
    assert(system.read32(data) == 0x99660128);
    const auto clockAdapterWord = [&](uint32_t guestWord) {
        system.write16(control, 0x500A);
        system.write16(control, 0x5002);
        system.write32(data, guestWord);
        system.write16(control, 0x5082);
        assert(system.runFrame().success);
        return system.read32(data);
    };
    assert(clockAdapterWord(0x80000000) == 1); // Slot 0 mask.
    assert(clockAdapterWord(0x996600A8) == 0x80000000);
    system.write16(control, 0x500A);
    system.write16(control, 0x5003);
    assert(runRfuCommand(system, 0x26).response.empty());
    assert(system.receiveRemoteRfuData(3, 1, {0x5A}) == GbaSystem::RfuDataReceiveResult::Accepted);
    assert(admissions == (std::vector<uint32_t>{1, 2, 3})); // Before 0x26.
    assert(runRfuCommand(system, 0x26).response == makeExpectedRfuReceivePacket({0x5A}, 1, true));
    assert(admissions.size() == 3); // No second credit when ROM reads data.
    hasSendCredit = false;
    assert(runRfuCommand(system, 0x24, {4, 0x55555555}).acknowledgement == 0x996600A4);
    system.receiveRemoteRfuDisconnect();
    hasSendCredit = true;
    assert(system.runFrame().success);
    assert(snapshots.size() == 3); // No unsent data leaks across disconnect.
}

void runEmeraldRfuParentCandidateCheck() {
    using LOTUSGBA::GbaSystem;
    GbaSystem parent(makeJapaneseEmeraldProfileProbeRom());
    GbaSystem child(makeJapaneseEmeraldProfileProbeRom());
    bootRfuAdapter(parent);
    bootRfuAdapter(child);
    parent.configureRemoteRfuLink(
        1, 2,
        [&child](uint32_t sequence, uint16_t id,
                 const GbaSystem::RfuAdvertisement &data) {
            assert(child.receiveRemoteRfuAdvertisement(sequence, id, data));
        }, [](uint32_t, uint16_t, uint16_t) {},
        [](uint32_t, uint8_t, const std::vector<uint32_t> &) {
            return true;
        });
    child.configureRemoteRfuLink(
        2, 1,
        [&parent](uint32_t sequence, uint16_t id,
                  const GbaSystem::RfuAdvertisement &data) {
            assert(parent.receiveRemoteRfuAdvertisement(sequence, id, data));
        }, [](uint32_t, uint16_t, uint16_t) {},
        [](uint32_t, uint8_t, const std::vector<uint32_t> &) {
            return true;
        });

    std::array<uint8_t, 24> config{};
    config[0] = 0x78;
    config[1] = 0x56;
    constexpr char GAME_NAME[] = "EMERALD";
    constexpr char USER_NAME[] = "RIKU";
    for (size_t i = 0; i < sizeof(GAME_NAME) - 1; ++i)
        config[2 + i] = static_cast<uint8_t>(GAME_NAME[i]);
    for (size_t i = 0; i < sizeof(USER_NAME) - 1; ++i)
        config[16 + i] = static_cast<uint8_t>(USER_NAME[i]);
    uint8_t checksum = 0;
    for (size_t i = 0; i < 8; ++i)
        checksum = static_cast<uint8_t>(checksum + config[2 + i] +
                                        config[16 + i]);
    config[15] = static_cast<uint8_t>(~checksum);
    std::vector<uint32_t> advertisement(6);
    for (size_t i = 0; i < advertisement.size(); ++i)
        for (size_t byte = 0; byte < 4; ++byte)
            advertisement[i] |= static_cast<uint32_t>(config[i * 4 + byte])
                                << (byte * 8);

    assert(runRfuCommand(parent, 0x16, advertisement).acknowledgement ==
           0x99660096);
    assert(runRfuCommand(parent, 0x19).acknowledgement == 0x99660099);
    assert(runRfuCommand(child, 0x1C).acknowledgement == 0x9966009C);
    const auto found = runRfuCommand(child, 0x1D);
    assert(found.acknowledgement == 0x9966079D);
    assert(found.response.size() == 7);

    // Mirror the byte offsets used by Emerald's
    // rfu_STC_readParentCandidateList: the adapter's first word contains the
    // peer ID/slot, followed by the peer's 24-byte GameConfig payload.
    std::array<uint8_t, 28> candidate{};
    for (size_t i = 0; i < found.response.size(); ++i)
        for (size_t byte = 0; byte < 4; ++byte)
            candidate[i * 4 + byte] = static_cast<uint8_t>(
                found.response[i] >> (byte * 8));
    assert(candidate[0] == 1 && candidate[1] == 0);
    assert(candidate[2] == 0);
    assert(candidate[4] == 0x78 && candidate[5] == 0x56);
    checksum = 0;
    for (size_t i = 0; i < 8; ++i)
        checksum = static_cast<uint8_t>(checksum + candidate[6 + i] +
                                        candidate[20 + i]);
    assert(candidate[19] == static_cast<uint8_t>(~checksum));
    assert(std::string(candidate.begin() + 6, candidate.begin() + 13) ==
           "EMERALD");
    assert(std::string(candidate.begin() + 20, candidate.begin() + 24) ==
           "RIKU");
}

void runEmeraldRfuAsyncStreamCheck() {
    using LOTUSGBA::GbaSystem;
    GbaSystem parent(makeJapaneseEmeraldProfileProbeRom());
    GbaSystem child(makeJapaneseEmeraldProfileProbeRom());
    bootRfuAdapter(parent);
    bootRfuAdapter(child);

    parent.configureRemoteRfuLink(
        1, 2,
        [&child](uint32_t sequence, uint16_t id,
                 const GbaSystem::RfuAdvertisement &data) {
            assert(child.receiveRemoteRfuAdvertisement(sequence, id, data));
        },
        [&child, &parent](uint32_t sequence, uint16_t sourceId,
                          uint16_t targetId) {
            const bool accepted = child.receiveRemoteRfuConnectionRequest(
                sequence, sourceId, targetId);
            assert(parent.receiveRemoteRfuConnectionResult(
                sequence, sourceId, 0, accepted));
        },
        [&child](uint32_t sequence, uint8_t payloadBytes,
                 const std::vector<uint32_t> &words) {
            return child.receiveRemoteRfuData(sequence, payloadBytes, words) ==
                   GbaSystem::RfuDataReceiveResult::Accepted;
        });
    child.configureRemoteRfuLink(
        2, 1,
        [&parent](uint32_t sequence, uint16_t id,
                  const GbaSystem::RfuAdvertisement &data) {
            assert(parent.receiveRemoteRfuAdvertisement(sequence, id, data));
        },
        [&parent, &child](uint32_t sequence, uint16_t sourceId,
                          uint16_t targetId) {
            const bool accepted = parent.receiveRemoteRfuConnectionRequest(
                sequence, sourceId, targetId);
            assert(child.receiveRemoteRfuConnectionResult(
                sequence, sourceId, 0, accepted));
        },
        [&parent](uint32_t sequence, uint8_t payloadBytes,
                  const std::vector<uint32_t> &words) {
            return parent.receiveRemoteRfuData(sequence, payloadBytes, words) ==
                   GbaSystem::RfuDataReceiveResult::Accepted;
        });

    const std::vector<uint32_t> parentBroadcast(6, 0x11111111);
    const std::vector<uint32_t> childBroadcast(6, 0x22222222);
    assert(runRfuCommand(parent, 0x16, parentBroadcast).acknowledgement ==
           0x99660096);
    assert(runRfuCommand(child, 0x16, childBroadcast).acknowledgement ==
           0x99660096);
    assert(runRfuCommand(parent, 0x19).acknowledgement == 0x99660099);
    assert(runRfuCommand(child, 0x1C).acknowledgement == 0x9966009C);
    assert(runRfuCommand(child, 0x1F, {1}).acknowledgement == 0x9966009F);
    assert(runRfuCommand(child, 0x21).response == std::vector<uint32_t>{2});
    assert(runRfuCommand(parent, 0x21).response == std::vector<uint32_t>{1});

    constexpr uint32_t serialData = 0x04000120;
    constexpr uint32_t serialControl = 0x04000128;
    // A parent clock-changing send completes locally with an explicit slot
    // mask word; a child radio event has no mask word. Both end with A8.
    const auto finishAdapterEvent = [&](GbaSystem &system) {
        const auto clockWord = [&](uint32_t guestWord) {
            system.write16(serialControl, 0x5002);
            system.write32(serialData, guestWord);
            system.write16(serialControl, 0x5082);
            assert(system.runFrame().success);
            const uint32_t adapterWord = system.read32(serialData);
            system.write16(serialControl, 0x500A);
            return adapterWord;
        };
        const uint32_t header = clockWord(0x80000000);
        assert(header == 0x99660028 || header == 0x99660128);
        if (header == 0x99660128)
            assert(clockWord(0x80000000) == 1); // Slot 0 mask.
        assert(clockWord(0x996600A8) == 0x80000000);
        system.write16(serialControl, 0x5003);
    };

    // Emerald's leader sends this idle request before any real TX frame.
    // An initialized zero prefix is still a one-byte radio payload. The
    // child clocks each radio event before the next packet is admitted.
    for (unsigned round = 0; round < 2; ++round) {
        assert(runRfuCommand(child, 0x27).acknowledgement == 0x996600A7);
        assert(runRfuCommand(parent, 0x24, {1}).acknowledgement == 0x996600A4);
        finishAdapterEvent(child);
        assert(runRfuCommand(child, 0x26).response ==
               makeExpectedRfuReceivePacket({0}, 1, false));
    }

    // The two directions are independent streams: a child uplink is
    // readable by the parent without a parent exchange releasing it.
    assert(runRfuCommand(child, 0x25, {4u << 8, 0x00AA0001})
               .acknowledgement == 0x996600A5);
    assert(runRfuCommand(parent, 0x26).response ==
           makeExpectedRfuReceivePacket({0x00AA0001}, 4, true));
    assert(runRfuCommand(parent, 0x24, {1}).acknowledgement == 0x996600A4);
    finishAdapterEvent(child);
    assert(runRfuCommand(child, 0x26).response ==
           makeExpectedRfuReceivePacket({0}, 1, false));

    const std::vector<uint32_t> childData = {0x00CC0001};
    const std::vector<uint32_t> parentData = {0x00BB0001};
    assert(runRfuCommand(child, 0x25, {4u << 8, childData.front()})
               .acknowledgement == 0x996600A5);
    assert(runRfuCommand(parent, 0x25, {3, parentData.front()})
               .acknowledgement == 0x996600A5);
    finishAdapterEvent(parent);
    finishAdapterEvent(child);
    assert(runRfuCommand(parent, 0x26).response ==
           makeExpectedRfuReceivePacket(childData, 4, true));
    assert(runRfuCommand(child, 0x26).response ==
           makeExpectedRfuReceivePacket(parentData, 3, false));

    const std::vector<uint32_t> nextChildData = {0x00DD0001};
    assert(runRfuCommand(child, 0x25, {4u << 8, nextChildData.front()})
               .acknowledgement == 0x996600A5);
    // A one-byte ghost send reuses the first retained parent byte (0x01)
    // and is not represented as an empty packet.
    assert(runRfuCommand(parent, 0x25, {1}).acknowledgement == 0x996600A5);
    finishAdapterEvent(parent);
    finishAdapterEvent(child);
    assert(runRfuCommand(parent, 0x26).response ==
           makeExpectedRfuReceivePacket(nextChildData, 4, true));
    assert(runRfuCommand(child, 0x26).response ==
           makeExpectedRfuReceivePacket({1}, 1, false));

    // Local parent completion is an event in its own right, and it does not
    // fabricate a child payload for the parent to read.
    assert(runRfuCommand(child, 0x27).acknowledgement == 0x996600A7);
    assert(runRfuCommand(parent, 0x25, {1}).acknowledgement == 0x996600A5);
    finishAdapterEvent(parent);
    finishAdapterEvent(child);
    assert(runRfuCommand(parent, 0x26).response.empty());
    assert(runRfuCommand(child, 0x26).response ==
           makeExpectedRfuReceivePacket({1}, 1, false));
}

void runHleVBlankWaitDuringSerialInterruptCheck() {
    using LOTUSGBA::GbaSystem;
    // The serial IRQ occurs on the first few scanlines. The IRQ handler
    // records its source and acknowledges IF. SWI 05 must wait until line 160.
    std::vector<uint8_t> rom(0xC0, 0);
    rom[0] = 0x2E;
    rom[3] = 0xEA;
    constexpr uint32_t code[] = {
        0xE59F0058, 0xE59F1058, 0xE5801000, // Install IRQ handler.
        0xE59F0054, 0xE3A01081, 0xE1C010B0, 0xE321F01F, // Enable VBlank and serial IRQ.
        0xE59F0048, 0xE59F1048, 0xE1C010B0, // Start a cable round.
        0xEF000005, // HLE VBlankIntrWait.
        0xE59F0040, 0xE1D010B0, 0xE3A02402, 0xE1C210B0, // Record VCOUNT.
        0xEAFFFFFE,
        0xE59F0030, 0xE1D010B0, 0xE1C010B0, // IRQ handler: read and clear IF.
        0xE3A02402, 0xE1D200B2, 0xE1800001, 0xE1C200B2, // Record the interrupt sources.
        0xE12FFF1E, // BX LR.
        0x03007FFC, 0x08000100, 0x04000200, 0x04000128, 0x6083, 0x04000006, 0x04000202,
    };
    for (uint32_t word : code)
        for (unsigned byte = 0; byte < 4; ++byte)
            rom.push_back(static_cast<uint8_t>(word >> (8 * byte)));
    GbaSystem parent(std::move(rom));
    GbaSystem child(makeGbaMode3BootRom());
    parent.connectLinkChild(child);
    parent.write16(0x04000004, 8); // DISPSTAT VBlank IRQ enable.
    parent.write16(0x03007FF8, 0x81); // Stale VBlank and unrelated serial flags.
    child.write16(0x04000128, 0x2000);
    if (!parent.runLinkedFrame().success)
        throw std::runtime_error(parent.fault().empty() ? child.fault() : parent.fault());
    assert(parent.read16(0x02000000) == 160);
    assert(parent.read16(0x02000002) == 0x81);
    assert(parent.read16(0x03007FF8) == 0x80);
}

void runHleNestedSerialInterruptCheck() {
    using LOTUSGBA::GbaSystem;
    std::vector<uint8_t> rom(0xC0, 0);
    rom[0] = 0x2E;
    rom[3] = 0xEA;
    constexpr uint32_t code[] = {
        // Install the handler, enable IRQs, wait for VBlank and record r12.
        0xE59F001C, 0xE59F101C, 0xE5801000, 0xE321F01F, 0xE3A0C033, 0xEF000005,
        0xE3A02402, 0xE5C2C002, 0xEAFFFFFE, 0x03007FFC, 0x08000100,
        0, 0, 0, 0, 0,
        // Dispatch by IF; acknowledge VBlank, save SPSR/LR and enable IRQs in System mode.
        0xE3A00301, 0xE2801C02, 0xE1D120B2, 0xE3120080, 0x1A000015,
        0xE3A02001, 0xE1C120B2, 0xE14F1000, 0xE92D4002, 0xE321F01F,
        // Set phase 1, start a transfer, and wait until SIOCNT is no longer busy.
        0xE3A0C055, 0xE3A02402, 0xE3A03001, 0xE5C23000, 0xE2801F4A,
        0xE59F304C, 0xE1C130B0, 0xE1D130B0, 0xE3130080, 0x1AFFFFFC,
        // Record the restored r12, set phase 2, then return from the outer IRQ.
        0xE5C2C001, 0xE3A03002, 0xE5C23000, 0xE321F092,
        0xE8BD4002, 0xE16FF001, 0xE12FFF1E,
        // Serial handler: acknowledge IF, capture the current phase and both
        // received words, and clobber r12 before returning.
        0xE3A02080, 0xE1C120B2, 0xE3A02402, 0xE5D21000, 0xE5C21003,
        0xE5903120, 0xE5823004, 0xE3A0C099, 0xE12FFF1E, 0x00006083,
    };
    for (uint32_t word : code)
        for (unsigned byte = 0; byte < 4; ++byte)
            rom.push_back(static_cast<uint8_t>(word >> (8 * byte)));
    GbaSystem parent(std::move(rom));
    GbaSystem child(makeGbaMode3BootRom());
    parent.connectLinkChild(child);
    parent.write16(0x04000004, 8); // DISPSTAT VBlank IRQ enable.
    parent.write16(0x04000200, 0x81); // IE: VBlank and serial.
    child.write16(0x04000128, 0x2000);
    parent.write16(0x0400012A, 0x1234);
    child.write16(0x0400012A, 0xABCD);
    if (!parent.runLinkedFrame().success)
        throw std::runtime_error(parent.fault().empty() ? child.fault() : parent.fault());
    assert(parent.read8(0x02000003) == 1); // Serial ran inside VBlank.
    assert(parent.read8(0x02000000) == 2); // VBlank resumed.
    assert(parent.read8(0x02000001) == 0x55);
    assert(parent.read8(0x02000002) == 0x33); // The interrupted program resumed.
    assert(parent.read32(0x02000004) == 0xABCD1234);
}

void runLocalLinkSubsystemCheck() {
    assert(linkSubsystem && std::string(linkSubsystem->ident) == "gba_link_2p");
    const auto parent = makeMultiplayerProbe(0x001F, 1, 0x1234, 0x6003);
    auto child = makeMultiplayerProbe(0x7C00, 2, 0xABCD, 0x6003);
    constexpr char rtcMarker[] = "SIIRTC_V001";
    child.insert(child.end(), rtcMarker, rtcMarker + sizeof(rtcMarker));
    const retro_game_info games[] = {
        {"same.gba", parent.data(), parent.size(), nullptr},
        {"same.gba", child.data(), child.size(), nullptr},
    };
    biosStartupMode = "Skip BIOS";
    assert(!retro_load_game_special(linkSubsystem->id, games, 1));
    assert(retro_load_game_special(linkSubsystem->id, games, 2));
    assert(!retro_load_game_special(linkSubsystem->id, games, 1));
    retro_system_av_info info{};
    retro_get_system_av_info(&info);
    assert(info.geometry.base_width == 480 && info.geometry.base_height == 160);
    const auto &firstMemory = linkSubsystem->roms[0].memory[0];
    const auto &secondMemory = linkSubsystem->roms[1].memory[0];
    assert(std::string(firstMemory.extension) != secondMemory.extension);
    auto *first = static_cast<uint8_t *>(retro_get_memory_data(firstMemory.type));
    auto *second = static_cast<uint8_t *>(retro_get_memory_data(secondMemory.type));
    assert(first && second && first != second);
    assert(retro_get_memory_size(firstMemory.type) == 32768);
    assert(retro_get_memory_size(secondMemory.type) == 32768);
    assert(!retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    const auto &firstRtc = linkSubsystem->roms[0].memory[1];
    const auto &secondRtc = linkSubsystem->roms[1].memory[1];
    assert(!retro_get_memory_data(firstRtc.type));
    const auto *rtc = retro_get_memory_data(secondRtc.type);
    assert(rtc && retro_get_memory_size(secondRtc.type) != 0);

    pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_A;
    secondJoypad = 0;
    retro_run();
    assert(first[0] == 0xFF && second[0] == 0xFF);
    secondJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_B;
    retro_run();
    assert(receivedWidth == 480 && receivedHeight == 160);
    const bool xrgb = selectedFormat == RETRO_PIXEL_FORMAT_XRGB8888;
    for (unsigned y = 0; y < 160; ++y) {
        for (unsigned x = 0; x < 240; ++x) {
            assert(receivedPixels[y * 480 + x] == (xrgb ? 0xFF0000u : 0x7C00u));
            assert(receivedPixels[y * 480 + x + 240] == (xrgb ? 0x0000FFu : 0x001Fu));
        }
    }
    const uint8_t parentResult[] = {0x34, 0x12, 0xCD, 0xAB, 0x0B};
    const uint8_t childResult[] = {0x34, 0x12, 0xCD, 0xAB, 0x1F};
    for (unsigned round = 0; round < 2; ++round) {
        assert(std::equal(std::begin(parentResult), std::end(parentResult), first + round * 5));
        assert(std::equal(std::begin(childResult), std::end(childResult), second + round * 5));
    }
    retro_reset();
    assert(retro_get_memory_data(firstMemory.type) == first && first[0] == 0x34);
    assert(retro_get_memory_data(secondMemory.type) == second && second[0] == 0x34);
    assert(retro_get_memory_data(secondRtc.type) == rtc);
    std::fill_n(first, 10, 0);
    std::fill_n(second, 10, 0);
    retro_run();
    assert(std::equal(std::begin(parentResult), std::end(parentResult), first));
    assert(std::equal(std::begin(childResult), std::end(childResult), second));
    retro_unload_game();
    assert(!retro_get_memory_data(firstMemory.type));
    assert(!retro_get_memory_data(secondMemory.type));
    assert(!retro_get_memory_data(secondRtc.type));
    pressedJoypad = secondJoypad = 0;
    biosStartupMode = "Automatic";
}

void runRemoteNetplaySioCheck() {
    assert(netpacket);
    const auto rom = makeMultiplayerProbe(0x001F, 1, 0x1234, 0x6003);
    const retro_game_info game{"netplay-link.gba", rom.data(), rom.size(), nullptr};
    biosStartupMode = "Skip BIOS";
    assert(retro_load_game(&game));
    auto *save = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    assert(save && retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 32768);
    sentNetpackets.clear();
    logMessages.clear();
    netpacket->start(0, [](int flags, const void *data, size_t len, uint16_t id) {
        assert(id == 1 && (flags & RETRO_NETPACKET_RELIABLE));
        const auto *bytes = static_cast<const uint8_t *>(data);
        sentNetpackets.emplace_back(bytes, bytes + len);
    }, nullptr);
    assert(netpacket->connected(1));
    retro_run();
    assert(sentNetpackets.size() == 1); // Startup shares metadata, not SRAM.
    assert(sentNetpackets.front().size() == 36);
    assert(sentNetpackets.front()[4] == 0);
    auto startup = sentNetpackets.front();
    receiveStartupReply(startup);
    retro_run(); // Unknown games do not acquire a guessed compatibility profile.
    assert(std::any_of(logMessages.begin(), logMessages.end(), [](const auto &message) {
        return message.find("unsupported Pokemon Link Cable cartridge") != std::string::npos;
    }));
    netpacket->stop();
    retro_unload_game();
    biosStartupMode = "Automatic";
}

void runNetplayCompletedVideoCheck() {
    // Draw red, wait for A, then draw green and start a cable transfer.
    const uint32_t instructions[] = {
        0xE3A03301, // mov r3, #0x04000000
        0xE3A01000, // mov r1, #0
        0xE1C310B0, // strh r1, [r3] (disable forced blank)
        0xE59F003C, // ldr r0, =PALETTE
        0xE3A0101F, // mov r1, #0x1f
        0xE1C010B0, // strh r1, [r0]
        0xE59F2034, // ldr r2, =SIOCNT
        0xE3A01000, // mov r1, #0
        0xE1C210BC, // strh r1, [r2, #12] (RCNT)
        0xE3A01A02, // mov r1, #0x2000
        0xE1C210B0, // strh r1, [r2]
        0xE59F3024, // ldr r3, =KEYINPUT
        0xE1D310B0, // ldrh r1, [r3]
        0xE3110001, // tst r1, #1
        0x1AFFFFFC, // bne key poll
        0xE3A01E3E, // mov r1, #0x3e0
        0xE1C010B0, // strh r1, [r0]
        0xE59F1010, // ldr r1, =0x2083
        0xE1C210B0, // strh r1, [r2]
        0xEAFFFFFE, // b .
        0x05000000, 0x04000128, 0x04000130, 0x00002083,
    };
    std::vector<uint8_t> rom(0xC0, 0);
    rom[0] = 0x2E;
    rom[3] = 0xEA;
    setTestHeader(rom, "BPEJ");
    for (uint32_t word : instructions)
        for (unsigned byte = 0; byte < 4; ++byte)
            rom.push_back(static_cast<uint8_t>(word >> (8 * byte)));

    linkDeviceOption = "Link Cable";
    biosStartupMode = "Skip BIOS";
    const retro_game_info game{"completed-video-probe.gba", rom.data(), rom.size(), nullptr};
    assert(retro_load_game(&game));
    sentNetpackets.clear();
    netpacket->start(0, [](int, const void *data, size_t len, uint16_t) {
        const auto *bytes = static_cast<const uint8_t *>(data);
        sentNetpackets.emplace_back(bytes, bytes + len);
    }, nullptr);
    assert(netpacket->connected(1));
    retro_run();
    assert(sentNetpackets.size() == 1 && sentNetpackets.front().size() == 36);
    const auto startup = sentNetpackets.front();
    receiveStartupReply(startup);
    retro_run();
    const auto redFrame = receivedPixels;
    assert(redFrame.size() == 240 * 160 && redFrame.back() == expectedSolidRedPixel());

    const uint8_t ready[] = {'L', 'G', 'B', 'A', 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
    netpacket->receive(ready, sizeof(ready), 1);
    pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_A;
    const auto refreshes = videoRefreshCount;
    retro_run();
    assert(videoRefreshCount == refreshes + 1);
    const auto start = std::find_if(sentNetpackets.begin(), sentNetpackets.end(),
        [](const auto &packet) { return packet.size() == 20 && packet[4] == 2; });
    assert(start != sentNetpackets.end());
    assert(receivedPixels == redFrame);

    std::vector<uint8_t> reply{'L', 'G', 'B', 'A', 3};
    reply.insert(reply.end(), start->begin() + 5, start->begin() + 9);
    reply.insert(reply.end(), {0xCD, 0xAB});
    netpacket->receive(reply.data(), reply.size(), 1);
    retro_run();
    const auto green = expectedPixelForBgr555(0x03E0);
    assert(receivedPixels[240] == green);
    assert(receivedPixels.back() == green);

    pressedJoypad = 0;
    netpacket->stop();
    retro_unload_game();
    linkDeviceOption = "Wireless Adapter";
    biosStartupMode = "Automatic";
}

void checkHostReconnect(std::vector<uint8_t> peerStartup, const char *expectedLink) {
    auto *save = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    if (save)
        save[0] = 0x5A;
    netpacket->disconnected(2); // Unrelated clients cannot evict player 2.
    assert(!netpacket->connected(2));
    netpacket->disconnected(1);
    sentNetpackets.clear();
    logMessages.clear();
    receiveStartupReply(peerStartup);
    retro_run();
    assert(sentNetpackets.empty());

    // The frontend keeps the room open and reuses the client ID without
    // calling stop/start. A fresh handshake must precede any game traffic.
    assert(netpacket->connected(1));
    assert(!netpacket->connected(2));
    retro_run();
    assert(sentNetpackets.size() == 1);
    const auto &startup = sentNetpackets.front();
    assert(startup.size() == 36 && startup[4] == 0);
    std::copy_n(startup.begin() + 13, 8, peerStartup.begin() + 13);
    std::copy_n(startup.begin() + 26, 8, peerStartup.begin() + 26);
    receiveStartupReply(peerStartup);
    retro_run();
    assert(std::any_of(logMessages.begin(), logMessages.end(), [expectedLink](const auto &s) {
        return s.find(expectedLink) != std::string::npos;
    }));
    assert(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == save);
    assert(!save || save[0] == 0x5A);
}

void runPokemonCableSelectionCheck() {
    assert(linkDeviceOptionRegistered);
    // Original ARM guest probes adapter presence through the public subsystem.
    // It stores the first RFU login reply byte in each cartridge's SRAM.
    std::vector<uint32_t> code;
    std::vector<std::pair<size_t, uint32_t>> literals;
    const auto load = [&](unsigned reg, uint32_t value) {
        literals.emplace_back(code.size(), value);
        code.push_back(0xE59F0000 | (reg << 12));
    };
    load(0, 0x04000134);
    for (uint16_t value : std::array<uint16_t, 4>{0x8000, 0x80A0, 0x80A2, 0x80A0}) {
        load(1, value); code.push_back(0xE1C010B0); // strh r1, [r0]
    }
    load(2, 0x04000128); load(1, 0x5003); code.push_back(0xE1C210B0);
    load(1, 0); code.push_back(0xE1C010B0);
    load(3, 0x04000120); load(1, 0x7FFF494E); code.push_back(0xE5831000);
    load(1, 0x5083); code.push_back(0xE1C210B0);
    code.push_back(0xE1D210B0); code.push_back(0xE3110080); code.push_back(0x1AFFFFFC);
    code.push_back(0xE5931000); load(4, 0x0E000000); code.push_back(0xE5C41000);
    code.push_back(0xEAFFFFFE);
    for (const auto &[index, value] : literals) {
        code[index] |= static_cast<uint32_t>((code.size() - index) * 4 - 8);
        code.push_back(value);
    }
    std::vector<uint8_t> adapterProbe(0xC0, 0);
    adapterProbe[0] = 0x2E; adapterProbe[3] = 0xEA;
    setTestHeader(adapterProbe, "BPEJ");
    for (uint32_t word : code)
        for (unsigned byte = 0; byte < 4; ++byte)
            adapterProbe.push_back(static_cast<uint8_t>(word >> (8 * byte)));
    constexpr char saveMarker[] = "SRAM_V113";
    adapterProbe.insert(adapterProbe.end(), std::begin(saveMarker), std::end(saveMarker));
    const retro_game_info pair[] = {
        {"adapter-presence.gba", adapterProbe.data(), adapterProbe.size(), nullptr},
        {"adapter-presence.gba", adapterProbe.data(), adapterProbe.size(), nullptr}};
    biosStartupMode = "Skip BIOS";
    const char *devices[] = {nullptr, "Link Cable", "Wireless Adapter", "Wireless Adapter First", "Auto"};
    for (const char *device : devices) {
        linkDeviceOption = device;
        assert(retro_load_game_special(linkSubsystem->id, pair, 2));
        for (unsigned pass = 0; pass < 2; ++pass) {
            if (pass) retro_reset();
            for (unsigned player = 0; player < 2; ++player) {
                auto *save = static_cast<uint8_t *>(retro_get_memory_data(linkSubsystem->roms[player].memory[0].type));
                assert(save); save[0] = 0x5A;
            }
            for (unsigned frame = 0; frame < 3; ++frame) retro_run();
            for (unsigned player = 0; player < 2; ++player) {
                const auto *save = static_cast<uint8_t *>(retro_get_memory_data(linkSubsystem->roms[player].memory[0].type));
                const bool wireless = device && (std::string(device) == "Wireless Adapter" ||
                                                 std::string(device) == "Wireless Adapter First");
                assert(save[0] == (wireless ? 0 : 0xFF));
            }
        }
        retro_unload_game();
    }
    auto rom = makeMultiplayerProbe(0x001F, 1, 0x1234, 0x6003);
    setTestHeader(rom, "BPEJ");
    const retro_game_info game{"original-cable-profile-probe.gba", rom.data(), rom.size(), nullptr};
    for (bool mismatch : {false, true}) {
        // A fresh install must advertise Cable and select it despite a wireless peer.
        linkDeviceOption = nullptr;
        biosStartupMode = "Skip BIOS";
        assert(retro_load_game(&game));
        sentNetpackets.clear(); logMessages.clear();
        netpacket->start(0, [](int, const void *data, size_t len, uint16_t) {
            const auto *bytes = static_cast<const uint8_t *>(data);
            sentNetpackets.emplace_back(bytes, bytes + len);
        }, nullptr);
        assert(netpacket->connected(1)); retro_run();
        assert(sentNetpackets.size() == 1 && sentNetpackets.front().size() == 36);
        auto startup = sentNetpackets.front(); assert(startup.back() == 1);
        if (mismatch) startup.back() = 0;
        receiveStartupReply(startup, 1); retro_run();
        assert(std::any_of(logMessages.begin(), logMessages.end(), [](const auto &s) {
            return s.find("buffered Pokemon cable") != std::string::npos;
        }));
        startup.back() = 1;
        checkHostReconnect(startup, "buffered Pokemon cable");
        netpacket->stop(); retro_unload_game();
    }
    linkDeviceOption = "Wireless Adapter"; biosStartupMode = "Automatic";
}

void runFrlgRev1CableCheck() {
    for (const char *code : {"AXVE", "AXPE"}) {
        std::vector<uint8_t> rom;
        setRev1Header(rom, code);
        assert(!LOTUSGBA::GbaSystem(std::move(rom)).hasPokemonRfuProfile());
    }
    // Original synthetic 16 MiB header ROM: English FireRed Rev 1 identity
    // must enter the Cable allowlist; a bad header complement must not.
    for (bool validHeader : {true, false}) {
        std::vector<uint8_t> rom(16u * 1024u * 1024u, 0);
        rom[0] = 0x2E; rom[3] = 0xEA; // b .
        setRev1Header(rom, "BPRE");
        if (!validHeader) rom[0xBD] ^= 0xFF;
        assert(LOTUSGBA::GbaSystem(rom).hasPokemonRfuProfile() == validHeader);
        constexpr char saveMarker[] = "FLASH1M_V103";
        std::copy(std::begin(saveMarker), std::end(saveMarker), rom.begin() + 0x1000);
        linkDeviceOption = "Link Cable";
        biosStartupMode = "Skip BIOS";
        const retro_game_info game{"frlg-rev1-probe.gba", rom.data(), rom.size(), nullptr};
        assert(retro_load_game(&game));
        sentNetpackets.clear(); logMessages.clear();
        netpacket->start(0, [](int, const void *data, size_t len, uint16_t) {
            const auto *bytes = static_cast<const uint8_t *>(data);
            sentNetpackets.emplace_back(bytes, bytes + len);
        }, nullptr);
        assert(netpacket->connected(1)); retro_run();
        assert(sentNetpackets.size() == 1 && sentNetpackets.front().size() == 36);
        auto startup = sentNetpackets.front();
        if (validHeader) {
            // Peer is LeafGreen Rev 1 (canonical identity, no RTC).
            constexpr uint64_t leafGreenRev1 = 0xfe856e8bdb61becaull;
            for (unsigned i = 0; i < 8; ++i)
                startup[5 + i] = static_cast<uint8_t>(leafGreenRev1 >> (8 * i));
        }
        receiveStartupReply(startup); retro_run();
        assert(std::any_of(logMessages.begin(), logMessages.end(), [validHeader](const auto &s) {
            return s.find(validHeader ? "buffered Pokemon cable (English FireRed/LeafGreen)"
                                      : "Unsupported cartridge compatibility") != std::string::npos;
        }));
        netpacket->stop(); retro_unload_game();
    }
    linkDeviceOption = "Wireless Adapter"; biosStartupMode = "Automatic";
}

// Synthetic header ROM for a Gen 3 profile. Hoenn titles
// carry the RTC marker, Kanto titles do not, matching the originals.
std::vector<uint8_t> makeJapaneseHeaderRom(const char *code, uint8_t revision,
                                           bool rtcMarker = true,
                                           size_t romSize = 16u * 1024u * 1024u) {
    assert(romSize >= 0x1100 + sizeof("SIIRTC_V001"));
    std::vector<uint8_t> rom(romSize, 0);
    rom[0] = 0x2E; rom[3] = 0xEA; // b .
    setTestHeader(rom, code, revision);
    constexpr char flash[] = "FLASH1M_V103";
    std::copy(std::begin(flash), std::end(flash), rom.begin() + 0x1000);
    const bool hoenn = std::string(code) == "AXVJ" ||
        std::string(code) == "AXPJ" || std::string(code) == "BPEJ";
    if (hoenn && rtcMarker) {
        constexpr char rtc[] = "SIIRTC_V001";
        std::copy(std::begin(rtc), std::end(rtc), rom.begin() + 0x1100);
    }
    return rom;
}

bool logContains(const char *needle) {
    return std::any_of(logMessages.begin(), logMessages.end(),
                       [needle](const std::string &message) {
                           return message.find(needle) != std::string::npos;
                       });
}

// Loads a synthetic local cartridge, starts Netplay as host and feeds a
// peer startup packet with the given identity/storage sizes.
void runCartridgeStartupCase(const std::vector<uint8_t> &rom, const char *device,
                            uint64_t peerIdentity,
                            uint32_t peerSaveSize, uint8_t peerRtcSize,
                            int peerDevice = -1) {
    linkDeviceOption = device;
    biosStartupMode = "Skip BIOS";
    const retro_game_info game{"japanese-profile-probe.gba", rom.data(),
                               rom.size(), nullptr};
    assert(retro_load_game(&game));
    sentNetpackets.clear(); logMessages.clear();
    netpacket->start(0, [](int, const void *data, size_t len, uint16_t) {
        const auto *bytes = static_cast<const uint8_t *>(data);
        sentNetpackets.emplace_back(bytes, bytes + len);
    }, nullptr);
    assert(netpacket->connected(1));
    retro_run();
    assert(sentNetpackets.size() == 1 && sentNetpackets.front().size() == 36);
    auto startup = sentNetpackets.front();
    for (unsigned i = 0; i < 8; ++i)
        startup[5 + i] = static_cast<uint8_t>(peerIdentity >> (8 * i));
    for (unsigned i = 0; i < 4; ++i)
        startup[21 + i] = static_cast<uint8_t>(peerSaveSize >> (8 * i));
    startup[25] = peerRtcSize;
    if (peerDevice >= 0)
        startup.back() = static_cast<uint8_t>(peerDevice);
    const auto localProfile = LOTUSGBA::PokemonLink::findProfile(
        LOTUSGBA::PokemonLink::cartridgeIdentity(rom));
    const auto peerProfile = LOTUSGBA::PokemonLink::findProfile(peerIdentity);
    const bool wireless = std::string(device) == "Wireless Adapter" &&
        startup.back() == 0 && localProfile && peerProfile &&
        localProfile->supports(LOTUSGBA::PokemonLink::LinkDevice::WirelessAdapter) &&
        peerProfile->supports(LOTUSGBA::PokemonLink::LinkDevice::WirelessAdapter);
    receiveStartupReply(startup, wireless ? 0 : 1);
    retro_run();
    netpacket->stop();
    retro_unload_game();
}

void runPairingMatrix() {
    using namespace LOTUSGBA::PokemonLink;
    // Independent groups keep coverage of every revision and both peer orders.
    enum Group { Unknown, EnglishCable, EnglishBoth, JapaneseCable, JapaneseBoth };
    struct Case { uint64_t id; Group group; };
    constexpr Case cases[] = {
        {RUBY_US_REV0, EnglishCable}, {RUBY_EN_REV1, EnglishCable}, {RUBY_EN_REV2, EnglishCable},
        {SAPPHIRE_US_REV0, EnglishCable}, {SAPPHIRE_EN_REV1, EnglishCable},
        {SAPPHIRE_EN_REV2, EnglishCable}, {POKEMON_EMERALD_US_ROM_FINGERPRINT, EnglishBoth},
        {FIRERED_US_REV0, EnglishBoth}, {FIRERED_US_REV1, EnglishBoth},
        {LEAFGREEN_US_REV0, EnglishBoth}, {LEAFGREEN_US_REV1, EnglishBoth},
        {RUBY_JP, JapaneseCable}, {SAPPHIRE_JP, JapaneseCable},
        {EMERALD_JP, JapaneseBoth}, {FIRERED_JP, JapaneseBoth}, {LEAFGREEN_JP, JapaneseBoth},
        {0, Unknown}, {1, Unknown}
    };
    static_assert(std::size(cases) == std::size(CARTRIDGE_PROFILES) + 2);
    const auto japanese = [](Group g) { return g == JapaneseCable || g == JapaneseBoth; };
    const auto cableOnly = [](Group g) { return g == EnglishCable || g == JapaneseCable; };
    for (const auto &a : cases) {
        const Cartridge local{a.id};
        assert(bool(local.profile) == (a.group != Unknown));
        assert(local.unverified() == japanese(a.group));
        for (const auto &b : cases) {
            for (auto device : {LinkDevice::LinkCable, LinkDevice::WirelessAdapter}) {
                auto expected = Pairing::Allowed;
                if (a.group != Unknown && b.group != Unknown && japanese(a.group) != japanese(b.group))
                    expected = Pairing::LanguageMismatch;
                else if (device == LinkDevice::WirelessAdapter && (cableOnly(a.group) || cableOnly(b.group)))
                    expected = Pairing::CableRequired;
                else if (a.id != b.id && (a.group == Unknown || b.group == Unknown))
                    expected = Pairing::UnknownPair;
                assert(pairing(device, local, Cartridge{b.id}) == expected);
            }
        }
    }

    // A future cable-only profile has the same admission policy as existing
    // cable-only cartridges, independent of its family or validation status.
    Cartridge synthetic{42};
    synthetic.profile = CartridgeProfile{42, "Synthetic", Language::English,
        Family::Kanto, Wireless::No, Rtc::No, Validation::Unverified};
    for (const Cartridge &peer : {synthetic, Cartridge{RUBY_US_REV0},
                                  Cartridge{POKEMON_EMERALD_US_ROM_FINGERPRINT}}) {
        assert(pairing(LinkDevice::WirelessAdapter, synthetic, peer) == Pairing::CableRequired);
        assert(pairing(LinkDevice::WirelessAdapter, peer, synthetic) == Pairing::CableRequired);
        assert(pairing(LinkDevice::LinkCable, synthetic, peer) == Pairing::Allowed);
        assert(pairing(LinkDevice::LinkCable, peer, synthetic) == Pairing::Allowed);
    }
    assert(pairing(LinkDevice::WirelessAdapter, synthetic, Cartridge{EMERALD_JP}) ==
           Pairing::LanguageMismatch);
}

void runJapaneseUnverifiedCheck() {
    using namespace LOTUSGBA::PokemonLink;
    // Even identical unknown peers cannot bypass local profile admission.
    for (const char *code : {"BPEE", "BPEJ"}) {
        auto rom = makeJapaneseEmeraldProfileProbeRom();
        setTestHeader(rom, code);
        if (std::string(code) == "BPEJ") rom[0xBD] ^= 1;
        const auto id = romFingerprint(rom);
        assert(cartridgeIdentity(rom) == id && !findProfile(id));
        assert(!LOTUSGBA::GbaSystem(rom).hasPokemonRfuProfile());
        runCartridgeStartupCase(rom, "Link Cable", id, 0, 0);
        assert(logContains("unsupported Pokemon Link Cable cartridge"));
        runCartridgeStartupCase(rom, "Wireless Adapter", id, 0, 0);
        assert(logContains("unsupported Pokemon Link Cable cartridge"));
    }
    // Canonical identities across revisions; bad complement stays unknown.
    assert(cartridgeIdentity(makeJapaneseHeaderRom("AXVJ", 0)) == RUBY_JP);
    assert(cartridgeIdentity(makeJapaneseHeaderRom("AXPJ", 0)) == SAPPHIRE_JP);
    // Japanese Ruby/Sapphire cartridges are 8 MiB; identity must not
    // depend on ROM size.
    constexpr size_t eightMiB = 8u * 1024u * 1024u;
    const auto rubyRom = makeJapaneseHeaderRom("AXVJ", 0, true, eightMiB);
    const auto sapphireRom = makeJapaneseHeaderRom("AXPJ", 0, true, eightMiB);
    assert(cartridgeIdentity(rubyRom) == RUBY_JP);
    assert(cartridgeIdentity(sapphireRom) == SAPPHIRE_JP);

    // The header table only covers English Kanto Rev 1. Other revisions
    // and unknown codes still use the whole-ROM fingerprint.
    for (const char *code : {"BPRE", "BPGE", "XXXX"}) {
        const auto rom = makeJapaneseHeaderRom(code, 0, false, eightMiB);
        assert(cartridgeIdentity(rom) == romFingerprint(rom));
    }
    std::vector<uint8_t> shortHeader(rubyRom.begin(), rubyRom.begin() + 0xBD);
    assert(cartridgeIdentity(shortHeader) == romFingerprint(shortHeader));
    assert(LOTUSGBA::GbaSystem(makeJapaneseHeaderRom("BPRJ", 1, false, eightMiB))
               .hasPokemonRfuProfile());
    assert(cartridgeIdentity(makeJapaneseHeaderRom("BPEJ", 0)) == EMERALD_JP);
    assert(cartridgeIdentity(makeJapaneseHeaderRom("BPRJ", 0)) == FIRERED_JP);
    assert(cartridgeIdentity(makeJapaneseHeaderRom("BPRJ", 1)) == FIRERED_JP);
    assert(cartridgeIdentity(makeJapaneseHeaderRom("BPGJ", 0)) == LEAFGREEN_JP);
    // Canonical identity is intentional: differing whole-ROM fingerprints
    // of recognized Japanese Emerald cartridges share one profile.
    auto emeraldVariant = makeJapaneseHeaderRom("BPEJ", 0);
    emeraldVariant[0x2000] = 0x5A;
    assert(romFingerprint(emeraldVariant) !=
           romFingerprint(makeJapaneseHeaderRom("BPEJ", 0)));
    assert(cartridgeIdentity(emeraldVariant) == EMERALD_JP);
    auto badHeader = makeJapaneseHeaderRom("BPRJ", 0);
    badHeader[0xBD] ^= 0xFF;
    assert(cartridgeIdentity(badHeader) == romFingerprint(badHeader));
    assert(LOTUSGBA::GbaSystem(makeJapaneseHeaderRom("BPEJ", 0))
               .hasPokemonRfuProfile());
    assert(LOTUSGBA::GbaSystem(makeJapaneseHeaderRom("BPGJ", 1)).hasPokemonRfuProfile());
    LOTUSGBA::GbaSystem fireRed(makeJapaneseHeaderRom("BPRJ", 1));
    assert(fireRed.hasPokemonRfuProfile());
    LOTUSGBA::GbaSystem ruby(makeJapaneseHeaderRom("AXVJ", 0));
    assert(!ruby.hasPokemonRfuProfile());
    LOTUSGBA::GbaSystem badFireRed(badHeader);
    assert(!badFireRed.hasPokemonRfuProfile());

    constexpr uint32_t flashSave = 131072;
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPEJ", 0),
                           "Wireless Adapter", EMERALD_JP,
                           flashSave, 24);
    assert(logContains("independent-clock Emerald RFU link"));
    assert(logContains("unverified Japanese pairing"));
    runCartridgeStartupCase(emeraldVariant, "Wireless Adapter",
                           EMERALD_JP, flashSave, 24);
    assert(logContains("independent-clock Emerald RFU link"));
    for (uint64_t peer : {FIRERED_JP, LEAFGREEN_JP}) {
        runCartridgeStartupCase(makeJapaneseHeaderRom("BPEJ", 0),
                               "Wireless Adapter", peer,
                               flashSave, 0);
        assert(logContains("independent-clock Emerald RFU link"));
    }
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPRJ", 0),
                           "Wireless Adapter", EMERALD_JP,
                           flashSave, 24);
    assert(logContains("FireRed/LeafGreen RFU link"));
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPEJ", 0),
                           "Wireless Adapter",
                           0xf2380811e03f0662ull, flashSave, 24);
    assert(logContains("Japanese and English cartridges cannot link "
                       "with each other."));
    assert(!logContains("RFU link"));

    runCartridgeStartupCase(rubyRom, "Link Cable", SAPPHIRE_JP, flashSave, 24);
    assert(logContains("unverified Japanese pairing: Japanese Ruby (AXVJ) "
                       "<-> Japanese Sapphire (AXPJ)"));
    assert(logContains("buffered Pokemon cable (unverified Japanese profile)"));
    assert(!logContains("discovery probe progress enabled"));
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPEJ", 0), "Link Cable",
                           EMERALD_JP, flashSave, 24);
    assert(logContains("Emerald cable host: "
                       "discovery probe progress enabled (6 frames)"));
    assert(logContains("buffered Pokemon cable (unverified Japanese profile)"));
    for (const char *code : {"AXPJ", "BPRJ", "BPGJ"}) {
        runCartridgeStartupCase(makeJapaneseHeaderRom(code, 0), "Link Cable",
                               EMERALD_JP, flashSave, 24);
        assert(logContains("buffered Pokemon cable (unverified Japanese profile)"));
        assert(!logContains("discovery probe progress enabled"));
    }
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPRJ", 1),
                           "Wireless Adapter", LEAFGREEN_JP,
                           flashSave, 0);
    assert(logContains("unverified Japanese cartridge profile: "
                       "Japanese FireRed (BPRJ) revision 1"));
    assert(logContains("FireRed/LeafGreen RFU link"));

    // English Ruby/Sapphire have the same hardware limitation.
    for (uint64_t peer : {RUBY_US_REV0, RUBY_EN_REV1, RUBY_EN_REV2,
                          SAPPHIRE_US_REV0, SAPPHIRE_EN_REV1, SAPPHIRE_EN_REV2}) {
        runCartridgeStartupCase(makeJapaneseHeaderRom("BPRE", 1),
                               "Wireless Adapter", peer, flashSave, 24);
        assert(logContains("buffered Pokemon cable"));
        assert(!logContains("Japanese Ruby/Sapphire"));
        assert(!logContains("RFU link"));
    }
    runCartridgeStartupCase(makeJapaneseHeaderRom("AXVJ", 0),
                           "Wireless Adapter", RUBY_JP,
                           flashSave, 24);
    assert(!logContains("Japanese Ruby/Sapphire"));
    assert(logContains("buffered Pokemon cable"));
    assert(!logContains("RFU link"));
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPEJ", 0),
                           "Wireless Adapter", SAPPHIRE_JP,
                           flashSave, 24);
    assert(!logContains("Japanese Ruby/Sapphire"));
    assert(logContains("buffered Pokemon cable"));
    assert(!logContains("RFU link"));
    runCartridgeStartupCase(makeJapaneseHeaderRom("AXVJ", 0), "Link Cable",
                           0xf2380811e03f0662ull, flashSave, 24);
    assert(logContains("Japanese and English cartridges cannot link "
                       "with each other."));
    assert(!logContains("buffered Pokemon cable"));
    // Cross-language outranks Wireless guidance: Japanese Ruby/Sapphire
    // against English over Wireless must not suggest Link Cable, which
    // still cannot cross language. Local side is English FireRed Rev 1.
    for (uint64_t peer : {RUBY_JP, SAPPHIRE_JP}) {
        runCartridgeStartupCase(makeJapaneseHeaderRom("BPRE", 1),
                               "Wireless Adapter", peer,
                               flashSave, 24);
        assert(logContains("Japanese and English cartridges cannot "
                           "link with each other."));
        assert(!logContains("Use Link Cable"));
        assert(!logContains("RFU link"));
    }
    // Different manual preferences negotiate Cable for the unverified mixed pair.
    for (const char *device : {"Wireless Adapter", "Link Cable"}) {
        runCartridgeStartupCase(makeJapaneseHeaderRom("BPEJ", 0), device, FIRERED_JP,
                               flashSave, 0, std::string(device) == "Link Cable" ? 0 : 1);
        assert(logContains("buffered Pokemon cable"));
    }
    runCartridgeStartupCase(makeJapaneseHeaderRom("XXXX", 0), "Link Cable",
                           RUBY_JP, flashSave, 24);
    assert(logContains("Unsupported cartridge compatibility"));
    assert(!logContains("buffered Pokemon cable"));
    runCartridgeStartupCase(makeJapaneseHeaderRom("AXVJ", 0), "Link Cable",
                           0x0123456789abcdefull, flashSave, 24);
    assert(logContains("Unsupported cartridge compatibility"));
    assert(!logContains("buffered Pokemon cable"));

    // RTC / peer save-size mismatches log and continue, never block.
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPRJ", 0), "Link Cable",
                           EMERALD_JP, 65536, 24);
    assert(logContains("peer save size differs"));
    assert(logContains("peer RTC sizes differ"));
    assert(logContains("buffered Pokemon cable (unverified Japanese profile)"));
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPRJ", 0), "Link Cable",
                           EMERALD_JP, flashSave, 0);
    assert(logContains("peer RTC size 0 is anomalous for Japanese Emerald"));
    assert(logContains("buffered Pokemon cable (unverified Japanese profile)"));
    runCartridgeStartupCase(makeJapaneseHeaderRom("BPEJ", 0, false),
                           "Link Cable", RUBY_JP, flashSave, 24);
    assert(logContains("local RTC size 0 is anomalous for Japanese Emerald"));
    assert(logContains("buffered Pokemon cable (unverified Japanese profile)"));

    linkDeviceOption = "Wireless Adapter";
    biosStartupMode = "Automatic";
}

namespace SessionChecks {
using Packet = std::vector<uint8_t>;
std::deque<Packet> incoming;

void receive(const Packet &packet, uint16_t peer = 1) {
    if (peer == 1 && packet.size() == 36 && packet[4] == 0 && packet[34] == 0xFF)
        receiveStartupReply(packet);
    else
        netpacket->receive(packet.data(), packet.size(), peer);
}

Packet packet(uint8_t type, size_t payload) {
    Packet result{'L', 'G', 'B', 'A', type};
    result.resize(5 + payload);
    return result;
}

size_t sent(uint8_t type) {
    return static_cast<size_t>(std::count_if(sentNetpackets.begin(), sentNetpackets.end(),
        [type](const Packet &p) { return p.at(4) == type; }));
}

Packet begin(bool wireless, bool client = false) {
    auto rom = wireless ? makeJapaneseEmeraldProfileProbeRom()
                        : makeMultiplayerProbe(31, 1, 0x1234, 0x6003);
    setTestHeader(rom, "BPEJ");
    linkDeviceOption = wireless ? "Wireless Adapter" : "Link Cable";
    biosStartupMode = "Skip BIOS";
    retro_game_info game{"session.gba", rom.data(), rom.size(), nullptr};
    assert(retro_load_game(&game));
    sentNetpackets.clear();
    logMessages.clear();
    frontendMessages.clear();
    netpacket->start(client ? 1 : 0, [](int, const void *data, size_t len, uint16_t) {
        const auto *bytes = static_cast<const uint8_t *>(data);
        sentNetpackets.emplace_back(bytes, bytes + len);
    }, [] {
        while (!incoming.empty()) {
            receive(incoming.front());
            incoming.pop_front();
        }
    });
    if (client) return {};
    assert(netpacket->connected(1));
    netpacket->poll();
    assert(sent(0) == 1 && sentNetpackets.front().size() == 36);
    return sentNetpackets.front();
}

void finish() {
    assert(incoming.empty());
    pressedJoypad = 0;
    netpacket->stop();
    retro_unload_game();
    biosStartupMode = "Automatic";
    linkDeviceOption = "Wireless Adapter";
}

void startupFailureAndOptionReload() {
    auto hostStartup = begin(false);
    finish();
    // Legacy v16 offer must fail without rebuilding the local guest.
    hostStartup.erase(hostStartup.begin() + 26, hostStartup.end() - 1);
    begin(true, true);
    auto *system = &NetplayTest::system();
    receive(hostStartup, 0);
    assert(frontendMessages.size() == 1);
    assert(frontendMessages.back().find("protocol mismatch") != std::string::npos);
    assert(&NetplayTest::system() == system);
    finish();

    // A long Startup wait warns once (frame-counted, warn-only) and keeps
    // the session alive: no rejection, no guest rebuild, no repeated
    // message. A peer in a menu or a paused frontend must not fail setup.
    for (bool client : {false, true}) {
        extendedMessages = !client;
        begin(false, client);
        auto *waitingSystem = &NetplayTest::system();
        NetplayTest::advanceStartupWaitToWarning();
        retro_run();
        assert(frontendMessages.size() == 1);
        assert(frontendMessages.back().find("still waiting") != std::string::npos);
        assert(sent(14) == 0);
        assert(&NetplayTest::system() == waitingSystem);
        retro_run();
        assert(frontendMessages.size() == 1);
        finish();
    }
    extendedMessages = true;

    receive(begin(false));
    netpacket->poll();
    system = &NetplayTest::system();
    frontendMessages.clear();
    linkDeviceOption = "Wireless Adapter";
    optionsUpdated = true;
    retro_run();
    assert(frontendMessages.size() == 1);
    assert(frontendMessages.back().find("next Netplay peer") != std::string::npos);
    assert(!NetplayTest::system().hasPokemonRfuProfile());
    assert(&NetplayTest::system() == system);
    netpacket->disconnected(1);
    sentNetpackets.clear();
    assert(netpacket->connected(1));
    netpacket->poll();
    assert(sentNetpackets.front().back() == 0);
    receive(sentNetpackets.front());
    netpacket->poll();
    assert(NetplayTest::system().hasPokemonRfuProfile());
    finish();
}

// Exercise each endpoint's real callback sequence using its own cartridge and
// preference. Replaying the captured packets lets one statically linked core
// stand in for both endpoints while preserving the protocol bytes.
void cablePriorityMatrix() {
    const char *choices[] = {"Wireless Adapter First", "Link Cable"};
    const auto start = [](const char *code, const char *choice, bool client) {
        auto rom = makeJapaneseHeaderRom(code, 0);
        linkDeviceOption = choice;
        biosStartupMode = "Skip BIOS";
        retro_game_info game{"cable-priority-matrix.gba", rom.data(), rom.size(), nullptr};
        assert(retro_load_game(&game));
        sentNetpackets.clear(); logMessages.clear(); frontendMessages.clear();
        netpacket->start(client ? 1 : 0, [](int, const void *data, size_t size, uint16_t) {
            const auto *bytes = static_cast<const uint8_t *>(data);
            sentNetpackets.emplace_back(bytes, bytes + size);
        }, nullptr);
        if (!client) {
            assert(netpacket->connected(1));
            netpacket->poll();
        }
    };
    struct Storage {
        uint8_t *save = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        uint8_t *rtc = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_RTC));
        LOTUSGBA::GbaSystem *system = &NetplayTest::system();
        explicit Storage(uint8_t mark) {
            assert(save && rtc);
            save[100] = mark;
        }
        void check(bool rebuilt, uint8_t mark) const {
            assert((system != &NetplayTest::system()) == rebuilt);
            assert(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == save && save[100] == mark);
            assert(retro_get_memory_data(RETRO_MEMORY_RTC) == rtc);
        }
    };
    for (const auto &[hostCode, clientCode] : std::array<std::pair<const char *, const char *>, 3>{{
             {"BPEJ", "BPEJ"}, {"BPEJ", "AXVJ"}, {"AXVJ", "BPEJ"}}}) {
        for (unsigned host = 0; host < 2; ++host) {
            for (unsigned client = 0; client < 2; ++client) {
                const bool ruby = std::string(hostCode) == "AXVJ" || std::string(clientCode) == "AXVJ";
                const bool wireless = !ruby && host == 0 && client == 0;
                start(hostCode, choices[host], false);
                const auto offer = sentNetpackets.front();
                finish();

                start(clientCode, choices[client], true);
                Storage clientStorage(0x52);
                receive(offer, 0);
                netpacket->poll();
                clientStorage.check(false, 0x52);
                assert(sent(0) == 1);
                auto reply = sentNetpackets.front();
                assert(reply[34] == (wireless ? 0 : 1));
                finish();

                start(hostCode, choices[host], false);
                Storage hostStorage(0x31);
                const auto freshOffer = sentNetpackets.front();
                std::copy_n(freshOffer.begin() + 13, 8, reply.begin() + 13);
                std::copy_n(freshOffer.begin() + 26, 8, reply.begin() + 26);
                receive(reply);
                hostStorage.check(false, 0x31);
                assert(sent(13) == 1);
                const auto confirmation = sentNetpackets.back();
                netpacket->poll();
                hostStorage.check(true, 0x31);
                assert(NetplayTest::system().hasPokemonRfuProfile() == wireless);
                assert(std::any_of(frontendMessages.begin(), frontendMessages.end(), [wireless](const auto &message) {
                    return message.find(wireless ? "selected Wireless Adapter" : "selected Link Cable") != std::string::npos;
                }));
                const auto *hostSystem = &NetplayTest::system();
                netpacket->poll();
                assert(&NetplayTest::system() == hostSystem);
                finish();

                start(clientCode, choices[client], true);
                Storage confirmedStorage(0x52);
                receive(freshOffer, 0);
                netpacket->poll();
                assert(sentNetpackets.front() == reply);
                receive(confirmation, 0);
                confirmedStorage.check(false, 0x52);
                netpacket->poll();
                confirmedStorage.check(true, 0x52);
                assert(logContains(wireless ? "RFU link" : "buffered Pokemon cable"));
                assert(NetplayTest::system().hasPokemonRfuProfile() == wireless);
                assert(std::any_of(frontendMessages.begin(), frontendMessages.end(), [wireless](const auto &message) {
                    return message.find(wireless ? "selected Wireless Adapter" : "selected Link Cable") != std::string::npos;
                }));
                finish();
            }
        }
    }
    // The two-choice protocol still rejects unknown and cross-language peer identities, and a
    // legacy v16 reply is rejected in the opposite host/client direction.
    for (uint64_t peer : {LOTUSGBA::PokemonLink::POKEMON_EMERALD_US_ROM_FINGERPRINT,
                          uint64_t{0x1234}}) {
        start("BPEJ", "Link Cable", false);
        Storage storage(0x32);
        auto reply = sentNetpackets.front();
        for (unsigned i = 0; i < 8; ++i)
            reply[5 + i] = static_cast<uint8_t>(peer >> (8 * i));
        receiveStartupReply(reply, 1);
        netpacket->poll();
        storage.check(false, 0x32);
        assert(sent(14) == 1);
        assert(logContains(peer == 0x1234 ? "Unsupported cartridge compatibility" :
                                           "Japanese and English cartridges cannot link"));
        finish();
    }
    start("BPEJ", "Link Cable", false);
    Storage legacyStorage(0x32);
    auto legacy = sentNetpackets.front();
    legacy.erase(legacy.begin() + 26, legacy.end() - 1);
    legacy.back() = 1;
    receive(legacy);
    netpacket->poll();
    legacyStorage.check(false, 0x32);
    assert(logContains("protocol mismatch"));
    finish();

    // An old response cannot activate a new peer with the same ID.
    start("BPEJ", "Link Cable", false);
    auto stale = sentNetpackets.front();
    netpacket->disconnected(1);
    assert(netpacket->connected(1));
    netpacket->poll();
    Storage rejoinStorage(0x33);
    receiveStartupReply(stale, 0);
    netpacket->poll();
    rejoinStorage.check(false, 0x33);
    assert(logContains("Startup session ID"));
    finish();

    // A confirmation arriving after the long-wait warning still completes
    // Startup and rebuilds the guest with its save and RTC storage.
    start("BPEJ", "Link Cable", false);
    const auto offer = sentNetpackets.front();
    finish();
    start("BPEJ", "Link Cable", true);
    Storage storage(0x53);
    receive(offer, 0);
    netpacket->poll();
    auto confirmation = packet(13, 9);
    std::copy_n(offer.begin() + 26, 8, confirmation.begin() + 5);
    confirmation[13] = 1;
    NetplayTest::advanceStartupWaitToWarning();
    netpacket->poll();
    assert(frontendMessages.size() == 1);
    assert(frontendMessages.back().find("still waiting") != std::string::npos);
    storage.check(false, 0x53);
    receive(confirmation, 0);
    netpacket->poll();
    storage.check(true, 0x53);
    assert(sent(14) == 0);
    finish();
}

void startupOrdering() {
    // Replay the actual first guest frame, changing only the poll boundary.
    const auto host = begin(false);
    finish();
    begin(false, true);
    receive(host, 0);
    netpacket->poll();
    auto confirmation = packet(13, 9);
    std::copy_n(host.begin() + 26, 8, confirmation.begin() + 5);
    confirmation[13] = 1;
    receive(confirmation, 0);
    pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_A;
    retro_run();
    auto client = sentNetpackets;
    assert(client.at(0).size() == 36 && client[0][4] == 0 && sent(1) == 1 && sent(4));
    finish();
    for (bool batch : {false, true}) {
        const auto startup = begin(false);
        std::copy_n(startup.begin() + 13, 8, client[0].begin() + 13);
        std::copy_n(startup.begin() + 26, 8, client[0].begin() + 26);
        incoming.push_back(client.front());
        if (!batch) netpacket->poll();
        incoming.insert(incoming.end(), client.begin() + 1, client.end());
        pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_A;
        for (int frame = 0; frame < 8 && !sent(2); ++frame) retro_run();
        assert(sent(2) == 1 && (NetplayTest::system().read16(0x04000128) & 8));
        finish();
    }

    // A newer low overrides an earlier high. Progress alone cannot raise SD.
    for (bool toggle : {false, true}) {
        receive(begin(false));
        auto ready = packet(1, 9);
        ready[5] = 1;
        if (toggle) {
            receive(ready);
            receive(packet(1, 9));
        }
        auto frame = packet(4, 8);
        frame[5] = 3;
        receive(frame);
        netpacket->poll();
        auto &system = NetplayTest::system();
        assert(!system.receiveRemoteMultiplayerFrame(2));
        assert(!(system.read16(0x04000128) & 8));
        receive(ready);
        pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_A;
        retro_run();
        assert(sent(2) == 1);
        finish();
    }
}

void fillReceiver(bool wireless) {
    auto &system = NetplayTest::system();
    if (wireless) {
        bootRfuAdapter(system);
        assert(runRfuCommand(system, 0x19).acknowledgement == 0x99660099);
        receive({'L', 'G', 'B', 'A', 7, 1, 0, 0, 0, 2, 0, 1, 0});
        const auto &result = sentNetpackets.back();
        assert(result.at(4) == 8 && result.at(12) == 1);
    } else {
        // Raw discovery consumes late blocks without filling the buffered queue.
        system.write16(0x04000134, 0);
        system.write16(0x04000128, 0x2000);
        auto ready = packet(1, 9);
        ready[5] = 1;
        receive(ready);
        system.write16(0x0400012A, 0x8FFF);
        system.write16(0x04000128, 0x6083);
        if (!sent(2)) retro_run();
        assert(sent(2) == 1);
        receive({'L', 'G', 'B', 'A', 3, 1, 0, 0, 0, 0xA0, 0xB9});
        retro_run();
        assert(system.remoteMultiplayerBufferedProtocolActive());
    }
    const size_t capacity = wireless ? LOTUSGBA::GbaRfuDataChannel::MAX_QUEUED_MESSAGES
                                     : LOTUSGBA::GbaSystem::REMOTE_MULTIPLAYER_DATA_BLOCK_QUEUE_LIMIT;
    for (size_t n = 1; n <= capacity + 1; ++n) {
        auto data = packet(wireless ? 9 : 5, wireless ? 10 : 22);
        data[5] = static_cast<uint8_t>(n);
        if (wireless) data[9] = data[10] = 1;
        receive(data);
    }
    assert(sent(wireless ? 10 : 12) == capacity && NetplayTest::pending() == 1);
}

void failureBoundary() {
    for (bool wireless : {false, true}) {
        for (bool full : {false, true}) {
            const auto startup = begin(wireless);
            receive(startup);
            netpacket->poll();
            if (full) fillReceiver(wireless);
            sentNetpackets.clear();
            incoming.push_back(startup); // Duplicate Startup fails inside pollReceive.
            for (int poll = 0; poll < 3; ++poll) {
                netpacket->poll();
                assert(logContains("Invalid GBA Netplay startup"));
                assert(!NetplayTest::pending() && sentNetpackets.empty());
                assert(!NetplayTest::system().remoteMultiplayerBufferedProtocolActive());
            }
            finish();
        }
    }
}

void deviceRouting() {
    // Payload sizes in wire order, excluding the five-byte packet prefix.
    constexpr size_t sizes[] = {0, 9, 15, 6, 8, 22, 30, 8, 8, 6, 4, 0, 4};
    for (uint8_t type = 1; type <= 12; ++type) {
        const bool cable = type <= 5 || type == 12;
        for (bool early : {false, true}) {
            const bool wireless = cable; // Select the opposite device.
            const auto startup = begin(wireless);
            receive(startup);
            if (!early) netpacket->poll();
            sentNetpackets.clear();
            receive(packet(type, sizes[type]));
            netpacket->poll();
            assert(logContains("packet for wrong link device"));
            assert(sentNetpackets.empty() && !NetplayTest::pending());
            finish();
        }
        // Even snapshots require a valid peer Startup. Commands need an active device.
        const auto startup = begin(!cable);
        if (type != 1 && type != 4) receive(startup);
        receive(packet(type, sizes[type]));
        assert(logContains("packet before device configuration"));
        finish();
    }
}
} // namespace SessionChecks

void runRemoteRfuNetpacketCheck(const char *kanto = nullptr) {
    assert(netpacket);
    auto rom = makeJapaneseEmeraldProfileProbeRom();
    if (kanto) {
        setRev1Header(rom, kanto);
        constexpr char flash[] = "FLASH1M_V103";
        std::copy(std::begin(flash), std::end(flash), rom.begin() + 0x1000);
    }
    const retro_game_info game{"emerald-rfu-probe.gba", rom.data(), rom.size(), nullptr};
    biosStartupMode = "Skip BIOS";
    assert(retro_load_game(&game));

    sentNetpackets.clear();
    logMessages.clear();
    netpacket->start(0, [](int flags, const void *data, size_t len, uint16_t id) {
        assert(id == 1 && (flags & RETRO_NETPACKET_RELIABLE));
        const auto *bytes = static_cast<const uint8_t *>(data);
        sentNetpackets.emplace_back(bytes, bytes + len);
    }, nullptr);
    assert(netpacket->connected(1));
    retro_run();
    assert(sentNetpackets.size() == 1);
    auto startup = sentNetpackets.front();
    assert(startup.size() == 36 && startup[4] == 0 && startup.back() == 0);
    if (kanto) {
        // Model the peer's English Emerald startup, including its own RTC.
        constexpr uint64_t peer = 0xf2380811e03f0662ull;
        for (unsigned i = 0; i < 8; ++i)
            startup[5 + i] = static_cast<uint8_t>(peer >> (8 * i));
        startup[25] = 24;
    }
    receiveStartupReply(startup);
    retro_run();
    assert(std::any_of(logMessages.begin(), logMessages.end(), [kanto](const auto &message) {
        return message.find(kanto ? "FireRed/LeafGreen RFU link" : "independent-clock Emerald RFU link") != std::string::npos;
    }));

    const auto makeRfuPacket = [](uint8_t type, uint32_t sequence,
                                  uint16_t firstId, uint16_t secondId) {
        std::vector<uint8_t> packet{'L', 'G', 'B', 'A', type};
        const auto append = [&packet](uint64_t value, unsigned count) {
            for (unsigned index = 0; index < count; ++index)
                packet.push_back(static_cast<uint8_t>(value >> (index * 8)));
        };
        append(sequence, 4);
        append(firstId, 2);
        append(secondId, 2);
        return packet;
    };
    std::vector<uint8_t> advertisement{'L', 'G', 'B', 'A', 6};
    const auto appendAdvertisementInteger = [&advertisement](uint64_t value,
                                                               unsigned count) {
        for (unsigned index = 0; index < count; ++index)
            advertisement.push_back(static_cast<uint8_t>(value >> (index * 8)));
    };
    appendAdvertisementInteger(1, 4);
    appendAdvertisementInteger(2, 2);
    for (uint32_t word : {0x454D4552u, 0x414C4420u, 1u, 2u, 3u, 4u}) {
        for (unsigned index = 0; index < 4; ++index)
            advertisement.push_back(static_cast<uint8_t>(word >> (index * 8)));
    }
    netpacket->receive(advertisement.data(), advertisement.size(), 1);

    auto connectionRequest = makeRfuPacket(7, 1, 2, 1);
    sentNetpackets.clear();
    netpacket->receive(connectionRequest.data(), connectionRequest.size(), 1);
    const auto resultPacket = std::find_if(sentNetpackets.begin(), sentNetpackets.end(),
        [](const auto &packet) { return packet.size() >= 5 && packet[4] == 8; });
    assert(resultPacket != sentNetpackets.end());
    const auto &connectionResult = *resultPacket;
    assert(connectionResult.size() == 13 && connectionResult[4] == 8);
    assert(connectionResult[5] == 1 && connectionResult[6] == 0 &&
           connectionResult[7] == 0 && connectionResult[8] == 0);
    assert(connectionResult[9] == 2 && connectionResult[10] == 0);
    assert(connectionResult[11] == 0 && connectionResult[12] == 0);
    // A data message already in transit after RFU reset is dropped and ACKed;
    // the frontend session remains alive instead of entering a permanent wait.
    std::vector<uint8_t> staleData{'L', 'G', 'B', 'A', 9,
                                   1, 0, 0, 0, 1, 1,
                                   0xDD, 0xCC, 0xBB, 0xAA};
    sentNetpackets.clear();
    netpacket->receive(staleData.data(), staleData.size(), 1);
    assert(sentNetpackets.size() == 1);
    assert(sentNetpackets.front().size() == 9 &&
           sentNetpackets.front()[4] == 10);
    assert(std::none_of(logMessages.begin(), logMessages.end(), [](const auto &message) {
        return message.find("GBA rejected remote RFU data") != std::string::npos;
    }));

    const std::vector<uint8_t> resetPacket{'L', 'G', 'B', 'A', 11};
    netpacket->receive(resetPacket.data(), resetPacket.size(), 1);
    netpacket->receive(resetPacket.data(), resetPacket.size(), 1);
    // Duplicate reset must not restart the ordered stream or mint credit.
    staleData[5] = 2;
    netpacket->receive(staleData.data(), staleData.size(), 1);
    assert(sentNetpackets.size() == 2);
    assert(sentNetpackets.back() ==
           std::vector<uint8_t>({'L', 'G', 'B', 'A', 10, 2, 0, 0, 0}));
    assert(std::any_of(logMessages.begin(), logMessages.end(), [](const auto &message) {
        return message.find("peer reset the RFU adapter link") !=
               std::string::npos;
    }));
    assert(std::none_of(logMessages.begin(), logMessages.end(), [](const auto &message) {
        return message.find("Invalid GBA RFU") != std::string::npos ||
               message.find("GBA rejected remote RFU") != std::string::npos;
    }));

    checkHostReconnect(startup, kanto ? "FireRed/LeafGreen RFU link"
                                      : "independent-clock Emerald RFU link");
    netpacket->stop();
    retro_unload_game();
    biosStartupMode = "Automatic";
}

void runOptionalBiosCheck() {
    const auto directory = std::filesystem::temp_directory_path() /
                           "lotusgba_core_test_system";
    std::filesystem::create_directories(directory);
    const auto biosPath = directory / "gba_bios.bin";
    std::vector<uint8_t> bios(0x4000, 0);
    constexpr uint32_t loadPcFromLiteral = 0xE51FF004; // ldr pc, [pc, #-4]
    constexpr uint32_t cartridgeEntry = 0x08000000;
    for (unsigned byte = 0; byte < 4; ++byte) {
        bios[byte] = static_cast<uint8_t>(loadPcFromLiteral >> (byte * 8));
        bios[4 + byte] = static_cast<uint8_t>(cartridgeEntry >> (byte * 8));
    }
    {
        std::ofstream file(biosPath, std::ios::binary | std::ios::trunc);
        assert(file.good());
        file.write(reinterpret_cast<const char *>(bios.data()),
                   static_cast<std::streamsize>(bios.size()));
        assert(file.good());
    }

    systemDirectoryPath = directory.string();
    biosStartupMode = "Use BIOS";
    auto rom = makeGbaMode3BootRom();
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    videoReceived = false;
    receivedPixels.clear();
    assert(retro_load_game(&game));
    retro_run();
    retro_run();
    runUntilSolidRed();
    assert(videoReceived);
    assert(receivedWidth == 240 && receivedHeight == 160);
    if (selectedFormat == RETRO_PIXEL_FORMAT_XRGB8888) {
        for (uint32_t pixel : receivedPixels)
            assert(pixel == 0x00FF0000);
    } else {
        for (uint32_t pixel : receivedPixels)
            assert(pixel == 0x7C00);
    }
    retro_unload_game();

    // Netplay recreates the console after metadata negotiation. A synthetic
    // BIOS writes a battery marker so the test observes actual BIOS execution
    // both on content load and after the Netplay restart (not just a log).
    constexpr uint32_t markerBios[] = {
        0xE3A0040E, // mov r0, #0x0E000000
        0xE3A0105A, // mov r1, #0x5A
        0xE5C01010, // strb r1, [r0, #16]
        0xE51FF004, // ldr pc, [pc, #-4]
        0x08000000,
    };
    std::fill(bios.begin(), bios.end(), 0);
    for (size_t index = 0; index < std::size(markerBios); ++index)
        for (unsigned byte = 0; byte < 4; ++byte)
            bios[index * 4 + byte] = static_cast<uint8_t>(
                markerBios[index] >> (byte * 8));
    {
        std::ofstream file(biosPath, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(bios.data()),
                   static_cast<std::streamsize>(bios.size()));
        assert(file.good());
    }
    rom = makeJapaneseEmeraldProfileProbeRom();
    constexpr char saveMarker[] = "SRAM_V113";
    rom.insert(rom.end(), std::begin(saveMarker), std::end(saveMarker));
    game.data = rom.data();
    game.size = rom.size();
    assert(retro_load_game(&game));
    auto *save = static_cast<uint8_t *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    assert(save);
    retro_run();
    assert(save[16] == 0x5A);
    save[16] = 0;
    sentNetpackets.clear();
    netpacket->start(0, [](int, const void *data, size_t len, uint16_t) {
        const auto *bytes = static_cast<const uint8_t *>(data);
        sentNetpackets.emplace_back(bytes, bytes + len);
    }, nullptr);
    assert(netpacket->connected(1));
    retro_run();
    assert(sentNetpackets.size() == 1);
    const auto startup = sentNetpackets.front();
    receiveStartupReply(startup);
    retro_run();
    assert(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == save);
    assert(save[16] == 0x5A);
    retro_unload_game();
    biosStartupMode = "Automatic";
    systemDirectoryPath.clear();
    std::filesystem::remove_all(directory);
}

void runFlashBatteryMemoryCheck() {
    biosStartupMode = "Skip BIOS";
    auto rom = makeFlash1mMode3Rom();
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    assert(retro_load_game(&game));

    constexpr size_t flashSize = 128 * 1024;
    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    assert(saveRam != nullptr);
    assert(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == flashSize);
    assert(saveRam[0] == 0xFF && saveRam[0x1234] == 0xFF);
    saveRam[0x1234] = 0x5A; // Simulate a frontend restoring battery data.

    retro_reset();
    auto *afterReset = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    assert(afterReset == saveRam && afterReset[0x1234] == 0x5A);
    std::vector<uint8_t> savedBattery(afterReset, afterReset + flashSize);

    retro_unload_game();
    assert(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == nullptr);
    assert(retro_load_game(&game));
    auto *reloadedSave = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    assert(reloadedSave != nullptr);
    assert(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == flashSize);
    std::copy(savedBattery.begin(), savedBattery.end(), reloadedSave);
    assert(reloadedSave[0x1234] == 0x5A);

    retro_unload_game();
    biosStartupMode = "Automatic";
}

void runSaveMemoryTypeCheck(const char *marker, size_t expectedSize) {
    biosStartupMode = "Skip BIOS";
    auto rom = makeSaveMarkerMode3Rom(marker);
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    assert(retro_load_game(&game));

    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    assert(saveRam != nullptr);
    assert(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == expectedSize);
    assert(saveRam[0] == 0xFF);
    saveRam[0] = 0x6D;
    retro_reset();
    assert(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == saveRam);
    assert(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == expectedSize);
    assert(saveRam[0] == 0x6D);

    retro_unload_game();
    biosStartupMode = "Automatic";
}

void runRtcMemoryCheck() {
    biosStartupMode = "Skip BIOS";
    auto rom = makeSaveMarkerMode3Rom("FLASH1M_V103");
    constexpr char rtcMarker[] = "SIIRTC_V001";
    rom.insert(rom.end(), rtcMarker, rtcMarker + sizeof(rtcMarker) - 1);
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    assert(retro_load_game(&game));

    auto *saveRam = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    auto *rtc = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_RTC));
    assert(saveRam && rtc);
    assert(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) ==
           LOTUSGBA::GbaSystem::FLASH1M_SIZE);
    assert(retro_get_memory_size(RETRO_MEMORY_RTC) == 24);
    assert(saveRam != rtc);
    saveRam[0x1234] = 0x5A;
    rtc[0] = 'G';
    rtc[1] = 'R';
    rtc[2] = 'T';
    rtc[3] = 'C';

    retro_reset();
    assert(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == saveRam);
    assert(retro_get_memory_data(RETRO_MEMORY_RTC) == rtc);
    assert(saveRam[0x1234] == 0x5A);
    assert(rtc[0] == 'G' && rtc[3] == 'C');

    assert(retro_load_game(&game)); // Reloading the same loaded content retains both blocks.
    assert(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == saveRam);
    assert(retro_get_memory_data(RETRO_MEMORY_RTC) == rtc);
    assert(saveRam[0x1234] == 0x5A);
    assert(rtc[0] == 'G' && rtc[3] == 'C');

    const std::vector<uint8_t> savedFlash(saveRam,
        saveRam + retro_get_memory_size(RETRO_MEMORY_SAVE_RAM));
    const std::vector<uint8_t> savedRtc(rtc,
        rtc + retro_get_memory_size(RETRO_MEMORY_RTC));
    retro_unload_game();
    assert(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == nullptr);
    assert(retro_get_memory_data(RETRO_MEMORY_RTC) == nullptr);

    // A frontend persists these independent blocks and restores them after
    // unloading and loading the same content in a fresh core instance.
    assert(retro_load_game(&game));
    auto *reloadedFlash = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
    auto *reloadedRtc = static_cast<uint8_t *>(
        retro_get_memory_data(RETRO_MEMORY_RTC));
    assert(reloadedFlash && reloadedRtc);
    assert(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == savedFlash.size());
    assert(retro_get_memory_size(RETRO_MEMORY_RTC) == savedRtc.size());
    std::copy(savedFlash.begin(), savedFlash.end(), reloadedFlash);
    std::copy(savedRtc.begin(), savedRtc.end(), reloadedRtc);
    assert(std::equal(savedFlash.begin(), savedFlash.end(), reloadedFlash));
    assert(std::equal(savedRtc.begin(), savedRtc.end(), reloadedRtc));

    retro_unload_game();
    biosStartupMode = "Automatic";
}

void runRequiredBiosMissingCheck() {
    systemDirectoryPath.clear();
    biosStartupMode = "Use BIOS";
    auto rom = makeGbaMode3BootRom();
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    assert(!retro_load_game(&game));
    biosStartupMode = "Automatic";
}

void runSkipBiosOptionCheck() {
    const auto directory = std::filesystem::temp_directory_path() /
                           "lotusgba_skip_bios_test_system";
    std::filesystem::create_directories(directory);
    const auto biosPath = directory / "gba_bios.bin";
    std::vector<uint8_t> bios(0x4000, 0);
    constexpr uint32_t branchToSelf = 0xEAFFFFFE;
    for (unsigned byte = 0; byte < 4; ++byte)
        bios[byte] = static_cast<uint8_t>(branchToSelf >> (byte * 8));
    {
        std::ofstream file(biosPath, std::ios::binary | std::ios::trunc);
        assert(file.good());
        file.write(reinterpret_cast<const char *>(bios.data()),
                   static_cast<std::streamsize>(bios.size()));
        assert(file.good());
    }

    // A looping BIOS fixture makes the selected startup path observable:
    // Skip BIOS must boot the cartridge even though a BIOS file is present.
    systemDirectoryPath = directory.string();
    biosStartupMode = "Skip BIOS";
    auto rom = makeGbaMode3BootRom();
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    videoReceived = false;
    receivedPixels.clear();
    assert(retro_load_game(&game));
    retro_run();
    retro_run();
    runUntilSolidRed();
    assert(videoReceived);
    assert(receivedWidth == 240 && receivedHeight == 160);
    if (selectedFormat == RETRO_PIXEL_FORMAT_XRGB8888) {
        for (uint32_t pixel : receivedPixels)
            assert(pixel == 0x00FF0000);
    } else {
        for (uint32_t pixel : receivedPixels)
            assert(pixel == 0x7C00);
    }

    retro_unload_game();
    biosStartupMode = "Automatic";
    systemDirectoryPath.clear();
    std::filesystem::remove_all(directory);
}

void videoRefresh(const void *data, unsigned width, unsigned height, size_t pitch) {
    assert(data != nullptr);
    videoReceived = true;
    ++videoRefreshCount;
    receivedWidth = width;
    receivedHeight = height;
    receivedPixels.clear();
    const auto *bytes = static_cast<const uint8_t *>(data);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            if (selectedFormat == RETRO_PIXEL_FORMAT_XRGB8888) {
                uint32_t pixel = 0;
                const size_t offset = static_cast<size_t>(y) * pitch + x * 4;
                pixel = static_cast<uint32_t>(bytes[offset]) |
                        (static_cast<uint32_t>(bytes[offset + 1]) << 8) |
                        (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
                        (static_cast<uint32_t>(bytes[offset + 3]) << 24);
                receivedPixels.push_back(pixel);
            } else {
                const size_t offset = static_cast<size_t>(y) * pitch + x * 2;
                receivedPixels.push_back(static_cast<uint32_t>(bytes[offset]) |
                    (static_cast<uint32_t>(bytes[offset + 1]) << 8));
            }
        }
    }
}

uint32_t expectedPixelForBgr555(uint16_t color) {
    const uint32_t red = color & 0x1F;
    const uint32_t green = (color >> 5) & 0x1F;
    const uint32_t blue = (color >> 10) & 0x1F;
    if (selectedFormat == RETRO_PIXEL_FORMAT_XRGB8888) {
        const auto expand = [](uint32_t value) {
            return (value << 3) | (value >> 2);
        };
        return (expand(red) << 16) | (expand(green) << 8) | expand(blue);
    }
    return (red << 10) | (green << 5) | blue;
}

void runMode0TileSpriteHomebrewAndCheck() {
    auto rom = makeGbaMode0TileSpriteHomebrewRom();
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    videoReceived = false;
    receivedPixels.clear();
    assert(retro_load_game(&game));

    std::vector<uint32_t> expected(240 * 160);
    for (unsigned y = 0; y < 160; ++y) {
        for (unsigned x = 0; x < 240; ++x) {
            const bool inSprite =
                (x >= 40 && x < 56 && y >= 32 && y < 48) ||
                (x >= 64 && x < 80 && y >= 128 && y < 144) ||
                (x >= 88 && x < 104 && y == 159) ||
                (x >= 136 && x < 152 && y < 15);
            const uint16_t color = inSprite ? 0x03E0 : 0x001F;
            expected[y * 240 + x] = expectedPixelForBgr555(color);
        }
    }

    bool expectedFrameReceived = false;
    for (unsigned frame = 0; frame < 16; ++frame) {
        videoReceived = false;
        retro_run();
        assert(videoReceived);
        assert(receivedWidth == 240 && receivedHeight == 160);
        if (receivedPixels == expected) {
            expectedFrameReceived = true;
            break;
        }
    }
    assert(expectedFrameReceived);
    retro_unload_game();
}

uint32_t expectedSolidRedPixel() {
    return expectedPixelForBgr555(0x001F);
}

void runUntilSolidRed(unsigned additionalFrames) {
    const uint32_t expected = expectedSolidRedPixel();
    for (unsigned frame = 0; frame < additionalFrames; ++frame) {
        if (std::all_of(receivedPixels.begin(), receivedPixels.end(),
                [expected](uint32_t pixel) { return pixel == expected; }))
            return;
        retro_run();
    }
    assert(std::all_of(receivedPixels.begin(), receivedPixels.end(),
        [expected](uint32_t pixel) { return pixel == expected; }));
}

unsigned countColor(uint32_t color, unsigned x0 = 0, unsigned y0 = 0,
                    unsigned x1 = 240, unsigned y1 = 160) {
    unsigned count = 0;
    for (unsigned y = y0; y < y1; ++y)
        for (unsigned x = x0; x < x1; ++x)
            count += receivedPixels[y * 240 + x] == color;
    return count;
}

int leftPaddleTop() {
    for (unsigned y = 0; y < 160; ++y)
        for (unsigned x = 1; x < 9; ++x)
            if (receivedPixels[y * 240 + x] == 0x000000FF)
                return static_cast<int>(y);
    return -1;
}

std::pair<int, int> ballTopLeft() {
    int left = 240;
    int top = 160;
    for (unsigned y = 0; y < 160; ++y) {
        for (unsigned x = 0; x < 240; ++x) {
            if (receivedPixels[y * 240 + x] == 0x0000FF00) {
                left = std::min(left, static_cast<int>(x));
                top = std::min(top, static_cast<int>(y));
            }
        }
    }
    return {left, top};
}

unsigned scorePixels(unsigned x0) {
    return countColor(0x00FFFFFF, x0, 10, x0 + 16, 26);
}

void runPongGameplayAndCheck() {
    auto rom = readFile("../../tests/roms/gba-pong/pong.gba");
    retro_game_info game{};
    game.data = rom.data();
    game.size = rom.size();
    assert(retro_load_game(&game));

    // WAITCNT makes ROM execution take longer, so wait for the first complete
    // title/menu draw instead of assuming it fits in two frontend frames.
    bool menuVisible = false;
    for (unsigned frame = 0; frame < 12 && !menuVisible; ++frame) {
        pressedJoypad = 0;
        videoReceived = false;
        retro_run();
        assert(videoReceived);
        menuVisible = countColor(0x00FFFFFF, 80, 64, 160, 72) > 0 &&
                      countColor(0x00FFFFFF, 72, 88, 160, 112) > 0;
    }
    assert(menuVisible);
    pressedJoypad = 0;
    retro_run(); // Let the completed menu draw reach the following frame.

    std::pair<int, int> initialBall{};
    std::pair<int, int> beforePaddleReturn{};
    unsigned initialPlayerScore = 0;
    unsigned initialComputerScore = 0;
    for (unsigned frame = 0; frame <= 460; ++frame) {
        pressedJoypad = 0;
        if (frame == 2)
            pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_START;
        if (frame >= 130 && frame < 140)
            pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_UP;
        if (frame >= 141 && frame < 151)
            pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_DOWN;
        if (frame >= 185 && frame < 220)
            pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_UP;
        if (frame >= 400 && frame < 434)
            pressedJoypad = 1u << RETRO_DEVICE_ID_JOYPAD_DOWN;

        videoReceived = false;
        retro_run();
        assert(videoReceived);
        assert(receivedWidth == 240 && receivedHeight == 160);

        if (frame == 1) {
            // The title and both menu choices occupy the middle of Mode 3.
            assert(countColor(0x00FFFFFF, 80, 64, 160, 72) > 0);
            assert(countColor(0x00FFFFFF, 72, 88, 160, 112) > 0);
            assert(countColor(0x000000FF) == 0);
        }
        if (frame == 4) {
            assert(countColor(0x000000FF) > 0);
            assert(countColor(0x0000FF00) == 64);
            assert(leftPaddleTop() == 68);
            initialBall = ballTopLeft();
            initialPlayerScore = scorePixels(52);
            initialComputerScore = scorePixels(172);
            assert(initialPlayerScore > 0 && initialComputerScore > 0);
        }
        if (frame == 125)
            assert(ballTopLeft() != initialBall);
        if (frame == 129)
            assert(leftPaddleTop() == 68);
        if (frame == 139)
            assert(leftPaddleTop() == 50); // Visible one frame after the VBlank draw.
        if (frame == 140)
            assert(leftPaddleTop() == 48);
        if (frame == 150)
            assert(leftPaddleTop() == 66);
        if (frame == 151)
            assert(leftPaddleTop() == 68);
        if (frame == 219)
            assert(leftPaddleTop() == 0);
        if (frame == 220)
            beforePaddleReturn = ballTopLeft();
        if (frame == 247) {
            const auto returnedBall = ballTopLeft();
            assert(returnedBall.first > beforePaddleReturn.first);
            assert(returnedBall.first < 80);
        }
        if (frame == 433)
            assert(leftPaddleTop() == 66);
        if (frame == 434)
            assert(leftPaddleTop() == 68);
        if (frame == 455 || frame == 460) {
            // Moving away for the next return lets the CPU score once.
            assert(scorePixels(52) == initialPlayerScore);
            assert(scorePixels(172) != initialComputerScore);
        }
    }

    retro_unload_game();
}

void runInvalidContentCheck() {
    biosStartupMode = "Skip BIOS";
    const auto rom = makeGbaMode3BootRom();
    const auto tryLoad = [&rom](const char *path) {
        const retro_game_info game{path, rom.data(), rom.size(), nullptr};
        const bool loaded = retro_load_game(&game);
        if (loaded)
            retro_unload_game();
        return loaded;
    };
    // Extension only (#58): .gba loads, .gb/.gbc are rejected with a
    // pointer to the LotusGB core, and no filename falls back to the
    // size check. Case and directories must not matter. The file
    // header is deliberately not checked: homebrew headers are often
    // non-compliant (zeroed logo, bad complement), and rejecting them
    // would break legitimate homebrew for no benefit.
    assert(tryLoad("probe.gba"));
    assert(tryLoad("probe.GBA"));
    assert(!tryLoad("probe.gb"));
    assert(!tryLoad("probe.gbc"));
    assert(!tryLoad("probe.GBC"));
    assert(!tryLoad("/roms/game.gbc"));
    assert(tryLoad(nullptr));
    assert(tryLoad(""));
    assert(tryLoad("probe"));
    assert(tryLoad("/roms.gbc/probe"));
    // Size gate still applies without a filename.
    const retro_game_info tiny{nullptr, rom.data(), 0x10, nullptr};
    assert(!retro_load_game(&tiny));
}

void runWideMemoryReadChecks() {
    // An odd-sized ROM forces the last halfword and word to wrap bytewise.
    std::vector<uint8_t> rom(0x103);
    for (size_t i = 0; i < rom.size(); ++i)
        rom[i] = static_cast<uint8_t>(i * 37 + 19);
    std::copy_n("SIIRTC_V", 8, rom.begin() + 0x80);
    auto system = std::make_unique<LOTUSGBA::GbaSystem>(rom);

    const auto checkWord = [&](uint32_t address, uint32_t expected) {
        for (uint32_t offset = 0; offset < 4; ++offset) {
            assert(system->read32(address + offset) == expected);
            assert(system->read16(address + offset) ==
                   static_cast<uint16_t>(expected >> ((offset & 2) * 8)));
            assert(system->read8(address + offset) ==
                   static_cast<uint8_t>(expected >> (offset * 8)));
        }
    };
    for (const auto &[address, mirror] : std::array<std::pair<uint32_t, uint32_t>, 6>{{
             {0x0203FFFC, 0x02FFFFFC}, {0x03007FFC, 0x03FFFFFC},
             {0x050003FC, 0x05FFFFFC}, {0x06017FFC, 0x0601FFFC},
             {0x06010000, 0x06018000}, {0x070003FC, 0x07FFFFFC}}}) {
        system->write32(address, 0xA1B2C3D4);
        checkWord(address, 0xA1B2C3D4);
        checkWord(mirror, 0xA1B2C3D4);
    }

    system->write16(0x080000C8, 1);
    system->write16(0x080000C6, 7);
    for (uint32_t base : {0x08000000u, 0x0A000000u, 0x0C000000u}) {
        for (uint32_t offset : {0u, 0xC4u, 0xC8u, 0xFCu, 0x100u, 0x104u, 0x1FFFFFCu}) {
            uint32_t expected = 0;
            for (unsigned i = 0; i < 4; ++i)
                expected |= uint32_t(system->read8(base + offset + i)) << (8 * i);
            checkWord(base + offset, expected);
        }
        assert(system->read16(base + 0xC6) == 7);
        assert(system->read16(base + 0xC8) == 1);
    }
    system->beginCpuStep();
    system->read32(0x08000010);
    assert(system->endCpuStep(1) == 8); // WS0 non-sequential + sequential
    system->beginCpuStep();
    system->read16(0x08000014);
    assert(system->endCpuStep(1) == 3);

    // A full ROM backs the EEPROM window too. Reads still use the serial port.
    rom.resize(32 * 1024 * 1024, 0x5A);
    std::copy_n("EEPROM_V", 8, rom.begin() + 0x80);
    system = std::make_unique<LOTUSGBA::GbaSystem>(std::move(rom));
    assert(system->read16(0x0D000000) == 1);
    assert(system->read32(0x0D000000) == 0x00010001);
    checkWord(0x09000000, 0x5A5A5A5A);
}

} // namespace

int main() {
    runInvalidContentCheck();
    runWideMemoryReadChecks();
    retro_set_environment(environment);
    assert(biosOptionRegistered && linkDeviceOptionRegistered);
    optionsVersion = 2;
    retro_set_environment(environment);
    assert(labeledOptionsRegistered);
    assert(!netpacket);
    retro_set_video_refresh(videoRefresh);
    retro_set_audio_sample_batch(audioBatch);
    retro_set_input_poll(inputPoll);
    retro_set_input_state(inputState);
    retro_init();
    assert(achievementsOptedOut);
    assert(netpacket);

    retro_system_info systemInfo{};
    retro_get_system_info(&systemInfo);
    assert(systemInfo.library_name && std::string(systemInfo.library_name) == "LotusGBA");
    assert(systemInfo.valid_extensions && std::string(systemInfo.valid_extensions) == "gba");
    assert(!systemInfo.need_fullpath);

    retro_system_av_info avInfo{};
    retro_get_system_av_info(&avInfo);
    assert(avInfo.geometry.base_width == 240);
    assert(avInfo.geometry.base_height == 160);
    assert(std::fabs(avInfo.timing.fps - 59.7275) < 0.01);
    assert(std::fabs(avInfo.timing.sample_rate - 48000.0) < 0.01);

    const auto runAndCheck = [](std::vector<uint8_t> rom, uint16_t color) {
        retro_game_info game{};
        game.data = rom.data();
        game.size = rom.size();
        videoReceived = false;
        receivedPixels.clear();
        receivedAudio.clear();
        assert(retro_load_game(&game));
        retro_run();
        retro_run();
        assert(receivedAudio.size() >= 1604 * 2);
        assert(receivedAudio.size() <= 1608 * 2);

        const uint32_t expectedPixel = expectedPixelForBgr555(color);
        for (unsigned frame = 0; frame < 16; ++frame) {
            if (std::all_of(receivedPixels.begin(), receivedPixels.end(),
                    [expectedPixel](uint32_t pixel) {
                        return pixel == expectedPixel;
                    }))
                break;
            retro_run();
        }

        assert(videoReceived);
        assert(receivedWidth == 240 && receivedHeight == 160);
        assert(receivedPixels.size() == 240 * 160);
        assert(std::all_of(receivedPixels.begin(), receivedPixels.end(),
            [expectedPixel](uint32_t pixel) { return pixel == expectedPixel; }));
    };
    constexpr uint16_t testColor = 0x7607; // R=7, G=16, B=29.
    runAndCheck(makeGbaMode3BootRom(), 0x001F);
    retro_unload_game();
    runAndCheck(makeGbaThumbMode3BootRom(), 0x001F);
    retro_unload_game();
    runAndCheck(makeGbaMode3BootRom(testColor), testColor);

    constexpr const char *letterA[] = {
        "..####..",
        ".##..##.",
        ".##..##.",
        ".######.",
        ".##..##.",
        ".##..##.",
        ".##..##.",
        "........",
    };
    const auto runInstructionSuiteAndCheck = [&](std::vector<uint8_t> rom) {
        retro_game_info game{};
        game.data = rom.data();
        game.size = rom.size();
        assert(retro_load_game(&game));
        for (unsigned frame = 0; frame < 5; ++frame) {
            videoReceived = false;
            retro_run();
            assert(videoReceived);
            assert(receivedWidth == 240 && receivedHeight == 160);
        }

        // Both upstream suites print "All tests passed" at (56, 76), while
        // their numbered failure report starts at a different position.
        assert(selectedFormat == RETRO_PIXEL_FORMAT_XRGB8888);
        for (unsigned y = 0; y < 8; ++y) {
            for (unsigned x = 0; x < 8; ++x) {
                const uint32_t expected = letterA[y][x] == '#'
                    ? 0x00000000
                    : 0x00FFFFFF;
                assert(receivedPixels[(76 + y) * 240 + 56 + x] == expected);
            }
        }
        retro_unload_game();
    };
    retro_unload_game();
    runMode0TileSpriteHomebrewAndCheck();
    runInstructionSuiteAndCheck(
        readFile("../../tests/roms/gba-arm-tests/arm.gba"));
    runInstructionSuiteAndCheck(
        readFile("../../tests/roms/gba-thumb-tests/thumb.gba"));
    runPongGameplayAndCheck();
    runFlashBatteryMemoryCheck();
    runSaveMemoryTypeCheck("SRAM_V", 32 * 1024);
    runSaveMemoryTypeCheck("FLASH512_V", 64 * 1024);
    runSaveMemoryTypeCheck("EEPROM_V", 512);
    runRtcMemoryCheck();
    runOptionalBiosCheck();
    runSkipBiosOptionCheck();
    runRequiredBiosMissingCheck();
    runMultiplayerBusCheck();
    runMultiplayerTimingCheck();
    runLocalMultiplayerProbeRomCheck();
    runRemoteMultiplayerProbeRomLatencyCheck();
    runRemoteMultiplayerLinkCheck();
    runRemoteMultiplayerLatencyCheck();
    runRemoteMultiplayerWaitCheck();
    runRemoteBufferedEmeraldLinkCheck();
    runRemoteBufferedPredictedHandshakeCheck();
    runRemoteFramePacingCheck();
    runRemoteSioPredictionCheck();
    runRemoteSioEventPumpCheck();
    runRemoteSioQueuedWordCheck();
    runRemoteMultiplayerQueuedStartsCheck();
    runUnconnectedNormalSioCheck();
    runRfuBootstrapCheck();
    runRfuBootstrapCheck("BPRE");
    runRfuBootstrapCheck("BPGE");
    runEmeraldRfuAdapterClockAckCheck();
    runEmeraldRfuRadioProgressCheck();
    runEmeraldRfuChildSnapshotCheck();
    runEmeraldRfuTransmitBackpressureCheck();
    runEmeraldRfuAsyncStreamCheck();
    runEmeraldRfuParentCandidateCheck();
    runHleVBlankWaitDuringSerialInterruptCheck();
    runHleNestedSerialInterruptCheck();
    runLocalLinkSubsystemCheck();
    runRemoteNetplaySioCheck();
    runNetplayCompletedVideoCheck();
    SessionChecks::cablePriorityMatrix();
    SessionChecks::startupOrdering();
    SessionChecks::startupFailureAndOptionReload();
    SessionChecks::failureBoundary();
    SessionChecks::deviceRouting();
    runPokemonCableSelectionCheck();
    runFrlgRev1CableCheck();
    runPairingMatrix();
    runJapaneseUnverifiedCheck();
    runRemoteRfuNetpacketCheck();
    runRemoteRfuNetpacketCheck("BPRE");
    runRemoteRfuNetpacketCheck("BPGE");

    retro_deinit();

    acceptXrgb8888 = false;
    retro_init();
    assert(selectedFormat == RETRO_PIXEL_FORMAT_0RGB1555);
    runAndCheck(makeGbaThumbMode3BootRom(testColor), testColor);
    retro_unload_game();
    runMode0TileSpriteHomebrewAndCheck();
    runLocalLinkSubsystemCheck();
    runNetplayCompletedVideoCheck();
    SessionChecks::cablePriorityMatrix();
    SessionChecks::startupOrdering();
    SessionChecks::startupFailureAndOptionReload();
    SessionChecks::failureBoundary();
    SessionChecks::deviceRouting();
    retro_deinit();
}
