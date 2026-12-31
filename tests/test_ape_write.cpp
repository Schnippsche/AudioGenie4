// SPDX-License-Identifier: LGPL-2.1-or-later
// The codec of writing an APE tag (src/tags/ape_write.*): the bytes against the vectors of tools/check/ape_tag_reference.py (the independent
// definition from the APEv2 specification, itself checked against mutagen), and the refusals.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/limits.hpp"
#include "core/utf8.hpp"
#include "io/source.hpp"
#include "session/tag_edits.hpp"
#include "support/write_checks.hpp"
#include "tags/ape.hpp"
#include "tags/ape_write.hpp"
#include "tags/fields.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

// The output of `python -I tools\check\ape_tag_reference.py --vectors`, name and hex.
const std::map<std::string, std::string> kVectors = {
    {"new_title_artist",
     "4150455441474558d00700004700000002000000000000a0000000000000000003000000000000005469746c6500416263070000000000000041727469737400536f6d656f6e654150455441474558d00700004700000002000000000000800000000000000000"},
    {"item_title_abc",
     "03000000000000005469746c6500416263"},
    {"item_list_a_b",
     "030000000000000041727469737400610062"},
    {"item_binary",
     "03000000020000004461746100000102"},
    {"item_locator",
     "090000000400000052656c6174656400687474703a2f2f782f"},
    {"v2_footer_only",
     "03000000000000005469746c65004162634150455441474558d00700003100000001000000000000000000000000000000"},
    {"v1_title",
     "03000000000000005469746c65004162634150455441474558e80300003100000001000000000000000000000000000000"},
    {"item_empty_text", "00000000000000005469746c6500"},
    {"item_empty_binary", "00000000020000004461746100"},
    {"item_empty_locator", "000000000400000052656c6174656400"},
    {"item_empty_then_x", "02000000000000005469746c65000078"},
    {"header_footer_empty_items_title_xyz",
     "4150455441474558d00700003100000001000000000000a0000000000000000003000000000000005469746c650058797a4150455441474558d00700003100000001000000000000800000000000000000"},
    {"track_3_12",
     "0400000000000000547261636b00332f3132"},
    {"track_slash_12",
     "0300000000000000547261636b002f3132"},
};

Bytes hex(const std::string& s) {
    Bytes b;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (size_t i = 0; i + 1 < s.size(); i += 2) b.push_back(static_cast<std::byte>(digit(s[i]) * 16 + digit(s[i + 1])));
    return b;
}

Bytes vec(const char* name) { return hex(kVectors.at(name)); }

// Matches a Failure of one status.
struct StatusIs : Catch::Matchers::MatcherGenericBase {
    explicit StatusIs(ag4_status s) : status(s) {}
    bool match(const Failure& e) const { return e.status() == status; }
    std::string describe() const override { return "has the status " + std::to_string(static_cast<int>(status)); }
    ag4_status status;
};

Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}

void put32(Bytes& b, uint32_t v) { writecheck::put_le32(b, v); }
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

Bytes item(const std::string& key, const std::string& value, uint32_t flags = 0) { return item(key, text(value), flags); }

Bytes block(uint32_t version, uint32_t size, uint32_t count, uint32_t flags) {
    Bytes b = text("APETAGEX");
    put32(b, version);
    put32(b, size);
    put32(b, count);
    put32(b, flags);
    b.resize(b.size() + 8, std::byte{0});
    return b;
}

// A tag at the end: optional header, the items, the footer; the flags as the test wants them.
Bytes tag_of(const std::vector<Bytes>& items, bool header, uint32_t footer_flags = 0, uint32_t header_flags = 0, uint32_t version = 2000) {
    Bytes body;
    for (const Bytes& i : items) append(body, i);
    const uint32_t size = static_cast<uint32_t>(body.size() + 32);
    const uint32_t count = static_cast<uint32_t>(items.size());
    Bytes all;
    if (header) append(all, block(version, size, count, header_flags | 0x80000000u | 0x20000000u));
    append(all, body);
    append(all, block(version, size, count, footer_flags | (header ? 0x80000000u : 0u)));
    return all;
}

// A tag read from memory, its items numbered 1..n, and the bytes it was read from (the source of the codec).
struct Loaded {
    Bytes bytes;
    ApeRead read;
    explicit Loaded(Bytes b, TagPosition position = TagPosition::End, const Limits& limits = Limits::defaults()) : bytes(std::move(b)) {
        Budget budget(limits);
        read = read_ape(bytes, 0, position, TextFallback::Windows1252, limits, budget);
        uint64_t n = 0;
        for (Item& i : read.tag.items) i.id = ++n;
    }
    ApeBuilt build(const std::vector<TagChange>& changes, const Limits& limits = Limits::defaults()) const {
        return build_ape_changes(&read.tag, MemorySource(bytes), changes, limits);
    }
};

ApeBuilt build_new(const std::vector<TagChange>& changes, const Limits& limits = Limits::defaults()) {
    return build_ape_changes(nullptr, MemorySource(std::span<const std::byte>()), changes, limits);
}

FieldEdit set(Field f, const std::string& v) { return FieldEdit{f, v}; }
FieldEdit remove(Field f) { return FieldEdit{f, std::nullopt}; }

ItemChange change(ItemOp op, uint64_t target, const std::string& key = {}, const std::string& txt = {}) {
    ItemChange c;
    c.op = op;
    c.target = target;
    c.key = key;
    c.text = txt;
    return c;
}

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes all;
    for (const Bytes& p : parts) append(all, p);
    return all;
}

bool mentions(const std::vector<std::string>& v, const std::string& what) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(what) != std::string::npos; });
}

}  // namespace

TEST_CASE("ape write: a new tag is sorted ascending by size, with header and footer", "[ape-write]") {
    std::vector<TagChange> changes = {FieldEdit{Field::Artist, std::string("Someone")}, FieldEdit{Field::Title, std::string("Abc")}};
    const ApeBuilt b = build_ape_changes(nullptr, MemorySource{std::span<const std::byte>()}, changes, Limits());
    CHECK(finish_ape_tag(b) == hex(kVectors.at("new_title_artist")));
    CHECK(b.warnings.empty());
    CHECK(b.header);
    CHECK(b.version == 2000);
    CHECK(b.count == 2);
    CHECK_FALSE(b.unchanged);
}

TEST_CASE("ape write: an existing tag with a footer only keeps having no header", "[ape-write]") {
    const Loaded l(writecheck::ape_tag("Title", "Xyz"));
    const ApeBuilt b = l.build({set(Field::Title, "Abc")});
    CHECK(b.items == vec("item_title_abc"));
    CHECK_FALSE(b.header);
    CHECK_FALSE(b.unchanged);
    CHECK(finish_ape_tag(b) == vec("v2_footer_only"));
}

TEST_CASE("ape write: the same value is unchanged and the tag is copied", "[ape-write]") {
    const Loaded l(vec("header_footer_empty_items_title_xyz"));
    const ApeBuilt b = l.build({set(Field::Title, "Xyz")});
    CHECK(b.unchanged);
    CHECK(b.header);
    CHECK(b.warnings.empty());
    CHECK(b.infos.empty());
    CHECK(finish_ape_tag(b) == l.bytes);
    CHECK(l.build({}).unchanged);
}

TEST_CASE("ape write: Track and TrackTotal combine in one item", "[ape-write]") {
    ApeBuilt b = build_new({set(Field::Track, "3"), set(Field::TrackTotal, "12")});
    CHECK(b.items == vec("track_3_12"));
    CHECK(b.count == 1);
    b = build_new({set(Field::Track, "3"), set(Field::TrackTotal, "12"), remove(Field::Track)});
    CHECK(b.items == vec("track_slash_12"));
    b = build_new({set(Field::Track, "3"), set(Field::TrackTotal, "12"), remove(Field::TrackTotal)});
    CHECK(b.items == item("Track", "3"));
    b = build_new({set(Field::Track, "3"), set(Field::TrackTotal, "12"), remove(Field::Track), remove(Field::TrackTotal)});
    CHECK(b.items.empty());
    CHECK(b.count == 0);
    b = build_new({set(Field::Track, "3/12")});
    CHECK(b.items == vec("track_3_12"));
    b = build_new({set(Field::Disc, "1"), set(Field::DiscTotal, "2")});
    CHECK(b.items == item("Disc", "1/2"));
    b = build_new({set(Field::TrackTotal, "12")});
    CHECK(b.items == vec("track_slash_12"));
}

TEST_CASE("ape write: Year and Date are the same item, the later call decides", "[ape-write]") {
    ApeBuilt b = build_new({set(Field::Year, "2001"), set(Field::Date, "2001-05-06")});
    CHECK(b.items == item("Year", "2001-05-06"));
    CHECK(b.count == 1);
    b = build_new({set(Field::Date, "2001-05-06"), set(Field::Year, "2001")});
    CHECK(b.items == item("Year", "2001"));
    b = build_new({set(Field::Year, "2001"), remove(Field::Date)});
    CHECK(b.count == 0);
}

// Step 7a: a batch of the resolver (the general fields).
ResolvedBatch batch(const std::vector<FieldEdit>& edits) {
    ResolvedBatch b;
    for (const FieldEdit& e : edits) {
        if (e.value) b.edits.set(e.field, *e.value);
        else b.edits.remove(e.field);
    }
    return b;
}

TEST_CASE("ape write: a batch of general fields writes what the same calls per tag write", "[ape-write]") {
    const std::vector<std::vector<FieldEdit>> sets = {
        {set(Field::Title, "T"), set(Field::Track, "3"), set(Field::TrackTotal, "12"), remove(Field::Album)},
        {remove(Field::Artist), set(Field::AlbumArtist, "AA"), set(Field::Encoder, "E"), remove(Field::DiscTotal)},
        {set(Field::Title, "Old")},
    };
    const Loaded l(tag_of({item("TITLE", "Old"), item("Artist", "A"), item("Disc", "1/2"), item("Album", "B", 1)}, true));
    for (const auto& edits : sets) {
        const std::vector<TagChange> calls(edits.begin(), edits.end());
        CHECK(l.build({batch(edits)}).items == l.build(calls).items);
        CHECK(l.build({batch(edits)}).unchanged == l.build(calls).unchanged);
        CHECK(build_new({batch(edits)}).items == build_new(calls).items);
    }
}

TEST_CASE("ape write: in a batch Date decides over Year, in both orders and when it is removed (Q4)", "[ape-write]") {
    CHECK(build_new({batch({set(Field::Date, "2001-05-06"), set(Field::Year, "1987")})}).items == item("Year", "2001-05-06"));
    CHECK(build_new({batch({set(Field::Year, "1987"), set(Field::Date, "2001-05-06")})}).items == item("Year", "2001-05-06"));
    CHECK(build_new({batch({remove(Field::Date), set(Field::Year, "1987")})}).count == 0);
    CHECK(build_new({batch({set(Field::Year, "1987")})}).items == item("Year", "1987"));
}

TEST_CASE("ape write: a batch: removing the rating removes the item the reader shows as the rating (Q5), the refusals of a value are those of the calls per tag (B5, A3, B6)", "[ape-write]") {
    const Loaded l(tag_of({item("Title", "Old"), item("Rating", "5")}, true));
    CHECK(l.build({batch({remove(Field::Rating)})}).items == item("Title", "Old"));
    CHECK(Loaded(tag_of({item("Title", "Old")}, true)).build({batch({remove(Field::Rating)})}).unchanged);
    CHECK(l.build({batch({set(Field::Rating, "4.5")})}).items == cat({item("Title", "Old"), item("Rating", "4.5")}));   // the text as given (O1, 2026-12-27)
    CHECK_THROWS_MATCHES(l.build({batch({set(Field::Title, "")})}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    const Loaded v1(tag_of({item("Title", "Old")}, false, 0, 0, 1000));
    CHECK_THROWS_MATCHES(v1.build({batch({set(Field::Title, "\xC3\xA4")})}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    CHECK(v1.build({batch({set(Field::Title, "ascii")})}).items == item("Title", "ascii"));
}

TEST_CASE("ape write: a changed field keeps the key as it stands", "[ape-write]") {
    const Loaded l(tag_of({item("ARTIST", "old")}, false));
    const ApeBuilt b = l.build({set(Field::Artist, "new")});
    CHECK(b.items == item("ARTIST", "new"));
    CHECK(b.warnings.empty());
}

TEST_CASE("ape write: a field is found by the first key that has a value", "[ape-write]") {
    // Album Artist is empty, AlbumArtist has the value: the value of AlbumArtist changes
    const Loaded l(tag_of({item("Album Artist", Bytes{}), item("AlbumArtist", "x")}, false));
    const ApeBuilt b = l.build({set(Field::AlbumArtist, "y")});
    CHECK(b.items == cat({item("Album Artist", Bytes{}), item("AlbumArtist", "y")}));
}

TEST_CASE("ape write: two items whose keys differ only in case: the first changes, a warning names the other", "[ape-write]") {
    const Loaded l(tag_of({item("Title", "a"), item("TITLE", "b")}, false));
    const ApeBuilt b = l.build({change(ItemOp::SetText, 0, "title", "t")});
    Bytes expected = item("Title", "t");
    append(expected, item("TITLE", "b"));
    CHECK(b.items == expected);
    REQUIRE(b.warnings.size() == 1);
    CHECK(mentions(b.warnings, "TITLE"));
}

TEST_CASE("ape write: a new key that differs only in case from an old one changes the old one", "[ape-write]") {
    const Loaded l(tag_of({item("Title", "a")}, false));
    const ApeBuilt b = l.build({change(ItemOp::SetText, 0, "TITLE", "t")});
    CHECK(b.items == item("Title", "t"));
}

TEST_CASE("ape write: AppendText adds a value behind a NUL", "[ape-write]") {
    const Loaded l(tag_of({item("Artist", "a")}, false));
    const ApeBuilt b = l.build({change(ItemOp::AppendText, 1, {}, "b")});
    CHECK(b.items == vec("item_list_a_b"));
}

TEST_CASE("ape write: SetBytes makes a binary item", "[ape-write]") {
    ItemChange c = change(ItemOp::SetBytes, 0, "Data");
    c.bytes = {std::byte{0}, std::byte{1}, std::byte{2}};
    const ApeBuilt b = build_new({c});
    CHECK(b.items == vec("item_binary"));
    CHECK(finish_ape_tag(b).size() == 64 + b.items.size());
}

TEST_CASE("ape write: a locator stays a locator when its text is replaced", "[ape-write]") {
    const Loaded l(tag_of({vec("item_locator")}, false));
    const ApeBuilt b = l.build({change(ItemOp::ReplaceText, 1, {}, "http://y/")});
    CHECK(b.items == item("Related", "http://y/", 4));
}

TEST_CASE("ape write: removing an item and a new item in an existing tag", "[ape-write]") {
    const Loaded l(tag_of({item("Title", "a"), item("Artist", "b")}, false));
    ApeBuilt b = l.build({change(ItemOp::Remove, 1)});
    CHECK(b.items == item("Artist", "b"));
    CHECK(b.count == 1);
    b = l.build({set(Field::Album, "c")});
    Bytes expected = item("Title", "a");
    append(expected, item("Artist", "b"));
    append(expected, item("Album", "c"));
    CHECK(b.items == expected);   // behind the existing ones, not sorted
    CHECK(b.count == 3);
    CHECK_THROWS_MATCHES(l.build({change(ItemOp::Remove, 99)}), Failure, StatusIs(AG4_INTERNAL));
}

TEST_CASE("ape write: removing a field removes every item of its keys", "[ape-write]") {
    const Loaded l(tag_of({item("Artist", "a"), item("ARTIST", "b"), item("Title", "c")}, false));
    const ApeBuilt b = l.build({remove(Field::Artist)});
    CHECK(b.items == item("Title", "c"));
    // a binary item of the key stays
    const Loaded m(tag_of({item("Artist", Bytes{std::byte{1}}, 2), item("Artist", "x")}, false));
    CHECK(m.build({remove(Field::Artist)}).items == item("Artist", Bytes{std::byte{1}}, 2));
}

TEST_CASE("ape write: the flags of a changed item are its type bits only", "[ape-write]") {
    {
        const Loaded l(tag_of({item("Title", "a", 1)}, false));
        const ApeBuilt b = l.build({set(Field::Title, "b")});
        CHECK(b.items == item("Title", "b", 0));
        REQUIRE(b.infos.size() == 1);
        CHECK(b.infos[0] == "the item Title of the APE tag was read only: the flag was cleared");
        CHECK(b.warnings.empty());
    }
    {
        const Loaded l(tag_of({item("Title", "a", 0x100)}, false));
        const ApeBuilt b = l.build({set(Field::Title, "b")});
        CHECK(b.items == item("Title", "b", 0));
        REQUIRE(b.warnings.size() == 1);
        CHECK(b.warnings[0] == "the item Title of the APE tag had undefined flag bits: they were cleared");
        CHECK(b.infos.empty());
    }
    {   // a locator keeps its type bits, loses the read-only bit; a change twice reports once
        const Loaded l(tag_of({item("Related", "http://x/", 5)}, false));
        const ApeBuilt b = l.build({change(ItemOp::ReplaceText, 1, {}, "a"), change(ItemOp::AppendText, 1, {}, "b")});
        CHECK(b.items == item("Related", Bytes{std::byte{'a'}, std::byte{0}, std::byte{'b'}}, 4));
        CHECK(b.infos.size() == 1);
    }
    {   // an item that is not changed keeps its flags
        const Loaded l(tag_of({item("Title", "a", 1), item("Artist", "b")}, false));
        const ApeBuilt b = l.build({set(Field::Artist, "c")});
        Bytes expected = item("Title", "a", 1);
        append(expected, item("Artist", "c"));
        CHECK(b.items == expected);
        CHECK(b.infos.empty());
    }
}

TEST_CASE("ape write: a v1 tag keeps its version and takes ASCII only", "[ape-write]") {
    const Loaded l(vec("v1_title"));
    REQUIRE(l.read.tag.type == TagType::Ape1);
    const ApeBuilt b = l.build({set(Field::Title, "Abc")});
    CHECK(b.version == 1000);
    CHECK_FALSE(b.header);
    CHECK(b.unchanged);
    CHECK(finish_ape_tag(b) == vec("v1_title"));
    const ApeBuilt c = l.build({set(Field::Title, "Abd")});
    CHECK_FALSE(c.unchanged);
    CHECK(finish_ape_tag(c).size() == vec("v1_title").size());
    CHECK_THROWS_MATCHES(l.build({set(Field::Title, "\xC3\x84")}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    CHECK_THROWS_MATCHES(l.build({change(ItemOp::SetText, 0, "Album", "\xC3\x84")}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    ItemChange bytes = change(ItemOp::SetBytes, 0, "Data");
    bytes.bytes = {std::byte{1}};
    CHECK_THROWS_MATCHES(l.build({bytes}), Failure, StatusIs(AG4_UNSUPPORTED));
}

TEST_CASE("ape write: refusals of a value", "[ape-write]") {
    CHECK(build_new({set(Field::Rating, "five of 10")}).items == item("Rating", "five of 10"));
    CHECK(build_new({remove(Field::Rating)}).items.empty());
    CHECK_THROWS_MATCHES(build_new({set(Field::Title, std::string("a\0b", 3))}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    CHECK_THROWS_MATCHES(build_new({set(Field::TrackTotal, "3/4")}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    CHECK_THROWS_MATCHES(build_new({set(Field::Track, "1/2/3")}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    CHECK_THROWS_MATCHES(build_new({change(ItemOp::SetText, 0, "Title", std::string("a\0b", 3))}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    CHECK_THROWS_MATCHES(build_new({change(ItemOp::SetText, 0, "ID3", "x")}), Failure, StatusIs(AG4_INVALID_ARGUMENT));
    CHECK_THROWS_MATCHES(build_new({change(ItemOp::SetText, 0, "A", "x")}), Failure, StatusIs(AG4_INVALID_ARGUMENT));
}

TEST_CASE("ape write: refusals of an item that cannot take the call", "[ape-write]") {
    const Loaded binary(tag_of({item("Title", Bytes{std::byte{1}}, 2), item("TAG", "x")}, false));
    CHECK_THROWS_MATCHES(binary.build({set(Field::Title, "x")}), Failure, StatusIs(AG4_UNSUPPORTED));
    CHECK_THROWS_MATCHES(binary.build({change(ItemOp::SetText, 1, "Title", "x")}), Failure, StatusIs(AG4_UNSUPPORTED));
    CHECK_THROWS_MATCHES(binary.build({change(ItemOp::AppendText, 1, {}, "x")}), Failure, StatusIs(AG4_UNSUPPORTED));
    CHECK_THROWS_MATCHES(binary.build({change(ItemOp::ReplaceText, 1, {}, "x")}), Failure, StatusIs(AG4_UNSUPPORTED));
    CHECK_THROWS_MATCHES(binary.build({change(ItemOp::ReplaceText, 2, {}, "x")}), Failure, StatusIs(AG4_UNSUPPORTED));   // the key TAG: opaque
    ItemChange bytes = change(ItemOp::SetBytes, 2, "Title");
    bytes.bytes = {std::byte{1}};
    CHECK_THROWS_MATCHES(binary.build({bytes}), Failure, StatusIs(AG4_UNSUPPORTED));
    CHECK(binary.build({change(ItemOp::Remove, 2)}).count == 1);   // such an item can be removed
    // a binary item takes bytes, a text item does not
    ItemChange more = change(ItemOp::SetBytes, 1, "Title");
    more.bytes = {std::byte{7}};
    CHECK(binary.build({more}).items == cat({item("Title", Bytes{std::byte{7}}, 2), item("TAG", "x")}));
    const Loaded text_item(tag_of({item("Title", "x")}, false));
    ItemChange on_text = change(ItemOp::SetBytes, 0, "Title");
    on_text.bytes = {std::byte{7}};
    CHECK_THROWS_MATCHES(text_item.build({on_text}), Failure, StatusIs(AG4_UNSUPPORTED));
}

TEST_CASE("ape write: refusals of the tag", "[ape-write]") {
    Loaded damaged(tag_of({item("Title", "a")}, false));
    damaged.read.tag.damaged = true;
    CHECK_THROWS_MATCHES(damaged.build({set(Field::Title, "x")}), Failure, StatusIs(AG4_UNSUPPORTED));
    CHECK_THROWS_MATCHES(ape_check_tag(damaged.read.tag), Failure, StatusIs(AG4_UNSUPPORTED));
    const Loaded at_start(tag_of({item("Title", "a")}, true), TagPosition::Start);
    CHECK(at_start.build({set(Field::Title, "x")}).items == item("Title", "x"));   // A4 of the audit: changed as one at the end
    const Loaded ok(tag_of({item("Title", "a")}, false));
    CHECK_NOTHROW(ape_check_tag(ok.read.tag));
}

TEST_CASE("ape write: the limits of the tag", "[ape-write]") {
    const Loaded two(tag_of({item("Title", "a"), item("Artist", "b")}, false));
    Limits limits;
    limits.max_items_per_tag = 1;
    CHECK_THROWS_MATCHES(two.build({set(Field::Title, "x")}, limits), Failure, StatusIs(AG4_LIMIT_EXCEEDED));
    CHECK_THROWS_MATCHES(build_new({set(Field::Title, "x"), set(Field::Artist, "y")}, limits), Failure, StatusIs(AG4_LIMIT_EXCEEDED));
    limits = Limits();
    limits.max_tag_size = 64 + 17;   // header, footer and one item of 17 bytes
    CHECK_NOTHROW(build_new({set(Field::Title, "Abc")}, limits));
    CHECK_THROWS_MATCHES(build_new({set(Field::Title, "Abcd")}, limits), Failure, StatusIs(AG4_LIMIT_EXCEEDED));
}

TEST_CASE("ape write: the key rules", "[ape-write]") {
    CHECK_FALSE(ape_valid_key("A"));
    CHECK_FALSE(ape_valid_key(std::string(256, 'x')));
    CHECK_FALSE(ape_valid_key("Tit\x7F" "le"));
    CHECK_FALSE(ape_valid_key("Tit\x1F" "le"));
    CHECK_FALSE(ape_valid_key("Tit\xC3\x84"));
    for (const char* k : {"ID3", "TAG", "OggS", "MP+"}) CHECK_FALSE(ape_valid_key(k));
    CHECK(ape_valid_key("Album Artist"));
    CHECK(ape_valid_key("Cover Art (Front)"));
    CHECK(ape_valid_key("AB"));
    CHECK(ape_valid_key(std::string(255, 'x')));
}

TEST_CASE("ape write: the key a new item gets", "[ape-write]") {
    CHECK(ape_write_key(Field::Title) == "Title");
    CHECK(ape_write_key(Field::Date) == "Year");
    CHECK(ape_write_key(Field::TrackTotal) == "Track");
    CHECK(ape_write_key(Field::DiscTotal) == "Disc");
    CHECK(ape_write_key(Field::AlbumArtist) == "Album Artist");
    CHECK(ape_write_key(Field::Encoder) == "Tool Name");
    CHECK(ape_write_key(Field::Bpm) == "BPM");
    CHECK(ape_write_key(Field::ReplayGainAlbum) == "REPLAYGAIN_ALBUM_GAIN");
    CHECK(ape_write_key(Field::Rating) == "Rating");
    CHECK(ape_write_key(Field::None).empty());
    CHECK(ape_field_keys(Field::Rating).size() == 1);
    CHECK(ape_field_keys(Field::None).empty());
}

TEST_CASE("ape write: the read-only bit of the tag is cleared with an info", "[ape-write]") {
    const Loaded l(tag_of({item("Title", "Xyz")}, true, 0x00000001, 0x00000001));
    // 0x80000001 in the footer, 0xA0000001 in the header
    REQUIRE(l.read.tag.type == TagType::Ape2);
    const ApeBuilt b = l.build({set(Field::Title, "Abc")});
    Bytes expected = tag_of({item("Title", "Abc")}, true);
    CHECK(finish_ape_tag(b) == expected);
    REQUIRE(b.infos.size() == 1);
    CHECK(b.infos[0] == "the APE tag was read only: the flag was cleared");
    CHECK(b.warnings.empty());
    // an unchanged item list copies the tag with its bit
    const ApeBuilt same = l.build({set(Field::Title, "Xyz")});
    CHECK(same.unchanged);
    CHECK(same.infos.empty());
}

TEST_CASE("ape write: undefined flag bits of the tag are cleared with a warning", "[ape-write]") {
    const Loaded l(tag_of({item("Title", "Xyz")}, true, 0x00000008, 0x00000010));
    const ApeBuilt b = l.build({set(Field::Title, "Abc")});
    CHECK(finish_ape_tag(b) == tag_of({item("Title", "Abc")}, true));
    REQUIRE(b.warnings.size() == 1);
    CHECK(b.warnings[0] == "the APE tag had undefined flag bits: they were cleared");
}

TEST_CASE("ape write: Track and Disc keep the other part of the old value", "[ape-write]") {
    const Loaded l(tag_of({item("Track", "3/12"), item("Disc", "1/2")}, false));
    CHECK(l.build({set(Field::Track, "4")}).items == cat({item("Track", "4/12"), item("Disc", "1/2")}));
    CHECK(l.build({set(Field::TrackTotal, "20")}).items == cat({item("Track", "3/20"), item("Disc", "1/2")}));
    CHECK(l.build({remove(Field::TrackTotal)}).items == cat({item("Track", "3"), item("Disc", "1/2")}));
    CHECK(l.build({remove(Field::Track), remove(Field::Disc), remove(Field::DiscTotal)}).items == item("Track", "/12"));
}

TEST_CASE("ape write: a tag without items is a header and a footer", "[ape-write]") {
    const ApeBuilt b;
    CHECK(finish_ape_tag(b) == cat({block(2000, 32, 0, 0xA0000000u), block(2000, 32, 0, 0x80000000u)}));
}

TEST_CASE("ape write: changes that cancel out leave the tag unchanged", "[ape-write]") {
    // the footer has the read-only bit: a rewrite would clear it with an info, a copy keeps it
    const Loaded l(tag_of({item("Title", "a")}, false, 0x00000001));
    ApeBuilt b = l.build({set(Field::Title, "b"), set(Field::Title, "a")});
    CHECK(b.unchanged);
    CHECK(b.infos.empty());
    CHECK(b.warnings.empty());
    b = l.build({change(ItemOp::SetText, 77, "Artist", "x"), change(ItemOp::Remove, 77)});
    CHECK(b.unchanged);
    CHECK(b.infos.empty());
    b = l.build({set(Field::Album, "x"), remove(Field::Album)});
    CHECK(b.unchanged);
    CHECK(finish_ape_tag(b).size() == l.bytes.size());
    b = l.build({set(Field::Title, "b")});
    CHECK_FALSE(b.unchanged);
    CHECK(b.infos.size() == 1);
}

TEST_CASE("ape write: an opaque item of a field key is no item of the field, as for the reader", "[ape-write]") {
    Limits small;
    small.max_items_per_tag = 2;
    const Bytes many = text(std::string("a\0b\0c", 5));
    const Loaded l(tag_of({item("Artist", many), item("Track", many)}, false), TagPosition::End, small);
    REQUIRE(l.read.tag.items.at(0).kind == ItemKind::Opaque);
    // setting the field makes a new item; the opaque one is untouched
    ApeBuilt b = l.build({set(Field::Artist, "x")});
    CHECK(b.items == cat({item("Artist", many), item("Track", many), item("Artist", "x")}));
    // removing the field or a part of it leaves the opaque item as it is: the reader reads nothing from it
    b = l.build({remove(Field::Artist)});
    CHECK(b.unchanged);
    b = l.build({remove(Field::Track), remove(Field::TrackTotal)});
    CHECK(b.unchanged);
    // the item itself can be removed
    CHECK(l.build({change(ItemOp::Remove, 1)}).items == item("Track", many));
}

// ---- the findings of the final review of the branch (2026-11-06)

TEST_CASE("ape write: a set by key on an item a field made adopts the ID of the set, so later changes by that ID reach it (I1)", "[ape-write]") {
    // a field makes the item Title without an ID; the set by key changes it and gives it the ID 50; the further value goes to the same item
    ApeBuilt b = build_new({set(Field::Title, "x"), change(ItemOp::SetText, 50, "Title", "y"), change(ItemOp::AppendText, 50, {}, "z")});
    CHECK(b.items == item("Title", text(std::string("y\0z", 3))));
    CHECK(b.count == 1);
    b = build_new({set(Field::Title, "x"), change(ItemOp::SetText, 50, "TITLE", "y"), change(ItemOp::ReplaceText, 50, {}, "w")});
    CHECK(b.items == item("Title", "w"));
    b = build_new({set(Field::Title, "x"), change(ItemOp::SetText, 50, "Title", "y"), change(ItemOp::Remove, 50)});
    CHECK(b.count == 0);
    // the same in an existing tag: the field makes Album, the set by key names it, the further value reaches it
    const Loaded l(tag_of({item("Title", "a")}, false));
    b = l.build({set(Field::Album, "x"), change(ItemOp::SetText, 60, "Album", "y"), change(ItemOp::AppendText, 60, {}, "z")});
    CHECK(b.items == cat({item("Title", "a"), item("Album", text(std::string("y\0z", 3)))}));
}

TEST_CASE("ape write: an item a field removal of the same set erased: a removal is nothing, a text change is refused (I1)", "[ape-write]") {
    const Loaded l(tag_of({item("Artist", "a"), item("Title", "t")}, false));
    ApeBuilt b = l.build({remove(Field::Artist), change(ItemOp::Remove, 1)});
    CHECK(b.items == item("Title", "t"));
    CHECK_THROWS_MATCHES(l.build({remove(Field::Artist), change(ItemOp::AppendText, 1, {}, "x")}), Failure, StatusIs(AG4_UNSUPPORTED));
    CHECK_THROWS_MATCHES(l.build({remove(Field::Artist), change(ItemOp::ReplaceText, 1, {}, "x")}), Failure, StatusIs(AG4_UNSUPPORTED));
    // a set by key behind the removal makes the item again under that ID: then the text change reaches it
    b = l.build({remove(Field::Artist), change(ItemOp::SetText, 1, "Artist", "n"), change(ItemOp::AppendText, 1, {}, "m")});
    CHECK(b.items == cat({item("Title", "t"), item("Artist", text(std::string("n\0m", 3)))}));
    // Track: a removal that leaves nothing of the item erases it too
    const Loaded track(tag_of({item("Track", "3")}, false));
    CHECK_THROWS_MATCHES(track.build({remove(Field::Track), change(ItemOp::ReplaceText, 1, {}, "4")}), Failure, StatusIs(AG4_UNSUPPORTED));
    CHECK(track.build({remove(Field::Track), change(ItemOp::Remove, 1)}).count == 0);
    // an ID that names no item at all is still a bug of the caller of the codec
    CHECK_THROWS_MATCHES(l.build({remove(Field::Artist), change(ItemOp::AppendText, 99, {}, "x")}), Failure, StatusIs(AG4_INTERNAL));
}

TEST_CASE("ape write: a changed item with more values than MaxItemsPerTag is LimitExceeded: the reader would keep it opaque (I2, P6)", "[ape-write]") {
    Limits two;
    two.max_items_per_tag = 2;
    const Loaded l(tag_of({item("Artist", "a")}, false));
    CHECK(l.build({change(ItemOp::AppendText, 1, {}, "b")}, two).items == item("Artist", text(std::string("a\0b", 3))));
    CHECK_THROWS_MATCHES(l.build({change(ItemOp::AppendText, 1, {}, "b"), change(ItemOp::AppendText, 1, {}, "c")}, two), Failure,
                         StatusIs(AG4_LIMIT_EXCEEDED));
    CHECK_THROWS_MATCHES(build_new({change(ItemOp::SetText, 5, "Note", "a"), change(ItemOp::AppendText, 5, {}, "b"), change(ItemOp::AppendText, 5, {}, "c")}, two),
                         Failure, StatusIs(AG4_LIMIT_EXCEEDED));
    // a locator counts as well
    const Loaded locator(tag_of({item("Related", "http://a/", 4)}, false));
    CHECK_THROWS_MATCHES(locator.build({change(ItemOp::AppendText, 1, {}, "http://b/"), change(ItemOp::AppendText, 1, {}, "http://c/")}, two), Failure,
                         StatusIs(AG4_LIMIT_EXCEEDED));
    // an item that is not changed is written as it was: it is not counted again
    const Loaded many(tag_of({item("Artist", text(std::string("a\0b\0c", 5)))}, false));
    CHECK(many.build({set(Field::Title, "t")}, two).items == cat({item("Artist", text(std::string("a\0b\0c", 5))), item("Title", "t")}));
}

TEST_CASE("ape write: a key byte above 0x7E is escaped in the messages, which stay UTF-8 (M1)", "[ape-write]") {
    const Loaded l(tag_of({item("Titl\xE4", "a", 1), item("Bin\xE4", Bytes{std::byte{1}}, 2)}, false));
    const ApeBuilt b = l.build({change(ItemOp::ReplaceText, 1, {}, "b")});
    REQUIRE(b.infos.size() == 1);
    CHECK(b.infos[0] == "the item Titl\\xE4 of the APE tag was read only: the flag was cleared");
    CHECK_NOTHROW(utf8_to_utf16(b.infos[0]));
    try {
        (void)l.build({change(ItemOp::ReplaceText, 2, {}, "x")});
        FAIL("a text change of a binary item is refused");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_UNSUPPORTED);
        CHECK(std::string(f.what()) == "the item Bin\\xE4 of the APE tag is a binary item: a text call cannot change it");
        CHECK_NOTHROW(utf8_to_utf16(f.what()));
    }
    try {
        (void)build_new({change(ItemOp::SetText, 0, "K\xFF", "x")});
        FAIL("a key with a byte above 0x7E is refused");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INVALID_ARGUMENT);
        CHECK(std::string(f.what()) == "\"K\\xFF\" is not a valid key of an APE item");
    }
}

// ---- pictures (step 5): the cover item
// The vectors are the cover entries of `py -3.11 -I tools\check\ape_tag_reference.py --vectors`: the items and tags of tools/check/ape_tag_reference.py, written from
// the APEv2 text and the saved wiki page "APE key" and checked against mutagen (the key, the binary kind, the bytes behind the zero byte).

namespace {

const std::map<std::string, std::string> kCoverVectors = {
    {"cover_new_tag_sorted",
     "4150455441474558d00700007b00000003000000000000a0000000000000000003000000000000005469746c6500416263070000000000000041727469737400536f6d656f6e651a00000002000000436f76657220417274202846726f6e74290066726f6e742e706e670089504e470d0a1a0a00000000000000004150455441474558d00700007b00000003000000000000800000000000000000"},
    {"cover_existing_behind",
     "4150455441474558d00700007b00000003000000000000a00000000000000000070000000000000041727469737400536f6d656f6e6503000000000000005469746c65004162631a00000002000000436f76657220417274202846726f6e74290066726f6e742e706e670089504e470d0a1a0a00000000000000004150455441474558d00700007b00000003000000000000800000000000000000"},
    {"cover_default_png",
     "1a00000002000000436f76657220417274202846726f6e742900636f7665722e706e670089504e470d0a1a0a0000000000000000"},
    {"cover_default_jpeg",
     "1700000002000000436f76657220417274202846726f6e742900636f7665722e6a706700ffd8ffe000104a46494600ffd9"},
    {"cover_default_webp",
     "1700000002000000436f7665722041727420284261636b2900636f7665722e7765627000524946460000000057454250"},
    {"cover_default_heic",
     "1700000002000000436f7665722041727420284f746865722900636f7665722e6865696300000000000000000000000000"},
    {"cover_default_heif",
     "1700000002000000436f7665722041727420284f746865722900636f7665722e6865696600000000000000000000000000"},
    {"cover_default_tiff",
     "0e00000002000000436f7665722041727420284f746865722900636f7665722e7469660049492a00"},
    {"cover_description_utf8",
     "1f00000002000000436f76657220417274202841727469737429006bc3bc6e73746c657220e282ac2e6a706700ffd8ffe000104a46494600ffd9"},
    {"cover_type1_icon",
     "1900000002000000436f76657220417274202849636f6e290069636f6e2e706e670089504e470d0a1a0a0000000000000000"},
    {"cover_type2_other_icon",
     "0f00000002000000436f7665722041727420284f746865722049636f6e290069636f6e2e67696600474946383961"},
    {"cover_type20",
     "1900000002000000436f7665722041727420285075626c6973686572204c6f676f7479706529006c6f676f2e706e670089504e470d0a1a0a0000000000000000"},
};

Bytes cover(const char* name) { return hex(kCoverVectors.at(name)); }

constexpr const char* kPngData = "89504e470d0a1a0a0000000000000000";   // COVER_PNG of the reference: the signature and 8 zero bytes
constexpr const char* kJpegData = "ffd8ffe000104a46494600ffd9";

ItemChange add_cover(uint64_t target, PictureType type, const std::string& description, ImageFormat format, const std::string& mime, const Bytes& data, bool withdrawn = false) {
    ItemChange c;
    c.op = ItemOp::AddPicture;
    c.target = target;
    c.key = ape_cover_key(type);
    c.description = description;
    c.picture.type = type;
    c.picture.format = format;
    c.picture.mime = mime;
    c.bytes = data;
    c.withdrawn = withdrawn;
    return c;
}

struct CoverCase {
    const char* vector;
    PictureType type;
    const char* description;
    ImageFormat format;
    const char* mime;
    const char* data;   // hex
};

const CoverCase kCoverCases[] = {
    {"cover_default_png", PictureType::FrontCover, "", ImageFormat::Png, "image/png", kPngData},
    {"cover_default_jpeg", PictureType::FrontCover, "", ImageFormat::Jpeg, "image/jpeg", kJpegData},
    {"cover_default_webp", PictureType::BackCover, "", ImageFormat::WebP, "image/webp", "524946460000000057454250"},
    {"cover_default_heic", PictureType::Other, "", ImageFormat::Heif, "image/heic", "000000000000000000000000"},
    {"cover_default_heif", PictureType::Other, "", ImageFormat::Heif, "image/heif", "000000000000000000000000"},
    {"cover_default_tiff", PictureType::Other, "", ImageFormat::Tiff, "image/tiff", "49492a00"},
    {"cover_description_utf8", PictureType::Artist, "k\xC3\xBCnstler \xE2\x82\xAC.jpg", ImageFormat::Jpeg, "image/jpeg", kJpegData},
    {"cover_type1_icon", PictureType::FileIcon32, "icon.png", ImageFormat::Png, "image/png", kPngData},
    {"cover_type2_other_icon", PictureType::OtherFileIcon, "icon.gif", ImageFormat::Gif, "image/gif", "474946383961"},
    {"cover_type20", PictureType::PublisherLogo, "logo.png", ImageFormat::Png, "image/png", kPngData},
};

}  // namespace

TEST_CASE("ape write: a cover item is the vector of the reference (key, binary flags, file name, zero byte, image), the default name is cover.<ext>", "[ape-write][picture]") {
    for (const CoverCase& c : kCoverCases) {
        INFO(c.vector);
        const ApeBuilt b = build_new({add_cover(7, c.type, c.description, c.format, c.mime, hex(c.data))});
        CHECK(b.items == cover(c.vector));
        CHECK(b.count == 1);
        CHECK(b.version == 2000);
        CHECK(b.header);
        CHECK_FALSE(b.unchanged);
        CHECK(b.warnings.empty());
    }
}

TEST_CASE("ape write: the cover key of every picture type is the name of the wiki page and the reader reads it back as that type", "[ape-write][picture]") {
    const char* names[21] = {"Other", "Icon", "Other Icon", "Front", "Back", "Leaflet", "Media", "Lead Artist", "Artist", "Conductor", "Band", "Composer", "Lyricist",
                             "Recording Location", "During Recording", "During Performance", "Video Capture", "Fish", "Illustration", "Band Logotype", "Publisher Logotype"};
    for (unsigned t = 0; t < 21; ++t) {
        INFO("type " << t);
        const PictureType type = static_cast<PictureType>(t);
        CHECK(ape_cover_key(type) == std::string("Cover Art (") + names[t] + ")");
        const ApeBuilt b = build_new({add_cover(7, type, "p.png", ImageFormat::Png, "image/png", hex(kPngData))});
        const Loaded l(finish_ape_tag(b));   // read by the reader of the library: a second check, the vectors are the first
        REQUIRE(l.read.pictures.size() == 1);
        CHECK(l.read.pictures[0].type == type);
        CHECK(l.read.pictures[0].description == "p.png");
        CHECK(l.read.pictures[0].size == 16);
        CHECK(l.read.tag.items[0].kind == ItemKind::Picture);
    }
    CHECK(ape_cover_key(static_cast<PictureType>(21)).empty());
    CHECK(ape_cover_key(static_cast<PictureType>(255)).empty());
}

TEST_CASE("ape write: a new tag with a cover is sorted by size, an existing tag gets the cover behind its items", "[ape-write][picture]") {
    const Bytes png = hex(kPngData);
    // Title, cover, Artist in call order: the new tag sorts ascending by size (N14)
    const ApeBuilt sorted = build_new({set(Field::Title, "Abc"), add_cover(7, PictureType::FrontCover, "front.png", ImageFormat::Png, "image/png", png), set(Field::Artist, "Someone")});
    CHECK(finish_ape_tag(sorted) == cover("cover_new_tag_sorted"));
    CHECK(sorted.count == 3);
    // an existing tag keeps the order of its items, the cover is behind them (A6) and the header stays
    const Loaded l(tag_of({item("Artist", "Someone"), item("Title", "Abc")}, true));
    const ApeBuilt behind = l.build({add_cover(7, PictureType::FrontCover, "front.png", ImageFormat::Png, "image/png", png)});
    CHECK(finish_ape_tag(behind) == cover("cover_existing_behind"));
    CHECK(behind.header);
    CHECK_FALSE(behind.unchanged);
    // behind the items of an earlier change too
    const ApeBuilt both = l.build({add_cover(7, PictureType::FrontCover, "front.png", ImageFormat::Png, "image/png", png), set(Field::Album, "Alb")});
    CHECK(both.items == cat({item("Artist", "Someone"), item("Title", "Abc"), item("Cover Art (Front)", cat({text("front.png"), Bytes{std::byte{0}}, png}), 2), item("Album", "Alb")}));
}

TEST_CASE("ape write: a cover in an APE v1 tag is refused; a tag at the start of the file takes it as one at the end does", "[ape-write][picture]") {
    const ItemChange add = add_cover(7, PictureType::FrontCover, "f.png", ImageFormat::Png, "image/png", hex(kPngData));
    const Loaded v1(tag_of({item("Title", "Abc")}, false, 0, 0, 1000));
    CHECK_THROWS_MATCHES(v1.build({add}), Failure, StatusIs(AG4_UNSUPPORTED));
    const Loaded start(tag_of({item("Title", "Abc")}, true), TagPosition::Start);
    const ApeBuilt built = start.build({add});
    CHECK(built.header);
    CHECK(built.items == cat({item("Title", "Abc"), item("Cover Art (Front)", cat({text("f.png"), Bytes{std::byte{0}}, hex(kPngData)}), 2)}));
    CHECK(start.build({add_cover(7, PictureType::FrontCover, "f.png", ImageFormat::Png, "image/png", hex(kPngData), true)}).unchanged);
}

TEST_CASE("ape write: a cover whose key a live item holds is an internal error (the call refuses it), a replacement is not", "[ape-write][picture]") {
    const Bytes png = hex(kPngData);
    const Loaded same(tag_of({item("Cover Art (Front)", cat({text("a.png"), Bytes{std::byte{0}}, png}), 2)}, true));
    CHECK_THROWS_MATCHES(same.build({add_cover(7, PictureType::FrontCover, "b.png", ImageFormat::Png, "image/png", png)}), Failure, StatusIs(AG4_INTERNAL));
    const Loaded folded(tag_of({item("COVER ART (front)", "text")}, true));   // a text item of the key, in another case
    CHECK_THROWS_MATCHES(folded.build({add_cover(7, PictureType::FrontCover, "b.png", ImageFormat::Png, "image/png", png)}), Failure, StatusIs(AG4_INTERNAL));
    // removing the item of the file first leaves the key free: the new cover takes the end of the tag
    const Loaded l(tag_of({item("Cover Art (Front)", cat({text("a.png"), Bytes{std::byte{0}}, png}), 2), item("Title", "Abc")}, true));
    const ApeBuilt r = l.build({change(ItemOp::Remove, 1), add_cover(7, PictureType::FrontCover, "b.png", ImageFormat::Png, "image/png", png)});
    CHECK(r.items == cat({item("Title", "Abc"), item("Cover Art (Front)", cat({text("b.png"), Bytes{std::byte{0}}, png}), 2)}));
    // two adds of one key in one set: the second finds the first
    CHECK_THROWS_MATCHES(build_new({add_cover(7, PictureType::FrontCover, "a.png", ImageFormat::Png, "image/png", png), add_cover(8, PictureType::FrontCover, "b.png", ImageFormat::Png, "image/png", png)}),
                         Failure, StatusIs(AG4_INTERNAL));
    // other types, the same description: two items
    CHECK(build_new({add_cover(7, PictureType::FrontCover, "a.png", ImageFormat::Png, "image/png", png), add_cover(8, PictureType::BackCover, "a.png", ImageFormat::Png, "image/png", png)}).count == 2);
}

TEST_CASE("ape write: a withdrawn cover writes nothing and leaves the tag unchanged; an add and its withdrawal in a new tag are no item", "[ape-write][picture]") {
    const Bytes png = hex(kPngData);
    const Loaded l(tag_of({item("Title", "Abc")}, true));
    const ApeBuilt w = l.build({add_cover(7, PictureType::FrontCover, "a.png", ImageFormat::Png, "image/png", png, true)});
    CHECK(w.unchanged);
    CHECK(w.count == 1);
    CHECK(finish_ape_tag(w) == l.bytes);
    CHECK(build_new({add_cover(7, PictureType::FrontCover, "a.png", ImageFormat::Png, "image/png", png, true)}).count == 0);
    // the key of a withdrawn cover is free again
    const ApeBuilt again = build_new({add_cover(7, PictureType::FrontCover, "a.png", ImageFormat::Png, "image/png", png, true), add_cover(8, PictureType::FrontCover, "b.png", ImageFormat::Png, "image/png", png)});
    CHECK(again.count == 1);
    CHECK(again.items == item("Cover Art (Front)", cat({text("b.png"), Bytes{std::byte{0}}, png}), 2));
}

TEST_CASE("ape write: a cover without its image, with a key that is no cover key of its type or a NUL in its description is refused", "[ape-write][picture]") {
    const Bytes png = hex(kPngData);
    CHECK_THROWS_MATCHES(build_new({add_cover(7, PictureType::FrontCover, "a.png", ImageFormat::Png, "image/png", {})}), Failure, StatusIs(AG4_INTERNAL));
    ItemChange wrong_key = add_cover(7, PictureType::FrontCover, "a.png", ImageFormat::Png, "image/png", png);
    wrong_key.key = "Cover Art (Back)";
    CHECK_THROWS_MATCHES(build_new({wrong_key}), Failure, StatusIs(AG4_INTERNAL));
    wrong_key.key = "APIC";
    CHECK_THROWS_MATCHES(build_new({wrong_key}), Failure, StatusIs(AG4_INTERNAL));
    CHECK_THROWS_MATCHES(build_new({add_cover(7, PictureType::FrontCover, std::string("a\0b", 3), ImageFormat::Png, "image/png", png)}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
}

// ---- empty values (A8 of docs/formats/tag-level-writing.md; the vectors item_empty_* of ape_tag_reference.py)

TEST_CASE("ape write: an item may be empty: a text, a binary value, a field; a text replaced by nothing", "[ape-write][empty]") {
    CHECK(build_new({change(ItemOp::SetText, 5, "Title", "")}).items == vec("item_empty_text"));
    CHECK(build_new({change(ItemOp::SetBytes, 5, "Data")}).items == vec("item_empty_binary"));
    CHECK(build_new({set(Field::Title, "")}).items == vec("item_empty_text"));
    CHECK(build_new({change(ItemOp::SetText, 5, "Title", "a"), change(ItemOp::ReplaceText, 5, "", "")}).items == vec("item_empty_text"));
    const Loaded locator(tag_of({item("Related", "http://x/", 4)}, true));
    CHECK(locator.build({change(ItemOp::ReplaceText, locator.read.tag.items.at(0).id, "", "")}).items == vec("item_empty_locator"));
}

TEST_CASE("ape write: a further value goes behind an empty one; an empty further value cannot be stored", "[ape-write][empty]") {
    CHECK(build_new({change(ItemOp::SetText, 5, "Title", ""), change(ItemOp::AppendText, 5, "", "x")}).items == vec("item_empty_then_x"));
    CHECK_THROWS_MATCHES(build_new({change(ItemOp::SetText, 5, "Title", "a"), change(ItemOp::AppendText, 5, "", "")}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
}

TEST_CASE("ape write: an empty part of Track and Disc leaves the other part", "[ape-write][empty]") {
    CHECK(build_new({set(Field::Track, "3/12"), set(Field::Track, "")}).items == vec("track_slash_12"));
    CHECK(build_new({set(Field::Track, "3/12"), set(Field::TrackTotal, "")}).items == item("Track", "3"));
    // the pair rule of the Vorbis comment: with neither part left there is no item
    CHECK(build_new({set(Field::Track, "3/12"), set(Field::TrackTotal, ""), set(Field::Track, "")}).items.empty());
    CHECK(build_new({set(Field::DiscTotal, "")}).items.empty());
    CHECK(build_new({set(Field::Disc, ""), set(Field::Title, "x")}).items == item("Title", "x"));
}

TEST_CASE("ape write: the empty items of a file stay as they are beside a change and a removal", "[ape-write][empty]") {
    const Loaded l(tag_of({item("Album", ""), item("Title", "Old"), item("Data", "", 2), item("Artist", "")}, true));
    CHECK(l.build({set(Field::Title, "New")}).items == cat({item("Album", ""), item("Title", "New"), item("Data", "", 2), item("Artist", "")}));
    CHECK(l.build({remove(Field::Title)}).items == cat({item("Album", ""), item("Data", "", 2), item("Artist", "")}));
    CHECK(l.build({set(Field::Album, "")}).unchanged);
    CHECK(l.build({set(Field::Album, "Now")}).items == cat({item("Album", "Now"), item("Title", "Old"), item("Data", "", 2), item("Artist", "")}));
}

TEST_CASE("ape write: a batch of the general fields refuses an empty value as before (ag4_set_field does not change)", "[ape-write][empty]") {
    CHECK_THROWS_MATCHES(build_new({batch({set(Field::Title, "")})}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    CHECK_THROWS_MATCHES(build_new({batch({set(Field::TrackTotal, "")})}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
}

TEST_CASE("ape write: the removal of a total leaves an item without a total alone, also an empty one", "[ape-write][empty][review]") {
    const Loaded l(tag_of({item("Track", ""), item("Disc", "1"), item("Title", "x")}, true));
    CHECK(l.build({remove(Field::TrackTotal)}).unchanged);
    CHECK(l.build({remove(Field::DiscTotal)}).unchanged);
    CHECK(l.build({remove(Field::Track)}).items == cat({item("Disc", "1"), item("Title", "x")}));
}

TEST_CASE("ape write: in a batch an empty value is refused, that of the rating too", "[ape-write][set-field][review]") {
    CHECK_THROWS_MATCHES(build_new({batch({set(Field::Rating, "")})}), Failure, StatusIs(AG4_VALUE_NOT_REPRESENTABLE));
    CHECK_THROWS_WITH(build_new({batch({set(Field::Title, "")})}), Catch::Matchers::ContainsSubstring("an APE item cannot be empty: it would read back as no value"));
}

TEST_CASE("ape write: bytes behind the last item the footer counts are dropped with a warning, zeros without one", "[ape-write][a2]") {
    const bool header = GENERATE(false, true);
    CAPTURE(header);
    const Bytes counted = [] {
        Bytes b = item("Title", "Xyz");
        append(b, item("Artist", "Abc"));
        return b;
    }();
    const auto with_rest = [&](const Bytes& rest) {
        Bytes body = counted;
        append(body, rest);
        const uint32_t size = static_cast<uint32_t>(body.size() + 32);
        Bytes all;
        if (header) append(all, block(2000, size, 2, 0xA0000000u));
        append(all, body);
        append(all, block(2000, size, 2, header ? 0x80000000u : 0u));
        return all;
    };
    const Bytes third = item("Album", "Lost");
    const Loaded l(with_rest(third));
    REQUIRE(l.read.tag.items.size() == 2);
    REQUIRE_FALSE(l.read.tag.damaged);
    const ApeBuilt b = l.build({set(Field::Title, "New")});
    REQUIRE(b.warnings.size() == 1);
    CHECK(b.warnings[0] == "APE tag: " + std::to_string(third.size()) + " bytes behind the last item (from offset " + std::to_string((header ? 32 : 0) + counted.size()) + ") were dropped");
    const ApeBuilt same = l.build({set(Field::Title, "Xyz")});
    CHECK(same.unchanged);
    CHECK(same.warnings.empty());
    CHECK(Loaded(with_rest(Bytes(20, std::byte{0}))).build({set(Field::Title, "New")}).warnings.empty());
    CHECK(Loaded(with_rest({})).build({set(Field::Title, "New")}).warnings.empty());
}
