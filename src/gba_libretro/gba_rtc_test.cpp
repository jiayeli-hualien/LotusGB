// These tests use assert for both setup and verification.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "gba_system.hpp"

namespace {

using LOTUSGBA::GbaSystem;

constexpr uint32_t GPIO_DATA = 0x080000C4;
constexpr uint32_t GPIO_DIRECTION = 0x080000C6;
constexpr uint32_t GPIO_CONTROL = 0x080000C8;
// Game Pak mirror windows: RTC GPIO answers here too (issue #55).
constexpr uint32_t GPIO_DATA_MIRROR_A = 0x0A0000C4;
constexpr uint32_t GPIO_CONTROL_MIRROR_C = 0x0C0000C8;

std::vector<uint8_t> makeRtcRom(bool withFlash = false) {
    std::vector<uint8_t> rom(0x200, 0);
    constexpr uint32_t branchToSelf = 0xEAFFFFFE;
    for (unsigned byte = 0; byte < 4; ++byte)
        rom[0xC0 + byte] = static_cast<uint8_t>(branchToSelf >> (byte * 8));
    rom[0xC4] = 0xA4;
    rom[0xC6] = 0xA6;
    rom[0xC8] = 0xA8;
    if (withFlash) {
        constexpr char flashMarker[] = "FLASH1M_V103";
        rom.insert(rom.end(), flashMarker, flashMarker + sizeof(flashMarker) - 1);
    }
    constexpr char rtcMarker[] = "SIIRTC_V001";
    rom.insert(rom.end(), rtcMarker, rtcMarker + sizeof(rtcMarker) - 1);
    return rom;
}

void beginTransaction(GbaSystem &system) {
    system.write16(GPIO_DATA, 1); // SCK high, CS low.
    system.write16(GPIO_DATA, 5); // Assert CS.
    system.write16(GPIO_DIRECTION, 7);
}

void sendByte(GbaSystem &system, uint8_t value, bool msbFirst) {
    for (unsigned index = 0; index < 8; ++index) {
        const unsigned bit = msbFirst ? 7 - index : index;
        const uint16_t data = static_cast<uint16_t>(
            4 | (((value >> bit) & 1) << 1));
        system.write16(GPIO_DATA, data); // SCK low; place SIO.
        system.write16(GPIO_DATA, static_cast<uint16_t>(data | 1)); // SCK high.
    }
}

void sendCommand(GbaSystem &system, uint8_t command) {
    sendByte(system, command, true);
}

void finishTransaction(GbaSystem &system) {
    system.write16(GPIO_DATA, 1); // Deassert CS.
}

void writeCommand(GbaSystem &system, uint8_t command,
                  const uint8_t *bytes, size_t length) {
    beginTransaction(system);
    sendCommand(system, command);
    for (size_t index = 0; index < length; ++index)
        sendByte(system, bytes[index], false);
    finishTransaction(system);
}

std::vector<uint8_t> readCommand(GbaSystem &system, uint8_t command,
                                 size_t length) {
    beginTransaction(system);
    sendCommand(system, command);
    system.write16(GPIO_DIRECTION, 5); // SIO becomes an input.
    std::vector<uint8_t> bytes(length, 0);
    for (size_t byte = 0; byte < length; ++byte) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            system.write16(GPIO_DATA, 4);
            system.write16(GPIO_DATA, 5);
            if ((system.read8(GPIO_DATA) & 2) != 0)
                bytes[byte] |= static_cast<uint8_t>(1u << bit);
        }
    }
    finishTransaction(system);
    return bytes;
}

void testRtcMarkerAndReadEnable() {
    const auto markedRom = makeRtcRom();
    GbaSystem plain(std::vector<uint8_t>(markedRom.begin(),
                                         markedRom.begin() + 0x200));
    assert(plain.getRtcSize() == 0);
    assert(plain.getRtcData() == nullptr);
    assert(plain.read8(GPIO_DATA) == 0xA4);
    plain.write16(GPIO_CONTROL, 1);
    assert(plain.read8(GPIO_DATA) == 0xA4);

    GbaSystem rtc(makeRtcRom());
    assert(rtc.getRtcSize() == 24);
    assert(rtc.getRtcData() != nullptr);
    assert(rtc.read8(GPIO_DATA) == 0xA4); // Reads are disabled after power-up.
    rtc.write16(GPIO_CONTROL, 1);
    assert(rtc.read8(GPIO_CONTROL) == 1);
    assert((rtc.read8(GPIO_DATA) & 2) == 0);
    const auto status = readCommand(rtc, 0x63, 1);
    assert(status[0] == 0x40); // Healthy RTC, 24-hour mode.
}

void testRtcSetReadAdvanceAndRestore() {
    auto rom = makeRtcRom(true);
    GbaSystem system(rom);
    assert(system.getSaveRamSize() == GbaSystem::FLASH1M_SIZE);
    assert(system.getRtcSize() == 24);
    auto *flash = system.getSaveRamData();
    auto *rtcBytes = system.getRtcData();
    assert(flash && rtcBytes && flash != rtcBytes);
    flash[0x1234] = 0x5A;

    system.write16(GPIO_CONTROL, 1);
    const std::array<uint8_t, 7> dateTime = {
        0x00, 0x01, 0x01, 0x06, 0x12, 0x34, 0x20
    }; // 2000-01-01 12:34:20 in BCD.
    writeCommand(system, 0x64, dateTime.data(), dateTime.size());
    const auto firstRead = readCommand(system, 0x65, 7);
    assert(firstRead[0] == dateTime[0]);
    assert(firstRead[1] == dateTime[1]);
    assert(firstRead[2] == dateTime[2]);
    assert(firstRead[4] == dateTime[4]);
    assert(firstRead[5] == dateTime[5]);
    assert(firstRead[6] >= 0x20 && firstRead[6] <= 0x22);

    std::this_thread::sleep_for(std::chrono::milliseconds(1150));
    const auto advanced = readCommand(system, 0x67, 3);
    assert(advanced[0] == 0x12);
    assert(advanced[1] == 0x34);
    assert(advanced[2] >= 0x21 && advanced[2] <= 0x24);

    auto persisted = std::make_shared<std::vector<uint8_t>>(
        rtcBytes, rtcBytes + system.getRtcSize());
    GbaSystem restored(rom, {}, nullptr, persisted);
    restored.write16(GPIO_CONTROL, 1);
    const auto afterReload = readCommand(restored, 0x65, 7);
    assert(afterReload[0] == 0x00 && afterReload[1] == 0x01 &&
           afterReload[2] == 0x01);
    assert(afterReload[4] == 0x12 && afterReload[5] == 0x34);
    assert(afterReload[6] >= advanced[2]);
    assert(restored.getSaveRamSize() == GbaSystem::FLASH1M_SIZE);
    assert(flash[0x1234] == 0x5A);
}

void testLinkedRtcUsesEmulatedTime() {
    constexpr int64_t sessionEpoch = 946684799; // 1999-12-31 23:59:59 UTC.
    GbaSystem parent(makeRtcRom(), {}, nullptr, nullptr, sessionEpoch);
    GbaSystem child(makeRtcRom(), {}, nullptr, nullptr, sessionEpoch);
    parent.connectLinkChild(child);
    parent.write16(GPIO_CONTROL, 1);
    child.write16(GPIO_CONTROL, 1);
    const std::vector<uint8_t> beforeMidnight = {0x99, 0x12, 0x31, 5, 0x23, 0x59, 0x59};
    assert(readCommand(parent, 0x65, 7) == beforeMidnight);
    assert(readCommand(child, 0x65, 7) == beforeMidnight);

    for (unsigned frame = 0; frame < 60; ++frame)
        assert(parent.runLinkedFrame().success);
    const std::vector<uint8_t> midnight = {0, 1, 1, 6, 0, 0, 0};
    assert(readCommand(parent, 0x65, 7) == midnight);
    assert(readCommand(child, 0x65, 7) == midnight);

    const std::array<uint8_t, 7> changedDate = {0, 1, 2, 0, 0x13, 0, 0};
    writeCommand(parent, 0x64, changedDate.data(), changedDate.size());
    writeCommand(child, 0x64, changedDate.data(), changedDate.size());
    const std::vector<uint8_t> expected(changedDate.begin(), changedDate.end());
    assert(readCommand(parent, 0x65, 7) == expected);
    assert(readCommand(child, 0x65, 7) == expected);
    assert(*parent.getRtcStorage() == *child.getRtcStorage());
}

// Regression for #55: a GPIO access through a Game Pak mirror must flush
// pending scheduler cycles like the base window. The RTC read payload is
// prepared when the final command bit is clocked, and its elapsed time
// only advances in tick(), so clocking that bit through the mirror just
// after a one-second boundary exposes a missing flush as a stale
// 23:59:59 payload instead of midnight. The boundary falls at scanline
// cycle 1072, 160 cycles before the next display deadline would flush
// anyway; the heartbeat observer fires the mirror write inside that
// window, while ~112 cycles are still pending since the HBlank deadline.
// One frame runs before a reset so the RTC's retained elapsed cycles are
// offset from the audio frame-sequencer deadline, whose period divides
// one second exactly and would otherwise flush at the boundary itself.
void testRtcGpioMirrorFlushesSchedulerAtSecondBoundary() {
    auto rom = makeRtcRom();
    const auto storeWord = [&rom](size_t offset, uint32_t value) {
        for (unsigned byte = 0; byte < 4; ++byte)
            rom[offset + byte] =
                static_cast<uint8_t>(value >> (byte * 8));
    };
    // Code lives at 0x100: the GPIO registers overlay ROM offsets
    // 0xC4..0xC9, so nothing executable may sit in the header area.
    storeWord(0x00, 0xEA00003E); // b 0x08000100
    storeWord(0x100, 0xE59F0010); // ldr r0, [pc, #16]: heartbeat counter
    storeWord(0x104, 0xE5901000); // loop: ldr r1, [r0]
    storeWord(0x108, 0xE2811001); // add r1, r1, #1
    storeWord(0x10C, 0xE5801000); // str r1, [r0]
    storeWord(0x110, 0xEAFFFFFB); // b loop
    storeWord(0x114, 0xE1A00000); // nop (padding)
    storeWord(0x118, 0x02000000); // heartbeat counter address

    constexpr int64_t sessionEpoch = 946684799; // 1999-12-31 23:59:59 UTC.
    // Nominal cycles from reset to the boundary: one frame of RTC
    // elapsed time survives the reset (frame-boundary overshoot of a
    // few cycles only moves the true boundary earlier inside the
    // window asserted below).
    constexpr uint64_t secondBoundary = 16777216 - 280896;
    GbaSystem system(rom, {}, nullptr, nullptr, sessionEpoch);
    assert(system.runFrame().success);
    system.reset();
    system.write16(GPIO_CONTROL, 1);
    // Pre-stage a date/time read (0x65) up to the final command bit held
    // with SCK low; the observer clocks it through the mirror.
    beginTransaction(system);
    for (unsigned index = 0; index < 7; ++index) {
        const unsigned bit = (0x65 >> (7 - index)) & 1;
        const uint16_t data = static_cast<uint16_t>(4 | (bit << 1));
        system.write16(GPIO_DATA, data);
        system.write16(GPIO_DATA, static_cast<uint16_t>(data | 1));
    }
    system.write16(GPIO_DATA, 6); // Final bit (1), SCK still low.

    bool triggered = false;
    uint64_t triggerCycle = 0;
    system.setMemoryWriteObserver(
        [&system, &triggered, &triggerCycle](uint32_t address, uint32_t,
                                             uint8_t) {
            if (triggered || address != 0x02000000 ||
                system.emulatedCycles() < secondBoundary)
                return;
            triggered = true;
            triggerCycle = system.emulatedCycles();
            // Final command bit through the 0x0A mirror: this access must
            // flush pending cycles before the payload is prepared.
            system.write16(GPIO_DATA_MIRROR_A, 7);
        });
    for (unsigned frame = 0; frame < 59 && !triggered; ++frame)
        assert(system.runFrame().success);
    assert(triggered);
    assert(triggerCycle >= secondBoundary &&
           triggerCycle < secondBoundary + 160);

    // Clock out the payload prepared at decode time.
    system.write16(GPIO_DIRECTION, 5); // SIO becomes an input.
    std::vector<uint8_t> dateTime(7, 0);
    for (size_t byte = 0; byte < dateTime.size(); ++byte) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            system.write16(GPIO_DATA, 4);
            system.write16(GPIO_DATA, 5);
            if ((system.read8(GPIO_DATA) & 2) != 0)
                dateTime[byte] |= static_cast<uint8_t>(1u << bit);
        }
    }
    finishTransaction(system);
    const std::vector<uint8_t> midnight = {0, 1, 1, 6, 0, 0, 0};
    assert(dateTime == midnight);
}

void testRtcGpioMirrorWindows() {
    GbaSystem rtc(makeRtcRom());
    // Enable reads through the 0x0C mirror, observe through 0x0A/base:
    // all three windows must see the same GPIO state.
    rtc.write16(GPIO_CONTROL_MIRROR_C, 1);
    assert(rtc.read8(GPIO_CONTROL) == 1);
    assert(rtc.read8(GPIO_CONTROL_MIRROR_C) == 1);
    assert((rtc.read8(GPIO_DATA_MIRROR_A) & 2) == 0);
    const auto status = readCommand(rtc, 0x63, 1);
    assert(status[0] == 0x40);
    // Disabling through a mirror restores ROM reads on every window.
    rtc.write16(GPIO_CONTROL_MIRROR_C, 0);
    assert(rtc.read8(GPIO_DATA) == 0xA4);
    assert(rtc.read8(GPIO_DATA_MIRROR_A) == 0xA4);
}

} // namespace

int main() {
    testRtcMarkerAndReadEnable();
    testRtcSetReadAdvanceAndRestore();
    testLinkedRtcUsesEmulatedTime();
    testRtcGpioMirrorWindows();
    testRtcGpioMirrorFlushesSchedulerAtSecondBoundary();
}
