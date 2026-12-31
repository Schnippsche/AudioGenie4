// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What a long operation (open, digest, save, batch) knows about its call: the configuration (a copy), the progress callback and the
// cancellation by callback or by CancelAfterMs.  Library code calls progress() at the points where it can stop.

#include "config/values.hpp"

#include <ag4/ag4.h>

#include <chrono>
#include <cstdint>
#include <functional>

namespace ag4 {

using Clock = std::chrono::steady_clock;

class CallContext {
public:
    // `options` may be null.  `now` replaces the clock (tests).
    explicit CallContext(const ag4_call_options* options, std::function<Clock::time_point()> now = {});

    const ConfigValues& config() const noexcept { return config_; }
    const ag4_io* io() const noexcept { return io_; }

    // Reports progress to the application and stops the call if it asked for that or if CancelAfterMs has passed: Failure(Cancelled).
    void progress(int64_t done, int64_t total);
    // Only the time check.
    void check_cancelled();
    bool cancelled() const noexcept { return cancelled_; }

private:
    [[noreturn]] void cancel(const char* reason);
    void check_deadline();

    ConfigValues config_;
    const ag4_io* io_ = nullptr;
    ag4_progress_fn progress_ = nullptr;
    void* user_ = nullptr;
    std::function<Clock::time_point()> now_;
    bool has_deadline_ = false;
    Clock::time_point deadline_{};
    int64_t cancel_after_ms_ = 0;
    bool cancelled_ = false;
};

}  // namespace ag4
