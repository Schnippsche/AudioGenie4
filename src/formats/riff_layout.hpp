// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What the WAV and the AIFF reader share about the chunks of a walk: their names and the layout nodes of a chunk with its pad byte (charged to
// budget.memory with layout_node, container_tags.hpp).

#include "core/budget.hpp"
#include "formats/container_tags.hpp"
#include "formats/riff.hpp"
#include "model/model.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {

inline bool chunk_is(const std::array<char, 4>& id, const char (&s)[5]) noexcept { return std::memcmp(id.data(), s, 4) == 0; }

inline bool chunk_is(std::span<const std::byte> b, size_t at, const char (&s)[5]) noexcept {
    return b.size() >= at + 4 && std::memcmp(b.data() + at, s, 4) == 0;
}

inline std::string chunk_name(const std::array<char, 4>& id) { return std::string(id.data(), 4); }

// The end of a chunk in the layout: behind its payload and, for an odd size, the pad byte where the container still holds it.
inline uint64_t chunk_layout_end(const RiffChunk& c, uint64_t container_end) noexcept {
    const uint64_t end = c.payload.end();
    return !c.clamped && (c.declared & 1) != 0 && end < container_end ? end + 1 : end;
}

// A chunk as one leaf.
inline LayoutNode chunk_leaf(const RiffChunk& c, uint64_t container_end, Understanding state, Budget& budget) {
    return layout_node(budget, chunk_name(c.id), {c.header.offset, chunk_layout_end(c, container_end) - c.header.offset}, state);
}

// A chunk with its parts: the header, `parts` (they cover the payload; charged where they were made), the pad byte.
inline LayoutNode chunk_with_parts(const RiffChunk& c, uint64_t container_end, Understanding state, std::vector<LayoutNode> parts, Budget& budget) {
    LayoutNode node = chunk_leaf(c, container_end, state, budget);
    node.children.push_back(layout_node(budget, "header", c.header, Understanding::Understood));
    for (LayoutNode& p : parts) node.children.push_back(std::move(p));
    if (node.range.end() > c.payload.end()) node.children.push_back(layout_node(budget, "pad", {c.payload.end(), 1}, Understanding::Understood));
    return node;
}

}  // namespace ag4
