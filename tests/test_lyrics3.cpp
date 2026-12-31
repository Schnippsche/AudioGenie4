// SPDX-License-Identifier: LGPL-2.1-or-later
// The Lyrics3 codec.  The cases are those of AG3's specification tests (AudioGenie3, tests/test_tags_spec.cpp), ported; the tags are built
// from the Lyrics3 specifications (v1.00: "LYRICSBEGIN" text "LYRICSEND"; v2.00: fields of a 3-letter ID and 5 digits of length, then six
// digits of size that count LYRICSBEGIN and the fields, and "LYRICS200").
#include "catch2/catch_amalgamated.hpp"

#include "tags/lyrics3.hpp"

#include <string>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

// The codec with a budget of its own.
TagInstance read_lyrics3(std::span<const std::byte> bytes, uint64_t offset, bool v2, TextFallback fallback) {
    Budget budget(Limits::defaults());
    return ag4::read_lyrics3(bytes, offset, v2, fallback, budget);
}

Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}

std::string digits(size_t value, size_t width) {
    std::string s = std::to_string(value);
    return std::string(width - s.size(), '0') + s;
}

Bytes field(const std::string& id, const std::string& data) { return text(id + digits(data.size(), 5) + data); }

Bytes lyrics200(const std::vector<Bytes>& fields) {
    Bytes body = text("LYRICSBEGIN");
    for (const Bytes& f : fields) body.insert(body.end(), f.begin(), f.end());
    Bytes tail = text(digits(body.size(), 6) + "LYRICS200");
    body.insert(body.end(), tail.begin(), tail.end());
    return body;
}

Bytes lyrics100(const std::string& lyrics) { return text("LYRICSBEGIN" + lyrics + "LYRICSEND"); }

const Item* item(const TagInstance& t, const std::string& key) {
    for (const Item& i : t.items)
        if (i.key == key) return &i;
    return nullptr;
}

std::string value(const TagInstance& t, const std::string& key) {
    const Item* i = item(t, key);
    return i && !i->texts.empty() ? i->texts[0] : std::string();
}

}  // namespace

TEST_CASE("Lyrics3 v2.00: reading all defined fields") {
    const std::string lyrics = "[00:01]First line\r\n[00:05]Second line";
    const Bytes tag = lyrics200({field("IND", "11"), field("LYR", lyrics), field("INF", "some\r\ninformation"), field("AUT", "the author"),
                                 field("EAL", "extended album"), field("EAR", "extended artist"), field("ETT", "extended title"),
                                 field("IMG", "cover.jpg||the cover||[00:00]")});
    const TagInstance t = read_lyrics3(tag, 7000, true, TextFallback::Windows1252);
    CHECK(t.type == TagType::Lyrics3v2);
    CHECK(t.position == TagPosition::End);
    CHECK(t.range.offset == 7000);
    CHECK(t.range.length == tag.size());
    CHECK(t.version_major == 2);
    CHECK_FALSE(t.damaged);
    CHECK(value(t, "IND") == "11");
    CHECK(value(t, "LYR") == lyrics);
    CHECK(item(t, "LYR")->kind == ItemKind::Lyrics);
    CHECK(value(t, "INF") == "some\r\ninformation");
    CHECK(value(t, "AUT") == "the author");
    CHECK(value(t, "EAL") == "extended album");
    CHECK(value(t, "EAR") == "extended artist");
    CHECK(value(t, "ETT") == "extended title");
    CHECK(value(t, "IMG") == "cover.jpg||the cover||[00:00]");   // a link is a value: nothing is opened
    // the raw range of a field covers its ID, its length and its data
    CHECK(item(t, "IND")->raw.offset == 7000 + 11);
    CHECK(item(t, "IND")->raw.length == 3 + 5 + 2);
}

TEST_CASE("Lyrics3 v1.00: reading, up to 5100 bytes") {
    const std::string lyrics = "Line one\r\nLine two";
    const TagInstance t = read_lyrics3(lyrics100(lyrics), 100, false, TextFallback::Windows1252);
    CHECK(t.type == TagType::Lyrics3v1);
    CHECK(t.version_major == 1);
    CHECK(value(t, "LYR") == lyrics);
    CHECK(t.range.length == 11 + lyrics.size() + 9);
    CHECK(item(t, "LYR")->raw.offset == 111);
    CHECK(item(t, "LYR")->raw.length == lyrics.size());
    const std::string longest(5100, 'x');
    CHECK(value(read_lyrics3(lyrics100(longest), 0, false, TextFallback::Windows1252), "LYR") == longest);
}

TEST_CASE("Lyrics3 v2.00: unknown fields are kept as opaque items") {
    const TagInstance t = read_lyrics3(lyrics200({field("LYR", "text"), field("XYZ", "unknown data"), field("AUT", "me")}), 0, true,
                                       TextFallback::Windows1252);
    REQUIRE(item(t, "XYZ") != nullptr);
    CHECK(item(t, "XYZ")->kind == ItemKind::Opaque);
    CHECK(item(t, "XYZ")->raw.length == 3 + 5 + 12);
    CHECK(value(t, "AUT") == "me");
    CHECK(value(t, "LYR") == "text");
}

TEST_CASE("Lyrics3 v2.00: damaged tags keep what was read") {
    {   // the size of the last field reaches beyond the tag
        Bytes tag = lyrics200({field("LYR", "text"), field("AUT", "me")});
        const std::string s(reinterpret_cast<const char*>(tag.data()), tag.size());
        const size_t i = s.find("AUT");
        for (size_t k = 0; k < 5; ++k) tag[i + 3 + k] = std::byte{'9'};
        const TagInstance t = read_lyrics3(tag, 0, true, TextFallback::Windows1252);
        CHECK(value(t, "LYR") == "text");
        CHECK(item(t, "AUT") == nullptr);
        CHECK(t.damaged);
    }
    {   // a field size that is not a number
        Bytes tag = lyrics200({field("LYR", "text"), field("AUT", "me")});
        const std::string s(reinterpret_cast<const char*>(tag.data()), tag.size());
        const size_t i = s.find("AUT");
        tag[i + 3] = std::byte{'-'};
        tag[i + 4] = std::byte{'1'};
        const TagInstance t = read_lyrics3(tag, 0, true, TextFallback::Windows1252);
        CHECK(value(t, "LYR") == "text");
        CHECK(item(t, "AUT") == nullptr);
        CHECK(t.damaged);
    }
    {   // a field ID that is not three letters ends the walk too
        Bytes tag = lyrics200({field("LYR", "text"), field("A1T", "me")});
        const TagInstance t = read_lyrics3(tag, 0, true, TextFallback::Windows1252);
        CHECK(value(t, "LYR") == "text");
        CHECK(t.damaged);
    }
}

TEST_CASE("Lyrics3: texts with TextFallback, and bytes that are no tag are refused") {
    const TagInstance t = read_lyrics3(lyrics200({field("AUT", "Gr\xFC\xDF" "e \x80")}), 0, true, TextFallback::Windows1252);
    CHECK(value(t, "AUT") == "Gr\xC3\xBC\xC3\x9F" "e \xE2\x82\xAC");
    CHECK(value(read_lyrics3(lyrics200({field("AUT", "Gr\xC3\xBC\xC3\x9F" "e")}), 0, true, TextFallback::Windows1252), "AUT") == "Gr\xC3\xBC\xC3\x9F" "e");   // valid UTF-8
    CHECK_THROWS(read_lyrics3(text("LYRICSBEGINxyz"), 0, false, TextFallback::Windows1252));
    CHECK_THROWS(read_lyrics3(text("nothing"), 0, true, TextFallback::Windows1252));
    CHECK_THROWS(read_lyrics3(text("LYRICSBEGINlong enough lyricsLYRICSENX"), 0, false, TextFallback::Windows1252));   // a wrong end marker
}
