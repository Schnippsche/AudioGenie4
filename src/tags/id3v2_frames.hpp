// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The frames of an ID3v2 tag decoded into items and pictures (id3.org: ID3v2.2, ID3v2.3.0 and ID3v2.4.0 native frames, ID3v2 Chapter Frame
// Addendum 1.0): text (T***, TXXX), URL (W***, WXXX), COMM, USLT, USER, APIC/PIC, PCNT, POPM, UFID, PRIV, GEOB, CHAP and CTOC with their
// subframes; every other frame is an opaque item with its range.

#include "core/budget.hpp"
#include "core/enums.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

struct Id3v2Read {
    TagInstance tag;
    std::vector<PictureInfo> pictures;   // tag_index is set by the caller, item_index counts the items of this tag depth-first
};

// `offset`, `length`: the tag as tag_extents found it.  What is read (plan M2.3, decision 3): the frames parse_id3v2 read (up to 64 KiB of
// data each, or the whole tag with whole-tag unsynchronisation); a larger text, URL, comment, counter or chapter frame, and a larger frame
// that is compressed or unsynchronised, completely; of a larger APIC, PIC, GEOB, PRIV or UFID frame only the head with its fields (4 KiB,
// 64 KiB if the fields are longer); of a larger frame of any other kind nothing.
//
// Encoding $00 is decoded with `fallback` (decision 2).  Compressed frames are decompressed; their decompressed sizes together are limited by
// limits.max_decompressed_per_tag (a frame beyond it stays opaque).  A frame that cannot be decoded (an unknown text encoding, fields that do
// not fit, a damaged or encrypted zlib stream, invalid UTF-8 with Utf8Strict) becomes an opaque item and a diagnostic.  Failure(LimitExceeded)
// for more items than limits.max_items_per_tag, subframes nested deeper than limits.max_nesting_depth, more CHAP and CTOC frames than
// limits.max_chapter_nodes and a table of contents that refers to itself (a cycle).
//
// Memory (concept 7.1): every buffer whose size comes from the file is held on budget.memory before it is allocated (the tag, its
// resynchronised copy, the data of each frame, the inflated frames), and every text, key and description is charged with its UTF-8 size
// before it is allocated.  The holds end with their buffers; the charges of the strings stay (they are kept in the items) and make the part of
// tag_memory that is not counted again.  Failure(LimitExceeded) when budget.memory is full.
Id3v2Read read_id3v2(const ByteSource& src, uint64_t offset, uint64_t length, TextFallback fallback, const Limits& limits, Budget& budget,
                     Diagnostics& diagnostics);

// The fields that name a frame, read from its body by the layouts of ID3v2.3.0 and 2.4.0 frames: COMM, USLT, SYLT (language and descriptor), WXXX (description), USER (language),
// RVA2, EQU2, AENC (identification or owner, as `description`), ENCR, GRID (owner as `description`, and the symbol).
struct Id3v2FrameHead {
    std::string language;
    std::string description;
    std::optional<uint8_t> symbol;
};

// Nothing for any other key, and for a body too short for these fields, without a terminator where the layout has one, with an encoding that is not defined, or with a text that
// `fallback` refuses.
std::optional<Id3v2FrameHead> id3v2_frame_head(const std::string& key, std::span<const std::byte> body, TextFallback fallback);

}  // namespace ag4
