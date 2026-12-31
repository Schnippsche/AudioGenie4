// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The state word of a handle (concept 4.2 and 4.3): the readers-writer rule that returns Busy instead of corrupting memory, and the
// state machine Analyzed / Modified / Saving / Invalid.  Nothing here ever waits.

#include "abi/guard.hpp"

#include <ag4/ag4.h>

#include <atomic>
#include <cstdint>
#include <thread>
#include <utility>

namespace ag4 {

enum class FileState : uint8_t {
    Analyzed = AG4_STATE_ANALYZED,
    Modified = AG4_STATE_MODIFIED,
    Saving = AG4_STATE_SAVING,
    Invalid = AG4_STATE_INVALID
};

const char* state_name(FileState state) noexcept;
bool transition_allowed(FileState from, FileState to) noexcept;

class HandleState {
public:
    HandleState() = default;
    HandleState(const HandleState&) = delete;
    HandleState& operator=(const HandleState&) = delete;

    FileState state() const noexcept { return static_cast<FileState>(state_.load(std::memory_order_acquire)); }

    // Atomic, also without a scope.  Failure(WrongState) if the transition is not allowed.
    void transition(FileState to);
    // The file changed on disk: Invalid from every other state.  Returns whether the state changed.
    bool invalidate() noexcept;

    class Shared {
    public:
        Shared(Shared&& other) noexcept : owner_(std::exchange(other.owner_, nullptr)) {}
        Shared(const Shared&) = delete;
        Shared& operator=(const Shared&) = delete;
        Shared& operator=(Shared&&) = delete;
        ~Shared() {
            if (owner_) owner_->leave_shared();
        }

    private:
        friend class HandleState;
        explicit Shared(HandleState* owner) noexcept : owner_(owner) {}  // nullptr: a nested scope inside a callback, changes nothing
        HandleState* owner_;
    };

    class Exclusive {
    public:
        Exclusive(Exclusive&& other) noexcept : owner_(std::exchange(other.owner_, nullptr)) {}
        Exclusive(const Exclusive&) = delete;
        Exclusive& operator=(const Exclusive&) = delete;
        Exclusive& operator=(Exclusive&&) = delete;
        ~Exclusive() {
            if (owner_) owner_->leave_exclusive();
        }

        // Runs a callback of the application.  While it runs, the same thread may enter a shared scope of this handle (concept 4.2).
        template <class F>
        decltype(auto) callback(F&& f) {
            struct Mark {
                HandleState& state;
                bool previous;
                explicit Mark(HandleState& s) : state(s), previous(s.callback_active_.exchange(true, std::memory_order_acq_rel)) {}
                ~Mark() { state.callback_active_.store(previous, std::memory_order_release); }
            } mark(*owner_);
            return std::forward<F>(f)();
        }

    private:
        friend class HandleState;
        explicit Exclusive(HandleState* owner) noexcept : owner_(owner) {}
        HandleState* owner_;
    };

    [[nodiscard]] Shared enter_shared();
    [[nodiscard]] Exclusive enter_exclusive();
    // Marks the handle closed.  Failure(Busy) if a scope is active, Failure(WrongState) if it is closed already.
    void begin_close();

private:
    void leave_shared() noexcept;
    void leave_exclusive() noexcept;

    std::atomic<uint32_t> access_{0};  // bits 0..29 readers, bit 30 writer, bit 31 closed
    std::atomic<uint8_t> state_{static_cast<uint8_t>(FileState::Analyzed)};
    std::atomic<bool> callback_active_{false};
    std::atomic<std::thread::id> writer_thread_{std::thread::id()};
};

}  // namespace ag4
