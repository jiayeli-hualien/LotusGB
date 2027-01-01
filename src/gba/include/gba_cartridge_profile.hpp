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
enum class Validation { Unverified, Verified };

inline constexpr std::string_view RUBY_SAPPHIRE_WIRELESS_ERROR =
    "Ruby/Sapphire do not support the Wireless Adapter. Use Link Cable.";

struct CartridgeProfile {
    uint64_t id;
    const char *name;
    Language language;
    Family family;
    Wireless wireless;
    Rtc rtc;
    Validation validation;
    std::string_view wirelessError{};

    constexpr bool supports(LinkDevice device) const {
        return device == LinkDevice::LinkCable ||
            (device == LinkDevice::WirelessAdapter && wireless == Wireless::Yes);
    }
};

inline constexpr CartridgeProfile CARTRIDGE_PROFILES[] = {
    {RUBY_US_REV0, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes, Validation::Verified,
     RUBY_SAPPHIRE_WIRELESS_ERROR},
    {RUBY_EN_REV1, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes, Validation::Verified,
     RUBY_SAPPHIRE_WIRELESS_ERROR},
    {RUBY_EN_REV2, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes, Validation::Verified,
     RUBY_SAPPHIRE_WIRELESS_ERROR},
    {SAPPHIRE_US_REV0, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes, Validation::Verified,
     RUBY_SAPPHIRE_WIRELESS_ERROR},
    {SAPPHIRE_EN_REV1, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes, Validation::Verified,
     RUBY_SAPPHIRE_WIRELESS_ERROR},
    {SAPPHIRE_EN_REV2, "English Ruby/Sapphire",
     Language::English, Family::Hoenn, Wireless::No, Rtc::Yes, Validation::Verified,
     RUBY_SAPPHIRE_WIRELESS_ERROR},
    {POKEMON_EMERALD_US_ROM_FINGERPRINT, "English Emerald",
     Language::English, Family::Hoenn, Wireless::Yes, Rtc::Yes, Validation::Verified},
    {FIRERED_US_REV0, "English FireRed/LeafGreen",
     Language::English, Family::Kanto, Wireless::Yes, Rtc::No, Validation::Verified},
    {LEAFGREEN_US_REV0, "English FireRed/LeafGreen",
     Language::English, Family::Kanto, Wireless::Yes, Rtc::No, Validation::Verified},
    {FIRERED_US_REV1, "English FireRed/LeafGreen",
     Language::English, Family::Kanto, Wireless::Yes, Rtc::No, Validation::Verified},
    {LEAFGREEN_US_REV1, "English FireRed/LeafGreen",
     Language::English, Family::Kanto, Wireless::Yes, Rtc::No, Validation::Verified},
    {RUBY_JP, "Japanese Ruby (AXVJ)",
     Language::Japanese, Family::Hoenn, Wireless::No, Rtc::Yes, Validation::Unverified,
     RUBY_SAPPHIRE_WIRELESS_ERROR},
    {SAPPHIRE_JP, "Japanese Sapphire (AXPJ)",
     Language::Japanese, Family::Hoenn, Wireless::No, Rtc::Yes, Validation::Unverified,
     RUBY_SAPPHIRE_WIRELESS_ERROR},
    {EMERALD_JP, "Japanese Emerald (BPEJ)",
     Language::Japanese, Family::Hoenn, Wireless::Yes, Rtc::Yes, Validation::Unverified},
    {FIRERED_JP, "Japanese FireRed (BPRJ)",
     Language::Japanese, Family::Kanto, Wireless::Yes, Rtc::No, Validation::Unverified},
    {LEAFGREEN_JP, "Japanese LeafGreen (BPGJ)",
     Language::Japanese, Family::Kanto, Wireless::Yes, Rtc::No, Validation::Unverified},
};

constexpr std::optional<CartridgeProfile> findProfile(uint64_t id) {
    for (const auto& profile : CARTRIDGE_PROFILES)
        if (profile.id == id) return profile;
    return std::nullopt;
}

// Keep the wire identity even when no local profile recognizes it.
struct Cartridge {
    uint64_t id;
    std::optional<CartridgeProfile> profile;

    constexpr explicit Cartridge(uint64_t identity) : id(identity), profile(findProfile(id)) {}

    constexpr bool unverified() const {
        return profile && profile->validation == Validation::Unverified;
    }
};

enum class Pairing { Allowed, LanguageMismatch, CableRequired, UnknownPair };

constexpr Pairing pairing(LinkDevice device, const Cartridge &local, const Cartridge &peer) {
    const auto &a = local.profile;
    const auto &b = peer.profile;
    if (a && b && a->language != b->language)
        return Pairing::LanguageMismatch;
    if ((a && !a->supports(device)) || (b && !b->supports(device)))
        return Pairing::CableRequired;
    // Identical unknown IDs pass the wire check only. Local admission needs a profile.
    if (local.id != peer.id && (!a || !b))
        return Pairing::UnknownPair;
    return Pairing::Allowed;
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
