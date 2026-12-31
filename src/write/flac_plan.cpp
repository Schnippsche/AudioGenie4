// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/flac_plan.hpp"

#include "session/tag_edits.hpp"
#include "write/flac_tag_plan.hpp"
#include "write/resolve_fields.hpp"

namespace ag4 {

WritePlan plan_flac_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config) {
    TagEdits set;
    set.add_fields(edits);   // one segment, also when it is empty: the damaged comment is refused for it as before
    return plan_flac_tags(model, src, resolve_flac(model, src, set, config), config);
}

}  // namespace ag4
