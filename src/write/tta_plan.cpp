// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/tta_plan.hpp"

#include "abi/guard.hpp"
#include "formats/tta_reader.hpp"
#include "write/around_audio_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

namespace ag4 {

WritePlan plan_tta_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    if (model.format.container != Container::Tta) throw Failure(AG4_INTERNAL, "a container this planner does not write");
    if (!edits.segments().empty()) throw Failure(AG4_INTERNAL, "general fields in a set of a TTA file");
    AroundAudio around;
    around.kind_of = kind_of;
    around.tag_scan_start = tta_tag_scan_start;
    WritePlan plan = plan_around_audio(model, src, ResolvedEdits(edits), config, around);
    warn_cut_audio(plan, model);
    return plan;
}

}  // namespace ag4
