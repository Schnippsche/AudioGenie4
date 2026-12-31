// SPDX-License-Identifier: LGPL-2.1-or-later
// The ID3v1 codec.  The cases are those of AG3's specification tests (AudioGenie3, tests/test_tags_spec.cpp), ported: the tags are built by
// hand from the layout of the specification, the expected values are those of AG3's tests.
#include "catch2/catch_amalgamated.hpp"

#include "tags/genres.hpp"
#include "tags/id3v1.hpp"

#include <cstring>
#include <string>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

// The codec with a budget of its own.
TagInstance read_id3v1(std::span<const std::byte> bytes, uint64_t offset, TextFallback fallback) {
    Budget budget(Limits::defaults());
    return ag4::read_id3v1(bytes, offset, fallback, budget);
}

const char* const kMutagenGenres[] = {
#include "data/genres_mutagen.inc"   // written by tools/check/gen_genres.py from mutagen 1.48.1 (kept in the repository: the build needs no mutagen)
};

Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}

// A field of `size` bytes: the text, then NULs.
Bytes field(const std::string& s, size_t size) {
    Bytes b = text(s.substr(0, size));
    b.resize(size, std::byte{0});
    return b;
}

void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }

// The 128 bytes of an ID3v1 tag (AG3's id3v1() builder): "TAG", title 30, artist 30, album 30, year 4, comment 30, genre 1.
Bytes id3v1(const std::string& title, const std::string& artist, const std::string& album, const std::string& year, const Bytes& comment30,
            int genre) {
    Bytes b = text("TAG");
    append(b, field(title, 30));
    append(b, field(artist, 30));
    append(b, field(album, 30));
    append(b, field(year, 4));
    append(b, comment30);
    b.push_back(static_cast<std::byte>(genre));
    return b;
}

// The 227 bytes of the enhanced tag: "TAG+", title 60, artist 60, album 60, speed 1, genre 30, start time 6, end time 6.
Bytes enhanced(const std::string& title, const std::string& artist, const std::string& album, int speed, const std::string& genre,
               const std::string& start, const std::string& end) {
    Bytes b = text("TAG+");
    append(b, field(title, 60));
    append(b, field(artist, 60));
    append(b, field(album, 60));
    b.push_back(static_cast<std::byte>(speed));
    append(b, field(genre, 30));
    append(b, field(start, 6));
    append(b, field(end, 6));
    return b;
}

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

TEST_CASE("ID3v1: the genre list is the Winamp list of 192 names (mutagen)") {
    REQUIRE(sizeof kMutagenGenres / sizeof kMutagenGenres[0] == 192);
    for (unsigned i = 0; i < 192; ++i) {
        INFO("genre " << i);
        CHECK(genre_name(i) == kMutagenGenres[i]);
    }
    CHECK(genre_name(192).empty());
    CHECK(genre_name(255).empty());
    // the names that AG3's test pins (the list of 148 that AG3 had is the beginning of this one)
    CHECK(genre_name(0) == "Blues");
    CHECK(genre_name(60) == "Top 40");
    CHECK(genre_name(62) == "Pop/Funk");
    CHECK(genre_name(79) == "Hard Rock");
    CHECK(genre_name(80) == "Folk");
    CHECK(genre_name(125) == "Dance Hall");
    CHECK(genre_name(144) == "Thrash Metal");
    CHECK(genre_name(147) == "Synthpop");
}

TEST_CASE("ID3v1.1: layout of the tag") {
    Bytes comment = field("a comment that is longer than 28 chars", 30);
    comment[28] = std::byte{0};
    comment[29] = std::byte{7};
    const Bytes tag = id3v1("Title", "Artist", "Album", "1999", comment, 9);
    const TagInstance t = read_id3v1(tag, 1000, TextFallback::Windows1252);
    CHECK(t.type == TagType::Id3v1);
    CHECK(t.position == TagPosition::End);
    CHECK(t.range.offset == 1000);
    CHECK(t.range.length == 128);
    CHECK(t.version_major == 1);
    CHECK(t.version_minor == 1);
    CHECK(value(t, "TITLE") == "Title");
    CHECK(value(t, "ARTIST") == "Artist");
    CHECK(value(t, "ALBUM") == "Album");
    CHECK(value(t, "YEAR") == "1999");
    CHECK(value(t, "COMMENT") == "a comment that is longer tha");   // 28 characters in v1.1
    CHECK(value(t, "TRACK") == "7");
    CHECK(value(t, "GENRE") == "Metal");
    // the raw ranges are the fields of the layout
    CHECK(item(t, "TITLE")->raw.offset == 1003);
    CHECK(item(t, "TITLE")->raw.length == 30);
    CHECK(item(t, "COMMENT")->raw.offset == 1097);
    CHECK(item(t, "COMMENT")->raw.length == 28);
    CHECK(item(t, "TRACK")->raw.offset == 1126);
    CHECK(item(t, "GENRE")->raw.offset == 1127);
}

TEST_CASE("ID3v1: the comment of a v1.0 tag is not taken for a track number") {
    const std::string comment = "0123456789012345678901234567 x";   // byte 28 is a blank, not $00
    const TagInstance t = read_id3v1(id3v1("T", "A", "B", "2001", text(comment), 17), 0, TextFallback::Windows1252);
    CHECK(value(t, "COMMENT") == "0123456789012345678901234567 x");
    CHECK(item(t, "TRACK") == nullptr);
    CHECK(t.version_minor == 0);
}

TEST_CASE("ID3v1: the track number is one byte, and track 0 is no track") {
    const TagInstance t = read_id3v1(id3v1("T", "A", "B", "2001", field("c", 30), 255), 0, TextFallback::Windows1252);
    Bytes c255 = field("c", 30);
    c255[29] = std::byte{255};
    CHECK(value(read_id3v1(id3v1("T", "A", "B", "2001", c255, 1), 0, TextFallback::Windows1252), "TRACK") == "255");
    CHECK(item(t, "TRACK") == nullptr);   // byte 29 is 0: v1.0 with an empty end of the comment
}

TEST_CASE("ID3v1: a genre outside the list and the value 255") {
    const TagInstance unknown = read_id3v1(id3v1("T", "A", "B", "2001", field("c", 30), 200), 0, TextFallback::Windows1252);
    REQUIRE(item(unknown, "GENRE") != nullptr);
    CHECK(item(unknown, "GENRE")->texts.empty());   // no name, the byte stays in the raw range
    const TagInstance none = read_id3v1(id3v1("T", "A", "B", "2001", field("c", 30), 255), 0, TextFallback::Windows1252);
    CHECK(item(none, "GENRE") == nullptr);   // 255: no genre
}

TEST_CASE("ID3v1: texts are read with TextFallback, trailing blanks and NULs removed, empty fields have no item") {
    Bytes tag = id3v1("Gr\xFC\xDF" "e \x80   ", "", "Album", "", field("", 30), 255);
    const TagInstance cp = read_id3v1(tag, 0, TextFallback::Windows1252);
    CHECK(value(cp, "TITLE") == "Gr\xC3\xBC\xC3\x9F" "e \xE2\x82\xAC");
    CHECK(item(cp, "ARTIST") == nullptr);
    CHECK(item(cp, "YEAR") == nullptr);
    CHECK(item(cp, "COMMENT") == nullptr);
    const TagInstance latin1 = read_id3v1(tag, 0, TextFallback::Latin1);
    CHECK(value(latin1, "TITLE") == "Gr\xC3\xBC\xC3\x9F" "e \xC2\x80");
}

TEST_CASE("ID3v1: a text that is valid UTF-8 is read as UTF-8 (the tag declares no encoding), also where the field cuts its last character") {
    const std::string russian = "\xD0\x9C\xD0\xBE\xD1\x81\xD0\xBA\xD0\xB2\xD0\xB0";   // 12 bytes
    const std::string cut = "a" + russian + russian + "\xD0\xB0\xD0\xB0" + "\xD0";              // 30 bytes, the last one the first half of a character
    REQUIRE(cut.size() == 30);
    const Bytes tag = id3v1(russian, cut, "Gr\xFC\xDF" "e", "", field("", 30), 255);
    for (const TextFallback fallback : {TextFallback::Windows1252, TextFallback::Latin1}) {
        const TagInstance t = read_id3v1(tag, 0, fallback);
        CHECK(value(t, "TITLE") == russian);
        CHECK(value(t, "ARTIST") == cut.substr(0, 29));
        CHECK(value(t, "ALBUM") == "Gr\xC3\xBC\xC3\x9F" "e");
    }
    // one byte that could begin a character is no sign of UTF-8
    const TagInstance latin = read_id3v1(id3v1(std::string(29, 'a') + "\xC3", "", "", "", field("", 30), 255), 0, TextFallback::Windows1252);
    CHECK(value(latin, "TITLE") == std::string(29, 'a') + "\xC3\x83");
}

TEST_CASE("ID3v1 enhanced tag (TAG+): reading") {
    const std::string long_title = "Title part one 30 characters.." "and part two of the title";
    REQUIRE(long_title.size() == 55);
    const Bytes v1 = id3v1(long_title.substr(0, 30), "Short", std::string(30, 'a'), "2005", field("comment", 30), 17);
    const Bytes plus = enhanced(long_title.substr(30), "must be ignored", "bcd", 2, "Rock", "001:05", "003:10");
    Bytes both = plus;
    append(both, v1);
    const TagInstance t = read_id3v1(both, 5000, TextFallback::Windows1252);
    CHECK(t.range.offset == 5000);
    CHECK(t.range.length == 355);
    CHECK(value(t, "TITLE") == long_title);                         // the full v1 field continues in TAG+
    CHECK(value(t, "ARTIST") == "Short");                           // not full: the enhanced part does not belong to it
    CHECK(value(t, "ALBUM") == std::string(30, 'a') + "bcd");
    CHECK(value(t, "COMMENT") == "comment");
    CHECK(value(t, "SPEED") == "2");
    CHECK(value(t, "TAG+ GENRE") == "Rock");
    CHECK(value(t, "START TIME") == "001:05");
    CHECK(value(t, "END TIME") == "003:10");
    // the enhanced fields keep their own raw ranges in front of the v1 tag
    CHECK(item(t, "TAG+ TITLE")->raw.offset == 5004);
    CHECK(item(t, "TAG+ TITLE")->raw.length == 60);
    CHECK(item(t, "TITLE")->raw.offset == 5000 + 227 + 3);
}

TEST_CASE("ID3v1: the bytes of a tag that is not 128 or 355 bytes long are refused") {
    CHECK_THROWS(read_id3v1(text("TAGx"), 0, TextFallback::Windows1252));
    Bytes notag = id3v1("T", "A", "B", "2001", field("c", 30), 1);
    notag[0] = std::byte{'X'};
    CHECK_THROWS(read_id3v1(notag, 0, TextFallback::Windows1252));
}
