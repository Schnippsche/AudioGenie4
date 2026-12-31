// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The independent check of a plan for an ASF file (step 10): the objects of the header of the planned file against those of the original, before a byte is
// written.  It walks both files with an object walk of its own and shares no code with asf_layout.
//
// Where a run of objects ends: at the end of the object that holds it, or at the first place where no object fits (fewer than 24 bytes left, a size below 24 or
// past the end); what stands from there to the end is compared as bytes.
//
// Failure(Internal), a bug of the planner:
//   - the objects that are neither attribute objects nor padding are not the same bytes in the same order.  What may differ: the File Size of the File Properties Object, the
//     two sizes of a Header Extension Object, further languages behind those of a Language List Object, and one new Header Extension Object behind the last object of a
//     header without one,
//   - an attribute object the caller did not name (WritePlan::named_objects) is gone, or has other bytes, or its order among those is another one,
//   - the size of the header or of an extension, the number of objects or the File Size does not follow,
//   - anything behind the header up to the tags at the end of the file is not copied whole.

#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "write/plan.hpp"

namespace ag4 {

void verify_asf_header(const WritePlan& plan, const ByteSource& src, const FileModel& model, const Limits& limits);

}  // namespace ag4
