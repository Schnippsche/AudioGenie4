// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/source.hpp"

#include "core/checked.hpp"
#include "core/limits.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace ag4 {

size_t MemorySource::read_at(uint64_t offset, std::span<std::byte> dst) const {
    if (offset >= view_.size() || dst.empty()) return 0;
    const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size(), view_.size() - offset));
    std::memcpy(dst.data(), view_.data() + offset, n);
    return n;
}

Chunk read_chunk(const ByteSource& src, uint64_t offset, size_t length) {
    Chunk chunk;
    chunk.offset = offset;
    const uint64_t size = src.size();
    if (offset >= size || length == 0) return chunk;
    const size_t n = static_cast<size_t>(std::min<uint64_t>(length, size - offset));
    chunk.data.resize(n);
    const size_t got = src.read_at(offset, chunk.data);
    chunk.data.resize(got);
    return chunk;
}

void read_exact(const ByteSource& src, uint64_t offset, std::span<std::byte> dst) {
    if (dst.empty()) return;
    if (src.read_at(offset, dst) != dst.size()) {
        throw Failure(AG4_TRUNCATED, "unexpected end of data", static_cast<int64_t>(offset));
    }
}

Chunk read_bounded(const ByteSource& src, uint64_t offset, uint64_t length, std::string_view what, uint64_t limit) {
    require_within(length, limit, what);
    if (!range_within(offset, length, src.size())) {
        throw Failure(AG4_TRUNCATED, std::string(what) + " extends beyond the end of the data", static_cast<int64_t>(offset));
    }
    Chunk chunk;
    chunk.offset = offset;
    chunk.data.resize(narrow<size_t>(length, what));
    read_exact(src, offset, chunk.data);
    return chunk;
}

HeldChunk read_held(const ByteSource& src, uint64_t offset, uint64_t length, std::string_view what, uint64_t limit, Budget& budget) {
    require_within(length, limit, what);
    if (!range_within(offset, length, src.size())) {
        throw Failure(AG4_TRUNCATED, std::string(what) + " extends beyond the end of the data", static_cast<int64_t>(offset));
    }
    HeldChunk held;
    held.hold = MemoryHold(budget.memory, length);   // before the allocation
    held.chunk.offset = offset;
    held.chunk.data.resize(narrow<size_t>(length, what));
    read_exact(src, offset, held.chunk.data);
    return held;
}

size_t CountingSource::read_at(uint64_t offset, std::span<std::byte> dst) const {
    const size_t n = inner_.read_at(offset, dst);
    calls_.fetch_add(1, std::memory_order_relaxed);
    bytes_.fetch_add(n, std::memory_order_relaxed);
    return n;
}

}  // namespace ag4
