// Original synthetic NI guest driver; no game ROM, saves or captured game data.
// Protocol oracle: pokeemerald librfu_rfu.c's NI header/phase contracts, described
// in docs/gba-rfu-protocol.md. This is not execution of Nintendo's RFU library.
#include "gba_system.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using LOTUSGBA::GbaSystem;
using Bytes = std::vector<uint8_t>;
constexpr uint32_t DATA = 0x04000120, CONTROL = 0x04000128;
void require(bool value, const std::string &why) {
    if (!value) throw std::runtime_error(why);
}
std::vector<uint32_t> words(const Bytes &bytes) {
    std::vector<uint32_t> result((bytes.size() + 3) / 4, 0);
    for (size_t i = 0; i < bytes.size(); ++i)
        result[i / 4] |= uint32_t{bytes[i]} << ((i % 4) * 8);
    return result;
}
Bytes bytes(const std::vector<uint32_t> &input, size_t count) {
    require(count <= input.size() * 4, "receive metadata exceeds serial response");
    Bytes result;
    for (size_t i = 0; i < count; ++i)
        result.push_back(static_cast<uint8_t>(input[i / 4] >> ((i % 4) * 8)));
    return result;
}
struct Frame {
    unsigned state = 0, phase = 0, sequence = 0;
    bool ack = false;
    Bytes payload;
};
Bytes encode(const Frame &frame, bool parent) {
    require(frame.state <= 4 && frame.phase < 4 && frame.sequence < 4,
            "oracle header field outside range");
    const unsigned headerBytes = parent ? 3 : 2;
    require(frame.payload.size() <= (parent ? 127u : 31u), "oracle payload too big");
    uint32_t header = static_cast<uint32_t>(frame.payload.size());
    header |= frame.state << (parent ? 14 : 10);
    header |= unsigned(frame.ack) << (parent ? 13 : 9);
    header |= frame.phase << (parent ? 9 : 5);
    header |= frame.sequence << (parent ? 11 : 7);
    if (parent) header |= 1u << 18; // child slot zero
    Bytes result;
    for (unsigned i = 0; i < headerBytes; ++i)
        result.push_back(static_cast<uint8_t>(header >> (i * 8)));
    result.insert(result.end(), frame.payload.begin(), frame.payload.end());
    return result;
}
std::vector<Frame> decode(const Bytes &input, bool parent) {
    const size_t headerBytes = parent ? 3 : 2;
    std::vector<Frame> result;
    size_t offset = 0;
    while (offset + headerBytes <= input.size()) {
        uint32_t header = 0;
        for (size_t i = 0; i < headerBytes; ++i)
            header |= uint32_t{input[offset + i]} << (i * 8);
        const size_t count = header & (parent ? 127u : 31u);
        require(offset + headerBytes + count <= input.size(), "truncated NI frame");
        if (parent) require(((header >> 18) & 15) == 1, "wrong NI destination slot");
        Frame frame;
        frame.state = (header >> (parent ? 14 : 10)) & 15;
        frame.ack = ((header >> (parent ? 13 : 9)) & 1) != 0;
        frame.phase = (header >> (parent ? 9 : 5)) & 3;
        frame.sequence = (header >> (parent ? 11 : 7)) & 3;
        frame.payload.assign(input.begin() + static_cast<ptrdiff_t>(offset + headerBytes),
                             input.begin() + static_cast<ptrdiff_t>(offset + headerBytes + count));
        result.push_back(std::move(frame));
        offset += headerBytes + count;
    }
    // The one-byte parent idle prefix has no complete LLSF header.
    require(offset == input.size() || (offset == 0 && input.size() == 1),
            "unexpected trailing NI bytes");
    return result;
}
Bytes identity() {
    Bytes value(26);
    value[0] = 0x34; value[1] = 0x12; // synthetic permitted serial number
    for (size_t i = 2; i < value.size(); ++i)
        value[i] = static_cast<uint8_t>(0x40 + i);
    return value;
}
class Sender {
public:
    explicit Sender(Bytes value) : value_(std::move(value)) {}
    Frame next() {
        if (state_ == 1) return {1, 0, 1, false,
            {1, 12, 0, static_cast<uint8_t>(value_.size()), 0, 0, 0}};
        if (state_ == 3) return {3, 0, 0, false, {}};
        if (state_ == 0) return {0, 0, 1, false, {}};
        for (unsigned i = 0; i < 4; ++i) {
            const unsigned phase = nextPhase_++ % 4;
            if (offset_[phase] >= value_.size()) continue;
            const size_t end = std::min(offset_[phase] + 12, value_.size());
            return {2, phase, sequence_[phase], false,
                Bytes(value_.begin() + static_cast<ptrdiff_t>(offset_[phase]),
                      value_.begin() + static_cast<ptrdiff_t>(end))};
        }
        throw std::runtime_error("sender has no outstanding data but is not in END");
    }
    void acknowledge(const Frame &frame) {
        if (!frame.ack || !frame.payload.empty()) return;
        if (state_ == 1 && frame.state == 1 && frame.phase == 0 && frame.sequence == 1) {
            state_ = 2;
        } else if (state_ == 2 && frame.state == 2 &&
                   offset_[frame.phase] < value_.size() &&
                   frame.sequence == sequence_[frame.phase]) {
            offset_[frame.phase] += 48;
            sequence_[frame.phase] = (sequence_[frame.phase] + 1) & 3;
            if (std::all_of(offset_.begin(), offset_.end(),
                           [&](size_t at) { return at >= value_.size(); })) state_ = 3;
        } else if (state_ == 3 && frame.state == 3 && frame.phase == 0 && frame.sequence == 0) {
            state_ = 0;
        }
    }
    void accepted(const Frame &frame) { if (frame.state == 0) done = true; }
    unsigned state() const { return state_; }
    bool done = false;
private:
    Bytes value_;
    unsigned state_ = 1, nextPhase_ = 0;
    std::array<size_t, 4> offset_{{0, 12, 24, 36}};
    std::array<unsigned, 4> sequence_{{1, 1, 1, 1}};
};
class Receiver {
public:
    void receive(const Frame &frame) {
        require(!frame.ack, "child sent an unexpected NI ACK");
        if (frame.state == 1) {
            require(frame.phase == 0 && frame.sequence == 1 && frame.payload.size() == 7,
                    "invalid NI identity control frame");
            require(frame.payload[0] == 1 && frame.payload[1] == 12 && frame.payload[2] == 0,
                    "wrong NI identity data type/chunk size");
            const uint32_t length = uint32_t{frame.payload[3]} |
                (uint32_t{frame.payload[4]} << 8) | (uint32_t{frame.payload[5]} << 16) |
                (uint32_t{frame.payload[6]} << 24);
            require(length == 26, "wrong NI identity length");
            if (!started_) { content.assign(length, 0); copies.assign(length, 0); started_ = true; }
        } else if (frame.state == 2) {
            require(started_, "NI data arrived before control frame");
            const unsigned phase = frame.phase;
            if (frame.sequence == ((sequence_[phase] + 1) & 3)) {
                require(offset_[phase] + frame.payload.size() <= content.size(), "NI receive overflow");
                for (size_t i = 0; i < frame.payload.size(); ++i) {
                    content[offset_[phase] + i] = frame.payload[i];
                    ++copies[offset_[phase] + i];
                }
                offset_[phase] += 48;
                sequence_[phase] = frame.sequence;
            } else {
                require(frame.sequence == sequence_[phase], "out-of-order NI sequence");
                ++duplicates;
            }
        } else if (frame.state == 3) {
            require(std::all_of(copies.begin(), copies.end(), [](unsigned n) { return n == 1; }) &&
                    copies.size() == 26, "END before complete identity");
            end_ = true;
        } else if (frame.state == 0) {
            require(end_, "NULL before END");
            complete = true;
            accepted = content[0] == 0x34 && content[1] == 0x12;
            return;
        } else throw std::runtime_error("unexpected NI link state");
        reply = Frame{frame.state, frame.phase, frame.sequence, true, {}};
    }
    Bytes content;
    std::vector<unsigned> copies;
    std::optional<Frame> reply;
    unsigned duplicates = 0;
    bool complete = false, accepted = false;
private:
    bool started_ = false, end_ = false;
    std::array<size_t, 4> offset_{{0, 12, 24, 36}};
    std::array<unsigned, 4> sequence_{{0, 0, 0, 0}};
};
std::vector<uint8_t> probeRom() {
    std::vector<uint8_t> rom(0xC4, 0);
    const auto store = [&](size_t at, uint32_t word) {
        for (unsigned i = 0; i < 4; ++i) rom[at + i] = static_cast<uint8_t>(word >> (i * 8));
    };
    store(0, 0xEA00002E); store(0xC0, 0xEAFFFFFE);
    rom[0xAC] = 'B'; rom[0xAD] = 'P'; rom[0xAE] = 'E'; rom[0xAF] = 'E';
    return rom;
}
void step(GbaSystem &system) { require(system.runFrame().success, system.fault()); }
uint32_t transfer(GbaSystem &system, uint32_t word) {
    system.write32(DATA, word); system.write16(CONTROL, 0x5083); step(system);
    return system.read32(DATA);
}
void boot(GbaSystem &system) {
    system.write16(0x04000134, 0x8000); system.write16(0x04000134, 0x80A0);
    system.write16(0x04000134, 0x80A2); system.write16(0x04000134, 0x80A0);
    system.write16(CONTROL, 0x5003); system.write16(0x04000134, 0);
    const uint32_t input[] = {0x7FFF494E, 0xFFFF494E, 0xB6B1494E, 0xB6B1544E,
        0xABB1544E, 0xABB14E45, 0xB1BA4E45, 0xB1BA4F44, 0xB0BB4F44, 0xB0BB8001};
    const uint32_t output[] = {0, 0x494EB6B1, 0x494EB6B1, 0x544EB6B1,
        0x544EABB1, 0x4E45ABB1, 0x4E45B1BA, 0x4F44B1BA, 0x4F44B0BB, 0x8001B0BB};
    for (unsigned i = 0; i < 10; ++i) require(transfer(system, input[i]) == output[i], "adapter login failed");
}
struct Response { uint32_t ack; std::vector<uint32_t> payload; };
Response command(GbaSystem &system, uint8_t id, const std::vector<uint32_t> &payload = {}) {
    require(transfer(system, LOTUSGBA::makeGbaRfuCommandHeader(id,
        static_cast<uint8_t>(payload.size()))) == 0x80000000, "command header collided with event/response");
    for (uint32_t word : payload) require(transfer(system, word) == 0x80000000, "command payload collision");
    Response result{transfer(system, 0x80000000), {}};
    require((result.ack & 0xFFFF0000) == 0x99660000, "missing local command ACK");
    for (unsigned i = 0; i < ((result.ack >> 8) & 255); ++i)
        result.payload.push_back(transfer(system, 0x80000000));
    return result;
}
void arm(GbaSystem &system) {
    system.write16(CONTROL, 0x500B); system.write16(CONTROL, 0x5002);
    system.write32(DATA, 0x80000000); system.write16(CONTROL, 0x5082);
}
bool event(GbaSystem &system) {
    if (system.read16(CONTROL) & 0x80) return false;
    require(system.read32(DATA) == 0x99660028, "expected radio event 0x28");
    system.write16(CONTROL, 0x500A); system.write16(CONTROL, 0x5002);
    system.write32(DATA, 0x996600A8); system.write16(CONTROL, 0x5082); step(system);
    require(system.read32(DATA) == 0x80000000, "subsequent-transfer A8 failed");
    system.write16(CONTROL, 0x500A); system.write16(CONTROL, 0x5003);
    return true;
}
Bytes receive(GbaSystem &system, bool parent) {
    const auto result = command(system, 0x26);
    require((result.ack & 255) == 0xA6, "receive command rejected");
    if (result.payload.empty()) return {};
    const size_t count = parent ? ((result.payload[0] >> 8) & 31) : result.payload[0] & 127;
    return bytes(std::vector<uint32_t>(result.payload.begin() + 1, result.payload.end()), count);
}
struct Packet { unsigned due; uint32_t seq; uint8_t count; std::vector<uint32_t> data; };
struct Wire {
    unsigned delay = 0, creditDelay = 0, jitter = 0, now = 0, peak = 0, window = 1;
    std::deque<uint32_t> active;
    std::deque<std::pair<uint32_t, unsigned>> credits;
    bool occupied = false, creditPending = false;
    unsigned creditDue = 0;
    uint32_t inFlightSequence = 0;
    std::deque<Packet> packets;
    bool send(uint32_t seq, uint8_t count, const std::vector<uint32_t> &data) {
        if (window > 1) {
            if (active.size() >= window) return false;
            active.push_back(seq);
            const unsigned variation = jitter ? (seq * 7) % (jitter + 1) : 0;
            packets.push_back({now + delay + variation, seq, count, data});
            peak = std::max(peak, static_cast<unsigned>(active.size()));
            return true;
        }
        if (occupied) return false;
        occupied = true;
        inFlightSequence = seq;
        const unsigned variation = jitter ? (seq * 7) % (jitter + 1) : 0;
        packets.push_back({now + delay + variation, seq, count, data});
        peak = std::max(peak, static_cast<unsigned>(packets.size()));
        return true;
    }
    void accepted(uint32_t sequence) {
        if (window > 1) {
            const size_t pending = credits.size();
            require(pending < active.size() && active[pending] == sequence,
                    "duplicate or unordered window credit");
            credits.push_back({sequence, now + creditDelay});
            return;
        }
        require(occupied && !creditPending && sequence == inFlightSequence,
                "duplicate or mismatched transport admission ACK");
        creditPending = true;
        creditDue = now + creditDelay;
    }
    void tick(GbaSystem &destination, unsigned at) {
        now = at;
        while (!credits.empty() && credits.front().second <= now) {
            require(!active.empty() && active.front() == credits.front().first,
                    "window credit ownership changed");
            active.pop_front(); credits.pop_front();
        }
        if (creditPending && creditDue <= now) { occupied = false; creditPending = false; }
        if (packets.empty() || packets.front().due > now) return;
        const auto &p = packets.front();
        const auto result = destination.receiveRemoteRfuData(p.seq, p.count, p.data);
        if (result == GbaSystem::RfuDataReceiveResult::QueueFull) return;
        require(result == GbaSystem::RfuDataReceiveResult::Accepted, "wire sequence/admission failure");
        packets.pop_front();
    }
};
struct Scenario { unsigned down = 0, up = 0, credit = 0, jitter = 0, limit = 240;
    bool loseAck = false;
    unsigned parentPeriod = 1; };
class Pair {
public:
    std::unique_ptr<GbaSystem> parent{std::make_unique<GbaSystem>(probeRom())};
    std::unique_ptr<GbaSystem> child{std::make_unique<GbaSystem>(probeRom())};
    Wire down, up;
    unsigned events = 0, rejected = 0;
    explicit Pair(Scenario s) {
        down.delay = s.down; up.delay = s.up;
        down.creditDelay = up.creditDelay = s.credit;
        down.jitter = up.jitter = s.jitter;
        boot(*parent); boot(*child);
        parent->configureRemoteRfuLink(1, 2,
            [&](uint32_t seq, uint16_t id, const GbaSystem::RfuAdvertisement &value) {
                require(child->receiveRemoteRfuAdvertisement(seq, id, value), "parent advertisement failed");
            }, [](uint32_t, uint16_t, uint16_t) {},
            [&](uint32_t seq, uint8_t n, const std::vector<uint32_t> &value) { return down.send(seq, n, value); },
            [&](uint32_t seq) { up.accepted(seq); });
        child->configureRemoteRfuLink(2, 1,
            [&](uint32_t seq, uint16_t id, const GbaSystem::RfuAdvertisement &value) {
                require(parent->receiveRemoteRfuAdvertisement(seq, id, value), "child advertisement failed");
            }, [&](uint32_t seq, uint16_t source, uint16_t target) {
                require(parent->receiveRemoteRfuConnectionRequest(seq, source, target), "parent rejected connection");
                require(child->receiveRemoteRfuConnectionResult(seq, source, 0, true), "child rejected result");
            }, [&](uint32_t seq, uint8_t n, const std::vector<uint32_t> &value) { return up.send(seq, n, value); },
            [&](uint32_t seq) { down.accepted(seq); });
        for (auto *system : {parent.get(), child.get()})
            system->setRfuDiagnosticLogger([&](const std::string &line) {
                if (line.find("result=rejected") != std::string::npos) ++rejected;
            });
        require(command(*parent, 0x19).ack == 0x99660099, "parent search failed");
        require(command(*child, 0x1C).ack == 0x9966009C, "child search failed");
        require(command(*child, 0x1D).payload.front() == 1, "wrong parent candidate ID");
        require(command(*child, 0x1F, {1}).ack == 0x9966009F, "connect command rejected");
        require(command(*child, 0x21).ack == 0x996601A1, "connect finalization failed");
    }
    void exchange(const Scenario &scenario, const Bytes &value, bool shouldAccept = true) {
        Sender sender(value); Receiver receiver;
        require(command(*child, 0x27).ack == 0x996600A7, "initial clock change failed");
        arm(*child);
        bool lost = false;
        const uint64_t parentCycles = parent->emulatedCycles(), childCycles = child->emulatedCycles();
        for (unsigned tick = 0; tick < scenario.limit; ++tick) {
            down.now = up.now = tick;
            down.tick(*child, tick); up.tick(*parent, tick);
            step(*parent); step(*child);
            for (const auto &frame : decode(receive(*parent, true), false)) receiver.receive(frame);
            const Bytes tx = receiver.reply ? encode(*receiver.reply, true) : Bytes{};
            std::vector<uint32_t> parameters{tx.empty() ? 1u : static_cast<uint32_t>(tx.size())};
            const auto body = words(tx); parameters.insert(parameters.end(), body.begin(), body.end());
            if (tick % scenario.parentPeriod == 0) {
                // A pending async write is immutable, so an update issued
                // before transport admission is rejected as backpressure
                // rather than replacing it. Retry with the freshest NI
                // reply next period; rejection is not a completed send.
                const uint32_t ack = command(*parent, 0x24, parameters).ack;
                require(ack == 0x996600A4 || ack == 0x996601EE,
                        "parent NI retry/update neither accepted nor backpressured");
            }
            if (event(*child)) {
                ++events;
                for (const auto &ack : decode(receive(*child, false), true)) {
                    if (scenario.loseAck && !lost && ack.ack && ack.state == 2) { lost = true; continue; }
                    sender.acknowledge(ack);
                }
                if (!sender.done) {
                    const Frame frame = sender.next();
                    const auto encoded = encode(frame, false);
                    auto payload = words(encoded);
                    payload.insert(payload.begin(), static_cast<uint32_t>(encoded.size()) << 8);
                    require(command(*child, 0x25, payload).ack == 0x996600A5,
                            "child NI command ACK delayed or rejected");
                    sender.accepted(frame);
                } else require(command(*child, 0x27).ack == 0x996600A7, "final slave rearm failed");
                arm(*child);
            }
            require(down.peak <= 1 && up.peak <= 1, "transport storage grew without bound");
            if (receiver.complete && sender.done) {
                require(receiver.content == value, "identity bytes corrupted");
                require(receiver.accepted == shouldAccept, "serial acceptance mismatch");
                require(parent->emulatedCycles() > parentCycles && child->emulatedCycles() > childCycles,
                        "one guest CPU did not progress");
                if (scenario.loseAck) require(lost, "lost-ACK case never injected loss");
                std::cout << " ticks=" << tick + 1 << " events=" << events
                          << " duplicates=" << receiver.duplicates;
                return;
            }
        }
        throw std::runtime_error("NI identity timeout: events=" + std::to_string(events) +
            " sender_state=" + std::to_string(sender.state()) + " rejected=" + std::to_string(rejected));
    }
};
uint32_t adapterTransfer(GbaSystem &system, uint32_t word) {
    system.write16(CONTROL, 0x500A); system.write16(CONTROL, 0x5002);
    system.write32(DATA, word); system.write16(CONTROL, 0x5082); step(system);
    require((system.read16(CONTROL) & 0x80) == 0, "adapter body/ACK did not finish");
    return system.read32(DATA);
}
// Original guest-side model of the leader's completion/retry contract. This
// counts main-loop opportunities separately from real peer acknowledgements.
uint32_t finishParentEvent(GbaSystem &system, const std::function<void()> &afterHeader = {}) {
    require((system.read16(CONTROL) & 0x80) == 0, "parent event still pending");
    const uint32_t header = system.read32(DATA);
    require(header == 0x99660128 || header == 0x99660028, "invalid parent event header");
    if (afterHeader) afterHeader();
    const uint32_t mask = header == 0x99660128 ? adapterTransfer(system, 0x80000000) : 1;
    require(adapterTransfer(system, 0x996600A8) == 0x80000000, "parent A8 did not restore clock");
    system.write16(CONTROL, 0x500A); system.write16(CONTROL, 0x5003);
    return mask;
}
uint32_t parentPoll(GbaSystem &system, const std::function<void()> &afterHeader = {}) {
    arm(system); step(system);
    require((system.read16(CONTROL) & 0x80) == 0,
            "leader is still held waiting for the network reply");
    require(system.read32(DATA) == 0x99660128,
            "parent event must carry an explicit ACK mask, not implicit success");
    return finishParentEvent(system, afterHeader);
}
// Synthetic UNI command rows, no captured game payloads.
Bytes parentUni(uint16_t command, uint16_t argument = 0) {
    Bytes payload(70, 0);
    payload[0] = static_cast<uint8_t>(command); payload[1] = static_cast<uint8_t>(command >> 8);
    payload[2] = static_cast<uint8_t>(argument); payload[3] = static_cast<uint8_t>(argument >> 8);
    return encode({4, 0, 0, false, payload}, true);
}
std::vector<uint32_t> parentParameters(const Bytes &payload) {
    if (payload.empty()) return {1};
    auto value = words(payload); value.insert(value.begin(), static_cast<uint32_t>(payload.size()));
    return value;
}
Bytes blockInit(unsigned count) {
    Bytes payload(70, 0); payload[1] = 0x88;
    payload[2] = static_cast<uint8_t>(count); payload[4] = 0x80;
    return encode({4, 0, 0, false, payload}, true);
}
void asyncUplink() {
    Pair pair({5, 7, 2});
    pair.up.window = 2;
    const auto send = [&](uint32_t token) {
        return command(*pair.child, 0x24, {4u << 8, token}).ack;
    };
    require(send(0x12345678) == 0x996600A4, "async uplink rejected");
    require(pair.up.packets.size() == 1 && pair.down.packets.empty(),
            "child uplink still depends on a parent exchange");
    require(send(0x87654321) == 0x996600A4, "second async uplink rejected");
    require(pair.up.packets.size() == 2 && pair.up.packets.front().data == std::vector<uint32_t>{0x12345678},
            "async uplink snapshot mutated");
    pair.up.tick(*pair.parent, 7);
    require(receive(*pair.parent, true) == bytes({0x12345678}, 4), "unsolicited uplink lost");
    pair.up.tick(*pair.parent, 8);
    require(receive(*pair.parent, true) == bytes({0x87654321}, 4), "uplink sequence coupled to parent TX");
    require(pair.down.packets.empty(), "unsolicited uplink generated a synthetic parent reply");
}
void asyncCompletionAndPressure() {
    Pair pair({4, 6, 1});
    pair.down.window = 2;
    require(command(*pair.child, 0x27).ack == 0x996600A7, "async child clock failed"); arm(*pair.child);
    const std::vector<Bytes> frames{blockInit(2), parentUni(0x8900, 0x1234), parentUni(0x8901, 0x5678)};
    for (unsigned i = 0; i < 2; ++i) {
        require(command(*pair.parent, 0x25, parentParameters(frames[i])).ack == 0x996600A5,
                "async parent admission failed");
        require(parentPoll(*pair.parent) == 1, "local adapter completion held for WAN");
        require(receive(*pair.parent, true).empty(), "local completion fabricated peer data");
    }
    require(command(*pair.parent, 0x25, parentParameters(frames[2])).ack == 0x996600A5,
            "pending immutable write rejected");
    arm(*pair.parent); step(*pair.parent);
    require(pair.parent->read16(CONTROL) & 0x80, "unowned TX received local success");
    unsigned delivered = 0; bool completed = false;
    for (unsigned tick = 4; tick < 40; ++tick) {
        pair.down.now = pair.up.now = tick;
        pair.down.tick(*pair.child, tick); pair.up.tick(*pair.parent, tick);
        step(*pair.child); step(*pair.parent);
        if (event(*pair.child)) {
            require(delivered < frames.size() && receive(*pair.child, false) == frames[delivered++],
                    "async pressure lost or reordered a block fragment");
            require(command(*pair.child, 0x27).ack == 0x996600A7, "async child rearm failed"); arm(*pair.child);
        }
        if (!completed && !(pair.parent->read16(CONTROL) & 0x80)) {
            require(finishParentEvent(*pair.parent) == 1, "returned credit did not release local completion");
            completed = true;
        }
        if (delivered == frames.size() && completed) {
            require(pair.up.packets.empty(), "parent RX generated fake child payload");
            require(pair.down.peak == 2, "async transport exceeded bounded ownership"); return;
        }
    }
    throw std::runtime_error("async pressure did not recover");
}
void asyncReadinessBarrier() {
    Pair pair({4, 7, 1});
    pair.down.window = pair.up.window = 32;
    require(command(*pair.child, 0x27).ack == 0x996600A7, "barrier child clock failed"); arm(*pair.child);
    const std::vector<Bytes> frames{blockInit(2), parentUni(0x8900, 0x1234),
        parentUni(0x8901, 0x5678), parentUni(0x6600, 3)};
    for (const auto &frame : frames) {
        require(command(*pair.parent, 0x25, parentParameters(frame)).ack == 0x996600A5, "barrier send failed");
        require(parentPoll(*pair.parent) == 1, "adapter completion held application progress");
        require(receive(*pair.parent, true).empty(), "peer readiness invented before delivery");
    }
    unsigned received = 0; bool ready = false;
    Bytes readyPayload(14, 0); readyPayload[1] = 0x66; readyPayload[2] = 3;
    const Bytes peerReady = encode({4, 0, 0, false, readyPayload}, false);
    for (unsigned tick = 0; tick < 40; ++tick) {
        pair.down.now = pair.up.now = tick;
        pair.down.tick(*pair.child, tick); pair.up.tick(*pair.parent, tick);
        step(*pair.child); step(*pair.parent);
        if (event(*pair.child)) {
            require(received < frames.size() && receive(*pair.child, false) == frames[received++],
                    "barrier overtook block data");
            if (received == frames.size()) {
                auto tx = words(peerReady); tx.insert(tx.begin(), static_cast<uint32_t>(peerReady.size()) << 8);
                require(command(*pair.child, 0x25, tx).ack == 0x996600A5, "peer readiness send failed");
            } else require(command(*pair.child, 0x27).ack == 0x996600A7, "barrier child rearm failed");
            arm(*pair.child);
        }
        const auto rx = receive(*pair.parent, true);
        if (!rx.empty()) {
            require(received == frames.size() && rx == peerReady, "barrier completed without actual matching peer data");
            ready = true; break;
        }
    }
    require(ready, "application readiness never arrived");
    pair.parent->receiveRemoteRfuDisconnect();
    require(receive(*pair.parent, true).empty(), "barrier data leaked after disconnect");
}
void finishChildDisconnect(GbaSystem &child) {
    arm(child);
    step(child);
    require(child.read32(DATA) == 0x99660129, "missing disconnect header");
    require(adapterTransfer(child, 0x80000000) == 1, "wrong disconnect slot or reason");
    require(adapterTransfer(child, 0x996600A9) == 0x80000000, "disconnect ACK failed");
    child.write16(CONTROL, 0x500A);
    child.write16(CONTROL, 0x5003);
    require(command(child, 0x25, {4u << 8, 1}).ack == 0x996601EE,
            "disconnect allowed another handoff");
}
void parentDisconnectBeforeHandoff() {
    Pair pair({});
    auto &parent = *pair.parent;
    require(transfer(parent, 0x99660125) == 0x80000000 &&
            transfer(parent, 1) == 0x80000000, "parent TX failed");
    parent.receiveRemoteRfuDisconnect();
    require(transfer(parent, 0x80000000) == 0x996600A5, "parent A5 lost");
    arm(parent); step(parent);
    require(parent.read16(CONTROL) & 0x80, "A5 unexpectedly gave the adapter the clock");
    parent.write16(CONTROL, 0x5003);
    require(command(parent, 0x25, {1}).ack == 0x996601EE, "parent gained child handoff");
    require(command(parent, 0x27).ack == 0x996600A7, "clock change failed");
    arm(parent); step(parent);
    require(parent.read32(DATA) == 0x99660028, "unexpected parent disconnect");
}
void parentDisconnectDuringPoll() {
    for (bool beforeBody : {true, false}) {
        Pair pair({});
        auto &parent = *pair.parent;
        require(command(parent, 0x25, {1}).ack == 0x996600A5, "parent send failed");
        arm(parent); step(parent);
        require(parent.read32(DATA) == 0x99660128, "missing parent poll header");
        if (beforeBody) parent.receiveRemoteRfuDisconnect();
        require(adapterTransfer(parent, 0x80000000) == 1, "poll mask changed after header");
        if (!beforeBody) parent.receiveRemoteRfuDisconnect();
        require(adapterTransfer(parent, 0x996600A9) == 0xFFFFFFFF, "wrong A8 accepted");
        require(adapterTransfer(parent, 0x996600A8) == 0x80000000, "poll ACK lost");
        parent.write16(CONTROL, 0x500A); parent.write16(CONTROL, 0x5003);
        require(command(parent, 0x25, {1}).ack == 0x996601EE, "unexpected parent handoff");
        require(command(parent, 0x27).ack == 0x996600A7, "clock change failed");
        arm(parent); step(parent);
        require(parent.read32(DATA) == 0x99660028, "parent gained a deferred disconnect");
    }
}
void prematureClockTakeover(bool disconnect) {
    Pair pair({});
    pair.down.window = 2;
    auto &endpoint = disconnect ? *pair.child : *pair.parent;
    if (disconnect) {
        require(command(endpoint, 0x27).ack == 0x996600A7, "clock change failed");
        endpoint.receiveRemoteRfuDisconnect();
    } else {
        require(command(endpoint, 0x25, {1}).ack == 0x996600A5, "parent send failed");
    }
    arm(endpoint);
    step(endpoint);
    require(endpoint.read32(DATA) == (disconnect ? 0x99660129u : 0x99660128u),
            "missing event header");
    const auto rejectTakeover = [&] {
        endpoint.write16(CONTROL, 0x5003);
        const auto sent = pair.down.packets.size();
        require(command(endpoint, 0x27).ack == 0x996601EE, "premature clock change accepted");
        require(command(endpoint, 0x25, {disconnect ? 4u << 8 : 4u, 1}).ack == 0x996601EE,
                "premature send accepted");
        require(pair.down.packets.size() == sent, "rejected send emitted data");
        require(command(endpoint, 0x37).ack == 0x996601EE, "premature retry accepted");
    };
    rejectTakeover();
    require(adapterTransfer(endpoint, 0x80000000) == 1, "event body lost");
    rejectTakeover();
    require(adapterTransfer(endpoint, disconnect ? 0x996600A9 : 0x996600A8) == 0x80000000,
            "event ACK lost");
    endpoint.write16(CONTROL, 0x500A);
    endpoint.write16(CONTROL, 0x5003);
    if (disconnect) {
        require(command(endpoint, 0x27).ack == 0x996600A7, "legal handoff rejected");
        arm(endpoint);
        step(endpoint);
        require(event(endpoint), "disconnect repeated after handoff");
    } else {
        require(command(endpoint, 0x25, {4, 2}).ack == 0x996600A5, "legal send rejected");
        require(parentPoll(endpoint) == 1, "next parent poll failed");
        require(pair.down.packets.size() == 2, "unexpected parent send count");
    }
}

void duplicateDuringDisconnect() {
    for (bool isParent : {true, false}) {
        Pair pair({});
        auto &endpoint = isParent ? *pair.parent : *pair.child;
        require(command(endpoint, 0x27).ack == 0x996600A7, "clock change failed");
        endpoint.receiveRemoteRfuDisconnect();
        arm(endpoint); step(endpoint);
        require(endpoint.read32(DATA) == 0x99660129, "missing disconnect");
        endpoint.receiveRemoteRfuDisconnect();
        require(adapterTransfer(endpoint, 0x80000000) == 1, "disconnect body lost");
        endpoint.receiveRemoteRfuDisconnect();
        require(adapterTransfer(endpoint, 0x996600A8) == 0xFFFFFFFF, "wrong A9 accepted");
        require(adapterTransfer(endpoint, 0x996600A9) == 0x80000000, "disconnect ACK lost");
        endpoint.write16(CONTROL, 0x500A); endpoint.write16(CONTROL, 0x5003);
        require(command(endpoint, 0x27).ack == 0x996600A7, "rearm failed");
        arm(endpoint); step(endpoint);
        require(endpoint.read32(DATA) == 0x99660028, "duplicate disconnect replayed");
    }
}
void crossedConnections() {
    for (bool accepted : {true, false}) {
        Pair pair({});
        auto &endpoint = *pair.parent;
        endpoint.receiveRemoteRfuDisconnect();
        require(command(*pair.child, 0x1C).ack == 0x9966009C, "advertise failed");
        require(command(endpoint, 0x1F, {2}).ack == 0x9966009F, "outgoing request failed");
        require(endpoint.receiveRemoteRfuConnectionRequest(2, 2, 1), "incoming request lost");
        require(endpoint.receiveRemoteRfuConnectionResult(1, 1, 0, accepted), "late result lost");
        require(command(endpoint, 0x24, {4, 1}).ack == 0x996600A4, "crossed link lost");
        require(pair.down.packets.size() == 1 &&
                pair.down.packets.front().count == (accepted ? 0 : 4), "wrong role after result");
    }
}
void orderedChildDisconnect() {
    Pair pair({});
    auto &child = *pair.child;
    require(command(child, 0x27).ack == 0x996600A7, "initial handoff failed");
    pair.down.window = 2;
    for (unsigned seq : {1u, 2u}) {
        require(command(*pair.parent, 0x24, {4, seq}).ack == 0x996600A4, "TX failed");
        pair.down.tick(child, seq);
    }
    require(pair.down.packets.size() == 1, "expected deferral");
    child.queueRemoteRfuDisconnect(1);
    child.queueRemoteRfuDisconnect(1);
    for (unsigned seq : {1u, 2u}) {
        arm(child);
        step(child);
        require(event(child), "reset overtook data-ready");
        require(receive(child, false) == bytes({seq}, 4), "reset lost unread RX");
        require(command(child, 0x25, {4u << 8, 3}).ack == 0x996600A5, "rearm failed");
        require(pair.up.packets.empty(), "closing child sent an uplink");
        if (seq == 1) {
            pair.down.tick(child, 3);
            require(pair.down.packets.empty(), "deferred admission stalled");
            child.queueRemoteRfuDisconnect(1); // A duplicate cannot extend the prefix.
        }
    }
    finishChildDisconnect(child);
}

void orderedResetDuringRead() {
    Pair pair({});
    auto &child = *pair.child;
    using Result = GbaSystem::RfuDataReceiveResult;
    require(command(child, 0x27).ack == 0x996600A7, "initial handoff failed");
    require(command(*pair.parent, 0x24, {4, 7}).ack == 0x996600A4, "TX failed");
    pair.down.tick(child, 1);
    arm(child);
    step(child);
    require(event(child), "missing data-ready");
    require(transfer(child, 0x99660026) == 0x80000000 &&
            transfer(child, 0x80000000) == 0x996602A6, "RX header failed");
    child.queueRemoteRfuDisconnect(0);
    require(transfer(child, 0x80000000) == 4, "lost metadata");
    require(child.receiveRemoteRfuData(2, 4, {8}) == Result::QueueFull,
            "reset or later data overtook RX body");
    require(transfer(child, 0x80000000) == 7, "lost RX body");
    require(child.receiveRemoteRfuData(2, 4, {8}) == Result::DroppedDisconnected,
            "late data not retired after RX completion");
    require(command(child, 0x27).ack == 0x996600A7, "handoff failed");
    finishChildDisconnect(child);
}

void orderedParentFullQueue() {
    Pair pair({});
    auto &parent = *pair.parent;
    constexpr unsigned capacity = LOTUSGBA::GbaRfuDataChannel::MAX_QUEUED_MESSAGES;
    pair.up.window = capacity;
    for (unsigned seq = 1; seq <= capacity + 2; ++seq) {
        require(command(*pair.child, 0x24, {4u << 8, seq}).ack == 0x996600A4,
                "child send failed");
        pair.up.tick(parent, seq);
    }
    require(pair.up.packets.size() == 2 && pair.up.packets.front().seq == capacity + 1,
            "full parent queue admitted an extra packet");
    parent.queueRemoteRfuDisconnect(pair.up.packets.size());
    for (unsigned seq = 1; seq <= capacity + 2; ++seq) {
        require(receive(parent, true) == bytes({seq}, 4), "parent drain lost or reordered RX");
        pair.up.tick(parent, capacity + 2 + seq);
    }
    require(pair.up.packets.empty() && pair.up.active.empty(), "unretired uplink credit");
    require(command(parent, 0x25, {1}).ack == 0x996601EE, "parent stayed connected");
}

void orderedParentDisconnect() {
    Pair pair({});
    auto &parent = *pair.parent;
    require(command(*pair.child, 0x24, {4u << 8, 7}).ack == 0x996600A4, "uplink failed");
    pair.up.tick(parent, 1);
    parent.queueRemoteRfuDisconnect(0);
    require(command(parent, 0x25, {1}).ack == 0x996600A5, "last parent poll failed");
    require(parentPoll(parent) == 1 && pair.down.packets.empty(), "poll sent after reset");
    require(receive(parent, true) == bytes({7}, 4), "last uplink lost");
    require(command(parent, 0x25, {1}).ack == 0x996601EE, "parent stayed connected");
}

void orderedDisconnectAbort() {
    for (bool local : {true, false}) {
        Pair pair({});
        auto &child = *pair.child;
        auto &parent = *pair.parent;
        pair.down.window = 2;
        for (unsigned seq : {1u, 2u}) {
            require(command(parent, 0x24, {4, seq}).ack == 0x996600A4, "send failed");
            pair.down.tick(child, seq);
        }
        require(pair.down.packets.size() == 1, "expected deferred RX");
        child.queueRemoteRfuDisconnect(1);
        if (local) {
            require(command(child, 0x30, {1}).ack == 0x996600B0, "local disconnect failed");
        } else {
            for (unsigned i = 0; i < 90; ++i) {
                child.queueRemoteRfuDisconnect(1);
                step(child);
            }
            require(command(child, 0x27).ack == 0x996600A7, "timeout handoff failed");
            finishChildDisconnect(child);
        }
        require(child.receiveRemoteRfuData(2, 4, {2}) ==
                GbaSystem::RfuDataReceiveResult::DroppedDisconnected, "stale sequence lost");
        pair.down.accepted(2); // Frontend returns credit for a disconnected drop.
        pair.down.packets.pop_front();
        pair.down.tick(child, 3);
        require(pair.down.active.empty(), "credit leak");
        require(receive(child, false).empty(), "aborted RX survived reset");
        parent.receiveRemoteRfuDisconnect();
        require(command(parent, 0x19).ack == 0x99660099, "new advertisement failed");
        require(command(child, 0x1F, {1}).ack == 0x9966009F, "reconnect failed");
        require(receive(child, false).empty(), "old RX crossed reconnect");
        require(command(parent, 0x24, {4, 3}).ack == 0x996600A4, "new TX failed");
        pair.down.tick(child, 4);
        require(receive(child, false) == bytes({3}, 4), "reconnect sequence broken");
    }
}

void childDuplicateDisconnect() {
    Pair pair({});
    auto &child = *pair.child;
    require(command(child, 0x27).ack == 0x996600A7, "child clock change failed");
    require(command(*pair.parent, 0x24, {4, 1}).ack == 0x996600A4, "parent TX failed");
    pair.down.tick(child, 1);
    // The 0x28 header has not started. Peer loss supersedes queued data.
    child.receiveRemoteRfuDisconnect();
    child.receiveRemoteRfuDisconnect();
    finishChildDisconnect(child);
    require(receive(child, false).empty(), "stale data after peer loss");
}

void childDisconnectDuringEventAck() {
    Pair pair({});
    auto &child = *pair.child;
    require(command(child, 0x27).ack == 0x996600A7, "child clock change failed");
    arm(child);
    require(command(*pair.parent, 0x24, {4, 1}).ack == 0x996600A4, "parent TX failed");
    pair.down.tick(child, 1);
    step(child);
    require(child.read32(DATA) == 0x99660028, "missing data-ready header");
    child.receiveRemoteRfuDisconnect();
    require(event(child), "disconnect interrupted A8");
    require(command(child, 0x25, {4u << 8, 1}).ack == 0x996600A5,
            "disconnect during A8 wait lost the next handoff");
    require(pair.up.packets.empty(), "disconnected child sent data");
    finishChildDisconnect(child);
}

void childRepeatedLossAcrossHandoff() {
    Pair pair({});
    auto &child = *pair.child;
    require(command(child, 0x27).ack == 0x996600A7, "child clock change failed");
    arm(child);
    require(command(*pair.parent, 0x24, {4, 1}).ack == 0x996600A4, "parent TX failed");
    pair.down.tick(child, 1);
    step(child);
    require(child.read32(DATA) == 0x99660028, "missing data-ready header");

    // The same loss spans the old event, the local handoff and the next turn.
    child.receiveRemoteRfuDisconnect();
    child.receiveRemoteRfuDisconnect();
    require(event(child), "repeated loss interrupted A8");
    require(transfer(child, 0x99660225) == 0x80000000 &&
            transfer(child, 4u << 8) == 0x80000000 &&
            transfer(child, 1) == 0x80000000, "handoff request failed");
    child.receiveRemoteRfuDisconnect();
    require(transfer(child, 0x80000000) == 0x996600A5, "duplicate reset lost A5");
    child.receiveRemoteRfuDisconnect();
    require(pair.up.packets.empty(), "handoff sent data after peer loss");
    finishChildDisconnect(child);

    require(command(child, 0x27).ack == 0x996600A7, "rearm failed");
    arm(child);
    step(child);
    require(child.read32(DATA) == 0x99660028, "disconnect replayed after A9");
}

void childDisconnectDuringHandoff() {
    for (bool beforeRequest : {true, false}) {
        Pair pair({});
        auto &child = *pair.child;
        receive(child, false);
        if (beforeRequest) {
            child.receiveRemoteRfuDisconnect();
            require(command(child, 0x24, {4u << 8, 1}).ack == 0x996601EE,
                    "disconnected child accepted plain TX");
            require(command(child, 0x25, {4u << 8}).ack == 0x996601EE,
                    "truncated TX switched clocks");
        }
        require(transfer(child, 0x99660225) == 0x80000000 &&
                transfer(child, 4u << 8) == 0x80000000 &&
                transfer(child, 1) == 0x80000000, "child TX request failed");
        if (!beforeRequest)
            child.receiveRemoteRfuDisconnect(); // After submission, before A5.
        require(transfer(child, 0x80000000) == 0x996600A5, "lost clock handoff");
        require(pair.up.packets.size() == (beforeRequest ? 0u : 1u),
                "disconnect sent or replayed an uplink");
        finishChildDisconnect(child);
    }
}
void childReconnectClearsDisconnect() {
    Pair pair({});
    auto &child = *pair.child;
    child.receiveRemoteRfuDisconnect();
    pair.parent->receiveRemoteRfuDisconnect();
    // Reconnect without issuing another 0x1C on the child.
    require(command(*pair.parent, 0x19).ack == 0x99660099, "new advertisement failed");
    require(command(child, 0x1F, {1}).ack == 0x9966009F, "reconnect failed");
    require(command(child, 0x25, {4u << 8, 1}).ack == 0x996600A5 &&
            pair.up.packets.size() == 1, "stale disconnect swallowed new uplink");
    arm(child);
    step(child);
    require(child.read16(CONTROL) & 0x80, "stale disconnect reached new session");
}

void childDisconnectLifetime() {
    Pair pair({});
    auto &child = *pair.child;
    child.receiveRemoteRfuDisconnect();
    require(command(child, 0x27).ack == 0x996600A7, "clock change rejected");
    finishChildDisconnect(child);

    for (uint8_t id : std::array<uint8_t, 4>{0x10, 0x19, 0x1C, 0x3D}) {
        Pair fresh({});
        auto &endpoint = *fresh.child;
        endpoint.receiveRemoteRfuDisconnect();
        require(command(endpoint, id).ack == (0x99660080u | id), "restart failed");
        require(command(endpoint, 0x25, {4u << 8, 1}).ack == 0x996601EE,
                "stale disconnect survived reset, search or stop");
        require(fresh.up.packets.empty(), "stale uplink after restart");
    }
}
void asyncPump() {
    Pair pair({});
    require(command(*pair.child, 0x24, {4u << 8, 0x12345678}).ack == 0x996600A4,
            "pump uplink admission failed");
    unsigned polls = 0;
    pair.parent->setRemoteRfuEventPump([&] {
        if (++polls == 2)
            pair.up.tick(*pair.parent, 1);
    });
    step(*pair.parent);
    require(polls >= 2 && polls <= 9, "RFU receive is still polled only at frontend frame boundaries");
    pair.parent->setRemoteRfuEventPump({});
    require(receive(*pair.parent, true) == bytes({0x12345678}, 4), "in-frame packet was not published");
}
void pumpTimerBoundary() {
    Pair pair({});
    auto &system = *pair.parent;
    const auto start = system.emulatedCycles();
    constexpr auto period = GbaSystem::CYCLES_PER_FRAME / 8;
    unsigned polls = 0;
    system.setRemoteRfuEventPump([&] {
        const auto elapsed = system.emulatedCycles() - start;
        const auto target = polls * period;
        require(elapsed >= target && elapsed < target + 32,
                "pump missed the instruction crossing its checkpoint");
        if (polls == 0) {
            system.write16(0x04000100, 0);
            system.write16(0x04000102, 0x80);
        } else {
            require(system.read16(0x04000100) == static_cast<uint16_t>(elapsed),
                    "pump observed stale timer cycles");
        }
        ++polls;
    });
    step(system);
    require(polls == 8, "uninterrupted RFU frame lost a pump");
}
void asyncPumpDisconnect() {
    Pair pair({});
    unsigned polls = 0;
    pair.parent->setRemoteRfuEventPump([&] {
        ++polls; pair.parent->setRemoteRfuEventPump({}); pair.parent->receiveRemoteRfuDisconnect();
    });
    step(*pair.parent); step(*pair.parent);
    require(polls == 1, "disconnect left a live or reentrant network pump");
}
void oracleCheck() {
    Sender sender(identity()); Receiver receiver;
    require(words(encode(sender.next(), false)).front() == 0x0C010487, "control frame golden word mismatch");
    receiver.receive(sender.next());
    require(words(encode(*receiver.reply, true)).front() == 0x00046800, "NI START ACK golden word mismatch");
    sender.acknowledge({1, 0, 2, true, {}});
    require(sender.state() == 1, "wrong NI ACK advanced sender");
    sender.acknowledge(*receiver.reply);
    Frame first = sender.next(); receiver.receive(first); receiver.receive(first);
    require(receiver.duplicates == 1, "duplicate data not recognized");
    sender.acknowledge(*receiver.reply);
    for (unsigned round = 0; round < 20 && !receiver.complete; ++round) {
        const Frame frame = sender.next(); receiver.receive(frame);
        if (receiver.reply) sender.acknowledge(*receiver.reply);
        sender.accepted(frame);
    }
    require(receiver.complete && receiver.accepted && sender.done, "oracle identity did not complete");
    require(receiver.content == identity(), "oracle bytes mismatch");
    require(std::all_of(receiver.copies.begin(), receiver.copies.end(), [](unsigned n) { return n == 1; }),
            "duplicate wrote identity bytes twice");
}
}
int main(int argc, char **argv) {
    const std::string filter = argc > 1 ? argv[1] : "";
    unsigned failed = 0, executed = 0;
    const auto run = [&](const std::string &name, const std::function<void()> &test) {
        if (!filter.empty() && name != filter) return;
        ++executed;
        try { test(); std::cout << " PASS " << name << '\n'; }
        catch (const std::exception &e) { ++failed; std::cout << " FAIL " << name << ": " << e.what() << '\n'; }
    };
    run("oracle", oracleCheck);
    run("async_uplink", asyncUplink);
    run("async_local_completion", asyncCompletionAndPressure);
    run("async_readiness_barrier", asyncReadinessBarrier);
    run("parent_disconnect_handoff", parentDisconnectBeforeHandoff);
    run("parent_disconnect_poll", parentDisconnectDuringPoll);
    run("takeover_data", [] { prematureClockTakeover(false); });
    run("takeover_disconnect", [] { prematureClockTakeover(true); });
    run("duplicate_during_disconnect", duplicateDuringDisconnect);
    run("crossed_connections", crossedConnections);
    run("ordered_reset_during_read", orderedResetDuringRead);
    run("ordered_disconnect_abort", orderedDisconnectAbort);
    run("ordered_parent_full_queue", orderedParentFullQueue);
    run("ordered_parent_disconnect", orderedParentDisconnect);
    run("ordered_child_disconnect", orderedChildDisconnect);
    run("child_duplicate_disconnect", childDuplicateDisconnect);
    run("child_disconnect_event_ack", childDisconnectDuringEventAck);
    run("child_reconnect", childReconnectClearsDisconnect);
    run("child_repeated_loss_across_handoff", childRepeatedLossAcrossHandoff);
    run("child_disconnect_handoff", childDisconnectDuringHandoff);
    run("child_disconnect_lifetime", childDisconnectLifetime);
    run("async_receive_pump", asyncPump);
    run("pump_timer_boundary", pumpTimerBoundary);
    run("async_pump_disconnect", asyncPumpDisconnect);
    run("async_ni_identity", [] {
        const Scenario s{1, 2, 1, 0, 480, false, 8};
        Pair pair(s); pair.exchange(s, identity());
    });
    run("async_ni_lost_ack", [] {
        const Scenario s{1, 2, 1, 0, 480, true, 8};
        Pair pair(s); pair.exchange(s, identity());
    });
    run("system_config_length", [] {
        auto system = std::make_unique<GbaSystem>(probeRom());
        boot(*system);
        require(command(*system, 0x17).ack == 0x996601EE, "empty system config accepted");
        require(command(*system, 0x17, {1, 2}).ack == 0x996601EE, "long system config accepted");
        require(command(*system, 0x17, {0x12345678}).ack == 0x99660097,
                "single-word system config rejected after invalid lengths");
    });
    run("connection_identity", [] {
        Pair pair({});
        const auto status = command(*pair.child, 0x20);
        require(status.payload == std::vector<uint32_t>{2}, "child own adapter ID must be 2, not parent ID");
    });
    run("wrong_serial", [] { Scenario s; s.parentPeriod = 4; Pair pair(s); auto value = identity(); value[0] = 0xFF; pair.exchange(s, value, false); });
    run("bounded_timeout", [] {
        const Scenario s{1000, 1000, 0, 0, 40, false, 4};
        Pair pair(s);
        bool timedOut = false;
        try { pair.exchange(s, identity()); }
        catch (const std::runtime_error &e) {
            const std::string reason = e.what();
            if (reason.find("NI identity timeout:") != 0) throw;
            timedOut = true;
        }
        require(timedOut, "unreachable peer falsely completed identity exchange");
    });
    if (executed == 0) { std::cerr << "unknown test filter\n"; return 2; }
    std::cout << "NI tests: " << executed - failed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
