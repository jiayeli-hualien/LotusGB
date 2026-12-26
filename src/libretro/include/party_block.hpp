#pragma once

// Party-phase block acceleration for Pokémon link play (prototype).
//
// Intentional hardware divergence: instead of exchanging the party-phase
// serial stream one byte per network round trip, a shadow clone of the
// local machine is fed its own outgoing bytes (mirror loopback) so it
// produces the whole outgoing stream locally. The stream is sent to the
// peer as one checksummed block packet and the peer digests it locally,
// fast-forwarding emulation while it does so. The guest-visible serial
// byte order and interrupt semantics are unchanged; only the timing and
// the network packetisation differ. See
// docs/gb-party-block-acceleration.md for the design and evidence.
//
// Scope: two pattern groups (Gen 2 and Gen 1 English releases). The
// detector is passive and bidirectional; acceleration is gated per
// cartridge and currently enabled for Pokémon Crystal only.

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

// Gen 1 party-phase segment lengths (detector/design only for now).
constexpr size_t kGen1SeedSegment = 17;
constexpr size_t kGen1PartySegment = 424;
constexpr size_t kGen1PatchSegment = 200;
constexpr size_t kGen1PhaseLength =
    kGen1SeedSegment + kGen1PartySegment + kGen1PatchSegment;

constexpr size_t kMaxBlockBytes = 2048;
constexpr uint8_t kPreambleByte = 0xFD;
constexpr uint8_t kMailPreambleByte = 0x20;

// Cartridge identity gate. The header title field is at 0x134; English
// Crystal carries "PM_CRYSTAL". Other Gen 2 English titles are recognised
// for the passive detector but do not enable clone acceleration yet.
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
        }
        if (value == 0x75) {
            ++outSync5_;
            outgoingSinceSync_ = 0;
        } else if (value == 0x76) {
            ++outSync6_;
            outgoingSinceSync_ = 0;
        }
        updateCandidate();
        if (state_ == State::Confirmed && value == kPreambleByte) {
            state_ = State::InPhase;
            phaseBytes_ = 1;
            return true;
        }
        if (state_ == State::InPhase) {
            ++phaseBytes_;
            if (phaseBytes_ > kGen2PhaseLength + 64 &&
                value >= 0x70 && value <= 0x7F) {
                state_ = State::Done;
            }
        }
        expireCandidate();
        return false;
    }

    void observeIncoming(uint8_t value) {
        if (value == 0x75) {
            ++inSync5_;
        } else if (value == 0x76) {
            ++inSync6_;
        }
        updateCandidate();
    }

    State state() const { return state_; }
    bool confirmed() const {
        return state_ == State::Confirmed || state_ == State::InPhase;
    }
    size_t phaseBytes() const { return phaseBytes_; }

    void reset() { *this = Gen2Detector{}; }

private:
    void updateCandidate() {
        if (state_ == State::Idle && outSync5_ >= 4 && inSync5_ >= 4) {
            state_ = State::SyncCandidate;
            bytesSinceCandidate_ = 0;
        }
        if (state_ == State::SyncCandidate && outSync6_ >= 4 &&
            inSync6_ >= 4) {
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
    unsigned outSync5_ = 0;
    unsigned inSync5_ = 0;
    unsigned outSync6_ = 0;
    unsigned inSync6_ = 0;
    unsigned bytesSinceCandidate_ = 0;
    unsigned outgoingSinceSync_ = 0;
    size_t phaseBytes_ = 0;
};

// Validate a clone-generated Gen 2 trade-centre stream. The clone is fed
// its own outgoing bytes, so synchronisation repeats collapse and the
// segment layout is canonical: preamble runs at fixed offsets and no
// no-data sentinel (0xFE) anywhere in the payload.
inline bool validateGen2CloneStream(const std::vector<uint8_t> &stream) {
    if (stream.size() != kGen2PhaseLength)
        return false;
    const auto runIs = [&stream](size_t offset, size_t length, uint8_t value) {
        for (size_t i = 0; i < length; ++i)
            if (stream[offset + i] != value)
                return false;
        return true;
    };
    if (!runIs(0, 7, kPreambleByte))
        return false;
    if (!runIs(kGen2RnSegment, 6, kPreambleByte))
        return false;
    if (!runIs(kGen2RnSegment + kGen2PartySegment, 3, kPreambleByte))
        return false;
    if (!runIs(kGen2RnSegment + kGen2PartySegment + kGen2PatchSegment, 5,
               kMailPreambleByte))
        return false;
    for (uint8_t value : stream)
        if (value == 0xFE)
            return false;
    return true;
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

// Parse a clone-collected Gen 2 stream into the canonical 1060-byte
// layout. Preamble run lengths vary with peer timing (the sender
// repeats its first byte while waiting for the peer preamble), so each
// segment is recognised by its preamble run followed by a fixed-size
// payload: RN 10, party 447, patch lists 197, mail 385. Returns the
// canonical stream, or nullopt when more bytes are needed or the
// layout does not match.
inline std::optional<std::vector<uint8_t>> canonicalizeGen2CloneStream(
    const std::vector<uint8_t> &collected) {
    const size_t start = findPhaseStart(collected);
    if (start >= collected.size())
        return std::nullopt;
    struct Segment {
        uint8_t preamble;
        size_t canonicalPreamble;
        size_t payload;
    };
    const Segment segments[] = {
        {kPreambleByte, 7, 10},
        {kPreambleByte, 6, 447},
        {kPreambleByte, 3, 197},
        {kMailPreambleByte, 5, 385},
    };
    // A payload may itself start with the preamble byte, so the run
    // length is ambiguous: backtrack over run lengths, preferring the
    // canonical preamble length, and require the next segment to start
    // with its own preamble.
    std::vector<uint8_t> out;
    out.reserve(kGen2PhaseLength);
    const std::function<bool(size_t, size_t)> parse =
        [&](size_t index, size_t pos) -> bool {
        if (index == 4)
            return out.size() == kGen2PhaseLength &&
                   validateGen2CloneStream(out);
        const Segment &segment = segments[index];
        size_t run = 0;
        while (pos + run < collected.size() &&
               collected[pos + run] == segment.preamble)
            ++run;
        if (run == 0)
            return false;
        std::vector<size_t> candidates;
        for (size_t length = 1; length <= run; ++length)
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

inline uint32_t fnv1a(const uint8_t *data, size_t size) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

// Block packet wire format (protocol v4, type 6):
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
