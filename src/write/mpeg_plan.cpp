// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/mpeg_plan.hpp"

#include "session/tag_edits.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/resolve_fields.hpp"

namespace ag4 {

WritePlan plan_mpeg_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config) {
    TagEdits set;
    set.add_fields(edits);   // one segment, also when it is empty: an empty set copies the file as before
    return plan_mpeg_tags(model, src, resolve_mpeg(model, src, set, config), config);
}

}  // namespace ag4
