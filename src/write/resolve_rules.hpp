// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The writing side of the rules of the general fields (docs/formats/tag-rules.md, W1 to W7 and X1 to X4): the journal of ag4_set_field and
// ag4_remove_field becomes changes per tag, as the lists of the format group say, and the planners per tag write them.  It serves every group with a list, and raw AAC, TTA, Ogg, ASF
// and MP4 files without one, whose defaults are lists; the resolvers of resolve_fields.* serve the other groups while their lists are empty.

#include "config/tag_rules.hpp"
#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "write/plan.hpp"

namespace ag4 {

// Whether general fields in this container are written by rules under this configuration.
bool written_by_rules(Container container, const ConfigValues& config);
// The same for one set: also when a field of it has a map, a list of its own or a name of the caller.
bool written_by_rules(Container container, const ConfigValues& config, const TagEdits& edits);

// Whether the field can be written at all: false when its Write list names no tag ("None").
bool general_fields_writable(Container container, const ConfigValues& config, const FieldView& view, Field field);

// The plan of a set of changes with general fields (written_by_rules); `comment_stamp`: the time of a new comment in an AIFF file (aiff_time_stamp).  The refusals: Failure(Unsupported) for "None", for a field no tag of the list takes and for a tag that
// cannot be read or made; the status of the codec for a value the only tag that has a place for it cannot hold.
WritePlan plan_by_rules(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config, uint32_t comment_stamp = 0);

}  // namespace ag4
