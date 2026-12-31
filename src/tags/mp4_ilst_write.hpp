// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The iTunes metadata of MP4 files as a writer (step 8a, plan docs/formats/mp4-write.md, S1 to S6 and S14): the `ilst` box from the
// tag of the model and the changes per tag and per item.  The inverse of read_mp4_ilst.  Every item no change names keeps its bytes, `free` boxes inside the
// list too.  The item boxes of the file and the items of the model are paired by the offset of the box and the rank of the `data` atom in it.

#include "core/enums.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/tags.hpp"
#include "session/tag_edits.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

struct Mp4IlstBuilt {
    std::vector<std::byte> box;            // the whole ilst box; empty: no item is left (S6)
    std::vector<std::string> infos;        // "the item gnre was removed: ..."
    std::vector<std::string> warnings;
    bool unchanged = false;                // the box as it was read
    bool gapless_changed = false;          // iTunSMPB was changed, made or removed (S14)
};

// S1: four characters from 0x20 to 0x7E or the (c) sign (the byte 0xA9), "0x" and eight hexadecimal digits, or "----:<mean>:<name>".  `free`, `skip` and the
// bare `----` are no keys.
bool mp4_valid_key(std::string_view key);

// The key as the reader shows it: "0xA96E616D" is "(c)nam".  The key must be valid.
std::string mp4_shown_key(std::string_view key);

// The keys of a general field, the one it is written under first; empty for a field that is not written (Rating, None).  Year and Date share (c)day, a number
// and its total share trkn or disk.
std::vector<std::string> mp4_field_keys(Field field);

// What a call can tell from the value alone, before the save: Failure(ValueNotRepresentable) for a value the item of `key` can never hold (S3),
// Failure(InvalidArgument) for a second slash.  The width of an item in the file is seen at the save.
void mp4_check_text(std::string_view key, std::string_view value);
// The same for a field; Failure(Unsupported) for Rating.  `value` null: a removal.
void mp4_check_field(Field field, const std::string* value);

// The box after the changes, in call order; the rules of call order, of IDs and of batches of fields are those of build_vorbis_comment_changes.  `tag` null: a new
// list.  Failure(Unsupported) for a damaged tag, Rating, a further value of an item that is no text; Failure(ValueNotRepresentable) for a number that does not fit;
// Failure(LimitExceeded) for more items than limits.max_items_per_tag or a box above limits.max_tag_size.
Mp4IlstBuilt build_mp4_ilst(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits);

// One live value of the list after the changes so far: the IDs that reach it, its key as shown and its kind.
struct Mp4LiveItem {
    std::vector<uint64_t> ids;
    std::string key;
    ItemKind kind = ItemKind::Text;
    std::string language{};   // user data and 3GPP boxes: as the reader shows it
};

// The values of the list as the changes leave them, from the model and the changes: what the calls need between two saves.  Refuses what the save would refuse.
// `source` gives the file and is asked only when a change depends on a stored value: the width of a number, the other half of trkn or disk.
using Mp4SourceOf = std::function<const ByteSource&()>;
std::vector<Mp4LiveItem> mp4_live_items(const TagInstance* tag, const std::vector<TagChange>& changes, const Mp4SourceOf& source);

// Whether the tag holds the gapless data of iTunes (S14): removing the whole tag removes them.
bool mp4_holds_gapless(const TagInstance& tag);
const char* mp4_gapless_warning();

}  // namespace ag4
