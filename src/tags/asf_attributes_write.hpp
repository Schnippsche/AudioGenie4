// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The four attribute objects of ASF files as a writer (step 10, plan docs/formats/asf-write.md, G7 to G13): the whole object from the tag of
// the model and the changes per tag and per item.  The inverse of read_asf_attributes.  A record that no change names keeps its bytes.

#include "core/enums.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/tags.hpp"
#include "session/tag_edits.hpp"
#include "tags/asf_attributes.hpp"
#include "tags/mp4_ilst_write.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

struct AsfBuilt {
    std::vector<std::byte> object;   // with its 24 header bytes; empty: no item is left
    std::vector<std::string> infos, warnings;
    bool unchanged = false;          // the object as it was read
};

// The Language List of the file: a record names its language by its place there.  A new language goes to the end (G10).
struct AsfLanguages {
    std::vector<std::string> names;
    bool can_grow = false;           // false: the file has no list, or one whose end is not where its count says
};

std::optional<AsfAttributeObject> asf_attribute_object(TagType type);
TagType asf_tag_type(AsfAttributeObject which);
// "Extended Content Description" ...: the name for the messages.
const char* asf_object_name(AsfAttributeObject which);
bool asf_is_picture_key(const std::string& key);
// UTF-16LE with the NUL at the end that the specification recommends; `key` is for the message of a text that cannot be written.
std::vector<std::byte> asf_text_bytes(const std::string& key, const std::string& text);

// What a call can tell before the save: Failure(Unsupported) for a field without a place in this object (the message names the one that has it),
// Failure(InvalidArgument) for a slash too many.  `value` null: a removal.
void asf_check_field(AsfAttributeObject which, Field field, const std::string* value);

// The object after the changes, in call order; the rules of call order, of IDs and of runs of fields are those of build_mp4_mdta.  `tag` null: a new object (`src`
// is not read).  Failure(Unsupported) for a damaged tag, Failure(ValueNotRepresentable) for a text the type of the attribute cannot hold, Failure(ValueTooLarge) for a
// value whose length does not fit its field, Failure(LimitExceeded).
AsfBuilt build_asf_attributes(AsfAttributeObject which, const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, AsfLanguages& languages,
                              const Limits& limits);
// The attributes as the changes so far leave them.  Refuses what the save would refuse.
std::vector<Mp4LiveItem> asf_live_attributes(AsfAttributeObject which, const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, AsfLanguages languages,
                                             const Limits& limits);

}  // namespace ag4
