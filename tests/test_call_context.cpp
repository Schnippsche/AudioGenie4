// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/config.hpp"
#include "session/call_context.hpp"

#include <ag4/ag4.h>

#include <chrono>
#include <functional>
#include <stdexcept>
#include <string>

using ag4::CallContext;
using namespace std::chrono;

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

struct Progress {
    int calls = 0;
    int64_t last_done = -1;
    int64_t last_total = -1;
    int32_t result = 0;
};

int32_t AG4_CALL progress_fn(void* user, int64_t done, int64_t total) {
    auto* p = static_cast<Progress*>(user);
    ++p->calls;
    p->last_done = done;
    p->last_total = total;
    return p->result;
}

ag4_call_options options() {
    ag4_call_options o{};
    o.struct_size = sizeof o;
    return o;
}

// A clock the test moves by hand.
struct ManualClock {
    ag4::Clock::time_point now = ag4::Clock::time_point(seconds(1000));
    std::function<ag4::Clock::time_point()> fn() {
        return [this] { return now; };
    }
};

struct Cfg {
    ag4_config* c = nullptr;
    Cfg() { REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK); }
    ~Cfg() { ag4_config_free(c); }
};

}  // namespace

TEST_CASE("CallContext: no options means defaults") {
    CallContext ctx(nullptr);
    CHECK(ctx.config() == ag4::ConfigValues());
    CHECK(ctx.io() == nullptr);
    CHECK_FALSE(ctx.cancelled());
    CHECK_NOTHROW(ctx.progress(1, 2));  // no callback: nothing happens
}

TEST_CASE("CallContext: the configuration is copied when the call starts") {
    Cfg cfg;
    REQUIRE(ag4_config_set_int(cfg.c, AG4_OPT_MAX_NESTING_DEPTH, 7, nullptr) == AG4_OK);
    ag4_call_options o = options();
    o.config = cfg.c;
    const CallContext ctx(&o);
    REQUIRE(ag4_config_set_int(cfg.c, AG4_OPT_MAX_NESTING_DEPTH, 20, nullptr) == AG4_OK);  // too late for the running call
    CHECK(ctx.config().limits().max_nesting_depth == 7);
}

TEST_CASE("CallContext: the io pointer is passed on, a too small structure is refused") {
    ag4_io io{};
    ag4_call_options o = options();
    o.io = &io;
    CHECK(CallContext(&o).io() == &io);

    o.struct_size = 8;
    CHECK(failure_of([&] { (void)CallContext(&o); }).status() == AG4_INVALID_ARGUMENT);
}

TEST_CASE("CallContext: progress calls the callback with the numbers it is given") {
    Progress p;
    ag4_call_options o = options();
    o.progress = &progress_fn;
    o.user = &p;
    CallContext ctx(&o);
    ctx.progress(10, 100);
    CHECK(p.calls == 1);
    CHECK(p.last_done == 10);
    CHECK(p.last_total == 100);
    ctx.progress(100, 100);
    CHECK(p.calls == 2);
    CHECK_FALSE(ctx.cancelled());
}

TEST_CASE("CallContext: a callback that returns non-zero cancels, and the context stays cancelled") {
    Progress p;
    p.result = 1;
    ag4_call_options o = options();
    o.progress = &progress_fn;
    o.user = &p;
    CallContext ctx(&o);
    const ag4::Failure f = failure_of([&] { ctx.progress(1, 10); });
    CHECK(f.status() == AG4_CANCELLED);
    CHECK(std::string(f.what()) == "cancelled by the application");
    CHECK(ctx.cancelled());
    CHECK(p.calls == 1);

    p.result = 0;  // even if the application changes its mind
    CHECK(failure_of([&] { ctx.progress(2, 10); }).status() == AG4_CANCELLED);
    CHECK(failure_of([&] { ctx.check_cancelled(); }).status() == AG4_CANCELLED);
    CHECK(p.calls == 1);  // the callback is not called again
}

TEST_CASE("CallContext: CancelAfterMs is a deadline from the start of the call") {
    Cfg cfg;
    REQUIRE(ag4_config_set_int(cfg.c, AG4_OPT_CANCEL_AFTER_MS, 100, nullptr) == AG4_OK);
    ag4_call_options o = options();
    o.config = cfg.c;
    ManualClock clock;
    CallContext ctx(&o, clock.fn());

    clock.now += milliseconds(99);
    CHECK_NOTHROW(ctx.check_cancelled());
    CHECK_NOTHROW(ctx.progress(1, 2));
    clock.now += milliseconds(1);  // exactly 100 ms
    const ag4::Failure f = failure_of([&] { ctx.check_cancelled(); });
    CHECK(f.status() == AG4_CANCELLED);
    CHECK(std::string(f.what()) == "cancelled: CancelAfterMs of 100 ms exceeded");
    CHECK(ctx.cancelled());
    clock.now -= milliseconds(50);  // time does not run backwards, but the context stays cancelled anyway
    CHECK(failure_of([&] { ctx.progress(2, 2); }).status() == AG4_CANCELLED);
}

TEST_CASE("CallContext: the deadline is checked in progress() too, after the callback") {
    Cfg cfg;
    REQUIRE(ag4_config_set_int(cfg.c, AG4_OPT_CANCEL_AFTER_MS, 10, nullptr) == AG4_OK);
    Progress p;
    ag4_call_options o = options();
    o.config = cfg.c;
    o.progress = &progress_fn;
    o.user = &p;
    ManualClock clock;
    CallContext ctx(&o, clock.fn());
    clock.now += milliseconds(11);
    CHECK(failure_of([&] { ctx.progress(1, 2); }).status() == AG4_CANCELLED);
    CHECK(p.calls == 1);  // the application still saw the progress
}

TEST_CASE("CallContext: CancelAfterMs = 0 never cancels") {
    ManualClock clock;
    CallContext ctx(nullptr, clock.fn());
    clock.now += hours(24 * 365);
    CHECK_NOTHROW(ctx.check_cancelled());
    CHECK_NOTHROW(ctx.progress(1, 1));
}
