#ifndef LOTUSGB_CGB_MEMORY_HPP
#define LOTUSGB_CGB_MEMORY_HPP

#include <array>
#include <cstdint>
#include <functional>

#include "address_bus.hpp"
#include "video_ram.hpp"

namespace LOTUSGB {

// Unlocked CGB-mode memory components. Constructors provide deterministic
// zero-filled test state, not a hardware power-on/boot-ROM profile. System
// model gating is owned by composition; CPU VRAM windows are owned by the PPU.
class CgbWorkRam final : public IAddressRegion {
    friend class StateCodec;
public:
    void setDmgCompatibility(bool value);
    uint8_t read(uint16_t address) override;
    void write(uint16_t address, uint8_t value) override;
    uint8_t *fixedBankData() { return banks[0].data(); }
    // Bank currently visible in the 0xD000 window (SVBK, with raw 0 and
    // DMG-compatibility mode both selecting bank 1).
    uint8_t *bankedBankData() { return banks[effectiveBank()].data(); }
    // Host wiring, not guest state: invoked when the bank visible at
    // 0xD000 changes so the frontend memory map can be republished.
    void setBankedBankChangedCallback(std::function<void()> callback) {
        bankedBankChangedCallback = std::move(callback);
    }

private:
    uint8_t effectiveBank() const {
        return dmgCompatibility || bankSelect == 0 ? 1 : bankSelect;
    }
    void notifyBankedBankChanged(uint8_t previousBank);

    std::array<std::array<uint8_t, 0x1000>, 8> banks{};
    std::function<void()> bankedBankChangedCallback;
    bool dmgCompatibility = false;
    uint8_t bankSelect = 0; // Raw SVBK=0, effective bank=1.
};

class CgbVideoRam final : public IVideoRam {
    friend class StateCodec;
public:
    void setDmgCompatibility(bool value) { dmgCompatibility = value; }
    uint8_t read(uint16_t address) override;
    void write(uint16_t address, uint8_t value) override;
    // PPU fetches select a bank independently of the CPU's VBK. This
    // view does not change VBK or apply CPU mode-3 access restrictions.
    uint8_t readBank(uint8_t bank, uint16_t address) const override;

private:
    std::array<std::array<uint8_t, 0x2000>, 2> banks{};
    bool dmgCompatibility = false;
    uint8_t bankSelect = 0;
};

}

#endif
