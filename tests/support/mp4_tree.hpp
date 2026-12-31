// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Helpers of the MP4 metadata and chapter tests: a byte string walked by the box walker, finding boxes by path, comparing the items a tag codec
// read with the tags and pictures the builder promised (tests/support/mp4_builder.hpp), and the invariants every read tag must keep.

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/container_tags.hpp"
#include "formats/mp4_box.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/mp4_builder.hpp"

#include "catch2/catch_amalgamated.hpp"

#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace testsupport::mp4t {

namespace mb = testsupport::mp4b;
using mb::Bytes;

// The bytes of a file (kept alive here), their source and the walk of their boxes.
struct Tree {
    Bytes bytes;
    ag4::MemorySource src;
    ag4::Limits limits;
    ag4::Budget budget;
    ag4::Mp4Walk walk;

    explicit Tree(Bytes b, const ag4::Limits& l = {})
        : bytes(std::move(b)), src(bytes), limits(l), budget(limits), walk(ag4::walk_boxes(src, {0, bytes.size()}, 0, 0, limits, budget)) {}
    Tree(const Tree&) = delete;
    Tree& operator=(const Tree&) = delete;

    // The box at a path of types ("moov", "udta", "meta", "ilst"); the first child of each type on the way.
    const ag4::Mp4Box* find(std::initializer_list<const char*> path) const {
        const std::vector<ag4::Mp4Box>* level = &walk.boxes;
        const ag4::Mp4Box* found = nullptr;
        for (const char* name : path) {
            found = nullptr;
            for (const ag4::Mp4Box& b : *level) {
                if (ag4::mp4_type_name(b.type) == name) {
                    found = &b;
                    break;
                }
            }
            if (found == nullptr) return nullptr;
            level = &found->children;
        }
        return found;
    }
    const ag4::Mp4Box& need(std::initializer_list<const char*> path) const {
        const ag4::Mp4Box* b = find(path);
        REQUIRE(b != nullptr);
        return *b;
    }
    Bytes slice(ag4::ByteRange r) const {
        REQUIRE(r.offset <= bytes.size());
        REQUIRE(r.length <= bytes.size() - r.offset);
        return Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(r.offset), bytes.begin() + static_cast<std::ptrdiff_t>(r.offset + r.length));
    }
};

inline ag4_status status_of(const std::function<void()>& f) {
    try {
        f();
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return AG4_OK;
}

// Is there a diagnostic of this severity whose path or text contains `part`?
inline bool diag_has(const ag4::Diagnostics& d, ag4::Severity severity, std::string_view part) {
    for (const ag4::Diagnostic& e : d.entries()) {
        if (e.severity == severity && (e.text.find(part) != std::string::npos || e.structure_path.find(part) != std::string::npos)) return true;
    }
    return false;
}
inline size_t diag_count(const ag4::Diagnostics& d, ag4::Severity severity) {
    size_t n = 0;
    for (const ag4::Diagnostic& e : d.entries()) n += e.severity == severity ? 1 : 0;
    return n;
}

// The value of an item in the canonical form of the builder's manifest: the first text; binary data as "hex:...".
inline std::string canonical(const Tree& t, const ag4::Item& i) {
    if (i.kind == ag4::ItemKind::Binary) {
        REQUIRE(i.payload.has_value());
        return "hex:" + mb::hex_of(t.slice(*i.payload));
    }
    REQUIRE(!i.texts.empty());
    return i.texts.front();
}

// The items that carry a value (not pictures, not opaque ones), in order, against the builder's tags: key and value.
inline void check_tags(const Tree& t, const ag4::TagInstance& tag, const std::vector<mb::Tag>& expected) {
    std::vector<const ag4::Item*> items;
    for (const ag4::Item& i : tag.items)
        if (i.kind != ag4::ItemKind::Picture && i.kind != ag4::ItemKind::Opaque) items.push_back(&i);
    REQUIRE(items.size() == expected.size());
    for (size_t k = 0; k < expected.size(); ++k) {
        CAPTURE(k, expected[k].key);
        CHECK(items[k]->key == expected[k].key);
        CHECK(canonical(t, *items[k]) == expected[k].value);
    }
}

// The pictures against the builder's: the item is a Picture, the data are the builder's image (size and MD5 of the bytes in the file).
inline void check_pictures(const Tree& t, const ag4::TagRead& r, const std::vector<mb::Pic>& expected) {
    REQUIRE(r.pictures.size() == expected.size());
    for (size_t k = 0; k < expected.size(); ++k) {
        CAPTURE(k);
        const ag4::PictureInfo& p = r.pictures[k];
        CHECK(p.size == expected[k].size);
        CHECK(p.data.length == expected[k].size);
        CHECK(mb::md5_hex(t.slice(p.data)) == expected[k].md5);
        REQUIRE(p.item_index < r.tag.items.size());
        CHECK(r.tag.items[p.item_index].kind == ag4::ItemKind::Picture);
        CHECK_FALSE(p.linked);
    }
}

// What the model demands of every tag: the items and pictures lie inside their tag and items (tags_consistent).
inline void check_consistent(const ag4::TagRead& r, uint64_t file_size) {
    ag4::FileModel m;
    m.tags.push_back(r.tag);
    m.pictures = r.pictures;
    for (ag4::PictureInfo& p : m.pictures) p.tag_index = 0;
    CHECK(ag4::tags_consistent(m, file_size));
}

}  // namespace testsupport::mp4t
