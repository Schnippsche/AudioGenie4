// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The APE tag (v1 "1000" and v2 "2000"), at the end of a file or at its start: items of a value size, flags, a key and a value between an
// optional 32-byte header and the 32-byte footer.

#include "core/budget.hpp"
#include "core/enums.hpp"
#include "core/limits.hpp"
#include "model/tags.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ag4 {

struct ApeRead {
    TagInstance tag;
    std::vector<PictureInfo> pictures;   // the "Cover Art (...)" items; tag_index is set by the caller, item_index within this tag
};

// `bytes`: the whole tag as tag_extents found it (header, items, footer), `offset` its position.  Text items (type 0) and locators (type 2) are
// lists separated by NUL, UTF-8 in v2 and TextFallback in v1; binary items (type 1) keep their value as a payload range; "Cover Art (...)"
// binary items are pictures (description NUL image).  The keys ID3, TAG, OggS and MP+ are not allowed and become opaque items.  A key of fewer
// than 2 or more than 255 characters, a byte below 0x20 in a key, or a value that runs past the items ends the walk and marks the tag
// damaged.  Failure(LimitExceeded) for more than limits.max_items_per_tag items; Failure(InvalidStructure) for bytes without a footer.
// Every key, text and picture description is charged to budget.memory with its UTF-8 size before it is allocated (decode_text_charged;
// Failure(LimitExceeded) when the memory is full); the charges stay, the strings are kept in the items.
ApeRead read_ape(std::span<const std::byte> bytes, uint64_t offset, TagPosition position, TextFallback fallback, const Limits& limits,
                 Budget& budget);

// An APE tag without its preamble, as a chapter of a Musepack stream holds it: 24 bytes (version, size, item count, flags, 8 reserved), the items, perhaps a footer
// that is not read.  The items by the rules of read_ape; damaged when the bytes are too short or cannot hold the items they announce.  Never InvalidStructure.
ApeRead read_bare_ape(std::span<const std::byte> bytes, uint64_t offset, TextFallback fallback, const Limits& limits, Budget& budget);

// The key of an item that is a picture when it is binary: "Cover Art (...)", as the reader compares it (with regard to case).
bool ape_is_cover_key(std::string_view key);

}  // namespace ag4
