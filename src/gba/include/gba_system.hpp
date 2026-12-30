#ifndef LOTUSGBA_GBA_SYSTEM_HPP
#define LOTUSGBA_GBA_SYSTEM_HPP

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

#include "arm7tdmi.hpp"
#include "gba_audio.hpp"
#include "gba_cartridge_rtc.hpp"
#include "gba_rfu_protocol.hpp"

namespace LOTUSGBA {

namespace PokemonLink {
constexpr uint64_t FIRERED_US_REV1 = 0x246db3b71f7cd2b5ull;
constexpr uint64_t LEAFGREEN_US_REV1 = 0xfe856e8bdb61becaull;
constexpr uint64_t FIRERED_US_REV0 = 0x7bdb97b2a82343d0ull;
constexpr uint64_t LEAFGREEN_US_REV0 = 0x952bcbce7525b2e7ull;
constexpr bool isKantoRom(uint64_t id) {
    return id == FIRERED_US_REV0 || id == LEAFGREEN_US_REV0 ||
        id == FIRERED_US_REV1 || id == LEAFGREEN_US_REV1;
}

// Canonical header identities for Japanese Gen 3 cartridges (game codes
// AXVJ/AXPJ/BPEJ/BPRJ/BPGJ). These are profile identities, not whole-ROM
// fingerprints: every revision of a title maps to the same profile, and
// entering a profile does not by itself claim verified support.
constexpr uint64_t RUBY_JP = 0x4a50525542590001ull;
constexpr uint64_t SAPPHIRE_JP = 0x4a50534150500002ull;
constexpr uint64_t EMERALD_JP = 0x4a50454d45000003ull;
constexpr uint64_t FIRERED_JP = 0x4a50465245000004ull;
constexpr uint64_t LEAFGREEN_JP = 0x4a504c4700000005ull;
constexpr bool isJapaneseHoennRom(uint64_t id) {
    return id == RUBY_JP || id == SAPPHIRE_JP || id == EMERALD_JP;
}
constexpr bool isJapaneseKantoRom(uint64_t id) {
    return id == FIRERED_JP || id == LEAFGREEN_JP;
}
constexpr bool isJapaneseGen3Rom(uint64_t id) {
    return isJapaneseHoennRom(id) || isJapaneseKantoRom(id);
}
// Ruby/Sapphire have no Wireless Adapter support in the original games.
constexpr bool isJapaneseRfuRom(uint64_t id) {
    return id == EMERALD_JP || isJapaneseKantoRom(id);
}

uint64_t romFingerprint(const std::vector<uint8_t>& rom);
uint64_t cartridgeIdentity(const std::vector<uint8_t>& rom);
} // namespace PokemonLink

class GbaSystem final : public GbaBus {
public:
    static constexpr unsigned SCREEN_WIDTH = 240;
    static constexpr unsigned SCREEN_HEIGHT = 160;
    static constexpr size_t PIXEL_COUNT = SCREEN_WIDTH * SCREEN_HEIGHT;
    static constexpr size_t EXTERNAL_WORK_RAM_SIZE = 256 * 1024;
    static constexpr size_t INTERNAL_WORK_RAM_SIZE = 32 * 1024;
    static constexpr uint32_t CYCLES_PER_FRAME = 1232 * 228;
    static constexpr size_t SRAM_SIZE = 32 * 1024;
    static constexpr size_t FLASH_SIZE = 64 * 1024;
    static constexpr size_t FLASH1M_SIZE = 128 * 1024;
    static constexpr size_t EEPROM512_SIZE = 512;
    static constexpr size_t EEPROM_SIZE = 8 * 1024;
    static constexpr size_t REMOTE_MULTIPLAYER_DATA_BLOCK_QUEUE_LIMIT = 64;
    static constexpr unsigned AUDIO_SAMPLE_RATE = GbaAudio::SAMPLE_RATE;

    struct FrameResult {
        bool success = false;
        uint32_t cycles = 0;
    };

    explicit GbaSystem(std::vector<uint8_t> rom,
                       std::vector<uint8_t> bios = {},
                       std::shared_ptr<std::vector<uint8_t>> saveData = nullptr,
                       std::shared_ptr<std::vector<uint8_t>> rtcData = nullptr,
                       std::optional<int64_t> rtcSessionEpoch = std::nullopt);
    ~GbaSystem() override;
    GbaSystem(const GbaSystem &) = delete;
    GbaSystem &operator=(const GbaSystem &) = delete;

    void reset();
    FrameResult runFrame();
    // Host timing only. Guest cycles never depend on this clock.
    struct RemoteWaitClock {
        using Clock = std::chrono::steady_clock;
        std::function<Clock::time_point()> now;
        std::function<void(Clock::duration)> sleepFor;
    };
    FrameResult runFrameWithRemoteWaitClock(const RemoteWaitClock &clock);
    // The calling system is the parent and schedules both CPUs.
    void connectLinkChild(GbaSystem &child);
    void disconnectLink();
    using MultiplayerStartSender =
        std::function<void(uint32_t sequence, uint16_t word,
                           uint8_t baudIndex, uint64_t elapsedCycles)>;
    using MultiplayerWordSender =
        std::function<void(uint32_t sequence, uint16_t word)>;
    using MultiplayerReadinessSender = std::function<void(bool ready)>;
    using MultiplayerFrameSender = std::function<void(uint64_t frame)>;
    using RemoteMultiplayerEventPump = std::function<void()>;
    using MultiplayerWordPredictor =
        std::function<std::optional<uint16_t>(uint32_t sequence,
                                              uint16_t localWord)>;
    using MultiplayerDataWords = std::array<uint16_t, 8>;
    using MultiplayerDataBlockSender =
        std::function<bool(uint32_t sequence, const MultiplayerDataWords &words,
                           uint16_t checksum)>;
    enum class RemoteMultiplayerDataBlockRejectReason {
        None,
        LinkNotConfigured,
        LinkDisconnected,
        BufferedProtocolNotRequested,
        SequenceMismatch,
        QueueFull,
        ChecksumMismatch,
    };
    struct RemoteMultiplayerDataBlockResult {
        RemoteMultiplayerDataBlockRejectReason reason =
            RemoteMultiplayerDataBlockRejectReason::None;
        uint32_t expectedSequence = 0;
        size_t queuedBlocks = 0;
        bool activeBlock = false;
        uint16_t calculatedChecksum = 0;

        bool accepted() const {
            return reason == RemoteMultiplayerDataBlockRejectReason::None;
        }
    };
    using RfuAdvertisement = std::array<uint32_t, 6>;
    using RfuDataReceiveResult = GbaRfuDataChannel::ReceiveResult;
    using RfuAdvertisementSender = std::function<void(
        uint32_t sequence, uint16_t id, const RfuAdvertisement &data)>;
    using RfuConnectionSender = std::function<void(
        uint32_t sequence, uint16_t sourceId, uint16_t targetId)>;
    using RfuDataSender = std::function<bool(
        uint32_t sequence, uint8_t payloadBytes,
        const std::vector<uint32_t> &frameWords)>;
    using RfuDataAcceptedSender = std::function<void(uint32_t sequence)>;
    using RfuDisconnectSender = std::function<void()>;
    void configureRemoteMultiplayerLink(bool child, bool connected,
                                        MultiplayerStartSender sendStart,
                                        MultiplayerWordSender sendWord,
                                        MultiplayerReadinessSender sendReady,
                                        MultiplayerFrameSender sendFrame = {},
                                        MultiplayerWordPredictor predictWord = {},
                                        MultiplayerDataBlockSender sendDataBlock = {});
    void setRemoteMultiplayerBufferedProtocol(bool enabled);
    void setEmeraldProbeProgress(bool enabled) { emeraldProbeProgress_ = enabled; }
    bool remoteMultiplayerBufferedProtocolActive() const {
        return remoteBufferedProtocolActive_;
    }
    void setRemoteMultiplayerEventPump(RemoteMultiplayerEventPump pump);
    void setRemoteBufferedChildHandshakeReady(std::function<bool()> ready);
    void setRemoteMultiplayerConnected(bool connected);
    void setRemoteMultiplayerReady(bool ready, uint64_t peerFrame = 0);
    bool receiveRemoteMultiplayerFrame(uint64_t peerFrame);
    uint64_t remoteFrameCount() const { return remoteFrameCount_; }
    uint64_t remoteGuestFrameCount() const {
        return remoteRfuEnabled_ ? rfuGuestFrameCount_ : remoteFrameCount_;
    }
    uint64_t remoteSioTransferCount() const { return remoteTransferSequence_; }
    uint64_t remoteElapsedCycles() const {
        return emulatedCycles_ - remoteLocalReadyCycle_;
    }
    bool receiveRemoteMultiplayerStart(uint32_t sequence, uint16_t parentWord,
                                       uint8_t baudIndex,
                                       uint64_t elapsedCycles = 0);
    bool receiveRemoteMultiplayerWord(uint32_t sequence, uint16_t childWord);
    const std::string &remoteWordRejection() const { return remoteWordRejection_; }
    bool receiveRemoteMultiplayerDataBlock(
        uint32_t sequence, const MultiplayerDataWords &words,
        uint16_t checksum);
    RemoteMultiplayerDataBlockResult receiveRemoteMultiplayerDataBlockDetailed(
        uint32_t sequence, const MultiplayerDataWords &words,
        uint16_t checksum);
    // RFU data uses independent TX/RX streams with locally owned TX
    // completion: a send completes once the bounded transport owns its
    // immutable bytes, and peer packets publish RX independently.
    void configureRemoteRfuLink(uint16_t localId, uint16_t peerId,
                                RfuAdvertisementSender sendAdvertisement,
                                RfuConnectionSender sendConnection,
                                RfuDataSender sendData,
                                RfuDataAcceptedSender sendDataAccepted = {},
                                RfuDisconnectSender sendDisconnect = {});
    void setRfuDiagnosticLogger(
        std::function<void(const std::string &)> logger, bool detailed = false);
    void setRemoteRfuEventPump(std::function<void()> pump);
    bool receiveRemoteRfuAdvertisement(uint32_t sequence, uint16_t id,
                                       const RfuAdvertisement &data);
    bool receiveRemoteRfuConnectionRequest(uint32_t sequence,
                                           uint16_t sourceId,
                                           uint16_t targetId);
    bool receiveRemoteRfuConnectionResult(uint32_t sequence,
                                          uint16_t targetId, uint8_t slot,
                                          bool accepted);
    RfuDataReceiveResult receiveRemoteRfuData(
        uint32_t sequence, uint8_t payloadBytes,
        const std::vector<uint32_t> &frameWords);
    void receiveRemoteRfuDisconnect();
    void queueRemoteRfuDisconnect(size_t deferred);
    void disconnectRemoteRfuLink();
    void disconnectRemoteMultiplayerLink();
    FrameResult runLinkedFrame();
    void setPressedButtons(uint16_t activeHighMask);

    const std::array<uint16_t, PIXEL_COUNT> &frameBuffer() const {
        return frameBuffer_;
    }
    const std::array<uint16_t, PIXEL_COUNT> &completedFrameBuffer() const {
        return completedFrameBuffer_;
    }
    const Arm7Tdmi &cpu() const { return cpu_; }
    const std::string &fault() const { return cpu_.fault(); }
    uint8_t *getSaveRamData();
    size_t getSaveRamSize() const;
    std::shared_ptr<std::vector<uint8_t>> getSaveRamStorage() const;
    uint8_t *getExternalWorkRamData() { return externalWorkRam_.data(); }
    size_t getExternalWorkRamSize() const { return externalWorkRam_.size(); }
    uint8_t *getInternalWorkRamData() { return internalWorkRam_.data(); }
    size_t getInternalWorkRamSize() const { return internalWorkRam_.size(); }
    uint8_t *getRtcData();
    size_t getRtcSize() const;
    std::shared_ptr<std::vector<uint8_t>> getRtcStorage() const;
    std::vector<int16_t> takeAudioSamples();

    uint8_t read8(uint32_t address) const override;
    uint16_t read16(uint32_t address) const override;
    uint32_t read32(uint32_t address) const override;
    void write8(uint32_t address, uint8_t value) override;
    void write16(uint32_t address, uint16_t value) override;
    void write32(uint32_t address, uint32_t value) override;
    using MemoryWriteObserver =
        std::function<void(uint32_t address, uint32_t value, uint8_t width)>;
    void setMemoryWriteObserver(MemoryWriteObserver observer) {
        memoryWriteObserver_ = std::move(observer);
    }
    void registerRamReset(uint8_t flags) override;
    bool hasBios() const override { return !bios_.empty(); }
    uint64_t emulatedCycles() const { return emulatedCycles_; }
    bool hasPokemonRfuProfile() const {
        return rfuAdapterEnabled_ && (kantoRfu_ ||
            (allowUnverifiedCartridges_ && japaneseRfu_) ||
            (rom_.size() > 0xAF && rom_[0xAC] == 'B' &&
            rom_[0xAD] == 'P' && rom_[0xAE] == 'E' &&
            (rom_[0xAF] == 'J' || rom_[0xAF] == 'E')));
    }
    void setRfuAdapterEnabled(bool enabled) { rfuAdapterEnabled_ = enabled; }
    // Opt-in for unverified cartridge profiles (default off). Permission to
    // link does not enable game-specific optimizations keyed to verified
    // ROM fingerprints.
    void setAllowUnverifiedCartridges(bool enabled) {
        allowUnverifiedCartridges_ = enabled;
    }
    void beginCpuStep() override;
    uint32_t endCpuStep(uint32_t baseCycles) override;

private:
    struct LayerPixel {
        uint16_t color = 0;
        uint16_t order = 0;
        uint8_t priority = 4;
        uint8_t layer = 5;
        bool semiTransparent = false;
        bool valid = false;
    };

    struct PixelLayers {
        LayerPixel top;
        LayerPixel second;
    };

    struct WindowPixel {
        uint8_t layers = 0x3F;
        bool colorEffects = true;
    };

    enum class FlashCommandState {
        Ready,
        UnlockSecond,
        Command,
        EraseUnlockFirst,
        EraseUnlockSecond,
        EraseCommand,
        ProgramData,
        BankData,
    };

    enum class SaveType {
        None,
        Sram,
        Flash64,
        Flash128,
        Eeprom,
    };

    using LayerBuffer = std::array<PixelLayers, SCREEN_WIDTH>;
    using ObjectBuffer = std::array<LayerPixel, SCREEN_WIDTH>;
    using ObjectVisibility = std::array<bool, 128>;
    using ObjectWindowBuffer = std::array<uint8_t, SCREEN_WIDTH>;
    using WindowBuffer = std::array<WindowPixel, SCREEN_WIDTH>;

    struct RemoteMultiplayerStart {
        uint32_t sequence = 0;
        uint16_t parentWord = 0;
        uint8_t baudIndex = 0;
        uint64_t startCycle = 0;
    };

    struct RemoteMultiplayerWord {
        uint32_t sequence = 0;
        uint16_t word = 0;
    };

    struct RemoteMultiplayerDataBlock {
        uint32_t sequence = 0;
        MultiplayerDataWords words{};
        uint16_t checksum = 0;
    };

    static uint32_t videoRamOffset(uint32_t address);
    uint16_t readOamForRendering(uint32_t address) const;
    // Renderer reads VRAM/palette directly instead of via the CPU bus
    // path, which re-ran bookkeeping and decoding per pixel. Results are
    // identical: same 0x18000 mirror fold, halfword alignment, and 1 KiB
    // palette mask as read8/read16. CPU and DMA still use the bus.
    // Inlined: these run per pixel in the text-background loop.
    uint8_t readVideoRamForRendering(uint32_t offset) const {
        uint32_t folded = offset & 0x1FFFF;
        if (folded >= 0x18000)
            folded = 0x10000 + (folded - 0x18000);
        return videoRam_[folded];
    }
    uint16_t readVideoRam16ForRendering(uint32_t offset) const {
        uint32_t folded = (offset & ~1u) & 0x1FFFF;
        if (folded >= 0x18000)
            folded = 0x10000 + (folded - 0x18000);
        return static_cast<uint16_t>(videoRam_[folded] |
            (static_cast<uint16_t>(videoRam_[folded + 1]) << 8));
    }
    uint16_t readPaletteForRendering(uint32_t offset) const {
        const uint32_t masked = offset & 0x3FE;
        return static_cast<uint16_t>(paletteRam_[masked] |
            (static_cast<uint16_t>(paletteRam_[masked + 1]) << 8));
    }
    static SaveType detectSaveType(const std::vector<uint8_t> &rom);
    static bool hasRtcMarker(const std::vector<uint8_t> &rom);
    static bool isEepromAddress(uint32_t address);
    uint8_t read8Impl(uint32_t address) const;
    const uint8_t *directReadData(uint32_t address, unsigned width) const;
    uint16_t read16Impl(uint32_t address) const;
    void write8Impl(uint32_t address, uint8_t value);
    void write16Impl(uint32_t address, uint16_t value);
    uint16_t loadIo16(uint32_t address) const;
    void storeIo16(uint32_t address, uint16_t value);
    bool inMultiplayerMode() const;
    bool multiplayerReady() const;
    bool multiplayerChild() const;
    void writeSerialControl(uint32_t address, uint16_t value);
    uint32_t clockRfuAdapter(uint32_t guestWord);
    void finishRfuEvent(bool simultaneous);
    void tickNormalSerial(uint32_t cycles);
    void answerEmeraldRfuRequest(
        const GbaRfuRequestDecoder::Request &request);
    void servicePendingEmeraldRfuTransmit();
    void logRfuDiagnostic(const std::string &message, bool essential = false);
    void logRfuDisconnectDiagnostic(uint8_t command);
    void rememberRfuGuestContext(const char *event, uint8_t command = 0);
    void flushRfuGuestContexts(const char *reason);
    void logRfuGuestContext(const char *event, uint8_t command,
                            bool essential);
    void logRfuDataDiagnostic(const char *boundary, uint32_t sequence,
                              uint8_t payloadBytes,
                              const std::vector<uint32_t> &words,
                              bool senderParent);
    void logRfuFrameDiagnostic();
    bool rfuParentPollReady() const;
    bool dispatchRfuAsync(uint32_t sequence, uint8_t payloadBytes,
                           const std::vector<uint32_t> &words, bool clockChange);
    void abortMultiplayerTransfer();
    void beginRemoteMultiplayerTransfer();
    void beginRemoteBufferedChildTransfer();
    void activateRemoteBufferedProtocol();
    void resetRemoteBufferedProtocol();
    bool servicePendingRemoteDataBlock();
    uint16_t prepareRemoteBufferedTransferWord();
    void finishRemoteBufferedTransferWord();
    void applyPendingRemoteWord();
    void completeMultiplayerTransfer();
    void tickMultiplayer(uint32_t cycles);
    Arm7Tdmi::StepResult stepCpu();
    void initializeScanlineOam();
    void notifyRemoteReadiness(bool ready);
    void markRemoteLinkActivity();
    bool shouldPaceRemoteFrame();
    void recordCpuBusAccess(uint32_t address, unsigned width) const;
    uint32_t gamePakAccessCycles(unsigned region, bool sequential) const;
    uint8_t readFlash(uint32_t address) const;
    void writeFlash(uint32_t address, uint8_t value);
    uint16_t readEeprom() const;
    void writeEeprom(uint16_t value);
    void finishEepromDma(uint32_t transferCount);
    static void offerPixel(LayerBuffer &pixels, size_t index, uint16_t color,
                           unsigned priority, unsigned layer,
                           unsigned order = 0);
    static void offerObjectPixel(LayerPixel &pixel, uint16_t color,
                                 unsigned priority,
                                 unsigned object, bool semiTransparent);
    void tick(uint32_t cycles);
    uint32_t haltFastForwardCycles() const;
    // Event-driven scheduler prototype (docs/gba-event-driven-scheduler.zh-TW.md):
    // tick() itself is unchanged; the scheduler only decides when to call it.
    // Instructions accumulate into pendingTickCycles_ and tick() runs in one
    // bulk advance when the nearest deadline slot expires or before a bus
    // access that can observe subsystem state. The accumulated span never
    // crosses a deadline, so no event fires inside it and the bulk advance
    // is chunk-invariant per subsystem (same argument as halt fast-forward).
    // One slot per event source: display boundary, timer 0-3 overflow,
    // multiplayer completion, normal serial completion, audio
    // frame-sequencer edge.
    static constexpr size_t SCHED_SLOT_COUNT = 8;
    static constexpr uint32_t SCHED_NO_DEADLINE = 0xFFFFFFFFu;
    void setDeadlineSlot(size_t slot, uint32_t distance) const;
    void recomputeDeadlines(uint32_t elapsedPending) const;
    void flushPendingTick() const;
    void maybeFlushBeforeBusAccess(uint32_t address, bool isWrite) const;
    void schedulerFrameBoundaryCheck() const;
    void tickTimers(uint32_t cycles);
    void incrementTimer(unsigned timer, uint32_t ticks);
    void updateDisplayStatus();
    void flushCurrentScanline();
    void renderScanline(unsigned y, unsigned firstPixel, unsigned endPixel);
    void renderTextBackground(unsigned background, unsigned y,
                              LayerBuffer &pixels,
                             const WindowBuffer &windows,
                             unsigned firstPixel, unsigned endPixel) const;
    void renderAffineBackground(unsigned background, unsigned y,
                                LayerBuffer &pixels,
                                const WindowBuffer &windows,
                                unsigned firstPixel, unsigned endPixel) const;
    void renderBitmapBackground(unsigned mode, unsigned y, uint16_t display,
                                LayerBuffer &pixels,
                                const WindowBuffer &windows,
                                unsigned firstPixel, unsigned endPixel) const;
    ObjectVisibility selectObjectsForScanline(unsigned y,
                                               uint16_t display) const;
    void renderObjectWindow(unsigned y, bool oneDimensional, bool bitmapMode,
                            const ObjectVisibility &objectVisibility,
                            ObjectWindowBuffer &objectWindow,
                            unsigned firstPixel, unsigned endPixel) const;
    void renderObjects(unsigned y, bool oneDimensional, bool bitmapMode,
                       const ObjectVisibility &objectVisibility,
                       ObjectBuffer &objects,
                       unsigned firstPixel, unsigned endPixel) const;
    void triggerDma(unsigned channel, unsigned timing);
    void requestSoundDma(unsigned fifo);

    std::vector<uint8_t> rom_;
    std::vector<uint8_t> bios_;
    SaveType saveType_ = SaveType::None;
    std::shared_ptr<std::vector<uint8_t>> saveData_;
    GbaCartridgeRtc rtc_;
    FlashCommandState flashCommandState_ = FlashCommandState::Ready;
    uint8_t flashBank_ = 0;
    bool flashIdMode_ = false;
    std::vector<uint8_t> eepromInputBits_;
    uint16_t eepromAddress_ = 0;
    mutable unsigned eepromReadCursor_ = 0;
    mutable bool eepromReadActive_ = false;
    bool eepromDmaWriteActive_ = false;
    std::array<uint8_t, EXTERNAL_WORK_RAM_SIZE> externalWorkRam_{};
    std::array<uint8_t, INTERNAL_WORK_RAM_SIZE> internalWorkRam_{};
    std::array<uint8_t, 0x400> io_{};
    MemoryWriteObserver memoryWriteObserver_;
    GbaSystem *linkPeer_ = nullptr;
    bool linkChild_ = false;
    bool remoteLinkEnabled_ = false;
    bool remoteLinkChild_ = false;
    bool remoteLinkConnected_ = false;
    bool remotePeerReady_ = false;
    bool remotePeerWordReady_ = false;
    bool remoteReplySent_ = false;
    std::deque<RemoteMultiplayerStart> remotePendingStarts_;
    std::deque<RemoteMultiplayerWord> remotePendingWords_;
    uint32_t remoteTransferSequence_ = 0;
    uint32_t remoteRawTransferSequence_ = 0;
    uint32_t remoteActiveSequence_ = 0;
    MultiplayerStartSender sendRemoteStart_;
    MultiplayerWordSender sendRemoteWord_;
    MultiplayerReadinessSender sendRemoteReady_;
    MultiplayerFrameSender sendRemoteFrame_;
    RemoteMultiplayerEventPump remoteEventPump_;
    std::function<bool()> remoteBufferedChildHandshakeReady_;
    MultiplayerWordPredictor predictRemoteWord_;
    MultiplayerDataBlockSender sendRemoteDataBlock_;
    std::unordered_map<uint32_t, uint16_t> remotePredictedWords_;
    std::string remoteWordRejection_;
    std::deque<RemoteMultiplayerDataBlock> remotePendingDataBlocks_;
    std::optional<RemoteMultiplayerDataBlock> remotePendingLocalDataBlock_;
    RemoteMultiplayerDataBlock remoteActiveDataBlock_{};
    MultiplayerDataWords remoteOutgoingDataWords_{};
    uint32_t remoteNextDataBlockSequence_ = 1;
    uint32_t remoteExpectedDataBlockSequence_ = 1;
    uint16_t remotePreviousDataChecksum_ = 0;
    uint64_t remoteNextChildPulseCycle_ = 0;
    uint8_t remoteStreamWordIndex_ = 0;
    uint8_t remoteChildPulseIndex_ = 0;
    uint8_t remoteBufferedBaudIndex_ = 3;
    bool emeraldProbeProgress_ = false;
    uint64_t remoteProbeStartCycle_ = 0;
    bool remoteBufferedProtocolRequested_ = false;
    bool remoteBufferedProtocolActive_ = false;
    bool remoteBufferedSwitchAfterTransfer_ = false;
    uint32_t remoteBufferedHandshakeStartsPending_ = 0;
    bool remoteActiveDataBlockValid_ = false;
    bool remoteBufferedWordPending_ = false;
    bool remoteChildAwaitingSend_ = false;
    bool remoteBufferedChecksumValid_ = false;
    bool multiplayerBusy_ = false;
    bool multiplayerError_ = false;
    uint32_t multiplayerCycles_ = 0;
    uint32_t remoteFrameCycles_ = 0;
    uint64_t remoteFrameCount_ = 0;
    uint64_t remoteReadyDrainUntil_ = 0;
    uint64_t remoteLocalReadyCycle_ = 0;
    uint64_t remotePeerCycleOffset_ = 0;
    uint64_t remotePeerFrameCount_ = 0;
    uint64_t remoteLocalReadyFrame_ = 0;
    uint64_t remotePeerReadyFrame_ = 0;
    uint64_t remoteHotLocalBase_ = 0;
    uint64_t remoteHotPeerBase_ = 0;
    uint64_t remoteLastActivityFrame_ = 0;
    bool remotePeerFrameKnown_ = false;
    bool remoteLocalReady_ = false;
    bool remoteLinkHot_ = false;
    bool remotePredictionUsed_ = false;
    uint64_t emulatedCycles_ = 0;
    bool normalSerialBusy_ = false;
    uint32_t normalSerialCycles_ = 0;
    GbaRfuLogin rfuLogin_;
    GbaRfuCommandSession rfuCommandSession_;
    std::optional<uint32_t> rfuPendingConsumedSequence_;
    std::function<void(const std::string &)> rfuDiagnosticLogger_;
    bool rfuDetailedDiagnostics_ = false;
    bool kantoRfu_ = false;
    bool japaneseRfu_ = false;
    bool allowUnverifiedCartridges_ = false;
    bool rfuAdapterEnabled_ = true;
    std::function<void()> rfuNetworkPump_;
    uint32_t rfuTransferCount_ = 0;
    uint32_t rfuDiagnosticCount_ = 0;
    std::deque<std::string> rfuRecentDiagnostics_;
    std::deque<std::string> rfuRecentGuestContexts_;
    bool rfuLoginActive_ = false;
    bool rfuCommandSessionActive_ = false;
    enum class RfuPhase : uint8_t {
        Guest, Handoff, Ready, DataBody, DataAck, DisconnectBody, DisconnectAck
    };
    struct RfuAdapter {
        RfuPhase phase = RfuPhase::Guest;
        uint32_t body = 0; // Immutable from header through ACK.

        bool ownsClock() const { return phase != RfuPhase::Guest && phase != RfuPhase::Handoff; }
        bool ready() const { return phase == RfuPhase::Ready; }
        bool inFlight() const { return ownsClock() && !ready(); }
        uint8_t command() const {
            if (!inFlight()) return 0;
            return phase == RfuPhase::DisconnectBody || phase == RfuPhase::DisconnectAck
                ? 0x29 : 0x28;
        }
    } rfuAdapter_;
    std::array<uint32_t, 6> rfuBroadcastData_{};
    bool rfuSearchingChildren_ = false;
    bool rfuSearchingParents_ = false;
    bool rfuSiLineHigh_ = false;
    uint16_t rfuLocalId_ = 0;
    uint16_t rfuPeerId_ = 0;
    uint16_t rfuConnectedId_ = 0;
    uint8_t rfuConnectedSlot_ = 0;
    uint32_t rfuNextAdvertisementSequence_ = 1;
    uint32_t rfuExpectedAdvertisementSequence_ = 1;
    uint32_t rfuNextConnectionSequence_ = 1;
    uint32_t rfuExpectedIncomingConnectionSequence_ = 1;
    uint32_t rfuPendingConnectionSequence_ = 0;
    uint32_t rfuNextDataSequence_ = 1;
    RfuAdvertisement rfuPeerAdvertisement_{};
    RfuAdvertisementSender sendRfuAdvertisement_;
    RfuConnectionSender sendRfuConnection_;
    RfuDataSender sendRfuData_;
    RfuDataAcceptedSender sendRfuDataAccepted_;
    RfuDisconnectSender sendRfuDisconnect_;
    GbaRfuDataChannel rfuDataChannel_;
    void finishOrderedRfuDisconnect();
    struct OrderedDisconnect {
        size_t deferred;
        unsigned idleFrames = 0;
    };
    std::optional<OrderedDisconnect> rfuClosing_;
    struct RemoteRfuData {
        uint32_t sequence = 0;
        uint8_t payloadBytes = 0;
        std::vector<uint32_t> frameWords;
    };
    // Retained TX bytes back the parent's one-byte ghost send prefix.
    std::optional<RemoteRfuData> rfuRetainedTxData_;
    // One immutable write awaiting transport admission; it cannot be
    // overwritten by a later guest send.
    std::optional<RemoteRfuData> rfuPendingTxData_;
    bool rfuPendingTxClockChange_ = false;
    bool rfuParentAttemptPending_ = false;
    bool rfuParentReplyReady_ = false;
    uint32_t rfuPendingRadioEvents_ = 0;
    bool rfuPeerAdvertisementKnown_ = false;
    class RfuLink {
        // Crossed requests can establish a parent while our request is outstanding.
        enum class State : uint8_t { Idle, Connecting, ParentConnecting, Parent, Child, PeerLost };
        State state = State::Idle;

    public:
        bool parent() const { return state == State::Parent || state == State::ParentConnecting; }
        bool connected() const { return parent() || state == State::Child; }
        bool connecting() const { return state == State::Connecting || state == State::ParentConnecting; }
        bool active() const { return connected() || connecting(); }
        bool owesDisconnect() const { return state == State::PeerLost; }

        void beginRequest() { state = State::Connecting; }
        void losePeer(bool adapterReady) {
            const bool notify = state == State::Child || (parent() && adapterReady);
            state = notify ? State::PeerLost : State::Idle;
        }
        void acceptIncoming() { state = connecting() ? State::ParentConnecting : State::Parent; }
        void finishRequest(bool accepted) {
            if (accepted) state = State::Child;
            else state = parent() ? State::Parent : State::Idle;
        }
        bool clearDisconnect() {
            if (!owesDisconnect()) return false;
            state = State::Idle;
            return true;
        }
    } rfuLink_;
    bool remoteRfuEnabled_ = false;
    uint64_t rfuGuestFrameCount_ = 0;
    uint32_t linkedFrameCarry_ = 0;
    std::array<uint16_t, 2> multiplayerWords_{};
    std::array<uint8_t, 1024> paletteRam_{};
    std::array<uint8_t, 96 * 1024> videoRam_{};
    std::array<uint8_t, 1024> oam_{};
    std::array<uint8_t, 1024> renderedOam_{};
    std::array<uint32_t, 4> dmaSource_{};
    std::array<uint32_t, 4> dmaDestination_{};
    std::array<bool, 4> dmaInitialized_{};
    bool dmaActive_ = false;
    std::array<uint16_t, 4> timerReload_{};
    std::array<uint16_t, 4> timerCounter_{};
    std::array<uint32_t, 4> timerPrescalerCycles_{};
    mutable bool cpuStepActive_ = false;
    mutable bool cpuStepFirstBusAccess_ = true;
    mutable uint32_t cpuStepWaitCycles_ = 0;
    mutable bool lastGamePakAccessValid_ = false;
    mutable uint32_t lastGamePakAccessAddress_ = 0;
    mutable unsigned lastGamePakAccessWidth_ = 0;
    mutable unsigned lastGamePakAccessRegion_ = 0;
    mutable GbaAudio audio_;
    std::array<uint16_t, PIXEL_COUNT> frameBuffer_{};
    std::array<uint16_t, PIXEL_COUNT> completedFrameBuffer_{};
    Arm7Tdmi cpu_;
    uint16_t pressedButtons_ = 0;
    uint16_t remoteInputLatch_ = 0;
    bool remoteFrameStalled_ = false;
    uint32_t frameCycle_ = 0;
    mutable uint32_t pendingTickCycles_ = 0;
    mutable uint32_t cyclesUntilEvent_ = 0;
    mutable std::array<uint32_t, SCHED_SLOT_COUNT> deadlineSlots_{};
    mutable uint32_t cachedDeadline_ = SCHED_NO_DEADLINE;
    mutable int cachedDeadlineSlot_ = -1;
    mutable bool deadlineCacheValid_ = false;
    mutable bool schedulerDirty_ = true;
    mutable bool flushingTick_ = false;
    bool renderedOamInitialized_ = false;
    uint16_t renderedScanline_ = 0xFFFF;
    unsigned renderedPixel_ = 0;
};

} // namespace LOTUSGBA

#endif // LOTUSGBA_GBA_SYSTEM_HPP
