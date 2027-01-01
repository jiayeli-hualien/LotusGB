#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

inline void setTestHeader(std::vector<uint8_t>& rom, const char *code, uint8_t revision = 0) {
    std::copy_n(code, 4, rom.begin() + 0xAC);
    rom[0xBC] = revision;
    uint8_t complement = 0x19;
    for (std::size_t i = 0xA0; i <= 0xBC; ++i)
        complement = static_cast<uint8_t>(complement + rom[i]);
    rom[0xBD] = static_cast<uint8_t>(-complement);
}
