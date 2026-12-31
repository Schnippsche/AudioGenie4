// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/tag_edits.hpp"

#include "abi/guard.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ag4 {

bool only_withdrawn(const TagEdit& e) noexcept {
    if (e.removed || e.new_type != TagType::None || !e.id3v1_items.empty()) return false;
    return std::all_of(e.changes.begin(), e.changes.end(), [](const TagChange& change) {
        const ItemChange* c = std::get_if<ItemChange>(&change);
        return c && c->op == ItemOp::AddPicture && c->withdrawn;
    });
}

const TagEdit* TagEdits::find(uint64_t tag_id) const noexcept {
    for (const TagEdit& t : tags_)
        if (t.tag_id == tag_id) return &t;
    return nullptr;
}

TagEdit& TagEdits::of(uint64_t tag_id) {
    for (TagEdit& t : tags_)
        if (t.tag_id == tag_id) return t;
    tags_.push_back(TagEdit{tag_id, TagType::None, false, {}, {}, {}});
    return tags_.back();
}

void TagEdits::add_new(uint64_t tag_id, TagType type) {
    tags_.push_back(TagEdit{tag_id, type, false, {}, {}, {}});
    field_open_ = false;
}

void TagEdits::append(uint64_t tag_id, TagChange change) {
    TagEdit& t = of(tag_id);
    t.seqs.reserve(t.seqs.size() + 1);   // the second push_back cannot throw: the two vectors stay parallel
    t.changes.push_back(std::move(change));
    t.seqs.push_back(++seq_);
    field_open_ = false;
}

FieldSegment& TagEdits::open_segment() {
    if (!field_open_ || segments_.empty()) {
        segments_.push_back(FieldSegment{++seq_, {}});
        field_open_ = true;
    }
    return segments_.back();
}

void TagEdits::set_field(Field f, std::string utf8) { open_segment().edits.set(f, std::move(utf8)); }

void TagEdits::remove_field(Field f) { open_segment().edits.remove(f); }

void TagEdits::add_fields(EditSet edits) {
    segments_.push_back(FieldSegment{++seq_, std::move(edits)});
    field_open_ = false;
}

std::pair<uint64_t, uint32_t> TagEdits::last_call(Field f) const noexcept {
    for (size_t i = segments_.size(); i-- > 0;)
        if (const FieldEdit* e = segments_[i].edits.find(f)) return {segments_[i].seq, e->order};
    return {0, 0};
}

void TagEdits::remove_tag(uint64_t tag_id) {
    field_open_ = false;
    for (size_t i = holds_.size(); i-- > 0;)   // the pictures added to the tag go with its changes (rule 5)
        if (holds_[i].tag_id == tag_id) release_picture(holds_[i].id);
    TagEdit& t = of(tag_id);
    if (t.new_type != TagType::None) {
        tags_.erase(std::find_if(tags_.begin(), tags_.end(), [&](const TagEdit& e) { return e.tag_id == tag_id; }));
        return;
    }
    t.changes.clear();
    t.seqs.clear();
    t.id3v1_items.clear();
    t.removed = true;
}

void TagEdits::note_removed_item(uint64_t id) { removed_items_.push_back(id); }

bool TagEdits::item_removed(uint64_t id) const noexcept { return std::find(removed_items_.begin(), removed_items_.end(), id) != removed_items_.end(); }

void TagEdits::hold_picture(uint64_t id, uint64_t tag_id, uint64_t bytes, uint64_t limit) {
    if (bytes > limit || held_ > limit - bytes)
        throw Failure(AG4_LIMIT_EXCEEDED, "the pictures held for the save would take " + std::to_string(held_) + " + " + std::to_string(bytes) + " bytes, above MaxMemoryPerHandle (" +
                                              std::to_string(limit) + ")");
    holds_.push_back(PictureHold{id, tag_id, bytes});
    held_ += bytes;
}

void TagEdits::release_picture(uint64_t id) noexcept {
    const auto at = std::find_if(holds_.begin(), holds_.end(), [&](const PictureHold& h) { return h.id == id; });
    if (at == holds_.end()) return;
    held_ -= at->bytes;
    holds_.erase(at);
}

bool TagEdits::withdraw_picture(uint64_t id) {
    if (id == 0) return false;
    for (TagEdit& t : tags_)
        for (TagChange& change : t.changes)
            if (auto* c = std::get_if<ItemChange>(&change); c && c->op == ItemOp::AddPicture && c->target == id && !c->withdrawn) {
                c->withdrawn = true;
                field_open_ = false;
                std::vector<std::byte>().swap(c->bytes);   // freed, not only cleared
                release_picture(id);
                note_removed_item(id);
                return true;
            }
    return false;
}

}  // namespace ag4
