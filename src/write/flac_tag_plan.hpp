// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of a native FLAC file for changes per tag (design 2026-11-07, plan 2026-11-07-tag-level-flac).  A pure function: nothing is written, the
// verifier and the executor take the plan.  It handles:
//   - The Vorbis comment: removed, its block becomes room (Q5), with a warning when the chain holds a further VORBIS_COMMENT block, which the reader will
//     then take for the comment (Q14); changed, rewritten by build_vorbis_comment_changes, or copied with an info when the fields stay as they are; new,
//     directly behind STREAMINFO, or at the place of the old one when that is removed in the same set (P7).  A damaged comment can be removed, not changed.
//   - A run of PICTURE blocks: removed, it becomes room (Q13).  Changed per block (P12 of the pictures plan): the window runs from the first removed block
//     (the end of the run when it only gains pictures) to the end of the run, and holds the blocks of it that stay, copied, then the added blocks in call
//     order; every block removed and none added removes the run, with an info.  A run with only withdrawn adds is copied (P20).  The boundary rule of
//     P12 (two runs never join) is the layout's, decided on the planned chain.
//   - A new run (P13): at the place of the first run of the file when every run goes (a); else behind the comment as the set leaves it, in the comment's
//     window when it has one (b); else behind STREAMINFO, in the window of a new comment (c).  A new run without a block is not written, with an info (N2).
//   - Failure(Internal) for what the API refuses before (P18): a field change or another item operation of a run, a new tag of another type than the
//     comment and the run (P10), a second new one of either, a new run beside a run that stays, an added picture without its image or of no known format,
//     and an added picture in a tag around the stream.
//   - The tags around the stream (ID3v2 in front, APE, Lyrics3, ID3v1 behind): removed or changed with the codecs of the MPEG path, never created (Q6).
//   - The windows of the chain in one layout (P5, P6): the plan is in place only when every window keeps its in-place layout; exactly the final block of the
//     new chain carries the last flag.  P8: check B scans the new file from the first frame.  P9: the codec applies the limits of the comment.
//   - plan.mode: InPlace exactly when the strategy is not AlwaysRebuild, the plan is in_place_capable() and every window kept its in-place layout; InPlaceOnly with a plan that cannot be in place:
//     Failure(Unsupported), with the reason of the layout when it is the chain that cannot.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/resolve_fields.hpp"
#include "write/plan.hpp"

namespace ag4 {

// Step 6 (plan 2026-11-14, P2, P8): the set as the resolver gives it.  A comment that only the resolver changes is built by build_vorbis_comment and always
// written, as the field path did; a set without a change per tag (general fields alone) runs no check B, keeps the field path's mode (InPlace exactly when the
// strategy is not AlwaysRebuild and the plan is in_place_capable()), and copies every region when the resolver made no batch.  The resolver's messages come first.
WritePlan plan_flac_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config);
// The same for a set as the handle holds it: resolve_flac, then the planner.
WritePlan plan_flac_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

}  // namespace ag4
