// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The entries a map names (config/field_map.hpp) in the tags: which one a text stands for, which items of a tag are it, what it holds, and whether a tag has a place for it.

#include "config/field_map.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"
#include "tags/check_field.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

// The entry of a text such as "TPE2", "TXXX:Mood" or "----:com.apple.iTunes:Mood"; Failure when this kind of tag has no such entry for a text.
MapEntry parse_entry(MapKind kind, std::string_view text);
std::string shown_entry(MapKind kind, const MapEntry& entry);

// The entry a kind of tag has for a name nobody defined; nothing where a tag has no free entries, or none of this name.
std::optional<MapEntry> free_entry(MapKind kind, const std::string& name);

// Whether an item of the tag is this entry, whatever it holds.  Names that are free text count without regard to case.
bool entry_matches(const TagInstance& tag, const Item& item, const MapEntry& entry);
bool entry_matches(TagType type, const std::string& key, const std::string& description, const MapEntry& entry);

// The values of the entry in the tag, those that are not empty: all of a list, the first item where a tag has one per name.
std::vector<std::string> entry_values(const TagInstance& tag, const MapEntry& entry);

// Whether a tag of the type can hold the entry, and whether it is one of its version (TMOO is ID3v2.4 alone, and is written into an ID3v2.3 tag with a warning).
bool entry_has_place(TagType type, const MapEntry& entry);
bool entry_of_version(TagType type, const TagFlavour& flavour, const MapEntry& entry);

// Failure when the entry cannot hold the value, as far as that can be said without the file.
void check_entry_value(TagType type, const TagFlavour& flavour, const MapEntry& entry, const std::string& value);

// What a set (`value`) or a removal of the field is in a tag of the type, in the order it is applied.  Without a map it is the change of the field.  `tag`: the tag as it is in the
// file, null for a new one: an entry of the other ID3v2 version is written where the tag holds it.  Empty: the tag has no place for the field.
std::vector<TagChange> changes_of_field(const FieldView& view, TagType type, const TagFlavour& flavour, const TagInstance* tag, Field field, const std::string* value);

// Whether two changes of fields write the same place in a tag of the type.
bool same_place(TagType type, const TagChange& a, const TagChange& b);

// The field an entry of an ID3v1 tag is: its slots are written as fields.
Field id3v1_slot(const MapEntry& entry);

}  // namespace ag4
