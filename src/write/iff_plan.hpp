// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What the planners of the chunk formats share (internal; WAV and AIFF): the chunks of a form, the pieces of a rewritten region, the layouts of a
// window (in place or rebuilt) and the size of the form.  The rules that differ per format (what counts as room, where a window ends) stay in the
// planners.

#include "config/values.hpp"
#include "formats/riff.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "tags/id3v2_write.hpp"
#include "write/plan.hpp"
#include "write/plan_regions.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ag4::iff {

using Bytes = std::vector<std::byte>;

inline constexpr uint64_t kChunkHeader = 8, kFormHeader = 12;
inline constexpr size_t kNone = static_cast<size_t>(-1);

// One chunk of the form, from its header in the source (not from the layout's names alone).
struct IffChunk {
    const LayoutNode* node = nullptr;
    std::string id;
    uint64_t offset = 0, size = 0;   // the header's offset, the declared size (the ds64 value for 0xFFFFFFFF)
    ByteRange whole;                 // the layout node's range: header, payload and the pad byte where the file has it
};

// One part of a rewritten region: the bytes and what they are.
struct Piece {
    Bytes bytes;
    RangeKind kind = RangeKind::Tag;
};

// One rewritten region of the form: the chunks first..last become `in_place` (the layout that keeps every offset, when there is one) or `rebuilt`.
struct Window {
    size_t first = kNone, last = kNone;
    bool in_place_ok = false;
    std::vector<Step> in_place, rebuilt;
    std::string why;   // why there is no in-place layout
};

// `n` bytes at `at`.  Failure(Unsupported) when the source has fewer.
Bytes read_exact(const ByteSource& src, uint64_t at, size_t n);
uint64_t int_at(const Bytes& b, size_t at, int n, ChunkOrder order);
uint64_t read_int(const ByteSource& src, uint64_t at, int n, ChunkOrder order);
std::string id_of(const Bytes& b, size_t at);
void put32(Bytes& out, uint64_t v, ChunkOrder order);

// The rebuild's JUNK: declared = payload, a pad byte when the payload is odd.
Bytes junk_with_payload(uint64_t payload, ChunkOrder order);
// A JUNK chunk of exactly `total` bytes (even, at least 8): the payload is total - 8.
Bytes junk_chunk(uint64_t total, ChunkOrder order);

// The pieces of a rewritten region as Emit steps: the first supersedes `superseded`, the others stand behind it (empty ranges at its end).
std::vector<Step> emit_pieces(ByteRange superseded, std::vector<Piece> pieces);
// A chunk header: the ID as stored and the declared payload size.
Bytes chunk_header(const std::string& id, uint64_t payload, ChunkOrder order);
// An id3 chunk as three pieces: the header, the tag (alone, so that the verifier checks its size field) and a pad byte for an odd tag.
std::vector<Piece> id3_chunk_pieces(const std::string& id, Bytes tag, ChunkOrder order);
// The removals among the edits.
EditSet removals_of(const EditSet& edits);

// `bytes` followed by a JUNK chunk with a payload of `option_padding` bytes (none when 0).
Bytes with_room(const Bytes& bytes, uint64_t option_padding, ChunkOrder order);
// The layouts of the rewritten region `range` whose new bytes are `bytes`: in place when the rest is 0, or even, at least 8 and with a payload up to `max_padding`.
// `what` names the bytes in the reason: "the new INFO list", "the new text chunks".
void lay_out_chunks(Window& w, ByteRange range, const Bytes& bytes, ChunkOrder order, uint64_t max_padding, uint64_t option_padding, const std::string& what);
// The layouts of the ID3v2 chunk `c` with the room to the end of `range` after `b`: in place when the new tag fits the even payload and leaves at most
// `max_padding` bytes of padding, rebuilt with `padding` bytes of padding.
void lay_out_id3(Window& w, const IffChunk& c, ByteRange range, const Id3v2Built& b, ChunkOrder order, uint64_t max_padding, uint64_t padding);
// E4: for a rewrite of the ID3v2 chunk `c`, whose tag is `tag`: an info with the count of the bytes behind the tag, inside the chunk's size, when any of them is not zero (they are not kept; zero bytes are padding).
// Reads those bytes only, in blocks, up to the first that is not zero.
void info_bytes_behind_tag(WritePlan& plan, const ByteSource& src, const IffChunk& c, const TagInstance& tag);
// A front ID3v2 tag the reader could not read that comes before `front` would be the primary (K1e): Failure(Unsupported), the message names `form_name`.
void check_front_tags(const FileModel& model, const std::vector<LayoutNode>& regions, const LayoutNode* form, const TagInstance* front, const std::string& form_name);
// The options of a new or rewritten ID3v2 tag: Id3v2Version, Id3v2Encoding, PaddingId3v2.
Id3v2WriteOptions id3_write_options(const ConfigValues& config);
// Whether this save changes the ID3v1 tag behind the form: an edit of a field it holds, and the policy does not leave it (the infos "nothing to remove" would be false then).
bool id3v1_changes(const FileModel& model, const EditSet& edits, SecondaryTagPolicy policy);
// The mode of a finished plan: InPlace exactly when the strategy is not AlwaysRebuild and the plan is in_place_capable().  InPlaceOnly and a plan that is not: Failure(Unsupported).
void decide_mode(WritePlan& plan, WriteStrategy strategy);
// The file as it is: every region copied; `with_tags` lets the tags around the form follow SecondaryTags (the ID3v1 tag behind it, K1d).  Then decide_mode.
void copy_all(WritePlan& plan, const FileModel& model, const std::vector<LayoutNode>& regions, const LayoutNode* form, OutsideRegions& outside, WriteStrategy strategy, bool with_tags);
// The fields the edits remove or set to "": what E3 and F3 ask about after the save.
std::vector<Field> removed_or_emptied(const EditSet& edits);
// E3 (one rule for C4, C5 and what they left out) and F3: a field removed or set to "" that still reads after the save gives one warning naming it.  It still reads when a tag holds it that the save does not change: every
// tag except those of `rewritten` (the primary and the secondaries the policy rewrites or drops) and the ID3v1 tag behind the form under SyncExisting and Remove.  The warning names the tag the field is read
// from then, by the reader's own order.
// G2: the same for the ID3v2 tags of `kept_id3` (the primary and a synced secondary, rewritten and kept): a field set to "" empties one frame, and another frame of the field in the same tag keeps the field readable.
void warn_removed_still_reads(WritePlan& plan, const FileModel& model, const EditSet& edits, const std::vector<const TagInstance*>& rewritten, const std::vector<const TagInstance*>& kept_id3,
                              SecondaryTagPolicy policy);
// Step 6c: the warnings of warn_removed_still_reads with the tags that stay after the save given by `stays` (the resolver decides them on the set as a whole,
// P5: a tag the set removes per tag goes, a tag SecondaryTags Remove would drop but the set changes per tag stays).  With stays = "not in `rewritten`, and not
// the ID3v1 tag behind the form under SyncExisting and Remove" it gives exactly the warnings of warn_removed_still_reads.
std::vector<std::string> removed_still_reads(const FileModel& model, const EditSet& edits, const std::function<bool(const TagInstance&)>& stays,
                                             const std::vector<const TagInstance*>& kept_id3);
// Step 6c: take_shown_values with the tags that go given by `goes` (with goes = "in `rewritten`, or the ID3v1 tag behind the form" it is take_shown_values).
void take_shown_values_if(EditSet& target, const FileModel& model, const EditSet& edits, const std::vector<const TagInstance*>& primary,
                          const std::function<bool(const TagInstance&)>& goes);
// Whether any ID3v2 tag of the file holds the field: the reader asks every one of them in turn, so a text value that P1 moved into a new primary could replace the value the field reads.
bool id3v2_holds(const FileModel& model, Field field);
// E1 and F1, SecondaryTags Remove: `target` (the edits) gets, for every field the edits do not name and none of `primary` holds, the value the reader shows now when the tag it reads it from goes away with
// this save (`rewritten`: the tags of the form the save rewrites or drops, and the ID3v1 tag behind the form), so that a field nobody edited does not change; a field read from a tag that stays is left alone.
// Year and Date are one field (Date stands for both; an edit of either leaves both alone); an edit of a number with a slash leaves its total alone.  A list keeps its first value.
void take_shown_values(EditSet& target, const FileModel& model, const EditSet& edits, const std::vector<const TagInstance*>& primary, const std::vector<const TagInstance*>& rewritten);
// F2: the frames of `primary` after `taken` (the edits and the values E1 or P1 moved).  A moved value the tag cannot take is left out with a warning naming the field, and the save goes through: of `1/2/3` the
// Track moves and the total is left out.  A value of `edits` keeps its refusal, and so do the limits of a frame and of a tag.
Id3v2Built build_taken_id3v2(const TagInstance* primary, const ByteSource& src, const EditSet& taken, const EditSet& edits, const Id3v2WriteOptions& options);
// Adds the 4-byte form size of the steps [header_step, to_step) less 8 at offset 4 of the header step.  Failure(LimitExceeded) when the sum overflows; the verifier refuses a value above 32 bits (rule 3).
void patch_form_size(WritePlan& plan, size_t header_step, size_t to_step, Endian endian, const char* what);

}  // namespace ag4::iff
