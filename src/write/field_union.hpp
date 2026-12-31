// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The general fields of a set as one list, and how they get into the changes of a tag (step 6, P6), shared by the resolvers (resolve_fields.cpp, resolve_rules.cpp).

#include "session/tag_edits.hpp"

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace ag4 {

// Track with TrackTotal, Disc with DiscTotal and Year with Date are each one unit (P6): the first of the two.
Field unit_of(Field f);

// The union of the segments: a later value of a field replaces the earlier in place, so the order is the order of the first edit of each field (exactly the
// EditSet of a set of field calls alone); and per field the sequence number of the last segment that names it.
struct FieldUnion {
    EditSet edits;
    std::vector<std::pair<Field, uint64_t>> last;
};

FieldUnion union_of(const TagEdits& edits);

// Whether of a Year and a Date in one set the Year is the value of the two, which are one in a tag.  Date decides, but not when it was removed before the Year was set: the removal
// would take the year with it, and two saves would leave the year.  (A removal after the Year is the last word and takes both.)  In MP4 and ASF files the later call decides.
bool year_decides(const TagEdits& edits, Container container);

// The union for tags in which the two are one value: a Date that does not decide has the value of the Year.
FieldUnion union_for_tags(const TagEdits& edits, Container container);

// P6: the union written into the entry `e`.  A value goes at the position of its unit: behind every change of the entry with a smaller sequence number.  The
// fields with no change of the entry between their positions form one batch, in the union's order.  The batches are placed among the changes, and the
// sequence numbers stay parallel to them.
// `role`: that of every batch; `keep`: the fields that go into the tag (all by default); `taken`: the union and the values the resolver moves into the tag
// (E1, P1 of WAV), which go with the first batch of the tag (P6): its `taken` is its fields and then every field of `taken` the union does not edit, in the
// order of `taken`.  When changes of the caller stand in front of that batch, the moved values are a batch of their own in front of them all: they are what the
// tag starts from, and never replace what the caller wrote into it.  With `keep` the moved values are filtered by it too (AIFF, 6d: a run takes the fields that go into it); moved values for an entry that gets
// no field of the union are such a batch too (AIFF only: WAV and the other formats always give the tag that takes moved values a field of the union).
void place(TagEdit& e, const FieldUnion& u, BatchRole role = BatchRole::Primary, const std::function<bool(Field)>& keep = {}, const EditSet* taken = nullptr);

}  // namespace ag4
