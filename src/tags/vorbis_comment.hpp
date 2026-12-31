// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The Vorbis comment (Xiph "Ogg Vorbis I format specification: comment field and header specification", RFC 9639 8.6): a vendor string and a
// list of NAME=value fields, all lengths 32 bit little endian.  Shared by the FLAC reader (the VORBIS_COMMENT metadata block) and, later, the
// Ogg reader.

#include "core/budget.hpp"
#include "core/enums.hpp"
#include "core/limits.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ag4 {

struct VorbisCommentRead {
    TagInstance tag;
    std::vector<PictureInfo> pictures;   // the pictures of the base64 fields; item_index set, tag_index and the IDs by the caller (add_tag)
};

// `bytes`: the comment as it stands in a FLAC block (the payload of the block), `offset` its position in the file.  The first item is the
// vendor string with an empty key (Decision 3 of M2.6b: a field name cannot be empty); then one Text item per field, key = the name as stored
// (no case change), texts = {the value}, raw = the 4-byte length and the field.  A field without "=" or with an empty name becomes an Opaque
// item (key = the whole field as text); a name outside 0x20-0x7E is kept and reported.  A length that runs past the bytes, or fewer fields
// than the count says, ends the walk: the tag is damaged and keeps what it has, with a warning, however large the count (M2.6g, owner's
// decision D4, for FLAC and Ogg alike).  Failure(LimitExceeded) for more fields present than limits.max_items_per_tag.  Inside a FLAC block there is no framing bit after the last field (that belongs to the Ogg Vorbis comment header,
// which the Ogg reader will handle); bytes behind the last field are reported as information.
//
// The deviations decided by the owner on 2026-10-11 (M2.6b, Task 9):
// - 2a: a value or the vendor string that is not valid UTF-8 is decoded as a whole with `fallback` (TextFallback, Windows-1252 by default;
//   old taggers wrote ISO 8859-1 or Windows-1252), with a warning; the raw bytes are unchanged.  With TextFallback::Utf8Strict there is no
//   other encoding to try: the invalid bytes become U+FFFD, with the warning (the comment is not refused for one value).
// - 4: a field METADATA_BLOCK_PICTURE (the base64 of a FLAC PICTURE block; Xiph wiki "VorbisComment", Cover art) or COVERART (the base64 of
//   the image alone; "unofficial, deprecated" there; its MIME type is the COVERARTMIME field of the same rank, else empty; its picture type
//   is Other, as the Xiph wiki says "in the absence of other information") is a picture, with an info diagnostic: the item becomes
//   kind Picture (key, raw and position unchanged) whose payload is the base64 text in the file with kTransformBase64, value_offset and
//   value_size the image inside the decoded bytes (texts empty; for a linked picture "-->" the URI); the PictureInfo points to the same.
//   Names are compared case-insensitively.  A value that is not strict base64 (text/base64.hpp), is empty, or whose PICTURE block cannot
//   be read stays a Text item, with a warning.
// Memory (concept 7.1): every string the codec makes is charged to `budget.memory` before it is allocated (decode_text_charged), the decoded
// block of a base64 picture is held (MemoryHold) while the picture codec reads it; Failure(LimitExceeded) beyond the limit.
VorbisCommentRead read_vorbis_comment(std::span<const std::byte> bytes, uint64_t offset, TextFallback fallback, const Limits& limits,
                                      Budget& budget, Diagnostics& diagnostics);

// The WAVEFORMATEXTENSIBLE_CHANNEL_MASK field (RFC 9639 8.6.2): the first field of that name (compared case-insensitively) whose value is "0x"
// or "0X" and one to eight hexadecimal digits (zeros allowed, either case); nullopt if there is none.  The caller reports a malformed one.
std::optional<uint32_t> vorbis_channel_mask(const TagInstance& tag);

}  // namespace ag4
