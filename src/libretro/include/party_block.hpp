#pragma once

// Party-phase block acceleration for Pokémon link play (prototype).
//
// Intentional hardware divergence: instead of exchanging the party-phase
// serial stream one byte per network round trip, a shadow clone of the
// local machine is fed its own outgoing bytes (mirror loopback) so it
// produces the whole outgoing stream locally. Matched payload suffixes cross the
// link in checksummed blocks and the peer digests them locally,
// fast-forwarding emulation while it does so. The guest-visible serial
// byte order and interrupt semantics are unchanged; only the timing and
// the network packetisation differ. See
// docs/gb-party-block-acceleration.md for the design and evidence.
//
// Scope: two pattern groups (Gen 2 and Gen 1 English releases). The
// detector is passive and bidirectional; acceleration is gated per
// cartridge and requires both peers to opt in.

#include <array>
#include <cstdint>
#include <algorithm>
#include <cstring>
#include <functional>
#include <optional>
#include <vector>

namespace LOTUSGB::PartyBlock {

// Canonical Gen 2 trade-center party-phase segment lengths, measured on
// the wire from the first preamble byte: random-number segment, party
// segment, patch-list segment and mail segment.
constexpr size_t kGen2RnSegment = 17;
constexpr size_t kGen2PartySegment = 453;
constexpr size_t kGen2PatchSegment = 200;
constexpr size_t kGen2MailSegment = 390;
constexpr size_t kGen2PhaseLength =
    kGen2RnSegment + kGen2PartySegment + kGen2PatchSegment + kGen2MailSegment;
// Colosseum (battle) exchanges the same segments without mail.
constexpr size_t kGen2BattlePhaseLength =
    kGen2RnSegment + kGen2PartySegment + kGen2PatchSegment;

// Gen 1 party-phase segment lengths.
constexpr size_t kGen1SeedSegment = 17;
constexpr size_t kGen1PartySegment = 424;
constexpr size_t kGen1PatchSegment = 200;
constexpr size_t kGen1PhaseLength =
    kGen1SeedSegment + kGen1PartySegment + kGen1PatchSegment;

constexpr size_t kMaxBlockBytes = 2048;
constexpr uint8_t kPreambleByte = 0xFD;
constexpr uint8_t kMailPreambleByte = 0x20;

// Cartridge identity gate. The header title field is at 0x134; English
// Crystal carries "PM_CRYSTAL". Gold and Silver share the same detector.
inline bool titleStartsWith(const std::vector<uint8_t> &rom, const char *title) {
    const size_t length = std::strlen(title);
    if (rom.size() < 0x134 + length)
        return false;
    return std::memcmp(rom.data() + 0x134, title, length) == 0;
}

inline bool isCrystalCartridge(const std::vector<uint8_t> &rom) {
    return titleStartsWith(rom, "PM_CRYSTAL");
}

inline bool isGen2Cartridge(const std::vector<uint8_t> &rom) {
    return isCrystalCartridge(rom) ||
           titleStartsWith(rom, "POKEMON_GLDAAUE") ||
           titleStartsWith(rom, "POKEMON_SLVAAXE");
}

inline bool isGen1Cartridge(const std::vector<uint8_t> &rom) {
    return titleStartsWith(rom, "POKEMON RED") ||
           titleStartsWith(rom, "POKEMON BLUE") ||
           titleStartsWith(rom, "POKEMON YELLOW");
}

// Bidirectional passive pattern detector for the Gen 2 party phase.
//
// The game first exchanges two synchronisation action values (trade
// centre: 0x75 then 0x76, repeated while waiting), then starts the bulk
// segments with a 0xFD preamble. Both directions must show the pattern:
// a one-sided run is not enough, which keeps menu/action traffic from
// being mistaken for the party phase.
class Gen2Detector {
public:
    enum class State { Idle, SyncCandidate, Confirmed, InPhase, Done };
    // Trade centre sync actions are 0x75/0x76, colosseum 0x85/0x86
    // (mode high nybble plus connection-check action 5 then 6).
    enum class Mode { Trade, Battle };

    // Returns true on the outgoing byte that starts the bulk phase
    // (first preamble byte after confirmation).
    bool observeOutgoing(uint8_t value) {
        ++bytesSinceCandidate_;
        // Synchronisation bytes arrive in runs separated by short zero
        // runs. A long gap means earlier counts are stale traffic, not
        // part of this candidate.
        if (state_ == State::Idle && ++outgoingSinceSync_ > 64) {
            outSync5_ = outSync6_ = inSync5_ = inSync6_ = 0;
            outgoingSinceSync_ = 0;
            syncBase_ = 0;
        }
        if (value == 0x75 || value == 0x85) {
            if (syncBase_ == 0)
                syncBase_ = static_cast<uint8_t>(value & 0xF0);
            if ((value & 0xF0) == syncBase_) {
                ++outSync5_;
                outgoingSinceSync_ = 0;
            }
        } else if (value == 0x76 || value == 0x86) {
            if (syncBase_ == 0)
                syncBase_ = static_cast<uint8_t>(value & 0xF0);
            if ((value & 0xF0) == syncBase_) {
                ++outSync6_;
                outgoingSinceSync_ = 0;
            }
        }
        updateCandidate();
        if (state_ == State::Confirmed && value == kPreambleByte) {
            state_ = State::InPhase;
            phaseBytes_ = 1;
            return true;
        }
        if (state_ == State::InPhase) {
            ++phaseBytes_;
            if (phaseBytes_ > phaseLength() + 64 && syncBase_ != 0 &&
                (value & 0xF0) == syncBase_) {
                state_ = State::Done;
            }
        }
        expireCandidate();
        return false;
    }

    void observeIncoming(uint8_t value) {
        if ((value == 0x75 || value == 0x85) &&
            (syncBase_ == 0 || (value & 0xF0) == syncBase_)) {
            if (syncBase_ == 0)
                syncBase_ = static_cast<uint8_t>(value & 0xF0);
            ++inSync5_;
        } else if ((value == 0x76 || value == 0x86) &&
                   (syncBase_ == 0 || (value & 0xF0) == syncBase_)) {
            if (syncBase_ == 0)
                syncBase_ = static_cast<uint8_t>(value & 0xF0);
            ++inSync6_;
        }
        updateCandidate();
    }

    State state() const { return state_; }
    bool confirmed() const {
        return state_ == State::Confirmed || state_ == State::InPhase;
    }
    size_t phaseBytes() const { return phaseBytes_; }
    Mode mode() const {
        return syncBase_ == 0x80 ? Mode::Battle : Mode::Trade;
    }
    size_t phaseLength() const {
        return mode() == Mode::Battle ? kGen2BattlePhaseLength
                                      : kGen2PhaseLength;
    }
    uint8_t actionBase() const { return syncBase_; }

    void reset() { *this = Gen2Detector{}; }

private:
    void updateCandidate() {
        // Sync repeats only while the peer is waiting. With a slow
        // link, both actions can finish in fewer than four transfers.
        // Require repetition in both directions and strict action order.
        constexpr unsigned repeats = 2;
        if (state_ == State::Idle && outSync5_ >= repeats && inSync5_ >= repeats) {
            outSync6_ = inSync6_ = 0;
            state_ = State::SyncCandidate;
            bytesSinceCandidate_ = 0;
        }
        if (state_ == State::SyncCandidate && outSync6_ >= repeats &&
            inSync6_ >= repeats) {
            state_ = State::Confirmed;
        }
    }

    void expireCandidate() {
        // Synchronisation repeats while the peer is slow, so allow a
        // generous window; a candidate that never confirms is dropped
        // instead of latching onto later unrelated traffic.
        if ((state_ == State::SyncCandidate ||
             state_ == State::Confirmed) &&
            bytesSinceCandidate_ > 4096) {
            reset();
        }
    }

    State state_ = State::Idle;
    uint8_t syncBase_ = 0;
    unsigned outSync5_ = 0;
    unsigned inSync5_ = 0;
    unsigned outSync6_ = 0;
    unsigned inSync6_ = 0;
    unsigned bytesSinceCandidate_ = 0;
    unsigned outgoingSinceSync_ = 0;
    size_t phaseBytes_ = 0;
};

// Bidirectional passive pattern detector for the Gen 1 party phase.
//
// The 0x60 sync action repeats while one player waits for the other,
// so the two directions are routinely asymmetric: real Netplay
// sessions measured 4:12 and 47:2 repeats before the seed preamble.
// Requiring four repeats in each direction therefore misses legal
// flows whenever one player confirms much earlier than the other.
// Instead, sync evidence from both directions (at least one repeat
// each, at least four in total) only raises a candidate; the phase is
// confirmed either by the symmetric four-each run or by the first
// paired 0xFD preamble byte. A candidate alone never launches a
// clone, which keeps the 0x60 traffic seen while entering the room
// from being mistaken for the party phase: room traffic has no
// paired preamble, and the clone snapshot is taken on that first
// paired preamble byte, so confirmation cannot arrive after the
// seed has started.
class Gen1Detector {
public:
    enum class State { Idle, SyncCandidate, Confirmed, InPhase, Done };

    bool observeOutgoing(uint8_t value) {
        ++bytesSinceSync_;
        if (state_ == State::Idle && ++outgoingSinceSync_ > 64) {
            outSync_ = inSync_ = 0;
            outgoingSinceSync_ = 0;
        }
        if (value == 0x60) {
            ++outSync_;
            outgoingSinceSync_ = 0;
            bytesSinceSync_ = 0;
        }
        updateCandidate();
        if (state_ == State::Confirmed && value == kPreambleByte) {
            state_ = State::InPhase;
            phaseBytes_ = 1;
            return true;
        }
        if (state_ == State::InPhase) {
            ++phaseBytes_;
            if (phaseBytes_ > kGen1PhaseLength + 64 &&
                (value & 0xF0) == 0x60)
                state_ = State::Done;
        }
        if ((state_ == State::SyncCandidate ||
             state_ == State::Confirmed) &&
            bytesSinceSync_ > 4096)
            reset();
        return false;
    }

    void observeIncoming(uint8_t value) {
        if (value == 0x60) {
            ++inSync_;
            // Sync activity in either direction keeps the candidate
            // alive: the waiting side repeats 0x60 while the other
            // side mostly sends menu/room traffic.
            outgoingSinceSync_ = 0;
            bytesSinceSync_ = 0;
        }
        updateCandidate();
    }

    // Confirm on the first paired preamble byte. Returns true when
    // this pair starts the phase, so the caller can schedule the
    // clone snapshot on the same pair that starts the seed segment.
    bool confirmPairedPreamble() {
        if (state_ != State::SyncCandidate &&
            state_ != State::Confirmed)
            return false;
        state_ = State::InPhase;
        if (phaseBytes_ == 0)
            phaseBytes_ = 1;
        return true;
    }

    State state() const { return state_; }
    bool candidate() const {
        return state_ == State::SyncCandidate || confirmed();
    }
    bool confirmed() const {
        return state_ == State::Confirmed || state_ == State::InPhase;
    }
    size_t phaseLength() const { return kGen1PhaseLength; }
    uint8_t actionBase() const { return 0x60; }
    void reset() { *this = Gen1Detector{}; }

private:
    void updateCandidate() {
        if (state_ == State::Idle && outSync_ >= 1 && inSync_ >= 1 &&
            outSync_ + inSync_ >= 4) {
            state_ = State::SyncCandidate;
            bytesSinceSync_ = 0;
        }
        if ((state_ == State::Idle || state_ == State::SyncCandidate) &&
            outSync_ >= 4 && inSync_ >= 4) {
            state_ = State::Confirmed;
            bytesSinceSync_ = 0;
        }
    }

    State state_ = State::Idle;
    unsigned outSync_ = 0;
    unsigned inSync_ = 0;
    unsigned bytesSinceSync_ = 0;
    unsigned outgoingSinceSync_ = 0;
    size_t phaseBytes_ = 0;
};

// Segment layout of a party phase: preamble run plus fixed payload.
struct SegmentSpec {
    uint8_t preamble;
    size_t canonicalPreamble;
    size_t payload;
    // Upper bound on the observed run (0 = unbounded). The mail
    // exchange variant clears its ignoring flag after the first
    // exchange, so its preamble repeats at most once.
    size_t maxPreambleRun = 0;
};

inline const std::vector<SegmentSpec> &gen2TradeSegments() {
    static const std::vector<SegmentSpec> segments = {
        {kPreambleByte, 7, 10},
        {kPreambleByte, 6, 447},
        {kPreambleByte, 3, 197},
        {kMailPreambleByte, 5, 385, 6},
    };
    return segments;
}

inline const std::vector<SegmentSpec> &gen2BattleSegments() {
    static const std::vector<SegmentSpec> segments = {
        {kPreambleByte, 7, 10},
        {kPreambleByte, 6, 447},
        {kPreambleByte, 3, 197},
    };
    return segments;
}

inline const std::vector<SegmentSpec> &gen1Segments() {
    static const std::vector<SegmentSpec> segments = {
        {kPreambleByte, 7, 10},
        {kPreambleByte, 6, 418},
        {kPreambleByte, 3, 197},
    };
    return segments;
}

// Track paired preambles, not either endpoint's first FD. The seed
// depends on timing, so keep it and all segment boundaries on the wire.
struct PairedWindow {
    size_t segment = 0;
    bool inRun = false;
    bool consumed = false; // A matching tail must never offer the same segment twice.
    std::vector<uint8_t> prefix;

    bool seedStarted() const { return segment == 1; }

    void observe(uint8_t local, uint8_t peer) {
        const uint8_t marker = segment >= 3 ? kMailPreambleByte : kPreambleByte;
        if (local == marker && peer == marker) {
            if (!inRun) {
                ++segment;
                consumed = false;
                prefix.clear();
            }
            inRun = true;
        } else {
            inRun = false;
        }
        if (segment && prefix.size() < 512)
            prefix.push_back(local);
    }

    // Both peers may repeat different numbers of markers. Match from
    // the first non-marker and require a real payload prefix on each side.
    size_t offer(const std::vector<uint8_t> &stream,
                 const std::vector<SegmentSpec> &layout,
                 uint8_t outgoing, size_t &offset) const {
        if (consumed || segment < 2 || segment > layout.size() || prefix.size() >= 512)
            return 0;
        size_t begin = 0;
        for (size_t i = 0; i < segment - 1; ++i)
            begin += layout[i].canonicalPreamble + layout[i].payload;
        const auto &spec = layout[segment - 1];
        const size_t end = begin + spec.canonicalPreamble + spec.payload;
        if (end > stream.size())
            return 0;
        size_t first = 0;
        while (first < prefix.size() && prefix[first] == spec.preamble)
            ++first;
        while (begin < end && stream[begin] == spec.preamble)
            ++begin;
        const size_t count = prefix.size() - first;
        if (count < 12 || begin + count + 1 >= end ||
            !std::equal(prefix.begin() + first, prefix.end(), stream.begin() + begin) ||
            stream[begin + count] != outgoing)
            return 0;
        offset = begin + count + 1;
        return end - offset;
    }
};

inline size_t segmentsPhaseLength(const std::vector<SegmentSpec> &segments) {
    size_t total = 0;
    for (const auto &segment : segments)
        total += segment.canonicalPreamble + segment.payload;
    return total;
}

// Validate a clone-generated stream against a segment layout. The
// clone is fed its own outgoing bytes, so synchronisation repeats
// collapse and the layout is canonical: preamble runs at fixed
// offsets and no no-data sentinel (0xFE) anywhere in the payload.
inline bool validateCloneStream(const std::vector<uint8_t> &stream,
                                const std::vector<SegmentSpec> &segments) {
    if (stream.size() != segmentsPhaseLength(segments))
        return false;
    size_t offset = 0;
    for (const auto &segment : segments) {
        for (size_t i = 0; i < segment.canonicalPreamble; ++i)
            if (stream[offset + i] != segment.preamble)
                return false;
        offset += segment.canonicalPreamble + segment.payload;
    }
    for (uint8_t value : stream)
        if (value == 0xFE)
            return false;
    return true;
}

inline bool validateGen2CloneStream(const std::vector<uint8_t> &stream) {
    return validateCloneStream(stream, gen2TradeSegments());
}

// Find the start of the bulk phase in a clone-collected stream: the
// first run of at least four preamble bytes. Returns the offset, or
// stream.size() when no run is present yet.
inline size_t findPhaseStart(const std::vector<uint8_t> &stream) {
    size_t run = 0;
    for (size_t i = 0; i < stream.size(); ++i) {
        run = stream[i] == kPreambleByte ? run + 1 : 0;
        if (run >= 4)
            return i + 1 - run;
    }
    return stream.size();
}

// Parse a clone-collected stream into the canonical layout for a
// segment table. Preamble run lengths vary with peer timing (the
// sender repeats its first byte while waiting for the peer
// preamble), so each segment is recognised by its preamble run
// followed by a fixed-size payload. Returns the canonical stream,
// or nullopt when more bytes are needed or the layout does not
// match.
inline std::optional<std::vector<uint8_t>> canonicalizeCloneStream(
    const std::vector<uint8_t> &collected,
    const std::vector<SegmentSpec> &segments) {
    const size_t start = findPhaseStart(collected);
    if (start >= collected.size())
        return std::nullopt;
    const size_t phaseLength = segmentsPhaseLength(segments);
    // A payload may itself start with the preamble byte, so the run
    // length is ambiguous: backtrack over run lengths, preferring the
    // canonical preamble length, and require the next segment to start
    // with its own preamble.
    std::vector<uint8_t> out;
    out.reserve(phaseLength);
    const std::function<bool(size_t, size_t)> parse =
        [&](size_t index, size_t pos) -> bool {
        if (index == segments.size())
            return out.size() == phaseLength &&
                   validateCloneStream(out, segments);
        const SegmentSpec &segment = segments[index];
        size_t run = 0;
        while (pos + run < collected.size() &&
               collected[pos + run] == segment.preamble)
            ++run;
        if (run == 0)
            return false;
        // The run is the buffer preamble plus repeats while
        // synchronising, so it is never shorter than the canonical
        // preamble. Requiring that also keeps a truncated stream
        // from canonicalizing with a shifted payload.
        std::vector<size_t> candidates;
        const size_t maxLength =
            segment.maxPreambleRun
                ? std::min(run, segment.maxPreambleRun)
                : run;
        for (size_t length = segment.canonicalPreamble;
             length <= maxLength; ++length)
            candidates.push_back(length);
        std::sort(candidates.begin(), candidates.end(),
                  [&segment](size_t a, size_t b) {
                      const size_t da =
                          a > segment.canonicalPreamble
                              ? a - segment.canonicalPreamble
                              : segment.canonicalPreamble - a;
                      const size_t db =
                          b > segment.canonicalPreamble
                              ? b - segment.canonicalPreamble
                              : segment.canonicalPreamble - b;
                      return da < db;
                  });
        for (size_t length : candidates) {
            const size_t payloadPos = pos + length;
            if (payloadPos + segment.payload > collected.size())
                continue;
            bool hasSentinel = false;
            for (size_t i = 0; i < segment.payload; ++i)
                if (collected[payloadPos + i] == 0xFE)
                    hasSentinel = true;
            if (hasSentinel)
                continue;
            const size_t saved = out.size();
            out.insert(out.end(), segment.canonicalPreamble,
                       segment.preamble);
            out.insert(out.end(), collected.begin() +
                                      static_cast<long>(payloadPos),
                       collected.begin() +
                           static_cast<long>(payloadPos + segment.payload));
            if (parse(index + 1, payloadPos + segment.payload))
                return true;
            out.resize(saved);
        }
        return false;
    };
    if (!parse(0, start))
        return std::nullopt;
    return out;
}

inline std::optional<std::vector<uint8_t>> canonicalizeGen2CloneStream(
    const std::vector<uint8_t> &collected) {
    return canonicalizeCloneStream(collected, gen2TradeSegments());
}

inline uint32_t fnv1a(const uint8_t *data, size_t size) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

// Block packet wire format (protocol v5, type 6):
//   0..3   magic "LGBL"
//   4      type = 6
//   5      version = 1
//   6..9   phase id (big endian)
//   10..13 start sequence (big endian)
//   14..15 payload length (big endian)
//   16..19 FNV-1a checksum of payload (big endian)
//   20..   payload (the guest serial byte stream)
constexpr size_t kBlockHeaderSize = 20;
constexpr uint8_t kBlockPacketType = 6;

struct BlockPacket {
    uint32_t phaseId = 0;
    uint32_t startSequence = 0;
    std::vector<uint8_t> payload;
};

inline std::vector<uint8_t> encodeBlockPacket(const BlockPacket &block) {
    std::vector<uint8_t> out(kBlockHeaderSize + block.payload.size());
    out[0] = 'L';
    out[1] = 'G';
    out[2] = 'B';
    out[3] = 'L';
    out[4] = kBlockPacketType;
    out[5] = 1;
    const auto put32 = [&out](size_t offset, uint32_t value) {
        out[offset] = static_cast<uint8_t>(value >> 24);
        out[offset + 1] = static_cast<uint8_t>(value >> 16);
        out[offset + 2] = static_cast<uint8_t>(value >> 8);
        out[offset + 3] = static_cast<uint8_t>(value);
    };
    put32(6, block.phaseId);
    put32(10, block.startSequence);
    out[14] = static_cast<uint8_t>(block.payload.size() >> 8);
    out[15] = static_cast<uint8_t>(block.payload.size());
    put32(16, fnv1a(block.payload.data(), block.payload.size()));
    std::memcpy(out.data() + kBlockHeaderSize, block.payload.data(),
                block.payload.size());
    return out;
}

inline std::optional<BlockPacket> decodeBlockPacket(const void *data,
                                                    size_t size) {
    if (!data || size < kBlockHeaderSize)
        return std::nullopt;
    const auto *bytes = static_cast<const uint8_t *>(data);
    if (bytes[0] != 'L' || bytes[1] != 'G' || bytes[2] != 'B' ||
        bytes[3] != 'L' || bytes[4] != kBlockPacketType || bytes[5] != 1)
        return std::nullopt;
    const auto get32 = [bytes](size_t offset) {
        return (static_cast<uint32_t>(bytes[offset]) << 24) |
               (static_cast<uint32_t>(bytes[offset + 1]) << 16) |
               (static_cast<uint32_t>(bytes[offset + 2]) << 8) |
               static_cast<uint32_t>(bytes[offset + 3]);
    };
    const size_t length =
        (static_cast<size_t>(bytes[14]) << 8) | bytes[15];
    if (length == 0 || length > kMaxBlockBytes ||
        size != kBlockHeaderSize + length)
        return std::nullopt;
    if (get32(16) != fnv1a(bytes + kBlockHeaderSize, length))
        return std::nullopt;
    BlockPacket block;
    block.phaseId = get32(6);
    block.startSequence = get32(10);
    block.payload.assign(bytes + kBlockHeaderSize,
                         bytes + kBlockHeaderSize + length);
    return block;
}

} // namespace LOTUSGB::PartyBlock
