// SPDX-License-Identifier: LGPL-2.1-or-later
#include "model/tags.hpp"

#include "core/checked.hpp"
#include "model/model.hpp"

#include <algorithm>

namespace ag4 {
namespace {

void number_items(std::vector<Item>& items, uint64_t& next) {
    for (Item& item : items) {
        item.id = next++;
        number_items(item.children, next);
    }
}

// The item at `index` in depth-first order, or nullptr.
const Item* item_at(const std::vector<Item>& items, size_t& index) {
    for (const Item& item : items) {
        if (index == 0) return &item;
        --index;
        if (const Item* found = item_at(item.children, index)) return found;
    }
    return nullptr;
}

bool inside(const ByteRange& inner, const ByteRange& outer) {
    uint64_t inner_end = 0, outer_end = 0;
    if (!checked_add(inner.offset, inner.length, inner_end) || !checked_add(outer.offset, outer.length, outer_end)) return false;
    return inner.offset >= outer.offset && inner_end <= outer_end;
}

bool items_inside(const std::vector<Item>& items, const ByteRange& parent) {
    for (const Item& item : items) {
        if (!inside(item.raw, parent)) return false;
        if (!items_inside(item.children, item.raw)) return false;
    }
    return true;
}

}  // namespace

namespace {
void shift_items(std::vector<Item>& items, uint64_t base, uint64_t& largest) {
    for (Item& i : items) {
        i.id += base;
        largest = std::max(largest, i.id);
        shift_items(i.children, base, largest);
    }
}
}  // namespace

uint64_t shift_ids(FileModel& model, uint64_t base) {
    uint64_t largest = base;
    for (TagInstance& t : model.tags) {
        t.id += base;
        largest = std::max(largest, t.id);
        shift_items(t.items, base, largest);
    }
    for (PictureInfo& p : model.pictures) {
        p.id += base;
        largest = std::max(largest, p.id);
        if (p.tag_id) p.tag_id += base;
        if (p.item_id) p.item_id += base;
    }
    return largest;
}

void assign_ids(FileModel& model) {
    uint64_t next = 1;
    for (TagInstance& tag : model.tags) {
        tag.id = next++;
        number_items(tag.items, next);
    }
    for (PictureInfo& p : model.pictures) {
        p.id = next++;
        p.tag_id = 0;
        p.item_id = 0;
        if (p.tag_index < model.tags.size()) {
            p.tag_id = model.tags[p.tag_index].id;
            size_t index = p.item_index;
            if (const Item* item = item_at(model.tags[p.tag_index].items, index)) p.item_id = item->id;
        }
    }
}

bool tags_consistent(const FileModel& model, uint64_t file_size) {
    const ByteRange file{0, file_size};
    for (size_t i = 0; i < model.tags.size(); ++i) {
        const TagInstance& tag = model.tags[i];
        if (!inside(tag.range, file)) return false;
        for (size_t j = i + 1; j < model.tags.size(); ++j) {
            const ByteRange& other = model.tags[j].range;
            if (tag.range.offset < other.end() && other.offset < tag.range.end()) return false;   // overlap
        }
        if (!items_inside(tag.items, tag.range)) return false;
    }
    for (const PictureInfo& p : model.pictures) {
        if (p.tag_index >= model.tags.size()) return false;
        size_t index = p.item_index;
        const Item* item = item_at(model.tags[p.tag_index].items, index);
        if (!item || item->kind != ItemKind::Picture) return false;
        if (!p.linked && !inside(p.data, item->raw)) return false;
    }
    return true;
}

}  // namespace ag4
