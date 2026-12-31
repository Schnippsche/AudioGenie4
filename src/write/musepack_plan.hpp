// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of Musepack files, SV7 and SV8 (step 12, plan 2026-12-29-musepack.md, G10): plan_around_audio with the start of read_musepack's search for the tags
// at the end, the info about a new ID3v2 tag in front and the warning for a tag written behind audio that is cut off.  The changes per tag alone: the general
// fields become such changes in write/resolve_rules.*, and general fields in a set are Failure(Internal) here.  The chapters and the gain in the stream are parts
// of the audio region: no change reaches them.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"

namespace ag4 {

WritePlan plan_musepack_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

}  // namespace ag4
