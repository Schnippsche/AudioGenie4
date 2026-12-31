// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The general fields (concept chapter 9): per field the first tag in the order ID3v2 -> APE -> ID3v1 -> Lyrics3 (in a FLAC file the Vorbis comment
// first; in an MP4 file iTunes ilst -> mdta -> QuickTime user data -> 3GPP asset boxes -> ID32) that has a value for it, with
// the mapping of each tag type.  A field is present in a tag if an item of the mapping exists with at least one non-empty value.

#include "config/field_map.hpp"
#include "core/enums.hpp"

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

struct FileModel;
struct RuleList;
struct TagInstance;

// The values of a field (several where the tag holds a list), or none.
// `view`: the map and the names of the fields.
// `read`: the tags to ask and their order (config/tag_rules.hpp); nullptr or an automatic list: the order of the container.
std::vector<std::string> field_values(const FileModel& model, Field field, const RuleList* read = nullptr, const FieldView& view = {});

// The tag `field_values(model, field)` reads the field from, by the same priority; with `among`, the tag it would read from if the file held only the tags `among` accepts.  nullptr: no tag gives a value.
const TagInstance* field_source(const FileModel& model, Field field, const std::function<bool(const TagInstance&)>& among = {}, const RuleList* read = nullptr, const FieldView& view = {});

// The values of a field in one tag, without the priority.
// The year of a date as the field Year gives it.
std::string year_of_date(const std::string& date);
std::vector<std::string> field_values(const TagInstance& tag, Field field);
// The same by the map of the view: the first entry of the line that has a value; a named field has no other way.
std::vector<std::string> field_values(const TagInstance& tag, Field field, const FieldView& view);

// The Comment of the AIFF text chunks of a file (C1), across all its AiffText tags: the first non-empty comment of a COMT, in any run, else the first non-empty ANNO.
std::vector<std::string> aiff_comment_values(const FileModel& model);

// The APE keys a field is read from, the key a new item gets first (A1).  Empty for Field::None; Rating has {"Rating"} for the reader only.
std::span<const std::string_view> ape_field_keys(Field f);

// Whether an attribute of an ASF file is the one of this name: the names differ by case (specification 3.11), but those of the ReplayGain, which programs write in both.
bool asf_is_name(std::string_view name, std::string_view field_name);

// The genre names of a TCON value: "(17)" and "(17)(6)" (ID3v2.3), "17" (ID3v2.4), "(4)Eurodisco" (a refinement: the text), "((text" (an
// escaped parenthesis), "(RX)" Remix and "(CR)" Cover, or the text itself.
std::vector<std::string> resolve_genre(std::string_view tcon);

}  // namespace ag4
