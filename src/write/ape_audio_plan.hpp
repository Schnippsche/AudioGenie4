// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of Monkey's Audio and WavPack files (step 7a, design 2026-12-23-ape-wavpack-write-design.md): plan_around_audio with
//   - the check of the tags at the end from where the reader of the new file starts its scan (behind the parts in front of the frames, behind the header of the
//     first block), so that bytes inside them are never taken for a tag, and a new tag that would fill a cut header part is refused (Q7);
//   - the warning of B8: a tag written at the end of a file whose audio is cut off.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"
#include "write/resolve_fields.hpp"

namespace ag4 {

// Monkey's Audio and WavPack.
bool is_ape_audio(Container c) noexcept;

// "Monkey's Audio" or "WavPack", for the messages.
const char* ape_audio_name(Container c) noexcept;

WritePlan plan_ape_audio_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config);
// The same for a set as the handle holds it: resolve_ape_audio, then the planner.
WritePlan plan_ape_audio_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

// The general fields alone (one segment), for the tests and fuzz_write, as plan_mpeg_save.
WritePlan plan_ape_audio_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config);

}  // namespace ag4
