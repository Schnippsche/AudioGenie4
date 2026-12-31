// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of a WAV file (RIFF, RIFX, RF64, BW64) for changes per tag (step 4b; plan 2026-11-11-tag-level-wav.md, design 2026-11-07 Q5 to Q15 within
// 2026-11-04 N1 to N14).  A pure function: nothing is written, the verifier and the executor take the plan.  It handles:
//   - The INFO list per tag and per item (P1 to P5, Q7, Q11): the changes of `build_riff_info_changes`, in call order, encoded in the code page of the
//     first CSET; a list whose changes leave it as it is is copied (info), a list that holds no subchunk after the changes is removed (N2, info).
//   - The `id3 ` / `ID3 ` chunk (P12): `build_id3v2_changes` with strict options (rule 2: nothing is cut); the chunk keeps its ID and its version; a tag
//     that changes nothing is copied (rule 13), one without a frame is removed (N2).
//   - A tag removed (INFO list, `id3 ` chunk, `bext`, `cart`, `DISP`, a damaged one too: rule 9): the window of the chunk and the room behind it (P7, Q15):
//     in place one JUNK chunk of the same total length, else the chunk goes (Removed step), the room chunks behind it are copied and the form size is
//     patched.  `bext` warns that the file is no Broadcast Wave file any more (P11).  `bext`, `cart` and `DISP` take no changes (P11, Q12).
//   - A new INFO list or `id3 ` chunk (P9, P10): directly in front of the wave data, INFO first, each followed by `PaddingRiff` / `PaddingId3v2` of room,
//     which needs a rebuild; removed and new of one type in one set is one window at the old place (P8); one that stays empty is not written (N2, info).
//   - Several windows in one save (P6), passed to the layout in file order: in place only when every window has its in-place layout and nothing is
//     inserted, else a rebuild in which a window that has one keeps it (except under AlwaysRebuild); the form size of RIFF/RIFX at offset 4, of RF64/BW64
//     in `ds64` and the 32-bit field, as `PatchField` entries (P14, P15: RIFX writes every size big endian).
//   - The tags around the form (P13, Q6): `edge_tag_steps` of step 4a: the ID3v2 tag in front, the ID3v1, APE and Lyrics3 tags behind; removal and
//     changes, never creation.  A front tag the reader cannot read is copied, not refused.
//   - Check B (`check_tags_at_end`) runs from the end of the form, where the reader's scan of the tags behind it starts (P13).
//   - plan.mode: InPlace exactly when the strategy is not AlwaysRebuild and the layout and the plan are in place; InPlaceOnly with a plan that cannot be in
//     place: Failure(Unsupported) with the reason of the layout.
// The refusals of the form are those of the field path (`read_wav_form`, P14): they apply to a save that changes only the tags around the form as well.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"
#include "write/resolve_fields.hpp"

namespace ag4 {

// Step 6 (plan 2026-11-14, 6c): the set as the resolver gives it (resolve_wav).  A tag only the resolver changes (ResolvedEdits::seam) is built by the field
// path's codec and laid out by its rules, in the field path's order (the primary, the INFO list, the id3 chunk):
//   - the front primary by build_taken_id3v2 (not strict) and finish_front_tag; the id3 chunk as the primary by build_taken_id3v2, as a secondary by
//     build_id3v2_frames, always rewritten (E4), a new one in front of the wave data unless it holds no frame (M-b, no info);
//   - the INFO list by build_riff_info (strict as the primary, skip_unrepresentable and the CSET warnings as a secondary); a list whose bytes do not change is
//     copied, one without a subchunk is dropped (P2); a new list in front of the wave data (both new: its warnings are not told);
//   - a drop of SecondaryTags Remove by wav_drop_window (the room behind it stays); the ID3v1 tag behind the form by edge_tag_steps (the sync, cut with warnings);
//   - E3, F3 and G2 (late_warnings) behind the codecs' warnings, the resolver's region infos at their region; a form the field path does not write
//     (copy_form) is copied whole, and late_warnings follow the tags around it.
// A set of general fields alone keeps the field path's checks and mode: no check B, the windows in the order INFO, id3, decide_mode.  A tag with a change per
// tag is replayed (build_riff_info_changes, build_id3v2_changes with the resolver's batches by the field path's rules), with the rules per tag above.
WritePlan plan_wav_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config);
// The same for a set as the handle holds it: resolve_wav, then the planner.
WritePlan plan_wav_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

}  // namespace ag4
