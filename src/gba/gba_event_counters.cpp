#include "gba_event_counters.hpp"

#ifdef LOTUSGBA_EVENT_COUNTERS

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace LOTUSGBA {
namespace EventCounters {
namespace {

struct EdgeStats {
    uint64_t guardEvaluated = 0;
    uint64_t guardHeld = 0;
};

const char *const EDGE_NAMES[EdgeCount] = {
    "Display->DMA (HBlank/VBlank)",
    "Display->IRQ",
    "Timers->Audio (sound overflow)",
    "Timers->IRQ (overflow)",
    "Timer cascade (node-internal)",
    "Audio->DMA (FIFO refill)",
    "Serial->IRQ (complete)",
    "DMA write->Display (flush)",
    "DMA write->IO",
    "CPU write->Display (flush)",
    "CPU write->DMA (timing=0)",
    "CPU write->Timers",
    "CPU write->Serial (SIOCNT/RCNT)",
    "CPU write->Audio (FIFO/reg)",
    "IRQ->CPU (IF&IE)",
    "Link peer->Serial (checkpoint)",
};

const char *const NODE_NAMES[NodeCount] = {
    "Rtc", "Serial", "Audio", "Timers", "Display",
    "Dma", "Irq", "Cpu", "Input",
};

struct Stats {
    std::array<EdgeStats, EdgeCount> edges{};
    std::array<uint64_t, NodeCount> nodeLitSegments{};
    // Segment = one CPU step (instruction or halt jump) plus its tick.
    // This is a proxy for the spec segment, not the scheduler itself.
    std::array<uint64_t, NodeCount + 1> segmentPopcount{};
    std::array<uint64_t, 8> segmentLength{}; // cycle buckets below
    std::array<uint64_t, NodeCount + 1> frameUnionPopcount{};
    uint64_t segments = 0;
    uint64_t frames = 0;
    uint64_t ioReads = 0;
    uint64_t ioWritesCpu = 0;
    uint64_t ioWritesDma = 0;
    uint64_t busWriteCalls = 0;
    uint32_t segmentMask = 0;
    uint32_t frameMask = 0;
};

Stats &stats() {
    static Stats instance;
    return instance;
}

unsigned popcount(uint32_t mask) {
    unsigned count = 0;
    while (mask != 0) {
        mask &= mask - 1;
        ++count;
    }
    return count;
}

void dump() {
    const Stats &s = stats();
    std::fprintf(stderr,
        "\n=== LotusGBA event counters (transient measurement) ===\n"
        "segments=%llu frames=%llu io_reads=%llu io_writes_cpu=%llu "
        "io_writes_dma=%llu bus_write_calls=%llu\n"
        "NOTE: counter build; frame time/FPS are polluted, "
        "distributions only.\n",
        (unsigned long long)s.segments, (unsigned long long)s.frames,
        (unsigned long long)s.ioReads,
        (unsigned long long)s.ioWritesCpu,
        (unsigned long long)s.ioWritesDma,
        (unsigned long long)s.busWriteCalls);
    std::fprintf(stderr, "%-36s %14s %14s %8s\n", "edge",
                 "guard_eval", "guard_held", "held%");
    for (unsigned i = 0; i < EdgeCount; ++i) {
        const auto &e = s.edges[i];
        const double pct = e.guardEvaluated != 0
            ? 100.0 * (double)e.guardHeld / (double)e.guardEvaluated
            : 0.0;
        std::fprintf(stderr, "%-36s %14llu %14llu %7.2f%%\n",
                     EDGE_NAMES[i],
                     (unsigned long long)e.guardEvaluated,
                     (unsigned long long)e.guardHeld, pct);
    }
    std::fprintf(stderr, "node lit in segment%%:");
    for (unsigned i = 0; i < NodeCount; ++i) {
        const double pct = s.segments != 0
            ? 100.0 * (double)s.nodeLitSegments[i] / (double)s.segments
            : 0.0;
        std::fprintf(stderr, " %s=%.2f%%", NODE_NAMES[i], pct);
    }
    std::fprintf(stderr, "\nsegment dirty popcount:");
    for (unsigned i = 0; i <= NodeCount; ++i)
        std::fprintf(stderr, " %u=%llu", i,
                     (unsigned long long)s.segmentPopcount[i]);
    std::fprintf(stderr,
        "\nsegment length cycles [1,2,3-4,5-8,9-16,17-64,65-960,>960]:");
    for (unsigned i = 0; i < s.segmentLength.size(); ++i)
        std::fprintf(stderr, " %llu",
                     (unsigned long long)s.segmentLength[i]);
    std::fprintf(stderr, "\nframe union popcount (max reachable 7/9):");
    for (unsigned i = 0; i <= NodeCount; ++i)
        std::fprintf(stderr, " %u=%llu", i,
                     (unsigned long long)s.frameUnionPopcount[i]);
    std::fprintf(stderr, "\n=== end event counters ===\n");
}

bool envFlag(const char *name) {
    const char *value = std::getenv(name);
    return value != nullptr && value[0] != '\0' &&
        std::strcmp(value, "0") != 0;
}

uint64_t dumpEveryFrames() {
    const char *value = std::getenv("LOTUSGBA_EVENT_COUNTERS_DUMP_FRAMES");
    if (value == nullptr)
        return 0;
    const long parsed = std::atol(value);
    return parsed > 0 ? (uint64_t)parsed : 0;
}

struct ExitDump {
    ~ExitDump() {
        if (envFlag("LOTUSGBA_EVENT_COUNTERS_DUMP"))
            dump();
    }
};

} // namespace

void guard(Edge edge, bool held, unsigned targetNode) {
    static ExitDump exitDump;
    (void)exitDump;
    Stats &s = stats();
    ++s.edges[edge].guardEvaluated;
    if (held) {
        ++s.edges[edge].guardHeld;
        if (targetNode < NodeCount)
            s.segmentMask |= 1u << targetNode;
    }
}

void ioRead(uint32_t address) {
    if (address >= 0x04000000 && address < 0x04000400)
        ++stats().ioReads;
}

void ioWrite(uint32_t address, bool byDma) {
    Stats &s = stats();
    ++s.busWriteCalls;
    if (address >= 0x04000000 && address < 0x04000400) {
        if (byDma)
            ++s.ioWritesDma;
        else
            ++s.ioWritesCpu;
    }
}

void segmentEnd(uint32_t cycles) {
    Stats &s = stats();
    ++s.segments;
    ++s.segmentPopcount[popcount(s.segmentMask)];
    for (unsigned i = 0; i < NodeCount; ++i) {
        if ((s.segmentMask & (1u << i)) != 0)
            ++s.nodeLitSegments[i];
    }
    const unsigned bucket = cycles <= 1 ? 0 : cycles == 2 ? 1 :
        cycles <= 4 ? 2 : cycles <= 8 ? 3 : cycles <= 16 ? 4 :
        cycles <= 64 ? 5 : cycles <= 960 ? 6 : 7;
    ++s.segmentLength[bucket];
    s.frameMask |= s.segmentMask;
    s.segmentMask = 0;
}

void frameEnd() {
    Stats &s = stats();
    ++s.frames;
    ++s.frameUnionPopcount[popcount(s.frameMask)];
    s.frameMask = 0;
    const uint64_t every = dumpEveryFrames();
    if (every != 0 && s.frames % every == 0)
        dump();
}

} // namespace EventCounters
} // namespace LOTUSGBA

#endif // LOTUSGBA_EVENT_COUNTERS
