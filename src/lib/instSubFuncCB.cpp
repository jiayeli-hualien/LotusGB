#include <iostream>
#include <cstddef>
#include <cstdint>
#include "include/instSubFuncCB.hpp"
#include "include/instSubFuncCommon.hpp"
#include "include/instruction.hpp"
#include "include/instSubFuncMacro.hpp"
#include "include/gb_reg.hpp"
#include "include/instSubFuncInlineFunc.hpp"

namespace LOTUSGB {

static inline void applyRLC(uint8_t *value, GB_Flag &flag) {
    int result = *value;
    flag.N = false;
    flag.H = false;
    flag.C = (1<<7)&result;
    result = (result << 1) | (flag.C ? 1 : 0);
    flag.Z = !result;
    *value = GET_LSB(result);
}

static inline void cbMemWriteIndirectHL(SUB_FUNC_PARAMS) {
    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getHL();
}

SUB_FUNC_IMPL(RLC) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = {};
        applyRLC(reg, flag);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(RLC_MEMVAL_MemWriteIndirectHL) {
    GB_Flag flag = {};
    applyRLC(&pInstState->memValue, flag);
    pReg->setFlag(flag);

    cbMemWriteIndirectHL(SUB_FUNC_ARGS);
}

static inline void applyRRC(uint8_t *value, GB_Flag &flag) {
    int result = *value;
    flag.N = false;
    flag.H = false;
    flag.C = (1)&result;
    result = (result) | (flag.C ? 1<<8 : 0);
    result >>= 1;
    flag.Z = !result;
    *value = GET_LSB(result);
}

SUB_FUNC_IMPL(RRC) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = {};
        applyRRC(reg, flag);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(RRC_MEMVAL_MemWriteIndirectHL) {
    GB_Flag flag = {};
    applyRRC(&pInstState->memValue, flag);
    pReg->setFlag(flag);

    cbMemWriteIndirectHL(SUB_FUNC_ARGS);
}

static inline void applyRL(uint8_t *value, GB_Flag &flag) {
    int result = *value;
    flag.N = false;
    flag.H = false;
    result = (result << 1) | (flag.C ? 1 : 0);
    flag.C = (1<<8)&result;
    flag.Z = !GET_LSB(result);
    *value = GET_LSB(result);
}

SUB_FUNC_IMPL(RL) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = pReg->getFlag();
        applyRL(reg, flag);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(RL_MEMVAL_MemWriteIndirectHL) {
    GB_Flag flag = pReg->getFlag();
    applyRL(&pInstState->memValue, flag);
    pReg->setFlag(flag);

    cbMemWriteIndirectHL(SUB_FUNC_ARGS);
}

static inline void applyRR(uint8_t *value, GB_Flag &flag) {
    int result = *value;
    flag.N = false;
    flag.H = false;
    result = (result) | (flag.C ? 1<<8 : 0);
    flag.C = (1)&result;
    result >>= 1;
    flag.Z = !result;
    *value = GET_LSB(result);
}

SUB_FUNC_IMPL(RR) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = pReg->getFlag();
        applyRR(reg, flag);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(RR_MEMVAL_MemWriteIndirectHL) {
    GB_Flag flag = pReg->getFlag();
    applyRR(&pInstState->memValue, flag);
    pReg->setFlag(flag);

    cbMemWriteIndirectHL(SUB_FUNC_ARGS);
}

static inline void applySLA(uint8_t *value, GB_Flag &flag) {
    int result = *value;
    flag.N = false;
    flag.H = false;
    flag.C = (1<<7)&result;
    result <<= 1;
    flag.Z = !GET_LSB(result);
    *value = GET_LSB(result);
}

SUB_FUNC_IMPL(SLA) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = pReg->getFlag();
        applySLA(reg, flag);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(SLA_MEMVAL_MemWriteIndirectHL) {
    GB_Flag flag = pReg->getFlag();
    applySLA(&pInstState->memValue, flag);
    pReg->setFlag(flag);

    cbMemWriteIndirectHL(SUB_FUNC_ARGS);
}

static inline void applySRA(uint8_t *value, GB_Flag &flag) {
    int result = *value;
    flag.N = false;
    flag.H = false;
    flag.C = (1)&result;
    // keep MSB
    const int MSB = 1<<7;
    result = (result >> 1) | (result & MSB);
    flag.Z = !(result);
    *value = GET_LSB(result);
}

SUB_FUNC_IMPL(SRA) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = pReg->getFlag();
        applySRA(reg, flag);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(SRA_MEMVAL_MemWriteIndirectHL) {
    GB_Flag flag = pReg->getFlag();
    applySRA(&pInstState->memValue, flag);
    pReg->setFlag(flag);

    cbMemWriteIndirectHL(SUB_FUNC_ARGS);
}

static inline void applySWAP(uint8_t *value, GB_Flag &flag) {
    int result = *value;
    flag.N = false;
    flag.H = false;
    flag.C = false;
    result = (result >> 4) | (result << 4);
    flag.Z = !(result);
    *value = GET_LSB(result);
}

SUB_FUNC_IMPL(SWAP) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = {};
        applySWAP(reg, flag);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(SWAP_MEMVAL_MemWriteIndirectHL) {
    GB_Flag flag = {};
    applySWAP(&pInstState->memValue, flag);
    pReg->setFlag(flag);

    cbMemWriteIndirectHL(SUB_FUNC_ARGS);
}


static inline void applySRL(uint8_t *value, GB_Flag &flag) {
    int result = *value;
    flag.N = false;
    flag.H = false;
    flag.C = (1)&result;
    flag.Z = !(result >>= 1);
    *value = GET_LSB(result);
}

SUB_FUNC_IMPL(SRL) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = {};
        applySRL(reg, flag);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(SRL_MEMVAL_MemWriteIndirectHL) {
    GB_Flag flag = {};
    applySRL(&pInstState->memValue, flag);
    pReg->setFlag(flag);

    cbMemWriteIndirectHL(SUB_FUNC_ARGS);
}

static inline int getLHS_Idx(const uint8_t &opcode) {
    return ((opcode >> 3) & 0x7);
}

static inline void applyBIT(uint8_t *value, GB_Flag &flag, const uint8_t &opcode) {
    const int pos = getLHS_Idx(opcode);
    flag.N = false;
    flag.H = true;
    flag.Z = !((1<<pos) & (*value));
}

SUB_FUNC_IMPL(BIT) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg)) {
        GB_Flag flag = pReg->getFlag();
        applyBIT(reg, flag, pInstState->opcode);
        pReg->setFlag(flag);
    }
}

SUB_FUNC_IMPL(BIT_MEMVAL) {
    GB_Flag flag = pReg->getFlag();
    applyBIT(&pInstState->memValue, flag, pInstState->opcode);
    pReg->setFlag(flag);
}

static inline void applyRES(uint8_t *value, const uint8_t &opcode) {
    // reset means clear bit
    const int pos = getLHS_Idx(opcode);
    const int MASK = ~(1<<pos);
    *value = static_cast<uint8_t>(*value & MASK);
}

SUB_FUNC_IMPL(RES) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg))
        applyRES(reg, pInstState->opcode);
}

SUB_FUNC_IMPL(RES_MEMVAL_MemWriteIndirectHL) {
    applyRES(&pInstState->memValue, pInstState->opcode);

    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getHL();
}

static inline void applySET(uint8_t *value, const uint8_t &opcode) {
    const int pos = getLHS_Idx(opcode);
    const int MASK = (1<<pos);
    *value = static_cast<uint8_t>(*value | MASK);
}

SUB_FUNC_IMPL(SET) {
    if (auto reg = getRegRHS(pInstState->opcode, pReg))
        applySET(reg, pInstState->opcode);
}

SUB_FUNC_IMPL(SET_MEMVAL_MemWriteIndirectHL) {
    applySET(&pInstState->memValue, pInstState->opcode);

    pInstState->memMode = MEM_MODE_WRITE;
    pInstState->memAddr = pReg->getHL();
}

}
