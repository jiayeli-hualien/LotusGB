#pragma once

#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>
#include <vector>

namespace LOTUSGBA::PokemonLink {

// Whole-ROM fingerprints used as wire identities.
constexpr uint64_t RUBY_US_REV0 = 0xcff61b38c824bd22ull;
constexpr uint64_t RUBY_EN_REV1 = 0x6253154425543409ull;
constexpr uint64_t RUBY_EN_REV2 = 0x519b296bb6175813ull;
constexpr uint64_t SAPPHIRE_US_REV0 = 0xfc62ecce9a06f5d8ull;
constexpr uint64_t SAPPHIRE_EN_REV1 = 0x9a9b1d57395d72d0ull;
constexpr uint64_t SAPPHIRE_EN_REV2 = 0xadcf097637292a76ull;
constexpr uint64_t POKEMON_EMERALD_US_ROM_FINGERPRINT = 0xf2380811e03f0662ull;
constexpr uint64_t FIRERED_US_REV0 = 0x7bdb97b2a82343d0ull;
constexpr uint64_t LEAFGREEN_US_REV0 = 0x952bcbce7525b2e7ull;

// Validated header matches map to these stable wire identities.
// English revision 1 retains the original fingerprint values.
constexpr uint64_t FIRERED_US_REV1 = 0x246db3b71f7cd2b5ull;
constexpr uint64_t LEAFGREEN_US_REV1 = 0xfe856e8bdb61becaull;
constexpr uint64_t RUBY_JP = 0x4a50525542590001ull;
constexpr uint64_t SAPPHIRE_JP = 0x4a50534150500002ull;
constexpr uint64_t EMERALD_JP = 0x4a50454d45000003ull;
constexpr uint64_t FIRERED_JP = 0x4a50465245000004ull;
constexpr uint64_t LEAFGREEN_JP = 0x4a504c4700000005ull;

enum class LinkDevice : uint8_t { WirelessAdapter, LinkCable };
enum class Language { English, Japanese };
enum class Family { Hoenn, Kanto };
enum class Wireless { No, Yes };
enum class Rtc { No, Yes };

struct CartridgeProfile {
    uint64_t id;
    const char *name;
    Language language;
    Family family;
    Wireless wireless;
    Rtc rtc;

    constexpr bool supports(LinkDevice device) const {
        return device == LinkDevice::LinkCable ||
            (device == LinkDevice::WirelessAdapter && wireless == Wireless::Yes);
    }
};

inline constexpr CartridgeProfile CARTRIDGE_PROFILES[] = {
    {RUBY_US_REV0, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes},
    {RUBY_EN_REV1, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes},
    {RUBY_EN_REV2, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes},
    {SAPPHIRE_US_REV0, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes},
    {SAPPHIRE_EN_REV1, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes},
    {SAPPHIRE_EN_REV2, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes},
    {POKEMON_EMERALD_US_ROM_FINGERPRINT, "English Emerald",
     Language::English, Family::Hoenn, Wireless::Yes, Rtc::Yes},
    {FIRERED_US_REV0, "English FireRed/LeafGreen",
     Language::English, Family::Kanto, Wireless::Yes, Rtc::No},
    {LEAFGREEN_US_REV0, "English FireRed/LeafGreen",
     Language::English, Family::Kanto, Wireless::Yes, Rtc::No},
    {FIRERED_US_REV1, "English FireRed/LeafGreen",
     Language::English, Family::Kanto, Wireless::Yes, Rtc::No},
    {LEAFGREEN_US_REV1, "English FireRed/LeafGreen",
     Language::English, Family::Kanto, Wireless::Yes, Rtc::No},
    {RUBY_JP, "Japanese Ruby (AXVJ)",
     Language::Japanese, Family::Hoenn, Wireless::No, Rtc::Yes},
    {SAPPHIRE_JP, "Japanese Sapphire (AXPJ)",
     Language::Japanese, Family::Hoenn, Wireless::No, Rtc::Yes},
    {EMERALD_JP, "Japanese Emerald (BPEJ)",
     Language::Japanese, Family::Hoenn, Wireless::Yes, Rtc::Yes},
    {FIRERED_JP, "Japanese FireRed (BPRJ)",
     Language::Japanese, Family::Kanto, Wireless::Yes, Rtc::No},
    {LEAFGREEN_JP, "Japanese LeafGreen (BPGJ)",
     Language::Japanese, Family::Kanto, Wireless::Yes, Rtc::No},
};

constexpr std::optional<CartridgeProfile> findProfile(uint64_t id) {
    for (const auto& profile : CARTRIDGE_PROFILES)
        if (profile.id == id) return profile;
    return std::nullopt;
}

// Validation status is independent of language and hardware support.
// Local Emerald RFU admission also accepts the legacy game-code path.
constexpr bool isUnverifiedCartridge(uint64_t id) {
    return id == RUBY_JP || id == SAPPHIRE_JP || id == EMERALD_JP ||
        id == FIRERED_JP || id == LEAFGREEN_JP;
}

static_assert([] {
    constexpr auto count = std::size(CARTRIDGE_PROFILES);
    for (std::size_t i = 0; i < count; ++i)
        for (std::size_t j = i + 1; j < count; ++j)
            if (CARTRIDGE_PROFILES[i].id == CARTRIDGE_PROFILES[j].id)
                return false;
    return true;
}(), "Duplicate cartridge identity");

uint64_t romFingerprint(const std::vector<uint8_t>& rom);
uint64_t cartridgeIdentity(const std::vector<uint8_t>& rom);

} // namespace LOTUSGBA::PokemonLink
