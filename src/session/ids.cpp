// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/ids.hpp"

#include "abi/guard.hpp"
#include "session/file.hpp"

#include <algorithm>
#include <string>

namespace ag4 {
namespace {

void largest_item_id(const std::vector<Item>& items, uint64_t base, uint64_t& largest) {
    for (const Item& i : items) {
        largest = std::max(largest, i.id - base);
        largest_item_id(i.children, base, largest);
    }
}

void index_items(std::vector<IdEntry>& index, const std::vector<Item>& items, size_t tag_index, uint64_t parent, uint64_t base) {
    for (const Item& item : items) {
        IdEntry& e = index[static_cast<size_t>(item.id - base)];
        e.what = IdEntry::What::Item;
        e.tag_index = tag_index;
        e.item = &item;
        e.parent_id = parent;
        index_items(index, item.children, tag_index, item.id, base);
    }
}

}  // namespace

std::vector<IdEntry> build_id_index(const FileModel& m, uint64_t base) {
    uint64_t largest = 0;
    for (const TagInstance& t : m.tags) {
        largest = std::max(largest, t.id - base);
        largest_item_id(t.items, base, largest);
    }
    for (const PictureInfo& p : m.pictures) largest = std::max(largest, p.id - base);
    std::vector<IdEntry> index(static_cast<size_t>(largest) + 1);
    for (size_t t = 0; t < m.tags.size(); ++t) {
        IdEntry& e = index[static_cast<size_t>(m.tags[t].id - base)];
        e.what = IdEntry::What::Tag;
        e.tag_index = t;
        index_items(index, m.tags[t].items, t, 0, base);
    }
    for (size_t p = 0; p < m.pictures.size(); ++p) {
        IdEntry& e = index[static_cast<size_t>(m.pictures[p].id - base)];
        e.what = IdEntry::What::Picture;
        e.tag_index = m.pictures[p].tag_index;
        e.picture_index = p;
    }
    index[0] = IdEntry{};   // 0 is "none"
    return index;
}

const IdEntry& lookup_id(const ag4_file& file, int64_t id, IdEntry::What what, const char* name) {
    const std::vector<IdEntry>& index = file.id_index.get([&] { return build_id_index(file.model, file.id_base); });
    const uint64_t u = id > 0 ? static_cast<uint64_t>(id) : 0;
    if (u <= file.id_base || u - file.id_base >= index.size() || index[static_cast<size_t>(u - file.id_base)].what != what)
        throw Failure(AG4_NOT_FOUND, std::string("there is no ") + name + " with the ID " + std::to_string(id));
    return index[static_cast<size_t>(u - file.id_base)];
}

}  // namespace ag4
