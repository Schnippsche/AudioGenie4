// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/call_context.hpp"

#include "abi/guard.hpp"
#include "config/config.hpp"

#include <string>

namespace ag4 {

CallContext::CallContext(const ag4_call_options* options, std::function<Clock::time_point()> now) : now_(std::move(now)) {
    if (!now_) now_ = [] { return Clock::now(); };
    if (options) {
        if (options->struct_size < static_cast<int32_t>(sizeof(ag4_call_options)))
            throw Failure(AG4_INVALID_ARGUMENT, "ag4_call_options.struct_size is too small");
        if (options->config) config_ = snapshot(*options->config);
        io_ = options->io;
        progress_ = options->progress;
        user_ = options->user;
    }
    cancel_after_ms_ = config_.get_int(AG4_OPT_CANCEL_AFTER_MS);
    if (cancel_after_ms_ > 0) {
        has_deadline_ = true;
        deadline_ = now_() + std::chrono::milliseconds(cancel_after_ms_);
    }
}

void CallContext::cancel(const char* reason) {
    cancelled_ = true;
    throw Failure(AG4_CANCELLED, reason);
}

void CallContext::check_deadline() {
    if (has_deadline_ && now_() >= deadline_)
        cancel(("cancelled: CancelAfterMs of " + std::to_string(cancel_after_ms_) + " ms exceeded").c_str());
}

void CallContext::check_cancelled() {
    if (cancelled_) throw Failure(AG4_CANCELLED, "the call was cancelled");
    check_deadline();
}

void CallContext::progress(int64_t done, int64_t total) {
    if (cancelled_) throw Failure(AG4_CANCELLED, "the call was cancelled");
    if (progress_ && progress_(user_, done, total) != 0) cancel("cancelled by the application");
    check_deadline();
}

}  // namespace ag4
