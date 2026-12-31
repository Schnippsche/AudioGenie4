// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The ID3v1 tag (128 bytes at the end of the file, v1.0 and v1.1) and the enhanced tag "TAG+" (227 bytes in front of it).

#include "core/budget.hpp"
#include "core/enums.hpp"
#include "model/tags.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace ag4 {

// `bytes`: the 128 bytes of the tag, or the 355 bytes of the enhanced tag and the tag; `offset`: their position in the file.  Items in the
// order of the layout: TITLE, ARTIST, ALBUM, YEAR, COMMENT, TRACK (v1.1), GENRE (not for 255), and in front of them the enhanced fields
// "TAG+ TITLE", "TAG+ ARTIST", "TAG+ ALBUM", SPEED, "TAG+ GENRE", "START TIME", "END TIME".  A full v1 field (30 bytes without a NUL)
// continues in the enhanced field of the same name: TITLE, ARTIST and ALBUM carry the whole text.  Empty fields have no item.  Texts with
// `fallback`.  Throws Failure(InvalidStructure) for bytes that are not such a tag.  The keys and texts are charged to budget.memory before they
// are allocated (decode_text_charged; Failure(LimitExceeded) when the memory is full); the charges stay, the strings are kept in the items.
TagInstance read_id3v1(std::span<const std::byte> bytes, uint64_t offset, TextFallback fallback, Budget& budget);

}  // namespace ag4
