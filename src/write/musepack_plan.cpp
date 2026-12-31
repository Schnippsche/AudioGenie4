// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/musepack_plan.hpp"

#include "abi/guard.hpp"
#include "formats/musepack_reader.hpp"
#include "write/around_audio_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

namespace ag4 {

WritePlan plan_musepack_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    if (model.format.container != Container::Musepack) throw Failure(AG4_INTERNAL, "a container this planner does not write");
    if (!edits.segments().empty()) throw Failure(AG4_INTERNAL, "general fields in a set of a Musepack file");
    AroundAudio around;
    around.kind_of = kind_of;
    around.tag_scan_start = musepack_tag_scan_start;
    const ResolvedEdits resolved(edits);
    WritePlan plan = plan_around_audio(model, src, resolved, config, around);
    tell_new_front_id3v2(plan, resolved, "a Musepack");   // FFmpeg 8.1 does not open such a file
    warn_cut_audio(plan, model);
    return plan;
}

}  // namespace ag4
