#pragma once

#include <cstdint>

namespace LOTUSGB::Serial {

// Normal external clock pacing, measured from the last SC arm in guest T-cycles.
constexpr bool externalByteDue(uint64_t armed, uint64_t now) {
    return now >= armed && now - armed >= 4096;
}

enum class Kind { Request, Reply, Block };
struct Byte {
    Kind kind;
    uint8_t value;
    uint16_t offer = 0;
};

} // namespace LOTUSGB::Serial
