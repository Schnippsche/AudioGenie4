// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The QuickTime text items and the 3GPP asset boxes of `udta` as a writer (step 8b, plan docs/formats/mp4-write.md, S20 to S27 and S35):
// the run of adjacent boxes from the tag of the model and the changes per tag and per item.  The inverse of read_qt_udta and read_3gpp_assets.  Every box no
// change names keeps its bytes.
//
// A QuickTime text item is a box with one record per language; a 3GPP box holds one item.  The identity is the key and the language, where the box has one.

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

struct Mp4UserDataBuilt {
    std::vector<std::byte> boxes;   // the whole run; empty: no item is left (S6)
    std::vector<std::string> infos, warnings;
    bool unchanged = false;         // the boxes as they were read
};

// `type` is Mp4Udta or Asset3gpp everywhere below.

// S21, S24: (c) and three characters (or "0xA9" and six hexadecimal digits); the name of a 3GPP box.
bool mp4_valid_user_key(TagType type, std::string_view key);
// What a call can tell before the save: Failure(InvalidArgument) for a key or a language the tag type does not have, Failure(ValueNotRepresentable) and
// Failure(ValueTooLarge) for a value no item of this key and language can hold, Failure(Unsupported) for a text of `thmb`.  `text` null: the key and the language alone.
void mp4_check_user_data_item(TagType type, const std::string& key, const std::string& language, const std::string* text);
// The same for the bytes of ag4_set_item_bytes (S22, S25).
void mp4_check_user_data_bytes(TagType type, const std::string& key, const std::vector<std::byte>& bytes);
// S35: the items of a general field, the one a new value is written under first; empty for a field the tag type does not hold.
std::vector<std::string> mp4_user_field_keys(TagType type, Field field);
// Failure(Unsupported) for a field the tag type does not hold; the value as above.  `value` null: a removal.
void mp4_check_user_field(TagType type, Field field, const std::string* value);

// The boxes after the changes, in call order.  `tag` null: a new tag (`src` is not read).  Failure(Unsupported) for a damaged tag.
Mp4UserDataBuilt build_mp4_user_data(TagType type, const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits);
// The items as the changes so far leave them.  Refuses what the save would refuse.  `source` is asked only for a tag of the file.
std::vector<Mp4LiveItem> mp4_live_user_data(TagType type, const TagInstance* tag, const std::vector<TagChange>& changes, const Mp4SourceOf& source, const Limits& limits);

}  // namespace ag4
