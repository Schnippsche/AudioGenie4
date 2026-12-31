// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// A value that is computed on first use and then published to every thread (concept 4.2: "lazy values are computed once and published
// with call_once-style atomic publication, so concurrent readers see either nothing yet or the complete value").  A computation that fails
// publishes nothing: the next call computes again (a file that was busy may be readable later).  Written with a mutex and an atomic
// pointer rather than std::call_once, whose behaviour with exceptions has had defects in some standard libraries.

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>

namespace ag4 {

template <class T>
class Lazy {
public:
    Lazy() = default;
    Lazy(const Lazy&) = delete;
    Lazy& operator=(const Lazy&) = delete;

    // The value, computed by `make()` if it is not there yet.  Callers in other threads wait for a computation that runs (no second one).
    template <class F>
    const T& get(F&& make) const {
        if (const T* p = published_.load(std::memory_order_acquire)) return *p;
        std::lock_guard<std::mutex> lock(mutex_);
        if (const T* p = published_.load(std::memory_order_relaxed)) return *p;
        value_ = std::make_unique<const T>(std::forward<F>(make)());
        published_.store(value_.get(), std::memory_order_release);
        return *value_;
    }

    // The value if it was computed already, else nullptr.
    const T* peek() const noexcept { return published_.load(std::memory_order_acquire); }

private:
    mutable std::mutex mutex_;
    mutable std::unique_ptr<const T> value_;
    mutable std::atomic<const T*> published_{nullptr};
};

}  // namespace ag4
