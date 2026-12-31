// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Writing the tags of ASF files (step 10, plan docs/formats/asf-write.md): the four attribute objects of the header and the tags around the
// file (ID3v2, APE, ID3v1).  Only calls per tag; the general fields are refused by the API (G15).

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"

namespace ag4 {

// The rules: G1 to G16 of the plan.  Failure(Unsupported): what lay_out_asf_header and the codec refuse, a new tag of another type, a new tag behind a Data Object
// that has no end by its size.
WritePlan plan_asf_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

}  // namespace ag4
