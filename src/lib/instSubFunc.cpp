#include <iostream>
#include <cstddef>
#include <cstdint>
#include "include/instSubFunc.hpp"
#include "include/instSubFuncCommon.hpp"
#include "include/instruction.hpp"
#include "include/instSubFuncMacro.hpp"
#include "include/gb_reg.hpp"
#include "include/instSubFuncInlineFunc.hpp"

namespace LOTUSGB {

static uint8_t* getRegLHS(const uint8_t &op, Reg *pReg) {
    constexpr uint8_t MASK = 0x3F;
    const int num = ((op&MASK)>>3U);
    auto ret = _getReg(num, pReg);
    if (!ret)
        std::cerr << "invalid OP code, reg not support" << (int)op << std::endl;
    return ret;
}

SUB_FUNC_IMPL_STATE_ONLY(IllegalOpcode) {
    pInstState->clockAction = CLOCK_ACTION_LOCKUP;
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(LDRR) {
    // TODO: error handling
    const uint8_t &op = pInstState->opcode;
    uint8_t *lhs = getRegLHS(op, pReg);
    uint8_t *rhs = getRegRHS(op, pReg);
    if (lhs && rhs)
        *lhs = *rhs;
}

SUB_FUNC_IMPL(LD_SP_HL) {
    pInstState->memMode = MEM_MODE_SLEEP;
    pReg->getRefSP() = pReg->getHL();
}

// Bits 4–5 select BC, DE, HL or SP. PUSH/POP use AF in place of SP.
enum class PairGroup { Common, Stack };

static uint16_t readPair(uint8_t opcode, Reg *reg, PairGroup group = PairGroup::Common) {
    switch ((opcode >> 4) & 3) {
        case 0: return reg->getBC();
        case 1: return reg->getDE();
        case 2: return reg->getHL();
        default: return group == PairGroup::Stack ? reg->getAF() : reg->getRefSP();
    }
}

static void writePair(uint8_t opcode, Reg *reg, uint16_t value,
                      PairGroup group = PairGroup::Common) {
    switch ((opcode >> 4) & 3) {
        case 0: reg->setBC(value); break;
        case 1: reg->setDE(value); break;
        case 2: reg->setHL(value); break;
        default:
            if (group == PairGroup::Stack) reg->setAF(value);
            else reg->getRefSP() = value;
    }
}

SUB_FUNC_IMPL(PUSH_LD_A16_RR) {
    pInstState->memMode = MEM_MODE_SLEEP;
    pInstState->a16Addr = readPair(pInstState->opcode, pReg, PairGroup::Stack);
    // The IDU decrements SP in PUSH's internal M-cycle, before either write.
    pInstState->iduActive = true; pInstState->iduAddress = pReg->getRefSP();
    --pReg->getRefSP();
}

SUB_FUNC_IMPL(POP_LD_R16_MEM16) {
    pInstState->memMode = MEM_MODE_FETCH;
    writePair(pInstState->opcode, pReg, pInstState->a16Addr, PairGroup::Stack);
    // The low, unused bits of F are always zero on the Game Boy CPU.
    pReg->getRefF() = pReg->getRefF() & 0xF0;
}

SUB_FUNC_IMPL(MemReadPC) {
    // notify CPU to read immediate value
    pInstState->memMode = MEM_MODE_READ;
    pInstState->memAddr = pReg->getRefPC()++;
    pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
}

SUB_FUNC_IMPL(MemReadIndirectHLDec) {
    pInstState->memMode = MEM_MODE_READ;
    pInstState->memAddr = pReg->getHL();
    pReg->setHL(static_cast<uint16_t>(pInstState->memAddr - 1));
    pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
}

SUB_FUNC_IMPL(MemReadIndirectHLInc) {
    pInstState->memMode = MEM_MODE_READ;
    pInstState->memAddr = pReg->getHL();
    pReg->setHL(static_cast<uint16_t>(pInstState->memAddr + 1));
    pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
}

SUB_FUNC_IMPL(MemReadIndirectBC_DE) {
    pInstState->memMode = MEM_MODE_READ;
    pInstState->memAddr = readPair(pInstState->opcode, pReg);
}

SUB_FUNC_IMPL_STATE_ONLY(MemReadIndirectA16) {
    pInstState->memMode = MEM_MODE_READ;
    pInstState->memAddr = pInstState->a16Addr;
}

SUB_FUNC_IMPL(ReadHighC) {
    pInstState->memMode = MEM_MODE_READ;
    pInstState->memAddr = HIGH_MEM_ADDR | pReg->getRefC();
}

SUB_FUNC_IMPL(ReadA16LSB) {
    pInstState->memMode = MEM_MODE_READ_ADDR_LSB;
    pInstState->memAddr = pReg->getRefPC()++;
    pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
}

SUB_FUNC_IMPL(ReadA16MSB) {
    pInstState->memMode = MEM_MODE_READ_ADDR_MSB;
    pInstState->memAddr = pReg->getRefPC()++;
    pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
}

SUB_FUNC_IMPL(MemWriteIndirectHL) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getHL();
    uint8_t *rhs = getRegRHS(pInstState->opcode, pReg);
    if (rhs)
        pInstState->memValue = *rhs;
}

SUB_FUNC_IMPL(MemWriteIndirectHLDec) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getHL();
    pReg->setHL(static_cast<uint16_t>(pInstState->memAddr - 1));
    pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
    pInstState->memValue = pReg->getRefA();
}

SUB_FUNC_IMPL(MemWriteIndirectHLInc) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getHL();
    pReg->setHL(static_cast<uint16_t>(pInstState->memAddr + 1));
    pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
    pInstState->memValue = pReg->getRefA();
}

SUB_FUNC_IMPL(MemWriteIndirectBC_DE) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = readPair(pInstState->opcode, pReg);
    pInstState->memValue = pReg->getRefA();
}

SUB_FUNC_IMPL(MemWriteIndirectA16) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pInstState->a16Addr;
    pInstState->memValue = pReg->getRefA();
}

SUB_FUNC_IMPL(MemWriteSPA16LSB) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pInstState->a16Addr;
    pInstState->memValue = static_cast<uint8_t>(pReg->getRefSP() & 0xFF);
}

SUB_FUNC_IMPL(MemWriteSPA16MSB) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pInstState->a16Addr + 1;
    pInstState->memValue = static_cast<uint8_t>((pReg->getRefSP() >> 8) & 0xFF);
}

SUB_FUNC_IMPL(WriteHighC) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = HIGH_MEM_ADDR | pReg->getRefC();
    pInstState->memValue = pReg->getRefA();
}

SUB_FUNC_IMPL(LD_R_MEMVAL) {
    uint8_t *lhs = getRegLHS(pInstState->opcode, pReg);
    if (lhs)
        *lhs = pInstState->memValue;
}

SUB_FUNC_IMPL(LD_A_MEMVAL) {
    pReg->getRefA() = pInstState->memValue;
}

SUB_FUNC_IMPL(LD_R16_MEM16) {
    writePair(pInstState->opcode, pReg, pInstState->a16Addr);
}

SUB_FUNC_IMPL(PUSH_A16_MSB) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getRefSP();
    // The high-byte write shares its M-cycle with the second IDU decrement.
    pInstState->iduActive = true; pInstState->iduAddress = pReg->getRefSP();
    --pReg->getRefSP();
    pInstState->memValue = static_cast<uint8_t>((pInstState->a16Addr >> 8) & 0xFF);
}

SUB_FUNC_IMPL(PUSH_A16_LSB) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getRefSP();
    pInstState->memValue = static_cast<uint8_t>(pInstState->a16Addr & 0xFF);
}

SUB_FUNC_IMPL(POP_LD_A16_LSB) {
    pInstState->memMode = MEM_MODE_READ_ADDR_LSB;
    pInstState->memAddr = pReg->getRefSP()++;
    pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
}

SUB_FUNC_IMPL(POP_LD_A16_MSB) {
    pInstState->memMode = MEM_MODE_READ_ADDR_MSB;
    pInstState->memAddr = pReg->getRefSP()++;
}

SUB_FUNC_IMPL(AddA_R) {
    uint8_t *rhs = getRegRHS(pInstState->opcode, pReg);
    if (!rhs)
        return;
    const int result = pReg->getRefA() + *rhs;
    GB_Flag flag = {};

    flag.Z = (!GET_LSB(result));
    flag.N = false;
    flag.H = (HALF_OP_HELPER(pReg->getRefA(), +, *rhs) >
             HALF_UPPER_BOUND);
    flag.C = result > BYTE_UPPER_BOUND;
    pReg->setFlag(flag);
    pReg->getRefA() = GET_LSB(result);
}

SUB_FUNC_IMPL(AddA_MEMVAL) {
    const int result = pReg->getRefA() + pInstState->memValue;
    GB_Flag flag = {};

    flag.Z = (!GET_LSB(result));
    flag.N = false;
    flag.H = (HALF_OP_HELPER(pReg->getRefA(), +, pInstState->memValue) >
             HALF_UPPER_BOUND);
    flag.C = result > BYTE_UPPER_BOUND;
    pReg->setFlag(flag);
    pReg->getRefA() = GET_LSB(result);
}

// TODO: refactor?
SUB_FUNC_IMPL(AddA_R_Carry) {
    uint8_t *rhs = getRegRHS(pInstState->opcode, pReg);
    if (!rhs)
        return;
    GB_Flag flag = {};
    pReg->getFlag(flag);

    const int vc = flag.C ? 1 : 0;
    const int result = pReg->getRefA() + *rhs + vc;
    flag.Z = (!GET_LSB(result));
    flag.N = false;
    flag.H = (HALF_OP_HELPER(pReg->getRefA(), +, *rhs) + vc >
             HALF_UPPER_BOUND);
    flag.C = result > BYTE_UPPER_BOUND;
    pReg->setFlag(flag);
    pReg->getRefA() = GET_LSB(result);
}

SUB_FUNC_IMPL(AddA_MEMVAL_Carry) {
    GB_Flag flag = {};
    pReg->getFlag(flag);

    const int vc = flag.C ? 1 : 0;
    const int result = pReg->getRefA() + pInstState->memValue + vc;
    flag.Z = (!GET_LSB(result));
    flag.N = false;
    flag.H = (HALF_OP_HELPER(pReg->getRefA(), +, pInstState->memValue) + vc >
             HALF_UPPER_BOUND);
    flag.C = result > BYTE_UPPER_BOUND;
    pReg->setFlag(flag);
    pReg->getRefA() = GET_LSB(result);
}

struct SubArgs {
    int rhs = 0U;
    bool useCarry = false;
    bool updateA = true;
    SubArgs() {};
    SubArgs(int iRhs, bool iUseCarry, bool iUpdateA)
    : rhs(iRhs), useCarry(iUseCarry), updateA(iUpdateA) {};
};

static inline void _subCommon(const SubArgs &args, Reg *pReg) {
    GB_Flag flag = {};
    pReg->getFlag(flag);

    const int vc = args.useCarry && flag.C ? 1 : 0;
    const int result = pReg->getRefA() - (args.rhs + vc);
    flag.Z = (!GET_LSB(result));
    flag.N = true;
    flag.H = GET_HALF_INT(args.rhs) + vc > GET_HALF_INT(pReg->getRefA());
    flag.C = result < 0;
    pReg->setFlag(flag);
    pReg->getRefA() = (args.updateA ? GET_LSB(result) : pReg->getRefA());
}

SUB_FUNC_IMPL(SubA_R) {
    if (uint8_t *rhs = getRegRHS(pInstState->opcode, pReg))
        _subCommon(SubArgs(*rhs, false, true), pReg);
}

SUB_FUNC_IMPL(SubA_MEMVAL) {
    _subCommon(SubArgs(pInstState->memValue, false, true), pReg);
}

SUB_FUNC_IMPL(SubA_R_Carry) {
    if (uint8_t *rhs = getRegRHS(pInstState->opcode, pReg))
        _subCommon(SubArgs(*rhs, true, true), pReg);
}

SUB_FUNC_IMPL(SubA_MEMVAL_Carry) {
    _subCommon(SubArgs(pInstState->memValue, true, true), pReg);
}

SUB_FUNC_IMPL(CmpA_R) {
    if (uint8_t *rhs = getRegRHS(pInstState->opcode, pReg))
        _subCommon(SubArgs(*rhs, false, false), pReg);
}

SUB_FUNC_IMPL(CmpA_MEMVAL) {
    _subCommon(SubArgs(pInstState->memValue, false, false), pReg);
}

static inline void _incUint8Common(uint8_t *lhs, Reg *pReg) {
    GB_Flag flag = {};
    pReg->getFlag(flag);
    const uint8_t tmp = (*lhs)++;
    flag.Z = (!(*lhs));
    flag.N = false;
    flag.H = (HALF_OP_HELPER(tmp, +, 1) > HALF_UPPER_BOUND);
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL(IncR) {
    if (uint8_t *lhs = getRegLHS(pInstState->opcode, pReg))
        _incUint8Common(lhs, pReg);
}

SUB_FUNC_IMPL(MemIncWriteIndirectHL) {
    _incUint8Common(&pInstState->memValue, pReg);
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getHL();
}

static inline void _decUint8Common(uint8_t *lhs, Reg *pReg) {
    GB_Flag flag = {};
    pReg->getFlag(flag);
    const uint8_t tmp = (*lhs)--;
    flag.Z = (!(*lhs));
    flag.N = true;
    flag.H = (!GET_HALF_INT(tmp)); // lower 4bit < 1
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL(DecR) {
    if (uint8_t *lhs = getRegLHS(pInstState->opcode, pReg))
        _decUint8Common(lhs, pReg);
}

SUB_FUNC_IMPL(MemDecWriteIndirectHL) {
    _decUint8Common(&pInstState->memValue, pReg);
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getHL();
}


static inline void _andUint8Common(uint8_t *rhs, Reg *pReg) {
    pReg->getRefA() = GET_LSB(pReg->getRefA() & (*rhs));
    GB_Flag flag;
    flag.Z = (!pReg->getRefA());
    flag.N = false;
    flag.H = true;
    flag.C = false;
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL(AndA_R) {
    if (uint8_t *rhs = getRegRHS(pInstState->opcode, pReg))
        _andUint8Common(rhs, pReg);
}

SUB_FUNC_IMPL(AndA_MEMVAL) {
    _andUint8Common(&pInstState->memValue, pReg);
}


static inline void _orUint8Common(uint8_t *rhs, Reg *pReg) {
    pReg->getRefA() = GET_LSB(pReg->getRefA() | (*rhs));
    GB_Flag flag;
    flag.Z = (!pReg->getRefA());
    flag.N = false;
    flag.H = false;
    flag.C = false;
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL(OrA_R) {
    if (uint8_t *rhs = getRegRHS(pInstState->opcode, pReg))
        _orUint8Common(rhs, pReg);
}

SUB_FUNC_IMPL(OrA_MEMVAL) {
    _orUint8Common(&pInstState->memValue, pReg);
}

static inline void _xorUint8Common(uint8_t *rhs, Reg *pReg) {
    pReg->getRefA() = GET_LSB(pReg->getRefA() ^ (*rhs));
    GB_Flag flag;
    flag.Z = (!pReg->getRefA());
    flag.N = false;
    flag.H = false;
    flag.C = false;
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL(XorA_R) {
    if (uint8_t *rhs = getRegRHS(pInstState->opcode, pReg))
        _xorUint8Common(rhs, pReg);
}
SUB_FUNC_IMPL(XorA_MEMVAL){
    _xorUint8Common(&pInstState->memValue, pReg);
}

SUB_FUNC_IMPL_REG_ONLY(CCF) {
    GB_Flag flag;
    pReg->getFlag(flag);
    flag.N = false;
    flag.H = false;
    flag.C = !flag.C;
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL_REG_ONLY(SCF) {
    GB_Flag flag;
    pReg->getFlag(flag);
    flag.N = false;
    flag.H = false;
    flag.C = true;
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL_REG_ONLY(DAA) {
    GB_Flag flag;
    pReg->getFlag(flag);

    uint8_t adjustment = 0;
    if (flag.N) {
        if (flag.H)
            adjustment |= 0x06;
        if (flag.C)
            adjustment |= 0x60;
        pReg->getRefA() = static_cast<uint8_t>(pReg->getRefA() - adjustment);
    } else {
        if (flag.H || (pReg->getRefA() & 0x0F) > 0x09)
            adjustment |= 0x06;
        if (flag.C || pReg->getRefA() > 0x99) {
            adjustment |= 0x60;
            flag.C = true;
        }
        pReg->getRefA() = static_cast<uint8_t>(pReg->getRefA() + adjustment);
    }

    flag.Z = !pReg->getRefA();
    flag.H = false;
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL_REG_ONLY(CPL) {
    GB_Flag flag;
    pReg->getFlag(flag);
    flag.N = true;
    flag.H = true;
    pReg->setFlag(flag);
    pReg->getRefA() = static_cast<uint8_t>(~pReg->getRefA());
}

SUB_FUNC_IMPL(LD_PC_MEM16) {
    pReg->getRefPC() = pInstState->a16Addr;
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL_REG_ONLY(LD_PC_HL) {
    pReg->getRefPC() = pReg->getHL();
}

static inline bool _jpConditionTrue(const uint8_t &op, const GB_Flag &flag) {
    switch((op>>3)&3) {
        case 0: return !flag.Z;
        case 1: return flag.Z;
        case 2: return !flag.C;
        case 3:
        default:
            return flag.C;
    }
}

SUB_FUNC_IMPL(CondLD_PC_MEM16) {
    GB_Flag flag;
    pReg->getFlag(flag);
    if (_jpConditionTrue(pInstState->opcode, flag)) {
        pReg->getRefPC() = pInstState->a16Addr;
        pInstState->memMode = MEM_MODE_SLEEP;
    }
}

SUB_FUNC_IMPL(JR) {
    pReg->getRefPC() = static_cast<uint16_t>(pReg->getRefPC() +
                                             static_cast<int8_t>(pInstState->memValue));
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(CondJR) {
    GB_Flag flag;
    pReg->getFlag(flag);
    if (_jpConditionTrue(pInstState->opcode, flag)) {
        pReg->getRefPC() = static_cast<uint16_t>(pReg->getRefPC() +
                                                 static_cast<int8_t>(pInstState->memValue));
        pInstState->memMode = MEM_MODE_SLEEP;
    }
}

SUB_FUNC_IMPL(SwapPC_MEM16) {
    // CALL decrements SP in this internal M-cycle before the stack writes.
    pInstState->iduActive = true; pInstState->iduAddress = pReg->getRefSP();
    --pReg->getRefSP();
    std::swap(pReg->getRefPC(),pInstState->a16Addr);
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(CondSwapPC_MEM16) {
    GB_Flag flag;
    pReg->getFlag(flag);
    if (_jpConditionTrue(pInstState->opcode, flag)) {
        // The taken CALL's internal M-cycle performs the first IDU decrement.
        pInstState->iduActive = true; pInstState->iduAddress = pReg->getRefSP();
        --pReg->getRefSP();
        std::swap(pReg->getRefPC(), pInstState->a16Addr);
        pInstState->memMode = MEM_MODE_SLEEP;
    }
}

SUB_FUNC_IMPL_STATE_ONLY(Bubble) {
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(CondPOP_LD_A16_LSB) {
    GB_Flag flag;
    pReg->getFlag(flag);
    if (_jpConditionTrue(pInstState->opcode, flag)) {
        pInstState->memMode = MEM_MODE_READ_ADDR_LSB;
        pInstState->memAddr = pReg->getRefSP()++;
        pInstState->iduActive = true; pInstState->iduAddress = pInstState->memAddr;
    }
}

SUB_FUNC_IMPL(LD_PC_MEM16_RETI) {
    pReg->getRefPC() = pInstState->a16Addr;
    pInstState->memMode = MEM_MODE_SLEEP;
    pInstState->imeAction = IME_ACTION_ENABLE;
}

SUB_FUNC_IMPL(LD_MEM16_PC) {
    pInstState->a16Addr = pReg->getRefPC();
    pInstState->memMode = MEM_MODE_SLEEP;
    // RST decrements SP in its internal M-cycle before the stack writes.
    pInstState->iduActive = true; pInstState->iduAddress = pReg->getRefSP();
    --pReg->getRefSP();
}

static inline uint8_t getRstAddr(const uint8_t &op) {
    return GET_LSB(((op>>3)&7)<<3);// id * 8, id = bit[3 ... 5]
}

SUB_FUNC_IMPL(RST) {
    pReg->getRefPC() = getRstAddr(pInstState->opcode);
}

SUB_FUNC_IMPL_STATE_ONLY(Halt) {
    pInstState->clockAction = CLOCK_ACTION_HALT;
}

SUB_FUNC_IMPL_STATE_ONLY(Stop) {
    // The byte following STOP is consumed as part of the instruction, but its
    // value is ignored by the SM83 instruction definition.
    pInstState->clockAction = CLOCK_ACTION_STOP;
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL_STATE_ONLY(DI) {
    pInstState->imeAction = IME_ACTION_DISABLE;
}

SUB_FUNC_IMPL_STATE_ONLY(EI) {
    pInstState->imeAction = IME_ACTION_ENABLE_DELAYED;
}

SUB_FUNC_IMPL(IncRR) {
    pInstState->iduActive = true;
    pInstState->iduAddress = readPair(pInstState->opcode, pReg);
    writePair(pInstState->opcode, pReg, static_cast<uint16_t>(pInstState->iduAddress + 1));
    // The IDU updates the pair during the instruction's internal M-cycle.
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(DecRR) {
    pInstState->iduActive = true;
    pInstState->iduAddress = readPair(pInstState->opcode, pReg);
    writePair(pInstState->opcode, pReg, static_cast<uint16_t>(pInstState->iduAddress - 1));
    // The IDU updates the pair during the instruction's internal M-cycle.
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(Add_HL_RR_LSB) {
    const uint8_t lhs = static_cast<uint8_t>(pReg->getHL());
    const uint8_t rhs = static_cast<uint8_t>(
        readPair(pInstState->opcode, pReg));
    const unsigned sum = static_cast<unsigned>(lhs) + rhs;
    GB_Flag flag;
    pReg->getFlag(flag);
    flag.N = false;
    flag.C = sum > 0xFF;
    flag.H = (lhs & 0x0F) + (rhs & 0x0F) > 0x0F;
    pReg->getRefL() = static_cast<uint8_t>(sum);
    pReg->setFlag(flag);
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(Add_HL_RR_MSB) {
    const uint8_t carryIn = pReg->getFlag().C;
    const uint8_t lhs = pReg->getRefH();
    const uint8_t rhs = static_cast<uint8_t>(
        readPair(pInstState->opcode, pReg) >> 8);
    const unsigned sum = static_cast<unsigned>(lhs) + rhs + carryIn;
    GB_Flag flag;
    pReg->getFlag(flag);
    flag.N = false;
    flag.C = sum > 0xFF;
    flag.H = (lhs & 0x0F) + (rhs & 0x0F) + carryIn > 0x0F;
    pReg->getRefH() = static_cast<uint8_t>(sum);
    pReg->setFlag(flag);
}

static inline uint8_t _addSpOffsetLowByte(uint16_t sp, uint8_t offset,
                                          GB_Flag &flag) {
    const uint8_t spLow = static_cast<uint8_t>(sp);
    const unsigned sum = static_cast<unsigned>(spLow) + offset;
    flag.Z = false;
    flag.N = false;
    flag.H = (spLow & 0x0F) + (offset & 0x0F) > 0x0F;
    flag.C = sum > 0xFF;
    return static_cast<uint8_t>(sum);
}

static inline uint8_t _addSpOffsetHighByte(uint16_t sp, uint8_t offset,
                                           bool carry) {
    const uint8_t signExtension = (offset & 0x80) ? 0xFF : 0x00;
    const unsigned sum = static_cast<unsigned>(sp >> 8) + signExtension + carry;
    return static_cast<uint8_t>(sum);
}

SUB_FUNC_IMPL(Add_SP_R8_LSB) {
    GB_Flag flag;
    pReg->getFlag(flag);
    pInstState->a16Addr = _addSpOffsetLowByte(
        pReg->getRefSP(), pInstState->memValue, flag);
    pReg->setFlag(flag);
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(Add_SP_R8_MSB) {
    const bool carry = pReg->getFlag().C;
    const uint8_t high = _addSpOffsetHighByte(
        pReg->getRefSP(), pInstState->memValue, carry);
    pInstState->a16Addr = static_cast<uint16_t>(
        (static_cast<uint16_t>(high) << 8) | (pInstState->a16Addr & 0x00FF));
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(Commit_SP_R8) {
    pReg->getRefSP() = pInstState->a16Addr;
}

SUB_FUNC_IMPL(Add_HL_SP_R8_LSB) {
    GB_Flag flag;
    pReg->getFlag(flag);
    pReg->getRefL() = _addSpOffsetLowByte(
        pReg->getRefSP(), pInstState->memValue, flag);
    pReg->setFlag(flag);
    pInstState->memMode = MEM_MODE_SLEEP;
}

SUB_FUNC_IMPL(Add_HL_SP_R8_MSB) {
    const bool carry = pReg->getFlag().C;
    pReg->getRefH() = _addSpOffsetHighByte(
        pReg->getRefSP(), pInstState->memValue, carry);
}

SUB_FUNC_IMPL_REG_ONLY(RLCA) {
    auto &A = pReg->getRefA();
    int result = A;
    GB_Flag flag = {};
    flag.C = (1<<7)&result;
    result = (result << 1) | (flag.C ? 1 : 0);
    pReg->getRefA() = GET_LSB(result);
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL_REG_ONLY(RLA) {
    auto &A = pReg->getRefA();
    int result = A;
    GB_Flag flag;
    pReg->getFlag(flag);
    result = (result << 1) | (flag.C ? 1 : 0);
    flag.C = (1<<8)&result;
    flag.Z = false;
    flag.N = false;
    flag.H = false;
    pReg->getRefA() = GET_LSB(result);
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL_REG_ONLY(RRCA) {
    auto &A = pReg->getRefA();
    int result = A;
    GB_Flag flag = {};
    pReg->getFlag(flag);
    flag.C = (1)&result;
    result = (result) | (flag.C ? 1<<8 : 0);
    result >>= 1;
    flag.N = false;
    flag.Z = false;
    flag.H = false;
    pReg->getRefA() = GET_LSB(result);
    pReg->setFlag(flag);
}

SUB_FUNC_IMPL_REG_ONLY(RRA) {
    auto &A = pReg->getRefA();
    int result = A;
    GB_Flag flag;
    pReg->getFlag(flag);
    result = (result) | (flag.C ? 1<<8 : 0);
    flag.C = (1)&result;
    result >>= 1;
    flag.Z = false;
    flag.N = false;
    flag.H = false;
    pReg->getRefA() = GET_LSB(result);
    pReg->setFlag(flag);
}

}
