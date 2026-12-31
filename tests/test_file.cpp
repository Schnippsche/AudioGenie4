// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/config.hpp"
#include "session/file.hpp"

#include <ag4/ag4.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

ag4::ConfigValues config_with_depth(int64_t depth) {
    ag4::ConfigValues v;
    v.set_int(AG4_OPT_MAX_NESTING_DEPTH, depth);
    return v;
}

ag4::Identity some_identity() {
    ag4::Identity id;
    id.stat.size = 1234;
    id.sample = 99;
    return id;
}

// A handle that the test owns as a raw pointer, like an application would.
ag4_file* make(int64_t depth = 64) {
    return ag4::new_file(config_with_depth(depth), "/music/a.mp3", some_identity()).release();
}

std::string message_of(ag4_error* e) {
    int32_t needed = 0;
    ag4_error_message(e, nullptr, 0, &needed);
    std::string text(static_cast<size_t>(needed), '\0');
    ag4_error_message(e, text.data(), needed, &needed);
    text.pop_back();
    return text;
}

}  // namespace

TEST_CASE("handle: a new handle is Analyzed and keeps what it was opened with") {
    ag4_file* f = make(10);
    int32_t state = 0;
    REQUIRE(ag4_get_state(f, &state) == AG4_OK);
    CHECK(state == AG4_STATE_ANALYZED);
    CHECK(f->path == "/music/a.mp3");
    CHECK(f->identity.stat.size == 1234);
    CHECK(f->identity.sample == 99);
    CHECK(f->config.limits().max_nesting_depth == 10);
    CHECK(ag4_close(f) == AG4_OK);
}

TEST_CASE("ag4_close: NULL is fine, a handle in use is Busy and stays valid, an unused one is freed") {
    CHECK(ag4_close(nullptr) == AG4_OK);

    ag4_file* f = make();
    {
        auto scope = f->access.enter_shared();  // another call is running
        CHECK(ag4_close(f) == AG4_BUSY);
        int32_t state = 0;
        CHECK(ag4_get_state(f, &state) == AG4_OK);  // the handle is still usable
    }
    {
        auto scope = f->access.enter_exclusive();
        CHECK(ag4_close(f) == AG4_BUSY);
    }
    CHECK(ag4_close(f) == AG4_OK);
}

TEST_CASE("ag4_get_state: reports every state, also during a save; invalid arguments are refused") {
    ag4_file* f = make();
    int32_t state = 0;
    f->access.transition(ag4::FileState::Modified);
    REQUIRE(ag4_get_state(f, &state) == AG4_OK);
    CHECK(state == AG4_STATE_MODIFIED);
    {
        auto scope = f->access.enter_exclusive();
        f->access.transition(ag4::FileState::Saving);
        REQUIRE(ag4_get_state(f, &state) == AG4_OK);  // readable while the exclusive scope is held
        CHECK(state == AG4_STATE_SAVING);
        f->access.transition(ag4::FileState::Invalid);
    }
    REQUIRE(ag4_get_state(f, &state) == AG4_OK);
    CHECK(state == AG4_STATE_INVALID);

    CHECK(ag4_get_state(nullptr, &state) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_state(f, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_close(f) == AG4_OK);  // Invalid handles can be closed
}

TEST_CASE("ag4_get_config: returns a copy of the configuration the handle was opened with") {
    ag4_file* f = make(10);
    ag4_config* copy = nullptr;
    REQUIRE(ag4_get_config(f, &copy, nullptr) == AG4_OK);
    REQUIRE(copy != nullptr);
    CHECK(ag4::snapshot(*copy) == f->config);

    // the copy is independent of the handle
    REQUIRE(ag4_config_set_int(copy, AG4_OPT_MAX_NESTING_DEPTH, 99, nullptr) == AG4_OK);
    CHECK(f->config.limits().max_nesting_depth == 10);
    ag4_config* second = nullptr;
    REQUIRE(ag4_get_config(f, &second, nullptr) == AG4_OK);
    CHECK(ag4::snapshot(*second).limits().max_nesting_depth == 10);

    ag4_config_free(copy);
    ag4_config_free(second);
    CHECK(ag4_close(f) == AG4_OK);
}

TEST_CASE("ag4_get_config: Busy while the handle is modified or saved, invalid arguments are refused") {
    ag4_file* f = make();
    ag4_config* copy = nullptr;
    ag4_error* err = nullptr;
    {
        auto scope = f->access.enter_exclusive();
        CHECK(ag4_get_config(f, &copy, &err) == AG4_BUSY);
        REQUIRE(err != nullptr);
        CHECK(message_of(err) == "the handle is being modified or saved by another call");
        ag4_error_free(err);
        CHECK(copy == nullptr);
    }
    CHECK(ag4_get_config(nullptr, &copy, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_config(f, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_close(f) == AG4_OK);
}

TEST_CASE("handle: a callback of the running save may read the handle, but not change or close it") {
    ag4_file* f = make();
    auto& file = *f;
    ag4::with_exclusive(file, [&](ag4_file&, ag4::HandleState::Exclusive& scope) {
        f->access.transition(ag4::FileState::Modified);
        f->access.transition(ag4::FileState::Saving);
        scope.callback([&] {  // this is where the progress callback of the application runs
            ag4_config* copy = nullptr;
            CHECK(ag4_get_config(f, &copy, nullptr) == AG4_OK);  // reading is allowed
            ag4_config_free(copy);
            int32_t state = 0;
            CHECK(ag4_get_state(f, &state) == AG4_OK);
            CHECK(state == AG4_STATE_SAVING);
            CHECK(ag4_close(f) == AG4_BUSY);                     // closing is not
            CHECK_THROWS_AS((void)f->access.enter_exclusive(), ag4::Failure);  // neither is a second changing call
        });
        f->access.transition(ag4::FileState::Analyzed);
    });
    CHECK(ag4_close(f) == AG4_OK);
}

TEST_CASE("handle: with_shared and with_exclusive pass the handle and return the function's result") {
    ag4_file* f = make(33);
    const int64_t depth = ag4::with_shared(*f, [](const ag4_file& file) { return file.config.get_int(AG4_OPT_MAX_NESTING_DEPTH); });
    CHECK(depth == 33);
    const int value = ag4::with_exclusive(*f, [](ag4_file&, ag4::HandleState::Exclusive&) { return 7; });
    CHECK(value == 7);
    CHECK(ag4_close(f) == AG4_OK);
}

TEST_CASE("handle: reading functions on many threads while a changing call comes and goes see only OK or Busy") {
    ag4_file* f = make();
    std::atomic<bool> stop{false};
    std::atomic<int> unexpected{0};
    std::atomic<int> ok{0};
    std::atomic<int> busy{0};
    std::vector<std::thread> threads;
    for (int r = 0; r < 4; ++r) {
        threads.emplace_back([&] {
            while (!stop) {
                ag4_config* copy = nullptr;
                const ag4_status s = ag4_get_config(f, &copy, nullptr);
                if (s == AG4_OK) {
                    ++ok;
                    ag4_config_free(copy);
                } else if (s == AG4_BUSY) {
                    ++busy;
                } else {
                    ++unexpected;
                }
                int32_t state = 0;
                if (ag4_get_state(f, &state) != AG4_OK) ++unexpected;
            }
        });
    }
    threads.emplace_back([&] {
        while (!stop) {
            try {
                auto scope = f->access.enter_exclusive();
                std::this_thread::yield();
            } catch (const ag4::Failure& e) {
                if (e.status() != AG4_BUSY) ++unexpected;
            }
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    stop = true;
    for (std::thread& t : threads) t.join();
    CHECK(unexpected == 0);
    CHECK(ok > 0);
    CHECK(ag4_close(f) == AG4_OK);
}
