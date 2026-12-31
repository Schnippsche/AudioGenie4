// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/batch.hpp"

#include "abi/guard.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace ag4 {

namespace {

// Joins the workers when the batch ends, also when the progress callback cancelled it.
class Workers {
public:
    explicit Workers(std::atomic<bool>& stop) : stop_(stop) {}
    ~Workers() {
        stop_ = true;
        for (std::thread& t : threads_) t.join();
    }
    Workers(const Workers&) = delete;
    Workers& operator=(const Workers&) = delete;

    template <class F>
    void start(int32_t n, F work) {
        for (int32_t i = 0; i < n; ++i) threads_.emplace_back(work);
    }

private:
    std::atomic<bool>& stop_;
    std::vector<std::thread> threads_;
};

int32_t thread_count(int32_t threads, int32_t count) {
    int32_t n = threads;
    if (n <= 0) n = static_cast<int32_t>(std::max(1u, std::thread::hardware_concurrency()));
    return std::clamp<int32_t>(n, 1, count);
}

}  // namespace

BatchOutcome run_batch(const char* const* paths, int32_t count, int32_t threads, CallContext& context) {
    BatchOutcome out;
    out.results.resize(static_cast<size_t>(count));
    const ConfigValues& config = context.config();
    std::atomic<int32_t> next{0};
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::condition_variable finished_one;
    int32_t finished = 0;   // under mutex

    auto work = [&] {
        for (;;) {
            if (stop) return;
            const int32_t i = next.fetch_add(1);
            if (i >= count) return;
            BatchResult& r = out.results[static_cast<size_t>(i)];
            r.status = guard(nullptr, [&]() -> ag4_status {
                r.file = analyze(make_source_spec(paths[i], nullptr), config);
                return AG4_OK;
            });
            {
                const std::lock_guard<std::mutex> lock(mutex);
                ++finished;
            }
            finished_one.notify_one();
        }
    };

    try {
        context.progress(0, count);   // may cancel already: then no file is started
        if (count == 0) return out;
        Workers workers(stop);
        workers.start(thread_count(threads, count), work);
        int32_t reported = 0;
        while (reported < count) {
            int32_t now;
            {
                std::unique_lock<std::mutex> lock(mutex);
                finished_one.wait(lock, [&] { return finished > reported; });
                now = finished;
            }
            while (reported < now) context.progress(++reported, count);
        }
    } catch (const Failure& f) {
        if (f.status() != AG4_CANCELLED) throw;
        // the workers are joined: every result is final, the ones never started are AG4_CANCELLED
        out.cancelled = true;
    }
    return out;
}

}  // namespace ag4
