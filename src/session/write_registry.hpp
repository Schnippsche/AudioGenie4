// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The registry of files that are being saved in this process (concept 4.3).  The operating system locks do not exclude two handles of the
// same process, so the process keeps this small table.  It is the one piece of process-wide state of the library (concept 4.1).

#include "io/identity.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <set>
#include <utility>

namespace ag4 {

// The identity of a file for the registry: the same file reached through another path or a hard link has the same id.
struct FileId {
    uint64_t volume = 0;
    uint64_t id_low = 0;
    uint64_t id_high = 0;
    friend auto operator<=>(const FileId&, const FileId&) = default;
    friend bool operator==(const FileId&, const FileId&) = default;
};

inline FileId file_id_of(const FileStat& stat) noexcept {
    return FileId{stat.volume, stat.id_low, stat.id_high};
}

class WriteRegistry {
public:
    WriteRegistry() = default;
    WriteRegistry(const WriteRegistry&) = delete;
    WriteRegistry& operator=(const WriteRegistry&) = delete;

    class Claim {
    public:
        Claim(Claim&& other) noexcept : owner_(std::exchange(other.owner_, nullptr)), id_(other.id_) {}
        Claim(const Claim&) = delete;
        Claim& operator=(const Claim&) = delete;
        Claim& operator=(Claim&&) = delete;
        ~Claim() {
            if (owner_) owner_->release(id_);
        }

    private:
        friend class WriteRegistry;
        Claim(WriteRegistry* owner, const FileId& id) noexcept : owner_(owner), id_(id) {}
        WriteRegistry* owner_;
        FileId id_;
    };

    // Claims the file for a save.  If it is claimed already: timeout_ms == 0 fails at once with Failure(Locked); otherwise waits up to
    // timeout_ms for the other claim to end and then fails with Failure(Locked).
    Claim claim(const FileId& id, uint32_t timeout_ms);

    bool is_claimed(const FileId& id) const;
    size_t claimed_count() const;

private:
    void release(const FileId& id) noexcept;

    mutable std::mutex mutex_;
    std::condition_variable released_;
    std::set<FileId> claimed_;
};

// The registry of this process.
WriteRegistry& process_write_registry();

}  // namespace ag4
