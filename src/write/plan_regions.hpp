// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What the planners of write/ share about the top level of the layout (internal): the regions of the model, the names of the tag nodes and the
// RangeKind of a region that is copied.  The MPEG planner adds its "header frame" case to kind_of itself.

#include "core/enums.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "tags/id3v1_write.hpp"
#include "tags/id3v2_write.hpp"
#include "write/plan.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

// Whether the range shares a byte with an audio range of the model.
bool overlaps_audio(const FileModel& model, const ByteRange& r);

// Whether the layout node is a tag of a file's end or start (id3v2, ape, id3v1, lyrics3v1, lyrics3v2).
bool is_tag_node(const LayoutNode& n);

// The top level of the layout: every byte of the source in exactly one region, in file order.  Failure(Internal) when the layout does not cover
// a source of `size` bytes.
const std::vector<LayoutNode>& regions_of(const FileModel& model, uint64_t size);

// Audio for a node that overlaps the audio ranges or is named "audio", Tag for a tag node, else Opaque.
RangeKind kind_of(const FileModel& model, const LayoutNode& n);

// The shared kind, and the header frame of a file without a tag in front of it is container metadata.
RangeKind mpeg_kind_of(const FileModel& model, const LayoutNode& n);

bool is_id3v2(TagType t);
bool is_ape(TagType t);
bool is_lyrics3(TagType t);

// The tag of the model whose range is exactly `r`, or nullptr (a tag the reader could not read has a layout node but no TagInstance).
const TagInstance* tag_at(const FileModel& model, const ByteRange& r);

// Whether an edit names a field the ID3v1 tag holds (a removal included).
bool touches_id3v1(const EditSet& edits);

// The steps of an ID3v1 tag rewritten from `edits`, with TAG+ in front of it when it is an enhanced one.  The warnings of build_id3v1 go to plan.warnings.
void id3v1_steps(WritePlan& plan, const TagInstance& tag, const ByteSource& src, const EditSet& edits, TextFallback fallback);
// The same with the 128 bytes of the tag from `build`, which gets the old bytes (128, or 355 with TAG+ in front): its warnings go to plan.warnings, and the
// continuations it names stale are cleared with an info each (step 6: a replay of the changes of a mixed tag).
void id3v1_steps(WritePlan& plan, const TagInstance& tag, const ByteSource& src, const std::function<Id3v1Built(std::span<const std::byte>)>& build);

// "APE", "Lyrics3", "second ID3v2" or "other": the name of a tag that is copied with the info "not changed".
std::string tag_label(const TagInstance& t);

// The bytes of the primary ID3v2 tag in front of the audio or the RIFF form, written as the MPEG writer writes it (K1b): within the old length when
// the new tag fits and the padding that is left stays within `max_padding` (and the strategy is not AlwaysRebuild), else with `padding` bytes of
// padding.  InPlaceOnly and a tag that cannot be written in place: Failure(Unsupported).
std::vector<std::byte> finish_front_tag(const Id3v2Built& built, uint64_t old_length, uint64_t padding, uint64_t max_padding, WriteStrategy strategy);

// Check B of the owner's decision of 2026-11-06 (the MPEG planners): the tags the plan places at the end of the file read back as written.  The
// tags at the end of the new file are the steps behind the last one that is no tag of the end (APE, Lyrics3, ID3v1: a copied or changed tag of the
// model, or a new APE or ID3v1 tag); the scan of the reader (find_trailing_tags) runs over the new file as the plan describes it, from the end of
// its leading tags (where the MPEG reader starts it), and must find exactly those tags, of the same kinds at the same ranges.  It reads through a
// view of the plan: the last 16 KB in front of the end and the few bytes of each tag header further away, from `src` or from the Emit bytes.
// A mismatch: Failure(ValueNotRepresentable) before any byte is written; more tags than limits.max_tags_per_file: Failure(LimitExceeded).
// `scan_from`: the offset in the old file where the scan of the tags at the end starts (the MPEG reader: behind the leading tags, the default; the
// FLAC reader: the first frame, P8).  It is the start of a region or the end of the file, else Failure(Internal).  With it, the scan starts at the
// first step of that region in the new file, an insertion in front of `scan_from`, or at it when it is no APE or ID3v1 tag, belongs to the chain, and the tags in front
// of the scan are those of the model the plan keeps there and the new ones (never the blocks of the chain): a Removed step or a padding Emit keeps none.
// `inside` (Monkey's Audio, WavPack): the reader's scan starts inside the audio, at a place it finds in the file it reads: `from` answers it for the new
// file as the plan describes it, given the offset of the audio there (a step of the plan begins at `audio_start` of the old file: a copy, or the first page of an Ogg stream written again).  The tags at
// the start are found as without `scan_from`.  Both `scan_from` and `inside`: Failure(Internal).
struct ScanInside {
    uint64_t audio_start = 0;
    uint64_t (*from)(const ByteSource& file, uint64_t audio_start) = nullptr;
};
void check_tags_at_end(const WritePlan& plan, const FileModel& model, const ByteSource& src, const Limits& limits, std::optional<uint64_t> scan_from = std::nullopt,
                       const ScanInside* inside = nullptr);

// The new file as a plan describes it, read through the steps.  `plan` and `src` must outlive it; the steps must not change.
std::unique_ptr<ByteSource> planned_file(const WritePlan& plan, const ByteSource& src);

// The regions of a file that are no audio and no form: the tags in front of and behind it.  `step` appends the steps of one region: the primary
// ID3v2 tag gets its new bytes, the ID3v1 tag follows SecondaryTags (synchronised when an edit touches it, copied, dropped), every other tag is
// copied with the info "not changed", everything else is copied with `other`.
struct OutsideRegions {
    const FileModel& model;
    const ByteSource& src;
    const EditSet& edits;
    SecondaryTagPolicy policy;
    TextFallback fallback;
    const TagInstance* primary = nullptr;          // the ID3v2 tag in front, or nullptr
    std::vector<std::byte> primary_tag;            // its new bytes
    bool lyrics3_kept = false, id3v1_removed = false;

    void step(WritePlan& plan, const LayoutNode& n, RangeKind other);
    // The warning for a Lyrics3 tag left without the ID3v1 tag behind it; call once after the last region.
    void finish(WritePlan& plan) const;
};

}  // namespace ag4
