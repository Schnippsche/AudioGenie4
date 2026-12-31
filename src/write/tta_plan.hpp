// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of TTA files (step 11, plan 2026-12-27-tta.md, G5, G6, G9): plan_around_audio with the start of read_tta's search for the tags at the end, and the
// warning for a tag written behind audio that is cut off.  The changes per tag alone: the general fields become such changes in write/resolve_rules.*, and
// general fields in a set are Failure(Internal) here.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"

namespace ag4 {

WritePlan plan_tta_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

}  // namespace ag4
