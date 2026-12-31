// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Writing per tag in MP4 files (steps 8a and 8b, plans 2026-12-25-mp4-write-8a.md and -8b.md): the iTunes metadata (`ilst`), the QuickTime metadata (`mdta`), the user
// data, the 3GPP boxes and the ID3v2 tag in `ID32`, of the movie, of a track or of the file, and the tags around the boxes.  The items are laid out by mp4_ilst_write.*,
// mp4_mdta_write.*, mp4_udta_write.* and id3v2_write.*, the boxes and the positions by mp4_layout.*, the tags around them by around_audio_plan.*.
// General fields are refused before this planner (the caller names the tag), so a set with one is Failure(Internal).

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"

namespace ag4 {

WritePlan plan_mp4_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

// Whether the tag is one of those around the boxes (in front of the first one, behind the last one), which are written as in every other file.
bool mp4_outer_tag(const TagInstance& tag) noexcept;
// The `ilst` in moov/udta/meta, where a new one goes; nullptr without one.
const TagInstance* mp4_movie_list(const FileModel& model) noexcept;

// Whether the tag is one of the kinds inside the boxes that can be changed: all but the chapters.
bool mp4_box_tag(TagType type) noexcept;
// The range of the boxes, without the tags around them.
ByteRange mp4_boxes_of(const FileModel& model);

// Whether a new tag of this type can be written at all: refuses at the call what every save would refuse, whatever the tag holds.  Failure(Unsupported): a tag inside
// the boxes beside one of its kind that the movie holds and `edits` do not remove, or beside another new one; a kind whose place takes none (S7, S32, S34); a tag in
// front of boxes that must not move (S12), a tag behind a box that reaches to the end of the file (S13).
void check_new_mp4_tag(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config, TagType type);

// Sample tables that place sound in bytes the plan writes: such a save would change the audio.  Failure(Unsupported) with the place.
void refuse_changed_audio(const WritePlan& plan, const AudioRanges& audio);

}  // namespace ag4
