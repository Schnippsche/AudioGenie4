// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "io/identity.hpp"
#include "session/write_registry.hpp"

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using ag4::FileId;
using ag4::WriteRegistry;
using namespace std::chrono;

namespace {

const FileId kA{1, 100, 0};
const FileId kB{1, 101, 0};

template <class F>
ag4_status status_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x.status();
    }
    return AG4_OK;
}

}  // namespace

TEST_CASE("FileId: taken from the stat values, ordered and comparable") {
    ag4::FileStat stat;
    stat.volume = 7;
    stat.id_low = 8;
    stat.id_high = 9;
    stat.size = 12345;  // not part of the id
    const FileId id = ag4::file_id_of(stat);
    CHECK(id == FileId{7, 8, 9});
    CHECK(FileId{1, 2, 3} < FileId{1, 2, 4});
    CHECK(FileId{1, 2, 3} < FileId{2, 0, 0});
    CHECK_FALSE(FileId{1, 2, 3} == FileId{1, 2, 4});
}

TEST_CASE("WriteRegistry: a claim holds the id until it is destroyed") {
    WriteRegistry registry;
    CHECK_FALSE(registry.is_claimed(kA));
    {
        auto claim = registry.claim(kA, 0);
        CHECK(registry.is_claimed(kA));
        CHECK_FALSE(registry.is_claimed(kB));
        CHECK(registry.claimed_count() == 1);
    }
    CHECK_FALSE(registry.is_claimed(kA));
    CHECK(registry.claimed_count() == 0);
}

TEST_CASE("WriteRegistry: a second claim of the same file fails at once with timeout 0; other files are independent") {
    WriteRegistry registry;
    auto first = registry.claim(kA, 0);
    const auto start = steady_clock::now();
    CHECK(status_of([&] { (void)registry.claim(kA, 0); }) == AG4_LOCKED);
    CHECK(steady_clock::now() - start < milliseconds(500));
    CHECK_NOTHROW((void)registry.claim(kB, 0));
    CHECK(registry.claimed_count() == 1);  // the claim on kB ended with the statement
}

TEST_CASE("WriteRegistry: moving a claim keeps exactly one release") {
    WriteRegistry registry;
    {
        auto a = registry.claim(kA, 0);
        auto b = std::move(a);
        CHECK(registry.is_claimed(kA));
        CHECK(registry.claimed_count() == 1);
    }
    CHECK(registry.claimed_count() == 0);
}

TEST_CASE("WriteRegistry: a waiting claim gives up after the timeout with Locked") {
    WriteRegistry registry;
    auto first = registry.claim(kA, 0);
    const auto start = steady_clock::now();
    CHECK(status_of([&] { (void)registry.claim(kA, 150); }) == AG4_LOCKED);
    const auto waited = steady_clock::now() - start;
    CHECK(waited >= milliseconds(120));
    CHECK(waited < milliseconds(3000));
}

TEST_CASE("WriteRegistry: a waiting claim gets the file when the other save ends in time") {
    WriteRegistry registry;
    std::optional<WriteRegistry::Claim> first;
    first.emplace(registry.claim(kA, 0));
    std::thread releaser([&] {
        std::this_thread::sleep_for(milliseconds(80));
        first.reset();
    });
    const auto start = steady_clock::now();
    auto second = registry.claim(kA, 5000);
    const auto waited = steady_clock::now() - start;
    releaser.join();
    CHECK(registry.is_claimed(kA));
    CHECK(waited >= milliseconds(50));
    CHECK(waited < milliseconds(3000));
}

TEST_CASE("WriteRegistry: mutual exclusion under contention") {
    WriteRegistry registry;
    std::atomic<int> inside{0};
    std::atomic<int> overlaps{0};
    std::atomic<int> saves{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 50; ++i) {
                try {
                    auto claim = registry.claim(kA, 10000);
                    if (++inside != 1) ++overlaps;
                    std::this_thread::yield();
                    --inside;
                    ++saves;
                } catch (const ag4::Failure&) {
                }
            }
        });
    }
    for (std::thread& th : threads) th.join();
    CHECK(overlaps == 0);
    CHECK(saves == 8 * 50);
    CHECK(registry.claimed_count() == 0);
}

TEST_CASE("process_write_registry: one instance for the whole process") {
    CHECK(&ag4::process_write_registry() == &ag4::process_write_registry());
    CHECK(ag4::process_write_registry().claimed_count() == 0);
}
