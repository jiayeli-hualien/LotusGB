#include "include/dmg_ppu.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <stdexcept>

namespace LOTUSGB {

namespace {
constexpr uint16_t VRAM_START = 0x8000;
constexpr uint16_t VRAM_END = 0x9FFF;
constexpr uint16_t OAM_START = 0xFE00;
constexpr uint16_t OAM_END = 0xFE9F;

constexpr uint16_t LCDC_ADDRESS = 0xFF40;
constexpr uint16_t STAT_ADDRESS = 0xFF41;
constexpr uint16_t SCY_ADDRESS = 0xFF42;
constexpr uint16_t SCX_ADDRESS = 0xFF43;
constexpr uint16_t LY_ADDRESS = 0xFF44;
constexpr uint16_t LYC_ADDRESS = 0xFF45;
constexpr uint16_t BGP_ADDRESS = 0xFF47;
constexpr uint16_t OBP0_ADDRESS = 0xFF48;
constexpr uint16_t OBP1_ADDRESS = 0xFF49;
constexpr uint16_t WY_ADDRESS = 0xFF4A;
constexpr uint16_t WX_ADDRESS = 0xFF4B;

constexpr uint8_t LCD_ENABLE_MASK = 0x80;
constexpr uint8_t WINDOW_TILE_MAP_MASK = 0x40;
constexpr uint8_t WINDOW_ENABLE_MASK = 0x20;
constexpr uint8_t TILE_DATA_SELECT_MASK = 0x10;
constexpr uint8_t BG_TILE_MAP_MASK = 0x08;
constexpr uint8_t OBJECT_SIZE_MASK = 0x04;
constexpr uint8_t OBJECT_ENABLE_MASK = 0x02;
constexpr uint8_t BG_WINDOW_ENABLE_MASK = 0x01;
constexpr uint8_t STAT_LYC_INTERRUPT_MASK = 0x40;
constexpr uint8_t STAT_MODE2_INTERRUPT_MASK = 0x20;
constexpr uint8_t STAT_MODE1_INTERRUPT_MASK = 0x10;
constexpr uint8_t STAT_MODE0_INTERRUPT_MASK = 0x08;
constexpr uint8_t STAT_INTERRUPT_ENABLE_MASK = 0x78;
constexpr uint8_t STAT_COINCIDENCE_MASK = 0x04;

constexpr uint16_t DOTS_PER_SCANLINE = 456;
// After LY first reports 153, it compares as 153 four dots later, then as 0
// after a short blank interval. LY itself resets at that four-dot boundary.
constexpr uint16_t LAST_LINE_153_COMPARISON_END_DOT = 4;
constexpr uint16_t LAST_LINE_ZERO_COMPARISON_DOT = 8;
constexpr uint16_t MODE2_DOTS = 80;
constexpr uint8_t OAM_SCAN_IN_PROGRESS = 0x80;
constexpr uint8_t WINDOW_PENALTY_DOTS = 6;
constexpr uint8_t VISIBLE_SCANLINES = 144;
constexpr uint8_t SCANLINES_PER_FRAME = 154;
constexpr size_t OBJECT_ENTRY_SIZE = 4;
constexpr size_t OBJECT_COUNT = 40;
}

DmgPpu::DmgPpu(IInterruptController &interrupts, IVideoRam *externalVideoRam, bool cgbMode)
    : interrupts(interrupts), externalVideoRam(externalVideoRam), cgbMode(cgbMode) {
    if (cgbMode && !externalVideoRam)
        throw std::invalid_argument("CGB PPU requires banked VRAM");
}

void DmgPpu::initializeCgbPostBootState() {
    initializeDmgPostBootState();
    cgbBgPalettes.fill(0xFF);
    cgbObjPalettes.fill(0xFF); // Deterministic; hardware OBJ colors are undefined.
    cgbBgIndex = cgbObjIndex = 0;
    colorFrameBuffer.fill(0x7FFF);
    completedColorFrameBuffer.fill(0x7FFF);
}

uint16_t DmgPpu::cgbColor(bool object, uint8_t palette, uint8_t color) const {
    const auto &ram = object ? cgbObjPalettes : cgbBgPalettes;
    const size_t at = (palette & 7) * 8 + (color & 3) * 2;
    return static_cast<uint16_t>((ram[at] | (ram[at + 1] << 8)) & 0x7FFF);
}

void DmgPpu::setDmgCompatibility(bool enabled, bool xPriority) {
    if (!cgbMode && enabled) throw std::logic_error("CGB compatibility requires CGB hardware");
    dmgCompatibility = enabled;
    cgbXPriority = xPriority;
}

void DmgPpu::beginSpeedSwitchPause() {
    if (!cgbMode) throw std::logic_error("Speed switching requires CGB hardware");
    speedSwitchPpuMode = read(0xFF41) & 3;
}

void DmgPpu::endSpeedSwitchPause() { speedSwitchPpuMode = 3; }

uint8_t DmgPpu::readVideoBank(uint8_t bank, size_t offset) const {
    if (offset >= videoRam.size())
        throw std::out_of_range("PPU VRAM fetch offset exceeds 8 KiB");
    if (cgbMode && speedSwitchPpuMode < 2) return 0xFF;
    if (externalVideoRam)
        return externalVideoRam->readBank(bank, static_cast<uint16_t>(VRAM_START + offset));
    if (bank != 0)
        throw std::out_of_range("DMG VRAM has only bank 0");
    return videoRam[offset];
}

void DmgPpu::initializeDmgPostBootState() {
    startupScanline = false;
    lcdControl = 0x91;
    statInterruptEnable = 0;
    scrollY = 0;
    scrollX = 0;
    ly = 0;
    lyCompare = 0;
    bgPalette = 0xFC;
    // The DMG boot hand-off does not define these object palette registers.
    objectPalette0 = 0;
    objectPalette1 = 0;
    windowY = 0;
    windowX = 0;
    windowLineCounter = 0;
    windowYTriggered = windowY == ly;
    dot = 0;
    mode3.reset();
    beginOamScanForLine();
    frameBuffer.fill(0);
    completedFrameBuffer.fill(0);
    lycCoincidence = true;
    statInterruptLine = false;
}

uint8_t DmgPpu::read(uint16_t address) {
    if (address >= VRAM_START && address <= VRAM_END) {
        if (lcdEnabled() && (getMode() == 3 ||
            (getMode() == 2 && dot >= MODE2_DOTS - 2)))
            return 0xFF;
        return externalVideoRam ? externalVideoRam->read(address)
                                : videoRam[address - VRAM_START];
    }

    if (address >= OAM_START && address <= OAM_END) {
        const uint8_t mode = getMode();
        if (lcdEnabled() && (mode == 2 || mode == 3 ||
            (dot >= DOTS_PER_SCANLINE - 2 &&
             (ly + 1) % SCANLINES_PER_FRAME < VISIBLE_SCANLINES)))
            return 0xFF;
        return objectRam[address - OAM_START];
    }

    if (cgbMode) {
        switch (address) {
        case 0xFF68: return cgbBgIndex | 0x40;
        case 0xFF6A: return cgbObjIndex | 0x40;
        case 0xFF69: return lcdEnabled() && getMode() == 3 ? 0xFF : cgbBgPalettes[cgbBgIndex & 63];
        case 0xFF6B: return lcdEnabled() && getMode() == 3 ? 0xFF : cgbObjPalettes[cgbObjIndex & 63];
        case 0xFF6C: return 0xFE; // Native CGB OAM-order priority.
        default: break;
        }
    }
    switch (address) {
        case LCDC_ADDRESS:
            return lcdControl;
        case STAT_ADDRESS: {
            const uint8_t coincidence = lyEqualsLyc() ? STAT_COINCIDENCE_MASK : 0;
            return static_cast<uint8_t>(0x80 | statInterruptEnable | coincidence | getMode());
        }
        case SCY_ADDRESS:
            return scrollY;
        case SCX_ADDRESS:
            return scrollX;
        case LY_ADDRESS:
            return reportedLy();
        case LYC_ADDRESS:
            return lyCompare;
        case BGP_ADDRESS:
            return bgPalette;
        case OBP0_ADDRESS:
            return objectPalette0;
        case OBP1_ADDRESS:
            return objectPalette1;
        case WY_ADDRESS:
            return windowY;
        case WX_ADDRESS:
            return windowX;
        default:
            return 0xFF;
    }
}

void DmgPpu::write(uint16_t address, uint8_t value) {
    if (address >= VRAM_START && address <= VRAM_END) {
        if (!isVramWriteBlocked()) {
            if (externalVideoRam)
                externalVideoRam->write(address, value);
            else
                videoRam[address - VRAM_START] = value;
        }
        return;
    }

    if (address >= OAM_START && address <= OAM_END) {
        const uint8_t mode = getMode();
        // The final two Mode 2 dots permit OAM writes while reads remain
        // blocked; the LCD-on write test verifies this distinct bus window.
        if (!lcdEnabled() || (mode != 3 &&
            (mode != 2 || dot >= MODE2_DOTS - 2)))
            objectRam[address - OAM_START] = value;
        return;
    }

    if (cgbMode) {
        if (address == 0xFF68 || address == 0xFF6A) {
            (address == 0xFF68 ? cgbBgIndex : cgbObjIndex) = value & 0xBF;
            return;
        }
        if (address == 0xFF69 || address == 0xFF6B) {
            auto &index = address == 0xFF69 ? cgbBgIndex : cgbObjIndex;
            auto &ram = address == 0xFF69 ? cgbBgPalettes : cgbObjPalettes;
            if (!lcdEnabled() || getMode() != 3) ram[index & 63] = value;
            if (index & 0x80) index = static_cast<uint8_t>(0x80 | ((index + 1) & 63));
            return;
        }
    }
    switch (address) {
        case LCDC_ADDRESS: {
            const bool wasEnabled = lcdEnabled();
            const bool windowWasEnabled = (lcdControl & WINDOW_ENABLE_MASK) != 0;
            lcdControl = value;
            if (nativeColorMode() && windowWasEnabled &&
                (value & WINDOW_ENABLE_MASK) == 0)
                windowYTriggered = false;
            if (wasEnabled != lcdEnabled()) {
                startupScanline = lcdEnabled();
                // LCD startup begins two dots into the normal scanline timeline.
                // Mooneye lcdon_timing-GS checks LY, mode and access windows.
                dot = startupScanline ? 2 : 0;
                ly = 0;
                windowLineCounter = 0;
                windowYTriggered = lcdEnabled() && windowY == 0;
                if (lcdEnabled()) {
                    mode3.reset();
                    beginOamScanForLine();
                    // LCD startup starts at dot 2, after the first OAM entry's
                    // normal Mode 2 sampling point.
                    scanOamObject(0);
                } else {
                    mode3.reset();
                }
                if (!lcdEnabled()) {
                    statWriteOverrideTCycles = 0;
                    frameBuffer.fill(0);
                    completedFrameBuffer.fill(0);
                    colorFrameBuffer.fill(0x7FFF);
                    completedColorFrameBuffer.fill(0x7FFF);
                }
                updateStatInterruptLine();
                if (!lcdEnabled() && lcdDisabledCallback)
                    lcdDisabledCallback();
            }
            break;
        }
        case STAT_ADDRESS:
            // DMG briefly enables every STAT source for one M-cycle. Native
            // CGB has no write glitch. Readback retains the requested mask.
            statWriteOverrideTCycles = !cgbMode && lcdEnabled() ? 4 : 0;
            statInterruptEnable = value & STAT_INTERRUPT_ENABLE_MASK;
            updateStatInterruptLine();
            break;
        case SCY_ADDRESS:
            scrollY = value;
            break;
        case SCX_ADDRESS:
            scrollX = value;
            break;
        case LY_ADDRESS:
            // LY is read-only.
            break;
        case LYC_ADDRESS:
            lyCompare = value;
            updateStatInterruptLine();
            break;
        case BGP_ADDRESS:
            bgPalette = value;
            break;
        case OBP0_ADDRESS:
            objectPalette0 = value;
            break;
        case OBP1_ADDRESS:
            objectPalette1 = value;
            break;
        case WY_ADDRESS:
            windowY = value;
            break;
        case WX_ADDRESS:
            windowX = value;
            break;
        default:
            break;
    }
}

void DmgPpu::advanceTCycles(uint64_t tCycles) {
    if (!lcdEnabled())
        return;

    // In blanking, keep per-dot work at the LY/STAT boundaries. The
    // CGB line-144 STAT edge can occur four dots before line rollover.
    constexpr uint16_t firstEndOfLineEdge = DOTS_PER_SCANLINE - 4;
    const bool idleVblank =
        ly >= VISIBLE_SCANLINES &&
        (ly != SCANLINES_PER_FRAME - 1 || dot >= LAST_LINE_ZERO_COMPARISON_DOT);
    const bool idleHblank = mode3.outputX == FRAME_WIDTH &&
                            dot >= MODE2_DOTS + mode3.duration;
    if (!statWriteOverrideTCycles && dot < firstEndOfLineEdge &&
        (idleVblank || idleHblank)) {
        const auto idleDots = std::min<uint64_t>(tCycles, firstEndOfLineEdge - 1 - dot);
        dot += static_cast<uint16_t>(idleDots);
        tCycles -= idleDots;
    }

    for (uint64_t cycle = 0; cycle < tCycles; ++cycle) {
        const bool inMode3 = hblankCallback && getMode() == 3;
        if (statWriteOverrideTCycles) --statWriteOverrideTCycles;
        advanceDot();
        if (inMode3 && getMode() == 0)
            hblankCallback();
    }
}

void DmgPpu::onCpuBusAccess(uint16_t address, CpuBusEvent event) {
    if (cgbMode || (address & 0xFF00) != 0xFE00 || !lcdEnabled() || getMode() != 2)
        return;
    const unsigned row = dot / 4;
    if (row == 0 || row >= 20) return; // The first two objects are protected.
    const auto word = [&](unsigned r, unsigned w) {
        const size_t at = r * 8 + w * 2;
        return static_cast<uint16_t>(objectRam[at] | (objectRam[at + 1] << 8));
    };
    const auto putWord = [&](unsigned r, uint16_t value) {
        objectRam[r * 8] = static_cast<uint8_t>(value);
        objectRam[r * 8 + 1] = static_cast<uint8_t>(value >> 8);
    };
    if (event == CpuBusEvent::ReadIdu && row >= 4 && row < 19) {
        const uint16_t a = word(row - 2, 0), b = word(row - 1, 0);
        const uint16_t c = word(row, 0), d = word(row - 1, 2);
        putWord(row - 1, (b & (a | c | d)) | (a & c & d));
        std::copy_n(objectRam.begin() + (row - 1) * 8, 8, objectRam.begin() + (row - 2) * 8);
        std::copy_n(objectRam.begin() + (row - 1) * 8, 8, objectRam.begin() + row * 8);
    }
    const uint16_t a = word(row, 0), b = word(row - 1, 0), c = word(row - 1, 2);
    const bool read = event == CpuBusEvent::Read || event == CpuBusEvent::ReadIdu;
    putWord(row, read ? static_cast<uint16_t>(b | (a & c))
                     : static_cast<uint16_t>(((a ^ c) & (b ^ c)) ^ c));
    std::copy_n(objectRam.begin() + (row - 1) * 8 + 2, 6, objectRam.begin() + row * 8 + 2);
}

void DmgPpu::writeOamFromDma(size_t offset, uint8_t value) {
    if (offset < objectRam.size())
        objectRam[offset] = value;
}

const DmgPpu::FrameBuffer &DmgPpu::getFrameBuffer() const {
    return frameBuffer;
}

const DmgPpu::FrameBuffer &DmgPpu::getCompletedFrameBuffer() const {
    return completedFrameBuffer;
}

void DmgPpu::setFrameCompletedCallback(std::function<void()> callback) {
    frameCompletedCallback = std::move(callback);
}

uint8_t DmgPpu::getMode() const {
    if (!lcdEnabled())
        return 0;
    if (ly >= VISIBLE_SCANLINES)
        return 1;
    if (dot < MODE2_DOTS)
        return startupScanline ? 0 : 2;
    if (dot < MODE2_DOTS + mode3.duration)
        return 3;
    return 0;
}

uint8_t DmgPpu::reportedLy() const {
    if (ly == SCANLINES_PER_FRAME - 1)
        return 0;
    // LCD startup begins two dots late, so its first line keeps the dot-454
    // LY edge. Normal DMG lines expose the next LY at dot 452; the Mooneye
    // hblank_ly_scx_timing-GS ROM checks this against the Mode 0 STAT edge.
    const uint16_t readableLyTransitionDot = startupScanline
        ? DOTS_PER_SCANLINE - 2 : DOTS_PER_SCANLINE - 4;
    return dot >= readableLyTransitionDot
        ? static_cast<uint8_t>((ly + 1) % SCANLINES_PER_FRAME) : ly;
}

bool DmgPpu::lcdEnabled() const {
    return (lcdControl & LCD_ENABLE_MASK) != 0;
}

bool DmgPpu::lyEqualsLyc() const {
    return lycCoincidence;
}

bool DmgPpu::statInterruptSignal() const {
    if (!lcdEnabled())
        return false;

    const uint8_t mode = getMode();
    const uint8_t enabled = statWriteOverrideTCycles ? STAT_INTERRUPT_ENABLE_MASK : statInterruptEnable;
    // On CGB hardware, the Mode 2 STAT source for line 144 asserts one
    // machine cycle before the VBlank request. LY has already advanced to
    // 144, while the visible line is still in its final HBlank dots. The
    // monochrome DMG instead clocks this source at VBlank entry below.
    const bool cgbVblankMode2 = cgbMode && ly == VISIBLE_SCANLINES - 1 &&
        dot >= DOTS_PER_SCANLINE - 4 && dot < DOTS_PER_SCANLINE &&
        (enabled & STAT_MODE2_INTERRUPT_MASK);
    return cgbVblankMode2 ||
           ((mode == 0) && (enabled & STAT_MODE0_INTERRUPT_MASK)) ||
           ((mode == 1) && (enabled & STAT_MODE1_INTERRUPT_MASK)) ||
           ((mode == 2) && (enabled & STAT_MODE2_INTERRUPT_MASK)) ||
           (lyEqualsLyc() && (enabled & STAT_LYC_INTERRUPT_MASK));
}

void DmgPpu::updateStatInterruptLine() {
    // The LY comparator clock stops with the LCD. Retain both its flag and
    // interrupt edge history until the LCD starts comparing again.
    // Mooneye acceptance/ppu/stat_lyc_onoff.s documents all four transitions.
    if (!lcdEnabled())
        return;
    // During the two-dot LY transition neither the old nor the next line
    // compares equal (Mooneye lcdon_timing-GS checks LYC=0 and LYC=1).
    int comparisonLine = dot < DOTS_PER_SCANLINE - 2 ? ly : -1;
    if (ly == SCANLINES_PER_FRAME - 1) {
        // Line 153 briefly compares as 153 after readable LY is already 0,
        // then blanks comparison before switching to 0. Keep that match
        // through frame rollover: neither LY nor its comparator changes then.
        comparisonLine = -1;
        if (dot >= LAST_LINE_ZERO_COMPARISON_DOT)
            comparisonLine = 0;
        else if (dot < LAST_LINE_153_COMPARISON_END_DOT)
            comparisonLine = SCANLINES_PER_FRAME - 1;
    }
    lycCoincidence = comparisonLine == lyCompare;
    const bool signal = statInterruptSignal();
    if (signal && !statInterruptLine)
        interrupts.requestInterrupt(INTERRUPT_LCD_STAT);
    statInterruptLine = signal;
}

void DmgPpu::advanceDot() {
    ++dot;
    const bool startupOamScan = startupScanline && ly == 0;
    const bool oamScanDot = startupOamScan
        ? dot >= 4 && dot <= MODE2_DOTS && (dot & 1) == 0
        : dot >= 1 && dot < MODE2_DOTS && (dot & 1) != 0;
    if (ly < VISIBLE_SCANLINES && oamScanDot &&
        mode3.windowPenaltyDotsRemaining == OAM_SCAN_IN_PROGRESS)
        scanOamObject(startupOamScan ? dot / 2 - 1 : dot / 2);

    if (ly < VISIBLE_SCANLINES && dot == MODE2_DOTS)
        prepareScanline();

    if (ly < VISIBLE_SCANLINES)
        advanceMode3Pipeline();

    if (ly < VISIBLE_SCANLINES &&
        dot == MODE2_DOTS + mode3.duration &&
        mode3.drewWindow)
        ++windowLineCounter;

    if (dot == DOTS_PER_SCANLINE) {
        ++ly;
        startupScanline = false;
        dot = 0;
        if (ly == VISIBLE_SCANLINES) {
            completedFrameBuffer = frameBuffer;
            if (cgbMode) completedColorFrameBuffer = colorFrameBuffer;
            if (frameCompletedCallback)
                frameCompletedCallback();
            windowYTriggered = false;
            // DMG also clocks the Mode 2 STAT source at VBlank entry,
            // although STAT's mode field becomes 1. Respect the combined
            // line's existing level, just as for ordinary STAT edges.
            if (((statWriteOverrideTCycles ? STAT_INTERRUPT_ENABLE_MASK : statInterruptEnable) & STAT_MODE2_INTERRUPT_MASK) &&
                !statInterruptLine)
                interrupts.requestInterrupt(INTERRUPT_LCD_STAT);
            interrupts.requestInterrupt(INTERRUPT_VBLANK);
        }
        else if (ly == SCANLINES_PER_FRAME) {
            ly = 0;
            windowLineCounter = 0;
        }
        if (ly < VISIBLE_SCANLINES)
            beginOamScanForLine();
        else
            mode3.reset();
        // DMG retains this condition until VBlank, even if LCDC.5 is clear.
        if (ly < VISIBLE_SCANLINES && ly == windowY)
            windowYTriggered = true;
    }
    updateStatInterruptLine();
}

void DmgPpu::advanceMode3Pipeline() {
    // Mode 3 has a 12-dot startup, plus the initial SCX fine-scroll discard,
    // before its visible output. Keep pixels on the PPU clock so palette
    // writes affect only pixels not yet sent to the LCD.
    const uint16_t firstFetchedPixelDot = MODE2_DOTS + 13;
    const uint16_t firstPixelDot = firstFetchedPixelDot + mode3.fineScroll;
    bool outputStalled = false;
    const bool outputReady = ly < VISIBLE_SCANLINES && mode3.outputX < FRAME_WIDTH &&
        dot >= firstPixelDot && dot < MODE2_DOTS + mode3.duration + 1;
    if (outputReady) {
        if (mode3.windowPenaltyPending &&
            mode3.outputX == mode3.windowStartX) {
            mode3.windowPenaltyPending = false;
            mode3.windowStarted = true;
            mode3.backgroundFifo.clear();
            mode3.windowPenaltyDotsRemaining = WINDOW_PENALTY_DOTS - 1;
            outputStalled = true;
        } else if (mode3.windowPenaltyDotsRemaining > 0) {
            --mode3.windowPenaltyDotsRemaining;
            outputStalled = true;
        } else {
            outputStalled = advanceObjectFetchPipeline();
        }
    }
    if (ly < VISIBLE_SCANLINES && dot >= MODE2_DOTS &&
        mode3.outputX < FRAME_WIDTH && !outputStalled)
        advanceBackgroundFetch();

    // SCX's fine offset discards pixels from the first fetched BG tile before
    // visible output. A window beginning at X=0 replaces that source first.
    if (dot >= firstFetchedPixelDot && dot < firstPixelDot &&
        !(mode3.drewWindow && mode3.windowStartX == 0)) {
        uint8_t discardedPixel = 0;
        mode3.backgroundFifo.pop(discardedPixel);
    }

    if (outputReady && !outputStalled)
        emitMode3Pixel();
}

bool DmgPpu::advanceObjectFetchPipeline() {
    if (!mode3.objectFetcher.active()) {
        while (mode3.nextObjectFetchEvent < mode3.objectFetchEventCount &&
               mode3.objectFetchEvents[mode3.nextObjectFetchEvent].startX ==
                   mode3.outputX) {
            ObjectFetchEvent &event =
                mode3.objectFetchEvents[mode3.nextObjectFetchEvent];
            if (event.transferDots == 0) {
                // Untimed events retain OBJ data for a later LCDC.1 enable.
                resolveObjectDataForFetch(event);
                readObjectTilePlane(event, false);
                readObjectTilePlane(event, true);
                decodeObjectTileRow(event);
                mode3.objectFifo.overlay(event);
                ++mode3.nextObjectFetchEvent;
                continue;
            }

            mode3.activeObjectFetchEvent = mode3.nextObjectFetchEvent;
            mode3.objectFetcher.begin(event);
            ++mode3.nextObjectFetchEvent;
            break;
        }
    }
    if (!mode3.objectFetcher.active())
        return false;

    advanceBackgroundFetcherForObjectFetch();
    advanceActiveObjectFetch();
    // The completion dot still belongs to this fetch. Output and another
    // same-position OBJ fetch may resume only on the following dot.
    return true;
}

void DmgPpu::advanceBackgroundFetcherForObjectFetch() {
    // OBJ arbitration stops catch-up when either the fetcher reaches Push or
    // the BG FIFO has pixels queued. Rows still push only into an empty FIFO.
    if (mode3.fetcher.phase == BackgroundFetcherState::Phase::Push ||
        mode3.backgroundFifo.size > 0)
        return;

    advanceBackgroundFetch();
}

void DmgPpu::advanceActiveObjectFetch() {
    ObjectFetchEvent &event =
        mode3.objectFetchEvents[mode3.activeObjectFetchEvent];
    switch (mode3.objectFetcher.advanceOneDot()) {
    case ObjectFetcherState::FetchAction::None:
        break;
    case ObjectFetcherState::FetchAction::ReadLowPlane:
        resolveObjectDataForFetch(event);
        readObjectTilePlane(event, false);
        break;
    case ObjectFetcherState::FetchAction::ReadHighPlane:
        readObjectTilePlane(event, true);
        decodeObjectTileRow(event);
        mode3.objectFifo.overlay(event);
        break;
    }
}

void DmgPpu::emitMode3Pixel() {
    uint8_t backgroundColorIndex = 0;
    ObjectPixel objectPixel;
    if (mode3.windowStarted) {
        // Window pixels retain the line-start sampling model while sharing
        // the same Mode 3 pixel-output and palette path as BG FIFO pixels.
        mode3.backgroundFifo.pop(backgroundColorIndex);
        backgroundColorIndex = mode3.windowColorIndices[mode3.outputX];
        mode3.objectFifo.popAndShift(objectPixel);
        renderPixel(mode3.outputX++, backgroundColorIndex, objectPixel);
    } else if (mode3.backgroundFifo.pop(backgroundColorIndex)) {
        mode3.objectFifo.popAndShift(objectPixel);
        renderPixel(mode3.outputX++, backgroundColorIndex, objectPixel);
    } else {
        // A visible pixel cannot leave the PPU until its FIFO entry exists.
        ++mode3.duration;
    }
}

void DmgPpu::prepareScanline() {
    const bool progressiveOamScan =
        mode3.windowPenaltyDotsRemaining == OAM_SCAN_IN_PROGRESS;
    const auto scannedObjects = mode3.objectFetchEvents;
    const uint8_t scannedObjectCount = mode3.objectFetchEventCount;
    mode3.reset();
    mode3.fineScroll = scrollX & 0x07;
    mode3.duration = MODE3_BASE_DOTS + mode3.fineScroll;

    const bool bgWindowEnabled = nativeColorMode() || (lcdControl & BG_WINDOW_ENABLE_MASK) != 0;
    const uint16_t windowTileMapOffset =
        (lcdControl & WINDOW_TILE_MAP_MASK) ? 0x1C00 : 0x1800;
    const bool windowEnabled = bgWindowEnabled && (lcdControl & WINDOW_ENABLE_MASK) &&
                               windowYTriggered && windowX <= 166;
    const int windowLeft = static_cast<int>(windowX) - 7;
    if (windowEnabled && windowLeft < static_cast<int>(FRAME_WIDTH)) {
        mode3.windowStartX = static_cast<uint8_t>(std::max(0, windowLeft));
        mode3.windowPenaltyPending = true;
        mode3.duration += WINDOW_PENALTY_DOTS;
    }

    for (size_t x = 0; x < FRAME_WIDTH; ++x) {
        if (bgWindowEnabled && windowEnabled && static_cast<int>(x) >= windowLeft) {
            const uint8_t windowPixelX = static_cast<uint8_t>(
                static_cast<int>(x) - windowLeft);
            mode3.windowColorIndices[x] = getTileMapPixel(windowTileMapOffset,
                                                           windowPixelX,
                                                           windowLineCounter);
            mode3.drewWindow = true;
        }
    }

    // OAM has already been scanned for this line, so retain its object pixels
    // even when LCDC.1 currently hides them. A mid-Mode-3 write can enable the
    // object output again before its pixels are emitted.
    // During Mode-2 OAM scan, active OAM DMA makes the PPU see every object as
    // off-screen on most hardware revisions (Pan Docs, OAM DMA bus conflicts).
    if (oamDmaActiveCallback && oamDmaActiveCallback())
        return;
    prepareObjects((lcdControl & OBJECT_ENABLE_MASK) != 0,
                   progressiveOamScan, scannedObjects, scannedObjectCount);
}

uint16_t DmgPpu::backgroundBitplaneAddressOffset(bool high) const {
    int tileOffset;
    if (lcdControl & TILE_DATA_SELECT_MASK) {
        tileOffset = mode3.fetcher.tile * 16;
    } else {
        const int signedIndex = mode3.fetcher.tile < 0x80
                                    ? mode3.fetcher.tile : mode3.fetcher.tile - 0x100;
        tileOffset = 0x1000 + signedIndex * 16;
    }
    // On DMG, each bitplane samples SCY separately, while the tile number
    // remains latched from the preceding tile-map data phase. This address is
    // captured in the bitplane's T1 phase and read from VRAM in T2.
    const uint8_t row = nativeColorMode() ? static_cast<uint8_t>(cgbFetchRow ^ ((cgbFetchAttributes & 0x40) ? 7 : 0))
        : static_cast<uint8_t>(scrollY + ly) & 7;
    return static_cast<uint16_t>(tileOffset + row * 2 + (high ? 1 : 0));
}

void DmgPpu::advanceBackgroundFetch() {
    // Each VRAM fetch has an address phase (T1) and a data phase (T2). Keep
    // these as explicit per-dot states so OBJ arbitration can later schedule
    // shared-bus actions without changing the existing fetch cadence.
    auto &fetcher = mode3.fetcher;
    if (fetcher.startupDotsRemaining > 0) {
        --fetcher.startupDotsRemaining;
        return;
    }

    switch (fetcher.phase) {
    case BackgroundFetcherState::Phase::TileMapAddress: {
        const uint8_t sourceX = static_cast<uint8_t>(
            (scrollX & 0xF8) + fetcher.tileColumn * 8);
        const uint8_t sourceY = static_cast<uint8_t>(scrollY + ly);
        const uint16_t backgroundMap =
            (lcdControl & BG_TILE_MAP_MASK) ? 0x1C00 : 0x1800;
        fetcher.tileMapAddress = static_cast<uint16_t>(
            backgroundMap + (sourceY / 8) * 32 + sourceX / 8);
        fetcher.phase = BackgroundFetcherState::Phase::TileMapData;
        break;
    }
    case BackgroundFetcherState::Phase::TileMapData:
        fetcher.tile = readVideoBank(0, fetcher.tileMapAddress);
        if (nativeColorMode()) {
            cgbFetchAttributes = readVideoBank(1, fetcher.tileMapAddress);
            cgbFetchRow = static_cast<uint8_t>(scrollY + ly) & 7;
        }
        fetcher.phase = BackgroundFetcherState::Phase::TileDataLowAddress;
        break;
    case BackgroundFetcherState::Phase::TileDataLowAddress:
        fetcher.lowPlaneAddress = backgroundBitplaneAddressOffset(false);
        fetcher.phase = BackgroundFetcherState::Phase::TileDataLow;
        break;
    case BackgroundFetcherState::Phase::TileDataLow:
        fetcher.low = readVideoBank(nativeColorMode() ? (cgbFetchAttributes >> 3) & 1 : 0, fetcher.lowPlaneAddress);
        fetcher.phase = BackgroundFetcherState::Phase::TileDataHighAddress;
        break;
    case BackgroundFetcherState::Phase::TileDataHighAddress:
        fetcher.highPlaneAddress = backgroundBitplaneAddressOffset(true);
        fetcher.phase = BackgroundFetcherState::Phase::TileDataHigh;
        break;
    case BackgroundFetcherState::Phase::TileDataHigh:
        fetcher.high = readVideoBank(nativeColorMode() ? (cgbFetchAttributes >> 3) & 1 : 0, fetcher.highPlaneAddress);
        fetcher.phase = BackgroundFetcherState::Phase::Push;
        break;
    case BackgroundFetcherState::Phase::Push:
        // The FIFO accepts a decoded row only when empty. Keep the second
        // push-state dot separate from the row write, matching the old cadence.
        if (!mode3.backgroundFifo.pushRow(fetcher.low, fetcher.high, nativeColorMode() ? cgbFetchAttributes : 0))
            return;
        fetcher.phase = BackgroundFetcherState::Phase::AdvanceTileColumn;
        break;
    case BackgroundFetcherState::Phase::AdvanceTileColumn:
        ++fetcher.tileColumn;
        fetcher.phase = BackgroundFetcherState::Phase::TileMapAddress;
        break;
    }
}

void DmgPpu::renderPixel(size_t screenX, uint8_t backgroundColorIndex,
                         const ObjectPixel &objectPixel) {
    const size_t frameOffset = static_cast<size_t>(ly) * FRAME_WIDTH + screenX;
    if (nativeColorMode()) {
        if (speedSwitchPpuMode < 2) {
            colorFrameBuffer[frameOffset] = 0;
            frameBuffer[frameOffset] = 0;
            return;
        }
        const uint8_t color = backgroundColorIndex & 3;
        const bool bgWins = (lcdControl & 1) && color != 0
            && ((backgroundColorIndex & 0x20) || objectPixel.behindBackground);
        const bool objWins = speedSwitchPpuMode == 3 && (lcdControl & OBJECT_ENABLE_MASK) && objectPixel.colorIndex != 0 && !bgWins;
        colorFrameBuffer[frameOffset] = objWins
            ? cgbColor(true, objectPixel.cgbPalette, objectPixel.colorIndex)
            : cgbColor(false, (backgroundColorIndex >> 2) & 7, color);
        frameBuffer[frameOffset] = objWins ? objectPixel.colorIndex : color;
        return;
    }
    backgroundColorIndex &= 3;
    const bool backgroundEnabled = (lcdControl & BG_WINDOW_ENABLE_MASK) != 0;
    if (!backgroundEnabled)
        backgroundColorIndex = 0;
    frameBuffer[frameOffset] =
        applyPalette(bgPalette, backgroundColorIndex);

    if (cgbMode) colorFrameBuffer[frameOffset] = cgbColor(false, 0, frameBuffer[frameOffset]);
    if ((lcdControl & OBJECT_ENABLE_MASK) != 0 && objectPixel.colorIndex != 0 &&
        !(objectPixel.behindBackground && backgroundEnabled &&
          backgroundColorIndex != 0)) {
        const uint8_t palette = objectPixel.usesPalette1
                                    ? objectPalette1
                                    : objectPalette0;
        frameBuffer[frameOffset] = applyPalette(palette, objectPixel.colorIndex);
        if (cgbMode) colorFrameBuffer[frameOffset] = cgbColor(true, objectPixel.usesPalette1 ? 1 : 0, frameBuffer[frameOffset]);
    }
}

uint8_t DmgPpu::getTilePixel(uint8_t tileIndex, uint8_t x, uint8_t y,
                             bool unsignedTileData) const {
    int tileDataOffset;
    if (unsignedTileData) {
        tileDataOffset = static_cast<int>(tileIndex) * 16;
    } else {
        const int signedTileIndex = tileIndex < 0x80 ? tileIndex : tileIndex - 0x100;
        tileDataOffset = 0x1000 + signedTileIndex * 16;
    }

    const size_t rowOffset = static_cast<size_t>(tileDataOffset) + y * 2;
    const uint8_t bit = static_cast<uint8_t>(7 - x);
    const uint8_t lowBit = (readVideoBank(0, rowOffset) >> bit) & 0x01;
    const uint8_t highBit = (readVideoBank(0, rowOffset + 1) >> bit) & 0x01;
    return static_cast<uint8_t>(lowBit | (highBit << 1));
}

uint8_t DmgPpu::getTileMapPixel(uint16_t tileMapOffset, uint8_t x, uint8_t y) const {
    const size_t mapIndex = static_cast<size_t>(y / 8) * 32 + x / 8;
    const uint8_t tileIndex = readVideoBank(0, tileMapOffset + mapIndex);
    if (nativeColorMode()) {
        const uint8_t attr = readVideoBank(1, tileMapOffset + mapIndex);
        const uint8_t row = (y & 7) ^ ((attr & 0x40) ? 7 : 0);
        const uint8_t bit = (attr & 0x20) ? (x & 7) : 7 - (x & 7);
        const int tile = (lcdControl & TILE_DATA_SELECT_MASK) ? tileIndex * 16
            : 0x1000 + (tileIndex < 0x80 ? tileIndex : tileIndex - 0x100) * 16;
        const auto low = readVideoBank((attr >> 3) & 1, static_cast<size_t>(tile + row * 2));
        const auto high = readVideoBank((attr >> 3) & 1, static_cast<size_t>(tile + row * 2 + 1));
        return static_cast<uint8_t>(((low >> bit) & 1) | (((high >> bit) & 1) << 1)
            | ((attr & 7) << 2) | ((attr & 0x80) ? 0x20 : 0));
    }
    return getTilePixel(tileIndex, x % 8, y % 8,
                        (lcdControl & TILE_DATA_SELECT_MASK) != 0);
}

void DmgPpu::beginOamScanForLine() {
    mode3.objectFetchEvents.fill({});
    mode3.objectFetchEventCount = 0;
    mode3.nextObjectFetchEvent = 0;
    mode3.activeObjectFetchEvent = 0;
    mode3.windowPenaltyDotsRemaining = OAM_SCAN_IN_PROGRESS;
}

void DmgPpu::scanOamObject(size_t index) {
    if (index >= OBJECT_COUNT ||
        mode3.objectFetchEventCount >= MAX_OBJECTS_PER_SCANLINE)
        return;

    const size_t base = index * OBJECT_ENTRY_SIZE;
    const uint8_t y = readObjectOamForPpu(base);
    const int objectHeight = (lcdControl & OBJECT_SIZE_MASK) ? 16 : 8;
    const int objectTop = static_cast<int>(y) - 16;
    const int objectRow = static_cast<int>(ly) - objectTop;
    if (objectRow < 0 || objectRow >= objectHeight)
        return;

    auto &candidate =
        mode3.objectFetchEvents[mode3.objectFetchEventCount++];
    // Until Mode 3 replaces this slot with a fetch event, tileIndex and
    // tileRow hold the scan-time Y and row latches.
    candidate.oamIndex = static_cast<uint8_t>(index);
    candidate.tileIndex = y;
    candidate.startX = readObjectOamForPpu(base + 1);
    candidate.tileRow = static_cast<uint8_t>(objectRow);
}

void DmgPpu::prepareObjects(
    bool includeFetchPenalties, bool progressiveOamScan,
    const std::array<ObjectFetchEvent, MAX_OBJECTS_PER_SCANLINE> &scannedObjects,
    uint8_t scannedObjectCount) {
    if (nativeColorMode() && speedSwitchPpuMode != 3) return;
    struct Object {
        size_t oamIndex;
        uint8_t x;
        uint8_t y;
    };

    std::array<Object, MAX_OBJECTS_PER_SCANLINE> selected{};
    size_t selectedCount = 0;

    if (progressiveOamScan) {
        for (size_t index = 0;
             index < scannedObjectCount && selectedCount < selected.size();
             ++index) {
            const auto &candidate = scannedObjects[index];
            selected[selectedCount++] = {
                candidate.oamIndex, candidate.startX, candidate.tileIndex};
        }
    } else {
        // Legacy snapshots predate progressive Mode 2 scanning. Retain their
        // old bulk-selection behavior for the scanline they were saved in.
        const int objectHeight = (lcdControl & OBJECT_SIZE_MASK) ? 16 : 8;
        for (size_t index = 0;
             index < OBJECT_COUNT && selectedCount < selected.size();
             ++index) {
            const size_t base = index * OBJECT_ENTRY_SIZE;
            const int objectTop = static_cast<int>(objectRam[base]) - 16;
            if (static_cast<int>(ly) < objectTop ||
                static_cast<int>(ly) >= objectTop + objectHeight)
                continue;
            selected[selectedCount++] = {
                index, objectRam[base + 1], objectRam[base]};
        }
    }

    std::sort(selected.begin(), selected.begin() + selectedCount,
              [](const Object &left, const Object &right) {
                  return left.x == right.x ? left.oamIndex < right.oamIndex
                                           : left.x < right.x;
              });

    const bool bgWindowEnabled = nativeColorMode() || (lcdControl & BG_WINDOW_ENABLE_MASK) != 0;
    const bool windowEnabled = bgWindowEnabled &&
                               (lcdControl & WINDOW_ENABLE_MASK) &&
                               windowYTriggered && windowX <= 166;
    const int windowLeft = static_cast<int>(windowX) - 7;
    // The OAM search records Y/X eligibility per entry, while LCDC.2 is
    // sampled when the selected object row is prepared for Mode 3.
    const int objectHeight = (lcdControl & OBJECT_SIZE_MASK) ? 16 : 8;
    // Track BG and window tile columns separately. The first object that
    // interrupts a tile fetch pays the alignment wait; later objects in that
    // already-fetched tile pay only the fixed object-fetch cost.
    std::array<bool, 64> fetchedBackgroundTiles{};
    bool fetchedXZeroObject = false;
    bool initialObjectFetchOverlapUsed = false;

    for (size_t selectedIndex = 0; selectedIndex < selectedCount;
         ++selectedIndex) {
        const Object &object = selected[selectedIndex];
        const int objectLeft = static_cast<int>(object.x) - 8;
        if (object.x >= FRAME_WIDTH + 8 && object.x != 0)
            continue;

        ObjectFetchEvent event;
        event.startX = static_cast<uint8_t>(std::max(0, objectLeft));
        event.firstPixelIndex = static_cast<uint8_t>(std::max(0, -objectLeft));

        if (includeFetchPenalties) {
            uint16_t penalty = 0;
            event.transferDots = 6;
            if (object.x == 0) {
                // An OBJ at X=0 is fully off-screen, but the DMG still fetches it.
                // The initial fetch costs 11 dots; additional X=0 objects at the
                // same fetch position pay only the flat six-dot fetch cost.
                penalty = fetchedXZeroObject ? 6 : 11;
                event.alignmentDots = static_cast<uint8_t>(penalty - event.transferDots);
                fetchedXZeroObject = true;
            } else {
                const bool firstPixelUsesWindow =
                    windowEnabled && objectLeft >= windowLeft;

                uint8_t tilePixelX;
                size_t fetchedTileIndex;
                if (firstPixelUsesWindow) {
                    const uint8_t windowPixelX = static_cast<uint8_t>(
                        objectLeft - windowLeft);
                    tilePixelX = windowPixelX & 0x07;
                    fetchedTileIndex = 32 + (windowPixelX >> 3);
                } else {
                    const uint8_t backgroundPixelX = static_cast<uint8_t>(
                        scrollX + static_cast<uint8_t>(objectLeft));
                    tilePixelX = backgroundPixelX & 0x07;
                    fetchedTileIndex = backgroundPixelX >> 3;
                }

                penalty = event.transferDots;
                if (!fetchedBackgroundTiles[fetchedTileIndex]) {
                    fetchedBackgroundTiles[fetchedTileIndex] = true;
                    const int backgroundPixelsToRight = 7 - tilePixelX;
                    event.alignmentDots = static_cast<uint8_t>(
                        std::max(0, backgroundPixelsToRight - 2));
                    penalty = static_cast<uint16_t>(penalty + event.alignmentDots);
                }
            }

            // The first object fetch overlaps one dot of the initial background
            // fetch phase; later object fetches do not share this overlap.
            if (!initialObjectFetchOverlapUsed) {
                --penalty;
                --event.transferDots;
                initialObjectFetchOverlapUsed = true;
            }

            mode3.duration = static_cast<uint16_t>(mode3.duration + penalty);
        }

        const size_t base = object.oamIndex * OBJECT_ENTRY_SIZE;
        event.oamIndex = static_cast<uint8_t>(object.oamIndex);
        event.tileIndex = objectRam[base + 2];
        const int objectRow = static_cast<int>(ly) -
                              (static_cast<int>(object.y) - 16);
        event.tileRow = static_cast<uint8_t>(0x80 |
            (objectHeight == 16 ? 0x40 : 0) |
            (objectRow & (objectHeight - 1)));
        event.attributes = objectRam[base + 3];

        mode3.objectFetchEvents[mode3.objectFetchEventCount++] = event;
    }
}

uint8_t DmgPpu::readObjectOamForPpu(size_t address) const {
    if (address >= objectRam.size())
        return 0xFF;
    size_t readAddress = address;
    if (oamDmaPpuReadAddressCallback) {
        const size_t dmaAddress = oamDmaPpuReadAddressCallback(address);
        if (dmaAddress < objectRam.size())
            readAddress = dmaAddress;
    }
    return objectRam[readAddress];
}

void DmgPpu::resolveObjectDataForFetch(ObjectFetchEvent &event) {
    constexpr uint8_t RAW_ROW_FLAG = 0x80;
    constexpr uint8_t TALL_OBJECT_FLAG = 0x40;
    constexpr uint8_t ROW_MASK = 0x0F;
    if ((event.tileRow & RAW_ROW_FLAG) == 0)
        return; // Legacy snapshots retain their already-resolved fetch data.

    const size_t base = static_cast<size_t>(event.oamIndex) * OBJECT_ENTRY_SIZE;
    const uint8_t attributes = readObjectOamForPpu(base + 3);
    const uint8_t objectHeight = (event.tileRow & TALL_OBJECT_FLAG) ? 16 : 8;
    int objectRow = event.tileRow & ROW_MASK;
    if (attributes & 0x40)
        objectRow = objectHeight - 1 - objectRow;

    uint8_t tileIndex = readObjectOamForPpu(base + 2);
    if (objectHeight == 16) {
        tileIndex &= 0xFE;
        tileIndex = static_cast<uint8_t>(tileIndex + objectRow / 8);
        objectRow %= 8;
    }
    event.tileIndex = tileIndex;
    event.tileRow = static_cast<uint8_t>(objectRow);
    event.attributes = attributes;
}

void DmgPpu::readObjectTilePlane(ObjectFetchEvent &event, bool high) const {
    const size_t rowOffset = static_cast<size_t>(event.tileIndex) * 16 +
                             event.tileRow * 2 + (high ? 1 : 0);
    if (high)
        event.high = readVideoBank(nativeColorMode() ? (event.attributes >> 3) & 1 : 0, rowOffset);
    else
        event.low = readVideoBank(nativeColorMode() ? (event.attributes >> 3) & 1 : 0, rowOffset);
}

void DmgPpu::decodeObjectTileRow(ObjectFetchEvent &event) const {
    for (size_t sourcePixel = 0; sourcePixel < event.pixels.size(); ++sourcePixel) {
        const uint8_t bit = static_cast<uint8_t>(
            (event.attributes & 0x20) ? sourcePixel : 7 - sourcePixel);
        const uint8_t colorIndex = static_cast<uint8_t>(
            ((event.low >> bit) & 0x01) | (((event.high >> bit) & 0x01) << 1));
        event.pixels[sourcePixel] = {
            colorIndex,
            (event.attributes & 0x10) != 0,
            (event.attributes & 0x80) != 0,
            static_cast<uint8_t>(nativeColorMode() ? event.attributes & 7 : 0),
            static_cast<uint8_t>(cgbMode && !cgbXPriority ? event.oamIndex : 0xFF)};
    }
}

uint8_t DmgPpu::applyPalette(uint8_t palette, uint8_t colorIndex) {
    return static_cast<uint8_t>((palette >> (colorIndex * 2)) & 0x03);
}

}
