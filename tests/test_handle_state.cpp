// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "session/handle_state.hpp"

#include <atomic>
#include <barrier>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using ag4::FileState;
using ag4::HandleState;

namespace {

template <class F>
ag4_status status_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x.status();
    }
    return AG4_OK;
}

constexpr FileState kAll[] = {FileState::Analyzed, FileState::Modified, FileState::Saving, FileState::Invalid};

}  // namespace

TEST_CASE("state constants are fixed and match the C++ enum") {
    CHECK(AG4_STATE_ANALYZED == 1);
    CHECK(AG4_STATE_MODIFIED == 2);
    CHECK(AG4_STATE_SAVING == 3);
    CHECK(AG4_STATE_INVALID == 4);
    CHECK(static_cast<int>(FileState::Analyzed) == AG4_STATE_ANALYZED);
    CHECK(static_cast<int>(FileState::Modified) == AG4_STATE_MODIFIED);
    CHECK(static_cast<int>(FileState::Saving) == AG4_STATE_SAVING);
    CHECK(static_cast<int>(FileState::Invalid) == AG4_STATE_INVALID);
    CHECK(std::string(ag4::state_name(FileState::Saving)) == "Saving");
    CHECK(std::string(ag4::state_name(FileState::Invalid)) == "Invalid");
}

TEST_CASE("state machine: exactly the allowed transitions") {
    using S = FileState;
    const std::vector<std::pair<S, S>> allowed = {
        {S::Analyzed, S::Modified}, {S::Analyzed, S::Invalid}, {S::Modified, S::Analyzed}, {S::Modified, S::Saving},
        {S::Modified, S::Invalid},  {S::Saving, S::Analyzed},  {S::Saving, S::Modified},   {S::Saving, S::Invalid},
    };
    for (const S from : kAll) {
        for (const S to : kAll) {
            bool expected = false;
            for (const auto& pair : allowed) expected = expected || (pair.first == from && pair.second == to);
            INFO(ag4::state_name(from) << " -> " << ag4::state_name(to));
            CHECK(ag4::transition_allowed(from, to) == expected);
        }
    }
}

TEST_CASE("HandleState: a new handle is Analyzed, transitions are checked, Invalid is terminal") {
    HandleState h;
    CHECK(h.state() == FileState::Analyzed);
    CHECK(status_of([&] { h.transition(FileState::Saving); }) == AG4_WRONG_STATE);  // only a modified handle can be saved
    CHECK(status_of([&] { h.transition(FileState::Analyzed); }) == AG4_WRONG_STATE);  // not a change at all
    h.transition(FileState::Modified);
    h.transition(FileState::Saving);
    h.transition(FileState::Modified);  // the save failed before the replacement
    h.transition(FileState::Analyzed);  // changes discarded
    h.transition(FileState::Modified);
    h.transition(FileState::Saving);
    h.transition(FileState::Analyzed);  // saved
    try {
        h.transition(FileState::Saving);
        FAIL("no Failure was thrown");
    } catch (const ag4::Failure& f) {
        CHECK(std::string(f.what()) == "a handle cannot go from Analyzed to Saving");
    }
    h.transition(FileState::Invalid);
    for (const FileState to : kAll) CHECK(status_of([&] { h.transition(to); }) == AG4_WRONG_STATE);
    CHECK(h.state() == FileState::Invalid);
}

TEST_CASE("HandleState::invalidate: from every state except Invalid, and it reports whether it changed anything") {
    for (const FileState start : {FileState::Analyzed, FileState::Modified, FileState::Saving}) {
        HandleState h;
        if (start != FileState::Analyzed) h.transition(FileState::Modified);
        if (start == FileState::Saving) h.transition(FileState::Saving);
        REQUIRE(h.state() == start);
        CHECK(h.invalidate());
        CHECK(h.state() == FileState::Invalid);
        CHECK_FALSE(h.invalidate());
    }
}

TEST_CASE("scopes: many shared scopes at once, an exclusive scope needs none other") {
    HandleState h;
    {
        auto a = h.enter_shared();
        auto b = h.enter_shared();
        CHECK(status_of([&] { (void)h.enter_exclusive(); }) == AG4_BUSY);
        CHECK(status_of([&] { h.begin_close(); }) == AG4_BUSY);
    }
    {
        auto e = h.enter_exclusive();
        CHECK(status_of([&] { (void)h.enter_shared(); }) == AG4_BUSY);
        CHECK(status_of([&] { (void)h.enter_exclusive(); }) == AG4_BUSY);
        CHECK(status_of([&] { h.begin_close(); }) == AG4_BUSY);
    }
    CHECK_NOTHROW((void)h.enter_shared());      // everything was released
    CHECK_NOTHROW((void)h.enter_exclusive());
}

TEST_CASE("scopes: a moved scope releases exactly once, an exception releases the scope") {
    HandleState h;
    {
        auto a = h.enter_shared();
        auto b = std::move(a);
        CHECK(status_of([&] { (void)h.enter_exclusive(); }) == AG4_BUSY);  // still one scope alive
    }
    CHECK_NOTHROW((void)h.enter_exclusive());

    try {
        auto e = h.enter_exclusive();
        throw std::runtime_error("x");
    } catch (const std::runtime_error&) {
    }
    CHECK_NOTHROW((void)h.enter_exclusive());
}

TEST_CASE("close: marks the handle closed, later use is WrongState") {
    HandleState h;
    h.begin_close();
    CHECK(status_of([&] { (void)h.enter_shared(); }) == AG4_WRONG_STATE);
    CHECK(status_of([&] { (void)h.enter_exclusive(); }) == AG4_WRONG_STATE);
    CHECK(status_of([&] { h.begin_close(); }) == AG4_WRONG_STATE);
}

TEST_CASE("callbacks: the thread of an exclusive operation may read in a callback, nothing else may") {
    HandleState h;
    auto e = h.enter_exclusive();
    CHECK(status_of([&] { (void)h.enter_shared(); }) == AG4_BUSY);  // outside a callback

    const int result = e.callback([&] {
        auto reader = h.enter_shared();                                           // allowed: same thread, in a callback
        auto nested = h.enter_shared();                                           // and nested
        CHECK(status_of([&] { (void)h.enter_exclusive(); }) == AG4_BUSY);         // a changing call is not
        CHECK(status_of([&] { h.begin_close(); }) == AG4_BUSY);                   // neither is close
        // another thread is not the thread of the operation
        ag4_status other = AG4_OK;
        std::thread t([&] { other = status_of([&] { (void)h.enter_shared(); }); });
        t.join();
        CHECK(other == AG4_BUSY);
        return 42;
    });
    CHECK(result == 42);                                                          // the callback's result is passed on
    CHECK(status_of([&] { (void)h.enter_shared(); }) == AG4_BUSY);                // after the callback: closed again
}

TEST_CASE("callbacks: a reader's callback may read too (shared scopes nest)") {
    HandleState h;
    auto r = h.enter_shared();
    CHECK_NOTHROW((void)h.enter_shared());
    CHECK(status_of([&] { (void)h.enter_exclusive(); }) == AG4_BUSY);
    CHECK(status_of([&] { h.begin_close(); }) == AG4_BUSY);
}

TEST_CASE("scopes: several threads read at the same time") {
    HandleState h;
    constexpr int kThreads = 8;
    std::barrier sync(kThreads);  // every thread waits inside its scope until all are inside
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&] {
            try {
                auto scope = h.enter_shared();
                sync.arrive_and_wait();
            } catch (...) {
                ++failures;
                sync.arrive_and_drop();
            }
        });
    }
    for (std::thread& th : threads) th.join();
    CHECK(failures == 0);
}

TEST_CASE("scopes: readers never see a writer's half-finished update, a writer never overlaps a reader or another writer") {
    HandleState h;
    uint64_t a = 0;  // the writer keeps a == b outside its scope; both are protected by the scopes only
    uint64_t b = 0;
    std::atomic<bool> stop{false};
    std::atomic<int> torn{0};
    std::atomic<int> reads{0};
    std::atomic<int> writes{0};
    std::atomic<int> wrong_status{0};

    std::vector<std::thread> threads;
    for (int w = 0; w < 2; ++w) {
        threads.emplace_back([&] {
            while (!stop) {
                try {
                    auto scope = h.enter_exclusive();
                    ++a;
                    std::this_thread::yield();
                    ++b;
                    ++writes;
                } catch (const ag4::Failure& f) {
                    if (f.status() != AG4_BUSY) ++wrong_status;
                }
                // Outside the scope: a reader needs a moment in which no writer is inside.  Without this pause (and with the yield above, which
                // is inside) a reader on one or two CPUs always meets a writer in its scope and gets Busy, so reads stays 0.
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        });
    }
    for (int r = 0; r < 4; ++r) {
        threads.emplace_back([&] {
            while (!stop) {
                try {
                    auto scope = h.enter_shared();
                    if (a != b) ++torn;
                    ++reads;
                } catch (const ag4::Failure& f) {
                    if (f.status() != AG4_BUSY) ++wrong_status;
                }
                // The same for the readers: a writer needs a moment in which NO reader is inside.  Four readers that never stop leave a writer
                // almost none on one or two CPUs (72 writes in 10 s on a hosted Windows runner).
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        });
    }
    // Not a fixed time but progress: until both sides have done some work (at most 10 s), then a little longer so that overlaps have their chance.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while ((reads < 100 || writes < 100) && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    stop = true;
    for (std::thread& th : threads) th.join();
    CHECK(torn == 0);
    CHECK(wrong_status == 0);
    CHECK(writes >= 100);
    CHECK(reads >= 100);
    CHECK(a == b);
    CHECK(a == static_cast<uint64_t>(writes.load()));
}
