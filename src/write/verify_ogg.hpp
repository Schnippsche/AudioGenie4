// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The independent check of a plan for an Ogg file (step 9): the pages of the planned file against those of the original, before a byte is written.  It walks
// both files with a page walk of its own and shares no code with ogg_layout.
//
// Failure(Internal), a bug of the planner:
//   - a page of another stream, or bytes that are no valid page, are not the same bytes in the same order,
//   - a packet of the stream that is written, except its comment packet, has other bytes, another end, or another granule position,
//   - its sequence numbers start elsewhere or have other gaps, its continued, bos or eos flags do not stand where they stood,
//   - a page that was valid is none any more,
//   - and when the plan changes the pictures of a FLAC stream (ogg_pictures_changed: its PICTURE packets are then left out like the comment): the count of the metadata
//     packets does not follow, or the flag of the last block stands on another packet than the last one.
// Failure(AG4_UNSUPPORTED), no fault of the plan: a page of the old packets goes from between bytes that are no page, and those would make one together.
// The pages behind the last change are read only when the stream has more or fewer pages than before (a page there must have a new number too).

#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "write/plan.hpp"

namespace ag4 {

void verify_ogg_pages(const WritePlan& plan, const ByteSource& src, const FileModel& model, const Limits& limits);

}  // namespace ag4
