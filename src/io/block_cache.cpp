// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/block_cache.hpp"

#include <algorithm>
#include <cstring>

namespace ag4 {
namespace {

constexpr size_t kCachedBlocks = 8;

}  // namespace

BlockCache::BlockCache(const ByteSource& inner, uint64_t block) : inner_(inner), size_(inner.size()), block_(std::max<uint64_t>(block, 4096)) {}

size_t BlockCache::read_at(uint64_t offset, std::span<std::byte> dst) const {
    size_t done = 0;
    while (done < dst.size() && offset + done < size_) {
        const uint64_t pos = offset + done;
        const Block& b = load(block_start(pos));
        const uint64_t inside = pos - b.start;
        if (inside >= b.size) break;   // the source returned less than it said
        const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size() - done, b.size - inside));
        std::memcpy(dst.data() + done, b.data.get() + inside, n);
        done += n;
    }
    return done;
}

uint64_t BlockCache::block_start(uint64_t pos) const noexcept {
    if (size_ > block_ && pos >= size_ - block_) return size_ - block_;   // the block at the end of the file
    return pos / block_ * block_;
}

const BlockCache::Block& BlockCache::load(uint64_t start) const {
    ++clock_;
    for (Block& b : blocks_) {
        if (b.start == start) {
            b.used = clock_;
            return b;
        }
    }
    Block fresh;
    fresh.start = start;
    fresh.used = clock_;
    const size_t want = static_cast<size_t>(std::min<uint64_t>(block_, size_ - start));   // as read_chunk: not beyond the end of the source
    fresh.data = std::make_unique_for_overwrite<std::byte[]>(want);
    fresh.size = inner_.read_at(start, std::span<std::byte>(fresh.data.get(), want));
    if (blocks_.size() < kCachedBlocks) {
        blocks_.push_back(std::move(fresh));
        return blocks_.back();
    }
    auto oldest = std::min_element(blocks_.begin(), blocks_.end(), [](const Block& a, const Block& b) { return a.used < b.used; });
    *oldest = std::move(fresh);
    return *oldest;
}

}  // namespace ag4
