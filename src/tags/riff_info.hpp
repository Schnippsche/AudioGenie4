// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The text tags of the RIFF and IFF forms (M2.6a): LIST/INFO of RIFF (Microsoft/IBM 1991: every subchunk a ZSTR; the text encoding is the code
// page of the CSET chunk, ISO 8859-1 without one) and the text chunks of AIFF (Apple AIFF 1.3: NAME, AUTH, "(c) ", ANNO and COMT; "pure ASCII",
// not NUL-terminated, the length is the chunk size).

#include "core/enums.hpp"
#include "core/limits.hpp"
#include "formats/riff.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"
#include "text/encoding.hpp"

#include <cstdint>
#include <optional>
#include <span>

namespace ag4 {

// The encoding to read INFO with: the encoding of the CSET code page; without a CSET chunk (nullopt) Fallback, none
// declared: read_riff_info takes a text that is valid UTF-8 for UTF-8 and every other one for ISO 8859-1; a code page that is not in
// the table of code_page_encoding: ISO 8859-1 and a warning that names the code page (reported at `position`, the CSET chunk).
Encoding info_encoding(std::optional<uint16_t> cset_code_page, uint64_t position, Diagnostics& diagnostics);

// LIST/INFO.  `list` is the LIST chunk (its payload starts with the 4-byte list type, which the caller has checked).  One Text item per
// subchunk: key = its ID, raw = the subchunk with its header (without the pad byte), texts = {the bytes up to the first NUL, decoded with
// `encoding`} (no NUL: the whole payload, no failure and no trimming; an empty value is an item with the text ""), Item::encoding = `encoding`.
// TagType::RiffInfo, TagPosition::Inside, range = the LIST chunk.  A subchunk that runs past the list (clamped) or bytes behind the last
// subchunk that are no chunk: the items read so far are kept, damaged = true and a warning.  Failure(LimitExceeded) for more subchunks than
// limits.max_items_per_tag or a list above limits.max_tag_size.  The walk over the subchunks is charged to `budget` (walk_chunks); the tag
// itself is charged by the reader that keeps it (add_tag).  The list is held on budget.memory (read_held) while it is parsed, and the keys and
// texts are charged before they are allocated (decode_text_charged): tag_memory counts none of them again.
TagInstance read_riff_info(const ByteSource& src, const RiffChunk& list, ChunkOrder order, Encoding encoding, const Limits& limits, Budget& budget,
                           Diagnostics& diagnostics);

// NAME, AUTH, "(c) ", ANNO (one Text item each: the bytes up to the first NUL, A2, and raw = the whole chunk; ASCII; bytes above 0x7F are decoded with
// `fallback`; an empty chunk is an item with the text "") and every comment of COMT (key "COMT", ItemKind::Comment, numbers = {time stamp, marker ID},
// texts = {the text up to the first NUL}) as one instance; other chunks in `chunks` are ignored.  The marker ID is stored as the 16-bit value read (unsigned: the specification declares
// it a signed short, and the sign has no use here).  `chunks` are the chunks of the form in file order.  TagType::AiffText,
// TagPosition::Inside; the range runs from the header of the first of these chunks to the end of the payload of the last one (the chunks
// need not be adjacent: other chunks in between lie inside the range).  A comment that runs past its chunk, a COMT with fewer comments than
// it declares, or a clamped chunk: damaged = true and a warning; the items read so far are kept.  All offsets are those of the RiffChunk
// values.  Items of the same chunk are in the order of the chunk.
// Each chunk is held on `budget.memory` while it is parsed; keys and texts are charged as for read_riff_info, and so are the bytes the NUL cuts off.
TagInstance read_aiff_text(const ByteSource& src, std::span<const RiffChunk> chunks, TextFallback fallback, const Limits& limits, Budget& budget,
                           Diagnostics& diagnostics);

}  // namespace ag4
