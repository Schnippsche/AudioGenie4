// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of raw AAC files, ADTS and ADIF (step 7b, design 2026-12-24-aac-write-design.md): plan_around_audio with the start of read_aac's search for the
// tags at the end.  The changes per tag alone: the general fields become such changes in
// write/resolve_rules.*, and general fields in a set are Failure(Internal) here.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"

namespace ag4 {

// Raw AAC: ADTS streams and ADIF files.
bool is_aac(Container c) noexcept;

WritePlan plan_aac_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

}  // namespace ag4
