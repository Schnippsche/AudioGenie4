// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What an ID of a handle names (concept 5.2: tags, items and pictures have IDs that stay valid until the next successful save and are never used twice).  assign_ids gives
// them as id_base + 1 and up, without gaps, so the index is a vector, built once per handle.  A save that wrote nothing keeps the model and its IDs.

#include "model/model.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

struct ag4_file;

namespace ag4 {

struct IdEntry {
    enum class What : uint8_t { None, Tag, Item, Picture };
    What what = What::None;
    size_t tag_index = 0;              // the tag of a tag, an item or a picture
    const Item* item = nullptr;        // an item
    size_t picture_index = 0;          // a picture
    uint64_t parent_id = 0;            // an item: the item it is a subframe of (0 at the top level)
};

// `base`: the IDs of the model are base + 1 and up; the index is relative to it.
std::vector<IdEntry> build_id_index(const FileModel& model, uint64_t base = 0);

// The entry of an ID of the handle; Failure(NotFound) if the ID names nothing of that kind (`name`: "tag", "item", "picture").
const IdEntry& lookup_id(const ag4_file& file, int64_t id, IdEntry::What what, const char* name);

}  // namespace ag4
