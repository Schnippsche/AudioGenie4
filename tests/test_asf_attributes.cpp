// SPDX-License-Identifier: LGPL-2.1-or-later
// The ASF attribute objects against the specification (revision 01.20.03 sections 3.10, 3.11, 4.7, 4.8) and the WM_PICTURE structure of the Windows
// Media Format SDK: the Content Description, Extended Content Description, Metadata and Metadata Library Objects read into tag instances with their items
// and pictures.  Objects come from the builder (tests/support/asf_builder.hpp, itself checked against the Python reference, ffprobe and mutagen) or are written
// by hand from the specification; expected values come from the specification and from the parameters given to the builder, never from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/asf_object.hpp"
#include "support/asf_builder.hpp"
#include "tags/asf_attributes.hpp"

#include <string>
#include <vector>

namespace ab = testsupport::asfb;
using namespace ag4;

namespace {

constexpr uint64_t kAt = 1000;   // the position of the object in the pretended file

struct Result {
    AsfAttributesRead read;
    Diagnostics diagnostics;
};

Result read(AsfAttributeObject which, const ab::Bytes& object, const std::vector<std::string>& languages = {}, const Limits& limits = Limits{}) {
    Result r;
    ag4::Budget budget(limits);
    r.read = read_asf_attributes(which, std::span<const std::byte>(object).subspan(24), kAt, languages, limits, budget, r.diagnostics);
    return r;
}

size_t warnings(const Result& r) {
    size_t n = 0;
    for (const Diagnostic& d : r.diagnostics.entries())
        if (d.severity == Severity::Warning) ++n;
    return n;
}

bool mentions(const Result& r, const std::string& text) {
    for (const Diagnostic& d : r.diagnostics.entries())
        if (d.text.find(text) != std::string::npos) return true;
    return false;
}

ab::Bytes bytes_of(std::initializer_list<int> v) {
    ab::Bytes b;
    for (int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

void put_le(ab::Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

// An object with a payload written by hand.
ab::Bytes object_of(const char* guid_text, const ab::Bytes& payload) { return ab::object(guid_text, payload); }

const ab::Bytes kPng = bytes_of({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3});

}  // namespace

TEST_CASE("asf attributes: the Content Description Object has one Text item per non-empty string") {
    const ab::Bytes o = ab::content_description("T\xC3\xA4", "Artist", "", "A comment", "");
    const Result r = read(AsfAttributeObject::Content, o);
    const TagInstance& t = r.read.tag;
    CHECK(t.type == TagType::AsfContent);
    CHECK(t.position == TagPosition::Inside);
    CHECK(t.range.offset == kAt);
    CHECK(t.range.length == o.size());
    CHECK(!t.damaged);
    REQUIRE(t.items.size() == 3);   // Copyright and Rating are empty
    CHECK(t.items[0].key == "Title");
    CHECK(t.items[0].kind == ItemKind::Text);
    CHECK(t.items[0].texts == std::vector<std::string>{"T\xC3\xA4"});
    CHECK(t.items[1].key == "Author");
    CHECK(t.items[1].texts == std::vector<std::string>{"Artist"});
    CHECK(t.items[2].key == "Description");
    CHECK(t.items[2].texts == std::vector<std::string>{"A comment"});
    // raw = the string's bytes: the five lengths take 10 bytes, "Tä"+NUL is 6 bytes, "Artist"+NUL 14, "A comment"+NUL 20
    CHECK(t.items[0].raw.offset == kAt + 24 + 10);
    CHECK(t.items[0].raw.length == 6);
    CHECK(t.items[1].raw.offset == kAt + 24 + 10 + 6);
    CHECK(t.items[1].raw.length == 14);
    CHECK(t.items[2].raw.offset == kAt + 24 + 10 + 6 + 14);
    CHECK(t.items[2].raw.length == 20);
    CHECK(t.items[0].encoding == Encoding::Utf16Bom);
    CHECK(r.diagnostics.entries().empty());
    CHECK(r.read.pictures.empty());
}

TEST_CASE("asf attributes: a string without the terminating NUL, with several NULs, and with a non-BMP character") {
    const Result a = read(AsfAttributeObject::Content, ab::content_description("NoNul", "", "", "", "", false));
    REQUIRE(a.read.tag.items.size() == 1);
    CHECK(a.read.tag.items[0].texts == std::vector<std::string>{"NoNul"});
    CHECK(a.read.tag.items[0].raw.length == 10);

    // three NULs at the end (padding): all dropped
    ab::Bytes payload;
    const ab::Bytes title = ab::wstr("T");
    put_le(payload, title.size() + 4, 2);
    for (int i = 0; i < 4; ++i) put_le(payload, 0, 2);
    payload.insert(payload.end(), title.begin(), title.end());
    put_le(payload, 0, 4);
    const Result b = read(AsfAttributeObject::Content, object_of(ab::id::kContentDescription, payload));
    REQUIRE(b.read.tag.items.size() == 1);
    CHECK(b.read.tag.items[0].texts == std::vector<std::string>{"T"});

    const Result c = read(AsfAttributeObject::Content, ab::content_description("\xF0\x9F\x98\x80", "", "", "", ""));
    REQUIRE(c.read.tag.items.size() == 1);
    CHECK(c.read.tag.items[0].texts == std::vector<std::string>{"\xF0\x9F\x98\x80"});
}

TEST_CASE("asf attributes: a lone surrogate is replaced and reported, an odd length too") {
    ab::Bytes payload;
    put_le(payload, 6, 2);   // title: 6 bytes
    for (int i = 0; i < 4; ++i) put_le(payload, 0, 2);
    put_le(payload, 0x0041, 2);   // A
    put_le(payload, 0xD800, 2);   // a high surrogate without a low one
    put_le(payload, 0, 2);
    const Result r = read(AsfAttributeObject::Content, object_of(ab::id::kContentDescription, payload));
    REQUIRE(r.read.tag.items.size() == 1);
    CHECK(r.read.tag.items[0].texts == std::vector<std::string>{"A\xEF\xBF\xBD"});
    CHECK(warnings(r) == 1);
    CHECK(mentions(r, "UTF-16"));

    ab::Bytes odd;
    put_le(odd, 3, 2);
    for (int i = 0; i < 4; ++i) put_le(odd, 0, 2);
    odd.insert(odd.end(), 3, std::byte{0x41});
    const Result s = read(AsfAttributeObject::Content, object_of(ab::id::kContentDescription, odd));
    REQUIRE(s.read.tag.items.size() == 1);
    CHECK(warnings(s) == 1);
}

TEST_CASE("asf attributes: a damaged Content Description Object keeps what it has") {
    SECTION("too short for the lengths") {
        const Result r = read(AsfAttributeObject::Content, object_of(ab::id::kContentDescription, ab::Bytes(9, std::byte{0})));
        CHECK(r.read.tag.damaged);
        CHECK(r.read.tag.items.empty());
        CHECK(warnings(r) == 1);
    }
    SECTION("a string past the end") {
        ab::Bytes payload;
        put_le(payload, 4, 2);    // title 4 bytes
        put_le(payload, 100, 2);  // author 100 bytes: not there
        for (int i = 0; i < 3; ++i) put_le(payload, 0, 2);
        const ab::Bytes t = ab::wstr("T");
        payload.insert(payload.end(), t.begin(), t.end());
        const Result r = read(AsfAttributeObject::Content, object_of(ab::id::kContentDescription, payload));
        CHECK(r.read.tag.damaged);
        REQUIRE(r.read.tag.items.size() == 1);
        CHECK(r.read.tag.items[0].key == "Title");
    }
    SECTION("bytes behind the strings are information") {
        ab::Bytes o = ab::content_description("T", "", "", "", "");
        o.insert(o.end(), 5, std::byte{0});
        o[16] = static_cast<std::byte>(static_cast<unsigned>(o[16]) + 5);   // the object size
        const Result r = read(AsfAttributeObject::Content, o);
        CHECK(!r.read.tag.damaged);
        CHECK(warnings(r) == 0);
        CHECK(mentions(r, "5 bytes behind"));
    }
}

TEST_CASE("asf attributes: the Extended Content Description Object reads every value type") {
    const ab::Bytes guid_value = ab::guid("75B22630-668E-11CF-A6D9-00AA0062CE6C");
    ab::Attr g = ab::guid_attr("G", "75B22630-668E-11CF-A6D9-00AA0062CE6C");
    const ab::Bytes o = ab::extended_content({ab::string_attr("S", "text"), ab::bytes_attr("Y", bytes_of({1, 2, 3})), ab::bool_attr("B", true),
                                              ab::dword_attr("D", 4000000000u), ab::qword_attr("Q", 5000000000ull), ab::word_attr("W", 65535), g});
    const Result r = read(AsfAttributeObject::Extended, o);
    const TagInstance& t = r.read.tag;
    CHECK(t.type == TagType::AsfExtended);
    CHECK(!t.damaged);
    REQUIRE(t.items.size() == 7);
    CHECK(t.items[0].kind == ItemKind::Text);
    CHECK(t.items[0].texts == std::vector<std::string>{"text"});
    CHECK(t.items[1].kind == ItemKind::Binary);
    REQUIRE(t.items[1].payload);
    CHECK(t.items[1].value_size == 3);
    CHECK(t.items[2].kind == ItemKind::Number);
    CHECK(t.items[2].numbers == std::vector<uint64_t>{1});
    CHECK(t.items[3].numbers == std::vector<uint64_t>{4000000000u});
    CHECK(t.items[4].numbers == std::vector<uint64_t>{5000000000ull});
    CHECK(t.items[5].numbers == std::vector<uint64_t>{65535});
    CHECK(t.items[6].kind == ItemKind::Text);
    CHECK(t.items[6].texts == std::vector<std::string>{"75B22630-668E-11CF-A6D9-00AA0062CE6C"});
    for (const Item& i : t.items) CHECK(i.stream == 0);
    CHECK(warnings(r) == 1);   // the GUID type belongs to the Metadata Library Object
    CHECK(mentions(r, "Metadata Library Object only"));
    (void)guid_value;

    // the first record starts behind the 2-byte count: name length (2), "S"+NUL (4), type (2), value length (2), "text"+NUL (10)
    CHECK(t.items[0].raw.offset == kAt + 24 + 2);
    CHECK(t.items[0].raw.length == 2 + 4 + 2 + 2 + 10);
    // the byte array's payload points at its three bytes in the file
    CHECK(t.items[1].payload->length == 3);
    CHECK(t.items[1].payload->offset == t.items[1].raw.end() - 3);
    // raw ranges are adjacent and fill the object behind the count
    uint64_t at = kAt + 24 + 2;
    for (const Item& i : t.items) {
        CHECK(i.raw.offset == at);
        at = i.raw.end();
    }
    CHECK(at == kAt + o.size());
}

TEST_CASE("asf attributes: BOOL is 32 bits in the Extended Content Description Object and 16 bits in the Metadata objects") {
    SECTION("the right widths read without a finding") {
        const Result e = read(AsfAttributeObject::Extended, ab::extended_content({ab::bool_attr("B", true)}));
        REQUIRE(e.read.tag.items.size() == 1);
        CHECK(e.read.tag.items[0].numbers == std::vector<uint64_t>{1});
        CHECK(e.diagnostics.entries().empty());
        const Result m = read(AsfAttributeObject::Metadata, ab::metadata({ab::bool_attr("B", true)}));
        CHECK(m.read.tag.items[0].numbers == std::vector<uint64_t>{1});
        CHECK(m.diagnostics.entries().empty());
        const Result l = read(AsfAttributeObject::Library, ab::metadata_library({ab::bool_attr("B", false)}));
        CHECK(l.read.tag.items[0].numbers == std::vector<uint64_t>{0});
        CHECK(l.diagnostics.entries().empty());
    }
    SECTION("the other width is read and reported") {
        // a 16-bit BOOL in the Extended object: written by hand
        ab::Bytes payload;
        put_le(payload, 1, 2);
        const ab::Bytes name = ab::wstr("B");
        put_le(payload, name.size(), 2);
        payload.insert(payload.end(), name.begin(), name.end());
        put_le(payload, 2, 2);   // BOOL
        put_le(payload, 2, 2);   // 2 bytes
        put_le(payload, 1, 2);
        const Result e = read(AsfAttributeObject::Extended, object_of(ab::id::kExtendedContentDescription, payload));
        REQUIRE(e.read.tag.items.size() == 1);
        CHECK(e.read.tag.items[0].kind == ItemKind::Number);
        CHECK(e.read.tag.items[0].numbers == std::vector<uint64_t>{1});
        CHECK(warnings(e) == 1);
        // a 32-bit BOOL in the Metadata object
        ab::Bytes m;
        put_le(m, 1, 2);
        put_le(m, 0, 2);
        put_le(m, 0, 2);
        put_le(m, name.size(), 2);
        put_le(m, 2, 2);
        put_le(m, 4, 4);
        m.insert(m.end(), name.begin(), name.end());
        put_le(m, 1, 4);
        const Result mr = read(AsfAttributeObject::Metadata, object_of(ab::id::kMetadata, m));
        REQUIRE(mr.read.tag.items.size() == 1);
        CHECK(mr.read.tag.items[0].numbers == std::vector<uint64_t>{1});
        CHECK(warnings(mr) == 1);
    }
    SECTION("any other width is an opaque item") {
        ab::Bytes payload;
        put_le(payload, 1, 2);
        const ab::Bytes name = ab::wstr("B");
        put_le(payload, name.size(), 2);
        payload.insert(payload.end(), name.begin(), name.end());
        put_le(payload, 2, 2);
        put_le(payload, 3, 2);
        put_le(payload, 0, 2);
        payload.push_back(std::byte{0});
        const Result e = read(AsfAttributeObject::Extended, object_of(ab::id::kExtendedContentDescription, payload));
        REQUIRE(e.read.tag.items.size() == 1);
        CHECK(e.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(warnings(e) == 1);
    }
}

TEST_CASE("asf attributes: a value whose width does not fit its type, an unknown type and a nameless attribute are opaque items") {
    const auto extended_with = [](uint16_t type, const ab::Bytes& value, const std::string& name) {
        ab::Bytes payload;
        put_le(payload, 1, 2);
        const ab::Bytes n = name.empty() ? ab::Bytes{} : ab::wstr(name);
        put_le(payload, n.size(), 2);
        payload.insert(payload.end(), n.begin(), n.end());
        put_le(payload, type, 2);
        put_le(payload, value.size(), 2);
        payload.insert(payload.end(), value.begin(), value.end());
        return object_of(ab::id::kExtendedContentDescription, payload);
    };
    for (const auto& [type, size] : std::vector<std::pair<uint16_t, size_t>>{{3, 3}, {4, 4}, {5, 4}, {6, 15}, {9, 2}}) {
        const Result r = read(AsfAttributeObject::Extended, extended_with(type, ab::Bytes(size, std::byte{1}), "X"));
        REQUIRE(r.read.tag.items.size() == 1);
        CHECK(r.read.tag.items[0].kind == ItemKind::Opaque);
        CHECK(r.read.tag.items[0].key == "X");
        CHECK(warnings(r) == 1);
    }
    const Result n = read(AsfAttributeObject::Extended, extended_with(0, ab::wstr("v"), ""));
    REQUIRE(n.read.tag.items.size() == 1);
    CHECK(n.read.tag.items[0].kind == ItemKind::Opaque);
    CHECK(n.read.tag.items[0].key.empty());
    CHECK(n.read.tag.items[0].texts.empty());
    CHECK(warnings(n) == 1);
}

TEST_CASE("asf attributes: a damaged Extended Content Description Object keeps what it has") {
    const ab::Bytes good = ab::extended_content({ab::string_attr("A", "1"), ab::string_attr("B", "2")});
    SECTION("fewer descriptors than the count says") {
        ab::Bytes o = good;
        o[24] = std::byte{5};
        const Result r = read(AsfAttributeObject::Extended, o);
        CHECK(r.read.tag.damaged);
        CHECK(r.read.tag.items.size() == 2);
    }
    SECTION("a value past the end") {
        const ab::Bytes cut(good.begin(), good.end() - 3);
        const Result r = read(AsfAttributeObject::Extended, cut);
        CHECK(r.read.tag.damaged);
        REQUIRE(r.read.tag.items.size() == 1);
        CHECK(r.read.tag.items[0].key == "A");
    }
    SECTION("a name past the end") {
        ab::Bytes payload;
        put_le(payload, 1, 2);
        put_le(payload, 500, 2);
        payload.insert(payload.end(), 4, std::byte{0});
        const Result r = read(AsfAttributeObject::Extended, object_of(ab::id::kExtendedContentDescription, payload));
        CHECK(r.read.tag.damaged);
        CHECK(r.read.tag.items.empty());
    }
    SECTION("a name with no room for the type and the length behind it") {
        for (const size_t extra : {0u, 1u, 2u, 3u}) {
            ab::Bytes payload;
            put_le(payload, 1, 2);
            const ab::Bytes name = ab::wstr("A");
            put_le(payload, name.size(), 2);
            payload.insert(payload.end(), name.begin(), name.end());
            payload.insert(payload.end(), extra, std::byte{0});
            const Result r = read(AsfAttributeObject::Extended, object_of(ab::id::kExtendedContentDescription, payload));
            CHECK(r.read.tag.damaged);
            CHECK(r.read.tag.items.empty());
        }
    }
    SECTION("no room for the count") {
        const Result r = read(AsfAttributeObject::Extended, object_of(ab::id::kExtendedContentDescription, ab::Bytes(1, std::byte{0})));
        CHECK(r.read.tag.damaged);
    }
    SECTION("a count of 0 with bytes behind it is information") {
        ab::Bytes o = good;
        o[24] = std::byte{0};
        const Result r = read(AsfAttributeObject::Extended, o);
        CHECK(!r.read.tag.damaged);
        CHECK(r.read.tag.items.empty());
        CHECK(mentions(r, "bytes behind"));
    }
}

TEST_CASE("asf attributes: the Metadata Object binds attributes to streams, the Library adds languages and large values") {
    ab::Attr a = ab::dword_attr("IsVBR", 1);
    a.stream = 2;
    ab::Attr b = ab::string_attr("Name", "whole file");
    const Result m = read(AsfAttributeObject::Metadata, ab::metadata({a, b}));
    CHECK(m.read.tag.type == TagType::AsfMetadata);
    REQUIRE(m.read.tag.items.size() == 2);
    CHECK(m.read.tag.items[0].stream == 2);
    CHECK(m.read.tag.items[0].numbers == std::vector<uint64_t>{1});
    CHECK(m.read.tag.items[1].stream == 0);
    // the first record starts behind the count: 12 header bytes, "IsVBR"+NUL is 12 bytes, a DWORD 4
    CHECK(m.read.tag.items[0].raw.offset == kAt + 24 + 2);
    CHECK(m.read.tag.items[0].raw.length == 12 + 12 + 4);

    ab::Attr s = ab::string_attr("Lang", "bonjour");
    s.language = 1;
    ab::Attr big = ab::bytes_attr("Big", ab::Bytes(70000, std::byte{7}));
    big.stream = 1;
    const Result l = read(AsfAttributeObject::Library, ab::metadata_library({s, big, ab::guid_attr("G", ab::id::kHeader)}), {"en-US", "fr-FR"});
    CHECK(l.read.tag.type == TagType::AsfMetadataLibrary);
    REQUIRE(l.read.tag.items.size() == 3);
    CHECK(l.read.tag.items[0].language == "fr-FR");
    CHECK(l.read.tag.items[1].language == "en-US");   // index 0
    CHECK(l.read.tag.items[1].stream == 1);
    CHECK(l.read.tag.items[1].kind == ItemKind::Binary);
    CHECK(l.read.tag.items[1].value_size == 70000);
    CHECK(l.read.tag.items[1].payload->length == 70000);
    CHECK(l.read.tag.items[2].kind == ItemKind::Text);   // the GUID type exists in the Library only
    CHECK(l.diagnostics.entries().empty());
}

TEST_CASE("asf attributes: the GUID type exists in the Metadata Library Object only") {
    const ab::Attr g = ab::guid_attr("G", ab::id::kHeader);
    for (const AsfAttributeObject which : {AsfAttributeObject::Extended, AsfAttributeObject::Metadata}) {
        const Result r = read(which, which == AsfAttributeObject::Extended ? ab::extended_content({g}) : ab::metadata({g}));
        REQUIRE(r.read.tag.items.size() == 1);
        CHECK(r.read.tag.items[0].kind == ItemKind::Text);   // still read
        CHECK(warnings(r) == 1);
    }
    CHECK(warnings(read(AsfAttributeObject::Library, ab::metadata_library({g}))) == 0);
}

TEST_CASE("asf attributes: language indexes and the reserved field are checked") {
    ab::Attr s = ab::string_attr("Lang", "x");
    s.language = 3;
    const Result out = read(AsfAttributeObject::Library, ab::metadata_library({s}), {"en-US"});
    REQUIRE(out.read.tag.items.size() == 1);
    CHECK(out.read.tag.items[0].language.empty());
    CHECK(warnings(out) == 1);
    // no Language List and index 0: no warning
    s.language = 0;
    const Result zero = read(AsfAttributeObject::Library, ab::metadata_library({s}));
    CHECK(zero.read.tag.items[0].language.empty());
    CHECK(warnings(zero) == 0);

    // the reserved field of a Metadata record must be 0
    ab::Bytes o = ab::metadata({ab::string_attr("N", "v")});
    o[26] = std::byte{9};
    const Result res = read(AsfAttributeObject::Metadata, o);
    CHECK(warnings(res) == 1);
    CHECK(res.read.tag.items.size() == 1);
    // the stream numbers 1 to 127 are valid, 128 and above are not (3.3)
    for (const uint16_t stream : {uint16_t{1}, uint16_t{127}}) {
        ab::Attr ok = ab::string_attr("N", "v");
        ok.stream = stream;
        CHECK(warnings(read(AsfAttributeObject::Metadata, ab::metadata({ok}))) == 0);
    }
    for (const uint16_t stream : {uint16_t{128}, uint16_t{200}}) {
        ab::Attr big = ab::string_attr("N", "v");
        big.stream = stream;
        const Result st = read(AsfAttributeObject::Metadata, ab::metadata({big}));
        CHECK(warnings(st) == 1);
        CHECK(st.read.tag.items[0].stream == stream);
    }
}

TEST_CASE("asf attributes: a damaged Metadata object keeps what it has") {
    const ab::Bytes good = ab::metadata({ab::string_attr("A", "1"), ab::string_attr("B", "2")});
    const ab::Bytes cut(good.begin(), good.end() - 2);
    const Result r = read(AsfAttributeObject::Metadata, cut);
    CHECK(r.read.tag.damaged);
    REQUIRE(r.read.tag.items.size() == 1);
    CHECK(r.read.tag.items[0].key == "A");

    ab::Bytes o = good;
    o[24] = std::byte{9};   // nine records, two there
    CHECK(read(AsfAttributeObject::Metadata, o).read.tag.damaged);
    CHECK(read(AsfAttributeObject::Library, object_of(ab::id::kMetadataLibrary, ab::Bytes(1, std::byte{0}))).read.tag.damaged);
    // a record header that does not fit
    ab::Bytes h;
    put_le(h, 1, 2);
    h.insert(h.end(), 11, std::byte{0});
    CHECK(read(AsfAttributeObject::Metadata, object_of(ab::id::kMetadata, h)).read.tag.damaged);
    // a data length of 4 GB - 1 does not overflow
    ab::Bytes big;
    put_le(big, 1, 2);
    put_le(big, 0, 2);
    put_le(big, 0, 2);
    put_le(big, 2, 2);
    put_le(big, 0, 2);
    put_le(big, 0xFFFFFFFFull, 4);
    put_le(big, 0x41, 2);
    CHECK(read(AsfAttributeObject::Metadata, object_of(ab::id::kMetadata, big)).read.tag.damaged);
}

TEST_CASE("asf attributes: a WM/Picture attribute is a picture") {
    const ab::Bytes data = kPng;
    for (const AsfAttributeObject which : {AsfAttributeObject::Extended, AsfAttributeObject::Metadata, AsfAttributeObject::Library}) {
        const ab::Attr a = ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "Front \xC3\xA4", data));
        const ab::Bytes o = which == AsfAttributeObject::Extended   ? ab::extended_content({ab::string_attr("X", "y"), a})
                            : which == AsfAttributeObject::Metadata ? ab::metadata({ab::string_attr("X", "y"), a})
                                                                    : ab::metadata_library({ab::string_attr("X", "y"), a});
        const Result r = read(which, o);
        REQUIRE(r.read.tag.items.size() == 2);
        const Item& i = r.read.tag.items[1];
        CHECK(i.kind == ItemKind::Picture);
        CHECK(i.key == "WM/Picture");
        CHECK(i.mime == "image/png");
        CHECK(i.description == "Front \xC3\xA4");
        CHECK(i.numbers == std::vector<uint64_t>{3});
        REQUIRE(i.payload);
        CHECK(i.payload->length == data.size());
        CHECK(i.value_size == data.size());
        // the data are the last bytes of the object
        CHECK(i.payload->offset == kAt + o.size() - data.size());
        REQUIRE(r.read.pictures.size() == 1);
        const PictureInfo& p = r.read.pictures[0];
        CHECK(p.type == PictureType::FrontCover);
        CHECK(p.mime == "image/png");
        CHECK(p.description == "Front \xC3\xA4");
        CHECK(p.data.offset == i.payload->offset);
        CHECK(p.data.length == data.size());
        CHECK(p.size == data.size());
        CHECK(p.item_index == 1);
        CHECK(!p.linked);
        CHECK(p.transform == kTransformNone);
        CHECK(r.diagnostics.entries().empty());
    }
}

TEST_CASE("asf attributes: the picture types 0 to 20 are read, a larger one is Other with a warning") {
    for (const unsigned type : {0u, 1u, 3u, 4u, 20u}) {
        const Result r = read(AsfAttributeObject::Extended, ab::extended_content({ab::bytes_attr("WM/Picture", ab::picture_value(static_cast<uint8_t>(type), "image/jpeg", "", kPng))}));
        REQUIRE(r.read.pictures.size() == 1);
        CHECK(static_cast<unsigned>(r.read.pictures[0].type) == type);
        CHECK(warnings(r) == 0);
    }
    const Result r = read(AsfAttributeObject::Extended, ab::extended_content({ab::bytes_attr("WM/Picture", ab::picture_value(21, "image/jpeg", "", kPng))}));
    REQUIRE(r.read.pictures.size() == 1);
    CHECK(r.read.pictures[0].type == PictureType::Other);
    CHECK(warnings(r) == 1);
    CHECK(r.read.tag.items[0].numbers == std::vector<uint64_t>{21});
}

TEST_CASE("asf attributes: a WM/Picture that does not parse stays binary data") {
    const auto read_picture = [](const ab::Bytes& value) { return read(AsfAttributeObject::Extended, ab::extended_content({ab::bytes_attr("WM/Picture", value)})); };
    SECTION("too short") {
        const Result r = read_picture(bytes_of({3, 0, 0, 0, 0}));
        REQUIRE(r.read.tag.items.size() == 1);
        CHECK(r.read.tag.items[0].kind == ItemKind::Binary);
        CHECK(r.read.pictures.empty());
        CHECK(warnings(r) == 1);
    }
    SECTION("the data are shorter than the size says") {
        ab::Bytes v = ab::picture_value(3, "image/png", "d", kPng);
        v[1] = std::byte{200};
        const Result r = read_picture(v);
        CHECK(r.read.tag.items[0].kind == ItemKind::Binary);
        CHECK(r.read.pictures.empty());
        CHECK(warnings(r) == 1);
        CHECK(mentions(r, "shorter than the size"));
    }
    SECTION("the MIME type is not terminated") {
        ab::Bytes v = bytes_of({3, 0, 0, 0, 0});
        const ab::Bytes m = ab::wstr("image/png", false);
        v.insert(v.end(), m.begin(), m.end());
        const Result r = read_picture(v);
        CHECK(r.read.tag.items[0].kind == ItemKind::Binary);
        CHECK(mentions(r, "MIME type is not terminated"));
    }
    SECTION("the description is not terminated") {
        ab::Bytes v = bytes_of({3, 0, 0, 0, 0});
        const ab::Bytes m = ab::wstr("image/png");
        v.insert(v.end(), m.begin(), m.end());
        const ab::Bytes d = ab::wstr("abc", false);
        v.insert(v.end(), d.begin(), d.end());
        const Result r = read_picture(v);
        CHECK(r.read.tag.items[0].kind == ItemKind::Binary);
        CHECK(mentions(r, "description is not terminated"));
    }
    SECTION("a WM/Picture of another type is not a picture") {
        const Result r = read(AsfAttributeObject::Extended, ab::extended_content({ab::string_attr("WM/Picture", "x")}));
        CHECK(r.read.tag.items[0].kind == ItemKind::Text);
        CHECK(r.read.pictures.empty());
    }
}

TEST_CASE("asf attributes: bytes behind the picture data are information, a size of 0 is an empty picture") {
    ab::Bytes v = ab::picture_value(3, "image/png", "d", kPng);
    v.insert(v.end(), 6, std::byte{9});
    const Result r = read(AsfAttributeObject::Extended, ab::extended_content({ab::bytes_attr("WM/Picture", v)}));
    REQUIRE(r.read.pictures.size() == 1);
    CHECK(r.read.pictures[0].size == kPng.size());
    CHECK(warnings(r) == 0);
    CHECK(mentions(r, "6 bytes behind the picture data"));

    const Result e = read(AsfAttributeObject::Extended, ab::extended_content({ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "", {}))}));
    REQUIRE(e.read.pictures.size() == 1);
    CHECK(e.read.pictures[0].size == 0);
}

TEST_CASE("asf attributes: more attributes than the limit fail") {
    std::vector<ab::Attr> attrs;
    for (int i = 0; i < 10; ++i) attrs.push_back(ab::dword_attr("N" + std::to_string(i), 1));
    Limits limits;
    limits.max_items_per_tag = 10;
    CHECK(read(AsfAttributeObject::Extended, ab::extended_content(attrs), {}, limits).read.tag.items.size() == 10);
    limits.max_items_per_tag = 9;
    try {
        read(AsfAttributeObject::Extended, ab::extended_content(attrs), {}, limits);
        FAIL("more attributes than the limit must fail");
    } catch (const Failure& e) {
        CHECK(e.status() == AG4_LIMIT_EXCEEDED);
    }
}
