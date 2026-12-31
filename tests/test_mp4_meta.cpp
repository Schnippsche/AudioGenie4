// SPDX-License-Identifier: LGPL-2.1-or-later
// The metadata codecs of the MP4 family (docs/formats/mp4-sources.md sections 6.1, 6.3 to 6.7; plan M2.6c Decisions 9, 10, 12): the iTunes ilst, the
// QuickTime mdta metadata, the QuickTime user data text items, the 3GPP asset boxes and ID32.  The files come from the test builder
// (tests/support/mp4_builder.hpp, written from the digest and checked against ffprobe and mutagen); the expected keys, values, languages, images and
// types are what the builder promises, never taken from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "support/mp4_builder.hpp"
#include "support/mp4_tree.hpp"
#include "tags/mp4_meta.hpp"
#include "tags/mp4_udta.hpp"

#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace mb = testsupport::mp4b;
namespace mt = testsupport::mp4t;
using ag4::Diagnostics;
using ag4::Item;
using ag4::ItemKind;
using ag4::Severity;
using ag4::TagRead;
using mb::Bytes;
using mt::Tree;

namespace {

Bytes png() {
    return mb::bytes_of({0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 0x49, 0x48, 0x44, 0x52, 0, 0, 0, 1, 0, 0, 0, 1, 8, 2, 0, 0, 0, 0x90, 0x77, 0x53, 0xDE});
}
Bytes jpeg() { return mb::bytes_of({0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 0x4A, 0x46, 0x49, 0x46, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 0xFF, 0xD9}); }
Bytes opaque_image() { return mb::bytes_of({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}); }

// moov/udta/<children>
Bytes in_udta(const Bytes& children) { return mb::box("moov", mb::box("udta", children)); }
Bytes in_udta(const mb::Part& p) { return in_udta(p.bytes); }

TagRead read_ilst(const Tree& t, Diagnostics& d, const ag4::Limits& limits = {}) {
    ag4::Budget budget(limits);
    return ag4::read_mp4_ilst(t.src, t.need({"moov", "udta", "meta", "ilst"}), ag4::TextFallback::Windows1252, limits, budget, d);
}

// A single item list: moov/udta/meta(hdlr mdir, ilst(items)).
struct IlstFile {
    mb::Part meta;
    Tree tree;
    Diagnostics diag;
    TagRead read;
    explicit IlstFile(const std::vector<mb::Part>& items, const ag4::Limits& limits = {})
        : meta(mb::itunes_meta(items)), tree(in_udta(meta), limits), read(read_ilst(tree, diag, limits)) {}
};

std::string hex_slice(const Tree& t, const Item& i) {
    REQUIRE(i.payload.has_value());
    return mb::hex_of(t.slice(*i.payload));
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// ilst: the key forms and the text types
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("ilst: 4CC items, (c) items, freeform items, several values and the text types", "[mp4]") {
    const std::vector<mb::Part> items = {
        mb::text_item(mb::cc("nam"), "Title"),
        mb::text_item(mb::cc("ART"), "Artist"),
        mb::text_item("aART", "Album Artist"),
        mb::text_item_multi(mb::cc("gen"), {"Rock", "Pop"}),
        mb::text_item_untyped(mb::cc("alb"), "Album"),         // type 0 on a (c) item: UTF-8
        mb::text_item_untyped("desc", "Description"),          // type 0 on a 4CC of the digest's text list
        mb::text_item("soal", "Sort Album", 4),                // type 4: the UTF-8 sort variant
        mb::text_item(mb::cc("cmt"), "Gr" "\xC3\xBC" "\xC3\x9F" "e"),
        mb::text_item_utf16(mb::cc("wrt"), u"Ti\u00e4", "Ti\xC3\xA4"),
        mb::freeform_text("com.apple.iTunes", "ISRC", "USRC17607839"),
        mb::freeform("com.apple.iTunes", "MULTI", {mb::data_atom(1, mb::text("a")), mb::data_atom(1, mb::text("b"))}, {"a", "b"}),
        mb::freeform("com.apple.iTunes", "UNTYPED", {mb::data_atom(0, mb::text("u"))}, {"u"}),
    };
    IlstFile f(items);
    CHECK(f.read.tag.type == ag4::TagType::Mp4Ilst);
    CHECK(f.read.tag.position == ag4::TagPosition::Inside);
    CHECK(f.read.tag.range.offset == f.tree.need({"moov", "udta", "meta", "ilst"}).range.offset);
    CHECK(f.read.tag.range.length == f.tree.need({"moov", "udta", "meta", "ilst"}).range.length);
    CHECK_FALSE(f.read.tag.damaged);
    CHECK(f.read.pictures.empty());
    mt::check_tags(f.tree, f.read.tag, f.meta.tags);
    mt::check_consistent(f.read, f.tree.bytes.size());
    // the type and the locale come first in the numbers; the item's raw is the whole item box
    REQUIRE(f.read.tag.items.size() == 14);
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{1, 0});
    CHECK(f.read.tag.items[0].encoding == ag4::Encoding::Utf8);
    CHECK(f.read.tag.items[0].kind == ItemKind::Text);
    CHECK(f.read.tag.items[5].numbers == std::vector<uint64_t>{0, 0});
    CHECK(f.read.tag.items[7].numbers == std::vector<uint64_t>{4, 0});
    CHECK(f.read.tag.items[3].raw.offset == f.read.tag.items[4].raw.offset);   // the two values of one item share the item box
    CHECK(f.read.tag.items[3].raw.length == f.read.tag.items[4].raw.length);
    CHECK(f.read.tag.items[3].raw.offset == f.read.tag.items[2].raw.end());
    CHECK(f.read.tag.items[3].key == "\xC2\xA9gen");
    CHECK(f.diag.entries().empty());
}

TEST_CASE("ilst: UTF-16 text of the types 2 and 5, with and without a byte order mark", "[mp4]") {
    const auto u16be = [](std::initializer_list<int> units) {
        Bytes b;
        for (int u : units) mb::append(b, mb::u16(static_cast<uint64_t>(u)));
        return b;
    };
    Bytes le = mb::bytes_of({0xFF, 0xFE, 'A', 0, 0xE4, 0, 'B', 0});   // byte order mark FF FE: little endian
    Bytes be_bom = mb::cat({mb::bytes_of({0xFE, 0xFF}), u16be({'A', 0xE4, 'B'})});
    Bytes surrogates = u16be({0xD83C, 0xDFB5});   // U+1F3B5 as a surrogate pair, no mark: big endian
    const std::vector<mb::Part> items = {
        mb::ilst_item("utf1", {mb::data_atom(2, le)}, {mb::ilst_tag("utf1", "A\xC3\xA4" "B")}),
        mb::ilst_item("utf2", {mb::data_atom(5, be_bom)}, {mb::ilst_tag("utf2", "A\xC3\xA4" "B")}),
        mb::ilst_item("utf3", {mb::data_atom(2, u16be({'A', 'B'}))}, {mb::ilst_tag("utf3", "AB")}),
        mb::ilst_item("utf4", {mb::data_atom(2, surrogates)}, {mb::ilst_tag("utf4", "\xF0\x9F\x8E\xB5")}),
        mb::ilst_item("utf5", {mb::data_atom(2, Bytes{})}, {mb::ilst_tag("utf5", "")}),
    };
    IlstFile f(items);
    mt::check_tags(f.tree, f.read.tag, mb::join(items).tags);
    REQUIRE(f.read.tag.items.size() == 5);
    CHECK(f.read.tag.items[0].encoding == ag4::Encoding::Utf16Bom);
    CHECK(f.read.tag.items[1].encoding == ag4::Encoding::Utf16Bom);
    CHECK(f.read.tag.items[2].encoding == ag4::Encoding::Utf16Be);
    CHECK(f.read.tag.items[1].numbers[0] == 5);
    CHECK(f.diag.entries().empty());
}

TEST_CASE("ilst: the locale of a data atom is kept as a number", "[mp4]") {
    const std::vector<mb::Part> items = {
        mb::ilst_item(mb::cc("nam"), {mb::data_atom(1, mb::text("Title"), 0x00550037u), mb::data_atom(1, mb::text("Titel"), 0x00440031u)},
                      {mb::ilst_tag(mb::cc("nam"), "Title"), mb::ilst_tag(mb::cc("nam"), "Titel")}),
    };
    IlstFile f(items);
    mt::check_tags(f.tree, f.read.tag, f.meta.tags);
    REQUIRE(f.read.tag.items.size() == 2);
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{1, 0x00550037u});
    CHECK(f.read.tag.items[1].numbers == std::vector<uint64_t>{1, 0x00440031u});
}

// Decision 10 (owner, 2026-10-15): the corpus files bytewise_ilst_text_latin1 / _cp1252 hold "Caf\xE9" and Windows-1252 quotes in a type-1 value.
TEST_CASE("ilst: text of type 1 that is not valid UTF-8 is read with the text fallback, with a warning", "[mp4]") {
    const Bytes latin = mb::bytes_of({'C', 'a', 'f', 0xE9, ' ', 0x93, 'q', 0x94, ' ', 0x80});   // Windows-1252: e acute, quotes, euro
    const auto read = [&](ag4::TextFallback fallback, Diagnostics& d) {
        const mb::Part meta = mb::itunes_meta({mb::ilst_item(mb::cc("nam"), {mb::data_atom(1, latin)}), mb::ilst_item(mb::cc("ART"), {mb::data_atom(0, latin)})});
        const Tree t(in_udta(meta));
        ag4::Budget budget{ag4::Limits{}};
        return ag4::read_mp4_ilst(t.src, t.need({"moov", "udta", "meta", "ilst"}), fallback, {}, budget, d);
    };
    {
        Diagnostics d;
        const TagRead r = read(ag4::TextFallback::Windows1252, d);
        REQUIRE(r.tag.items.size() == 2);
        CHECK(r.tag.items[0].texts == std::vector<std::string>{"Caf\xC3\xA9 \xE2\x80\x9Cq\xE2\x80\x9D \xE2\x82\xAC"});
        CHECK(r.tag.items[1].texts == r.tag.items[0].texts);   // type 0 on a (c) item is UTF-8 as well
        CHECK(r.tag.items[0].encoding == ag4::Encoding::Utf8);
        CHECK(mt::diag_count(d, Severity::Warning) == 2);
        CHECK(mt::diag_has(d, Severity::Warning, "read as Windows-1252 (the text fallback)"));
    }
    {
        Diagnostics d;
        const TagRead r = read(ag4::TextFallback::Latin1, d);
        REQUIRE(r.tag.items.size() == 2);
        CHECK(r.tag.items[0].texts == std::vector<std::string>{"Caf\xC3\xA9 \xC2\x93q\xC2\x94 \xC2\x80"});
        CHECK(mt::diag_has(d, Severity::Warning, "read as ISO 8859-1"));
    }
    {   // Utf8Strict has no other encoding: U+FFFD for the invalid bytes, the value is kept
        Diagnostics d;
        const TagRead r = read(ag4::TextFallback::Utf8Strict, d);
        REQUIRE(r.tag.items.size() == 2);
        CHECK(r.tag.items[0].texts == std::vector<std::string>{"Caf\xEF\xBF\xBD \xEF\xBF\xBDq\xEF\xBF\xBD \xEF\xBF\xBD"});
        CHECK(mt::diag_has(d, Severity::Warning, "replaced by U+FFFD"));
    }
}

// Decision 11 (owner, 2026-10-15): corpus bytewise_ilst_text_utf16_bom_fffe / _feff: a type-1 value that starts with a UTF-16 byte order mark.
TEST_CASE("ilst: a value of type 1 that begins with a UTF-16 byte order mark is read as UTF-16 (Info)", "[mp4]") {
    IlstFile f({mb::ilst_item(mb::cc("nam"), {mb::data_atom(1, mb::bytes_of({0xFF, 0xFE, 'L', 0, 0xE4, 0, 'X', 0}))}),
                mb::ilst_item(mb::cc("ART"), {mb::data_atom(1, mb::bytes_of({0xFE, 0xFF, 0, 'B', 0, 0xFC}))}),
                mb::ilst_item(mb::cc("alb"), {mb::data_atom(1, mb::bytes_of({0xEF, 0xBB, 0xBF, 'U'}))})});   // a UTF-8 mark stays UTF-8
    REQUIRE(f.read.tag.items.size() == 3);
    CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"L\xC3\xA4X"});
    CHECK(f.read.tag.items[0].encoding == ag4::Encoding::Utf16Bom);
    CHECK(f.read.tag.items[1].texts == std::vector<std::string>{"B\xC3\xBC"});
    CHECK(f.read.tag.items[2].texts == std::vector<std::string>{"U"});
    CHECK(f.read.tag.items[2].encoding == ag4::Encoding::Utf8);
    CHECK(mt::diag_count(f.diag, Severity::Info) == 2);
    CHECK(mt::diag_has(f.diag, Severity::Info, "read as UTF-16"));
    CHECK(mt::diag_count(f.diag, Severity::Warning) == 0);
}

// Decision 3 (owner, 2026-10-15): the 8 YouTube files of the library hold gshh/gspm/gspu/gssd values with NULs at their end.
TEST_CASE("ilst: NULs at the end of a text value are no part of the text", "[mp4]") {
    IlstFile f({mb::ilst_item("gshh", {mb::data_atom(1, mb::cat({mb::text("abc"), mb::zeros(3)}))}),
                mb::ilst_item("gspm", {mb::data_atom(2, mb::cat({mb::u16('A'), mb::u16(0), mb::u16(0)}))}),
                mb::ilst_item("gspu", {mb::data_atom(1, mb::cat({mb::text("a"), mb::zeros(1), mb::text("b")}))})});   // a NUL inside stays
    REQUIRE(f.read.tag.items.size() == 3);
    CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"abc"});
    CHECK(f.read.tag.items[1].texts == std::vector<std::string>{"A"});
    CHECK(f.read.tag.items[2].texts == std::vector<std::string>{std::string("a\0b", 3)});
    CHECK(f.diag.entries().empty());
}

// Decision 1 (owner, 2026-10-15): 13 library files hold "----:com.apple.iTunes:Encoding Params" of type 0 with 32 binary bytes ("vers\0\0\0\1acbf...").
TEST_CASE("ilst: a freeform value of type 0 is text when it is UTF-8 without NUL, else binary data without a diagnostic", "[mp4]") {
    const Bytes params = mb::cat({mb::text("vers"), mb::bytes_of({0, 0, 0, 1}), mb::text("acbf"), mb::bytes_of({0, 0, 0, 1, 0xFF})});
    const Bytes invalid = mb::bytes_of({'a', 0xFF, 'b'});
    IlstFile f({mb::freeform("com.apple.iTunes", "Encoding Params", {mb::data_atom(0, params)}, {}),
                mb::freeform("com.apple.iTunes", "LATIN", {mb::data_atom(0, invalid)}, {}),
                mb::freeform("com.apple.iTunes", "TEXT", {mb::data_atom(0, mb::text("Gr\xC3\xBC\xC3\x9F" "e"))}, {}),
                mb::freeform("com.apple.iTunes", "EMPTY", {mb::data_atom(0, Bytes{})}, {})});
    REQUIRE(f.read.tag.items.size() == 4);
    CHECK(f.read.tag.items[0].key == "----:com.apple.iTunes:Encoding Params");
    CHECK(f.read.tag.items[0].kind == ItemKind::Binary);
    CHECK(f.read.tag.items[0].value_size == params.size());
    CHECK(hex_slice(f.tree, f.read.tag.items[0]) == mb::hex_of(params));
    CHECK(f.read.tag.items[1].kind == ItemKind::Binary);
    CHECK(hex_slice(f.tree, f.read.tag.items[1]) == "61FF62");
    CHECK(f.read.tag.items[2].kind == ItemKind::Text);
    CHECK(f.read.tag.items[2].texts == std::vector<std::string>{"Gr\xC3\xBC\xC3\x9F" "e"});
    CHECK(f.read.tag.items[3].kind == ItemKind::Text);
    CHECK(f.read.tag.items[3].texts == std::vector<std::string>{""});
    CHECK(f.diag.entries().empty());
}

TEST_CASE("ilst: free atoms between the items are skipped", "[mp4]") {
    const mb::Part a = mb::text_item(mb::cc("nam"), "A");
    const mb::Part b = mb::text_item(mb::cc("ART"), "B");
    const mb::Part free_atom = mb::raw(mb::box("free", mb::zeros(12)));
    IlstFile f({a, free_atom, b, mb::raw(mb::box("skip", mb::zeros(8)))});
    mt::check_tags(f.tree, f.read.tag, mb::join({a, b}).tags);
    CHECK_FALSE(f.read.tag.damaged);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// ilst: the numbers
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("ilst: trkn, disk, gnre and the flags of type 0 and 21", "[mp4]") {
    const std::vector<mb::Part> items = {
        mb::trkn(3, 12),
        mb::trkn(0, 0),
        mb::disk(1, 2),
        mb::disk(2, 5, true),
        mb::gnre(18),
        mb::int_item("tmpo", 128, 2),
        mb::int_item("cpil", 1, 1),
        mb::int_item("stik", 1, 1),
    };
    IlstFile f(items);
    mt::check_tags(f.tree, f.read.tag, mb::join(items).tags);
    REQUIRE(f.read.tag.items.size() == 8);
    CHECK(f.read.tag.items[0].kind == ItemKind::Number);
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{0, 0, 3, 12});
    CHECK(f.read.tag.items[3].numbers == std::vector<uint64_t>{0, 0, 2, 5});
    CHECK(f.read.tag.items[4].numbers == std::vector<uint64_t>{0, 0, 18});
    CHECK(f.read.tag.items[5].numbers == std::vector<uint64_t>{21, 0, 128});
    CHECK(f.read.tag.items[6].kind == ItemKind::Number);
    CHECK(f.diag.entries().empty());
}

TEST_CASE("ilst: the integer types 21 and 22 and the sized types, every width", "[mp4]") {
    const std::vector<mb::Part> items = {
        mb::int_item("i211", -2, 1),            mb::int_item("i212", -300, 2),          mb::int_item("i213", -70000, 3),
        mb::int_item("i214", -2000000000, 4),   mb::int_item("i218", -5, 8),            mb::int_item("i211", 100, 1),
        mb::int_item("i221", 200, 1, 22),       mb::int_item("i222", 60000, 2, 22),     mb::int_item("i223", 16000000, 3, 22),
        mb::int_item("i224", 4000000000, 4, 22),
        mb::sized_int_item("s065", -3, 65),     mb::sized_int_item("s066", -300, 66),   mb::sized_int_item("s067", -70000, 67),
        mb::sized_int_item("s074", -5000000000, 74), mb::sized_int_item("s075", 200, 75), mb::sized_int_item("s076", 60000, 76),
        mb::sized_int_item("s077", 4000000000, 77),  mb::sized_int_item("s078", 1099511627776, 78),
    };
    IlstFile f(items);
    mt::check_tags(f.tree, f.read.tag, mb::join(items).tags);
    CHECK(f.diag.entries().empty());
    REQUIRE(f.read.tag.items.size() == items.size());
    CHECK(f.read.tag.items[0].numbers[2] == static_cast<uint64_t>(-2));   // a signed value is its 64-bit two's complement
    CHECK(f.read.tag.items[2].numbers[2] == static_cast<uint64_t>(-70000));
    CHECK(f.read.tag.items[16].numbers == std::vector<uint64_t>{77, 0, 4000000000ull});
}

TEST_CASE("ilst: the float types 23 and 24", "[mp4]") {
    const std::vector<mb::Part> items = {
        mb::float32_item("fl32", 0.5f, "0.5"), mb::float32_item("fl33", -2.0f, "-2"),  mb::float32_item("fl34", 0.1f, "0.1"),
        mb::float64_item("fl64", 1.25, "1.25"), mb::float64_item("fl65", 0.1, "0.1"),   mb::float64_item("fl66", 1e300, "1e+300"),
    };
    IlstFile f(items);
    mt::check_tags(f.tree, f.read.tag, mb::join(items).tags);
    REQUIRE(f.read.tag.items.size() == 6);
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{23, 0, 0x3F000000u});   // the IEEE bits of 0.5f
    CHECK(f.read.tag.items[3].numbers == std::vector<uint64_t>{24, 0, 0x3FF4000000000000ull});
}

TEST_CASE("ilst: types that are not interpreted are binary data with a diagnostic", "[mp4]") {
    const Bytes v = mb::bytes_of({1, 2, 3, 4, 5, 6, 7, 8});
    const std::vector<mb::Part> items = {
        mb::binary_item("t003", 3, v),   // Shift-JIS, deprecated
        mb::binary_item("t028", 28, v),  // a nested QuickTime metadata atom
        mb::binary_item("t070", 70, v),  mb::binary_item("t071", 71, v), mb::binary_item("t072", 72, v), mb::binary_item("t079", 79, v),
        mb::binary_item("t099", 99, v),  // not a type of the table
        mb::binary_item("t006", 6, v),   // HTML of older documentation: not in Apple's table
    };
    IlstFile f(items);
    mt::check_tags(f.tree, f.read.tag, mb::join(items).tags);
    REQUIRE(f.read.tag.items.size() == 8);
    for (const Item& i : f.read.tag.items) {
        CHECK(i.kind == ItemKind::Binary);
        CHECK(i.value_size == 8);
    }
    CHECK(mt::diag_count(f.diag, Severity::Info) == 5);      // 28, 70, 71, 72, 79: well-known and not interpreted
    CHECK(mt::diag_count(f.diag, Severity::Warning) == 3);   // 3, 99, 6
    CHECK(mt::diag_has(f.diag, Severity::Warning, "Shift-JIS"));
    CHECK(mt::diag_has(f.diag, Severity::Warning, "not a well-known type"));
}

TEST_CASE("ilst: type 0 on an item whose definition is not known is binary data (Info)", "[mp4]") {
    IlstFile f({mb::ilst_item("zzzz", {mb::data_atom(0, mb::bytes_of({1, 2, 3}))})});
    REQUIRE(f.read.tag.items.size() == 1);
    CHECK(f.read.tag.items[0].kind == ItemKind::Binary);
    CHECK(hex_slice(f.tree, f.read.tag.items[0]) == "010203");
    CHECK(mt::diag_has(f.diag, Severity::Info, "type 0"));
    CHECK(mt::diag_count(f.diag, Severity::Warning) == 0);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// ilst: sizes that do not fit
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("ilst: values whose size does not fit their type are binary data with a warning", "[mp4]") {
    const std::vector<std::pair<std::string, Bytes>> cases = {
        {"gnre", mb::data_atom(0, mb::bytes_of({0, 1, 2}))},                   // gnre has 2 bytes
        {"gnre", mb::data_atom(0, mb::bytes_of({1}))},
        {"trkn", mb::data_atom(0, mb::bytes_of({0, 0, 0, 1, 0, 2, 0}))},      // trkn has 6 or 8
        {"trkn", mb::data_atom(0, mb::bytes_of({0, 0, 0, 1}))},
        {"stik", mb::data_atom(0, mb::bytes_of({0, 0, 0, 0, 2}))},            // an integer item without a type
        {"disk", mb::data_atom(0, mb::bytes_of({0, 0, 0, 1, 0}))},            // disk has 6 or 8
        {"disk", mb::data_atom(0, mb::bytes_of({0, 0, 0, 1, 0, 2, 0}))},
        {"tmpo", mb::data_atom(21, mb::bytes_of({1, 2, 3, 4, 5}))},           // type 21: 1, 2, 3, 4 or 8
        {"tmpo", mb::data_atom(21, Bytes{})},
        {"tmpo", mb::data_atom(22, mb::bytes_of({1, 2, 3, 4, 5, 6, 7, 8}))},  // type 22: 1 to 4
        {"tmpo", mb::data_atom(66, mb::bytes_of({1, 2, 3}))},                 // fixed widths
        {"tmpo", mb::data_atom(77, mb::bytes_of({1, 2}))},
        {"tmpo", mb::data_atom(23, mb::bytes_of({1, 2, 3}))},                 // floats
        {"tmpo", mb::data_atom(24, mb::bytes_of({1, 2, 3, 4}))},
    };
    for (const auto& [key, atom] : cases) {
        CAPTURE(key, mb::hex_of(atom));
        IlstFile f({mb::ilst_item(key, {atom})});
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Binary);
        CHECK(f.read.tag.items[0].texts.empty());
        CHECK(f.read.tag.items[0].key == key);
        CHECK(mt::diag_count(f.diag, Severity::Warning) == 1);
    }
}

TEST_CASE("ilst: a data atom shorter than its type and locale, an item without data, a missing mean or name", "[mp4]") {
    SECTION("data atom too short") {
        const mb::Part ok = mb::text_item(mb::cc("ART"), "B");
        IlstFile f({mb::ilst_item(mb::cc("nam"), {mb::box("data", mb::u32(1))}), ok});
        mt::check_tags(f.tree, f.read.tag, ok.tags);
        CHECK(f.read.tag.damaged);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "shorter than its type and locale"));
    }
    SECTION("data atom of 7 bytes") {
        IlstFile f({mb::ilst_item(mb::cc("nam"), {mb::box("data", mb::bytes_of({0, 0, 0, 1, 0, 0, 0}))})});
        CHECK(f.read.tag.items.empty());
        CHECK(f.read.tag.damaged);
    }
    SECTION("data atom of exactly 8 bytes is an empty value") {
        IlstFile f({mb::ilst_item(mb::cc("nam"), {mb::data_atom(1, Bytes{})})});
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{""});
        CHECK_FALSE(f.read.tag.damaged);
    }
    SECTION("an item without a data atom is an opaque item") {
        IlstFile f({mb::ilst_item(mb::cc("nam"), {})});
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(f.read.tag.items[0].key == "\xC2\xA9nam");
        CHECK(mt::diag_has(f.diag, Severity::Warning, "no data atom"));
    }
    SECTION("a freeform item without mean") {
        IlstFile f({mb::raw(mb::box("----", mb::cat({mb::name_atom("n"), mb::data_atom(1, mb::text("v"))})))});
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(f.read.tag.items[0].key == "----");
        CHECK(mt::diag_has(f.diag, Severity::Warning, "mean or name"));
    }
    SECTION("a freeform item without name") {
        IlstFile f({mb::raw(mb::box("----", mb::cat({mb::mean_atom("m"), mb::data_atom(1, mb::text("v"))})))});
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
    }
    SECTION("a mean atom without version and flags") {
        IlstFile f({mb::raw(mb::box("----", mb::cat({mb::box("mean", mb::bytes_of({0, 0})), mb::name_atom("n"), mb::data_atom(1, mb::text("v"))})))});
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].key == "----::n");
        CHECK(mt::diag_has(f.diag, Severity::Warning, "mean atom is shorter"));
    }
}

TEST_CASE("ilst: the indicator byte of the type must be 0", "[mp4]") {
    const Bytes odd = mb::box("data", mb::cat({mb::u8(1), mb::u24(1), mb::u32(0), mb::text("x")}));
    IlstFile f({mb::ilst_item(mb::cc("nam"), {odd})});
    REQUIRE(f.read.tag.items.size() == 1);
    CHECK(f.read.tag.items[0].kind == ItemKind::Binary);
    CHECK(mt::diag_has(f.diag, Severity::Warning, "indicator byte"));
}

TEST_CASE("ilst: an item that runs past the list ends the list; the walk reports the box, the tag is damaged", "[mp4]") {
    const mb::Part first = mb::text_item(mb::cc("nam"), "A");
    Bytes torn = mb::cat({mb::u32(1000), mb::text(mb::cc("ART")), mb::zeros(10)});   // claims 1000 bytes, has 18
    const Bytes ilst = mb::box("ilst", mb::cat({first.bytes, torn}));
    Tree t(mb::box("moov", mb::box("udta", mb::full_box("meta", 0, 0, mb::cat({mb::hdlr_meta("mdir", true), ilst})))));
    Diagnostics d;
    const TagRead r = read_ilst(t, d);
    mt::check_tags(t, r.tag, first.tags);
    CHECK(r.tag.damaged);
    mt::check_consistent(r, t.bytes.size());
}

TEST_CASE("ilst: more items than max_items_per_tag is a limit failure", "[mp4]") {
    const std::vector<mb::Part> items = {mb::text_item("aaaa", "1"), mb::text_item("bbbb", "2"), mb::text_item("cccc", "3")};
    ag4::Limits limits;
    limits.max_items_per_tag = 3;
    CHECK(mt::status_of([&] { IlstFile f(items, limits); }) == AG4_OK);
    limits.max_items_per_tag = 2;
    CHECK(mt::status_of([&] { IlstFile f(items, limits); }) == AG4_LIMIT_EXCEEDED);
    // several values of one item count as items too
    limits.max_items_per_tag = 2;
    CHECK(mt::status_of([&] { IlstFile f({mb::text_item_multi("aaaa", {"1", "2", "3"})}, limits); }) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("ilst: a text value above max_tag_size is a limit failure", "[mp4]") {
    ag4::Limits limits;
    limits.max_tag_size = 8;
    CHECK(mt::status_of([&] { IlstFile f({mb::text_item("aaaa", "12345678")}, limits); }) == AG4_OK);
    CHECK(mt::status_of([&] { IlstFile f({mb::text_item("aaaa", "123456789")}, limits); }) == AG4_LIMIT_EXCEEDED);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Pictures
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("covr: every data atom is a front cover with the media type of its type or of its bytes", "[mp4]") {
    const mb::Part cover = mb::covr({{13, jpeg()}, {14, png()}, {27, mb::bytes_of({'B', 'M', 1, 2, 3, 4})}, {13, opaque_image()}, {14, opaque_image()}, {0, png()}, {0, jpeg()}, {0, opaque_image()}, {1, png()}});
    const mb::Part title = mb::text_item(mb::cc("nam"), "T");
    IlstFile f({title, cover});
    mt::check_tags(f.tree, f.read.tag, title.tags);
    mt::check_pictures(f.tree, f.read, cover.pics);
    // the types decide for 13, 14 and 27 even where the bytes are no image; type 0 and others look at the bytes
    const std::vector<std::string> mimes = {"image/jpeg", "image/png", "image/bmp", "image/jpeg", "image/png", "image/png", "image/jpeg", "", "image/png"};
    REQUIRE(f.read.pictures.size() == mimes.size());
    for (size_t k = 0; k < mimes.size(); ++k) {
        CAPTURE(k);
        CHECK(f.read.pictures[k].type == ag4::PictureType::FrontCover);
        CHECK(f.read.pictures[k].mime == mimes[k]);
        CHECK(f.read.pictures[k].item_index == k + 1);   // the title is item 0
        const Item& i = f.read.tag.items[f.read.pictures[k].item_index];
        CHECK(i.key == "covr");
        CHECK(i.mime == mimes[k]);
        CHECK(i.value_size == f.read.pictures[k].size);
        REQUIRE(i.payload.has_value());
        CHECK(i.payload->offset == f.read.pictures[k].data.offset);
    }
    mt::check_consistent(f.read, f.tree.bytes.size());
}

TEST_CASE("covr: the picture and the locale of a data atom", "[mp4]") {
    IlstFile f({mb::ilst_item("covr", {mb::data_atom(14, png(), 0x00010002u)})});
    REQUIRE(f.read.tag.items.size() == 1);
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{14, 0x00010002u});
}

TEST_CASE("a picture type on another key is a picture of type Other; an empty image is binary data", "[mp4]") {
    IlstFile f({mb::ilst_item("snap", {mb::data_atom(14, png())}), mb::ilst_item("covr", {mb::data_atom(13, Bytes{})})});
    REQUIRE(f.read.pictures.size() == 1);
    CHECK(f.read.pictures[0].type == ag4::PictureType::Other);
    CHECK(f.read.pictures[0].mime == "image/png");
    REQUIRE(f.read.tag.items.size() == 2);
    CHECK(f.read.tag.items[0].key == "snap");
    CHECK(f.read.tag.items[1].kind == ItemKind::Binary);
    CHECK(mt::diag_has(f.diag, Severity::Warning, "empty image"));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// mdta
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct MdtaFile {
    mb::Part meta;
    Tree tree;
    Diagnostics diag;
    TagRead read;
    MdtaFile(const std::vector<mb::MdtaKey>& keys, const std::vector<mb::Part>& items, const ag4::Limits& limits = {})
        : meta(mb::mdta_meta(keys, items)), tree(mb::box("moov", meta.bytes), limits), read(do_read(limits)) {}
    TagRead do_read(const ag4::Limits& limits) {
        const ag4::Mp4Box& ilst = tree.need({"moov", "meta", "ilst"});
        ag4::Budget budget(limits);
        return ag4::read_mp4_mdta(tree.src, tree.find({"moov", "meta", "keys"}), ilst, ag4::TextFallback::Windows1252, limits, budget, diag);
    }
};

}  // namespace

TEST_CASE("mdta: the keys of the namespaces mdta and udta, other namespaces, the type 0 and the artwork", "[mp4]") {
    const std::vector<mb::MdtaKey> keys = {{"mdta", "com.apple.quicktime.title"},
                                           {"mdta", "com.apple.quicktime.artwork"},
                                           {"udta", mb::cc("cpy")},
                                           {"me4c", "x.y"},
                                           {"mdta", "com.apple.quicktime.rating.user"},
                                           {"mdta", "com.apple.quicktime.location.role"}};
    const mb::Part artwork = mb::mdta_artwork(2, {14, png()});
    const std::vector<mb::Part> items = {
        mb::mdta_text(1, "com.apple.quicktime.title", "Title"),
        artwork,
        mb::mdta_text(3, mb::cc("cpy"), "Copy"),
        mb::mdta_text(4, "me4c:x.y", "V"),
        mb::mdta_item(5, "com.apple.quicktime.rating.user", {mb::data_atom(23, mb::u32(0x40A00000))}, {"5"}),
        mb::mdta_item(6, "com.apple.quicktime.location.role", {mb::data_atom(22, mb::u8(1))}, {"1"}),
        mb::mdta_item(1, "com.apple.quicktime.title", {mb::data_atom(0, mb::text("Untyped"))}, {"Untyped"}),   // type 0: UTF-8 text
        mb::mdta_item(1, "com.apple.quicktime.title", {mb::data_atom(2, mb::cat({mb::u16('U'), mb::u16('2')}))}, {"U2"}),
    };
    MdtaFile f(keys, items);
    CHECK(f.read.tag.type == ag4::TagType::Mp4Mdta);
    CHECK(f.read.tag.position == ag4::TagPosition::Inside);
    CHECK_FALSE(f.read.tag.damaged);
    mt::check_tags(f.tree, f.read.tag, mb::join(items).tags);
    mt::check_pictures(f.tree, f.read, artwork.pics);
    REQUIRE(f.read.pictures.size() == 1);
    CHECK(f.read.pictures[0].type == ag4::PictureType::FrontCover);
    CHECK(f.read.pictures[0].mime == "image/png");
    CHECK(f.read.tag.items[1].key == "com.apple.quicktime.artwork");
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{1, 0});
    mt::check_consistent(f.read, f.tree.bytes.size());
    CHECK(mt::diag_has(f.diag, Severity::Info, "key namespace me4c"));
}

TEST_CASE("mdta: an index of 0 or past the keys is an opaque item", "[mp4]") {
    const std::vector<mb::MdtaKey> keys = {{"mdta", "a.b"}, {"mdta", "c.d"}};
    const mb::Part good = mb::mdta_text(2, "c.d", "ok");
    MdtaFile f(keys, {mb::raw(mb::box_n(0, mb::data_atom(1, mb::text("zero")))), good, mb::raw(mb::box_n(3, mb::data_atom(1, mb::text("past"))))});
    REQUIRE(f.read.tag.items.size() == 3);
    CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
    CHECK(f.read.tag.items[0].key == "#0");
    CHECK(f.read.tag.items[1].key == "c.d");
    CHECK(f.read.tag.items[1].texts == std::vector<std::string>{"ok"});
    CHECK(f.read.tag.items[2].kind == ItemKind::Opaque);
    CHECK(f.read.tag.items[2].key == "#3");
    CHECK(mt::diag_count(f.diag, Severity::Warning) == 2);
}

TEST_CASE("mdta: without a keys box every item is opaque", "[mp4]") {
    mb::Part meta = mb::in_box("meta", mb::join({mb::raw(mb::hdlr_meta("mdta")), mb::ilst({mb::mdta_text(1, "a.b", "v")})}));
    Tree t(mb::box("moov", meta.bytes));
    Diagnostics d;
    ag4::Budget budget{ag4::Limits{}};
    const TagRead r = ag4::read_mp4_mdta(t.src, nullptr, t.need({"moov", "meta", "ilst"}), ag4::TextFallback::Windows1252, {}, budget, d);
    REQUIRE(r.tag.items.size() == 1);
    CHECK(r.tag.items[0].kind == ItemKind::Opaque);
    CHECK(r.tag.items[0].key == "#1");
}

TEST_CASE("mdta: a keys box that is cut short keeps the keys it has", "[mp4]") {
    const auto entry = [](uint32_t size, const std::string& ns, const std::string& value) { return mb::cat({mb::u32(size), mb::text(ns), mb::text(value)}); };
    const auto keys_box = [](uint32_t count, const Bytes& entries) { return mb::full_box("keys", 0, 0, mb::cat({mb::u32(count), entries})); };
    const auto run = [&](const Bytes& keys, std::vector<mb::Part> items) {
        Bytes meta = mb::box("meta", mb::cat({mb::hdlr_meta("mdta"), keys, mb::ilst(items).bytes}));
        auto t = std::make_unique<Tree>(mb::box("moov", meta));
        auto d = std::make_unique<Diagnostics>();
        ag4::Budget budget{ag4::Limits{}};
        TagRead r = ag4::read_mp4_mdta(t->src, t->find({"moov", "meta", "keys"}), t->need({"moov", "meta", "ilst"}), ag4::TextFallback::Windows1252, {}, budget, *d);
        return std::make_tuple(std::move(t), std::move(d), std::move(r));
    };
    const std::vector<mb::Part> items = {mb::mdta_text(1, "a", "x"), mb::mdta_text(2, "b", "y"), mb::mdta_text(3, "c", "z")};
    SECTION("fewer entries than the count") {
        auto [t, d, r] = run(keys_box(3, mb::cat({entry(9, "mdta", "a"), entry(9, "mdta", "b")})), items);
        CHECK(r.tag.damaged);
        REQUIRE(r.tag.items.size() == 3);
        CHECK(r.tag.items[0].key == "a");
        CHECK(r.tag.items[1].key == "b");
        CHECK(r.tag.items[2].kind == ItemKind::Opaque);
        CHECK(mt::diag_has(*d, Severity::Warning, "holds 2 of the 3 keys"));
    }
    SECTION("more entries than the count are ignored") {
        auto [t, d, r] = run(keys_box(1, mb::cat({entry(9, "mdta", "a"), entry(9, "mdta", "b")})), items);
        REQUIRE(r.tag.items.size() == 3);
        CHECK(r.tag.items[0].key == "a");
        CHECK(r.tag.items[1].kind == ItemKind::Opaque);
        CHECK_FALSE(r.tag.damaged);
    }
    SECTION("an entry smaller than its header") {
        auto [t, d, r] = run(keys_box(2, mb::cat({entry(9, "mdta", "a"), mb::u32(4), mb::u32(0)})), items);
        CHECK(r.tag.damaged);
        CHECK(r.tag.items[0].key == "a");
        CHECK(r.tag.items[1].kind == ItemKind::Opaque);
        CHECK(mt::diag_has(*d, Severity::Warning, "smaller than its header"));
    }
    SECTION("an entry past the box") {
        auto [t, d, r] = run(keys_box(2, mb::cat({entry(9, "mdta", "a"), entry(1000, "mdta", "b")})), items);
        CHECK(r.tag.damaged);
        CHECK(r.tag.items[0].key == "a");
        CHECK(r.tag.items[1].kind == ItemKind::Opaque);
        CHECK(mt::diag_has(*d, Severity::Warning, "runs past the keys box"));
    }
    SECTION("a keys box without its count") {
        auto [t, d, r] = run(mb::full_box("keys", 0, 0, mb::bytes_of({0, 0})), items);
        CHECK(r.tag.damaged);
        CHECK(r.tag.items[0].kind == ItemKind::Opaque);
        CHECK(mt::diag_has(*d, Severity::Warning, "shorter than its version, flags and entry count"));
    }
    SECTION("an entry of exactly 8 bytes is a key without text") {
        auto [t, d, r] = run(keys_box(1, entry(8, "mdta", "")), {mb::mdta_text(1, "", "v")});
        CHECK_FALSE(r.tag.damaged);
        REQUIRE(r.tag.items.size() == 1);
        CHECK(r.tag.items[0].key.empty());
        CHECK(r.tag.items[0].texts == std::vector<std::string>{"v"});
        CHECK(d->entries().empty());
    }
    SECTION("a key of the namespace udta with other than 4 bytes") {
        auto [t, d, r] = run(keys_box(1, entry(10, "udta", "ab")), {mb::mdta_text(1, "x", "v")});
        REQUIRE(r.tag.items.size() == 1);
        CHECK(r.tag.items[0].key == "ab");
        CHECK(mt::diag_has(*d, Severity::Warning, "instead of 4"));
    }
}

TEST_CASE("mdta: a count of keys above max_items_per_tag is a limit failure", "[mp4]") {
    ag4::Limits limits;
    limits.max_items_per_tag = 10;
    const Bytes keys = mb::full_box("keys", 0, 0, mb::u32(100));
    Tree t(mb::box("moov", mb::box("meta", mb::cat({mb::hdlr_meta("mdta"), keys, mb::ilst({}).bytes}))));
    Diagnostics d;
    ag4::Budget budget(limits);
    CHECK(mt::status_of([&] { (void)ag4::read_mp4_mdta(t.src, t.find({"moov", "meta", "keys"}), t.need({"moov", "meta", "ilst"}), ag4::TextFallback::Windows1252, limits, budget, d); }) ==
          AG4_LIMIT_EXCEEDED);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// QuickTime user data
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct QtFile {
    Tree tree;
    Diagnostics diag;
    ag4::Budget budget;
    TagRead read;
    explicit QtFile(const Bytes& children, const ag4::Limits& limits = {})
        : tree(in_udta(children), limits), budget(limits), read(ag4::read_qt_udta(tree.src, tree.need({"moov", "udta"}), limits, budget, diag)) {}
};

}  // namespace

TEST_CASE("udta: (c) items with their strings: ISO and Macintosh languages, UTF-8, UTF-16 and Mac OS Roman", "[mp4]") {
    const Bytes cafe_mac = mb::bytes_of({'C', 'a', 'f', 0x8E});                       // 0x8E = e acute in Mac OS Roman
    const Bytes umlauts_mac = mb::bytes_of({0x80, 0x85, 0x86});                       // A, O, U with diaeresis
    const std::vector<mb::Part> parts = {
        mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Title"), mb::qt_string_iso("deu", "Titel")}),
        mb::qt_text_item(mb::cc("ART"), {mb::qt_string_utf16("fra", u"Caf\u00e9", "Caf\xC3\xA9")}),
        mb::qt_text_item(mb::cc("alb"), {mb::qt_string_mac(0, cafe_mac, "Caf\xC3\xA9"), mb::qt_string_mac(2, umlauts_mac, "\xC3\x84\xC3\x96\xC3\x9C")}),
        mb::qt_text_item(mb::cc("cmt"), {mb::qt_string_mac(0x7FFF, cafe_mac, "Caf\xC3\xA9")}),
        mb::qt_text_item(mb::cc("day"), {mb::qt_string_iso("und", "")}),
        mb::qt_text_item(mb::cc("swr"), {mb::qt_string_iso("jpn", "\xE3\x81\x82")}),
    };
    const mb::Part all = mb::join(parts);
    QtFile f(all.bytes);
    CHECK(f.read.tag.type == ag4::TagType::Mp4Udta);
    CHECK(f.read.tag.position == ag4::TagPosition::Inside);
    CHECK_FALSE(f.read.tag.damaged);
    mt::check_tags(f.tree, f.read.tag, all.tags);
    REQUIRE(f.read.tag.items.size() == all.tags.size());
    for (size_t k = 0; k < all.tags.size(); ++k) {
        CAPTURE(k);
        CHECK(f.read.tag.items[k].language == all.tags[k].lang);
        CHECK(f.read.tag.items[k].kind == ItemKind::Text);
    }
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{mb::pack_language("eng")});
    CHECK(f.read.tag.items[3].numbers == std::vector<uint64_t>{0});
    CHECK(f.read.tag.items[4].numbers == std::vector<uint64_t>{2});
    CHECK(f.read.tag.items[2].encoding == ag4::Encoding::Utf16Bom);
    CHECK(f.read.tag.items[3].encoding == ag4::Encoding::MacRoman);
    CHECK(f.read.tag.items[4].encoding == ag4::Encoding::MacRoman);
    CHECK(f.read.tag.items[0].encoding == ag4::Encoding::Utf8);
    CHECK(f.read.tag.items[5].language == "mac:unspecified");
    CHECK(f.read.tag.items[5].numbers == std::vector<uint64_t>{0x7FFF});
    CHECK(f.read.tag.items[5].encoding == ag4::Encoding::MacRoman);
    CHECK(f.diag.entries().empty());
    mt::check_consistent(f.read, f.tree.bytes.size());
    // the second string of an item has the same raw (the whole item box), the strings are two items
    CHECK(f.read.tag.items[0].raw.offset == f.read.tag.items[1].raw.offset);
    CHECK(f.read.tag.items[0].raw.length == f.read.tag.items[1].raw.length);
}

TEST_CASE("udta: a Macintosh language of another script keeps the bytes", "[mp4]") {
    const Bytes sjis = mb::bytes_of({0x82, 0xA0});
    const mb::Part item = mb::qt_text_item(mb::cc("nam"), {mb::qt_string_mac(11, sjis, "")});   // 11 = Japanese
    QtFile f(item.bytes);
    REQUIRE(f.read.tag.items.size() == 1);
    CHECK(f.read.tag.items[0].kind == ItemKind::Binary);
    CHECK(f.read.tag.items[0].language == "mac:11");
    CHECK(hex_slice(f.tree, f.read.tag.items[0]) == "82A0");
    CHECK(mt::diag_has(f.diag, Severity::Warning, "Japanese"));
    // the variants of Mac OS Roman and a code the table does not define are not decoded either
    for (int code : {15, 17, 18, 24, 37, 95, 200, 0x3FF}) {
        CAPTURE(code);
        QtFile g(mb::qt_text_item(mb::cc("nam"), {mb::qt_string_mac(static_cast<uint16_t>(code), mb::text("a"), "")}).bytes);
        REQUIRE(g.read.tag.items.size() == 1);
        CHECK(g.read.tag.items[0].kind == ItemKind::Binary);
    }
}

TEST_CASE("udta: the size of a text record is the length of the text alone (QTFF, FFmpeg)", "[mp4]") {
    // the bytes as FFmpeg's muxer writes them (u16 text length, u16 language 'und', the text), literally: not made with the builder
    const Bytes ffmpeg_shaped = mb::bytes_of({0x00, 0x0C, 0x55, 0xC4, 'C', 'o', 'r', 'p', 'u', 's', ' ', 'T', 'i', 't', 'l', 'e',   // "Corpus Title"
                                              0x00, 0x08, 0x15, 0xC7, 'S', 'o', 'f', 't', 'w', 'a', 'r', 'e'});                       // eng, "Software"
    QtFile f(mb::box(mb::cc("nam"), ffmpeg_shaped));
    CHECK_FALSE(f.read.tag.damaged);
    REQUIRE(f.read.tag.items.size() == 2);
    CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"Corpus Title"});
    CHECK(f.read.tag.items[1].texts == std::vector<std::string>{"Software"});
    CHECK(f.read.tag.items[1].language == "eng");
    CHECK(f.diag.entries().empty());
}

TEST_CASE("udta: other children of udta are ignored", "[mp4]") {
    const mb::Part nam = mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "T")});
    const Bytes others = mb::cat({mb::box("name", mb::text("obj")), mb::box("tagc", mb::text("public.x")), mb::asset_text("titl", "eng", "3gpp").bytes,
                                  mb::box("free", mb::zeros(8)), nam.bytes});
    QtFile f(others);
    mt::check_tags(f.tree, f.read.tag, nam.tags);
}

TEST_CASE("udta: records that do not fit end the item", "[mp4]") {
    const Bytes good = mb::qt_text_item(mb::cc("ART"), {mb::qt_string_iso("eng", "A")}).bytes;
    SECTION("a record of size 0 is an empty text") {
        QtFile f(mb::cat({mb::box(mb::cc("nam"), mb::cat({mb::u16(0), mb::u16(0x55C4)})), good}));
        CHECK_FALSE(f.read.tag.damaged);
        REQUIRE(f.read.tag.items.size() == 2);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{""});
        CHECK(f.read.tag.items[1].texts == std::vector<std::string>{"A"});
    }
    SECTION("a record past the item") {
        QtFile f(mb::cat({mb::box(mb::cc("nam"), mb::cat({mb::u16(3), mb::u16(0x55C4), mb::text("ab")})), good}));
        CHECK(f.read.tag.damaged);
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].key == "\xC2\xA9" "ART");
        CHECK(mt::diag_has(f.diag, Severity::Warning, "runs past the end of its item"));
    }
    SECTION("the first record is kept when the second does not fit") {
        QtFile f(mb::box(mb::cc("nam"), mb::cat({mb::u16(1), mb::u16(0x55C4), mb::text("a"), mb::u16(5), mb::u16(0x55C4), mb::text("b")})));
        CHECK(f.read.tag.damaged);
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"a"});
    }
    SECTION("bytes behind the last record are information") {
        QtFile f(mb::box(mb::cc("nam"), mb::cat({mb::u16(1), mb::u16(0x55C4), mb::text("a"), mb::bytes_of({0, 0, 0})})));
        CHECK_FALSE(f.read.tag.damaged);
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(mt::diag_has(f.diag, Severity::Info, "3 bytes behind"));
    }
    SECTION("an item without records has no items") {
        QtFile f(mb::box(mb::cc("nam")));
        CHECK(f.read.tag.items.empty());
        CHECK_FALSE(f.read.tag.damaged);
    }
    SECTION("an invalid ISO code is reported and the text read as UTF-8") {
        QtFile f(mb::box(mb::cc("nam"), mb::cat({mb::u16(2), mb::u16(0x8123), mb::text("ab")})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"ab"});
        CHECK(f.read.tag.items[0].language.empty());
        CHECK(mt::diag_has(f.diag, Severity::Warning, "not a packed ISO"));
    }
    SECTION("invalid UTF-8 in an ISO text") {
        QtFile f(mb::box(mb::cc("nam"), mb::cat({mb::u16(2), mb::u16(0x55C4), mb::bytes_of({'a', 0xFF})})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"a\xEF\xBF\xBD"});
        CHECK(mt::diag_has(f.diag, Severity::Warning, "not valid"));
    }
}

TEST_CASE("udta: more strings than max_items_per_tag is a limit failure", "[mp4]") {
    const mb::Part item = mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "1"), mb::qt_string_iso("deu", "2"), mb::qt_string_iso("fra", "3")});
    ag4::Limits limits;
    limits.max_items_per_tag = 3;
    CHECK(mt::status_of([&] { QtFile f(item.bytes, limits); }) == AG4_OK);
    limits.max_items_per_tag = 2;
    CHECK(mt::status_of([&] { QtFile f(item.bytes, limits); }) == AG4_LIMIT_EXCEEDED);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// 3GPP asset boxes
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct AssetFile {
    Tree tree;
    Diagnostics diag;
    ag4::Budget budget;
    TagRead read;
    explicit AssetFile(const Bytes& children, const ag4::Limits& limits = {})
        : tree(in_udta(children), limits), budget(limits), read(ag4::read_3gpp_assets(tree.src, tree.need({"moov", "udta"}), limits, budget, diag)) {}
};

// The items as the builder's manifest lists them: key and value (an albm track number is the key "albm.track", every keyword its own entry).
std::vector<std::pair<std::string, std::string>> manifest_of(const AssetFile& f) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const Item& i : f.read.tag.items) {
        if (i.kind == ItemKind::Picture || i.kind == ItemKind::Opaque) continue;
        REQUIRE(!i.texts.empty());
        if (i.key == "kywd") {
            for (const std::string& k : i.texts) out.emplace_back("kywd", k);
        } else if (i.key == "albm") {
            out.emplace_back("albm", i.texts[0]);
            if (i.texts.size() > 1) out.emplace_back("albm.track", i.texts[1]);
        } else {
            out.emplace_back(i.key, i.texts[0]);
        }
    }
    return out;
}

}  // namespace

TEST_CASE("3gpp: the language and string boxes, UTF-8 and UTF-16", "[mp4]") {
    const std::vector<mb::Part> parts = {
        mb::asset_text("titl", "eng", "Title"),    mb::asset_text("dscp", "deu", "Beschreibung"), mb::asset_text("cprt", "eng", "(c) Me"),
        mb::asset_text("perf", "fra", "Artiste"),  mb::asset_text("auth", "eng", "Author"),       mb::asset_text("gnre", "eng", "Rock"),
        mb::asset_text("coll", "eng", "Collection"), mb::asset_text("titl", "fra", "Caf\xC3\xA9", true, u"Caf\u00e9"),
        mb::asset_text("titl", "jpn", "\xE3\x81\x82", false),
    };
    const mb::Part all = mb::join(parts);
    AssetFile f(all.bytes);
    CHECK(f.read.tag.type == ag4::TagType::Asset3gpp);
    CHECK(f.read.tag.position == ag4::TagPosition::Inside);
    CHECK_FALSE(f.read.tag.damaged);
    CHECK(f.diag.entries().empty());
    REQUIRE(f.read.tag.items.size() == all.tags.size());
    for (size_t k = 0; k < all.tags.size(); ++k) {
        CAPTURE(k);
        CHECK(f.read.tag.items[k].key == all.tags[k].key);
        CHECK(f.read.tag.items[k].texts == std::vector<std::string>{all.tags[k].value});
        CHECK(f.read.tag.items[k].language == all.tags[k].lang);
        CHECK(f.read.tag.items[k].kind == ItemKind::Text);
    }
    CHECK(f.read.tag.items[7].encoding == ag4::Encoding::Utf16Bom);
    CHECK(f.read.tag.items[0].encoding == ag4::Encoding::Utf8);
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{mb::pack_language("eng")});
    mt::check_consistent(f.read, f.tree.bytes.size());
}

TEST_CASE("3gpp: albm, yrrc, urat, kywd, loci, rtng, clsf", "[mp4]") {
    const std::vector<mb::Part> parts = {
        mb::asset_albm("eng", "Album", 7),
        mb::asset_albm("eng", "Album Two", std::nullopt),
        mb::asset_yrrc(1999),
        mb::asset_urat(40),
        mb::asset_kywd("eng", {"one", "two", "three"}),
        mb::asset_loci("eng", "Place", 1, -(10 << 16), 20 << 16, 300 << 16, "Earth", "notes"),
        mb::asset_rtng("BBFC", "PG13", "eng", "Parental"),
        mb::asset_clsf("ABCD", 0, "eng", "Class"),
    };
    const mb::Part all = mb::join(parts);
    AssetFile f(all.bytes);
    CHECK(f.diag.entries().empty());
    const auto got = manifest_of(f);
    REQUIRE(got.size() == all.tags.size());
    for (size_t k = 0; k < got.size(); ++k) {
        CAPTURE(k);
        CHECK(got[k].first == all.tags[k].key);
        CHECK(got[k].second == all.tags[k].value);
    }
    REQUIRE(f.read.tag.items.size() == 8);
    const auto& items = f.read.tag.items;
    CHECK(items[0].numbers == std::vector<uint64_t>{mb::pack_language("eng"), 7});
    CHECK(items[1].numbers == std::vector<uint64_t>{mb::pack_language("eng")});
    CHECK(items[2].kind == ItemKind::Number);
    CHECK(items[2].numbers == std::vector<uint64_t>{1999});
    CHECK(items[2].language.empty());
    CHECK(items[3].kind == ItemKind::Number);
    CHECK(items[3].numbers == std::vector<uint64_t>{40});
    CHECK(items[4].texts == std::vector<std::string>{"one", "two", "three"});
    CHECK(items[5].texts == std::vector<std::string>{"Place", "Earth", "notes"});
    CHECK(items[5].numbers ==
          std::vector<uint64_t>{mb::pack_language("eng"), 1, static_cast<uint64_t>(-(10 << 16)), static_cast<uint64_t>(20 << 16), static_cast<uint64_t>(300 << 16)});
    CHECK(items[6].numbers == std::vector<uint64_t>{mb::pack_language("eng"), 0x42424643u, 0x50473133u});   // 'BBFC', 'PG13'
    CHECK(items[7].numbers == std::vector<uint64_t>{mb::pack_language("eng"), 0x41424344u, 0});
}

TEST_CASE("3gpp: a UTF-16 title and a track number behind it", "[mp4]") {
    Bytes body = mb::cat({mb::u16(mb::pack_language("eng")), mb::asset_string_utf16(u"Caf\u00e9"), mb::u8(9)});
    AssetFile f(mb::full_box("albm", 0, 0, body));
    REQUIRE(f.read.tag.items.size() == 1);
    CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"Caf\xC3\xA9", "9"});
    CHECK(f.read.tag.items[0].numbers == std::vector<uint64_t>{mb::pack_language("eng"), 9});
    CHECK(f.diag.entries().empty());
}

TEST_CASE("3gpp: thmb is a picture of type Other", "[mp4]") {
    const mb::Part thumb = mb::asset_thmb(jpeg());
    const mb::Part title = mb::asset_text("titl", "eng", "T");
    AssetFile f(mb::cat({title.bytes, thumb.bytes}));
    mt::check_pictures(f.tree, f.read, thumb.pics);
    REQUIRE(f.read.pictures.size() == 1);
    CHECK(f.read.pictures[0].type == ag4::PictureType::Other);
    CHECK(f.read.pictures[0].mime == "image/jpeg");
    CHECK(f.read.pictures[0].item_index == 1);
    mt::check_consistent(f.read, f.tree.bytes.size());
    // another format code: the media type from the bytes
    AssetFile g(mb::full_box("thmb", 0, 0, mb::cat({mb::text("png "), png()})));
    REQUIRE(g.read.pictures.size() == 1);
    CHECK(g.read.pictures[0].mime == "image/png");
}

TEST_CASE("3gpp: a version other than 0, a box too short, fields that do not fit", "[mp4]") {
    SECTION("version 1") {
        AssetFile f(mb::full_box("titl", 1, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::cstr("x")})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "version 1"));
    }
    SECTION("no room for version and flags") {
        AssetFile f(mb::box("titl", mb::bytes_of({0, 0})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(f.read.tag.damaged);
    }
    SECTION("no room for the language") {
        AssetFile f(mb::full_box("titl", 0, 0, mb::u8(0)));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(f.read.tag.damaged);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "too short"));
    }
    SECTION("rtng, clsf, loci, yrrc, urat, thmb, kywd without their fixed fields") {
        for (const char* type : {"rtng", "clsf", "loci", "yrrc", "urat", "thmb", "kywd", "albm"}) {
            CAPTURE(type);
            AssetFile f(mb::full_box(type, 0, 0, mb::bytes_of({0})));
            REQUIRE(f.read.tag.items.size() == 1);
            CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
            CHECK(f.read.tag.damaged);
        }
    }
    SECTION("thmb with a format and no image") {
        AssetFile f(mb::full_box("thmb", 0, 0, mb::text("jpeg")));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(f.read.pictures.empty());
    }
    SECTION("loci ends after the name") {
        AssetFile f(mb::full_box("loci", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::cstr("Place"), mb::bytes_of({1, 0, 0})})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(f.read.tag.damaged);
    }
    SECTION("the keywords announced are not all there") {
        AssetFile f(mb::full_box("kywd", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::u8(3), mb::u8(2), mb::bytes_of({'a', 0})})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"a"});
        CHECK(f.read.tag.damaged);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "1 of the 3 keywords"));
    }
    SECTION("a keyword one byte longer than the box") {
        AssetFile f(mb::full_box("kywd", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::u8(1), mb::u8(3), mb::bytes_of({'a', 0})})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts.empty());
        CHECK(f.read.tag.damaged);
    }
    SECTION("a keyword past the box") {
        AssetFile f(mb::full_box("kywd", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::u8(2), mb::u8(2), mb::bytes_of({'a', 0}), mb::u8(50), mb::text("zz")})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"a"});
        CHECK(f.read.tag.damaged);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "keyword runs past"));
    }
}

TEST_CASE("3gpp: a string without its terminator, a missing string, invalid text, an invalid language", "[mp4]") {
    SECTION("unterminated UTF-8") {
        AssetFile f(mb::full_box("titl", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::text("abc")})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"abc"});
        CHECK(mt::diag_has(f.diag, Severity::Warning, "no terminator"));
    }
    SECTION("UTF-16 with a little-endian mark") {
        AssetFile f(mb::full_box("titl", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::bytes_of({0xFF, 0xFE, 'a', 0, 'b', 0, 0, 0})})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"ab"});
        CHECK(f.read.tag.items[0].encoding == ag4::Encoding::Utf16Bom);
        CHECK(f.diag.entries().empty());
    }
    SECTION("unterminated UTF-16") {
        AssetFile f(mb::full_box("titl", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::u16(0xFEFF), mb::u16('a'), mb::u16('b')})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"ab"});
        CHECK(mt::diag_has(f.diag, Severity::Warning, "no terminator"));
    }
    SECTION("no string at all") {
        AssetFile f(mb::full_box("titl", 0, 0, mb::u16(mb::pack_language("eng"))));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{""});
        CHECK(mt::diag_has(f.diag, Severity::Warning, "string is missing"));
    }
    SECTION("an empty string") {
        AssetFile f(mb::full_box("titl", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::u8(0)})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{""});
        CHECK(f.diag.entries().empty());
    }
    SECTION("invalid UTF-8") {
        AssetFile f(mb::full_box("titl", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::bytes_of({'a', 0xFF, 0})})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"a\xEF\xBF\xBD"});
        CHECK(mt::diag_has(f.diag, Severity::Warning, "not valid"));
    }
    SECTION("a language that is no packed code") {
        AssetFile f(mb::full_box("titl", 0, 0, mb::cat({mb::u16(0x0000), mb::cstr("x")})));
        REQUIRE(f.read.tag.items.size() == 1);
        CHECK(f.read.tag.items[0].language.empty());
        CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"x"});
        CHECK(mt::diag_has(f.diag, Severity::Info, "not a packed ISO"));
    }
}

TEST_CASE("3gpp: boxes of other types are ignored", "[mp4]") {
    const mb::Part t = mb::asset_text("titl", "eng", "T");
    AssetFile f(mb::cat({mb::box("name", mb::text("x")), mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Q")}).bytes, t.bytes}));
    REQUIRE(f.read.tag.items.size() == 1);
    CHECK(f.read.tag.items[0].texts == std::vector<std::string>{"T"});
}

TEST_CASE("3gpp: more boxes than max_items_per_tag is a limit failure", "[mp4]") {
    const Bytes two = mb::cat({mb::asset_text("titl", "eng", "1").bytes, mb::asset_text("dscp", "eng", "2").bytes});
    ag4::Limits limits;
    limits.max_items_per_tag = 2;
    CHECK(mt::status_of([&] { AssetFile f(two, limits); }) == AG4_OK);
    limits.max_items_per_tag = 1;
    CHECK(mt::status_of([&] { AssetFile f(two, limits); }) == AG4_LIMIT_EXCEEDED);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// ID32
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct Id32File {
    Tree tree;
    Diagnostics diag;
    ag4::Budget budget;
    ag4::Id32Read read;
    explicit Id32File(const Bytes& id32_box, const ag4::Limits& limits = {})
        : tree(mb::box("moov", mb::full_box("meta", 0, 0, mb::cat({mb::hdlr_meta("ID32"), id32_box}))), limits),
          budget(limits),
          read(ag4::read_id32(tree.src, tree.need({"moov", "meta", "ID32"}), ag4::TextFallback::Windows1252, limits, budget, diag)) {}
};

}  // namespace

TEST_CASE("ID32: the ID3v2 tag of the box is read by the ID3v2 codec", "[mp4]") {
    const mb::Part box = mb::id32_box("eng", mb::id3v2_text_tag({{"TIT2", "Song"}, {"TPE1", "Band"}}),
                                      {mb::Tag{"", "TIT2", "Song", ""}, mb::Tag{"", "TPE1", "Band", ""}});
    Id32File f(box.bytes);
    const ag4::TagInstance& tag = f.read.read.tag;
    CHECK(tag.type == ag4::TagType::Id3v2InContainer);
    CHECK(tag.position == ag4::TagPosition::Inside);
    CHECK(tag.version_major == 3);
    CHECK_FALSE(tag.damaged);
    CHECK(f.read.language == "eng");
    CHECK(f.read.language_raw == mb::pack_language("eng"));
    REQUIRE(tag.items.size() == box.tags.size());
    for (size_t k = 0; k < box.tags.size(); ++k) {
        CHECK(tag.items[k].key == box.tags[k].key);
        CHECK(tag.items[k].texts == std::vector<std::string>{box.tags[k].value});
    }
    const ag4::Mp4Box& b = f.tree.need({"moov", "meta", "ID32"});
    CHECK(tag.range.offset == b.payload.offset + 6);
    CHECK(tag.range.length == b.payload.length - 6);
    mt::check_consistent(f.read.read, f.tree.bytes.size());
    CHECK(f.diag.entries().empty());
}

TEST_CASE("ID32: a box that does not hold a tag gives an empty damaged tag", "[mp4]") {
    const Bytes tag = mb::id3v2_text_tag({{"TIT2", "Song"}});
    SECTION("shorter than version, flags and language") {
        Id32File f(mb::box("ID32", mb::bytes_of({0, 0, 0, 0, 1})));
        CHECK(f.read.read.tag.damaged);
        CHECK(f.read.read.tag.items.empty());
        CHECK(mt::diag_has(f.diag, Severity::Warning, "shorter than"));
    }
    SECTION("a version other than 0") {
        Id32File f(mb::full_box("ID32", 1, 0, mb::cat({mb::u16(mb::pack_language("eng")), tag})));
        CHECK(f.read.read.tag.damaged);
        CHECK(f.read.read.tag.items.empty());
        CHECK(mt::diag_has(f.diag, Severity::Warning, "version 1"));
    }
    SECTION("no ID3 header") {
        Id32File f(mb::full_box("ID32", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::zeros(40)})));
        CHECK(f.read.read.tag.damaged);
        CHECK(f.read.read.tag.items.empty());
        CHECK(f.read.read.tag.type == ag4::TagType::Id3v2InContainer);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "does not hold an ID3v2 tag"));
    }
    SECTION("only the language") {
        Id32File f(mb::full_box("ID32", 0, 0, mb::u16(mb::pack_language("eng"))));
        CHECK(f.read.read.tag.damaged);
        CHECK(f.read.language == "eng");
    }
    SECTION("the tag runs past the box") {
        Bytes cut = tag;
        cut.resize(cut.size() - 5);
        Id32File f(mb::full_box("ID32", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), cut})));
        CHECK(f.read.read.tag.damaged);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "runs past the end of the ID32 box"));
        CHECK(f.read.read.tag.items.empty());
        mt::check_consistent(f.read.read, f.tree.bytes.size());
    }
    SECTION("an invalid language is reported") {
        Id32File f(mb::full_box("ID32", 0, 0, mb::cat({mb::u16(0x0000), tag})));
        CHECK(f.read.language.empty());
        CHECK_FALSE(f.read.read.tag.damaged);
        REQUIRE(f.read.read.tag.items.size() == 1);
        CHECK(mt::diag_has(f.diag, Severity::Info, "not a packed ISO"));
    }
}
