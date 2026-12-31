// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The plan verifier of concept 6.2 (M3 slice): before a byte is written the executor and the API layer prove that the plan loses no byte and does
// not touch the audio.  A plan that fails here is a bug of its planner (Failure(Internal)); a size problem is Failure(LimitExceeded).
//
// What is checked, in this order, each failure with its own message:
//   0. `audio` is exact (else Internal); its ranges are sorted (MP4, in_sample_order: a sorted copy is checked), disjoint, not empty (as ranges_valid) and inside
//      [0, old_size) (else Internal).
//   1. The shape of every step: a Copy has length > 0 and no bytes; a Removed has no bytes and a non-empty reason; bytes only in an Emit; an Emit
//      has a non-empty source range or non-empty bytes (an Emit of nothing at nothing is noise and refused); no Emit or Removed has the RangeKind
//      Audio (audio is only ever copied).
//   2. Coverage of the original: the sources of the steps, taken in order, tile [0, old_size) exactly once and in order.  Every step begins where
//      the previous one ended (an Emit with an empty source is an insertion: it consumes nothing); no gap, no overlap, no step backwards, the last
//      step ends at old_size.  Tail data behind the audio is covered like everything else.
//   3. Audio containment (touching audio ranges count as one; concept 6.2 rule 2: "contained, unchanged and in the same order, in a CopyRange of the plan"): every step whose source
//      shares at least one byte with an audio range is a Copy, and no insertion lies strictly inside an audio range.  Because the sources tile the
//      original in order, the bytes of each audio range then reach the new file through consecutive Copy steps (one Copy may span several audio
//      ranges and the junk between them; an audio range may be split over adjacent Copies), unchanged and contiguous, and the audio ranges
//      appear in the new file in the order they had.  What lies BETWEEN two audio ranges (an Emit, a Removed) may change; the absolute
//      position of the audio may change too (a rebuild moves it), and so may the distance between two ranges.
//   4. Arithmetic: new_size() and changed_bytes() with checked sums (overflow: LimitExceeded).
//   4b. Patches (concept 6.2 rule 3, after the arithmetic): every PatchField lies inside the bytes of one Emit of RangeKind ContainerMeta, its width is
//      4 or 8, patches of one step do not overlap, a 4-byte value fits 32 bits (else LimitExceeded), its steps [from_step, to_step) exist, and the value
//      equals their length in the new file less `skip`, recomputed from the steps (else Internal).  The step range is the planner's: the rule checks the
//      value against that range, not that the range is the form (the planner's tests do).
//   5. Limits: an Emit (of any RangeKind) that is_id3v2_tag_bytes (begins with "ID3", a version byte 2 to 4, 10 bytes at least; the chunk header
//      "ID3 " of RIFF/IFF is none) is a whole ID3v2 tag (with a footer that copies the header when its flag says so): at most 2^28 - 1 + 10 bytes (the
//      synchsafe limit) and at most limits.max_tag_size (LimitExceeded), a valid synchsafe size field with 10 + size (+ 10 for the footer) == length (Internal).  Any
//      Emit of more than limits.max_tag_size + 4096 bytes is LimitExceeded.
//   6. mode == InPlace requires in_place_capable() (Internal).
// Not yet checked (later tasks): preconditions on free space and links.
// `model` is the model of the original; the slice needs nothing of it beyond what `audio` and the plan say.

#include "core/limits.hpp"
#include "model/model.hpp"
#include "write/plan.hpp"

namespace ag4 {

// The size rules of a whole ID3v2 tag Emit, separate so that they are testable with a number (no 256 MiB buffer): LimitExceeded if the total size
// is above 2^28 - 1 + 10 (the synchsafe limit; message names "synchsafe limit") or above limits.max_tag_size (message names "max_tag_size").
void check_id3v2_emit_size(uint64_t total_size, const Limits& limits);

void verify_plan(const WritePlan& plan, const FileModel& model, const AudioRanges& audio, const Limits& limits);

}  // namespace ag4
