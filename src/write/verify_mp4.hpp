// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The independent check of a plan for an MP4 file (step 8a, Task 3): the boxes and the positions of the planned file against those of the original, before
// a byte is written.  It walks both files with a box walk of its own: no code of mp4_layout and none of walk_boxes, so that an error there is not repeated here.
//
// Failure(Internal), a bug of the planner:
//   - the boxes of the planned file do not tile it (bytes that form no box, more or fewer than in the original; damaged ones
//     of which the plan copies no byte may be gone, and those behind the last box may become a part of a tag),
//   - an `mdat` is not copied whole, or does not stand where the plan puts it,
//   - the tracks (their IDs, in order) or the tables (their paths, kinds and numbers of entries, in order) differ,
//   - an entry of `stco`, `co64`, `saio` or `iloc` (construction method 0) is not the new place of its old target.  Entries whose data lie in another file
//     (`dref`) must keep their value.  When the plan moves nothing, every entry must keep its value, and the byte it names must be copied; a value behind
//     the end of the file names none.
//   - a run (`trun`) or a `saio` of a fragment, an entry of `tfra` or a reference of `sidx` is not the new place of its old target, or anything else in these boxes differs.
//     What pointed at nothing before stays as it was;
//   - the plan moves bytes of a file with such a box or a table that cannot be read.
// The tables are read in windows of 64 KiB.

#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "write/plan.hpp"

namespace ag4 {

void verify_mp4_positions(const WritePlan& plan, const ByteSource& src, const Limits& limits);

// The ranges a save protects and checks: the exact audio ranges; for an MP4 file without a sound track the payloads of its `mdat` boxes (decision O2, owner,
// 2026-12-25), sorted.
AudioRanges ranges_to_protect(const ByteSource& src, const FileModel& model, const Limits& limits);

}  // namespace ag4
