// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of an AIFF or AIFF-C file for changes per tag (step 4c; plan 2026-11-12-tag-level-aiff.md P1 to P7, design 2026-11-07 Q6, Q8 to Q11, Q14,
// Q15 within 2026-11-04 N1 to N14).  A pure function: nothing is written, the verifier and the executor take the plan.  It handles:
//   - A run of text chunks (one AiffText tag, Q9) per tag and per item: the changes of `build_aiff_text_changes` in call order (P1 to P3, P6, Q10, Q11),
//     every new comment with `comment_stamp` (P2d); a run whose changes leave it as it is is copied (rule 13, decided from the replay, P2f), a run that
//     holds no chunk after the changes is removed (N2, info).  A damaged run can be removed, not changed (rule 9); a run as read above MaxTagSize + 4096
//     bytes is refused before it is read (P6).
//   - The `ID3 ` / `id3 ` chunk (as the `id3 ` chunk of WAV, P12 of 4b): `build_id3v2_changes` with strict options (rule 2); the chunk keeps its ID; a tag
//     that changes nothing is copied (rule 13), one without a frame is removed (N2).
//   - A tag removed (a run, an ID3 chunk, a damaged one too): the window of its chunks and the room behind them (Q15): in place one JUNK of the same
//     length, else the chunks go, the room stays and the form size is patched.
//   - A new run or `ID3 ` chunk (Q8, A10, O7): directly in front of the first SSND (without SSND behind the last chunk), the run first with `PaddingRiff`
//     of room, then the chunk with `PaddingId3v2`; one that stays empty is not written (N2, info).  P7: when every tag of the type is removed in the same set,
//     the new bytes take the window of the first removed one.  C2: a new chunk while an ID3 chunk without a readable tag is in the form is refused.
//   - P4: the once-per-form chunks (NAME, AUTH, "(c) ", COMT) are decided on the planned form, in file order, with the reader's rule: a run's chunk while
//     another run keeps one of its ID is Failure(Unsupported) naming the other run's tag (Q9); a written chunk behind a further chunk of its ID is
//     Failure(ValueNotRepresentable); a further chunk that becomes the first of its ID gives the warning of Q14 ("... will be read as a run of its own").
//     The offsets in these messages are those of the file as read, and the messages say so.
//   - P5 and Q14 as built: lay_out_aiff with `keep_runs_apart` (which also keeps a further chunk that becomes the first of its ID apart as a run of its
//     own); the windows of rewritten runs pass `keep_apart = aiff_text_behind`.  No P5 or Q14 layout rule of its own.
//   - The tags around the form (Q6): `edge_tag_steps` of step 4a: removal and changes, never creation.  Check B runs from the end of the form.
//   - plan.mode: InPlace exactly when the strategy is not AlwaysRebuild and the layout and the plan are in place; InPlaceOnly with a plan that cannot be in
//     place: Failure(Unsupported) with the reason of the layout.
// The refusals of the form are those of the field path (`read_aiff_form`): they apply to a save that changes only the tags around the form as well.
// Failure(Internal) only for what the call layer excludes: a new tag of another type than AiffText, Id3v2_3, Id3v2_4, Id3v2InContainer; more than one new
// run or chunk; a new run beside a run that stays; a new chunk beside a readable chunk that stays; an edit that names a tag neither in the form nor around
// it, or a change of a tag of the form this planner does not write; the codec's target that names no item; and the reader invariants (every AiffText tag
// is a run, every ID3 tag lies in a chunk of the form).

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"
#include "write/resolve_fields.hpp"

#include <cstdint>

namespace ag4 {

// Step 6 (plan 2026-11-14, 6d): the set as the resolver gives it (resolve_aiff).  A tag only the resolver changes (ResolvedEdits::seam), and the runs of text
// chunks no change per tag names, are built by the field path's codecs and laid out by its rules, in the field path's order:
//   - the front primary by build_taken_id3v2 (not strict) and finish_front_tag; the ID3 chunk as the primary by build_taken_id3v2, as a secondary by
//     build_id3v2_frames, always rewritten (E4), a new one in front of SSND unless it holds no frame (M-b, no info);
//   - the text by aiff_change_text over the runs the set leaves (ResolvedEdits::aiff_text): per run of the seam the field path's bytes (a run whose bytes do
//     not change is not rewritten, a run without a chunk left is dropped, P2), the further chunks it drops, B2 under Remove, a new run of the resolver in front
//     of SSND (its warnings are not told);
//   - a drop of SecondaryTags Remove by aiff_drop_window (the room behind it stays); the ID3v1 tag behind the form by edge_tag_steps (the sync, cut with
//     warnings); E3, F3 and G2 (late_warnings) behind the codecs' warnings; a form the field path does not write (copy_form) is copied whole.
// The runs keep their boundaries for every set (lay_out_aiff with keep_runs_apart; the field path joined them: the one listed difference of 6d).  A set of
// general fields alone keeps the field path's checks and mode: no P4 and no check B, the windows in the field path's order, decide_mode.  A run or an ID3 chunk
// with a change per tag is replayed (build_aiff_text_changes and build_id3v2_changes with the resolver's batches by the field path's rules), with the rules
// per tag above.
WritePlan plan_aiff_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config, uint32_t comment_stamp);
// The same for a set as the handle holds it: resolve_aiff, then the planner.
WritePlan plan_aiff_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config, uint32_t comment_stamp);

}  // namespace ag4
