// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Lyrics3 v1.00 ("LYRICSBEGIN" lyrics "LYRICSEND") and v2.00 (fields of a 3-letter ID and 5 digits of length between "LYRICSBEGIN" and the six
// digits of size and "LYRICS200"), in front of an ID3v1 tag.

#include "core/budget.hpp"
#include "core/enums.hpp"
#include "model/tags.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace ag4 {

// `bytes`: the whole tag as tag_extents found it, `offset` its position, `v2` its version.  v1: one item "LYR".  v2: one item per field (IND,
// LYR, INF, AUT, EAL, EAR, ETT, IMG as texts, IMG a link that is never opened; other IDs opaque); a field whose ID or length is not valid, or
// whose data run past the fields, ends the walk and marks the tag damaged.  Texts with `fallback`.  Throws Failure(InvalidStructure) for bytes
// without the markers of the version.  The keys and texts are charged to budget.memory before they are allocated (decode_text_charged;
// Failure(LimitExceeded) when the memory is full); the charges stay, the strings are kept in the items.
TagInstance read_lyrics3(std::span<const std::byte> bytes, uint64_t offset, bool v2, TextFallback fallback, Budget& budget);

}  // namespace ag4
