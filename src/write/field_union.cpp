// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/field_union.hpp"

#include "abi/guard.hpp"

#include <algorithm>
#include <iterator>

namespace ag4 {

Field unit_of(Field f) {
    switch (f) {
        case Field::TrackTotal: return Field::Track;
        case Field::DiscTotal: return Field::Disc;
        case Field::Year: return Field::Date;
        default: return f;
    }
}

FieldUnion union_of(const TagEdits& edits) {
    FieldUnion u;
    for (const FieldSegment& s : edits.segments())
        for (const FieldEdit& e : s.edits.edits()) {
            if (e.value) u.edits.set(e.field, *e.value);
            else u.edits.remove(e.field);
            const auto at = std::find_if(u.last.begin(), u.last.end(), [&](const auto& p) { return p.first == e.field; });
            if (at == u.last.end()) u.last.emplace_back(e.field, s.seq);
            else at->second = s.seq;
        }
    return u;
}

bool year_decides(const TagEdits& edits, Container container) {
    const auto last_of = [&](Field f) -> const FieldEdit* {
        for (size_t i = edits.segments().size(); i-- > 0;)
            if (const FieldEdit* e = edits.segments()[i].edits.find(f)) return e;
        return nullptr;
    };
    const FieldEdit *year = last_of(Field::Year), *date = last_of(Field::Date);
    if (!year || !date || edits.last_call(Field::Year) < edits.last_call(Field::Date)) return false;
    return container == Container::Mp4 || container == Container::Asf || (year->value && !date->value);
}

FieldUnion union_for_tags(const TagEdits& edits, Container container) {
    FieldUnion u = union_of(edits);
    if (!year_decides(edits, container)) return u;
    if (const std::optional<std::string> year = u.edits.find(Field::Year)->value) u.edits.set(Field::Date, *year);
    else u.edits.remove(Field::Date);
    return u;
}

namespace {

// The position of a field: the last segment of its unit (P6).
uint64_t position(const FieldUnion& u, Field f) {
    uint64_t pos = 0;
    for (const auto& [field, seq] : u.last)
        if (unit_of(field) == unit_of(f)) pos = std::max(pos, seq);
    return pos;
}

}  // namespace

void place(TagEdit& e, const FieldUnion& u, BatchRole role, const std::function<bool(Field)>& keep, const EditSet* taken) {
    if (e.seqs.size() != e.changes.size()) throw Failure(AG4_INTERNAL, "the changes of a tag have no sequence numbers");
    struct Slot {
        size_t at = 0;          // the batch goes in front of the change at this index (the end: behind every change)
        uint64_t seq = 0;       // the largest position of its fields
        EditSet edits{};
    };
    std::vector<Slot> slots;
    const auto slot_at = [&](uint64_t pos) {
        const size_t at = static_cast<size_t>(std::lower_bound(e.seqs.begin(), e.seqs.end(), pos) - e.seqs.begin());
        auto slot = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.at == at; });
        if (slot == slots.end()) {
            slots.push_back(Slot{at, pos, {}});
            slot = slots.end() - 1;
        }
        slot->seq = std::max(slot->seq, pos);
        return slot;
    };
    for (const FieldEdit& f : u.edits.edits()) {
        if (keep && !keep(f.field)) continue;
        const auto slot = slot_at(position(u, f.field));
        if (f.value) slot->edits.set(f.field, *f.value);
        else slot->edits.remove(f.field);
    }
    EditSet moved;
    if (taken)
        for (const FieldEdit& f : taken->edits()) {
            if (u.edits.find(f.field) || (keep && !keep(f.field))) continue;
            if (f.value) moved.set(f.field, *f.value);
            else moved.remove(f.field);
        }
    if (!moved.empty() && std::none_of(slots.begin(), slots.end(), [](const Slot& s) { return s.at == 0; })) slots.push_back(Slot{});   // in front of the caller's changes
    std::sort(slots.begin(), slots.end(), [](const Slot& a, const Slot& b) { return a.at < b.at; });
    std::vector<TagChange> changes;
    std::vector<uint64_t> seqs;
    size_t next = 0;
    for (size_t i = 0; i <= e.changes.size(); ++i) {
        for (; next < slots.size() && slots[next].at == i; ++next) {
            ResolvedBatch b;
            b.edits = slots[next].edits;
            b.taken = slots[next].edits;   // FLAC and MPEG move no value
            if (next == 0)
                for (const FieldEdit& f : moved.edits()) {
                    if (f.value) b.taken.set(f.field, *f.value);
                    else b.taken.remove(f.field);
                }
            b.role = role;
            changes.emplace_back(std::move(b));
            seqs.push_back(slots[next].seq);
        }
        if (i < e.changes.size()) {
            changes.push_back(std::move(e.changes[i]));
            seqs.push_back(e.seqs[i]);
        }
    }
    e.changes = std::move(changes);
    e.seqs = std::move(seqs);
}

}  // namespace ag4
