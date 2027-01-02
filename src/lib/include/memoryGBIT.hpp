#ifndef LOTUSGB_MEMORY_GBIT_HPP
#define LOTUSGB_MEMORY_GBIT_HPP
#include <cstddef>
#include "IMemoryGBIT.hpp"

namespace LOTUSGB {

class MemoryGBIT : public IMemoryGBIT {
// Mock memory bus for GBIT instruction comparisons.
public:
    MemoryGBIT();
    uint8_t read(uint16_t addr);
    void write(uint16_t addr, uint8_t value);
    int getMemoryState(
            LotusGBMemAccess accessRec[LOTUSGB_GBIT_MEM_ACCESS_NUM]);
    void setMemoryState(int num_mem_accesses,
            LotusGBMemAccess accessRec[LOTUSGB_GBIT_MEM_ACCESS_NUM]);
    void setInsturctionMem(size_t instructionMemSize,
            uint8_t *instruction_mem);
private:
    size_t instructionMemSize = 0;
    uint8_t *pInstructionMem = nullptr;
    int numMemAccess = 0;
    LotusGBMemAccess memAccessRecord[LOTUSGB_GBIT_MEM_ACCESS_NUM];
};

}


#endif // LOTUSGB_MEMORY_HPP