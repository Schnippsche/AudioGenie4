// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Deterministic work budgets and nesting depth (concept 7.1): they count bytes and structures, never time, so an analysis gives the
// same result on every machine.  A Budget belongs to one analysis; there is no shared state.
//
// The memory an analysis keeps (MaxMemoryPerHandle, concept 7.1) is counted the same way: estimated from the objects a reader keeps, never measured
// on the heap (memory_bytes below), so the count depends only on the file and the build (the sizes of the objects), not on the allocator.

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "core/limits.hpp"

#include <cstdint>
#include <string>
#include <utility>

namespace ag4 {

// A monotonic counter with an upper bound.  Exceeding it throws Failure(status); the counter is unchanged then.
class Counter {
public:
    Counter(uint64_t limit, ag4_status status, const char* what) noexcept : limit_(limit), status_(status), what_(what) {}

    void add(uint64_t n) {
        uint64_t next = 0;
        if (!checked_add(used_, n, next) || next > limit_) {
            throw Failure(status_, std::string(what_) + " exceeds the limit of " + std::to_string(limit_));
        }
        used_ = next;
    }

    // Gives back n charged bytes (at most all that are charged): only the memory counter uses it, for the holds of MemoryHold.
    void release(uint64_t n) noexcept { used_ -= n < used_ ? n : used_; }

    void reset() noexcept { used_ = 0; }
    uint64_t used() const noexcept { return used_; }
    uint64_t limit() const noexcept { return limit_; }

private:
    uint64_t used_ = 0;
    uint64_t limit_;
    ag4_status status_;
    const char* what_;
};

// A transient charge: the n bytes are added to the counter when the hold is taken (Failure before anything is allocated if they do not fit)
// and given back when it is destroyed, moved from or released.  A buffer whose size comes from the file is held for as long as it lives.
class MemoryHold {
public:
    MemoryHold() noexcept = default;
    MemoryHold(Counter& counter, uint64_t n) : counter_(&counter), bytes_(n) { counter.add(n); }
    MemoryHold(MemoryHold&& other) noexcept : counter_(std::exchange(other.counter_, nullptr)), bytes_(std::exchange(other.bytes_, 0)) {}
    MemoryHold& operator=(MemoryHold&& other) noexcept {
        if (this != &other) {
            release();
            counter_ = std::exchange(other.counter_, nullptr);
            bytes_ = std::exchange(other.bytes_, 0);
        }
        return *this;
    }
    MemoryHold(const MemoryHold&) = delete;
    MemoryHold& operator=(const MemoryHold&) = delete;
    ~MemoryHold() { release(); }

    void release() noexcept {
        if (counter_) counter_->release(bytes_);
        counter_ = nullptr;
        bytes_ = 0;
    }
    uint64_t bytes() const noexcept { return bytes_; }

private:
    Counter* counter_ = nullptr;
    uint64_t bytes_ = 0;
};

// The nesting depth of structures.  enter() returns a scope that leaves the level when it is destroyed.
class Depth {
public:
    class Scope {
    public:
        Scope(Scope&& other) noexcept : owner_(std::exchange(other.owner_, nullptr)) {}
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
        Scope& operator=(Scope&&) = delete;
        ~Scope() {
            if (owner_) --owner_->depth_;
        }

    private:
        friend class Depth;
        explicit Scope(Depth* owner) noexcept : owner_(owner) {}
        Depth* owner_;
    };

    Depth(uint32_t limit, const char* what) noexcept : limit_(limit), what_(what) {}

    [[nodiscard]] Scope enter() {
        if (depth_ >= limit_) {
            throw Failure(AG4_LIMIT_EXCEEDED, std::string(what_) + " exceeds the limit of " + std::to_string(limit_));
        }
        ++depth_;
        return Scope(this);
    }

    uint32_t depth() const noexcept { return depth_; }

private:
    uint32_t depth_ = 0;
    uint32_t limit_;
    const char* what_;
};

// The estimate of `count` objects of type T that a reader keeps in a vector: twice their size, as a vector that grows by appending may hold as much
// again in reserve.  The strings and vectors an object owns are added by the caller where they grow with the input (their sizes, not their
// capacities, which differ between standard libraries).  Saturates instead of overflowing.
template <class T>
constexpr uint64_t memory_bytes(uint64_t count = 1) noexcept {
    constexpr uint64_t each = 2 * sizeof(T);
    return count > UINT64_MAX / each ? UINT64_MAX : count * each;
}

// All counters of one analysis.  Work budgets fail with WorkBudgetExceeded, size/count limits with LimitExceeded.
class Budget {
public:
    explicit Budget(const Limits& limits)
        : scan_bytes(limits.max_scan_bytes_per_analysis, AG4_WORK_BUDGET_EXCEEDED, "bytes scanned"),
          unstructured(limits.max_scan_without_structure, AG4_WORK_BUDGET_EXCEEDED, "bytes scanned without a structure"),
          mp4_sample_ranges(limits.max_mp4_sample_ranges, AG4_WORK_BUDGET_EXCEEDED, "MP4 sample ranges"),
          ogg_pages(limits.max_ogg_pages, AG4_WORK_BUDGET_EXCEEDED, "Ogg pages"),
          chapter_nodes(limits.max_chapter_nodes, AG4_LIMIT_EXCEEDED, "chapter nodes"),
          memory(limits.max_memory_per_handle, AG4_LIMIT_EXCEEDED, "the memory of the analysis"),
          nesting(limits.max_nesting_depth, "nesting depth") {}

    // A scan (frame search, page search, chunk walk) looked at n more bytes.
    void scanned(uint64_t n) {
        scan_bytes.add(n);
        unstructured.add(n);
    }

    // The scan recognized a structure: the run of bytes without structure starts again.
    void structure_found() noexcept { unstructured.reset(); }

    Counter scan_bytes;
    Counter unstructured;
    Counter mp4_sample_ranges;
    Counter ogg_pages;
    Counter chapter_nodes;
    Counter memory;   // bytes of the structures the analysis keeps (memory_bytes) and of the buffers it holds meanwhile (MemoryHold); charged by every reader (concept 7.1)
    Depth nesting;
};

}  // namespace ag4
