#include "serial_exchange.hpp"
#include <cstdlib>
#include <iostream>

using namespace LOTUSGB::Serial;
using LOTUSGB::kMaxBlockBytes;
using Result = Admission;

#define CHECK(expr) do { if (!(expr)) { \
    std::cerr << "line " << __LINE__ << " failed: " #expr << '\n'; \
    std::exit(1); \
} } while (false)

void identityAndOrder() {
    Exchange e;
    const Byte request{Kind::Request, 1}, reply{Kind::Reply, 2};
    CHECK(!e.publish(reply));
    CHECK(e.receive(0, request) == Result::Invalid);
    CHECK(e.receive(1, reply) == Result::Invalid);
    CHECK(e.publish(request));
    CHECK(!e.publish({Kind::Request, 3}));
    CHECK(e.receive(2, request) == Result::Invalid);
    CHECK(e.receive(1, reply) == Result::Accepted);
    CHECK(e.receive(1, reply) == Result::Ignored);
    CHECK(e.receive(1, {Kind::Reply, 2, 1}) == Result::Invalid);
    CHECK(e.receive(1, {Kind::Reply, 3}) == Result::Invalid);
    CHECK(e.receive(1, {Kind::Request, 2}) == Result::Invalid);
    CHECK(e.receive(2, reply) == Result::Invalid);
    CHECK(e.receive(2, request) == Result::Accepted);
    CHECK(e.receive(3, request) == Result::Invalid);
    CHECK(!e.commit(2));
    CHECK(e.ready() && e.id() == 1 && e.pending()->value == 1 && e.size() == 2);
    CHECK(e.commit(1));
    CHECK(!e.pending() && !e.ready() && e.front()->value == 1);
    CHECK(e.receive(1, reply) == Result::Ignored);
    CHECK(e.publish(reply));
    CHECK(!e.commit(1) && e.commit(2));
    CHECK(e.id() == 3 && !e.front());
    CHECK(e.receive(3, request) == Result::Accepted);
    CHECK(e.publish(request) && e.commit(3));
}

void blockBoundary(bool early) {
    Exchange e;
    const Byte request{Kind::Request, 0, kMaxBlockBytes};
    std::vector<uint8_t> data(kMaxBlockBytes);
    for (std::size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<uint8_t>(i);
    CHECK(e.publish(request));
    CHECK(e.receiveBlock(2, data) == Result::Invalid);
    CHECK(e.receive(1, request) == Result::Accepted);
    CHECK(e.receive(2, request) == Result::Invalid);
    constexpr uint32_t next = 2 + kMaxBlockBytes;
    CHECK(e.receive(next, request) == Result::Invalid); // Block must arrive first.
    if (!early)
        CHECK(e.commit(1));
    CHECK(e.receive(next, request) == Result::Invalid);
    CHECK(e.receiveBlock(3, data) == Result::Invalid);
    CHECK(e.receiveBlock(2, {1}) == Result::Invalid);
    CHECK(e.receiveBlock(2, data) == Result::Accepted);
    CHECK(e.receiveBlock(2, data) == Result::Ignored);
    CHECK(e.receive(next, request) == Result::Accepted);
    CHECK(e.receive(next + 1, request) == Result::Invalid);
    if (early) {
        CHECK(e.size() == kMaxBlockBytes + 2);
        CHECK(e.commit(1));
    }
    CHECK(!e.publish(request));
    CHECK(e.receive(2, request) == Result::Invalid);
    for (uint32_t id = 2; id < next; ++id) {
        CHECK(!e.ready() && e.publish({Kind::Request, 0}));
        CHECK(e.ready() && e.front()->kind == Kind::Block);
        CHECK(e.front()->value == data[id - 2]);
        CHECK(e.commit(id));
        CHECK(!e.commit(id));
        if (id == 2 || id == next - 2) {
            CHECK(e.receiveBlock(2, data) == Result::Ignored);
            CHECK(e.receiveBlock(2, {data.front()}) == Result::Invalid);
            data.front() ^= 1;
            CHECK(e.receiveBlock(2, data) == Result::Invalid);
            data.front() ^= 1;
            CHECK(e.receiveBlock(3, {data.begin() + 1, data.end()}) == Result::Invalid);
        }
    }
    CHECK(e.size() == 1 && !e.ready());
    CHECK(e.publish({Kind::Reply, 0}) && e.commit(next));
    CHECK(!e.front());
}

void lengthsAndLimits() {
    Exchange e;
    CHECK(e.publish({Kind::Request, 1, 3}));
    CHECK(e.receive(1, {Kind::Reply, 2, 1}) == Result::Accepted);
    CHECK(e.receiveBlock(2, {1, 2, 3}) == Result::Invalid);
    CHECK(e.receiveBlock(2, {0}) == Result::Accepted);
    CHECK(e.commit(1) && e.publish({Kind::Reply, 1}) && e.commit(2));
    CHECK(e.publish({Kind::Request, 0, 1}));
    CHECK(e.receive(3, {Kind::Reply, 0}) == Result::Accepted);
    CHECK(e.receiveBlock(4, {0}) == Result::Invalid);
    CHECK(e.receive(4, {Kind::Request, 0}) == Result::Accepted);
    CHECK(e.commit(3));

    Exchange last(UINT32_MAX - 2);
    CHECK(!last.publish({Kind::Request, 0, 2}));
    CHECK(last.publish({Kind::Request, 0, 1}));
    CHECK(last.receive(last.id(), {Kind::Reply, 0, 2}) == Result::Invalid);
    CHECK(last.receive(last.id(), {Kind::Reply, 0, 1}) == Result::Accepted);
    CHECK(last.commit(UINT32_MAX - 2));
    CHECK(last.receiveBlock(UINT32_MAX - 1, {0}) == Result::Accepted);
    CHECK(last.publish({Kind::Request, 0}) && last.commit(UINT32_MAX - 1));
    CHECK(last.id() == UINT32_MAX);
    CHECK(!last.publish({Kind::Request, 0}));
    CHECK(last.receive(UINT32_MAX, {Kind::Request, 0}) == Result::Invalid);
}

int main() {
    constexpr uint64_t arm = 12345;
    static_assert(!externalByteDue(arm, arm - 1));
    static_assert(!externalByteDue(arm, arm + 4095));
    static_assert(externalByteDue(arm, arm + 4096));
    static_assert(externalByteDue(arm, arm + 4097));
    static_assert(!externalByteDue(arm + 1, arm + 4096));
    identityAndOrder();
    blockBoundary(true);
    blockBoundary(false);
    lengthsAndLimits();
    std::cout << "Serial exchange tests passed\n";
}
