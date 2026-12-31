// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/wav_plan.hpp"

#include "session/tag_edits.hpp"
#include "write/resolve_fields.hpp"
#include "write/wav_tag_plan.hpp"

namespace ag4 {

// Step 6 (plan 2026-11-14, P4, 6c): the field path is a wrapper over the resolver and the planner per tag; its rules live in resolve_wav and in the seam of
// plan_wav_tags.  The frozen field path of commit 810ddd6 gave the vectors of tests/test_set_field_vectors.cpp.
WritePlan plan_wav_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config) {
    TagEdits set;
    set.add_fields(edits);   // one segment, also when it is empty: an empty set copies the file as before
    return plan_wav_tags(model, src, resolve_wav(model, src, set, config), config);
}

}  // namespace ag4
