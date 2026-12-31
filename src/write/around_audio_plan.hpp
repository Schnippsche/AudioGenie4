// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of the files whose tags stand around audio that no tag operation touches (step 7a, plan 2026-12-23-ape-wavpack-write.md): MPEG audio
// (mpeg_tag_plan.*), Monkey's Audio and WavPack (ape_audio_plan.*).  ID3v2 in front, APE, Lyrics3 and ID3v1 behind; nothing inside the audio knows of a tag, so
// a plan is copies, removed steps and the bytes of the tags.  The helpers of the tags at both ends are shared with the planners of WAV, AIFF and FLAC, whose
// forms have the same tags around them.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"
#include "write/resolve_fields.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace ag4 {

// What differs between the containers.
struct AroundAudio {
    RangeKind (*kind_of)(const FileModel&, const LayoutNode&) = nullptr;   // the kind of a region that is copied
    // Where the reader starts its scan of the tags at the end when that lies inside the audio (ScanInside::from); nullptr: behind the tags at the start (MPEG).
    uint64_t (*tag_scan_start)(const ByteSource& file, uint64_t audio_start) = nullptr;
};

// The plan for a resolved set; the rules are those of plan_mpeg_tags (mpeg_tag_plan.hpp).
WritePlan plan_around_audio(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config, const AroundAudio& container);

// What edge_tag_steps remembers over the regions of one plan.
struct EdgeTagState {
    bool lyrics3_stays = false, id3v1_goes = false;
};
// The steps of one region of the start or the end of the file (an ID3v2 tag in front, APE, Lyrics3, ID3v1 behind) for the changes per tag:
// a removed tag (Removed step), a changed ID3v2, ID3v1 or APE tag (the codecs of steps 2 and 3, the rules of tag-level-writing.md), else a copy
// of kind `copy_kind`.  False for a region that is no tag node: the caller lays it out.
bool edge_tag_steps(WritePlan& plan, const FileModel& model, const ByteSource& src, const LayoutNode& n, const TagEdits& edits, const ConfigValues& config,
                    RangeKind copy_kind, EdgeTagState& state);
// The same over a resolved set (MPEG, 6b): a drop of the policy, and the tags of the seam with the field path's rules (see plan_mpeg_tags).
bool edge_tag_steps(WritePlan& plan, const FileModel& model, const ByteSource& src, const LayoutNode& n, const ResolvedEdits& edits, const ConfigValues& config,
                    RangeKind copy_kind, EdgeTagState& state);
// The warning for a Lyrics3 tag left without the ID3v1 tag behind it (none when `id3v1_comes`).
void finish_edge_tags(WritePlan& plan, const EdgeTagState& state, bool id3v1_comes);
// The region infos of the resolver for the region that starts at `offset` (P3: in file order, as the field path told them).
void tell_region(WritePlan& plan, const ResolvedEdits& edits, uint64_t offset);

// The planned file as its reader sees it; nothing when it is above the limits of the save.
std::optional<FileModel> read_planned(const WritePlan& plan, const FileModel& model, const ByteSource& src, const ConfigValues& config);

// A removed general field that the saved file still reads: a warning per field, "the X tag still holds F, so the field still reads its value".  The reader itself
// is asked, on the planned file (its patches applied): it knows the changes per tag of every tag, the policy and its own order.  For Monkey's Audio and WavPack
// files (step 7a, B4; the APE tag, which the set writes, is not named there), FLAC files (the Vorbis comment is not named there), WAV and AIFF files (a set
// that changes or makes an APE or ID3v1 tag per tag).  A planned file above the limits of the save gives no warning: the save goes on.
void warn_still_read(WritePlan& plan, const FileModel& model, const ByteSource& src, const std::vector<Field>& removed, const ConfigValues& config);

// The warning for a tag written at the end of a file whose audio is cut off (step 7a, B8): Monkey's Audio, WavPack and TTA.
void warn_cut_audio(WritePlan& plan, const FileModel& model);

// The info that other programs may not open `file` ("a WavPack") files that begin with an ID3v2 tag, when the plan writes a new one in front (concept chapter 1, rule 3; the
// measurements: tag-level-writing.md, step 7a, B2, and musepack.md).
void tell_new_front_id3v2(WritePlan& plan, const ResolvedEdits& edits, const std::string& file);

// ---- the new tags of a set (step 2 of the plan 2026-12-24-caller-decides-a2.md), shared with the planners of FLAC, WAV and AIFF

// The new ID3v2 tag of the set as an insertion at offset 0, in front of everything (a tag it replaces is a Removed step that begins at the same offset), with
// its messages and refusals.  A new tag without a frame is not written, with an info.
void new_front_tag_steps(WritePlan& plan, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config);
// The bytes of the new APE tag, with its messages and refusals; nullopt without one, and for one without an item (an info).
std::optional<std::vector<std::byte>> new_ape_tag(WritePlan& plan, const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config);
// The offset it goes to: in front of the Lyrics3 and ID3v1 tags that end the file (concept 5.2), else the end of the file.
uint64_t new_ape_offset(const std::vector<LayoutNode>& regions, uint64_t file_size);
// The new ID3v1 tag as an insertion at the end of the file; whether the set has one.
bool new_id3v1_steps(WritePlan& plan, const ResolvedEdits& edits, const ConfigValues& config);

// Whether the changes of the entry add a picture that was not withdrawn again (step 5, P3, P4); false for no entry.
bool adds_picture(const TagEdit* e) noexcept;

}  // namespace ag4
