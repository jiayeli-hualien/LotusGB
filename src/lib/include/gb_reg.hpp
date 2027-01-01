/*
A simple C++ class to provide registers set and get
*/
#ifndef LOTUSGB_REG_H
#define LOTUSGB_REG_H
#include <cstdint>

namespace LOTUSGB {

#define REG_GET_BIT_N(x, n) (((uint32_t)(x)>>((uint32_t)(n)))&1U)
#define REG_U32_L_SHIFT(x, n) (((uint32_t)(x))<<((uint32_t)(n)))

struct GB_Flag {
  bool Z = false; // result is zero
  bool N = false;
  bool H = false; // half carry
  bool C = false; // carry
};

class Reg {
    // Byte registers are the canonical storage, including for snapshots.
    // Pair access follows the CPU's high/low order on every host.
    struct Pair {
        uint8_t high = 0;
        uint8_t low = 0;

        uint16_t read() const {
            return static_cast<uint16_t>((high << 8) | low);
        }

        void write(uint16_t value) {
            high = static_cast<uint8_t>(value >> 8);
            low = static_cast<uint8_t>(value);
        }
    };

    Pair af, bc, de, hl;
    uint16_t sp = 0;
    uint16_t pc = 0;

public:
    uint8_t &getRefA() { return af.high; }
    uint8_t &getRefF() { return af.low; }
    uint8_t &getRefB() { return bc.high; }
    uint8_t &getRefC() { return bc.low; }
    uint8_t &getRefD() { return de.high; }
    uint8_t &getRefE() { return de.low; }
    uint8_t &getRefH() { return hl.high; }
    uint8_t &getRefL() { return hl.low; }

    uint16_t getAF() const { return af.read(); }
    uint16_t getBC() const { return bc.read(); }
    uint16_t getDE() const { return de.read(); }
    uint16_t getHL() const { return hl.read(); }

    void setAF(uint16_t value) { af.write(value); }
    void setBC(uint16_t value) { bc.write(value); }
    void setDE(uint16_t value) { de.write(value); }
    void setHL(uint16_t value) { hl.write(value); }

    inline uint16_t& getRefPC() { return pc; };
    inline uint16_t& getRefSP() { return sp; };
    inline GB_Flag getFlag() {
        GB_Flag ret;
        getFlag(ret);
        return ret;
    }
    inline void getFlag(GB_Flag &flag) {
        const uint8_t &f = getRefF();
        flag.Z = (REG_GET_BIT_N(f, 7U));
        flag.N = (REG_GET_BIT_N(f, 6U));
        flag.H = (REG_GET_BIT_N(f, 5U));
        flag.C = (REG_GET_BIT_N(f, 4U));
    };
    inline void setFlag(GB_Flag &flag) {
        uint8_t &f = getRefF();
        f = (uint8_t)(
            REG_U32_L_SHIFT(flag.Z, 7U)|
            REG_U32_L_SHIFT(flag.N, 6U)|
            REG_U32_L_SHIFT(flag.H, 5U)|
            REG_U32_L_SHIFT(flag.C, 4U));
    };
};

}

#endif // LOTUSGB_GBREG_C_H
