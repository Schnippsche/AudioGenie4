// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The serializer of the AIFF text chunks (NAME, AUTH, "(c) ", ANNO) and of COMT for M4 (AIFF 1.3).  The planner (write/aiff_plan) decides which chunk
// is written where.

#include "core/enums.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/tags.hpp"
#include "session/tag_edits.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

inline constexpr size_t kAiffMaxComment = 65535;

// NAME, AUTH, "(c) ", ANNO for Title, Artist, Copyright, Comment; else nullopt: the inverse of aiff_text_field for a new chunk (A6).
std::optional<std::string> aiff_text_id(Field field);

// Whether every byte of the UTF-8 value is 0x01 to 0x7F (S6, A5).
bool aiff_text_holds(const std::string& utf8) noexcept;

// A text chunk: the ID, the big-endian size, the bytes without a terminator, a pad byte for an odd size (S1, S6).
std::vector<std::byte> aiff_text_chunk(const std::string& id, const std::string& ascii);

// The numComments of a COMT payload; 0 for a payload shorter than two bytes.
uint32_t aiff_comt_comments(std::span<const std::byte> payload) noexcept;

// The whole COMT chunk with the text of its first comment replaced: time stamp, marker, numComments and every byte behind the first comment as stored (S8).
// Failure(Unsupported) when the first comment does not lie inside the payload; Failure(Internal) for a value above kAiffMaxComment.
std::vector<std::byte> aiff_comt_with_first(std::span<const std::byte> payload, const std::string& ascii);

// ---- writing per tag (step 4c, plan 2026-11-12-tag-level-aiff.md, P1 to P3, P6, Q9 to Q11)

// One chunk of a run as the layout has it: the header's offset and the declared size.  The size is read only with a source.
struct AiffRunChunk {
    std::string id;
    uint64_t offset = 0;
    uint64_t size = 0;
};

struct AiffTextBuilt {
    std::vector<std::byte> run;          // the chunks of the run, each with its pad byte; empty: no chunk is left (the planner removes the run)
    std::vector<std::string> ids;        // the chunk IDs of `run` in order (P4 and P5 are checked by the planner on the whole form)
    std::vector<std::string> infos;
    std::vector<std::string> warnings;   // Q10: further comments of the COMT, further ANNO of the run that a set by key left
    bool unchanged = false;              // decided from the replay (P2f): every chunk and comment of the run as stored; the planner copies the run
};

// NAME, AUTH, "(c) ", ANNO, COMT, byte for byte (the blank of "(c) " included).
bool aiff_text_key(std::string_view key);
// The timeStamp of a new comment (AIFF 1.3, Q10): the seconds since 1904-01-01 00:00:00 UTC, 0xFFFFFFFF from 2040-02-06 06:28:15 UTC on (the largest value of
// the field is the one the stamp of that second has), 0 before the epoch.
uint32_t aiff_time_stamp(std::chrono::system_clock::time_point when);

// The live items of the run as the changes so far leave them, for the calls (like info_live_entries): per item its key, the item IDs that name it (the
// model's, and the provisional IDs of the sets that changed or made it), whether a field change of the set dropped it, and whether it is a comment; and the
// IDs of the chunks of the run after the changes (a COMT without a comment included).  `chunks` are the run's chunks from the layout (empty for a new run).
// Failure like the codec for changes that cannot be replayed (no source, no stamp, no limits).
struct AiffTextLiveEntry {
    std::string key;
    std::vector<uint64_t> ids;
    bool dropped = false;
    bool comment = false;
};
struct AiffTextLive {
    std::vector<AiffTextLiveEntry> entries;
    std::vector<std::string> chunk_ids;
};
AiffTextLive aiff_text_live(const TagInstance* tag, const std::vector<AiffRunChunk>& chunks, const std::vector<TagChange>& changes);

// The run of `tag` (nullptr and no chunks: a new run) after the changes per tag, in call order (P1, P2, P3, P6, Q9 to Q11).  `stamp` is the timeStamp of every
// new comment.  Failure(ValueNotRepresentable) for a value outside 0x01..0x7F; Failure(ValueTooLarge) for a comment above 65,535 bytes; Failure(Unsupported)
// for a damaged tag, P3, a field the text has no chunk for, an append on NAME, AUTH or "(c) "; Failure(InvalidArgument) for a key that is no text chunk, a
// description or a language; Failure(LimitExceeded) for P6; Failure(Internal) for a target that names no item.
AiffTextBuilt build_aiff_text_changes(const TagInstance* tag, const std::vector<AiffRunChunk>& chunks, const ByteSource& src, const std::vector<TagChange>& changes,
                                      uint32_t stamp, const Limits& limits);

}  // namespace ag4
