// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/write_registry.hpp"

#include "abi/guard.hpp"

#include <chrono>

namespace ag4 {

WriteRegistry::Claim WriteRegistry::claim(const FileId& id, uint32_t timeout_ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (claimed_.contains(id)) {
        if (timeout_ms == 0) throw Failure(AG4_LOCKED, "the file is being saved through another handle of this process");
        if (released_.wait_until(lock, deadline) == std::cv_status::timeout && claimed_.contains(id))
            throw Failure(AG4_LOCKED, "the file is still being saved through another handle of this process after " +
                                          std::to_string(timeout_ms) + " ms");
    }
    claimed_.insert(id);
    return Claim(this, id);
}

bool WriteRegistry::is_claimed(const FileId& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return claimed_.contains(id);
}

size_t WriteRegistry::claimed_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return claimed_.size();
}

void WriteRegistry::release(const FileId& id) noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        claimed_.erase(id);
    }
    released_.notify_all();
}

WriteRegistry& process_write_registry() {
    static WriteRegistry registry;  // the one process-wide table (concept 4.1)
    return registry;
}

}  // namespace ag4
