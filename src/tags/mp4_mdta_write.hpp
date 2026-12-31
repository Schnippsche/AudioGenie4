// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The QuickTime metadata (`mdta`) of MP4 files as a writer (step 8b, plan docs/formats/mp4-write.md, S28 to S32 and S35): the boxes
// `keys` and `ilst` from the tag of the model and the changes per tag and per item.  The inverse of read_mp4_mdta.  An item names its key by its index in `keys`:
// a new key is appended, and no entry goes or moves while an item is left.

#include "core/enums.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/tags.hpp"
#include "session/tag_edits.hpp"
#include "tags/mp4_ilst_write.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

struct Mp4MdtaBuilt {
    std::vector<std::byte> boxes;   // from the first to the last of `keys` and `ilst`, the boxes between them included; empty: a new tag that holds nothing
    ByteRange replaces;             // that range of the file; length 0 for a new tag
    std::vector<std::string> infos, warnings;
    bool empty = false;             // no item is left: an empty `keys` and an empty `ilst` (S31)
    bool unchanged = false;         // the boxes as they were read
};

// S28: any text but "" and "#<number>", which the reader gives to an item without a key.
bool mp4_valid_mdta_key(std::string_view key);
// S35: the items of a general field, the one a new value is written under first; empty for a field that has no item here.
std::vector<std::string> mp4_mdta_field_keys(Field field);
// What a call can tell before the save: Failure(Unsupported) for a field without an item, Failure(InvalidArgument) for a slash too many.  `value` null: a removal.
void mp4_check_mdta_field(Field field, const std::string* value);

// The boxes after the changes, in call order.  `tag` null: a new tag (`src` is not read).  `boxes`: the range of the boxes of the file (without the tags around
// them).  Failure(Unsupported) for a damaged tag.
Mp4MdtaBuilt build_mp4_mdta(const TagInstance* tag, const ByteSource& src, ByteRange boxes, const std::vector<TagChange>& changes, const Limits& limits);
// The same for a tag that goes as a whole; a damaged one too.
Mp4MdtaBuilt remove_mp4_mdta(const TagInstance& tag, const ByteSource& src, ByteRange boxes, const Limits& limits);
// The items as the changes so far leave them.  Refuses what the save would refuse.  `source` is asked only for a tag of the file.
std::vector<Mp4LiveItem> mp4_live_mdta(const TagInstance* tag, const std::vector<TagChange>& changes, const Mp4SourceOf& source, ByteRange boxes, const Limits& limits);

}  // namespace ag4
