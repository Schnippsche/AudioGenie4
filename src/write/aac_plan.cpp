// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/aac_plan.hpp"

#include "abi/guard.hpp"
#include "formats/aac_reader.hpp"
#include "write/around_audio_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

namespace ag4 {

bool is_aac(Container c) noexcept { return c == Container::AacAdts || c == Container::AacAdif; }

WritePlan plan_aac_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    if (!is_aac(model.format.container)) throw Failure(AG4_INTERNAL, "a container this planner does not write");
    if (!edits.segments().empty()) throw Failure(AG4_INTERNAL, "general fields in a set of a raw AAC file");
    AroundAudio around;
    around.kind_of = kind_of;
    around.tag_scan_start = aac_tag_scan_start;
    return plan_around_audio(model, src, ResolvedEdits(edits), config, around);
}

}  // namespace ag4
