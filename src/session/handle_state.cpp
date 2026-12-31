// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/handle_state.hpp"

#include <string>

namespace ag4 {
namespace {

constexpr uint32_t kWriter = 1u << 30;
constexpr uint32_t kClosed = 1u << 31;
constexpr uint32_t kReaders = kWriter - 1;

}  // namespace

const char* state_name(FileState state) noexcept {
    switch (state) {
        case FileState::Analyzed: return "Analyzed";
        case FileState::Modified: return "Modified";
        case FileState::Saving: return "Saving";
        case FileState::Invalid: return "Invalid";
    }
    return "?";
}

bool transition_allowed(FileState from, FileState to) noexcept {
    switch (from) {
        case FileState::Analyzed: return to == FileState::Modified || to == FileState::Invalid;
        case FileState::Modified: return to == FileState::Analyzed || to == FileState::Saving || to == FileState::Invalid;
        case FileState::Saving: return to == FileState::Analyzed || to == FileState::Modified || to == FileState::Invalid;
        case FileState::Invalid: return false;
    }
    return false;
}

void HandleState::transition(FileState to) {
    uint8_t current = state_.load(std::memory_order_acquire);
    for (;;) {
        const FileState from = static_cast<FileState>(current);
        if (!transition_allowed(from, to))
            throw Failure(AG4_WRONG_STATE, std::string("a handle cannot go from ") + state_name(from) + " to " + state_name(to));
        if (state_.compare_exchange_weak(current, static_cast<uint8_t>(to), std::memory_order_acq_rel)) return;
    }
}

bool HandleState::invalidate() noexcept {
    uint8_t current = state_.load(std::memory_order_acquire);
    for (;;) {
        if (current == static_cast<uint8_t>(FileState::Invalid)) return false;
        if (state_.compare_exchange_weak(current, static_cast<uint8_t>(FileState::Invalid), std::memory_order_acq_rel)) return true;
    }
}

HandleState::Shared HandleState::enter_shared() {
    uint32_t current = access_.load(std::memory_order_acquire);
    for (;;) {
        if (current & kClosed) throw Failure(AG4_WRONG_STATE, "the handle is closed");
        if (current & kWriter) {
            // The thread of the running exclusive operation may read from inside a callback (concept 4.2).
            if (callback_active_.load(std::memory_order_acquire) &&
                writer_thread_.load(std::memory_order_acquire) == std::this_thread::get_id())
                return Shared(nullptr);
            throw Failure(AG4_BUSY, "the handle is being modified or saved by another call");
        }
        if ((current & kReaders) == kReaders) throw Failure(AG4_BUSY, "too many simultaneous calls on the handle");
        if (access_.compare_exchange_weak(current, current + 1, std::memory_order_acq_rel)) return Shared(this);
    }
}

HandleState::Exclusive HandleState::enter_exclusive() {
    uint32_t expected = 0;
    if (!access_.compare_exchange_strong(expected, kWriter, std::memory_order_acq_rel)) {
        if (expected & kClosed) throw Failure(AG4_WRONG_STATE, "the handle is closed");
        if (expected & kWriter) throw Failure(AG4_BUSY, "the handle is being modified or saved by another call");
        throw Failure(AG4_BUSY, "the handle is in use by " + std::to_string(expected & kReaders) + " other call(s)");
    }
    writer_thread_.store(std::this_thread::get_id(), std::memory_order_release);
    return Exclusive(this);
}

void HandleState::begin_close() {
    uint32_t expected = 0;
    if (!access_.compare_exchange_strong(expected, kClosed, std::memory_order_acq_rel)) {
        if (expected & kClosed) throw Failure(AG4_WRONG_STATE, "the handle is closed already");
        throw Failure(AG4_BUSY, "the handle is in use and cannot be closed");
    }
}

void HandleState::leave_shared() noexcept {
    access_.fetch_sub(1, std::memory_order_release);
}

void HandleState::leave_exclusive() noexcept {
    writer_thread_.store(std::thread::id(), std::memory_order_release);
    access_.fetch_and(~kWriter, std::memory_order_release);
}

}  // namespace ag4
