// SPDX-License-Identifier: LGPL-2.1-or-later
#include "model/model.hpp"

#include "core/checked.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace ag4 {

void Diagnostics::add(Severity severity, uint64_t position, std::string structure_path, std::string text) {
    if (entries_.size() < kMaxEntries) {
        entries_.push_back({severity, position, std::move(structure_path), std::move(text)});
    } else {
        ++dropped_;
    }
}

namespace {

bool ascending_and_valid(const std::vector<ByteRange>& ranges, uint64_t file_size) noexcept {
    uint64_t previous_end = 0;
    for (const ByteRange& r : ranges) {
        uint64_t end = 0;
        if (r.length == 0 || !checked_add(r.offset, r.length, end)) return false;
        if (r.offset < previous_end || end > file_size) return false;
        previous_end = end;
    }
    return true;
}

}  // namespace

bool ranges_valid(const AudioRanges& ranges, uint64_t file_size) noexcept {
    if (!ranges.in_sample_order) return ascending_and_valid(ranges.ranges, file_size);
    // MP4: the order of the samples; disjoint and inside the file whatever the order (concept 8)
    try {
        std::vector<ByteRange> sorted = ranges.ranges;
        std::sort(sorted.begin(), sorted.end(), [](const ByteRange& a, const ByteRange& b) { return a.offset < b.offset; });
        return ascending_and_valid(sorted, file_size);
    } catch (...) {   // no memory for the copy
        return false;
    }
}

namespace {

// `parent_begin`/`parent_end`: the range the node has to lie in.
bool node_consistent(const LayoutNode& node, uint64_t parent_begin, uint64_t parent_end) noexcept {
    uint64_t end = 0;
    if (!checked_add(node.range.offset, node.range.length, end)) return false;
    if (node.range.offset < parent_begin || end > parent_end) return false;
    uint64_t cursor = node.range.offset;
    for (const LayoutNode& child : node.children) {
        if (child.range.offset < cursor) return false;  // overlap or unsorted
        if (!node_consistent(child, node.range.offset, end)) return false;
        cursor = child.range.offset + child.range.length;  // cannot overflow: node_consistent checked it
    }
    return true;
}

}  // namespace

bool layout_is_consistent(const LayoutNode& root, uint64_t file_size) noexcept {
    return node_consistent(root, 0, file_size);
}

uint64_t layout_covered_bytes(const LayoutNode& node) noexcept {
    if (node.children.empty()) return node.range.length;
    uint64_t sum = 0;
    for (const LayoutNode& child : node.children) {
        const uint64_t part = layout_covered_bytes(child);
        if (!checked_add(sum, part, sum)) return std::numeric_limits<uint64_t>::max();
    }
    return sum;
}

uint64_t duration_ms(const AudioProperties& audio) noexcept {
    if (audio.sample_rate == 0) return 0;
    uint64_t scaled = 0;
    if (!checked_mul(audio.samples, static_cast<uint64_t>(1000), scaled)) return std::numeric_limits<uint64_t>::max();
    return scaled / audio.sample_rate;
}

}  // namespace ag4
