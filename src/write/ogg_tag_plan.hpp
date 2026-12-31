// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Writing the tags of Ogg files (step 9, plan docs/formats/ogg-write.md): the comment packet of the first audio stream, the PICTURE
// packets of a FLAC stream, and the tags around the pages (ID3v2, APE, ID3v1).  Only calls per tag; the general fields are refused by the API (G11).

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"

namespace ag4 {

// The rules: G1 to G12 of the plan.  A removed comment leaves its packet, which every codec requires, with the vendor text and no field (G8).
// Failure(Unsupported): what lay_out_ogg refuses, a change of a damaged comment, a new tag of another type.
WritePlan plan_ogg_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

}  // namespace ag4
