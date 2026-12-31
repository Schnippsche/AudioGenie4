// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The APE tag serializer of step 3 of writing per tag (design 2026-11-06-ape-in-mpeg, plan 2026-11-06): the items of one APE tag after the changes
// of one tag, and the bytes of the tag around them.  The specification is the APEv2 text as copied in apev2-mutagen-specs-2026-11-04.txt
// (header and footer of 32 bytes, items of value size, flags, key, 0x00 and value, "should be sorted ascending by size"); tools/check/ape_tag_reference.py
// is its independent definition in Python, whose vectors the tests of this codec compare with.  The decisions of the owner (2026-11-06):
//   A1 the keys of a new item (ape_field_keys); Rating as it is given (O1)   A2 the text calls change text and locator items only
//   A3 no empty value                                                       A4 a v1 tag keeps version 1000, takes ASCII, no binary item
//   A5 a tag at the start is changed where it stands (since A4 of the audit)  A6 a v2 tag keeps whether it has a header; undefined flag bits go
//   A7 two keys that differ only in case: the first changes, a warning      A8/A9 (placement, Disc) are the planner's and the reader's
// and the rules of the plan: P1 the flags of a changed item are its type bits, P2 a field whose item is binary or opaque is Unsupported, P3 removing
// a field removes every text or locator item of its keys, P4 no empty bytes, P5 an opaque item can only be removed, P6 the size limits.
// An unchanged item is written back as the bytes it had (Item::raw); keys are compared by ASCII, never by the locale.

#include "abi/guard.hpp"
#include "core/enums.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/tags.hpp"
#include "session/tag_edits.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

struct ApeBuilt {
    std::vector<std::byte> items;     // the items in order, without header and footer
    uint32_t count = 0;               // the number of items
    uint32_t version = 2000;          // 2000, or 1000 for an APE v1 tag that keeps its version (A4)
    bool header = true;               // a new v2 tag and a v2 tag that had one (A6); never for v1
    std::vector<std::string> warnings, infos;
    bool unchanged = false;           // the items are as they were read: the planner copies the tag
};

// 2 to 255 characters from 0x20 to 0x7E, not ID3, TAG, OggS, MP+.
bool ape_valid_key(std::string_view key);

// A key as a message names it: the bytes from 0x20 to 0x7E as they are, every other byte as \xHH, so that the message is UTF-8 (the reader keeps
// key bytes above 0x7E, and messages reach the ABI).
std::string ape_printable_key(std::string_view key);

// The key of the cover item of a picture type (P10): "Cover Art (<name>)"; empty for a value outside 0 to 20.
std::string ape_cover_key(PictureType type);

// The key a new item of the field gets (A1): "" for None.
std::string_view ape_write_key(Field f);

// Refusals that depend only on the tag: damaged (rule 9), at the start with a header of version 2 and a footer of version 1: Failure(Unsupported).
void ape_check_tag(const TagInstance& tag);

// Refusals of a field value (nullptr: a removal): None InvalidArgument; a NUL ValueNotRepresentable; v1 and a character
// above 0x7E ValueNotRepresentable (A4); a total with a slash, a number with a second slash ValueNotRepresentable.
void ape_check_field_value(Field f, const std::string* value, uint32_t version);

// Refusals of an item text: a NUL, v1 and a character above 0x7E: Failure(ValueNotRepresentable).
void ape_check_text(const std::string& value, uint32_t version);
// The same for a further value of an item, and "": a zero byte at the end of the item ends no value for the reader.
void ape_check_append(const std::string& value, uint32_t version);

// The items of `tag` (nullptr: a new APE tag of `new_version`, 2000 or 1000; an existing tag keeps its own) after the changes, in call order.
// Each item is read from `src` at Item::raw and is written as it was unless a change touches it; a changed item keeps its stored key bytes, its position and its type, and loses the flag bits but the type (P1).
// A new item goes behind the existing ones; the items of a new tag are sorted ascending by size, stable (N14).  The changes are checked again with
// the functions above (the API checks first; the fuzz target does not).  A batch of the general fields: Date decides over Year.  Failure(LimitExceeded) beyond the limits of the tag (P6), and for a new
// or changed text or locator item with more values than MaxItemsPerTag (the reader would keep it opaque).  An item found by its key that a field
// of this set made takes the ID of the set (I1).  An item a field removal of this set erased: Remove is nothing, AppendText and ReplaceText are
// Failure(Unsupported); Failure(Internal) for a target that names no item at all.  `unchanged`: the items are as they were read; then no warning
// or info is kept.  Bytes other than zero behind the last item the footer counts are dropped with a warning.
ApeBuilt build_ape_changes(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits, uint32_t new_version = 2000);

// Header (if built.header), items, footer, as the specification gives them.  Failure(LimitExceeded) when the size field would not hold the tag.
std::vector<std::byte> finish_ape_tag(const ApeBuilt& built);

}  // namespace ag4
