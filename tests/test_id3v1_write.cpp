// SPDX-License-Identifier: LGPL-2.1-or-later
// M3 Task 3: the ID3v1 serializer.  The golden bytes are computed by hand from the layout (id3.org ID3v1 and the v1.1 extension: "TAG", title 30, artist 30,
// album 30, year 4, comment 30 or 28 + $00 + track, genre 1), not from the code; tools/check/id3v2_write_selftest.py reads the written tags with mutagen.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/enums.hpp"
#include "model/tags.hpp"
#include "session/edit_set.hpp"
#include "support/matrix.hpp"
#include "tags/fields_write.hpp"
#include "tags/genres.hpp"
#include "tags/id3v1.hpp"
#include "tags/id3v1_write.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cctype>
#include <optional>
#include <cstdint>
#include <string>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

const char* const kMutagenGenres[] = {
#include "data/genres_mutagen.inc"   // written by tools/check/gen_genres.py from mutagen 1.48.1
};

Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

Bytes field(const std::string& s, size_t size, std::byte pad = std::byte{0}) {
    Bytes b = text(s.substr(0, size));
    b.resize(size, pad);
    return b;
}

void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }

// The 128 bytes by hand: comment30 is the whole comment area (30 bytes), `genre` the last byte.
Bytes tag128(const std::string& title, const std::string& artist, const std::string& album, const std::string& year, const Bytes& comment30, int genre,
             std::byte pad = std::byte{0}) {
    Bytes b = text("TAG");
    append(b, field(title, 30, pad));
    append(b, field(artist, 30, pad));
    append(b, field(album, 30, pad));
    append(b, field(year, 4, pad));
    append(b, comment30);
    b.push_back(static_cast<std::byte>(genre));
    return b;
}

Bytes blank() { return tag128("", "", "", "", Bytes(30, std::byte{0}), 255); }

// v1.1 comment area: 28 bytes of text, $00, the track.
Bytes comment11(const std::string& s, int track) {
    Bytes c = field(s, 28);
    c.push_back(std::byte{0});
    c.push_back(static_cast<std::byte>(track));
    return c;
}

TagInstance read(const Bytes& b, TextFallback fb = TextFallback::Windows1252, uint64_t offset = 0) {
    Budget budget(Limits::defaults());
    return read_id3v1(b, offset, fb, budget);
}

Id3v1Built build(const Bytes& old, const EditSet& e, TextFallback fb = TextFallback::Windows1252) { return build_id3v1(read(old, fb), old, e, fb); }

Bytes to_vec(const Id3v1Built& b) { return Bytes(b.bytes.begin(), b.bytes.end()); }

Bytes slice(const Bytes& b, size_t at, size_t n) {
    return Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
}

bool mentions(const std::vector<std::string>& v, const std::string& what) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(what) != std::string::npos; });
}

EditSet edits_of(std::initializer_list<std::pair<Field, const char*>> sets) {
    EditSet e;
    for (const auto& [f, v] : sets) e.set(f, v);
    return e;
}

std::string item_text(const TagInstance& t, const std::string& key) {
    for (const Item& i : t.items)
        if (i.key == key) return i.texts.empty() ? std::string() : i.texts[0];
    return "<none>";
}

// All items as "key=text" lines: to compare two reads.
std::vector<std::string> items_of(const TagInstance& t) {
    std::vector<std::string> v;
    for (const Item& i : t.items) v.push_back(i.key + "=" + (i.texts.empty() ? std::string() : i.texts[0]));
    return v;
}

}  // namespace

TEST_CASE("build_id3v1: title Hi, track 7, genre 17 gives the golden 128 bytes", "[id3v1w]") {
    const Id3v1Built b = build(blank(), edits_of({{Field::Title, "Hi"}, {Field::Track, "7"}, {Field::Genre, "Rock"}}));
    Bytes want = text("TAG");
    append(want, Bytes{std::byte{0x48}, std::byte{0x69}});
    append(want, Bytes(28, std::byte{0}));   // title padding
    append(want, Bytes(30, std::byte{0}));   // artist
    append(want, Bytes(30, std::byte{0}));   // album
    append(want, Bytes(4, std::byte{0}));    // year
    append(want, Bytes(28, std::byte{0}));   // comment
    want.push_back(std::byte{0x00});
    want.push_back(std::byte{0x07});
    want.push_back(std::byte{0x11});
    REQUIRE(want.size() == 128);
    CHECK(to_vec(b) == want);
    CHECK(b.warnings.empty());
}

TEST_CASE("build_id3v1: the other fields in the right places", "[id3v1w]") {
    const Id3v1Built b = build(blank(), edits_of({{Field::Title, "T"}, {Field::Artist, "AR"}, {Field::Album, "ALB"}, {Field::Year, "1999"},
                                                   {Field::Comment, "cmt"}, {Field::Track, "255"}, {Field::Genre, "Blues"}}));
    const Bytes v = to_vec(b);
    CHECK(slice(v, 0, 3) == text("TAG"));
    CHECK(slice(v, 3, 30) == field("T", 30));
    CHECK(slice(v, 33, 30) == field("AR", 30));
    CHECK(slice(v, 63, 30) == field("ALB", 30));
    CHECK(slice(v, 93, 4) == text("1999"));
    CHECK(slice(v, 97, 28) == field("cmt", 28));
    CHECK(v[125] == std::byte{0});
    CHECK(v[126] == std::byte{255});
    CHECK(v[127] == std::byte{0});   // Blues
}

TEST_CASE("build_id3v1: a title of 31 bytes is cut to 30 with a warning that names the field", "[id3v1w]") {
    const std::string t(31, 't');
    const Id3v1Built b = build(blank(), edits_of({{Field::Title, t.c_str()}, {Field::Artist, "x"}}));
    const Bytes v = to_vec(b);
    CHECK(slice(v, 3, 30) == text(std::string(30, 't')));
    CHECK(slice(v, 33, 30) == field("x", 30));   // the next field is not touched
    REQUIRE(b.warnings.size() == 1);
    CHECK(mentions(b.warnings, "Title"));
    CHECK(mentions(b.warnings, "30"));
}

TEST_CASE("build_id3v1: a title of exactly 30 bytes fits without a warning", "[id3v1w]") {
    const std::string t(30, 't');
    const Id3v1Built b = build(blank(), edits_of({{Field::Title, t.c_str()}}));
    CHECK(slice(to_vec(b), 3, 30) == text(t));
    CHECK(b.warnings.empty());
}

TEST_CASE("build_id3v1: a character that Windows-1252 cannot hold empties that field only", "[id3v1w]") {
    // "\xCE\xA9" is U+03A9 (Omega)
    const Id3v1Built b = build(blank(), edits_of({{Field::Title, "\xCE\xA9"}, {Field::Artist, "Artist"}, {Field::Album, "Al\xCE\xA9"}}));
    const Bytes v = to_vec(b);
    CHECK(slice(v, 3, 30) == Bytes(30, std::byte{0}));
    CHECK(slice(v, 33, 30) == field("Artist", 30));
    CHECK(slice(v, 63, 30) == Bytes(30, std::byte{0}));   // the whole field, not a '?' and not the text before the character
    REQUIRE(b.warnings.size() == 2);
    CHECK(mentions(b.warnings, "Title"));
    CHECK(mentions(b.warnings, "U+03A9"));
    CHECK(mentions(b.warnings, "Album"));
    CHECK(std::find(v.begin(), v.end(), std::byte{'?'}) == v.end());
}

TEST_CASE("build_id3v1: a genre that is no ID3v1 genre gives 255 with a warning", "[id3v1w]") {
    const Id3v1Built b = build(tag128("", "", "", "", Bytes(30, std::byte{0}), 17), edits_of({{Field::Genre, "Klingon Opera"}}));
    CHECK(to_vec(b)[127] == std::byte{255});
    REQUIRE(b.warnings.size() == 1);
    CHECK(mentions(b.warnings, "Genre"));
    CHECK(mentions(b.warnings, "Klingon Opera"));
}

TEST_CASE("build_id3v1: every genre name is found without regard to case, and gives its index", "[id3v1w]") {
    REQUIRE(sizeof kMutagenGenres / sizeof kMutagenGenres[0] == 192);
    for (unsigned i = 0; i < 192; ++i) {
        std::string upper = kMutagenGenres[i];
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        for (const std::string& name : {std::string(kMutagenGenres[i]), upper}) {
            const Id3v1Built b = build(blank(), edits_of({{Field::Genre, name.c_str()}}));
            INFO(name);
            CHECK(to_vec(b)[127] == static_cast<std::byte>(i));
            CHECK(b.warnings.empty());
        }
    }
}

TEST_CASE("build_id3v1: without a track the comment keeps 30 bytes (v1.0 layout)", "[id3v1w]") {
    const std::string c(30, 'c');
    const Id3v1Built b = build(blank(), edits_of({{Field::Comment, c.c_str()}}));
    const Bytes v = to_vec(b);
    CHECK(slice(v, 97, 30) == text(c));
    CHECK(b.warnings.empty());
    const TagInstance t = read(v);
    CHECK(t.version_minor == 0);
    CHECK(item_text(t, "COMMENT") == c);
    CHECK(item_text(t, "TRACK") == "<none>");
}

TEST_CASE("build_id3v1: a comment of 29 bytes with a track is cut to 28 with a warning", "[id3v1w]") {
    const std::string c(29, 'c');
    const Id3v1Built b = build(blank(), edits_of({{Field::Comment, c.c_str()}, {Field::Track, "3"}}));
    const Bytes v = to_vec(b);
    CHECK(slice(v, 97, 28) == text(std::string(28, 'c')));
    CHECK(v[125] == std::byte{0});
    CHECK(v[126] == std::byte{3});
    REQUIRE(b.warnings.size() == 1);
    CHECK(mentions(b.warnings, "Comment"));
    CHECK(mentions(b.warnings, "28"));
}

TEST_CASE("build_id3v1: setting a track on a v1.0 tag shortens its comment of 30 bytes to 28 and warns", "[id3v1w]") {
    const std::string c(30, 'k');
    const Id3v1Built b = build(tag128("", "", "", "", text(c), 255), edits_of({{Field::Track, "9"}}));
    const Bytes v = to_vec(b);
    CHECK(slice(v, 97, 28) == text(std::string(28, 'k')));
    CHECK(v[125] == std::byte{0});
    CHECK(v[126] == std::byte{9});
    CHECK(mentions(b.warnings, "Comment"));
}

TEST_CASE("build_id3v1: a v1.0 tag without a track edit stays v1.0, a v1.1 tag keeps its track", "[id3v1w]") {
    const Bytes v10 = tag128("Title", "", "", "", field("comment", 30), 255);
    const Id3v1Built a = build(v10, edits_of({{Field::Title, "New"}}));
    CHECK(read(to_vec(a)).version_minor == 0);
    CHECK(slice(to_vec(a), 97, 30) == field("comment", 30));

    Bytes v11 = tag128("Title", "", "", "", comment11("comment", 12), 255);
    const Id3v1Built b = build(v11, edits_of({{Field::Title, "New"}}));
    const Bytes out = to_vec(b);
    CHECK(read(out).version_minor == 1);
    CHECK(out[125] == std::byte{0});
    CHECK(out[126] == std::byte{12});
    CHECK(slice(out, 97, 28) == field("comment", 28));
}

TEST_CASE("build_id3v1: removing the track from a v1.1 tag gives the v1.0 layout", "[id3v1w]") {
    EditSet e;
    e.remove(Field::Track);
    const Id3v1Built b = build(tag128("", "", "", "", comment11("c", 9), 255), e);
    const Bytes v = to_vec(b);
    CHECK(v[126] == std::byte{0});
    CHECK(v[125] == std::byte{0});
    CHECK(slice(v, 97, 30) == field("c", 30));
    CHECK(read(v).version_minor == 0);
}

TEST_CASE("build_id3v1: the track from n and n/total; a number above 255, 0 or no number gives track 0 with a warning", "[id3v1w]") {
    CHECK(to_vec(build(blank(), edits_of({{Field::Track, "5/12"}})))[126] == std::byte{5});
    CHECK(to_vec(build(blank(), edits_of({{Field::Track, "05"}})))[126] == std::byte{5});
    CHECK(to_vec(build(blank(), edits_of({{Field::Track, "255/255"}})))[126] == std::byte{255});
    for (const char* bad : {"256", "0", "abc", "-3", "/12", "99999999999999999999"}) {
        const Id3v1Built b = build(tag128("", "", "", "", comment11("c", 4), 255), edits_of({{Field::Track, bad}}));
        const Bytes v = to_vec(b);
        INFO(bad);
        CHECK(v[126] == std::byte{0});
        CHECK(slice(v, 97, 30) == field("c", 30));   // the v1.0 layout
        CHECK(mentions(b.warnings, "Track"));
    }
}

TEST_CASE("build_id3v1: TrackTotal alone changes nothing (no slot) and the track of the old tag stays", "[id3v1w]") {
    const Bytes old = tag128("T", "", "", "", comment11("c", 4), 17);
    const Id3v1Built b = build(old, edits_of({{Field::TrackTotal, "12"}}));
    CHECK(to_vec(b) == old);
    CHECK(b.warnings.empty());
}

TEST_CASE("build_id3v1: year and date: the first four digits, else the value cut to four with a warning", "[id3v1w]") {
    {
        const Id3v1Built b = build(blank(), edits_of({{Field::Date, "2021-05-03"}}));
        CHECK(slice(to_vec(b), 93, 4) == text("2021"));
        CHECK(b.warnings.empty());
    }
    {
        const Id3v1Built b = build(blank(), edits_of({{Field::Date, "1990-09-09"}, {Field::Year, "0899"}}));   // every digit counts as a digit
        CHECK(slice(to_vec(b), 93, 4) == text("0899"));
        const Id3v1Built c = build(blank(), edits_of({{Field::Date, "1990-09-09"}}));
        CHECK(slice(to_vec(c), 93, 4) == text("1990"));
        CHECK(c.warnings.empty());
    }
    {
        const Id3v1Built b = build(blank(), edits_of({{Field::Year, "1985"}}));
        CHECK(slice(to_vec(b), 93, 4) == text("1985"));
        CHECK(b.warnings.empty());
    }
    {
        const Id3v1Built b = build(blank(), edits_of({{Field::Year, "Spring 2021"}}));
        CHECK(slice(to_vec(b), 93, 4) == text("Spri"));
        REQUIRE(b.warnings.size() == 1);
        CHECK(mentions(b.warnings, "Year"));
    }
    {
        const Id3v1Built b = build(blank(), edits_of({{Field::Date, "99"}}));   // shorter than four bytes: stays as it is
        CHECK(slice(to_vec(b), 93, 4) == field("99", 4));
        CHECK(b.warnings.empty());
    }
    {
        const Id3v1Built b = build(blank(), edits_of({{Field::Year, "2001"}, {Field::Date, "2002-01-01"}}));   // the later edit counts
        CHECK(slice(to_vec(b), 93, 4) == text("2002"));
    }
}

TEST_CASE("build_id3v1: a removal empties the field", "[id3v1w]") {
    const Bytes old = tag128("Title", "Artist", "Album", "1999", comment11("cmt", 7), 17);
    EditSet e;
    e.remove(Field::Title);
    e.remove(Field::Genre);
    e.remove(Field::Year);
    const Bytes v = to_vec(build(old, e));
    CHECK(slice(v, 3, 30) == Bytes(30, std::byte{0}));
    CHECK(slice(v, 33, 30) == field("Artist", 30));
    CHECK(slice(v, 63, 30) == field("Album", 30));
    CHECK(slice(v, 93, 4) == Bytes(4, std::byte{0}));
    CHECK(v[127] == std::byte{255});
    CHECK(v[126] == std::byte{7});
}

TEST_CASE("build_id3v1: fields without an ID3v1 slot are ignored without a warning", "[id3v1w]") {
    const Bytes old = tag128("T", "A", "B", "2000", field("c", 30), 17);
    const Id3v1Built b = build(old, edits_of({{Field::AlbumArtist, "x"}, {Field::Composer, "y"}, {Field::Disc, "1"}, {Field::DiscTotal, "2"},
                                               {Field::Lyrics, "l"}, {Field::Bpm, "120"}, {Field::Rating, "5"}, {Field::ReplayGainTrack, "-3 dB"}}));
    CHECK(to_vec(b) == old);
    CHECK(b.warnings.empty());
}

TEST_CASE("build_id3v1: no edit gives back the bytes of a NUL padded tag, v1.0 and v1.1", "[id3v1w]") {
    const Bytes v10 = tag128("Some Title", "Some Artist", "Some Album", "2003", field("a comment", 30), 9);
    const Bytes v11 = tag128("Titel \xE4\xF6\xFC", "Artist \x80", "Album", "1999", comment11("note", 200), 191);
    for (const Bytes* old : {&v10, &v11}) {
        const Id3v1Built b = build(*old, EditSet{});
        CHECK(to_vec(b) == *old);
        CHECK(b.warnings.empty());
        CHECK(items_of(read(to_vec(b))) == items_of(read(*old)));
    }
}

TEST_CASE("build_id3v1: a space padded tag stays space padded outside the edited slot", "[id3v1w]") {
    const Bytes old = tag128("Title", "Artist", "Album", "2003", field("comment", 30, std::byte{' '}), 17, std::byte{' '});
    const Id3v1Built same = build(old, EditSet{});
    CHECK(to_vec(same) == old);   // changed in fix round 1: the blanks stay (it was: they became NULs)
    CHECK(same.warnings.empty());
    const Id3v1Built b = build(old, edits_of({{Field::Artist, "New"}}));
    const Bytes v = to_vec(b);
    CHECK(slice(v, 3, 30) == field("Title", 30, std::byte{' '}));
    CHECK(slice(v, 33, 30) == field("New", 30));   // the edited slot is NUL padded
    CHECK(slice(v, 63, 30) == field("Album", 30, std::byte{' '}));
    CHECK(slice(v, 93, 4) == text("2003"));
    CHECK(slice(v, 97, 30) == field("comment", 30, std::byte{' '}));
    CHECK(v[127] == std::byte{17});
}

TEST_CASE("build_id3v1: Windows-1252 and ISO 8859-1 characters are one byte each", "[id3v1w]") {
    // "Caf\xC3\xA9 \xE2\x82\xAC": U+00E9, U+20AC
    const Id3v1Built w = build(blank(), edits_of({{Field::Title, "Caf\xC3\xA9 \xE2\x82\xAC"}}), TextFallback::Windows1252);
    CHECK(slice(to_vec(w), 3, 6) == Bytes{std::byte{'C'}, std::byte{'a'}, std::byte{'f'}, std::byte{0xE9}, std::byte{' '}, std::byte{0x80}});
    CHECK(w.warnings.empty());
    const Id3v1Built l = build(blank(), edits_of({{Field::Title, "Caf\xC3\xA9 \xE2\x82\xAC"}}), TextFallback::Latin1);
    CHECK(slice(to_vec(l), 3, 30) == Bytes(30, std::byte{0}));   // the euro sign is not in ISO 8859-1
    CHECK(mentions(l.warnings, "U+20AC"));
    CHECK(mentions(l.warnings, "Title"));
    const Id3v1Built l2 = build(blank(), edits_of({{Field::Title, "Caf\xC3\xA9"}}), TextFallback::Latin1);
    CHECK(slice(to_vec(l2), 3, 4) == Bytes{std::byte{'C'}, std::byte{'a'}, std::byte{'f'}, std::byte{0xE9}});
}

TEST_CASE("build_id3v1: UTF-8 fallback writes UTF-8 and cuts at a character boundary", "[id3v1w]") {
    // 29 x 'a' + U+00E9 (2 bytes): the character does not fit in 30 bytes and is dropped whole
    const std::string t = std::string(29, 'a') + "\xC3\xA9";
    const Id3v1Built b = build(blank(), edits_of({{Field::Title, t.c_str()}, {Field::Artist, "\xCE\xA9mega"}}), TextFallback::Utf8Strict);
    const Bytes v = to_vec(b);
    CHECK(slice(v, 3, 30) == field(std::string(29, 'a'), 30));
    CHECK(mentions(b.warnings, "Title"));
    CHECK(slice(v, 33, 6) == text("\xCE\xA9mega"));   // Omega is fine in UTF-8
    // 28 x 'a' + U+00E9 fits exactly
    const std::string t2 = std::string(28, 'a') + "\xC3\xA9";
    const Id3v1Built b2 = build(blank(), edits_of({{Field::Title, t2.c_str()}}), TextFallback::Utf8Strict);
    CHECK(slice(to_vec(b2), 3, 30) == text(t2));
    CHECK(b2.warnings.empty());
    // and the reader reads it back
    CHECK(item_text(read(to_vec(b2), TextFallback::Utf8Strict), "TITLE") == t2);
}

TEST_CASE("build_id3v1: invalid UTF-8 or a NUL in a value empties that field with a warning and never throws", "[id3v1w]") {
    const std::string bad = "ab\xFF";
    const std::string nul = std::string("a\0b", 3);
    EditSet e;
    e.set(Field::Title, bad);
    e.set(Field::Artist, nul);
    e.set(Field::Album, "fine");
    const Id3v1Built b = build(tag128("old", "old", "old", "", Bytes(30, std::byte{0}), 255), e);
    const Bytes v = to_vec(b);
    CHECK(slice(v, 3, 30) == Bytes(30, std::byte{0}));
    CHECK(slice(v, 33, 30) == Bytes(30, std::byte{0}));
    CHECK(slice(v, 63, 30) == field("fine", 30));
    CHECK(mentions(b.warnings, "Title"));
    CHECK(mentions(b.warnings, "Artist"));
}

TEST_CASE("build_id3v1: an enhanced tag is not touched: only the 128 bytes are built, the continuation is cut without a warning", "[id3v1w]") {
    // TAG+ (227 bytes): title/artist/album of 60 bytes, speed, genre 30, start 6, end 6; then the 128 bytes with a full title
    Bytes plus = text("TAG+");
    append(plus, field(std::string(40, 'x'), 60));    // TAG+ TITLE
    append(plus, field("EnhArtist", 60));
    append(plus, field("EnhAlbum", 60));
    plus.push_back(std::byte{2});                       // speed
    append(plus, field("Enh Genre", 30));
    append(plus, field("0:01", 6));
    append(plus, field("3:45", 6));
    REQUIRE(plus.size() == 227);
    const Bytes v1 = tag128(std::string(30, 'T'), "Artist", "Album", "2002", field("c", 30), 17);
    Bytes both = plus;
    append(both, v1);
    const TagInstance old = read(both);
    REQUIRE(item_text(old, "TITLE").size() == 70);   // 30 + the 40 of the continuation
    const Id3v1Built none = build_id3v1(old, both, EditSet{}, TextFallback::Windows1252);
    CHECK(to_vec(none) == v1);                        // the 128 bytes are as they were, the TAG+ items do not enter
    CHECK(none.warnings.empty());
    const Id3v1Built ed = build_id3v1(old, both, edits_of({{Field::Artist, "New"}}), TextFallback::Windows1252);
    CHECK(slice(to_vec(ed), 3, 30) == text(std::string(30, 'T')));
    CHECK(slice(to_vec(ed), 33, 30) == field("New", 30));
    CHECK(ed.warnings.empty());
}

TEST_CASE("build_id3v1: a genre byte above 191 in an unedited tag stays when another field is edited", "[id3v1w]") {
    const Bytes old = tag128("T", "", "", "", Bytes(30, std::byte{0}), 200);
    CHECK(to_vec(build(old, EditSet{})) == old);   // changed in fix round 1: it was 255
    const Id3v1Built b = build(old, edits_of({{Field::Title, "New"}}));
    CHECK(to_vec(b)[127] == std::byte{200});
    CHECK(b.warnings.empty());
    CHECK(to_vec(build(old, edits_of({{Field::Genre, "Rock"}})))[127] == std::byte{17});
}

TEST_CASE("build_id3v1: bytes that are no text in the fallback stay byte-identical in unedited fields", "[id3v1w]") {
    // 0x81 is undefined in Windows-1252 (the reader gives U+FFFD); changed in fix round 1: it was written as '?'
    Bytes old = blank();
    old[3] = std::byte{'a'};
    old[4] = std::byte{0x81};
    old[5] = std::byte{0x8D};
    old[33] = std::byte{0x9D};
    const Id3v1Built b = build(old, edits_of({{Field::Album, "x"}}));
    const Bytes v = to_vec(b);
    CHECK(slice(v, 3, 3) == Bytes{std::byte{'a'}, std::byte{0x81}, std::byte{0x8D}});
    CHECK(v[33] == std::byte{0x9D});
    CHECK(b.warnings.empty());
    CHECK(std::find(v.begin(), v.end(), std::byte{'?'}) == v.end());
}

TEST_CASE("build_id3v1: invalid UTF-8 in an unedited field stays under Utf8Strict", "[id3v1w]") {
    Bytes old = blank();
    old[3] = std::byte{'a'};
    old[4] = std::byte{0xFF};
    old[5] = std::byte{0xC3};   // a lead byte without its continuation
    const Id3v1Built b = build_id3v1(TagInstance{}, old, edits_of({{Field::Artist, "x"}}), TextFallback::Utf8Strict);   // the reader refuses these bytes: no TagInstance
    CHECK(slice(to_vec(b), 3, 3) == Bytes{std::byte{'a'}, std::byte{0xFF}, std::byte{0xC3}});
    CHECK(b.warnings.empty());
}

TEST_CASE("build_id3v1: an empty or foreign old_bytes gives a blank tag", "[id3v1w]") {
    const Id3v1Built b = build_id3v1(TagInstance{}, std::span<const std::byte>{}, edits_of({{Field::Title, "Hi"}}), TextFallback::Windows1252);
    CHECK(slice(to_vec(b), 0, 3) == text("TAG"));
    CHECK(slice(to_vec(b), 3, 30) == field("Hi", 30));
    CHECK(slice(to_vec(b), 33, 94) == Bytes(94, std::byte{0}));
    CHECK(to_vec(b)[127] == std::byte{255});
    const Bytes junk(128, std::byte{'z'});
    CHECK(to_vec(build_id3v1(TagInstance{}, junk, EditSet{}, TextFallback::Windows1252)) == tag128("", "", "", "", Bytes(30, std::byte{0}), 255));
}

TEST_CASE("build_id3v1: cut versus empty: an unencodable character empties the field wherever it is", "[id3v1w]") {
    const std::string late = std::string(30, 'x') + "\xCE\xA9";    // Omega after the 30th byte
    const std::string early = std::string(5, 'x') + "\xCE\xA9" + std::string(30, 'y');
    for (const std::string* v : {&late, &early}) {
        const Id3v1Built b = build(blank(), edits_of({{Field::Title, v->c_str()}}));
        CHECK(slice(to_vec(b), 3, 30) == Bytes(30, std::byte{0}));
        CHECK(mentions(b.warnings, "U+03A9"));
    }
    const Id3v1Built cut = build(blank(), edits_of({{Field::Title, (std::string(30, 'x') + "yz").c_str()}}));
    CHECK(slice(to_vec(cut), 3, 30) == text(std::string(30, 'x')));
    CHECK(mentions(cut.warnings, "cut"));
}

TEST_CASE("build_id3v1: \"17\" and \"(17)\" are no genre names: 255 with a warning", "[id3v1w]") {
    for (const char* g : {"17", "(17)"}) {
        const Id3v1Built b = build(blank(), edits_of({{Field::Genre, g}}));
        CHECK(to_vec(b)[127] == std::byte{255});
        CHECK(mentions(b.warnings, "Genre"));
    }
}

TEST_CASE("build_id3v1: track and comment layout: the track shortens the comment, its removal returns to 30 bytes, a comment edit keeps the layout", "[id3v1w]") {
    // a track on a v1.0 tag whose bytes 125 and 126 are blanks: no text is lost, no warning
    const Bytes padded = tag128("", "", "", "", field("hello", 30, std::byte{' '}), 255);
    const Id3v1Built a = build(padded, edits_of({{Field::Track, "4"}}));
    CHECK(a.warnings.empty());
    CHECK(slice(to_vec(a), 97, 28) == field("hello", 28, std::byte{' '}));
    CHECK(to_vec(a)[125] == std::byte{0});
    CHECK(to_vec(a)[126] == std::byte{4});
    // a comment edit on a v1.1 tag keeps the track and the 28 byte layout
    const Bytes v11 = tag128("", "", "", "", comment11("c", 9), 255);
    const Id3v1Built b = build(v11, edits_of({{Field::Comment, std::string(40, 'q').c_str()}}));
    CHECK(slice(to_vec(b), 97, 28) == text(std::string(28, 'q')));
    CHECK(to_vec(b)[125] == std::byte{0});
    CHECK(to_vec(b)[126] == std::byte{9});
    // a comment edit together with a removed track: 30 bytes
    EditSet e;
    e.remove(Field::Track);
    e.set(Field::Comment, std::string(40, 'q'));
    const Bytes c = to_vec(build(v11, e));
    CHECK(slice(c, 97, 30) == text(std::string(30, 'q')));
}

namespace {

// An enhanced tag (TAG+ 227 bytes) followed by the 128 bytes.
Bytes enhanced_of(const std::string& title_v1, const std::string& title_more) {
    Bytes plus = text("TAG+");
    append(plus, field(title_more, 60));   // the continuation of the title
    append(plus, field("", 60));
    append(plus, field("", 60));
    plus.push_back(std::byte{0});
    append(plus, field("", 30));
    append(plus, field("", 6));
    append(plus, field("", 6));
    Bytes v1 = text("TAG");
    append(v1, field(title_v1, 30, std::byte{' '}));
    append(v1, Bytes(30 + 30 + 4 + 30, std::byte{0}));
    v1.push_back(std::byte{255});
    Bytes all = plus;
    append(all, v1);
    return all;
}

}  // namespace

TEST_CASE("build_id3v1: enhanced tag with a blank trimmed title: unedited stays; a 30 byte edit reports the stale continuation", "[id3v1w]") {
    // "Title" followed by 25 blanks is a full field (no NUL): the reader trims the blanks and appends the continuation "More": "TitleMore"
    const Bytes old = enhanced_of("Title", "More");
    REQUIRE(item_text(read(old), "TITLE") == "TitleMore");
    const Bytes v1(old.begin() + 227, old.end());
    const Id3v1Built same = build_id3v1(read(old), old, EditSet{}, TextFallback::Windows1252);
    CHECK(to_vec(same) == v1);   // byte-identical, the blanks included
    CHECK(same.stale_continuation.empty());
    CHECK(same.warnings.empty());
    // a value of 30 bytes: the reader would append "More" again
    const Id3v1Built full = build_id3v1(read(old), old, edits_of({{Field::Title, std::string(30, 'n').c_str()}}), TextFallback::Windows1252);
    CHECK(full.stale_continuation == std::vector<std::string>{"TITLE"});
    CHECK(mentions(full.warnings, "Title"));
    CHECK(slice(to_vec(full), 3, 30) == text(std::string(30, 'n')));
    // a short value: nothing is stale; an artist edit of 30 bytes: its continuation is empty
    const Id3v1Built shorter = build_id3v1(read(old), old, edits_of({{Field::Title, "Short"}}), TextFallback::Windows1252);
    CHECK(shorter.stale_continuation.empty());
    CHECK(shorter.warnings.empty());
    const Id3v1Built art = build_id3v1(read(old), old, edits_of({{Field::Artist, std::string(30, 'a').c_str()}}), TextFallback::Windows1252);
    CHECK(art.stale_continuation.empty());
    // a continuation of blanks only is none (the reader trims it): nothing is stale
    Bytes blanks = old;
    for (size_t i = 4; i < 64; ++i) blanks[i] = std::byte{' '};
    const Id3v1Built nb = build_id3v1(TagInstance{}, blanks, edits_of({{Field::Title, std::string(30, 'n').c_str()}}), TextFallback::Windows1252);
    CHECK(nb.stale_continuation.empty());
    // the same without TAG+ in the old bytes: no stale continuation
    const Id3v1Built plain = build(v1, edits_of({{Field::Title, std::string(30, 'n').c_str()}}));
    CHECK(plain.stale_continuation.empty());
}

TEST_CASE("encode_single_byte: published values of Windows-1252 and ISO 8859-1", "[id3v1w]") {
    // unicode.org CP1252.TXT
    CHECK(encode_single_byte(0x20AC, TextFallback::Windows1252) == std::optional<uint8_t>(0x80));
    CHECK(encode_single_byte(0x201C, TextFallback::Windows1252) == std::optional<uint8_t>(0x93));
    CHECK(encode_single_byte(0x0178, TextFallback::Windows1252) == std::optional<uint8_t>(0x9F));
    CHECK(encode_single_byte(0x2122, TextFallback::Windows1252) == std::optional<uint8_t>(0x99));
    CHECK(encode_single_byte(0xE9, TextFallback::Windows1252) == std::optional<uint8_t>(0xE9));
    CHECK(encode_single_byte(0xA0, TextFallback::Windows1252) == std::optional<uint8_t>(0xA0));
    CHECK(encode_single_byte('A', TextFallback::Windows1252) == std::optional<uint8_t>('A'));
    CHECK_FALSE(encode_single_byte(0x03A9, TextFallback::Windows1252).has_value());
    CHECK_FALSE(encode_single_byte(0x81, TextFallback::Windows1252).has_value());   // undefined in the code page
    CHECK_FALSE(encode_single_byte(0xFFFD, TextFallback::Windows1252).has_value());
    CHECK(encode_single_byte(0xFF, TextFallback::Latin1) == std::optional<uint8_t>(0xFF));
    CHECK(encode_single_byte(0x85, TextFallback::Latin1) == std::optional<uint8_t>(0x85));
    CHECK_FALSE(encode_single_byte(0x20AC, TextFallback::Latin1).has_value());
    CHECK_FALSE(encode_single_byte(0x100, TextFallback::Latin1).has_value());
    CHECK_FALSE(encode_single_byte('A', TextFallback::Utf8Strict).has_value());
    // the inverse of the decoder for every byte
    for (unsigned v = 0x01; v <= 0xFF; ++v) {
        const std::byte one[1] = {static_cast<std::byte>(v)};
        const DecodedText d = decode_text(one, Encoding::Windows1252, TextFallback::Windows1252);
        if (d.replaced) continue;
        const std::vector<char32_t> cps = utf8_code_points(d.utf8, "x");
        REQUIRE(cps.size() == 1);
        CHECK(encode_single_byte(cps[0], TextFallback::Windows1252) == std::optional<uint8_t>(static_cast<uint8_t>(v)));
    }
}

// ---- the export for tools/check/id3v2_write_selftest.py (the hidden tag is the one of the ID3v2 export: one run writes both)

namespace {

Bytes read_all(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::vector<char> c((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Bytes b(c.size());
    for (size_t i = 0; i < c.size(); ++i) b[i] = static_cast<std::byte>(static_cast<unsigned char>(c[i]));
    return b;
}

void write_all(const std::filesystem::path& p, const Bytes& b) {
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

std::string json_quote(const std::string& s) {
    std::string o = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c))); o += b; }
        else o += c;
    }
    return o + "\"";
}

Field field_by_name(const std::string& n) {
    for (unsigned v = 0; v < 64; ++v) {
        const Field f = static_cast<Field>(v);
        if (n == field_name(f)) return f;
    }
    FAIL("unknown field " << n);
    return Field::None;
}

}  // namespace

TEST_CASE("export ID3v1 tags for the mutagen self-check", "[.id3v2-write-export]") {
    const std::string dir_name = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir_name.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    const std::filesystem::path dir(dir_name);
    size_t count = 0;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".in1") continue;
        const std::string name = entry.path().stem().string();
        // NAME.in1: the old 128 bytes (or the 355 bytes of an enhanced tag); NAME.edits1: "option fallback windows1252|latin1|utf8", "set Field<TAB>value", "remove Field"
        const Bytes old = read_all(entry.path());
        TextFallback fb = TextFallback::Windows1252;
        EditSet edits;
        const Bytes eb = read_all(dir / (name + ".edits1"));
        std::istringstream lines(std::string(reinterpret_cast<const char*>(eb.data()), eb.size()));
        for (std::string line; std::getline(lines, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("option fallback ", 0) == 0) {
                const std::string v = line.substr(16);
                fb = v == "latin1" ? TextFallback::Latin1 : v == "utf8" ? TextFallback::Utf8Strict : TextFallback::Windows1252;
            } else if (line.rfind("set ", 0) == 0) {
                const size_t tab = line.find('\t');
                edits.set(field_by_name(line.substr(4, tab - 4)), tab == std::string::npos ? "" : line.substr(tab + 1));
            } else if (line.rfind("remove ", 0) == 0) {
                edits.remove(field_by_name(line.substr(7)));
            }
        }
        const Id3v1Built built = build_id3v1(read(old, fb), old, edits, fb);
        write_all(dir / (name + ".out1"), to_vec(built));
        std::string j = "{\"warnings\": [";
        for (size_t i = 0; i < built.warnings.size(); ++i) j += (i ? ", " : "") + json_quote(built.warnings[i]);
        j += "], \"stale\": [";
        for (size_t i = 0; i < built.stale_continuation.size(); ++i) j += (i ? ", " : "") + json_quote(built.stale_continuation[i]);
        j += "]}\n";
        write_all(dir / (name + ".out1.json"), text(j));
        ++count;
    }
    WARN("exported " << count << " ID3v1 tags to " << dir.string());
}

TEST_CASE("id3v1_check_exact: the boundary values of the exact write", "[id3v1w]") {
    const auto status = [](Field f, const std::string& v, TextFallback fb = TextFallback::Windows1252) -> ag4_status {
        try {
            id3v1_check_exact(f, v, fb);
        } catch (const Failure& e) {
            return e.status();
        }
        return AG4_OK;
    };
    const TextFallback w = TextFallback::Windows1252;
    CHECK(status(Field::Title, "") == AG4_OK);
    CHECK(status(Field::Title, std::string(30, 'x')) == AG4_OK);
    CHECK(status(Field::Title, "abc ") == AG4_VALUE_NOT_REPRESENTABLE);   // read back without the blank
    CHECK(status(Field::Year, "199 ") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status(Field::Title, " abc") == AG4_OK);
    CHECK(status(Field::Title, std::string(31, 'x')) == AG4_VALUE_TOO_LARGE);
    CHECK(status(Field::Title, "\xE6\x97\xA5\xE6\x9C\xAC") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status(Field::Title, std::string("a\0b", 3)) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status(Field::Title, "\xFF\xFE") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status(Field::Title, "\xE2\x82\xAC", w) == AG4_OK);                              // the euro sign is in Windows-1252
    CHECK(status(Field::Title, "\xE2\x82\xAC", TextFallback::Latin1) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status(Field::Year, "2024") == AG4_OK);
    CHECK(status(Field::Year, "20245") == AG4_VALUE_TOO_LARGE);
    CHECK(status(Field::Date, "2024-05-17") == AG4_VALUE_TOO_LARGE);
    CHECK(status(Field::Track, "1") == AG4_OK);
    CHECK(status(Field::Track, "255") == AG4_OK);
    CHECK(status(Field::Track, "0") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status(Field::Track, "256") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status(Field::Track, "5/12") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status(Field::Genre, "Rock") == AG4_OK);
    CHECK(status(Field::Genre, "rock") == AG4_OK);
    CHECK(status(Field::Genre, "No such genre") == AG4_VALUE_NOT_REPRESENTABLE);
}
