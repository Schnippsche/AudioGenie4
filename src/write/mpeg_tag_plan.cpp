// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/mpeg_tag_plan.hpp"

#include "write/plan_regions.hpp"

namespace ag4 {

WritePlan plan_mpeg_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    return plan_mpeg_tags(model, src, resolve_mpeg(model, src, edits, config), config);
}

WritePlan plan_mpeg_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config) {
    return plan_around_audio(model, src, edits, config, AroundAudio{mpeg_kind_of, nullptr});
}

}  // namespace ag4
