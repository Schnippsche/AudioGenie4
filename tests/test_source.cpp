// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"

#include <array>
#include <cstddef>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

std::vector<std::byte> numbers(size_t n) {
    std::vector<std::byte> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<std::byte>(i & 0xFF);
    return v;
}

template <class F>
ag4::Failure failure_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x;
    }
    FAIL("no Failure was thrown");
    throw std::logic_error("unreachable");
}

// A source that fails the test when it is read: for the claims "refused before it reads".
class UnreadableSource final : public ag4::ByteSource {
public:
    explicit UnreadableSource(uint64_t size) : size_(size) {}
    uint64_t size() const override { return size_; }
    size_t read_at(uint64_t, std::span<std::byte>) const override {
        FAIL("the source was read");
        return 0;
    }

private:
    uint64_t size_;
};

}  // namespace

TEST_CASE("MemorySource: size and reads inside, at the end and behind the end") {
    const auto data = numbers(100);
    const ag4::MemorySource src(data);
    CHECK(src.size() == 100);

    std::array<std::byte, 10> buf{};
    CHECK(src.read_at(5, buf) == 10);
    CHECK(buf[0] == std::byte{5});
    CHECK(buf[9] == std::byte{14});

    CHECK(src.read_at(95, buf) == 5);   // short at the end, never more than exists
    CHECK(buf[4] == std::byte{99});
    CHECK(src.read_at(100, buf) == 0);  // exactly at the end
    CHECK(src.read_at(101, buf) == 0);  // behind the end
    CHECK(src.read_at(UINT64_MAX, buf) == 0);
    CHECK(src.read_at(0, std::span<std::byte>()) == 0);  // empty request
}

TEST_CASE("MemorySource: an empty source") {
    const ag4::MemorySource src{std::span<const std::byte>()};
    CHECK(src.size() == 0);
    std::array<std::byte, 4> buf{};
    CHECK(src.read_at(0, buf) == 0);
}

TEST_CASE("read_chunk: carries its absolute position and is shorter at the end") {
    const auto data = numbers(100);
    const ag4::MemorySource src(data);
    const ag4::Chunk a = ag4::read_chunk(src, 20, 10);
    CHECK(a.offset == 20);
    CHECK(a.data.size() == 10);
    CHECK(a.end() == 30);
    CHECK(a.data[0] == std::byte{20});

    const ag4::Chunk b = ag4::read_chunk(src, 90, 50);
    CHECK(b.data.size() == 10);
    CHECK(b.end() == 100);

    const ag4::Chunk c = ag4::read_chunk(src, 100, 5);
    CHECK(c.data.empty());
    CHECK(ag4::read_chunk(src, 5000, 5).data.empty());
}

TEST_CASE("read_chunk: allocates only what exists, whatever length is asked") {
    const auto data = numbers(16);
    const ag4::MemorySource src(data);
    // A hostile size field of 4 GiB must not allocate 4 GiB for a 16-byte source.
    const ag4::Chunk c = ag4::read_chunk(src, 0, static_cast<size_t>(1) << 30);
    CHECK(c.data.size() == 16);
    CHECK(c.data.capacity() < 1024);
}

TEST_CASE("read_exact: fills the buffer or throws Truncated with the position") {
    const auto data = numbers(100);
    const ag4::MemorySource src(data);
    std::array<std::byte, 10> buf{};
    ag4::read_exact(src, 90, buf);
    CHECK(buf[9] == std::byte{99});

    const ag4::Failure f = failure_of([&] { ag4::read_exact(src, 95, buf); });
    CHECK(f.status() == AG4_TRUNCATED);
    CHECK(f.position() == 95);
    CHECK(std::string(f.what()) == "unexpected end of data");
    CHECK_THROWS_AS(ag4::read_exact(src, 100, buf), ag4::Failure);
    CHECK_NOTHROW(ag4::read_exact(src, 100, std::span<std::byte>()));  // zero bytes are always there
}

TEST_CASE("read_bounded: the limit is checked first, then the range, then it allocates") {
    const auto data = numbers(100);
    const ag4::MemorySource src(data);
    const ag4::Chunk ok = ag4::read_bounded(src, 10, 20, "picture", 50);
    CHECK(ok.offset == 10);
    CHECK(ok.data.size() == 20);

    const ag4::Failure over = failure_of([&] { (void)ag4::read_bounded(src, 10, 51, "picture", 50); });
    CHECK(over.status() == AG4_LIMIT_EXCEEDED);
    CHECK(std::string(over.what()) == "picture of 51 exceeds the limit of 50");

    const ag4::Failure beyond = failure_of([&] { (void)ag4::read_bounded(src, 90, 20, "picture", 50); });
    CHECK(beyond.status() == AG4_TRUNCATED);
    CHECK(beyond.position() == 90);
    CHECK(std::string(beyond.what()) == "picture extends beyond the end of the data");

    // offset + length would wrap around: still refused, not read
    CHECK(failure_of([&] { (void)ag4::read_bounded(src, UINT64_MAX - 2, 10, "x", 50); }).status() == AG4_TRUNCATED);
    // a hostile size field far above the data: refused by the limit before any allocation
    CHECK(failure_of([&] { (void)ag4::read_bounded(src, 0, 1ull << 40, "x", 64ull << 20); }).status() == AG4_LIMIT_EXCEEDED);
    CHECK(ag4::read_bounded(src, 100, 0, "x", 50).data.empty());  // an empty range at the end
}

TEST_CASE("read_held: the checks of read_bounded first, then the hold, then the read; the hold lives with the chunk") {
    const auto data = numbers(100);
    const ag4::MemorySource src(data);
    ag4::Limits limits;
    limits.max_memory_per_handle = 40;
    ag4::Budget budget(limits);
    budget.memory.add(5);   // what the analysis keeps already

    {
        ag4::HeldChunk held = ag4::read_held(src, 10, 20, "picture", 50, budget);
        CHECK(held.chunk.offset == 10);
        CHECK(held.chunk.data.size() == 20);
        CHECK(held.chunk.data[0] == std::byte{10});
        CHECK(held.hold.bytes() == 20);
        CHECK(budget.memory.used() == 25);
        ag4::HeldChunk moved = std::move(held);   // the hold moves with the chunk
        CHECK(budget.memory.used() == 25);
    }
    CHECK(budget.memory.used() == 5);

    // the limit and the range are refused as read_bounded does, with the same messages, and charge nothing
    const ag4::Failure over = failure_of([&] { (void)ag4::read_held(src, 10, 51, "picture", 50, budget); });
    CHECK(over.status() == AG4_LIMIT_EXCEEDED);
    CHECK(std::string(over.what()) == "picture of 51 exceeds the limit of 50");
    const ag4::Failure beyond = failure_of([&] { (void)ag4::read_held(src, 90, 20, "picture", 50, budget); });
    CHECK(beyond.status() == AG4_TRUNCATED);
    CHECK(beyond.position() == 90);
    CHECK(std::string(beyond.what()) == "picture extends beyond the end of the data");
    CHECK(budget.memory.used() == 5);

    // an empty range at the end
    CHECK(ag4::read_held(src, 100, 0, "x", 50, budget).chunk.data.empty());
    CHECK(budget.memory.used() == 5);
}

TEST_CASE("read_held: a hold above the memory limit throws before the source is read or anything is allocated") {
    const UnreadableSource src(1ull << 40);
    ag4::Limits limits;
    limits.max_memory_per_handle = 1000;
    ag4::Budget budget(limits);
    budget.memory.add(10);
    const ag4::Failure f = failure_of([&] { (void)ag4::read_held(src, 0, 1ull << 39, "tag", 1ull << 40, budget); });
    CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    CHECK(budget.memory.used() == 10);
}

TEST_CASE("CountingSource: counts calls and bytes of the inner source, passes data through") {
    const auto data = numbers(100);
    const ag4::MemorySource mem(data);
    ag4::CountingSource src(mem);
    CHECK(src.size() == 100);
    std::array<std::byte, 10> buf{};
    CHECK(src.read_at(0, buf) == 10);
    CHECK(src.read_at(95, buf) == 5);
    CHECK(src.calls() == 2);
    CHECK(src.bytes() == 15);
    CHECK(buf[0] == std::byte{95});
    src.reset();
    CHECK(src.calls() == 0);
    CHECK(src.bytes() == 0);
}

TEST_CASE("CountingSource: counters are exact under concurrent reads") {
    const auto data = numbers(1000);
    const ag4::MemorySource mem(data);
    ag4::CountingSource src(mem);
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            std::array<std::byte, 10> buf{};
            for (int i = 0; i < 1000; ++i) (void)src.read_at(static_cast<uint64_t>(i % 900), buf);
        });
    }
    for (std::thread& th : threads) th.join();
    CHECK(src.calls() == 8000);
    CHECK(src.bytes() == 80000);
}
