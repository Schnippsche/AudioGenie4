// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/ape_audio_plan.hpp"

#include "abi/guard.hpp"
#include "formats/ape_audio_reader.hpp"
#include "formats/wavpack_reader.hpp"
#include "write/around_audio_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

#include <string>

namespace ag4 {

bool is_ape_audio(Container c) noexcept { return c == Container::MonkeysAudio || c == Container::WavPack; }

const char* ape_audio_name(Container c) noexcept { return c == Container::MonkeysAudio ? "Monkey's Audio" : "WavPack"; }

WritePlan plan_ape_audio_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config) {
    if (!is_ape_audio(model.format.container)) throw Failure(AG4_INTERNAL, "a container this planner does not write");
    AroundAudio around;
    around.kind_of = kind_of;
    around.tag_scan_start = model.format.container == Container::MonkeysAudio ? ape_tag_scan_start : wavpack_tag_scan_start;
    WritePlan plan = plan_around_audio(model, src, edits, config, around);
    warn_still_read(plan, model, src, edits.removed_fields, config);
    tell_new_front_id3v2(plan, edits, std::string("a ") + ape_audio_name(model.format.container));
    warn_cut_audio(plan, model);
    return plan;
}

WritePlan plan_ape_audio_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    return plan_ape_audio_tags(model, src, resolve_ape_audio(model, src, edits, config), config);
}

WritePlan plan_ape_audio_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config) {
    TagEdits set;
    set.add_fields(edits);
    return plan_ape_audio_tags(model, src, set, config);
}

}  // namespace ag4
