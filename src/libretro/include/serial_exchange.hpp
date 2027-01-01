#pragma once

#include "serial_byte.hpp"
#include "serial_limits.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace LOTUSGB::Serial {

enum class Admission { Accepted, Ignored, Invalid };

// One session, one cursor. Pending always belongs to the cursor. Queue
// positions imply IDs, so neither replies nor queued bytes need a second ID.
class Exchange {
public:
    explicit Exchange(uint32_t first = 1) : id_(first) {}

    uint32_t id() const { return id_; }
    const std::optional<Byte> &pending() const { return pending_; }
    uint16_t remaining() const { return remaining_; }
    std::size_t size() const { return size_; }
    const Byte *front() const { return size_ ? &slot(id_) : nullptr; }

    // Latch before calling the transport. A reply requires a peer request.
    bool publish(Byte local) {
        if (pending_ || !usable(id_, local))
            return false;
        if (remaining_) {
            // The wire block already carries this sample. Latch only the
            // local hardware attempt, never publish a second wire byte.
            if (local.offer)
                return false;
            pending_ = local;
            return true;
        }
        if (local.kind == Kind::Reply && (!front() || front()->kind != Kind::Request))
            return false;
        if (size_ > 1 && local.offer && front()->offer)
            return false; // An ordinary successor already occupies the range.
        pending_ = local;
        return true;
    }

    Admission receive(uint32_t id, Byte peer) {
        if (!id || peer.kind == Kind::Block)
            return Admission::Invalid;
        if (id < id_)
            return Admission::Ignored;
        const auto offset = id - id_;
        if (offset < size_) {
            const auto &old = slot(id);
            return old.kind == peer.kind && old.value == peer.value && old.offer == peer.offer
                ? Admission::Ignored : Admission::Invalid;
        }
        if (offset != size_ || !usable(id, peer) || !matches(id, peer))
            return Admission::Invalid;
        // Only one request may follow the current byte and its entire
        // reserved block. A missing block cannot be skipped.
        const auto successor = remaining_ ? remaining_ : 1u + agreed();
        if ((remaining_ || offset) && offset != successor)
            return Admission::Invalid;
        slot(id) = peer;
        ++size_;
        return Admission::Accepted;
    }

    // The adapter checks phase and integrity. Reliable transport preserves
    // send order. The block must arrive before its successor request, though
    // it may arrive before the negotiating byte commits or the first clock.
    Admission receiveBlock(uint32_t start, const std::vector<uint8_t> &payload) {
        if (!start || payload.empty() || payload.size() > kMaxBlockBytes ||
            payload.size() > UINT32_MAX - start)
            return Admission::Invalid;
        if (blockStart_) {
            // Even the consumed prefix is still in the ring: only one
            // successor may be queued until the last block byte commits.
            const auto end = remaining_ ? id_ + remaining_ : id_ + 1 + agreed();
            if (start != blockStart_ || start + payload.size() != end)
                return Admission::Invalid;
            for (auto value : payload)
                if (slot(start++).value != value)
                    return Admission::Invalid;
            return Admission::Ignored;
        }
        const auto length = remaining_ ? remaining_ : agreed();
        if (payload.size() != length || size_ != (remaining_ ? 0u : 1u) ||
            start != id_ + size_)
            return Admission::Invalid;
        blockStart_ = start;
        for (auto value : payload) {
            slot(start++) = {Kind::Block, value};
            ++size_;
        }
        return Admission::Accepted;
    }

    bool ready() const {
        if (!pending_ || !front())
            return false;
        if (remaining_)
            return front()->kind == Kind::Block;
        return matches(id_, *front());
    }

    // Call only after hardware success, without intervening callbacks.
    // A stale completion must never consume the next queued byte.
    bool commit(uint32_t deliveredId) {
        if (deliveredId != id_ || !ready())
            return false;
        if (remaining_) {
            --remaining_;
            if (!remaining_)
                blockStart_ = 0;
        } else {
            remaining_ = agreed();
        }
        pending_.reset();
        --size_;
        ++id_;
        return true;
    }

private:
    static bool usable(uint32_t id, Byte byte) {
        // Reserve room for the next cursor even after the full offer.
        return id && byte.kind != Kind::Block && byte.offer <= kMaxBlockBytes &&
               id < UINT32_MAX - byte.offer;
    }

    bool matches(uint32_t id, Byte peer) const {
        return peer.kind == Kind::Request ||
               (peer.kind == Kind::Reply && id == id_ &&
                pending_ && pending_->kind == Kind::Request);
    }

    uint16_t agreed() const {
        return pending_ && front() ? std::min(pending_->offer, front()->offer) : 0;
    }

    // Negotiating byte + one complete block + one following request.
    Byte &slot(uint32_t id) { return queue_[id % queue_.size()]; }
    const Byte &slot(uint32_t id) const { return queue_[id % queue_.size()]; }
    std::array<Byte, kMaxBlockBytes + 2> queue_{};
    std::size_t size_ = 0;
    uint32_t id_;
    uint32_t blockStart_ = 0;
    uint16_t remaining_ = 0;
    std::optional<Byte> pending_;
};

} // namespace LOTUSGB::Serial
