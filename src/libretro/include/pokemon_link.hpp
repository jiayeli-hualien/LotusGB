#pragma once

#include "game_boy_system.hpp"
#include "serial_byte.hpp"
#include <string_view>
#include <vector>

namespace LOTUSGB::PokemonLink {

// The role handshake is shared by more titles than the party predictors.
struct Profile {
    bool roleHandshake = false;
    int partyGeneration = 0;
    bool mobileInit = false;
};

inline Profile identify(const std::vector<uint8_t> &rom) {
    if (rom.size() < 0x150)
        return {};
    const std::string_view title(reinterpret_cast<const char *>(rom.data() + 0x134), 15);
    const auto starts = [title](std::string_view prefix) {
        return title.substr(0, prefix.size()) == prefix;
    };
    if (starts("PM_CRYSTAL"))
        return {true, 2, title.substr(11) == "BXTJ" && rom[0x14C] == 0};
    if (title == "POKEMON_GLDAAUE" || title == "POKEMON_SLVAAXE")
        return {true, 2, false};
    if (starts("POKEMON RED") || starts("POKEMON BLUE") || starts("POKEMON YELLOW"))
        return {true, 1, false};
    if (starts("POKEMON GREEN") || title == "POKEMON_GLDAAUJ" || title == "POKEMON_SLVAAXJ")
        return {true, 0, false};
    return {};
}

// A simultaneous 01 handshake would otherwise make both guests external.
// Only the host sees a substituted byte. Never consult live SC or SB here.
inline uint8_t incomingByte(Profile profile, bool host, Serial::Byte local, Serial::Byte peer) {
    if (profile.roleHandshake && host && local.kind == Serial::Kind::Request &&
        peer.kind == Serial::Kind::Request && local.value == 1 && peer.value == 1)
        return 2;
    return peer.value;
}

// Japanese Crystal rev 0, Mobile Adapter driver in bank 0x44. Its timer
// loads SB and advances the source pointer BEFORE arming fast SC. The serial
// ISR decrements remaining AFTER completion. Recognize each byte independently
// so a cancelled command cannot capture the next cable transfer.
inline bool isMobileInitializationByte(GameBoySystem &system, const std::vector<uint8_t> &rom) {
    constexpr size_t commandOffset = 0x44 * 0x4000 + 0x2000;
    if (system.getHardwareModel() != LOTUSGB::HardwareModel::CgbE ||
        system.isDmgCompatibilityMode() || (system.getSerialControl() & 0x83) != 0x83 ||
        rom.size() < commandOffset + 19)
        return false;

    const auto *driver = system.getFixedWorkRamData() + 0x800;
    const auto word = [driver](size_t offset) {
        return driver[offset] | (driver[offset + 1] << 8);
    };
    // Require the enabled driver, transmit state and an outstanding byte.
    if (!driver[0x6A] || driver[0] != 1 || !(driver[0x22] & 2))
        return false;

    const int source = word(0x1C);
    const int length = word(0x1A);
    const bool wake = driver[7] == 1 && source == 0x6000 && length == 1;
    const bool initialize = driver[7] == 5 && source == 0x6001 && length == 18;
    if (!wake && !initialize)
        return false;
    const int remaining = word(1);
    const int current = word(3) - 1;
    if (remaining <= 0 || remaining > length || current != source + length - remaining)
        return false;
    // SB holds the complete outgoing value only at the first sampling edge.
    return system.getSerialBitsTransferred() != 0 ||
           system.getSerialData() == rom[commandOffset + static_cast<size_t>(current - 0x6000)];
}

} // namespace LOTUSGB::PokemonLink
