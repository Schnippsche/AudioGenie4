// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The read-only byte source that every parser works on (concept chapter 3 and 7.1).

#include "abi/guard.hpp"
#include "core/budget.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ag4 {

struct FileStat;

class ByteSource {
public:
    virtual ~ByteSource() = default;

    // The size of the data in bytes, fixed when the source was created.
    virtual uint64_t size() const = 0;

    // Reads min(dst.size(), size() - offset) bytes at `offset` (0 if offset >= size()), never more than exist.  A result smaller than
    // dst.size() therefore means "end of data".  Callable from several threads at once.  Throws Failure on I/O errors.
    virtual size_t read_at(uint64_t offset, std::span<std::byte> dst) const = 0;

    // The identity values of the file (concept 4.4) as they were when this source was opened, taken from the open handle; null for a source
    // that is not an opened file (memory, custom I/O, a new file of Vfs::create_exclusive).  Not an I/O call: the values are taken at the open.
    // The executor of a save (M3) checks the identity through it on the files that Vfs::open_read and Vfs::open_readwrite give.
    virtual const FileStat* opened_stat() const noexcept { return nullptr; }
};

// A source over memory that the caller keeps alive.
class MemorySource final : public ByteSource {
public:
    explicit MemorySource(std::span<const std::byte> view) noexcept : view_(view) {}
    uint64_t size() const override { return view_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override;

private:
    std::span<const std::byte> view_;
};

// Bytes together with their absolute position in the source (for diagnostics, concept 7.1).
struct Chunk {
    uint64_t offset = 0;
    std::vector<std::byte> data;
    uint64_t end() const noexcept { return offset + data.size(); }
};

// Up to `length` bytes at `offset`; shorter at the end, empty behind it.  Allocates at most the bytes that exist.
Chunk read_chunk(const ByteSource& src, uint64_t offset, size_t length);

// Exactly dst.size() bytes or Failure(Truncated, position = offset).
void read_exact(const ByteSource& src, uint64_t offset, std::span<std::byte> dst);

// For sizes taken from the file: Failure(LimitExceeded) if length > limit, Failure(Truncated) if the range is not inside the source, and
// only then the allocation and the read.
Chunk read_bounded(const ByteSource& src, uint64_t offset, uint64_t length, std::string_view what, uint64_t limit);

// A buffer read for an analysis together with the hold on the memory budget that pays for it: the hold ends when the buffer goes away.
struct HeldChunk {
    MemoryHold hold;
    Chunk chunk;
};

// read_bounded for the readers: the same checks (and messages), then the hold of `length` bytes on budget.memory (Failure(LimitExceeded)
// before anything is allocated), and only then the allocation and the read.
HeldChunk read_held(const ByteSource& src, uint64_t offset, uint64_t length, std::string_view what, uint64_t limit, Budget& budget);

// Counts the read calls and bytes of another source (the performance gate of concept 12: 2.5 read calls per file).
class CountingSource final : public ByteSource {
public:
    explicit CountingSource(const ByteSource& inner) noexcept : inner_(inner) {}
    uint64_t size() const override { return inner_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override;

    uint64_t calls() const noexcept { return calls_.load(std::memory_order_relaxed); }
    uint64_t bytes() const noexcept { return bytes_.load(std::memory_order_relaxed); }
    void reset() noexcept {
        calls_ = 0;
        bytes_ = 0;
    }

private:
    const ByteSource& inner_;
    mutable std::atomic<uint64_t> calls_{0};
    mutable std::atomic<uint64_t> bytes_{0};
};

}  // namespace ag4
