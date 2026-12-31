// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of an MP3 file for changes per tag (concept 9, design 2026-11-04).  A pure function: nothing is written, the verifier and the
// executor take the plan.  It handles:
//   - A tag marked `removed` (any type, a damaged one included) is a Removed step with the reason "ag4_remove_tag"; every other region is copied
//     with the kind the MPEG planner gives it.  Nothing else changes: no other tag is rewritten or synchronised.
//   - The changes of an ID3v1, ID3v2 or APE tag rewrite that tag (an APE tag whose items stay as they are is copied; one without an item is
//     removed); a new tag of these types is built from its changes, a new APE tag stands in front of the Lyrics3 and ID3v1 tags at the end.
//   - Removing the ID3v1 tag while a Lyrics3 tag stays warns: players look for the Lyrics3 tag in front of the ID3v1 tag (N5).
//   - plan.mode: InPlace exactly when the strategy is not AlwaysRebuild and the plan is in_place_capable() (a removal never is); InPlaceOnly
//     with a plan that cannot be in place: Failure(Unsupported).

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/around_audio_plan.hpp"
#include "write/plan.hpp"
#include "write/resolve_fields.hpp"

namespace ag4 {

// Step 6 (plan 2026-11-14, 6b): the set as the resolver gives it.  A tag only the resolver changes (ResolvedEdits::seam) is built by the field path's entry
// point and laid out with its rules: the primary ID3v2 tag by build_id3v2_frames without strict and finish_front_tag, always written (also with no frame left:
// padding), a new one at offset 0 with the field path's InPlaceOnly refusal, or, when it holds no frame, not at all (the info "the new ID3v2 tag holds no
// frame: it was not written"; the field path wrote a tag of padding alone, the listed difference of step 6); the ID3v1 tag by id3v1_steps, cut with warnings; a drop
// of the policy is a Removed step "SecondaryTagPolicy::Remove".  A tag with a change per tag is replayed, each batch of the resolver with the field path's
// rules (ID3v2 non-strict, ID3v1 cut with warnings) and each change per tag with the per-tag rules.  The resolver's region infos are told at their region.
// A set of general fields that writes nothing gives a plan of copies (no check B), as the field path did.
WritePlan plan_mpeg_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config);
// The same for a set as the handle holds it: resolve_mpeg, then the planner.
WritePlan plan_mpeg_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

}  // namespace ag4
