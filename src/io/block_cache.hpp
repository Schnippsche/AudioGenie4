// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The read cache of one analysis (concept 12): the parts of an analysis read the same head and tail (tag extents, frame search, header
// frame, the frames at the start and at the end, the content sample of the identity), so blocks are read once and kept (the 8 used last).
// The blocks are aligned to multiples of the block size, except the last one, which ends at the end of the file: the tail of the file (the
// tags and the last frames) is then always one read, wherever the size of the file puts the block boundaries.  Used by one analysis only
// (not shared between threads).

#include "io/source.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ag4 {

class BlockCache final : public ByteSource {
public:
    BlockCache(const ByteSource& inner, uint64_t block);

    uint64_t size() const override { return size_; }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override;

private:
    struct Block {
        uint64_t start = 0;
        std::unique_ptr<std::byte[]> data;   // not zero-filled: the source overwrites it (a block is 32 KiB, two or three per file)
        size_t size = 0;                     // the bytes the source returned
        uint64_t used = 0;
    };

    uint64_t block_start(uint64_t pos) const noexcept;
    const Block& load(uint64_t start) const;

    const ByteSource& inner_;
    uint64_t size_;
    uint64_t block_;
    mutable std::vector<Block> blocks_;
    mutable uint64_t clock_ = 0;
};

}  // namespace ag4
