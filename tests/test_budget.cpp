// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/limits.hpp"

#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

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

}  // namespace

TEST_CASE("Counter: up to the limit passes, one more throws with the configured status, state unchanged") {
    ag4::Counter c(100, AG4_WORK_BUDGET_EXCEEDED, "bytes scanned");
    c.add(60);
    c.add(40);
    CHECK(c.used() == 100);
    const ag4::Failure f = failure_of([&] { c.add(1); });
    CHECK(f.status() == AG4_WORK_BUDGET_EXCEEDED);
    CHECK(std::string(f.what()) == "bytes scanned exceeds the limit of 100");
    CHECK(c.used() == 100);
}

TEST_CASE("Counter: a charge that would wrap the counter is refused") {
    ag4::Counter c(std::numeric_limits<uint64_t>::max(), AG4_LIMIT_EXCEEDED, "items");
    c.add(std::numeric_limits<uint64_t>::max() - 1);
    CHECK_THROWS_AS(c.add(2), ag4::Failure);
    CHECK(c.used() == std::numeric_limits<uint64_t>::max() - 1);
}

TEST_CASE("Counter: reset starts again") {
    ag4::Counter c(10, AG4_WORK_BUDGET_EXCEEDED, "x");
    c.add(10);
    c.reset();
    CHECK(c.used() == 0);
    CHECK_NOTHROW(c.add(10));
}

TEST_CASE("Depth: the limit is reached exactly, leaving a scope frees the level") {
    ag4::Depth depth(3, "nesting depth");
    {
        auto a = depth.enter();
        auto b = depth.enter();
        auto c = depth.enter();
        CHECK(depth.depth() == 3);
        const ag4::Failure f = failure_of([&] { (void)depth.enter(); });
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
        CHECK(std::string(f.what()) == "nesting depth exceeds the limit of 3");
        CHECK(depth.depth() == 3);  // the failed enter changed nothing
    }
    CHECK(depth.depth() == 0);
    CHECK_NOTHROW((void)depth.enter());
}

TEST_CASE("Depth: a scope that is moved leaves its level exactly once") {
    ag4::Depth depth(2, "d");
    {
        auto a = depth.enter();
        auto b = std::move(a);
        CHECK(depth.depth() == 1);
    }
    CHECK(depth.depth() == 0);
}

TEST_CASE("Depth: the scope unwinds when an exception passes through") {
    ag4::Depth depth(5, "d");
    try {
        auto s = depth.enter();
        throw std::runtime_error("x");
    } catch (const std::runtime_error&) {
    }
    CHECK(depth.depth() == 0);
}

TEST_CASE("Budget: scanning without finding a structure ends after max_scan_without_structure (lesson L11)") {
    ag4::Limits limits;  // 1 MiB without structure, 16 MiB in total
    ag4::Budget budget(limits);
    budget.scanned(limits.max_scan_without_structure);
    const ag4::Failure f = failure_of([&] { budget.scanned(1); });
    CHECK(f.status() == AG4_WORK_BUDGET_EXCEEDED);
    CHECK(std::string(f.what()).find("without a structure") != std::string::npos);
}

TEST_CASE("Budget: finding a structure restarts the unstructured count, the total budget still ends the analysis") {
    ag4::Limits limits;
    ag4::Budget budget(limits);
    const uint64_t step = limits.max_scan_without_structure;  // 1 MiB
    for (uint64_t done = 0; done < limits.max_scan_bytes_per_analysis; done += step) {
        budget.scanned(step);
        budget.structure_found();
    }
    CHECK(budget.scan_bytes.used() == limits.max_scan_bytes_per_analysis);
    const ag4::Failure f = failure_of([&] { budget.scanned(1); });
    CHECK(f.status() == AG4_WORK_BUDGET_EXCEEDED);
    CHECK(std::string(f.what()).find("bytes scanned exceeds") != std::string::npos);
}

TEST_CASE("Budget: statuses of the individual counters follow the limits/budgets split") {
    ag4::Limits limits;
    limits.max_mp4_sample_ranges = 2;
    limits.max_ogg_pages = 2;
    limits.max_chapter_nodes = 2;
    limits.max_nesting_depth = 1;
    ag4::Budget budget(limits);

    budget.mp4_sample_ranges.add(2);
    CHECK(failure_of([&] { budget.mp4_sample_ranges.add(1); }).status() == AG4_WORK_BUDGET_EXCEEDED);
    budget.ogg_pages.add(2);
    CHECK(failure_of([&] { budget.ogg_pages.add(1); }).status() == AG4_WORK_BUDGET_EXCEEDED);
    budget.chapter_nodes.add(2);
    CHECK(failure_of([&] { budget.chapter_nodes.add(1); }).status() == AG4_LIMIT_EXCEEDED);
    auto s = budget.nesting.enter();
    CHECK(failure_of([&] { (void)budget.nesting.enter(); }).status() == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("Budget: two budgets are independent (no shared state)") {
    ag4::Limits limits;
    ag4::Budget a(limits);
    ag4::Budget b(limits);
    a.scanned(1000);
    CHECK(b.scan_bytes.used() == 0);
}

TEST_CASE("Budget: the memory counter has MaxMemoryPerHandle as its limit and fails with LimitExceeded") {
    CHECK(ag4::Budget(ag4::Limits{}).memory.limit() == ag4::Limits{}.max_memory_per_handle);
    ag4::Limits l;
    l.max_memory_per_handle = 1000;
    ag4::Budget b(l);
    b.memory.add(999);
    b.memory.add(1);   // exactly the limit
    CHECK(b.memory.used() == 1000);
    const ag4::Failure f = failure_of([&] { b.memory.add(1); });
    CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    CHECK(std::string(f.what()) == "the memory of the analysis exceeds the limit of 1000");
    CHECK(b.memory.used() == 1000);
}

TEST_CASE("memory_bytes: twice the size of each object, saturating") {
    CHECK(ag4::memory_bytes<uint64_t>() == 16);
    CHECK(ag4::memory_bytes<uint64_t>(10) == 160);
    CHECK(ag4::memory_bytes<uint64_t>(0) == 0);
    CHECK(ag4::memory_bytes<char>(std::numeric_limits<uint64_t>::max() / 2) == std::numeric_limits<uint64_t>::max() - 1);
    CHECK(ag4::memory_bytes<char>(std::numeric_limits<uint64_t>::max() / 2 + 1) == std::numeric_limits<uint64_t>::max());
    CHECK(ag4::memory_bytes<uint64_t>(std::numeric_limits<uint64_t>::max()) == std::numeric_limits<uint64_t>::max());
}

TEST_CASE("Counter: release gives bytes back, never more than were charged") {
    ag4::Counter c(100, AG4_LIMIT_EXCEEDED, "memory");
    c.add(60);
    c.release(10);
    CHECK(c.used() == 50);
    CHECK_NOTHROW(c.add(50));   // the released bytes can be charged again
    c.release(30);
    c.release(1000);            // more than used: the counter stops at zero
    CHECK(c.used() == 0);
}

TEST_CASE("MemoryHold: the destructor gives the bytes back") {
    ag4::Counter c(100, AG4_LIMIT_EXCEEDED, "memory");
    c.add(10);
    {
        ag4::MemoryHold hold(c, 40);
        CHECK(hold.bytes() == 40);
        CHECK(c.used() == 50);
    }
    CHECK(c.used() == 10);
}

TEST_CASE("MemoryHold: a hold above the limit throws and leaves the counter unchanged") {
    ag4::Counter c(100, AG4_LIMIT_EXCEEDED, "memory");
    c.add(70);
    const ag4::Failure f = failure_of([&] { ag4::MemoryHold hold(c, 31); });
    CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    CHECK(c.used() == 70);
    {
        ag4::MemoryHold hold(c, 30);   // exactly up to the limit
        CHECK(c.used() == 100);
    }
    CHECK(c.used() == 70);
}

TEST_CASE("MemoryHold: a moved hold gives the bytes back once") {
    ag4::Counter c(100, AG4_LIMIT_EXCEEDED, "memory");
    {
        ag4::MemoryHold a(c, 40);
        ag4::MemoryHold b(std::move(a));
        CHECK(a.bytes() == 0);
        CHECK(b.bytes() == 40);
        CHECK(c.used() == 40);
        ag4::MemoryHold d;
        d = std::move(b);
        CHECK(b.bytes() == 0);
        CHECK(d.bytes() == 40);
        CHECK(c.used() == 40);
    }
    CHECK(c.used() == 0);

    ag4::MemoryHold x(c, 10);
    ag4::MemoryHold y(c, 20);
    CHECK(c.used() == 30);
    y = std::move(x);   // the target gives its own bytes back first
    CHECK(c.used() == 10);
    ag4::MemoryHold& same = y;   // (through a reference: the compilers warn about a visible self-move)
    y = std::move(same);   // self-move assignment changes nothing
    CHECK(c.used() == 10);
}

TEST_CASE("MemoryHold: release before the end, a default hold holds nothing") {
    ag4::Counter c(100, AG4_LIMIT_EXCEEDED, "memory");
    ag4::MemoryHold none;
    CHECK(none.bytes() == 0);
    none.release();
    ag4::MemoryHold hold(c, 25);
    hold.release();
    CHECK(c.used() == 0);
    CHECK(hold.bytes() == 0);
    hold.release();   // twice is harmless
    CHECK(c.used() == 0);
}
