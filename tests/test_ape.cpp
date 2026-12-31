// SPDX-License-Identifier: LGPL-2.1-or-later
// The APE tag codec.  The cases are those of AG3's specification tests (AudioGenie3, tests/test_tags_spec.cpp), ported; the tags are built
// from the APE tag specification (wiki.hydrogenaud.io: APEv2 specification): items of 4 bytes value size, 4 bytes flags, the key, a NUL and
// the value; a 32-byte footer (and header in v2) with "APETAGEX", version, size (items and footer), item count and flags.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/limits.hpp"
#include "formats/tag_extents.hpp"
#include "io/source.hpp"
#include "tags/ape.hpp"

#include <string>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

// The codec with a budget of its own (the limits of the call).
ApeRead read_ape(std::span<const std::byte> bytes, uint64_t offset, TagPosition position, TextFallback fallback, const Limits& limits) {
    Budget budget(limits);
    return ag4::read_ape(bytes, offset, position, fallback, limits, budget);
}

Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}

void put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }

Bytes item(const std::string& key, const Bytes& value, uint32_t flags = 0) {
    Bytes b;
    put32(b, static_cast<uint32_t>(value.size()));
    put32(b, flags);
    append(b, text(key));
    b.push_back(std::byte{0});
    append(b, value);
    return b;
}

Bytes header_or_footer(uint32_t version, uint32_t size, uint32_t count, bool with_header, bool is_header) {
    Bytes b = text("APETAGEX");
    put32(b, version);
    put32(b, size);
    put32(b, count);
    put32(b, (with_header ? 0x80000000u : 0u) | (is_header ? 0x20000000u : 0u));
    b.resize(b.size() + 8, std::byte{0});
    return b;
}

Bytes tag(uint32_t version, const std::vector<Bytes>& items, bool with_header = true) {
    Bytes body;
    for (const Bytes& i : items) append(body, i);
    const uint32_t size = static_cast<uint32_t>(body.size() + 32);
    const uint32_t count = static_cast<uint32_t>(items.size());
    Bytes all;
    if (with_header) append(all, header_or_footer(version, size, count, true, true));
    append(all, body);
    append(all, header_or_footer(version, size, count, with_header, false));
    return all;
}

const Item* find(const TagInstance& t, const std::string& key) {
    for (const Item& i : t.items)
        if (i.key == key) return &i;
    return nullptr;
}

std::string value(const TagInstance& t, const std::string& key) {
    const Item* i = find(t, key);
    return i && !i->texts.empty() ? i->texts[0] : std::string();
}

ApeRead read(const Bytes& b, uint64_t offset = 0, TextFallback fallback = TextFallback::Windows1252) {
    return read_ape(b, offset, TagPosition::End, fallback, Limits::defaults());
}

}  // namespace

TEST_CASE("APE v2: the items, their raw ranges and the version") {
    const Bytes t = tag(2000, {item("Title", text("A title")), item("Artist", text("An artist"))});
    const ApeRead r = read(t, 4000);
    CHECK(r.tag.type == TagType::Ape2);
    CHECK(r.tag.version_major == 2);
    CHECK(r.tag.position == TagPosition::End);
    CHECK(r.tag.range.offset == 4000);
    CHECK(r.tag.range.length == t.size());
    CHECK_FALSE(r.tag.damaged);
    CHECK(value(r.tag, "Title") == "A title");
    CHECK(value(r.tag, "Artist") == "An artist");
    REQUIRE(find(r.tag, "Title") != nullptr);
    CHECK(find(r.tag, "Title")->raw.offset == 4000 + 32);
    CHECK(find(r.tag, "Title")->raw.length == item("Title", text("A title")).size());
}

TEST_CASE("APE v2: item keys") {
    // keys of 2 to 255 characters; ID3, TAG, OggS and MP+ are not allowed as keys and are kept as opaque items
    const Bytes t = tag(2000, {item("AB", text("two characters")), item(std::string(255, 'k'), text("long")), item("ID3", text("x")),
                               item("TAG", text("y")), item("OggS", text("z")), item("MP+", text("w"))});
    const ApeRead r = read(t);
    CHECK(value(r.tag, "AB") == "two characters");
    CHECK(value(r.tag, std::string(255, 'k')) == "long");
    for (const char* k : {"ID3", "TAG", "OggS", "MP+"}) {
        INFO(k);
        REQUIRE(find(r.tag, k) != nullptr);
        CHECK(find(r.tag, k)->kind == ItemKind::Opaque);
        CHECK(find(r.tag, k)->texts.empty());
    }
    // a key of one character (or of 256) cannot be told from damage: the walk ends there
    const ApeRead short_key = read(tag(2000, {item("Title", text("t")), item("A", text("one"))}));
    CHECK(value(short_key.tag, "Title") == "t");
    CHECK(find(short_key.tag, "A") == nullptr);
    CHECK(short_key.tag.damaged);
}

TEST_CASE("APE v2: item types (text, binary, locator) and the read-only flag") {
    const Bytes bin = {std::byte{0x00}, std::byte{0x01}, std::byte{0x02}};
    const Bytes t = tag(2000, {item("Title", text("text")), item("Some Data", bin, 2), item("Weblink", text("http://x/y"), 4),
                               item("Artist", text("ro"), 1)});
    const ApeRead r = read(t, 100);
    CHECK(value(r.tag, "Title") == "text");
    CHECK(value(r.tag, "Artist") == "ro");   // read-only is a flag, not a type
    REQUIRE(find(r.tag, "Some Data") != nullptr);
    CHECK(find(r.tag, "Some Data")->kind == ItemKind::Binary);
    CHECK(find(r.tag, "Some Data")->texts.empty());
    REQUIRE(find(r.tag, "Some Data")->payload.has_value());
    CHECK(find(r.tag, "Some Data")->payload->length == 3);
    CHECK(find(r.tag, "Weblink")->kind == ItemKind::Url);   // a locator is UTF-8 text
    CHECK(value(r.tag, "Weblink") == "http://x/y");
}

TEST_CASE("APE v2: a list of values is separated by $00") {
    const Bytes two = {std::byte{'A'}, std::byte{'B'}, std::byte{0}, std::byte{'C'}, std::byte{'D'}};
    const ApeRead r = read(tag(2000, {item("Artist", two)}));
    REQUIRE(find(r.tag, "Artist") != nullptr);
    CHECK(find(r.tag, "Artist")->texts == std::vector<std::string>{"AB", "CD"});
}

TEST_CASE("APE: a text value with more values than MaxItemsPerTag is kept as it is") {
    // 70,000 values of one character: without a bound millions of them would be allocated for a large tag
    Bytes zeros;
    for (int k = 0; k < 70000; ++k) zeros.insert(zeros.end(), {std::byte{'x'}, std::byte{0}});
    const ApeRead r = read(tag(2000, {item("Title", text("x")), item("Comment", zeros)}));
    REQUIRE(find(r.tag, "Comment") != nullptr);
    CHECK(find(r.tag, "Comment")->kind == ItemKind::Opaque);
    CHECK(find(r.tag, "Comment")->texts.empty());
    CHECK(find(r.tag, "Comment")->payload->length == zeros.size());
    CHECK(value(r.tag, "Title") == "x");
    Limits limits;
    limits.max_items_per_tag = 3;
    const Bytes three = text("a");
    Bytes values = three;
    for (const char* v : {"b", "c"}) {
        values.push_back(std::byte{0});
        append(values, text(v));
    }
    CHECK(read_ape(tag(2000, {item("Artist", values)}), 0, TagPosition::End, TextFallback::Windows1252, limits).tag.items.at(0).texts.size() == 3);
    values.push_back(std::byte{0});
    append(values, text("d"));
    CHECK(read_ape(tag(2000, {item("Artist", values)}), 0, TagPosition::End, TextFallback::Windows1252, limits).tag.items.at(0).kind == ItemKind::Opaque);
}

TEST_CASE("APE v2: values are UTF-8; APE v1 values are read with TextFallback") {
    const ApeRead v2 = read(tag(2000, {item("Artist", text("M\xC3\xBCller"))}));
    CHECK(value(v2.tag, "Artist") == "M\xC3\xBCller");
    const Bytes ansi = {std::byte{'M'}, std::byte{0xFC}, std::byte{'l'}, std::byte{'l'}, std::byte{'e'}, std::byte{'r'}};
    const ApeRead v1 = read(tag(1000, {item("Artist", ansi), item("Title", text("t"))}, false));
    CHECK(v1.tag.type == TagType::Ape1);
    CHECK(v1.tag.version_major == 1);
    CHECK(value(v1.tag, "Artist") == "M\xC3\xBCller");
    CHECK(value(v1.tag, "Title") == "t");
    CHECK(value(read(tag(1000, {item("Artist", text("M\xC3\xBCller"))}, false)).tag, "Artist") == "M\xC3\xBCller");   // valid UTF-8 is read as UTF-8
}

TEST_CASE("APE: a key with a byte outside of ASCII is read with TextFallback") {
    const ApeRead r = read(tag(2000, {item("Caf\xE9", text("value")), item("Title", text("T"))}));
    CHECK(value(r.tag, "Caf\xC3\xA9") == "value");   // 0xE9 is U+00E9 in Windows-1252
    CHECK(value(r.tag, "Title") == "T");
}

TEST_CASE("APE: cover art items are pictures") {
    Bytes cover = text("front.jpg");
    cover.push_back(std::byte{0});
    append(cover, Bytes{std::byte{0xFF}, std::byte{0xD8}, std::byte{0xFF}, std::byte{0xE0}, std::byte{1}, std::byte{2}});
    Bytes back = text("");
    back.push_back(std::byte{0});
    append(back, Bytes{std::byte{0x89}, std::byte{'P'}, std::byte{'N'}, std::byte{'G'}});
    const ApeRead r = read(tag(2000, {item("Title", text("t")), item("Cover Art (Front)", cover, 2), item("Cover Art (Back)", back, 2)}), 1000);
    REQUIRE(r.pictures.size() == 2);
    CHECK(r.pictures[0].type == PictureType::FrontCover);
    CHECK(r.pictures[0].description == "front.jpg");
    CHECK(r.pictures[0].item_index == 1);
    CHECK(r.pictures[0].data.length == 6);
    CHECK(find(r.tag, "Cover Art (Front)")->kind == ItemKind::Picture);
    const ByteRange item_raw = find(r.tag, "Cover Art (Front)")->raw;
    CHECK(r.pictures[0].data.offset == item_raw.end() - 6);   // the image ends the item
    CHECK(r.pictures[1].type == PictureType::BackCover);
    CHECK(r.pictures[1].description.empty());
    CHECK(r.pictures[1].data.length == 4);
}

TEST_CASE("APE: an item that runs past the tag ends the walk, what was read stays") {
    Bytes t = tag(2000, {item("Title", text("t")), item("Artist", text("a"))});
    // the value size of the second item (at 32 + the size of the first item) is made huge
    const size_t second = 32 + item("Title", text("t")).size();
    t[second] = std::byte{0xFF};
    t[second + 1] = std::byte{0xFF};
    const ApeRead r = read(t);
    CHECK(value(r.tag, "Title") == "t");
    CHECK(find(r.tag, "Artist") == nullptr);
    CHECK(r.tag.damaged);
}

TEST_CASE("APE: a single block with the header bit is the footer only (no read before the items)") {
    // found by fuzz_ape (M2.5): 32 bytes whose block has the "is header" flag were taken as header and footer at once, and the items were
    // computed as 32 - 32 - 32 bytes long (an overflow of size_t: a read far behind the buffer)
    const Bytes block = {std::byte{'A'}, std::byte{'P'}, std::byte{'E'}, std::byte{'T'}, std::byte{'A'}, std::byte{'G'}, std::byte{'E'},
                         std::byte{'X'}, std::byte{0xD0}, std::byte{0x07}, std::byte{0},    std::byte{0},    std::byte{0x60}, std::byte{0},
                         std::byte{0},    std::byte{0},    std::byte{3},    std::byte{0},    std::byte{0},    std::byte{0},    std::byte{0},
                         std::byte{0},    std::byte{0},    std::byte{0x74}, std::byte{0x29}, std::byte{0},    std::byte{'c'},  std::byte{'.'},
                         std::byte{'j'},  std::byte{'p'},  std::byte{'g'},  std::byte{0}};
    REQUIRE(block.size() == 32);
    for (const TagPosition position : {TagPosition::End, TagPosition::Start}) {
        const ApeRead r = read_ape(block, 0, position, TextFallback::Windows1252, Limits::defaults());
        CHECK(r.tag.items.empty());
    }
}

TEST_CASE("APE: more items than MaxItemsPerTag give LimitExceeded") {
    std::vector<Bytes> items;
    for (int i = 0; i < 5; ++i) items.push_back(item("Key" + std::to_string(i), text("v")));
    Limits limits;
    limits.max_items_per_tag = 4;
    try {
        (void)read_ape(tag(2000, items), 0, TagPosition::End, TextFallback::Windows1252, limits);
        FAIL("expected LimitExceeded");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
    limits.max_items_per_tag = 5;
    CHECK(read_ape(tag(2000, items), 0, TagPosition::End, TextFallback::Windows1252, limits).tag.items.size() == 5);
}

TEST_CASE("APE: a footer with a huge number of fields is no tag (tag_extents)") {
    Bytes t = tag(2000, {item("Title", text("Hello"))});
    for (size_t at : {static_cast<size_t>(16), t.size() - 16})
        for (int i = 0; i < 4; ++i) t[at + i] = std::byte{0x7F};
    Bytes file(1000, std::byte{0});
    append(file, t);
    MemorySource src(file);
    Diagnostics diag;
    const TagExtents e = find_tag_extents(src, Limits::defaults(), diag);
    CHECK(e.trailing.empty());
    CHECK(e.audio_end == file.size());
}

TEST_CASE("APE: an item of size 0 has one empty value; an item of zero bytes only has none") {
    const uint32_t version = GENERATE(1000u, 2000u);
    const ApeRead r = read(tag(version, {item("Title", {}), item("Related", {}, 4), item("Data", {}, 2), item("Comment", Bytes(3))}));
    CHECK_FALSE(r.tag.damaged);
    REQUIRE(r.tag.items.size() == 4);
    CHECK(find(r.tag, "Title")->texts == std::vector<std::string>{""});
    CHECK(find(r.tag, "Related")->texts == std::vector<std::string>{""});
    if (version == 2000) CHECK(find(r.tag, "Data")->kind == ItemKind::Binary);
    CHECK(find(r.tag, "Data")->value_size == 0);
    CHECK(find(r.tag, "Comment")->texts.empty());
}
