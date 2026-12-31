// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of a native FLAC file (container Flac, M4 first slice): the general fields go into the Vorbis comment block, the room around it is
// padding, everything else is copied as it is.  A pure function: nothing is written, the verifier and the executor take the plan.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "write/plan.hpp"

namespace ag4 {

// The plan of the file after the edits.  The chain of metadata blocks is read from the headers in the source (RFC 9639 8.1); the window is the first
// VORBIS_COMMENT block with the PADDING blocks directly behind it (without a comment block: the PADDING blocks directly behind STREAMINFO, possibly
// none).  Its new content is the comment (build_vorbis_comment) and at most one PADDING block, and only the final block of the chain carries the last
// flag.  WriteStrategy (Write): Auto writes in place when comment + padding block fill exactly the old window (the padding block gets what is left,
// at least 4 bytes for a header and at most MaxPadding), else a rebuild with a padding of PaddingFlac bytes (none if that is 0); AlwaysRebuild always
// takes that layout; InPlaceOnly throws Failure(Unsupported) when the plan would not be in-place capable.  plan.mode is decided as for MPEG: InPlace
// exactly when the strategy is not AlwaysRebuild and the finished plan is in_place_capable().  An empty EditSet, and removals on a file without a
// comment, give a plan of Copy steps only.  Everything outside the window (the other blocks, the tags in front of and behind the stream, the
// frames) is copied.
// Failure(Unsupported): a chain that does not end with a flagged block inside the file, a block of type 127, no frames at the end of the chain (the
// layout has no "audio" node there), a damaged Vorbis comment; the failures of build_vorbis_comment; Failure(LimitExceeded) when a block would not
// fit the 24 bits of its size field; Failure(Internal) when the layout of the model does not cover the source.
// Step 6 (plan 2026-11-14, P4): a wrapper, plan_flac_tags(resolve_flac(the edits as one segment)); the rules above are those of the resolver and of the seam
// of plan_flac_tags.  Its old body (commit 810ddd6) gave the vectors of tests/test_set_field_vectors.cpp.
WritePlan plan_flac_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config);

}  // namespace ag4
