// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of an MP3 file (container MpegAudio, M3 first slice): the general fields go into the primary ID3v2 tag, an existing ID3v1 tag
// follows them, everything else is copied as it is.  A pure function: nothing is written, the verifier and the executor take the plan.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "write/plan.hpp"

namespace ag4 {

// The plan of the file after the edits.  The steps follow the top level of model.layout (every byte of the file in one region):
//   - The ID3v2 region is the primary tag (the first ID3v2 tag at the start of the file, as build_id3v2_frames takes it), its whole range; without
//     one, a new tag is inserted at offset 0 (an Emit with the empty source range [0,0)), unless it would hold no frame: then none is written, with the
//     info "the new ID3v2 tag holds no frame: it was not written" (the listed difference to the old field path, after 6b).  WriteStrategy (Write): Auto writes the tag in place (the
//     old total size, the rest padding) when the frames fit and the remaining padding is not above MaxPadding, else a rebuild with a tag of
//     10 + frames + PaddingId3v2 bytes; AlwaysRebuild always takes that size; InPlaceOnly throws Failure(Unsupported) when the plan would not be
//     in-place capable (a growing tag, too much padding, a new tag, a removed ID3v1 tag).  The decision is plan.mode: InPlace exactly when the
//     strategy is not AlwaysRebuild and the finished plan is in_place_capable() (AlwaysRebuild stays a Rebuild also when its new tag has the old
//     size by chance; Auto with a removed ID3v1 tag is a Rebuild although the ID3v2 tag keeps its size).
//   - The ID3v1 tag at the end (with the 227 bytes of an enhanced tag "TAG+" in front, if the model has one) is never created.  SecondaryTags
//     SyncExisting: rewritten by build_id3v1 when an edit touches a field ID3v1 has (else copied); the TAG+ bytes are copied, except the 60-byte
//     continuations that the new value makes stale (zeroed, with an info).  Leave: copied.  Remove: a Removed step with the reason
//     "SecondaryTagPolicy::Remove".
//   - Every other region is copied: APE and Lyrics3 tags (with an info "the APE tag was not changed"), an ID3v2 tag behind the primary one, a tag
//     that cannot be read, the data in front of and behind the audio (RangeKind::Opaque; RangeKind::Trailing is not produced), the header frame
//     (ContainerMeta), the audio (RangeKind::Audio).
// An empty EditSet gives a plan of Copy steps only (its mode follows the same rule).  Failure(Unsupported) for an unreadable primary ID3v2 tag,
// and through build_id3v2_frames for a damaged one; the other failures of
// build_id3v2_frames (ValueNotRepresentable, LimitExceeded, ...); Failure(Internal) when the layout of the model does not cover the source.
// Step 6 (plan 2026-11-14, P4): a wrapper, plan_mpeg_tags(resolve_mpeg(the edits as one segment)); the rules above are those of the resolver and of the seam
// of plan_mpeg_tags.  Its old body (commit 810ddd6) gave the vectors of tests/test_set_field_vectors.cpp.
WritePlan plan_mpeg_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config);

}  // namespace ag4
