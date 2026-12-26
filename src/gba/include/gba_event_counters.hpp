#ifndef LOTUSGBA_GBA_EVENT_COUNTERS_HPP
#define LOTUSGBA_GBA_EVENT_COUNTERS_HPP

// Transient measurement tool for the event-driven scheduler spec
// (docs/gba-event-driven-scheduler.zh-TW.md, section 9). It only counts
// how often each spec edge fires, how often its guard holds, and the
// resulting dirty-node distribution. It does not change emulation
// behavior and is not part of the scheduler implementation.
//
// Build with EVENT_COUNTERS=1 (defines LOTUSGBA_EVENT_COUNTERS).
// Without the define every hook below is a no-op, so release builds
// carry no counters and no behavior change. This file is expected to
// be removed once the distribution data has been collected.
//
// Counters hang on edge-trigger and guard-evaluation points only,
// never on CPU instructions: busy-wait polling reads are counted
// separately as IO reads and never as events.
//
// Dump: set LOTUSGBA_EVENT_COUNTERS_DUMP=1 to print the table to
// stderr at process exit, or LOTUSGBA_EVENT_COUNTERS_DUMP_FRAMES=N
// to also print every N completed frames. Frame-time figures from a
// counter build are polluted by the counters themselves; only the
// distributions (ratios) are meaningful, not FPS.

#include <cstdint>

namespace LOTUSGBA {
namespace EventCounters {

// Node order matches the spec scan order. Rtc and Input have no
// incoming spec edges, so the reachable lit maximum is 7 of 9.
enum Node : unsigned {
    NodeRtc, NodeSerial, NodeAudio, NodeTimers, NodeDisplay,
    NodeDma, NodeIrq, NodeCpu, NodeInput, NodeCount
};

// One entry per adjacency-table row in the spec (section 2).
enum Edge : unsigned {
    EdgeDisplayToDma,        // HBlank/VBlank, timing=2/1
    EdgeDisplayToIrq,        // HBlank/VBlank/VCount enable
    EdgeTimersToAudio,       // overflow, sound timer (FIFO pop)
    EdgeTimersToIrq,         // overflow, IRQ bit
    EdgeTimerCascade,        // node-internal, counted for frequency
    EdgeAudioToDma,          // FIFO low, refill request
    EdgeSerialToIrq,         // transfer complete, SIO_IRQ_ENABLE
    EdgeDmaWriteToDisplay,   // DMA write to display range (flush)
    EdgeDmaWriteToIo,        // DMA write to IO (general write path)
    EdgeCpuWriteToDisplay,   // CPU write to display range (flush)
    EdgeCpuWriteToDma,       // DMA control high byte, timing=0
    EdgeCpuWriteToTimers,    // timer enable edge / prescaler change
    EdgeCpuWriteToSerial,    // SIOCNT/RCNT write
    EdgeCpuWriteToAudio,     // FIFO/register write, reset
    EdgeIrqToCpu,            // IF & IE at instruction boundary
    EdgeLinkToSerial,        // remote packet arrival (checkpoint)
    EdgeCount
};

#ifdef LOTUSGBA_EVENT_COUNTERS

// targetNode == NodeCount records edge frequency only, lighting no node
// (used when the actual target device varies per occurrence).
void guard(Edge edge, bool held, unsigned targetNode);
void ioRead(uint32_t address);
void ioWrite(uint32_t address, bool byDma);
void segmentEnd(uint32_t cycles);
void frameEnd();

#else

inline void guard(Edge, bool, unsigned) {}
inline void ioRead(uint32_t) {}
inline void ioWrite(uint32_t, bool) {}
inline void segmentEnd(uint32_t) {}
inline void frameEnd() {}

#endif

} // namespace EventCounters
} // namespace LOTUSGBA

#endif // LOTUSGBA_GBA_EVENT_COUNTERS_HPP
