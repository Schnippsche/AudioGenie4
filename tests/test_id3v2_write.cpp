// SPDX-License-Identifier: LGPL-2.1-or-later
// M3 Task 2: the ID3v2 serializer.  The golden bytes are computed by hand from the ID3v2.3.0 and ID3v2.4.0 structure documents (frame header = ID,
// size, two flag bytes; v2.3 sizes are plain big endian numbers, v2.4 sizes are synchsafe), not from the code; tools/check/id3v2_write_selftest.py
// reads the written tags with mutagen.  The hidden test "[.id3v2-write-export]" at the end writes the files for that selftest.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/enums.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "session/file.hpp"
#include "support/id3v2_builder.hpp"
#include "support/matrix.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"
#include "support/riff_builder.hpp"
#include "tags/fields.hpp"
#include "tags/id3v2_write.hpp"
#include "write/iff_plan.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <functional>
#include <memory>
#include <sstream>
#include <tuple>
#include <string>
#include <vector>

using namespace ag4;
using namespace testsupport;
namespace ib = id3v2_builder;
namespace mb = testsupport::mpegb;
namespace fs = std::filesystem;
using Bytes = std::vector<std::byte>;

namespace {

std::string hex(const Bytes& b) {
    static const char* d = "0123456789ABCDEF";
    std::string s;
    for (std::byte x : b) {
        if (!s.empty()) s += ' ';
        s += d[static_cast<unsigned>(x) >> 4];
        s += d[static_cast<unsigned>(x) & 15];
    }
    return s;
}

Bytes synchsafe_bytes(uint64_t v) {
    const std::array<std::byte, 4> a = id3v2_synchsafe(v);
    return Bytes(a.begin(), a.end());
}

Bytes slice(const Bytes& b, size_t at, size_t n) {
    return Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
}

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes all;
    for (const Bytes& p : parts) ib::put(all, p);
    return all;
}

Bytes audio() { return mb::cbr(40, mb::FrameSpec{}); }

// An opened MP3 file in memory: the model of the analysis and the bytes.
struct Doc {
    MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    explicit Doc(Bytes data, const char* extension = "mp3") {
        stream.data = std::move(data);
        io = memory_io(stream, extension);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        REQUIRE(ag4_open(nullptr, &o, &file, nullptr) == AG4_OK);
    }
    ~Doc() { ag4_close(file); }
    Doc(const Doc&) = delete;
    Doc& operator=(const Doc&) = delete;
    const FileModel& model() const { return file->model; }
    MemorySource source() const { return MemorySource(stream.data); }
};

Id3v2Built build(const Doc& d, const EditSet& e, uint8_t version = 3, Id3v2Encoding enc = Id3v2Encoding::Utf16) {
    const MemorySource src = d.source();
    return build_id3v2_frames(d.model(), src, e, Id3v2WriteOptions{version, enc, 4096});
}

ag4_status status_of(const std::function<void()>& f, std::string* message = nullptr) {
    try {
        f();
    } catch (const Failure& e) {
        if (message) *message = e.what();
        return e.status();
    }
    return AG4_OK;
}

bool mentions(const std::vector<std::string>& v, const std::string& what) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(what) != std::string::npos; });
}

// Text of an encoding by hand: the encoding byte and the bytes.
Bytes text_body(int enc, const Bytes& t) {
    Bytes b = ib::b({enc});
    ib::put(b, t);
    return b;
}
Bytes latin1_body(const std::string& s) { return text_body(0, ib::text(s)); }
Bytes utf8_body(const std::string& s) { return text_body(3, ib::text(s)); }

Bytes tit2(const std::string& s, int version = 3) { return ib::frame("TIT2", latin1_body(s), 0, version); }

// A file with the frames in a tag of the given version and flags, then the audio.
Bytes file_of(int version, const Bytes& body, uint8_t flags = 0, size_t padding = 0, const Bytes& footer = {}) {
    return cat({ib::tag_bytes(version, flags, body, padding, footer), audio()});
}

Bytes unsync(const Bytes& in) {
    Bytes out;
    for (size_t i = 0; i < in.size(); ++i) {
        out.push_back(in[i]);
        if (in[i] == std::byte{0xFF} && (i + 1 == in.size() || in[i + 1] >= std::byte{0xE0} || in[i + 1] == std::byte{0})) out.push_back(std::byte{0});
    }
    return out;
}

// The tag of a built result as a file again (so that the reader can check it).
Bytes reopened(const Id3v2Built& built) { return cat({finish_id3v2_tag(built, id3v2_min_size(built) + 64), audio()}); }

EditSet edits_of(std::initializer_list<std::pair<Field, const char*>> sets) {
    EditSet e;
    for (const auto& [f, v] : sets) e.set(f, v);
    return e;
}

}  // namespace

// ---- the tag around the frames

TEST_CASE("id3v2_synchsafe: the golden values of the plan", "[id3v2w]") {
    CHECK(hex(synchsafe_bytes(128)) == "00 00 01 00");
    CHECK(hex(synchsafe_bytes(268435455)) == "7F 7F 7F 7F");
    CHECK(hex(synchsafe_bytes(0)) == "00 00 00 00");
    CHECK(hex(synchsafe_bytes(127)) == "00 00 00 7F");
    CHECK(hex(synchsafe_bytes(4086)) == "00 00 1F 76");
    CHECK(hex(synchsafe_bytes(0x0FE00000)) == "7F 00 00 00");
    CHECK(status_of([] { id3v2_synchsafe(268435456); }) == AG4_LIMIT_EXCEEDED);
    CHECK(status_of([] { id3v2_synchsafe(UINT64_MAX); }) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("finish_id3v2_tag: 300 bytes of frames and a total size of 4096 (golden)", "[id3v2w]") {
    Id3v2Built built;
    built.version = 3;
    for (size_t i = 0; i < 300; ++i) built.frames.push_back(static_cast<std::byte>(0x41 + i % 7));
    const Bytes tag = finish_id3v2_tag(built, 4096);
    REQUIRE(tag.size() == 4096);
    CHECK(hex(slice(tag, 0, 10)) == "49 44 33 03 00 00 00 00 1F 76");
    CHECK(slice(tag, 10, 300) == built.frames);
    CHECK(std::all_of(tag.begin() + 310, tag.end(), [](std::byte b) { return b == std::byte{0}; }));
}

TEST_CASE("finish_id3v2_tag: version 4 in the header, a size of 128 gives 00 00 01 00, no padding at the minimum", "[id3v2w]") {
    Id3v2Built built;
    built.version = 4;
    built.frames.assign(128, std::byte{0x20});
    const Bytes tag = finish_id3v2_tag(built, 138);
    CHECK(hex(slice(tag, 0, 10)) == "49 44 33 04 00 00 00 00 01 00");
    CHECK(tag.size() == 138);
    CHECK(id3v2_min_size(built) == 138);
    built.frames.clear();
    CHECK(id3v2_min_size(built) == 10);
    CHECK(hex(finish_id3v2_tag(built, 10)) == "49 44 33 04 00 00 00 00 00 00");
}

TEST_CASE("finish_id3v2_tag: a total size below the minimum is Internal, a size field above 2^28 - 1 is LimitExceeded", "[id3v2w]") {
    Id3v2Built built;
    built.frames.assign(20, std::byte{0});
    CHECK(status_of([&] { finish_id3v2_tag(built, 29); }) == AG4_INTERNAL);
    CHECK(status_of([&] { finish_id3v2_tag(built, 30); }) == AG4_OK);
    CHECK(status_of([&] { finish_id3v2_tag(built, (uint64_t{1} << 28) + 10); }) == AG4_LIMIT_EXCEEDED);   // size field 2^28
    CHECK(status_of([&] { finish_id3v2_tag(built, UINT64_MAX); }) == AG4_LIMIT_EXCEEDED);
}

// ---- new frames, the golden bytes

TEST_CASE("id3v2_takes_value: exactly the values the serializer refuses are false (F2)", "[id3v2w]") {
    const std::string cjk = "\xE6\x97\xA5";
    const std::string with_nul = std::string("a") + '\0' + "b";
    for (const uint8_t version : {uint8_t{3}, uint8_t{4}})
        for (const Id3v2Encoding encoding : {Id3v2Encoding::Latin1, Id3v2Encoding::Utf16, Id3v2Encoding::Utf16Be, Id3v2Encoding::Utf8}) {
            Id3v2WriteOptions o;
            o.version = version;
            o.encoding = encoding;
            for (const auto& [field, value] : std::vector<std::pair<Field, std::string>>{
                     {Field::Title, "x"}, {Field::Album, cjk}, {Field::Comment, cjk}, {Field::Lyrics, cjk}, {Field::Track, "1"}, {Field::Track, "1/2"}, {Field::Track, "1/2/3"}, {Field::TrackTotal, "2"},
                     {Field::TrackTotal, "2/3"}, {Field::Disc, "1/2/3"}, {Field::DiscTotal, "2/3"}, {Field::Title, with_nul}, {Field::Title, "\xFF"}, {Field::Rating, "3"}, {Field::Rating, "0"}, {Field::Rating, "255"},
                     {Field::Rating, "256"}, {Field::Rating, "-1"}, {Field::Rating, "3.5"}, {Field::Rating, ""}, {Field::ReplayGainTrack, "-6.50 dB"}, {Field::ReplayGainAlbum, cjk}, {Field::None, "x"}}) {
                EditSet e;
                e.set(field, value);
                const Bytes none;
                const MemorySource src(none);
                const bool writes = status_of([&] { build_id3v2_frames(nullptr, src, e, o); }) == AG4_OK;
                INFO("field " << static_cast<int>(field) << ", value " << value << ", encoding " << static_cast<int>(encoding));
                CHECK(id3v2_takes_value(field, value, nullptr, o) == writes);
            }
        }
    Id3v2WriteOptions latin1;
    latin1.encoding = Id3v2Encoding::Latin1;
    CHECK_FALSE(id3v2_takes_value(Field::Album, cjk, nullptr, latin1));
    CHECK(id3v2_takes_value(Field::Album, "M\xC3\xBCller", nullptr, latin1));
    CHECK_FALSE(id3v2_takes_value(Field::TrackTotal, "2/3", nullptr, Id3v2WriteOptions()));
    CHECK_FALSE(id3v2_takes_value(Field::Track, "1/2/3", nullptr, Id3v2WriteOptions()));
    CHECK(id3v2_takes_value(Field::Track, "1/2", nullptr, Id3v2WriteOptions()));
}

TEST_CASE("new TIT2 \"Hi\": v2.3 UTF-16, v2.4 UTF-8, v2.3 Latin-1 (golden)", "[id3v2w]") {
    Doc d(audio());
    const EditSet e = edits_of({{Field::Title, "Hi"}});
    {
        const Id3v2Built b = build(d, e, 3, Id3v2Encoding::Utf16);
        CHECK(hex(b.frames) == "54 49 54 32 00 00 00 07 00 00 01 FF FE 48 00 69 00");
        CHECK(b.version == 3);
        CHECK(b.warnings.empty());
    }
    {
        const Id3v2Built b = build(d, e, 4, Id3v2Encoding::Utf8);
        CHECK(hex(b.frames) == "54 49 54 32 00 00 00 03 00 00 03 48 69");
        CHECK(b.version == 4);
    }
    {
        const Id3v2Built b = build(d, e, 3, Id3v2Encoding::Latin1);
        CHECK(hex(b.frames) == "54 49 54 32 00 00 00 03 00 00 00 48 69");
    }
    {
        const Id3v2Built b = build(d, e, 4, Id3v2Encoding::Utf16Be);
        CHECK(hex(b.frames) == "54 49 54 32 00 00 00 05 00 00 02 00 48 00 69");
    }
    {
        const Id3v2Built b = build(d, e, 4, Id3v2Encoding::Utf16);
        CHECK(hex(b.frames) == "54 49 54 32 00 00 00 07 00 00 01 FF FE 48 00 69 00");
    }
}

TEST_CASE("new frames: the size of a v2.3 frame is a plain number, that of a v2.4 frame is synchsafe", "[id3v2w]") {
    Doc d(audio());
    const EditSet e = edits_of({{Field::Title, std::string(200, 'a').c_str()}});   // 1 + 200 bytes with Latin-1
    const Id3v2Built v3 = build(d, e, 3, Id3v2Encoding::Latin1);
    CHECK(hex(slice(v3.frames, 4, 4)) == "00 00 00 C9");
    const Id3v2Built v4 = build(d, e, 4, Id3v2Encoding::Latin1);
    CHECK(hex(slice(v4.frames, 4, 4)) == "00 00 01 49");   // 201 = 1 * 128 + 73
}

TEST_CASE("new frames: the order of the edits, one frame per field", "[id3v2w]") {
    Doc d(audio());
    EditSet e;
    e.set(Field::Artist, "A");
    e.set(Field::Title, "T");
    e.set(Field::Album, "L");
    const Id3v2Built b = build(d, e, 4, Id3v2Encoding::Latin1);
    CHECK(hex(b.frames) == "54 50 45 31 00 00 00 02 00 00 00 41 "
                           "54 49 54 32 00 00 00 02 00 00 00 54 "
                           "54 41 4C 42 00 00 00 02 00 00 00 4C");
}

TEST_CASE("new COMM and USLT frames: the language XXX, an empty description, the text without a terminator (golden)", "[id3v2w]") {
    Doc d(audio());
    {
        const Id3v2Built b = build(d, edits_of({{Field::Comment, "Hello"}}), 3, Id3v2Encoding::Latin1);
        CHECK(hex(b.frames) == "43 4F 4D 4D 00 00 00 0A 00 00 00 58 58 58 00 48 65 6C 6C 6F");
    }
    {
        const Id3v2Built b = build(d, edits_of({{Field::Lyrics, "Hi"}}), 4, Id3v2Encoding::Utf16);
        CHECK(hex(b.frames) == "55 53 4C 54 00 00 00 0E 00 00 01 58 58 58 FF FE 00 00 FF FE 48 00 69 00");
    }
    {
        const Id3v2Built b = build(d, edits_of({{Field::Comment, "Hi"}}), 4, Id3v2Encoding::Utf8);
        CHECK(hex(b.frames) == "43 4F 4D 4D 00 00 00 07 00 00 03 58 58 58 00 48 69");
    }
}

TEST_CASE("new frames: an empty string stays a frame with an empty text", "[id3v2w]") {
    Doc d(audio());
    CHECK(hex(build(d, edits_of({{Field::Title, ""}}), 3, Id3v2Encoding::Utf16).frames) == "54 49 54 32 00 00 00 03 00 00 01 FF FE");
    CHECK(hex(build(d, edits_of({{Field::Title, ""}}), 4, Id3v2Encoding::Utf8).frames) == "54 49 54 32 00 00 00 01 00 00 03");
    CHECK(hex(build(d, edits_of({{Field::Title, ""}}), 3, Id3v2Encoding::Latin1).frames) == "54 49 54 32 00 00 00 01 00 00 00");
}

TEST_CASE("new frames: non-ASCII text in every encoding, as the encodings define it", "[id3v2w]") {
    Doc d(audio());
    const EditSet e = edits_of({{Field::Title, "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x8E\xB5"}});   // A, e acute, euro sign, U+1F3B5 (a surrogate pair)
    CHECK(hex(build(d, e, 3, Id3v2Encoding::Utf16).frames) ==
          "54 49 54 32 00 00 00 0D 00 00 01 FF FE 41 00 E9 00 AC 20 3C D8 B5 DF");
    CHECK(hex(build(d, e, 4, Id3v2Encoding::Utf16Be).frames) == "54 49 54 32 00 00 00 0B 00 00 02 00 41 00 E9 20 AC D8 3C DF B5");
    CHECK(hex(build(d, e, 4, Id3v2Encoding::Utf8).frames) == "54 49 54 32 00 00 00 0B 00 00 03 41 C3 A9 E2 82 AC F0 9F 8E B5");
    // Latin-1 holds U+00E9 but not the euro sign
    CHECK(hex(build(d, edits_of({{Field::Title, "A\xC3\xA9"}}), 3, Id3v2Encoding::Latin1).frames) == "54 49 54 32 00 00 00 03 00 00 00 41 E9");
}

TEST_CASE("Latin-1 with a character above U+00FF is ValueNotRepresentable, invalid UTF-8 and a NUL too", "[id3v2w]") {
    Doc d(audio());
    std::string message;
    CHECK(status_of([&] { build(d, edits_of({{Field::Title, "\xC4\x80"}}), 3, Id3v2Encoding::Latin1); }, &message) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { build(d, edits_of({{Field::Title, "\xE2\x82\xAC"}}), 3, Id3v2Encoding::Latin1); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { build(d, edits_of({{Field::Title, "\xFF\xFE"}}), 4, Id3v2Encoding::Utf8); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { build(d, edits_of({{Field::Title, "\xED\xA0\x80"}}), 4, Id3v2Encoding::Utf16); }) == AG4_VALUE_NOT_REPRESENTABLE);   // a surrogate
    EditSet nul;
    nul.set(Field::Title, std::string("a\0b", 3));
    CHECK(status_of([&] { build(d, nul, 4, Id3v2Encoding::Utf8); }) == AG4_VALUE_NOT_REPRESENTABLE);
    // the same values are fine in an encoding that holds them
    CHECK(status_of([&] { build(d, edits_of({{Field::Title, "\xC4\x80"}}), 3, Id3v2Encoding::Utf16); }) == AG4_OK);
}

TEST_CASE("Field::None is an invalid argument", "[id3v2w]") {
    Doc d(audio());
    EditSet none;
    none.set(Field::None, "x");
    CHECK(status_of([&] { build(d, none); }) == AG4_INVALID_ARGUMENT);
}

// ---- existing tags: unchanged frames are the exact bytes of the file

namespace {
Bytes apic_body() {
    Bytes b = ib::b({0});
    ib::put(b, ib::text("image/png"));
    ib::put(b, ib::b({0, 3, 0, 0x89, 0x50, 0x4E, 0x47, 0xFF, 0xFE, 0x00}));   // type 3, empty description, data
    return b;
}
Bytes txxx_body(const std::string& desc, const std::string& value) {
    Bytes b = ib::b({0});
    ib::put(b, ib::text(desc));
    b.push_back(std::byte{0});
    ib::put(b, ib::text(value));
    return b;
}
}  // namespace

TEST_CASE("a changed field replaces its frame in place, every other frame is the exact bytes of the file", "[id3v2w]") {
    for (int version : {3, 4}) {
        INFO("version " << version);
        const Bytes f_title = ib::frame("TIT2", latin1_body("Old"), 0, version);
        const Bytes f_artist = ib::frame("TPE1", latin1_body("Artist"), 0x2000, version);   // flags are kept as they are
        const Bytes f_pic = ib::frame("APIC", apic_body(), 0, version);
        const Bytes f_txxx = ib::frame("TXXX", txxx_body("MY", "value"), 0, version);
        const Bytes f_opaque = ib::frame("PRIV", ib::b({'o', 'w', 'n', 0, 1, 2, 3}), 0, version);
        Doc d(file_of(version, cat({f_title, f_artist, f_pic, f_txxx, f_opaque})));
        const Id3v2Built b = build(d, edits_of({{Field::Title, "New"}}), 4, Id3v2Encoding::Latin1);
        CHECK(b.version == version);
        const Bytes expect = cat({ib::frame("TIT2", latin1_body("New"), 0, version), f_artist, f_pic, f_txxx, f_opaque});
        CHECK(hex(b.frames) == hex(expect));
        // the unchanged frames are slices of the file
        const Bytes file = d.stream.data;
        CHECK(slice(b.frames, 14, f_artist.size()) == slice(file, 10 + f_title.size(), f_artist.size()));
    }
}

TEST_CASE("no edit gives all frames back unchanged", "[id3v2w]") {
    const Bytes body = cat({tit2("A"), ib::frame("TPE1", latin1_body("B")), ib::frame("APIC", apic_body(), 0, 3)});
    Doc d(file_of(3, body, 0, 100));
    const Id3v2Built b = build(d, EditSet{});
    CHECK(hex(b.frames) == hex(body));
    CHECK(b.warnings.empty());
}

TEST_CASE("a field with several candidate frames: the first in file order changes, the others stay (Decision 7)", "[id3v2w]") {
    const Bytes first = ib::frame("TIT2", latin1_body("one"), 0, 3);
    const Bytes second = ib::frame("TIT2", latin1_body("two"), 0, 3);
    const Bytes other = ib::frame("TPE1", latin1_body("x"), 0, 3);
    Doc d(file_of(3, cat({first, other, second})));
    const Id3v2Built b = build(d, edits_of({{Field::Title, "NEW"}}), 3, Id3v2Encoding::Latin1);
    CHECK(hex(b.frames) == hex(cat({ib::frame("TIT2", latin1_body("NEW"), 0, 3), other, second})));
}

TEST_CASE("a removal drops the frame, and every other frame the field is read from", "[id3v2w]") {
    const Bytes a = ib::frame("TIT2", latin1_body("one"), 0, 3);
    const Bytes keep = ib::frame("TPE1", latin1_body("x"), 0, 3);
    const Bytes c = ib::frame("TIT2", latin1_body("two"), 0, 3);
    Doc d(file_of(3, cat({a, keep, c})));
    EditSet e;
    e.remove(Field::Title);
    const Id3v2Built b = build(d, e);
    CHECK(hex(b.frames) == hex(keep));
    // removing a field that is not there changes nothing
    EditSet none;
    none.remove(Field::Album);
    CHECK(hex(build(d, none).frames) == hex(cat({a, keep, c})));
    // removing the last field leaves no frame: an empty tag
    Doc one(file_of(3, a));
    EditSet r;
    r.remove(Field::Title);
    const Id3v2Built empty = build(one, r);
    CHECK(empty.frames.empty());
    CHECK(hex(finish_id3v2_tag(empty, 16)) == "49 44 33 03 00 00 00 00 00 06 00 00 00 00 00 00");
}

TEST_CASE("Comment: the COMM frame without a description changes, one with a description (an application's value) stays", "[id3v2w]") {
    Bytes described = ib::b({0, 'e', 'n', 'g'});
    ib::put(described, ib::text("iTunNORM"));
    described.push_back(std::byte{0});
    ib::put(described, ib::text(" 00000000"));
    Bytes plain = ib::b({0, 'd', 'e', 'u', 0});
    ib::put(plain, ib::text("alt"));
    const Bytes f_desc = ib::frame("COMM", described, 0, 3);
    const Bytes f_plain = ib::frame("COMM", plain, 0, 3);
    Doc d(file_of(3, cat({f_desc, f_plain})));
    const Id3v2Built b = build(d, edits_of({{Field::Comment, "neu"}}), 3, Id3v2Encoding::Latin1);
    Bytes want_body = ib::b({0, 'd', 'e', 'u', 0});   // the language of the old frame stays
    ib::put(want_body, ib::text("neu"));
    CHECK(hex(b.frames) == hex(cat({f_desc, ib::frame("COMM", want_body, 0, 3)})));
    // a removal drops the plain comment only
    EditSet r;
    r.remove(Field::Comment);
    CHECK(hex(build(d, r).frames) == hex(f_desc));
    // with only a described comment, a new plain one is appended
    Doc only_desc(file_of(3, f_desc));
    const Id3v2Built n = build(only_desc, edits_of({{Field::Comment, "x"}}), 3, Id3v2Encoding::Latin1);
    CHECK(hex(n.frames) == hex(cat({f_desc, ib::frame("COMM", ib::b({0, 'X', 'X', 'X', 0, 'x'}), 0, 3)})));
}

TEST_CASE("Lyrics: the USLT frame keeps its language and its description, a removal drops every USLT", "[id3v2w]") {
    Bytes body = ib::b({0, 'e', 'n', 'g'});
    ib::put(body, ib::text("Lyrics"));
    body.push_back(std::byte{0});
    ib::put(body, ib::text("old words"));
    const Bytes f = ib::frame("USLT", body, 0, 4);
    Doc d(file_of(4, f));
    const Id3v2Built b = build(d, edits_of({{Field::Lyrics, "new"}}), 4, Id3v2Encoding::Utf8);
    Bytes want = ib::b({3, 'e', 'n', 'g'});
    ib::put(want, ib::text("Lyrics"));
    want.push_back(std::byte{0});
    ib::put(want, ib::text("new"));
    CHECK(hex(b.frames) == hex(ib::frame("USLT", want, 0, 4)));
    EditSet r;
    r.remove(Field::Lyrics);
    CHECK(build(d, r).frames.empty());
}

TEST_CASE("Encoder: a removal drops TSSE and TENC (the read map takes the encoder from both), a new value is TSSE", "[id3v2w]") {
    const Bytes tsse = ib::frame("TSSE", latin1_body("soft"), 0, 3);
    const Bytes tenc = ib::frame("TENC", latin1_body("person"), 0, 3);
    const Bytes keep = ib::frame("TIT2", latin1_body("t"), 0, 3);
    Doc d(file_of(3, cat({tsse, keep, tenc})));
    EditSet r;
    r.remove(Field::Encoder);
    CHECK(hex(build(d, r).frames) == hex(keep));
    Doc only_tenc(file_of(3, tenc));
    CHECK(hex(build(only_tenc, edits_of({{Field::Encoder, "e"}}), 3, Id3v2Encoding::Latin1).frames) ==
          hex(cat({tenc, ib::frame("TSSE", latin1_body("e"), 0, 3)})));
}

TEST_CASE("Track and TrackTotal: each keeps the other part of the old value (Decision 8)", "[id3v2w]") {
    Doc d(file_of(3, ib::frame("TRCK", latin1_body("3/12"), 0, 3)));
    const auto trck = [&](const EditSet& e) { return build(d, e, 3, Id3v2Encoding::Latin1).frames; };
    CHECK(hex(trck(edits_of({{Field::Track, "5"}}))) == hex(ib::frame("TRCK", latin1_body("5/12"), 0, 3)));
    CHECK(hex(trck(edits_of({{Field::TrackTotal, "20"}}))) == hex(ib::frame("TRCK", latin1_body("3/20"), 0, 3)));
    CHECK(hex(trck(edits_of({{Field::Track, "7"}, {Field::TrackTotal, "9"}}))) == hex(ib::frame("TRCK", latin1_body("7/9"), 0, 3)));
    EditSet no_total;
    no_total.remove(Field::TrackTotal);
    CHECK(hex(trck(no_total)) == hex(ib::frame("TRCK", latin1_body("3"), 0, 3)));
    EditSet no_track;
    no_track.remove(Field::Track);
    CHECK(hex(trck(no_track)) == hex(ib::frame("TRCK", latin1_body("/12"), 0, 3)));
    EditSet none;
    none.remove(Field::Track);
    none.remove(Field::TrackTotal);
    CHECK(trck(none).empty());
    // an old value without a total
    Doc plain(file_of(3, ib::frame("TRCK", latin1_body("3"), 0, 3)));
    CHECK(hex(build(plain, edits_of({{Field::Track, "4"}}), 3, Id3v2Encoding::Latin1).frames) == hex(ib::frame("TRCK", latin1_body("4"), 0, 3)));
    CHECK(hex(build(plain, edits_of({{Field::TrackTotal, "8"}}), 3, Id3v2Encoding::Latin1).frames) == hex(ib::frame("TRCK", latin1_body("3/8"), 0, 3)));
    // no old frame at all
    Doc fresh(audio());
    CHECK(hex(build(fresh, edits_of({{Field::Track, "5"}}), 3, Id3v2Encoding::Latin1).frames) == hex(ib::frame("TRCK", latin1_body("5"), 0, 3)));
    CHECK(hex(build(fresh, edits_of({{Field::TrackTotal, "20"}}), 3, Id3v2Encoding::Latin1).frames) == hex(ib::frame("TRCK", latin1_body("/20"), 0, 3)));
    CHECK(hex(build(fresh, edits_of({{Field::Track, "5"}, {Field::TrackTotal, "20"}}), 3, Id3v2Encoding::Latin1).frames) ==
          hex(ib::frame("TRCK", latin1_body("5/20"), 0, 3)));
}

TEST_CASE("Disc and DiscTotal work the same way on TPOS, and the track edit does not touch it", "[id3v2w]") {
    Doc d(file_of(4, cat({ib::frame("TPOS", utf8_body("1/2"), 0, 4), ib::frame("TRCK", utf8_body("3/12"), 0, 4)})));
    const Id3v2Built b = build(d, edits_of({{Field::DiscTotal, "3"}, {Field::Track, "4"}}), 4, Id3v2Encoding::Utf8);
    CHECK(hex(b.frames) == hex(cat({ib::frame("TPOS", utf8_body("1/3"), 0, 4), ib::frame("TRCK", utf8_body("4/12"), 0, 4)})));
}

TEST_CASE("Year and Date: v2.3 writes TYER, TDAT and TIME, v2.4 writes TDRC; a stale frame of the other version is dropped", "[id3v2w]") {
    Doc none(audio());
    std::string message;
    {
        const Id3v2Built b = build(none, edits_of({{Field::Date, "2020-05-03"}}), 3, Id3v2Encoding::Latin1);
        CHECK(hex(b.frames) == hex(cat({ib::frame("TYER", latin1_body("2020"), 0, 3), ib::frame("TDAT", latin1_body("0305"), 0, 3)})));   // DDMM (ID3v2.3.0 4.2.1)
        CHECK(b.warnings.empty());
    }
    {
        const Id3v2Built b = build(none, edits_of({{Field::Year, "2020"}}), 3, Id3v2Encoding::Latin1);
        CHECK(hex(b.frames) == hex(ib::frame("TYER", latin1_body("2020"), 0, 3)));
        CHECK(b.warnings.empty());
    }
    {
        const Id3v2Built b = build(none, edits_of({{Field::Date, "2020-05-03"}}), 4, Id3v2Encoding::Utf8);
        CHECK(hex(b.frames) == hex(ib::frame("TDRC", utf8_body("2020-05-03"), 0, 4)));
        CHECK(b.warnings.empty());
    }
    // a v2.3 tag with a TDRC (a v2.4 frame): the new TYER replaces the old date, the TDRC would otherwise still be read as the date
    Doc stale(file_of(3, cat({ib::frame("TDRC", latin1_body("1999-01-01"), 0, 3), ib::frame("TIT2", latin1_body("t"), 0, 3)})));
    const Id3v2Built b = build(stale, edits_of({{Field::Date, "2001"}}), 3, Id3v2Encoding::Latin1);
    CHECK(hex(b.frames) == hex(cat({ib::frame("TIT2", latin1_body("t"), 0, 3), ib::frame("TYER", latin1_body("2001"), 0, 3)})));
    // both edited: Date wins
    const Id3v2Built both = build(none, edits_of({{Field::Year, "1999"}, {Field::Date, "2001-02-03"}}), 4, Id3v2Encoding::Utf8);
    CHECK(hex(both.frames) == hex(ib::frame("TDRC", utf8_body("2001-02-03"), 0, 4)));
    CHECK(!both.warnings.empty());
    // a removal drops both frames
    Doc rm(file_of(3, cat({ib::frame("TYER", latin1_body("1999"), 0, 3), ib::frame("TDRC", latin1_body("1999"), 0, 3)})));
    EditSet r;
    r.remove(Field::Year);
    CHECK(build(rm, r).frames.empty());
}

// ---- version and encoding

TEST_CASE("an existing v2.3 tag stays v2.3 although the configuration says 4, an existing v2.4 tag stays v2.4", "[id3v2w]") {
    Doc v3(file_of(3, tit2("a")));
    const Id3v2Built b3 = build(v3, edits_of({{Field::Artist, "Z"}}), 4, Id3v2Encoding::Utf8);
    CHECK(b3.version == 3);
    // the new frame is a v2.3 frame: plain size, and UTF-8 is not an encoding of v2.3: UTF-16 is used instead (with a warning)
    CHECK(hex(slice(b3.frames, 12, 15)) == "54 50 45 31 00 00 00 05 00 00 01 FF FE 5A 00");
    CHECK(mentions(b3.warnings, "UTF-8"));
    Doc v4(file_of(4, ib::frame("TIT2", latin1_body("a"), 0, 4)));
    const Id3v2Built b4 = build(v4, edits_of({{Field::Artist, "Z"}}), 3, Id3v2Encoding::Latin1);
    CHECK(b4.version == 4);
    CHECK(hex(slice(b4.frames, 12, 12)) == "54 50 45 31 00 00 00 02 00 00 00 5A");
}

TEST_CASE("a new tag gets the configured version and encoding", "[id3v2w]") {
    Doc d(audio());
    const Id3v2Built b = build(d, edits_of({{Field::Title, "x"}}), 4, Id3v2Encoding::Utf16Be);
    CHECK(b.version == 4);
    CHECK(hex(b.frames) == "54 49 54 32 00 00 00 03 00 00 02 00 78");
    CHECK(build(d, edits_of({{Field::Title, "x"}}), 3, Id3v2Encoding::Utf16).version == 3);
}

TEST_CASE("a v2.3 tag with UTF-16BE or UTF-8 configured gets UTF-16 with a BOM", "[id3v2w]") {
    Doc d(audio());
    const Id3v2Built b = build(d, edits_of({{Field::Title, "x"}}), 3, Id3v2Encoding::Utf16Be);
    CHECK(hex(b.frames) == "54 49 54 32 00 00 00 05 00 00 01 FF FE 78 00");
}

// ---- existing tags that are normalised

TEST_CASE("an extended header and a footer are dropped (v2.3 and v2.4)", "[id3v2w]") {
    const Bytes f1 = ib::frame("TIT2", latin1_body("a"), 0, 3);
    // v2.3: extended header = size 6 (not counting itself), flags 2 bytes, padding size 4 bytes
    const Bytes ext3 = ib::b({0, 0, 0, 6, 0, 0, 0, 0, 0, 0});
    Doc d3(file_of(3, cat({ext3, f1}), 0x40));
    REQUIRE(d3.model().tags.size() >= 1);
    CHECK(hex(build(d3, EditSet{}).frames) == hex(f1));
    // v2.4: size 6 including itself (synchsafe), one flag byte count (1), the flag byte; a footer 3DI
    const Bytes f4 = ib::frame("TIT2", latin1_body("a"), 0, 4);
    const Bytes ext4 = ib::b({0, 0, 0, 6, 1, 0});
    const Bytes footer = cat({ib::text("3DI"), ib::b({4, 0, 0x50}), ib::synchsafe(static_cast<uint32_t>(ext4.size() + f4.size()))});
    Doc d4(file_of(4, cat({ext4, f4}), 0x50, 0, footer));
    CHECK(hex(build(d4, edits_of({{Field::Artist, "b"}}), 4, Id3v2Encoding::Latin1).frames) ==
          hex(cat({f4, ib::frame("TPE1", latin1_body("b"), 0, 4)})));
}

TEST_CASE("a v2.2 tag is normalised: TT2 becomes TIT2, PIC becomes APIC with the MIME type of the format, the rest is renamed", "[id3v2w]") {
    const Bytes tt2 = ib::frame22("TT2", latin1_body("Hi"));
    const Bytes tp1 = ib::frame22("TP1", latin1_body("Artist"));
    // PIC: encoding, the image format "PNG", the picture type, the description with its terminator, the data
    Bytes pic = ib::b({0, 'P', 'N', 'G', 3, 0});
    ib::put(pic, ib::b({1, 2, 3, 4}));
    const Bytes pic_frame = ib::frame22("PIC", pic);
    const Bytes com = ib::frame22("COM", ib::b({0, 'e', 'n', 'g', 0, 'c'}));
    Doc d(file_of(2, cat({tt2, tp1, pic_frame, com})));
    const Id3v2Built b = build(d, EditSet{}, 3, Id3v2Encoding::Utf16);
    Bytes apic = ib::b({0});
    ib::put(apic, ib::text("image/png"));
    ib::put(apic, ib::b({0, 3, 0, 1, 2, 3, 4}));
    CHECK(b.version == 3);
    CHECK(hex(b.frames) == hex(cat({ib::frame("TIT2", latin1_body("Hi"), 0, 3), ib::frame("TPE1", latin1_body("Artist"), 0, 3),
                                    ib::frame("APIC", apic, 0, 3), ib::frame("COMM", ib::b({0, 'e', 'n', 'g', 0, 'c'}), 0, 3)})));
    CHECK(b.warnings.empty());
    // the same in v2.4, with an edit on the renamed frame: it changes in its place
    const Id3v2Built b4 = build(d, edits_of({{Field::Title, "New"}}), 4, Id3v2Encoding::Utf8);
    CHECK(b4.version == 4);
    CHECK(hex(slice(b4.frames, 0, 14)) == "54 49 54 32 00 00 00 04 00 00 03 4E 65 77");
    CHECK(hex(slice(b4.frames, 14, 8)) == "54 50 45 31 00 00 00 07");   // the frame behind it follows, with a synchsafe size
}

TEST_CASE("a v2.2 PIC with the format JPG, GIF, BMP, a lower case one and an unknown one (image/ and the lower case name)", "[id3v2w]") {
    const auto apic_for = [&](const char* fmt) {
        Bytes pic = ib::b({0});
        ib::put(pic, ib::text(fmt));
        ib::put(pic, ib::b({0, 0, 9}));
        Doc d(file_of(2, ib::frame22("PIC", pic)));
        return build(d, EditSet{}, 3, Id3v2Encoding::Utf16).frames;
    };
    const auto expect = [&](const char* mime) {
        Bytes apic = ib::b({0});
        ib::put(apic, ib::text(mime));
        ib::put(apic, ib::b({0, 0, 0, 9}));
        return hex(ib::frame("APIC", apic, 0, 3));
    };
    CHECK(hex(apic_for("JPG")) == expect("image/jpeg"));
    CHECK(hex(apic_for("GIF")) == expect("image/gif"));
    CHECK(hex(apic_for("BMP")) == expect("image/bmp"));
    CHECK(hex(apic_for("jpg")) == expect("image/jpeg"));
    CHECK(hex(apic_for("Png")) == expect("image/png"));
    CHECK(hex(apic_for("TIF")) == expect("image/tif"));   // a format the table does not name: "image/" and the name in lower case
    CHECK(hex(apic_for("-->")) == expect("-->"));         // a linked picture
}

TEST_CASE("a v2.2 tag: a frame without an equivalent is dropped with a warning that names it", "[id3v2w]") {
    const Bytes tt2 = ib::frame22("TT2", latin1_body("Hi"));
    const Bytes xyz = ib::frame22("XYZ", ib::b({1, 2, 3}));
    const Bytes tda = ib::frame22("TDA", latin1_body("0305"));
    const Bytes tye = ib::frame22("TYE", latin1_body("2020"));
    Doc d(file_of(2, cat({xyz, tt2, tda, tye})));
    const Id3v2Built v3 = build(d, EditSet{}, 3, Id3v2Encoding::Utf16);
    CHECK(hex(v3.frames) == hex(cat({ib::frame("TIT2", latin1_body("Hi"), 0, 3), ib::frame("TDAT", latin1_body("0305"), 0, 3),
                                     ib::frame("TYER", latin1_body("2020"), 0, 3)})));
    REQUIRE(v3.warnings.size() == 1);
    CHECK(v3.warnings[0].find("XYZ") != std::string::npos);
    // v2.4 has no TDAT (the day and month): dropped with a warning; TYE becomes TDRC
    const Id3v2Built v4 = build(d, EditSet{}, 4, Id3v2Encoding::Utf8);
    CHECK(hex(v4.frames) == hex(cat({ib::frame("TIT2", latin1_body("Hi"), 0, 4), ib::frame("TDRC", latin1_body("2020"), 0, 4)})));
    CHECK(mentions(v4.warnings, "XYZ"));
    CHECK(mentions(v4.warnings, "TDA"));
}

TEST_CASE("a v2.3 tag with a v2.2 frame ID padded with a zero byte: the frame gets its v2.3 ID", "[id3v2w]") {
    Bytes f = ib::text("TT2");
    f.push_back(std::byte{0});
    ib::put(f, ib::b({0, 0, 0, 3, 0, 0}));
    ib::put(f, latin1_body("Hi"));
    Doc d(file_of(3, f));
    CHECK(hex(build(d, EditSet{}).frames) == hex(ib::frame("TIT2", latin1_body("Hi"), 0, 3)));
}

TEST_CASE("a tag-wide unsynchronisation is undone and not set again (v2.3)", "[id3v2w]") {
    // a frame whose size field holds FF (255 bytes of data) and a frame whose data holds FF E0 and FF 00 and ends with FF
    Bytes big = ib::b({0});
    big.resize(255, std::byte{'a'});
    const Bytes f_big = ib::frame("TXXX", big, 0, 3);
    const Bytes f_ff = ib::frame("PRIV", ib::b({'o', 0, 0xFF, 0xE0, 0xFF, 0x00, 0x41, 0xFF}), 0, 3);
    const Bytes f_title = ib::frame("TIT2", latin1_body("Old"), 0, 3);
    const Bytes body = cat({f_big, f_ff, f_title});
    const Bytes stuffed = unsync(body);
    REQUIRE(stuffed.size() > body.size());
    Doc d(cat({ib::tag_bytes(3, 0x80, stuffed), audio()}));
    REQUIRE(d.model().tags.size() >= 1);
    CHECK(hex(build(d, EditSet{}).frames) == hex(body));
    const Id3v2Built b = build(d, edits_of({{Field::Title, "New"}}), 3, Id3v2Encoding::Latin1);
    CHECK(hex(b.frames) == hex(cat({f_big, f_ff, ib::frame("TIT2", latin1_body("New"), 0, 3)})));
    // the tag that is written has no flags
    CHECK(finish_id3v2_tag(b, id3v2_min_size(b))[5] == std::byte{0});
}

TEST_CASE("a v2.4 tag with the unsynchronisation flag of the whole tag: the data are resynchronised and the frame flag is cleared", "[id3v2w]") {
    // the data hold FF 00 E0 (unsynchronised FF E0)
    const Bytes data = ib::b({'o', 0, 0xFF, 0xE0, 0x41});
    const Bytes stuffed = unsync(data);
    REQUIRE(stuffed.size() == data.size() + 1);
    const Bytes f = ib::frame("PRIV", stuffed, 0x0002, 4);   // the frame flag is set too
    Doc d(cat({ib::tag_bytes(4, 0x80, f), audio()}));
    const Id3v2Built b = build(d, EditSet{});
    CHECK(hex(b.frames) == hex(ib::frame("PRIV", data, 0, 4)));
}

TEST_CASE("a v2.4 frame size written as a plain number (old iTunes) is written as a synchsafe number", "[id3v2w]") {
    Bytes f = ib::text("TIT2");
    ib::put(f, ib::b({0, 0, 0, 200, 0, 0}));   // 200 as a plain number: not a synchsafe number (0xC8 >= 0x80)
    Bytes body = ib::b({3});
    body.resize(200, std::byte{'a'});
    ib::put(f, body);
    Doc d(file_of(4, f));
    REQUIRE(d.model().tags[0].items.size() == 1);
    const Id3v2Built b = build(d, EditSet{});
    CHECK(hex(slice(b.frames, 0, 10)) == "54 49 54 32 00 00 01 48 00 00");
    CHECK(slice(b.frames, 10, 200) == body);
    CHECK(mentions(b.warnings, "TIT2"));
}

TEST_CASE("a damaged tag is Unsupported, and so is a v2.2 tag with the compression flag", "[id3v2w]") {
    const Bytes good = tit2("a");
    Bytes bad = ib::frame("TIT2", latin1_body("b"), 0, 3);
    bad[6] = std::byte{1};   // a size of 256: the frame runs past the end of the tag
    Doc d(file_of(3, cat({good, bad})));
    REQUIRE(d.model().tags[0].damaged);
    REQUIRE_FALSE(d.model().tags[0].invalid_tail.has_value());
    std::string message;
    CHECK(status_of([&] { build(d, edits_of({{Field::Title, "x"}})); }, &message) == AG4_UNSUPPORTED);
    CHECK(status_of([&] { build(d, EditSet{}); }) == AG4_UNSUPPORTED);
    Doc c(file_of(2, ib::frame22("TT2", latin1_body("a")), 0x40));
    CHECK(status_of([&] { build(c, edits_of({{Field::Title, "x"}})); }) == AG4_UNSUPPORTED);
}

// Found by the roundtrip over real files (M3 Task 10): 31 of 2,000 files have frames followed by "MP3ext V3.3.19(unicode) " repeated where the padding
// belongs.  The frames before it are kept, the filler is dropped and said so; a rest that holds anything that looks like a frame is refused.
Bytes mp3ext_filler(size_t n) {
    Bytes b;
    const std::string unit = "MP3ext V3.3.19(unicode) ";
    for (size_t i = 0; i < n; ++i) b.push_back(static_cast<std::byte>(unit[i % unit.size()]));
    return b;
}

TEST_CASE("filler text after the frames is dropped, the frames before it are kept", "[id3v2w]") {
    for (const int version : {3, 4}) {
        for (const size_t filler : {size_t{13}, size_t{112}, size_t{1740}}) {
            const Bytes frames = cat({tit2("a", version), ib::frame("TPE1", latin1_body("b"), 0, version)});
            Doc d(file_of(version, cat({frames, mp3ext_filler(filler)})));
            REQUIRE(d.model().tags[0].damaged);
            REQUIRE(d.model().tags[0].invalid_tail.has_value());
            const Id3v2Built b = build(d, edits_of({{Field::Artist, "z"}}), static_cast<uint8_t>(version), Id3v2Encoding::Latin1);
            CHECK(hex(b.frames) == hex(cat({tit2("a", version), ib::frame("TPE1", latin1_body("z"), 0, version)})));
            CHECK(mentions(b.warnings, "bytes behind the last frame"));
            CHECK(mentions(b.warnings, "were dropped"));
            // without edits, too
            const Id3v2Built same = build(d, EditSet{}, static_cast<uint8_t>(version), Id3v2Encoding::Latin1);
            CHECK(hex(same.frames) == hex(frames));
        }
    }
}

TEST_CASE("a rest that holds something that looks like a frame is not dropped", "[id3v2w]") {
    for (const int version : {3, 4}) {
        const Bytes hidden = ib::frame("TALB", latin1_body("hidden"), 0, version);
        Doc d(file_of(version, cat({tit2("a", version), mp3ext_filler(30), hidden})));
        REQUIRE(d.model().tags[0].invalid_tail.has_value());
        CHECK(status_of([&] { build(d, edits_of({{Field::Artist, "z"}}), static_cast<uint8_t>(version)); }) == AG4_UNSUPPORTED);
        // the same filler without the frame behind it is fine
        Doc e(file_of(version, cat({tit2("a", version), mp3ext_filler(30)})));
        CHECK(status_of([&] { build(e, edits_of({{Field::Artist, "z"}}), static_cast<uint8_t>(version)); }) == AG4_OK);
    }
}

TEST_CASE("only the primary tag is looked at: an ID3v2 tag that is not at the start is not the primary one", "[id3v2w]") {
    Doc d(file_of(3, tit2("a")));
    FileModel moved = d.model();
    moved.tags[0].position = TagPosition::End;
    const MemorySource src = d.source();
    const Id3v2Built b = build_id3v2_frames(moved, src, edits_of({{Field::Artist, "z"}}), Id3v2WriteOptions{4, Id3v2Encoding::Utf8, 0});
    CHECK(b.version == 4);
    CHECK(hex(b.frames) == hex(ib::frame("TPE1", utf8_body("z"), 0, 4)));
}

TEST_CASE("the frames of a given tag instance: the id3 chunk of a WAV file", "[id3v2w]") {
    namespace rb = testsupport::riffb;
    const Bytes tpe1 = ib::frame("TPE1", latin1_body("Artist"), 0, 4);
    // a v2.4 tag, so that the version of the tag (not options.version 3) must come out
    const Bytes wav = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16),
                                                rb::Chunk{"id3 ", ib::tag_bytes(4, 0, cat({tit2("Old", 4), tpe1}), 0, {}), {}},
                                                rb::Chunk{"data", Bytes(400), {}}});
    Doc d(wav, "wav");
    const TagInstance* inst = nullptr;
    for (const TagInstance& t : d.model().tags)
        if (t.type == TagType::Id3v2InContainer) inst = &t;
    REQUIRE(inst != nullptr);
    CHECK(inst->position == TagPosition::Inside);
    CHECK(inst->range.offset > 0);

    const MemorySource src = d.source();
    const Id3v2WriteOptions options{3, Id3v2Encoding::Latin1, 4096};
    const Id3v2Built built = build_id3v2_frames(inst, src, edits_of({{Field::Title, "New"}}), options);
    CHECK(built.version == 4);
    CHECK(hex(built.frames) == hex(cat({ib::frame("TIT2", latin1_body("New"), 0, 4), tpe1})));

    // the overload without an instance builds a new tag
    const Id3v2Built fresh = build_id3v2_frames(static_cast<const TagInstance*>(nullptr), src, edits_of({{Field::Title, "New"}}), options);
    CHECK(fresh.version == 3);
    CHECK(hex(fresh.frames) == hex(ib::frame("TIT2", latin1_body("New"), 0, 3)));

    // the old overload still looks only at a tag at the start: the chunk's tag is no primary
    const Id3v2Built old = build_id3v2_frames(d.model(), src, edits_of({{Field::Title, "New"}}), options);
    CHECK(old.version == 3);
    CHECK(hex(old.frames) == hex(ib::frame("TIT2", latin1_body("New"), 0, 3)));
}

// ---- rules decided during Task 2 (design spec, "Rules decided during Task 2")

TEST_CASE("Track and Disc with a slash set both parts, the old total is not kept (rule 4)", "[id3v2w]") {
    Doc d(file_of(3, cat({ib::frame("TRCK", latin1_body("3/10"), 0, 3), ib::frame("TPOS", latin1_body("1/2"), 0, 3)})));
    const auto trck = [&](Field f, const char* v) { return hex(build(d, edits_of({{f, v}}), 3, Id3v2Encoding::Latin1).frames); };
    const Bytes tpos = ib::frame("TPOS", latin1_body("1/2"), 0, 3);
    const Bytes trck_old = ib::frame("TRCK", latin1_body("3/10"), 0, 3);
    const auto want = [&](const char* v) { return hex(cat({ib::frame("TRCK", latin1_body(v), 0, 3), tpos})); };
    CHECK(trck(Field::Track, "5/12") == want("5/12"));   // not "5/12/10"
    CHECK(trck(Field::Track, "5/") == want("5"));        // an empty total: the number alone, the old total is gone
    CHECK(trck(Field::Track, "/12") == want("/12"));     // no number, a total
    CHECK(trck(Field::Track, "abc/def") == want("abc/def"));   // text as given
    CHECK(trck(Field::Track, "9999999999/4294967296") == want("9999999999/4294967296"));   // above 2^31: text
    CHECK(trck(Field::Track, "5") == want("5/10"));      // without a slash the old total stays
    // the disc works alike
    const auto disc = hex(build(d, edits_of({{Field::Disc, "2/3"}}), 3, Id3v2Encoding::Latin1).frames);
    CHECK(disc == hex(cat({trck_old, ib::frame("TPOS", latin1_body("2/3"), 0, 3)})));
    // an explicit total next to a number with a slash: the total edit wins
    CHECK(hex(build(d, edits_of({{Field::Track, "5/12"}, {Field::TrackTotal, "7"}}), 3, Id3v2Encoding::Latin1).frames) == want("5/7"));
    // the reader sees the parts as set
    Doc back(reopened(build(d, edits_of({{Field::Track, "5/12"}}), 3, Id3v2Encoding::Latin1)));
    CHECK(field_values(back.model(), Field::Track) == std::vector<std::string>{"5"});
    CHECK(field_values(back.model(), Field::TrackTotal) == std::vector<std::string>{"12"});
}

TEST_CASE("a slash in TrackTotal or DiscTotal, or more than one slash in Track or Disc, is InvalidArgument and names the field", "[id3v2w]") {
    Doc d(audio());
    std::string message;
    for (const auto& [f, v, name] : std::vector<std::tuple<Field, const char*, const char*>>{{Field::TrackTotal, "1/2", "TrackTotal"},
                                                                                             {Field::DiscTotal, "/", "DiscTotal"},
                                                                                             {Field::Track, "5/12/3", "Track"},
                                                                                             {Field::Disc, "//", "Disc"}}) {
        EditSet e;
        e.set(Field::Title, "x");
        e.set(f, v);
        CHECK(status_of([&] { build(d, e); }, &message) == AG4_INVALID_ARGUMENT);
        CHECK(message.find(name) != std::string::npos);
    }
    // a removal and values without a slash are fine
    EditSet ok;
    ok.remove(Field::TrackTotal);
    ok.set(Field::DiscTotal, "4");
    CHECK(status_of([&] { build(d, ok); }) == AG4_OK);
}

TEST_CASE("Year replaces only the year part of TDRC in v2.4, Date replaces the whole value; v2.3 keeps TDAT (rule 5)", "[id3v2w]") {
    const auto tdrc = [&](const char* old, const EditSet& e) {
        Doc d(file_of(4, ib::frame("TDRC", utf8_body(old), 0, 4)));
        return hex(build(d, e, 4, Id3v2Encoding::Utf8).frames);
    };
    const auto want = [&](const char* v) { return hex(ib::frame("TDRC", utf8_body(v), 0, 4)); };
    CHECK(tdrc("2019-01-02", edits_of({{Field::Year, "2020"}})) == want("2020-01-02"));
    CHECK(tdrc("2019-01-02T10:30", edits_of({{Field::Year, "2020"}})) == want("2020-01-02T10:30"));
    CHECK(tdrc("2019", edits_of({{Field::Year, "2020"}})) == want("2020"));
    CHECK(tdrc("2019-01-02", edits_of({{Field::Date, "2020"}})) == want("2020"));              // Date: the whole value
    CHECK(tdrc("c. 1999", edits_of({{Field::Year, "2020"}})) == want("2020"));                 // no digits at the start: the whole value
    CHECK(tdrc("201", edits_of({{Field::Year, "2020"}})) == want("2020"));                     // shorter than a year
    CHECK(tdrc("2019-01-02", edits_of({{Field::Year, "1999"}, {Field::Date, "2001-02-03"}})) == want("2001-02-03"));   // Date wins
    // no old value: the year alone
    Doc none(audio());
    CHECK(hex(build(none, edits_of({{Field::Year, "2020"}}), 4, Id3v2Encoding::Utf8).frames) == want("2020"));
    // v2.3: TYER changes, TDAT stays
    const Bytes tyer = ib::frame("TYER", latin1_body("2019"), 0, 3);
    const Bytes tdat = ib::frame("TDAT", latin1_body("0102"), 0, 3);
    Doc v3(file_of(3, cat({tyer, tdat})));
    CHECK(hex(build(v3, edits_of({{Field::Year, "2020"}}), 3, Id3v2Encoding::Latin1).frames) == hex(cat({ib::frame("TYER", latin1_body("2020"), 0, 3), tdat})));
    CHECK(hex(build(v3, edits_of({{Field::Date, "2021-05-06"}}), 3, Id3v2Encoding::Latin1).frames) == hex(cat({ib::frame("TYER", latin1_body("2021"), 0, 3), ib::frame("TDAT", latin1_body("0605"), 0, 3)})));
    // a Year longer than a year is a whole date, in both versions
    CHECK(tdrc("2019-01-02", edits_of({{Field::Year, "2020-05-06"}})) == want("2020-05-06"));
    CHECK(hex(build(v3, edits_of({{Field::Year, "2021-05-06"}}), 3, Id3v2Encoding::Latin1).frames) == hex(cat({ib::frame("TYER", latin1_body("2021"), 0, 3), ib::frame("TDAT", latin1_body("0605"), 0, 3)})));
}

TEST_CASE("a date in a v2.3 tag is TYER, TDAT and TIME together: no part of the old date stays beside the new one", "[id3v2w]") {
    const auto frames = [](const char* year, const char* day, const char* time) {
        Bytes out;
        if (year) ib::put(out, ib::frame("TYER", latin1_body(year), 0, 3));
        if (day) ib::put(out, ib::frame("TDAT", latin1_body(day), 0, 3));
        if (time) ib::put(out, ib::frame("TIME", latin1_body(time), 0, 3));
        return hex(out);
    };
    Doc old(file_of(3, cat({ib::frame("TYER", latin1_body("2001"), 0, 3), ib::frame("TDAT", latin1_body("3112"), 0, 3), ib::frame("TIME", latin1_body("2359"), 0, 3)})));
    const auto written = [&](const char* date) { return hex(build(old, edits_of({{Field::Date, date}}), 3, Id3v2Encoding::Latin1).frames); };
    CHECK(written("2005-06-07T08:09") == frames("2005", "0706", "0809"));
    CHECK(written("2005-06-07 08:09") == frames("2005", "0706", "0809"));
    CHECK(written("2005-06-07") == frames("2005", "0706", nullptr));
    CHECK(written("2005") == frames("2005", nullptr, nullptr));
    CHECK(written("c. 2005") == frames("c. 2005", nullptr, nullptr));
    EditSet none;
    none.remove(Field::Date);
    CHECK(build(old, none).frames.empty());
    // what the three frames cannot hold: cut with a warning, refused in strict mode
    const MemorySource src = old.source();
    Id3v2WriteOptions strict;
    strict.version = 3;
    strict.strict = true;
    for (const auto& [date, want] : std::vector<std::pair<const char*, std::string>>{{"2005-06", frames("2005", nullptr, nullptr)},
                                                                                       {"2005-06-07T08", frames("2005", "0706", nullptr)},
                                                                                       {"2005-06-07T08:09:10", frames("2005", "0706", "0809")},
                                                                                       {"2005-13-07", frames("2005", nullptr, nullptr)},
                                                                                       {"2005-06-07x", frames("2005", nullptr, nullptr)}}) {
        CAPTURE(date);
        const Id3v2Built b = build(old, edits_of({{Field::Date, date}}), 3, Id3v2Encoding::Latin1);
        CHECK(hex(b.frames) == want);
        CHECK(mentions(b.warnings, date));
        CHECK(status_of([&, d = date] { (void)build_id3v2_frames(&old.model().tags[0], src, edits_of({{Field::Date, d}}), strict); }) == AG4_VALUE_TOO_LARGE);
    }
}

TEST_CASE("Track next to a total that ISO-8859-1 cannot hold is refused naming TrackTotal, the value that cannot be written (case B)", "[id3v2w]") {
    Doc d(file_of(3, ib::frame("TRCK", ib::b({1, 0xFF, 0xFE, '3', 0, '/', 0, 0xE5, 0x65}), 0, 3)));   // "3/" and U+65E5 in UTF-16
    std::string message;
    CHECK(status_of([&] { build(d, edits_of({{Field::Track, "5"}}), 3, Id3v2Encoding::Latin1); }, &message) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(message.find("TrackTotal") != std::string::npos);
    CHECK(message.find("the Track ") == std::string::npos);
    // the other way round: the new Track has the character
    Doc plain(file_of(3, ib::frame("TRCK", latin1_body("3/12"), 0, 3)));
    CHECK(status_of([&] { build(plain, edits_of({{Field::Track, "\xE6\x97\xA5"}}), 3, Id3v2Encoding::Latin1); }, &message) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(message.find("the Track ") != std::string::npos);
}

TEST_CASE("Year \"\" on a full TDRC writes an empty TDRC like Date \"\" and does not keep the rest of the old value (G3)", "[id3v2w]") {
    const auto tdrc = [&](const char* old, const EditSet& e) {
        Doc d(file_of(4, ib::frame("TDRC", utf8_body(old), 0, 4)));
        return hex(build(d, e, 4, Id3v2Encoding::Utf8).frames);
    };
    const auto want = [&](const char* v) { return hex(ib::frame("TDRC", utf8_body(v), 0, 4)); };
    CHECK(tdrc("2001-02-03", edits_of({{Field::Year, ""}})) == want(""));
    CHECK(tdrc("2001-02-03", edits_of({{Field::Date, ""}})) == want(""));
    CHECK(tdrc("2001-02-03", edits_of({{Field::Year, "1999"}})) == want("1999-02-03"));
}

TEST_CASE("unknown frames with the tag alter preservation flag are discarded with a warning, known frames are kept (rule 6)", "[id3v2w]") {
    for (int version : {3, 4}) {
        INFO("version " << version);
        const uint16_t alter = version == 3 ? 0x8000 : 0x4000;
        const Bytes unknown_flagged = ib::frame("XABC", ib::b({1, 2, 3}), alter, version);
        const Bytes unknown_plain = ib::frame("XDEF", ib::b({4, 5}), 0, version);
        const Bytes unknown_file_alter = ib::frame("XGHI", ib::b({6}), version == 3 ? 0x4000 : 0x2000, version);   // another bit: kept
        const Bytes known_flagged = ib::frame("TPE1", latin1_body("Artist"), alter, version);
        const Bytes priv_flagged = ib::frame("PRIV", ib::b({'o', 0, 1}), alter, version);   // PRIV is decoded: known
        Doc d(file_of(version, cat({unknown_flagged, known_flagged, unknown_plain, priv_flagged, unknown_file_alter})));
        const Id3v2Built b = build(d, EditSet{});
        CHECK(hex(b.frames) == hex(cat({known_flagged, unknown_plain, priv_flagged, unknown_file_alter})));
        REQUIRE(b.warnings.size() == 1);
        CHECK(b.warnings[0].find("XABC") != std::string::npos);
    }
}

TEST_CASE("a v2.4 tag with the header unsynchronisation flag whose frames do not carry the frame flag 0x02", "[id3v2w]") {
    const Bytes data = ib::b({'o', 0, 0xFF, 0xE0, 0x41, 0xFF});
    const Bytes f = ib::frame("PRIV", unsync(data), 0, 4);   // frame flags 0
    Doc d(cat({ib::tag_bytes(4, 0x80, f), audio()}));
    const Id3v2Built b = build(d, EditSet{});
    CHECK(hex(b.frames) == hex(ib::frame("PRIV", data, 0, 4)));
}

TEST_CASE("the frame total above 2^28 - 1 bytes is LimitExceeded, exactly at the limit it is not", "[id3v2w]") {
    CHECK(status_of([] { id3v2_check_frames_total((uint64_t{1} << 28) - 1); }) == AG4_OK);
    CHECK(status_of([] { id3v2_check_frames_total(uint64_t{1} << 28); }) == AG4_LIMIT_EXCEEDED);
    CHECK(status_of([] { id3v2_check_frames_total(UINT64_MAX); }) == AG4_LIMIT_EXCEEDED);
}

// ---- what the reader reads back

TEST_CASE("every writable field is read back as it was set, in every version and encoding", "[id3v2w]") {
    struct Cfg { uint8_t version; Id3v2Encoding enc; const char* name; };
    const Cfg cfgs[] = {{3, Id3v2Encoding::Latin1, "v2.3 Latin-1"}, {3, Id3v2Encoding::Utf16, "v2.3 UTF-16"}, {4, Id3v2Encoding::Latin1, "v2.4 Latin-1"},
                        {4, Id3v2Encoding::Utf16, "v2.4 UTF-16"}, {4, Id3v2Encoding::Utf16Be, "v2.4 UTF-16BE"}, {4, Id3v2Encoding::Utf8, "v2.4 UTF-8"}};
    for (const Cfg& c : cfgs) {
        INFO(c.name);
        Doc d(audio());
        EditSet e;
        e.set(Field::Title, "Caf\xC3\xA9 Title");
        e.set(Field::Artist, "Artist");
        e.set(Field::Album, "Album");
        e.set(Field::AlbumArtist, "Album Artist");
        e.set(Field::Composer, "Composer");
        e.set(Field::Genre, "Rock");
        e.set(Field::Date, "2021");
        e.set(Field::Track, "5");
        e.set(Field::TrackTotal, "12");
        e.set(Field::Disc, "1");
        e.set(Field::DiscTotal, "2");
        e.set(Field::Comment, "A comment");
        e.set(Field::Lyrics, "Some\nlyrics");
        e.set(Field::Copyright, "(c) me");
        e.set(Field::Encoder, "enc 1.0");
        e.set(Field::Bpm, "120");
        e.set(Field::Isrc, "USRC17607839");
        e.set(Field::Compilation, "1");
        e.set(Field::Rating, "196");
        e.set(Field::ReplayGainTrack, "-6.50 dB");
        e.set(Field::ReplayGainAlbum, "-7.10 dB");
        const Id3v2Built b = build(d, e, c.version, c.enc);
        Doc back(reopened(b));
        const FileModel& m = back.model();
        REQUIRE(m.tags[0].type == (c.version == 4 ? TagType::Id3v2_4 : TagType::Id3v2_3));
        for (const FieldEdit& fe : e.edits()) {
            if (fe.field == Field::TrackTotal || fe.field == Field::DiscTotal) continue;
            INFO("field " << static_cast<int>(fe.field));
            CHECK(field_values(m, fe.field) == std::vector<std::string>{*fe.value});
        }
        CHECK(field_values(m, Field::TrackTotal) == std::vector<std::string>{"12"});
        CHECK(field_values(m, Field::DiscTotal) == std::vector<std::string>{"2"});
        CHECK(m.tags[0].damaged == false);
    }
}

TEST_CASE("an edit of an existing tag is read back and the other fields stay", "[id3v2w]") {
    const Bytes body = cat({ib::frame("TIT2", latin1_body("Old"), 0, 3), ib::frame("TPE1", latin1_body("Keep"), 0, 3),
                            ib::frame("APIC", apic_body(), 0, 3), ib::frame("TRCK", latin1_body("3/12"), 0, 3)});
    Doc d(file_of(3, body, 0, 50));
    EditSet e;
    e.set(Field::Title, "Neu \xE2\x82\xAC");
    e.set(Field::Track, "4");
    e.remove(Field::Artist);
    const Id3v2Built b = build(d, e, 3, Id3v2Encoding::Utf16);
    Doc back(reopened(b));
    CHECK(field_values(back.model(), Field::Title) == std::vector<std::string>{"Neu \xE2\x82\xAC"});
    CHECK(field_values(back.model(), Field::Artist).empty());
    CHECK(field_values(back.model(), Field::Track) == std::vector<std::string>{"4"});
    CHECK(field_values(back.model(), Field::TrackTotal) == std::vector<std::string>{"12"});
    CHECK(back.model().pictures.size() == 1);
}

// ---- the files for tools/check/id3v2_write_selftest.py (mutagen reads them)

namespace {

void write_file(const fs::path& p, const Bytes& b) {
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

Bytes read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::vector<char> c((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Bytes b(c.size());
    for (size_t i = 0; i < c.size(); ++i) b[i] = static_cast<std::byte>(static_cast<unsigned char>(c[i]));
    return b;
}

std::string json_string(const std::string& s) {
    std::ostringstream o;
    o << '"';
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c == '"') o << "\\\"";
        else if (c == '\\') o << "\\\\";
        else if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", c); o << buf; }
        else o << ch;
    }
    o << '"';
    return o.str();
}

std::vector<std::string> split(const std::string& s, char sep, size_t max_parts) {
    std::vector<std::string> parts;
    size_t p = 0;
    while (parts.size() + 1 < max_parts) {
        const size_t q = s.find(sep, p);
        if (q == std::string::npos) break;
        parts.push_back(s.substr(p, q - p));
        p = q + 1;
    }
    parts.push_back(s.substr(p));
    return parts;
}

const std::pair<const char*, Field> kFieldNames[] = {
    {"Title", Field::Title}, {"Artist", Field::Artist}, {"Album", Field::Album}, {"AlbumArtist", Field::AlbumArtist}, {"Composer", Field::Composer},
    {"Genre", Field::Genre}, {"Year", Field::Year}, {"Date", Field::Date}, {"Track", Field::Track}, {"TrackTotal", Field::TrackTotal},
    {"Disc", Field::Disc}, {"DiscTotal", Field::DiscTotal}, {"Comment", Field::Comment}, {"Lyrics", Field::Lyrics},
    {"Copyright", Field::Copyright}, {"Encoder", Field::Encoder}, {"Bpm", Field::Bpm}, {"Isrc", Field::Isrc}, {"Compilation", Field::Compilation}};

std::string name_of(Field f) {
    for (const auto& [name, g] : kFieldNames)
        if (g == f) return name;
    return {};
}

Field field_named(const std::string& n) {
    for (const auto& [name, f] : kFieldNames)
        if (n == name) return f;
    FAIL("unknown field " << n);
    return Field::None;
}

Id3v2Encoding encoding_named(const std::string& n) {
    if (n == "latin1") return Id3v2Encoding::Latin1;
    if (n == "utf16") return Id3v2Encoding::Utf16;
    if (n == "utf16be") return Id3v2Encoding::Utf16Be;
    if (n == "utf8") return Id3v2Encoding::Utf8;
    FAIL("unknown encoding " << n);
    return Id3v2Encoding::Utf16;
}

// The tag of NAME.in (written by tools/check/id3v2_write_selftest.py prepare: mutagen's or hand-built bytes) with the edits of NAME.edits
// (lines: "option version 3", "option encoding utf16", "set Title\tvalue", "remove Album"), rewritten into NAME.out.  The tag keeps its size if the
// frames fit, else it gets 1024 bytes of padding.
void rewrite_one(const fs::path& dir, const std::string& name) {
    const Bytes tag = read_file(dir / (name + ".in"));
    Doc d(cat({tag, audio()}));
    Id3v2WriteOptions opt{3, Id3v2Encoding::Utf16, 1024};
    EditSet edits;
    const Bytes edit_bytes = read_file(dir / (name + ".edits"));
    std::istringstream lines(std::string(reinterpret_cast<const char*>(edit_bytes.data()), edit_bytes.size()));
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("option version ", 0) == 0) opt.version = static_cast<uint8_t>(std::stoi(line.substr(15)));
        else if (line.rfind("option encoding ", 0) == 0) opt.encoding = encoding_named(line.substr(16));
        else if (line.rfind("set ", 0) == 0) {
            const auto p = split(line.substr(4), '\t', 2);
            edits.set(field_named(p[0]), p.size() > 1 ? p[1] : "");
        } else if (line.rfind("remove ", 0) == 0) edits.remove(field_named(line.substr(7)));
    }
    const MemorySource src = d.source();
    const Id3v2Built built = build_id3v2_frames(d.model(), src, edits, opt);
    const uint64_t total = id3v2_min_size(built) <= tag.size() ? tag.size() : id3v2_min_size(built) + opt.padding;
    write_file(dir / (name + ".out"), finish_id3v2_tag(built, total));
    std::ostringstream o;
    o << "{\"version\": " << int(built.version) << ", \"warnings\": [";
    for (size_t i = 0; i < built.warnings.size(); ++i) o << (i ? ", " : "") << json_string(built.warnings[i]);
    o << "]}\n";
    const std::string j = o.str();
    write_file(dir / (name + ".out.json"), Bytes(reinterpret_cast<const std::byte*>(j.data()), reinterpret_cast<const std::byte*>(j.data()) + j.size()));
}

struct NewCase {
    const char* name;
    uint8_t version;
    Id3v2Encoding enc;
    std::vector<std::pair<Field, std::string>> sets;
};

}  // namespace

TEST_CASE("export ID3v2 tags for the mutagen self-check", "[.id3v2-write-export]") {
    const std::string dir_name = env_var("AG4_EXPORT_DIR");
    if (dir_name.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    const fs::path dir(dir_name);
    fs::create_directories(dir);
    size_t count = 0;
    // (1) tags made from nothing: NAME.id3 and the fields mutagen must read (NAME.json)
    const std::string kUnicode = "Caf\xC3\xA9 \xE2\x82\xAC \xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x8E\xB5";
    const NewCase cases[] = {
        {"new_v23_utf16", 3, Id3v2Encoding::Utf16, {{Field::Title, kUnicode}, {Field::Artist, "Artist"}, {Field::Album, "Album"}, {Field::Date, "2021"},
                                                      {Field::Track, "5"}, {Field::TrackTotal, "12"}, {Field::Disc, "1"}, {Field::Genre, "Rock"},
                                                      {Field::Comment, "A comment"}, {Field::Lyrics, "Line 1\nLine 2"}, {Field::Bpm, "128"},
                                                      {Field::Compilation, "1"}, {Field::Composer, "Composer"}, {Field::Copyright, "(c) 2021"},
                                                      {Field::Encoder, "Enc 1.0"}, {Field::Isrc, "USRC17607839"}, {Field::AlbumArtist, "Various"}}},
        {"new_v23_latin1", 3, Id3v2Encoding::Latin1, {{Field::Title, "Caf\xC3\xA9"}, {Field::Artist, "Beyonc\xC3\xA9"}, {Field::Comment, "na\xC3\xAFve"}}},
        {"new_v24_utf8", 4, Id3v2Encoding::Utf8, {{Field::Title, kUnicode}, {Field::Date, "2021-05-03"}, {Field::Track, "7"}, {Field::Lyrics, "words"},
                                                    {Field::Comment, kUnicode}}},
        {"new_v24_utf16", 4, Id3v2Encoding::Utf16, {{Field::Title, kUnicode}, {Field::Artist, "A"}, {Field::Date, "1999"}}},
        {"new_v24_utf16be", 4, Id3v2Encoding::Utf16Be, {{Field::Title, kUnicode}, {Field::Album, "B"}, {Field::Comment, "c"}}},
        {"new_v23_empty_title", 3, Id3v2Encoding::Utf16, {{Field::Title, ""}, {Field::Artist, "x"}}},
        {"new_v23_long", 3, Id3v2Encoding::Utf16, {{Field::Lyrics, std::string(300, 'l')}, {Field::Title, std::string(130, 't')}}},
        {"new_v24_long", 4, Id3v2Encoding::Utf8, {{Field::Lyrics, std::string(300, 'l')}, {Field::Title, std::string(130, 't')}}},
    };
    for (const NewCase& c : cases) {
        Doc d(audio());
        EditSet e;
        for (const auto& [f, v] : c.sets) e.set(f, v);
        const Id3v2Built b = build(d, e, c.version, c.enc);
        const uint64_t total = id3v2_min_size(b) + 100;
        write_file(dir / (std::string(c.name) + ".id3"), finish_id3v2_tag(b, total));
        std::ostringstream o;
        o << "{\"version\": " << int(c.version) << ", \"size\": " << total << ", \"encoding\": " << static_cast<int>(static_cast<unsigned>(c.enc) - 1) << ", \"sets\": [";
        bool first = true;
        for (const auto& [f, v] : c.sets) {
            o << (first ? "" : ", ") << "[" << json_string(name_of(f)) << ", " << json_string(v) << "]";
            first = false;
        }
        o << "]}\n";
        const std::string j = o.str();
        write_file(dir / (std::string(c.name) + ".json"), Bytes(reinterpret_cast<const std::byte*>(j.data()), reinterpret_cast<const std::byte*>(j.data()) + j.size()));
        ++count;
    }
    // (2) tags made by the selftest (mutagen or by hand), rewritten with the edits it names
    for (const fs::directory_entry& entry : fs::directory_iterator(dir)) {
        if (entry.path().extension() != ".in") continue;
        rewrite_one(dir, entry.path().stem().string());
        ++count;
    }
    WARN("exported " << count << " tags to " << dir.string());
}

// ---- writing per tag: the strict mode and build_id3v2_changes

namespace {

std::vector<TagChange> field_changes(std::initializer_list<FieldEdit> edits) { return std::vector<TagChange>(edits.begin(), edits.end()); }

Id3v2WriteOptions strict_options(uint8_t version = 3) {
    Id3v2WriteOptions o;
    o.version = version;
    o.encoding = Id3v2Encoding::Latin1;
    o.strict = true;
    return o;
}

}  // namespace

TEST_CASE("the strict mode refuses a date the frames of v2.3 would cut; without it the date is cut", "[id3v2w]") {
    Doc none(audio());
    const MemorySource src = none.source();
    const EditSet date = edits_of({{Field::Date, "2020-05"}});
    CHECK(status_of([&] { (void)build_id3v2_frames(nullptr, src, date, strict_options()); }) == AG4_VALUE_TOO_LARGE);
    Id3v2WriteOptions loose = strict_options();
    loose.strict = false;
    CHECK(hex(build_id3v2_frames(nullptr, src, date, loose).frames) == hex(ib::frame("TYER", latin1_body("2020"), 0, 3)));
    CHECK_FALSE(Id3v2WriteOptions{}.strict);
    // what fits is written in strict mode: four digits in v2.3, the whole date in v2.4; a value without four leading digits is not cut either way
    CHECK(hex(build_id3v2_frames(nullptr, src, edits_of({{Field::Year, "2020"}}), strict_options()).frames) == hex(ib::frame("TYER", latin1_body("2020"), 0, 3)));
    CHECK(hex(build_id3v2_frames(nullptr, src, date, strict_options(4)).frames) == hex(ib::frame("TDRC", latin1_body("2020-05"), 0, 4)));
    CHECK(hex(build_id3v2_frames(nullptr, src, edits_of({{Field::Date, "May 2020"}}), strict_options()).frames) == hex(ib::frame("TYER", latin1_body("May 2020"), 0, 3)));
}

namespace {

Bytes popm_body(const std::string& address, int rating, const Bytes& counter = {}) {
    Bytes b = ib::text(address);
    b.push_back(std::byte{0});
    b.push_back(static_cast<std::byte>(rating));
    ib::put(b, counter);
    return b;
}

std::string bare_hex(const Bytes& b) {
    std::string s = hex(b);
    std::erase(s, ' ');
    for (char& c : s) c = c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
    return s;
}

}  // namespace

TEST_CASE("rating and ReplayGain: the new frames are those of the reference (id3v2_write_selftest.py --vectors-rating)", "[id3v2w][rating]") {
    Doc none(audio());
    CHECK(bare_hex(build(none, edits_of({{Field::Rating, "196"}})).frames) == "504f504d00000002000000c4");
    CHECK(bare_hex(build(none, edits_of({{Field::Rating, "0"}}), 4).frames) == "504f504d0000000200000000");
    CHECK(bare_hex(build(none, edits_of({{Field::ReplayGainTrack, "-6.50 dB"}}), 3, Id3v2Encoding::Latin1).frames) == "545858580000001f0000005245504c41594741494e5f545241434b5f4741494e002d362e3530206442");
    CHECK(bare_hex(build(none, edits_of({{Field::ReplayGainAlbum, "-7.10 dB"}})).frames) ==
          "5458585800000041000001fffe5200450050004c00410059004700410049004e005f0041004c00420055004d005f004700410049004e000000fffe2d0037002e0031003000200064004200");
    CHECK(bare_hex(build(none, edits_of({{Field::ReplayGainTrack, "-6.50 dB"}}), 4, Id3v2Encoding::Utf8).frames) == "545858580000001f0000035245504c41594741494e5f545241434b5f4741494e002d362e3530206442");
}

TEST_CASE("ReplayGain: the TXXX of the name in any case is changed in place and keeps its spelling, others of the name go, every other TXXX stays (R1)", "[id3v2w][rating]") {
    for (const int version : {3, 4}) {
        INFO("version " << version);
        const auto frame = [&](const std::string& id, const Bytes& body) { return ib::frame(id, body, 0, version); };
        const Bytes title = frame("TIT2", latin1_body("T")), other = frame("TXXX", txxx_body("REPLAYGAIN_TRACK_PEAK", "0.9")), album = frame("TXXX", txxx_body("replaygain_album_gain", "-7 dB"));
        const Bytes small = frame("TXXX", txxx_body("replaygain_track_gain", "-1 dB")), second = frame("TXXX", txxx_body("REPLAYGAIN_TRACK_GAIN", "-2 dB"));
        const Doc d(file_of(version, cat({title, small, other, second, album})));
        for (const bool strict : {false, true}) {   // the general fields, and the calls per tag
            const MemorySource src = d.source();
            Id3v2WriteOptions o = strict_options(static_cast<uint8_t>(version));
            o.strict = strict;
            const TagInstance* tag = &d.model().tags[0];
            CHECK(hex(build_id3v2_changes(tag, src, field_changes({{Field::ReplayGainTrack, std::string("-6.50 dB")}}), o).frames) ==
                  hex(cat({title, frame("TXXX", txxx_body("replaygain_track_gain", "-6.50 dB")), other, album})));
            CHECK(hex(build_id3v2_changes(tag, src, field_changes({{Field::ReplayGainTrack, std::nullopt}}), o).frames) == hex(cat({title, other, album})));
            CHECK(build_id3v2_changes(tag, src, field_changes({{Field::Isrc, std::nullopt}}), o).unchanged);
        }
    }
}

TEST_CASE("ReplayGain: a field call and an item call on the same frame in one set are one frame", "[id3v2w][rating]") {
    Doc none(audio());
    const MemorySource src = none.source();
    ItemChange c;
    c.op = ItemOp::SetText;
    c.target = 77;
    c.key = "TXXX";
    c.description = "REPLAYGAIN_TRACK_GAIN";
    c.text = "-2 dB";
    const Bytes want = ib::frame("TXXX", txxx_body("REPLAYGAIN_TRACK_GAIN", "-2 dB"), 0, 3);
    CHECK(hex(build_id3v2_changes(nullptr, src, {FieldEdit{Field::ReplayGainTrack, std::string("-1 dB")}, c}, strict_options()).frames) == hex(want));
    c.text = "-1 dB";
    CHECK(hex(build_id3v2_changes(nullptr, src, {c, FieldEdit{Field::ReplayGainTrack, std::string("-2 dB")}}, strict_options()).frames) == hex(want));
}

TEST_CASE("Rating: the first POPM changes its byte alone, those of other programs stay, a removal takes all (R3)", "[id3v2w][rating]") {
    for (const int version : {3, 4}) {
        INFO("version " << version);
        const auto frame = [&](const Bytes& body) { return ib::frame("POPM", body, 0, version); };
        const Bytes title = ib::frame("TIT2", latin1_body("T"), 0, version);
        const Bytes second = frame(popm_body("no@email", 1));
        for (const Bytes& counter : {Bytes{}, ib::b({0, 0, 1, 2}), ib::b({0, 0, 0, 1, 0, 0, 0, 9})}) {
            Doc d(file_of(version, cat({frame(popm_body("Windows Media Player 9 Series", 64, counter)), title, second})));
            REQUIRE(field_values(d.model(), Field::Rating) == std::vector<std::string>{"64"});
            CHECK(hex(build(d, edits_of({{Field::Rating, "255"}})).frames) == hex(cat({frame(popm_body("Windows Media Player 9 Series", 255, counter)), title, second})));
            EditSet r;
            r.remove(Field::Rating);
            CHECK(hex(build(d, r).frames) == hex(title));
        }
    }
}

TEST_CASE("Rating: a frame that cannot be decoded is not the one the field is read from; one with format flags is written plain", "[id3v2w][rating]") {
    const Bytes cut = ib::frame("POPM", ib::text("no end"), 0, 4);   // no terminator, no rating
    Doc d(file_of(4, cut));
    CHECK(hex(build(d, edits_of({{Field::Rating, "7"}}), 4).frames) == hex(cat({cut, ib::frame("POPM", popm_body("", 7), 0, 4)})));
    Bytes with_length = ib::synchsafe(9);   // the data length indicator (flag 0x0001) in front of the data
    ib::put(with_length, popm_body("a@b", 5, ib::b({0, 0, 0, 3})));
    Doc flagged(file_of(4, ib::frame("POPM", with_length, 0x0001, 4)));
    REQUIRE(field_values(flagged.model(), Field::Rating) == std::vector<std::string>{"5"});
    CHECK(hex(build(flagged, edits_of({{Field::Rating, "7"}}), 4).frames) == hex(ib::frame("POPM", popm_body("a@b", 7, ib::b({0, 0, 0, 3})), 0, 4)));
}

TEST_CASE("Rating: a POPM the same set made without a rating is not the one the field changes", "[id3v2w][rating]") {
    Doc none(audio());
    const MemorySource src = none.source();
    ItemChange c;
    c.op = ItemOp::SetBytes;
    c.target = 77;
    c.key = "POPM";
    for (const Bytes& cut : {ib::b({1}), ib::b({'a', 0}), ib::b({0})}) {
        c.bytes = cut;
        CHECK(hex(build_id3v2_changes(nullptr, src, {c, FieldEdit{Field::Rating, std::string("7")}}, strict_options()).frames) ==
              hex(cat({ib::frame("POPM", cut, 0, 3), ib::frame("POPM", popm_body("", 7), 0, 3)})));
    }
    c.bytes = popm_body("a@b", 1);
    CHECK(hex(build_id3v2_changes(nullptr, src, {c, FieldEdit{Field::Rating, std::string("7")}}, strict_options()).frames) == hex(ib::frame("POPM", popm_body("a@b", 7), 0, 3)));
}

TEST_CASE("Rating and ReplayGain of an ID3v2.2 tag survive the conversion and can be changed with it", "[id3v2w][rating]") {
    const Bytes old = ib::tag_bytes(2, 0, cat({ib::frame22("POP", popm_body("a@b", 9, ib::b({0, 0, 0, 1}))), ib::frame22("TXX", txxx_body("replaygain_track_gain", "-1 dB"))}));
    Doc d(cat({old, audio()}));
    CHECK(hex(build(d, edits_of({{Field::Rating, "10"}, {Field::ReplayGainTrack, "-2 dB"}}), 3, Id3v2Encoding::Latin1).frames) ==
          hex(cat({ib::frame("POPM", popm_body("a@b", 10, ib::b({0, 0, 0, 1})), 0, 3), ib::frame("TXXX", txxx_body("replaygain_track_gain", "-2 dB"), 0, 3)})));
}

TEST_CASE("Rating: only a whole number from 0 to 255 is a rating of ID3v2 (R2)", "[id3v2w][rating]") {
    Doc d(audio());
    for (const char* bad : {"", "256", "1000000000000000000000", "-1", "+1", "3.5", " 3", "3 ", "five", "007"}) {
        INFO("value '" << bad << "'");
        CHECK(status_of([&] { build(d, edits_of({{Field::Rating, bad}})); }) == AG4_VALUE_NOT_REPRESENTABLE);
    }
}

TEST_CASE("build_id3v2_changes: a new tag of field edits; consecutive edits form one batch, Track and TrackTotal combine", "[id3v2w]") {
    Doc none(audio());
    const MemorySource src = none.source();
    const Id3v2Built b = build_id3v2_changes(nullptr, src, field_changes({{Field::Track, std::string("5")}, {Field::TrackTotal, std::string("12")}}), strict_options());
    CHECK(hex(b.frames) == hex(ib::frame("TRCK", latin1_body("5/12"), 0, 3)));
    CHECK(b.version == 3);
    CHECK(build_id3v2_changes(nullptr, src, {}, strict_options()).frames.empty());
    CHECK(build_id3v2_changes(nullptr, src, {}, strict_options(4)).version == 4);
}

TEST_CASE("build_id3v2_changes: the other frames of the tag are its old bytes; the last edit of a field counts", "[id3v2w]") {
    const Bytes other = ib::frame("TPE1", utf8_body("A"), 0, 4);
    Doc d(file_of(4, cat({tit2("T", 4), other})));
    REQUIRE(d.model().tags.size() == 1);
    const MemorySource src = d.source();
    const std::vector<TagChange> changes = field_changes({{Field::Title, std::string("x")}, {Field::Title, std::string("New")}});
    const Id3v2Built b = build_id3v2_changes(&d.model().tags[0], src, changes, strict_options());
    CHECK(hex(b.frames) == hex(cat({ib::frame("TIT2", latin1_body("New"), 0, 4), other})));
    CHECK(b.version == 4);
    const Id3v2Built gone = build_id3v2_changes(&d.model().tags[0], src, field_changes({{Field::Title, std::nullopt}, {Field::Artist, std::nullopt}}), strict_options());
    CHECK(gone.frames.empty());
}

TEST_CASE("build_id3v2_changes: a Year behind a Date ends the batch; a later batch combines with the current value, not the old one", "[id3v2w]") {
    const FieldEdit date{Field::Date, std::string("2021")};
    const FieldEdit year{Field::Year, std::string("2020")};
    const Bytes tyer = ib::frame("TYER", latin1_body("2020"), 0, 3);
    {   // a new tag: the second batch finds the Track of the first
        Doc none(audio());
        const MemorySource src = none.source();
        const Id3v2Built b = build_id3v2_changes(nullptr, src, field_changes({{Field::Track, std::string("5")}, date, year, {Field::TrackTotal, std::string("12")}}), strict_options());
        CHECK(hex(b.frames) == hex(cat({ib::frame("TRCK", latin1_body("5/12"), 0, 3), tyer})));
        CHECK(b.warnings.empty());
    }
    {   // an old TRCK: not its number, the one of the first batch
        Doc d(file_of(3, ib::frame("TRCK", latin1_body("1/9"), 0, 3)));
        REQUIRE(d.model().tags.size() == 1);
        const MemorySource src = d.source();
        const Id3v2Built b = build_id3v2_changes(&d.model().tags[0], src, field_changes({{Field::Track, std::string("5")}, date, year, {Field::TrackTotal, std::string("12")}}), strict_options());
        CHECK(hex(b.frames) == hex(cat({ib::frame("TRCK", latin1_body("5/12"), 0, 3), tyer})));
    }
    {   // v2.4: Year alone changes the year part of the date the first batch wrote, not of the old one
        Doc d(file_of(4, ib::frame("TDRC", latin1_body("1999-01-01"), 0, 4)));
        REQUIRE(d.model().tags.size() == 1);
        const MemorySource src = d.source();
        const Id3v2Built b = build_id3v2_changes(&d.model().tags[0], src, field_changes({{Field::Date, std::string("2021-05-17")}, year}), strict_options());
        CHECK(hex(b.frames) == hex(ib::frame("TDRC", latin1_body("2020-05-17"), 0, 4)));
    }
    {   // the order the other way: Date decides as the later one
        Doc none(audio());
        const MemorySource src = none.source();
        CHECK(hex(build_id3v2_changes(nullptr, src, field_changes({year, date}), strict_options()).frames) == hex(ib::frame("TYER", latin1_body("2021"), 0, 3)));
    }
}

TEST_CASE("build_id3v2_changes: a Comment written in an earlier batch is the plain one of the next batch", "[id3v2w]") {
    const auto comm = [](const std::string& s) {
        Bytes body = ib::b({0});
        ib::put(body, ib::text("XXX"));
        body.push_back(std::byte{0});
        ib::put(body, ib::text(s));
        return ib::frame("COMM", body, 0, 3);
    };
    const FieldEdit date{Field::Date, std::string("2021")};
    const FieldEdit year{Field::Year, std::string("2020")};
    Doc none(audio());
    const MemorySource src = none.source();
    const Id3v2Built twice = build_id3v2_changes(nullptr, src, field_changes({{Field::Comment, std::string("a")}, date, year, {Field::Comment, std::string("b")}}), strict_options());
    CHECK(hex(twice.frames) == hex(cat({comm("b"), ib::frame("TYER", latin1_body("2020"), 0, 3)})));
    const Id3v2Built gone = build_id3v2_changes(nullptr, src, field_changes({{Field::Comment, std::string("a")}, date, year, {Field::Comment, std::nullopt}}), strict_options());
    CHECK(hex(gone.frames) == hex(ib::frame("TYER", latin1_body("2020"), 0, 3)));
}

// ---- step 6 (plan 2026-11-14-set-field-as-client.md, 6b.1): a batch of the resolver in build_id3v2_changes, with the field path's rules per batch

namespace {

TagChange resolver_batch(const EditSet& e) {
    ResolvedBatch b;
    b.edits = e;
    b.taken = e;
    return b;
}

// A COMM without a description and a USLT the reader cannot decode: encrypted (v2.3 flag 0x0040, the method byte 0x2A in front of the body).
Bytes encrypted_frame(const char* id) { return ib::frame(id, cat({ib::b({0x2A}), ib::text("secret")}), 0x0040, 3); }

}  // namespace

TEST_CASE("build_id3v2_changes: a batch of the resolver alone gives the frames of build_id3v2_frames, non-strict, on v2.2, v2.3 and v2.4 tags", "[id3v2w][set-field]") {
    Bytes pic = ib::b({0, 'P', 'N', 'G', 3, 0});
    ib::put(pic, ib::b({1, 2, 3, 4}));
    const Bytes v22 = file_of(2, cat({ib::frame22("TT2", latin1_body("Hi")), ib::frame22("TYE", latin1_body("1990")), ib::frame22("TRK", latin1_body("2/9")),
                                      ib::frame22("PIC", pic), ib::frame22("COM", ib::b({0, 'e', 'n', 'g', 0, 'c'}))}));
    const Bytes v23 = file_of(3, cat({tit2("t"), ib::frame("TDRC", latin1_body("1999-01-01"), 0, 3), ib::frame("TRCK", latin1_body("1/9"), 0, 3),
                                      ib::frame("COMM", ib::b({0, 'e', 'n', 'g', 0, 'c'}), 0, 3), encrypted_frame("USLT"), ib::frame("TSSE", latin1_body("enc"), 0, 3)}));
    const Bytes v24 = file_of(4, cat({ib::frame("TIT2", utf8_body("t"), 0, 4), ib::frame("TYER", latin1_body("1999"), 0, 4), ib::frame("TDRC", utf8_body("1999-01-01"), 0, 4),
                                      ib::frame("TPOS", utf8_body("1/2"), 0, 4)}));
    const std::vector<EditSet> sets = {
        edits_of({{Field::Title, "New"}}),
        edits_of({{Field::Date, "2020-05-03"}}),                                   // v2.3: TYER cut with a warning, where the strict mode refuses
        edits_of({{Field::Year, "2001"}}),                                         // v2.4: the year part of TDRC; the frame of the other version dropped
        edits_of({{Field::Year, "1999"}, {Field::Date, "2001-02-03"}}),            // Date wins inside the batch
        edits_of({{Field::Date, "2001-02-03"}, {Field::Year, "1999"}}),
        edits_of({{Field::Track, "5"}, {Field::TrackTotal, "12"}, {Field::DiscTotal, "4"}}),
        edits_of({{Field::Comment, "C"}, {Field::Lyrics, "L"}, {Field::Encoder, "E"}}),
        [] {
            EditSet e;
            e.remove(Field::Year);
            e.remove(Field::Comment);
            e.remove(Field::Lyrics);
            e.remove(Field::Encoder);
            e.set(Field::Artist, "\xc3\x9c");
            return e;
        }(),
    };
    for (const Bytes* file : {&v22, &v23, &v24}) {
        Doc d(*file);
        REQUIRE(d.model().tags.size() == 1);
        const TagInstance& tag = d.model().tags[0];
        const MemorySource src = d.source();
        for (size_t i = 0; i < sets.size(); ++i)
            for (const uint8_t version : {uint8_t{3}, uint8_t{4}}) {
                INFO("version " << tag.version_major << " set " << i << " configured " << int(version));
                Id3v2WriteOptions loose = strict_options(version);
                loose.strict = false;
                const Id3v2Built field_path = build_id3v2_frames(&tag, src, sets[i], loose);
                // the planner per tag passes the strict options; the batch is non-strict whatever they say
                const Id3v2Built batch = build_id3v2_changes(&tag, src, {resolver_batch(sets[i])}, strict_options(version));
                CHECK(hex(batch.frames) == hex(field_path.frames));
                CHECK(batch.version == field_path.version);
                for (const std::string& w : field_path.warnings) CHECK(mentions(batch.warnings, w));
            }
    }
    // a new tag
    Doc none(audio());
    const MemorySource src = none.source();
    for (const EditSet& e : sets) {
        Id3v2WriteOptions loose = strict_options(3);
        loose.strict = false;
        CHECK(hex(build_id3v2_changes(nullptr, src, {resolver_batch(e)}, strict_options(3)).frames) == hex(build_id3v2_frames(nullptr, src, e, loose).frames));
    }
}

// 6c: a batch whose `taken` holds values the resolver moved (E1, P1 of WAV) writes them as build_taken_id3v2 does (F2): a moved value the tag cannot take is
// left out with a warning naming the field; a value of the edits keeps its refusal.  Without moved values `taken` is the edits (FLAC, MPEG: as before).
TEST_CASE("build_id3v2_changes: a batch with moved values gives the frames and the F2 warnings of build_taken_id3v2 (6c)", "[id3v2w][set-field]") {
    const Bytes v23 = file_of(3, cat({tit2("t"), ib::frame("TRCK", latin1_body("1/9"), 0, 3)}));
    const Bytes v24 = file_of(4, cat({ib::frame("TIT2", utf8_body("t"), 0, 4)}));
    EditSet edits = edits_of({{Field::Title, "New"}});
    EditSet taken = edits;
    taken.set(Field::Track, "1/2/3");         // a second slash: no ID3v2 tag takes it
    taken.set(Field::Artist, "\xd0\x96");     // not in ISO 8859-1
    taken.set(Field::Album, "Moved album");
    taken.remove(Field::Comment);
    ResolvedBatch b;
    b.edits = edits;
    b.taken = taken;
    for (const Bytes* file : {&v23, &v24}) {
        Doc d(*file);
        REQUIRE(d.model().tags.size() == 1);
        const TagInstance& tag = d.model().tags[0];
        const MemorySource src = d.source();
        for (const Id3v2Encoding encoding : {Id3v2Encoding::Latin1, Id3v2Encoding::Utf16}) {
            INFO("version " << tag.version_major << " encoding " << static_cast<int>(encoding));
            Id3v2WriteOptions loose = strict_options(3);
            loose.strict = false;
            loose.encoding = encoding;
            const Id3v2Built field_path = iff::build_taken_id3v2(&tag, src, taken, edits, loose);
            Id3v2WriteOptions per_tag = strict_options(3);
            per_tag.encoding = encoding;
            const Id3v2Built batch = build_id3v2_changes(&tag, src, {TagChange(b)}, per_tag);
            CHECK(hex(batch.frames) == hex(field_path.frames));
            for (const std::string& w : field_path.warnings) CHECK(mentions(batch.warnings, w));
            CHECK(mentions(batch.warnings, "the ID3v2 tag cannot hold the value of Track: it is left out"));
            CHECK(mentions(batch.warnings, "the ID3v2 tag cannot hold the value of Artist: it is left out") == (encoding == Id3v2Encoding::Latin1));
        }
    }
    // a new tag: the same
    Doc none(audio());
    const MemorySource src = none.source();
    Id3v2WriteOptions loose = strict_options(4);
    loose.strict = false;
    CHECK(hex(build_id3v2_changes(nullptr, src, {TagChange(b)}, strict_options(4)).frames) == hex(iff::build_taken_id3v2(nullptr, src, taken, edits, loose).frames));
    // a value of the edits keeps its refusal
    ResolvedBatch refused;
    refused.edits = edits_of({{Field::Track, "1/2/3"}});
    refused.taken = refused.edits;
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {TagChange(refused)}, strict_options(4)); }) != AG4_OK);
}

TEST_CASE("build_id3v2_changes: a batch of the resolver and the changes per tag around it each keep their own rules", "[id3v2w][set-field]") {
    Doc d(file_of(4, cat({ib::frame("TIT2", utf8_body("t"), 0, 4), ib::frame("TYER", latin1_body("1990"), 0, 4)})));
    REQUIRE(d.model().tags.size() == 1);
    const TagInstance& tag = d.model().tags[0];
    const MemorySource src = d.source();
    const Bytes title = ib::frame("TIT2", utf8_body("t"), 0, 4);
    const FieldEdit per_tag_date{Field::Date, std::string("2001-02-03")};
    SECTION("a change per tag, then a batch: the batch writes Year by the field path's rules (the year part of TDRC, the stale TYER dropped)") {
        const Id3v2Built b = build_id3v2_changes(&tag, src, {per_tag_date, resolver_batch(edits_of({{Field::Year, "1999"}}))}, strict_options(4));
        CHECK(hex(b.frames) == hex(cat({title, ib::frame("TDRC", latin1_body("1999-02-03"), 0, 4)})));
        CHECK(mentions(b.warnings, "TYER was dropped"));
    }
    SECTION("a batch, then a change per tag: the change writes TDRC strictly; the batch has already dropped TYER") {
        const Id3v2Built b = build_id3v2_changes(&tag, src, {resolver_batch(edits_of({{Field::Year, "1999"}})), per_tag_date}, strict_options(4));
        CHECK(hex(b.frames) == hex(cat({title, ib::frame("TDRC", latin1_body("2001-02-03"), 0, 4)})));
    }
    SECTION("a change per tag alone keeps TYER, with the warning") {
        const Id3v2Built b = build_id3v2_changes(&tag, src, {per_tag_date}, strict_options(4));
        CHECK(hex(b.frames) == hex(cat({title, ib::frame("TYER", latin1_body("1990"), 0, 4), ib::frame("TDRC", latin1_body("2001-02-03"), 0, 4)})));
        CHECK(mentions(b.warnings, "TYER stays in the tag"));
    }
    SECTION("v2.3: a date TYER would cut is cut in the batch and refused per tag, also behind a batch") {
        Doc none(audio());
        const MemorySource empty = none.source();
        const FieldEdit long_date{Field::Date, std::string("2020-05")};
        const Id3v2Built cut = build_id3v2_changes(nullptr, empty, {resolver_batch(edits_of({{Field::Date, "2020-05"}}))}, strict_options(3));
        CHECK(hex(cut.frames) == hex(ib::frame("TYER", latin1_body("2020"), 0, 3)));
        CHECK(mentions(cut.warnings, "\"2020-05\" is written as 2020"));
        CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, empty, {resolver_batch(edits_of({{Field::Title, "x"}})), long_date}, strict_options(3)); }) == AG4_VALUE_TOO_LARGE);
        CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, empty, {long_date, resolver_batch(edits_of({{Field::Title, "x"}}))}, strict_options(3)); }) == AG4_VALUE_TOO_LARGE);
    }
    SECTION("a batch between two runs of field edits per tag does not merge them, and is not merged with them") {
        // Track and TrackTotal per tag around a batch: two runs; the second reads the TRCK the first left
        Doc none(audio());
        const MemorySource empty = none.source();
        const Id3v2Built b = build_id3v2_changes(nullptr, empty, {FieldEdit{Field::Track, std::string("5")}, resolver_batch(edits_of({{Field::Title, "x"}})), FieldEdit{Field::TrackTotal, std::string("12")}},
                                                 strict_options(3));
        CHECK(hex(b.frames) == hex(cat({ib::frame("TRCK", latin1_body("5/12"), 0, 3), ib::frame("TIT2", latin1_body("x"), 0, 3)})));
        // Date per tag, a batch with Year, Date per tag again: the batch is a unit of its own (Date wins inside it alone), and the last Date counts
        const Id3v2Built d2 = build_id3v2_changes(nullptr, empty, {FieldEdit{Field::Date, std::string("2001")}, resolver_batch(edits_of({{Field::Year, "1999"}})), FieldEdit{Field::Date, std::string("2003")}},
                                                  strict_options(3));
        CHECK(hex(d2.frames) == hex(ib::frame("TYER", latin1_body("2003"), 0, 3)));
    }
    SECTION("an invalid field in a batch is refused as by the field path") {
        EditSet rating;
        rating.set(Field::Rating, "300");
        CHECK(status_of([&] { (void)build_id3v2_changes(&tag, src, {resolver_batch(rating)}, strict_options(4)); }) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(status_of([&] { (void)build_id3v2_changes(&tag, src, {resolver_batch(edits_of({{Field::TrackTotal, "1/2"}}))}, strict_options(4)); }) == AG4_INVALID_ARGUMENT);
    }
}

TEST_CASE("build_id3v2_changes: a COMM or USLT that cannot be decoded is taken by a batch of the resolver and left by a change per tag (N6)", "[id3v2w][set-field]") {
    for (const auto& [id, field] : {std::pair<const char*, Field>{"COMM", Field::Comment}, std::pair<const char*, Field>{"USLT", Field::Lyrics}}) {
        INFO(id);
        Doc d(file_of(3, cat({tit2("t"), encrypted_frame(id)})));
        REQUIRE(d.model().tags.size() == 1);
        const TagInstance& tag = d.model().tags[0];
        const MemorySource src = d.source();
        const Bytes secret = ib::text("secret");
        const auto holds_secret = [&](const Bytes& frames) { return std::search(frames.begin(), frames.end(), secret.begin(), secret.end()) != frames.end(); };
        Id3v2WriteOptions loose = strict_options(3);
        loose.strict = false;
        const EditSet set = edits_of({{field, "New"}});
        const Id3v2Built taken = build_id3v2_changes(&tag, src, {resolver_batch(set)}, strict_options(3));
        CHECK(hex(taken.frames) == hex(build_id3v2_frames(&tag, src, set, loose).frames));
        CHECK_FALSE(holds_secret(taken.frames));
        const Id3v2Built left = build_id3v2_changes(&tag, src, {FieldEdit{field, std::string("New")}}, strict_options(3));
        CHECK(holds_secret(left.frames));
        CHECK(mentions(left.warnings, "cannot be decoded"));
        EditSet removal;
        removal.remove(field);
        CHECK_FALSE(holds_secret(build_id3v2_changes(&tag, src, {resolver_batch(removal)}, strict_options(3)).frames));
        CHECK(holds_secret(build_id3v2_changes(&tag, src, {FieldEdit{field, std::nullopt}}, strict_options(3)).frames));
    }
}

TEST_CASE("id3v2_same_identity: the uniqueness rules of ID3v2.3.0 and 2.4.0", "[id3v2w]") {
    const auto item = [](const std::string& key, const std::string& description = {}, const std::string& language = {}) {
        Item i;
        i.key = key;
        i.kind = ItemKind::Text;   // decoded: the reader knows its description and language
        i.description = description;
        i.language = language;
        return i;
    };
    CHECK(id3v2_same_identity(item("TIT2"), "TIT2", "", ""));
    CHECK_FALSE(id3v2_same_identity(item("TIT2"), "TIT3", "", ""));
    CHECK(id3v2_same_identity(item("TT2"), "TIT2", "", ""));   // the name of a v2.2 frame in the tag it becomes
    CHECK(id3v2_same_identity(item("TXXX", "a"), "TXXX", "a", ""));
    CHECK_FALSE(id3v2_same_identity(item("TXXX", "a"), "TXXX", "b", ""));
    CHECK_FALSE(id3v2_same_identity(item("WXXX", "a"), "WXXX", "", ""));
    CHECK(id3v2_same_identity(item("COMM", "d", "deu"), "COMM", "d", "deu"));
    CHECK_FALSE(id3v2_same_identity(item("COMM", "d", "deu"), "COMM", "d", "eng"));
    CHECK_FALSE(id3v2_same_identity(item("COMM", "d", "deu"), "COMM", "", "deu"));
    CHECK(id3v2_same_identity(item("USLT", "d", "deu"), "USLT", "d", ""));   // no language given: the first of the description
    CHECK_FALSE(id3v2_same_identity(item("PRIV", "me"), "PRIV", "me", ""));
    CHECK(id3v2_same_identity(item("UFID", "me"), "UFID", "me", ""));
    CHECK_FALSE(id3v2_same_identity(item("UFID", "me"), "UFID", "you", ""));
    CHECK_FALSE(id3v2_same_identity(item("POPM", "me"), "POPM", "", ""));
    CHECK_FALSE(id3v2_same_identity(item("GEOB", "me"), "GEOB", "", ""));
    CHECK(id3v2_same_identity(item("MCDI"), "MCDI", "", ""));
    CHECK_FALSE(id3v2_same_identity(item("MCDI", "x"), "MCDI", "y", ""));
    // an opaque item: where the identity lies in the body it never matches; where it is the key it does
    Item opaque = item("TXXX");
    opaque.kind = ItemKind::Opaque;
    CHECK_FALSE(id3v2_same_identity(opaque, "TXXX", "", ""));
    opaque.key = "COMM";
    CHECK_FALSE(id3v2_same_identity(opaque, "COMM", "", ""));
    opaque.key = "TIT2";
    CHECK(id3v2_same_identity(opaque, "TIT2", "", ""));
    // the name of a frame in the tag written: a target of v2.4 renames, and drops what it does not have
    CHECK(id3v2_same_identity(item("TYE"), "TDRC", "", "", "", 2, 4));
    CHECK_FALSE(id3v2_same_identity(item("TYE"), "TYER", "", "", "", 2, 4));
    CHECK(id3v2_same_identity(item("TOR"), "TDOR", "", "", "", 2, 4));
    CHECK(id3v2_same_identity(item("IPL"), "TIPL", "", "", "", 2, 4));
    CHECK_FALSE(id3v2_same_identity(item("TDA"), "TDAT", "", "", "", 2, 4));
    CHECK(id3v2_same_identity(item("TYE"), "TYER", "", "", "", 2, 3));
}

TEST_CASE("build_id3v2_changes: the bytes of a list and of the item frames (ID3v2.4.0 structure 4, frames 4.2, 4.3, 4.10)", "[id3v2w]") {
    Doc none(audio());
    const MemorySource src = none.source();
    const auto set = [](const char* key, const char* description, const char* language, const char* text, uint64_t id) {
        ItemChange c;
        c.op = ItemOp::SetText;
        c.target = id;
        c.key = key;
        c.description = description;
        c.language = language;
        c.text = text;
        return TagChange(std::move(c));
    };
    const auto append = [](const char* text, uint64_t id) {
        ItemChange c;
        c.op = ItemOp::AppendText;
        c.target = id;
        c.text = text;
        return TagChange(std::move(c));
    };
    const auto bytes_of = [&](std::vector<TagChange> changes, Id3v2Encoding encoding) {
        Id3v2WriteOptions o = strict_options(4);
        o.encoding = encoding;
        return hex(build_id3v2_changes(nullptr, src, changes, o).frames);
    };
    // $01: every string with its BOM, separated by $00 00 (the terminator of the encoding)
    CHECK(bytes_of({set("TPE1", "", "", "A", 100), append("B", 100)}, Id3v2Encoding::Utf16) ==
          hex(ib::frame("TPE1", ib::b({1, 0xFF, 0xFE, 'A', 0, 0, 0, 0xFF, 0xFE, 'B', 0}), 0, 4)));
    // $02 without BOM, $03 and $00 with one zero byte
    CHECK(bytes_of({set("TPE1", "", "", "A", 100), append("B", 100)}, Id3v2Encoding::Utf16Be) == hex(ib::frame("TPE1", ib::b({2, 0, 'A', 0, 0, 0, 'B'}), 0, 4)));
    CHECK(bytes_of({set("TPE1", "", "", "A", 100), append("B", 100)}, Id3v2Encoding::Utf8) == hex(ib::frame("TPE1", ib::b({3, 'A', 0, 'B'}), 0, 4)));
    CHECK(bytes_of({set("TPE1", "", "", "A", 100), append("B", 100)}, Id3v2Encoding::Latin1) == hex(ib::frame("TPE1", ib::b({0, 'A', 0, 'B'}), 0, 4)));
    // the other frame forms
    CHECK(bytes_of({set("TXXX", "d", "", "v", 100), append("w", 100)}, Id3v2Encoding::Latin1) == hex(ib::frame("TXXX", ib::b({0, 'd', 0, 'v', 0, 'w'}), 0, 4)));
    CHECK(bytes_of({set("WOAR", "", "", "u", 100)}, Id3v2Encoding::Utf16) == hex(ib::frame("WOAR", ib::b({'u'}), 0, 4)));
    CHECK(bytes_of({set("WXXX", "d", "", "u", 100)}, Id3v2Encoding::Latin1) == hex(ib::frame("WXXX", ib::b({0, 'd', 0, 'u'}), 0, 4)));
    CHECK(bytes_of({set("COMM", "d", "deu", "t", 100)}, Id3v2Encoding::Latin1) == hex(ib::frame("COMM", ib::b({0, 'd', 'e', 'u', 'd', 0, 't'}), 0, 4)));
    CHECK(bytes_of({set("USLT", "", "", "t", 100)}, Id3v2Encoding::Latin1) == hex(ib::frame("USLT", ib::b({0, 'X', 'X', 'X', 0, 't'}), 0, 4)));
    // a URL holds Latin-1 only
    Id3v2WriteOptions o = strict_options(4);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {set("WOAR", "", "", "\xE2\x82\xAC", 100)}, o); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {set("WOAR", "", "", "", 100)}, o); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {set("MCDI", "", "", "x", 100)}, o); }) == AG4_UNSUPPORTED);
    // no list in v2.3
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {set("TPE1", "", "", "A", 100), append("B", 100)}, strict_options(3)); }) == AG4_UNSUPPORTED);
    // a change of a frame that is gone is told
    const Id3v2Built gone = build_id3v2_changes(nullptr, src, {append("B", 100)}, o);
    CHECK(gone.frames.empty());
    CHECK(gone.warnings.size() == 1);
}

TEST_CASE("build_id3v2_changes: a further value on an opaque frame is refused, behind a replacement it goes behind the new text", "[id3v2w]") {
    Doc d(file_of(4, ib::frame("TPE1", cat({ib::b({0x2A}), ib::text("secret")}), 0x0004, 4)));
    REQUIRE(d.model().tags.size() == 1);
    const TagInstance& tag = d.model().tags[0];
    REQUIRE(tag.items.size() == 1);
    REQUIRE(tag.items[0].kind == ItemKind::Opaque);
    const MemorySource src = d.source();
    const auto change = [&](ItemOp op, const char* text) {
        ItemChange c;
        c.op = op;
        c.target = tag.items[0].id;
        c.text = text;
        return TagChange(std::move(c));
    };
    Id3v2WriteOptions o = strict_options(4);
    o.encoding = Id3v2Encoding::Latin1;
    CHECK(status_of([&] { (void)build_id3v2_changes(&tag, src, {change(ItemOp::AppendText, "more")}, o); }) == AG4_UNSUPPORTED);
    CHECK(hex(build_id3v2_changes(&tag, src, {change(ItemOp::ReplaceText, "new"), change(ItemOp::AppendText, "more")}, o).frames) == hex(ib::frame("TPE1", ib::b({0, 'n', 'e', 'w', 0, 'm', 'o', 'r', 'e'}), 0, 4)));
}

TEST_CASE("build_id3v2_changes: the refusals of a value and of a tag", "[id3v2w]") {
    Doc none(audio());
    const MemorySource src = none.source();
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, field_changes({{Field::TrackTotal, std::string("1/2")}}), strict_options()); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, field_changes({{Field::Rating, std::string("256")}}), strict_options()); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, field_changes({{Field::Title, std::string("\xE6\x97\xA5")}}), strict_options()); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, field_changes({{Field::Date, std::string("2020-05")}}), strict_options()); }) == AG4_VALUE_TOO_LARGE);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {}, strict_options(2)); }) == AG4_INVALID_ARGUMENT);
}

// ---- pictures (step 5): the APIC frame
// The vectors are the output of `py -3.11 -I tools\check\id3v2_write_selftest.py --vectors-apic` (name and hex): the APIC frames and bodies of tools/check/
// id3v2_write_selftest.py, written from ID3v2.3.0 4.15 and ID3v2.4.0 4.14 and checked against mutagen in both directions, and the expected frames of its tag-level cases.

namespace {

const std::map<std::string, std::string> kApicVectors = {
    {"v23_latin1_front_body",
     "00696d6167652f706e67000346726f6e740089504e470d0a1a0a0000000d49484452"},
    {"v23_latin1_front",
     "4150494300000022000000696d6167652f706e67000346726f6e740089504e470d0a1a0a0000000d49484452"},
    {"v23_latin1_accents_body",
     "00696d6167652f6a7065670004436166e920fc62657200ffd8ffe000104a46494600ffd9"},
    {"v23_latin1_accents",
     "4150494300000024000000696d6167652f6a7065670004436166e920fc62657200ffd8ffe000104a46494600ffd9"},
    {"v23_utf16_bom_body",
     "01696d6167652f706e670003fffe43006f007600650072002000ac2020002d4e000089504e470d0a1a0afffe00ffe00102"},
    {"v23_utf16_bom",
     "4150494300000031000001696d6167652f706e670003fffe43006f007600650072002000ac2020002d4e000089504e470d0a1a0afffe00ffe00102"},
    {"v23_utf16_empty_body",
     "01696d6167652f706e670003fffe000089504e470d0a1a0afffe00ffe00102"},
    {"v23_utf16_empty",
     "415049430000001f000001696d6167652f706e670003fffe000089504e470d0a1a0afffe00ffe00102"},
    {"v23_latin1_empty_body",
     "00696d6167652f676966000000474946383961"},
    {"v23_latin1_empty",
     "4150494300000013000000696d6167652f676966000000474946383961"},
    {"v24_utf8_body",
     "03696d6167652f6a7065670003436f76657220e282ac20e4b8ad00ffd8ffe000104a46494600ffd9"},
    {"v24_utf8",
     "4150494300000028000003696d6167652f6a7065670003436f76657220e282ac20e4b8ad00ffd8ffe000104a46494600ffd9"},
    {"v24_utf8_empty_body",
     "03696d6167652f706e6700140089504e470d0a1a0a0000000d49484452"},
    {"v24_utf8_empty",
     "415049430000001d000003696d6167652f706e6700140089504e470d0a1a0a0000000d49484452"},
    {"v24_utf16be_body",
     "02696d6167652f706e6700060043006f007600650072002020ac00204e2d000089504e470d0a1a0afffe00ffe00102"},
    {"v24_utf16be",
     "415049430000002f000002696d6167652f706e6700060043006f007600650072002020ac00204e2d000089504e470d0a1a0afffe00ffe00102"},
    {"v24_utf16be_empty_body",
     "02696d6167652f7765627000030000524946460000000057454250"},
    {"v24_utf16be_empty",
     "415049430000001b000002696d6167652f7765627000030000524946460000000057454250"},
    {"v24_utf16_bom_body",
     "01696d6167652f706e670003fffe7800000089504e470d0a1a0afffe00ffe00102"},
    {"v24_utf16_bom",
     "4150494300000021000001696d6167652f706e670003fffe7800000089504e470d0a1a0afffe00ffe00102"},
    {"v24_latin1_body",
     "00696d6167652f626d70000c6261636b00424d000000000000000000000000"},
    {"v24_latin1",
     "415049430000001f000000696d6167652f626d70000c6261636b00424d000000000000000000000000"},
    {"new_tag_only_picture_frames",
     "4150494300000022000003696d6167652f706e67000346726f6e740089504e470d0a1a0a0000000d49484452"},
    {"new_tag_only_picture_v23_frames",
     "415049430000002a000001696d6167652f706e670003fffe460072006f006e007400000089504e470d0a1a0a0000000d49484452"},
    {"field_add_field_input",
     "4944330400000000003d5452434b00000004000003352f39544954320000000500000353616d650000000000000000000000000000000000000000000000000000000000000000"},
    {"field_add_field_frames",
     "5452434b00000005000003332f3132544954320000000500000353616d654150494300000022000003696d6167652f706e67000346726f6e740089504e470d0a1a0a0000000d49484452"},
    {"v22_pic_and_add_input",
     "4944330200000000004154543200000a004f6c64205469746c6550494300001b00504e47036f6c640089504e470d0a1a0a0000000d49484452ffe000000000000000000000000000000000"},
    {"v22_pic_and_add_frames",
     "4150494300000026000001696d6167652f6a7065670004fffe4200610063006b000000ffd8ffe000104a46494600ffd9"},
    {"remove_and_add_same_description_input",
     "494433040000000000744150494300000022000003696d6167652f706e67000346726f6e740089504e470d0a1a0a0000000d49484452544954320000000500000353616d65415049430000001f000003696d6167652f6a70656700044261636b00ffd8ffe000104a46494600ffd900000000000000000000000000000000"},
    {"remove_and_add_same_description_frames",
     "544954320000000500000353616d65415049430000001f000003696d6167652f6a70656700044261636b00ffd8ffe000104a46494600ffd94150494300000020000003696d6167652f6a706567000346726f6e7400ffd8ffe000104a46494600ffd9"},
};

Bytes unhex(const std::string& s) {
    Bytes b;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (size_t i = 0; i + 1 < s.size(); i += 2) b.push_back(static_cast<std::byte>(digit(s[i]) * 16 + digit(s[i + 1])));
    return b;
}

Bytes vec(const std::string& name) { return unhex(kApicVectors.at(name)); }

struct ApicCase {
    const char* name;
    uint8_t version;
    Id3v2Encoding encoding;
    const char* mime;
    PictureType type;
    const char* description;   // UTF-8
    const char* data;          // hex
};

constexpr const char* kPngHead = "89504e470d0a1a0a0000000d49484452";
constexpr const char* kJpeg = "ffd8ffe000104a46494600ffd9";
constexpr const char* kPng15 = "89504e470d0a1a0afffe00ffe00102";
constexpr const char* kEuroEtc = "Cover \xE2\x82\xAC \xE4\xB8\xAD";   // not representable in ISO-8859-1

const ApicCase kApicCases[] = {
    {"v23_latin1_front", 3, Id3v2Encoding::Latin1, "image/png", PictureType::FrontCover, "Front", kPngHead},
    {"v23_latin1_accents", 3, Id3v2Encoding::Latin1, "image/jpeg", PictureType::BackCover, "Caf\xC3\xA9 \xC3\xBC" "ber", kJpeg},
    {"v23_utf16_bom", 3, Id3v2Encoding::Utf16, "image/png", PictureType::FrontCover, kEuroEtc, kPng15},
    {"v23_utf16_empty", 3, Id3v2Encoding::Utf16, "image/png", PictureType::FrontCover, "", kPng15},
    {"v23_latin1_empty", 3, Id3v2Encoding::Latin1, "image/gif", PictureType::Other, "", "474946383961"},
    {"v24_utf8", 4, Id3v2Encoding::Utf8, "image/jpeg", PictureType::FrontCover, kEuroEtc, kJpeg},
    {"v24_utf8_empty", 4, Id3v2Encoding::Utf8, "image/png", PictureType::PublisherLogo, "", kPngHead},
    {"v24_utf16be", 4, Id3v2Encoding::Utf16Be, "image/png", PictureType::Media, kEuroEtc, kPng15},
    {"v24_utf16be_empty", 4, Id3v2Encoding::Utf16Be, "image/webp", PictureType::FrontCover, "", "524946460000000057454250"},
    {"v24_utf16_bom", 4, Id3v2Encoding::Utf16, "image/png", PictureType::FrontCover, "x", kPng15},
    {"v24_latin1", 4, Id3v2Encoding::Latin1, "image/bmp", PictureType::Lyricist, "back", "424d000000000000000000000000"},
};

ImageFormat format_of_mime(const std::string& mime) {
    if (mime == "image/png") return ImageFormat::Png;
    if (mime == "image/jpeg") return ImageFormat::Jpeg;
    if (mime == "image/gif") return ImageFormat::Gif;
    if (mime == "image/bmp") return ImageFormat::Bmp;
    if (mime == "image/webp") return ImageFormat::WebP;
    return ImageFormat::Unknown;
}

TagChange add_picture(uint64_t target, const std::string& mime, PictureType type, const std::string& description, const Bytes& data, bool withdrawn = false) {
    ItemChange c;
    c.op = ItemOp::AddPicture;
    c.target = target;
    c.key = "APIC";
    c.description = description;
    c.picture.type = type;
    c.picture.mime = mime;
    c.picture.format = format_of_mime(mime);
    c.bytes = data;
    c.withdrawn = withdrawn;
    return TagChange(std::move(c));
}

TagChange add_picture(uint64_t target, const ApicCase& a, bool withdrawn = false) { return add_picture(target, a.mime, a.type, a.description, unhex(a.data), withdrawn); }

Id3v2WriteOptions picture_options(uint8_t version, Id3v2Encoding encoding) {
    Id3v2WriteOptions o;
    o.version = version;
    o.encoding = encoding;
    o.strict = true;
    return o;
}

// An MP3 file whose tag is the tag bytes of a vector.
Bytes file_with_tag(const std::string& vector_name) { return cat({vec(vector_name), audio()}); }

}  // namespace

TEST_CASE("build_id3v2_changes: an AddPicture in a new tag is the APIC frame of the reference, in every encoding of both versions", "[id3v2-write][picture]") {
    Doc none(audio());
    const MemorySource src = none.source();
    for (const ApicCase& a : kApicCases) {
        INFO(a.name);
        const Id3v2Built b = build_id3v2_changes(nullptr, src, {add_picture(100, a)}, picture_options(a.version, a.encoding));
        CHECK(hex(b.frames) == hex(vec(a.name)));
        CHECK(b.version == a.version);
        CHECK(b.warnings.empty());
        CHECK_FALSE(b.unchanged);
        // the frame is its body behind the ten bytes of the header
        CHECK(hex(slice(b.frames, 10, b.frames.size() - 10)) == hex(vec(std::string(a.name) + "_body")));
    }
}

TEST_CASE("build_id3v2_changes: ID3v2.3 has no UTF-8 and no UTF-16BE: the description is UTF-16 with a byte order mark, as for a text frame, with the warning", "[id3v2-write][picture]") {
    Doc none(audio());
    const MemorySource src = none.source();
    const ApicCase& a = kApicCases[2];   // v23_utf16_bom: the same picture
    REQUIRE(std::string(a.name) == "v23_utf16_bom");
    for (const Id3v2Encoding configured : {Id3v2Encoding::Utf8, Id3v2Encoding::Utf16Be}) {
        const Id3v2Built b = build_id3v2_changes(nullptr, src, {add_picture(100, a)}, picture_options(3, configured));
        CHECK(hex(b.frames) == hex(vec("v23_utf16_bom")));
        CHECK(mentions(b.warnings, "UTF-16"));
        CHECK(b.warnings.size() == 1);
    }
}

TEST_CASE("build_id3v2_changes: a description the encoding cannot hold is not representable", "[id3v2-write][picture]") {
    Doc none(audio());
    const MemorySource src = none.source();
    for (const uint8_t version : {uint8_t{3}, uint8_t{4}}) {
        CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {add_picture(100, "image/png", PictureType::FrontCover, kEuroEtc, unhex(kPngHead))}, picture_options(version, Id3v2Encoding::Latin1)); }) ==
              AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {add_picture(100, "image/png", PictureType::FrontCover, "\xE4\xB8\xAD", unhex(kPngHead))}, picture_options(version, Id3v2Encoding::Latin1)); }) ==
              AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {add_picture(100, "image/png", PictureType::FrontCover, "bad\xFF", unhex(kPngHead))}, picture_options(version, Id3v2Encoding::Utf8)); }) ==
              AG4_VALUE_NOT_REPRESENTABLE);
    }
}

TEST_CASE("build_id3v2_changes: an AddPicture without its image or key, or with a type above 20, is an internal error", "[id3v2-write][picture]") {
    Doc none(audio());
    const MemorySource src = none.source();
    const Id3v2WriteOptions o = picture_options(4, Id3v2Encoding::Utf8);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {add_picture(100, "image/png", PictureType::FrontCover, "", {})}, o); }) == AG4_INTERNAL);
    TagChange wrong_type = add_picture(100, "image/png", PictureType::FrontCover, "", unhex(kPngHead));
    std::get<ItemChange>(wrong_type).picture.type = static_cast<PictureType>(21);
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {wrong_type}, o); }) == AG4_INTERNAL);
    TagChange wrong_key = add_picture(100, "image/png", PictureType::FrontCover, "", unhex(kPngHead));
    std::get<ItemChange>(wrong_key).key = "PICTURE";
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, src, {wrong_key}, o); }) == AG4_INTERNAL);
}

TEST_CASE("build_id3v2_changes: the picture goes behind the frames of the tag; a field change breaks around it as any item change does", "[id3v2-write][picture]") {
    const Id3v2WriteOptions o = picture_options(4, Id3v2Encoding::Utf8);
    const Bytes front = vec("new_tag_only_picture_frames");   // v2.4, UTF-8, "Front", the 16 bytes of a PNG head
    {   // a new tag holding only a picture, v2.4 and v2.3
        Doc none(audio());
        const MemorySource src = none.source();
        CHECK(hex(build_id3v2_changes(nullptr, src, {add_picture(100, "image/png", PictureType::FrontCover, "Front", unhex(kPngHead))}, o).frames) == hex(front));
        CHECK(hex(build_id3v2_changes(nullptr, src, {add_picture(100, "image/png", PictureType::FrontCover, "Front", unhex(kPngHead))}, picture_options(3, Id3v2Encoding::Utf16)).frames) ==
              hex(vec("new_tag_only_picture_v23_frames")));
    }
    {   // [Track, add, TrackTotal] on a tag with TRCK "5/9" and TIT2: TRCK changes in place, the picture is the last frame
        Doc d(file_with_tag("field_add_field_input"));
        REQUIRE(d.model().tags.size() == 1);
        const MemorySource src = d.source();
        const std::vector<TagChange> changes = {FieldEdit{Field::Track, std::string("3")}, add_picture(100, "image/png", PictureType::FrontCover, "Front", unhex(kPngHead)),
                                                FieldEdit{Field::TrackTotal, std::string("12")}};
        const Id3v2Built b = build_id3v2_changes(&d.model().tags[0], src, changes, o);
        CHECK(hex(b.frames) == hex(vec("field_add_field_frames")));
        CHECK_FALSE(b.unchanged);
        // withdrawn (P3): the same without the frame of the picture
        const std::vector<TagChange> withdrawn = {FieldEdit{Field::Track, std::string("3")}, add_picture(100, "image/png", PictureType::FrontCover, "Front", unhex(kPngHead), true),
                                                  FieldEdit{Field::TrackTotal, std::string("12")}};
        const Id3v2Built w = build_id3v2_changes(&d.model().tags[0], src, withdrawn, o);
        CHECK(hex(w.frames) == hex(slice(b.frames, 0, b.frames.size() - front.size())));
        CHECK_FALSE(w.unchanged);   // TRCK changed
    }
}

TEST_CASE("build_id3v2_changes: a withdrawn AddPicture writes nothing and leaves the tag unchanged", "[id3v2-write][picture]") {
    const Id3v2WriteOptions o = picture_options(4, Id3v2Encoding::Utf8);
    Doc d(file_with_tag("field_add_field_input"));
    REQUIRE(d.model().tags.size() == 1);
    const MemorySource src = d.source();
    const TagChange add = add_picture(100, "image/png", PictureType::FrontCover, "Front", unhex(kPngHead));
    CHECK_FALSE(build_id3v2_changes(&d.model().tags[0], src, {add}, o).unchanged);
    const Id3v2Built w = build_id3v2_changes(&d.model().tags[0], src, {add_picture(100, "image/png", PictureType::FrontCover, "Front", unhex(kPngHead), true)}, o);
    CHECK(w.unchanged);
    CHECK(w.warnings.empty());
    Doc none(audio());
    const MemorySource none_src = none.source();
    CHECK(build_id3v2_changes(nullptr, none_src, {add_picture(100, "image/png", PictureType::FrontCover, "Front", unhex(kPngHead), true)}, o).frames.empty());
    // a withdrawn picture is not even checked against the encoding
    CHECK(build_id3v2_changes(nullptr, none_src, {add_picture(100, "image/png", PictureType::FrontCover, kEuroEtc, unhex(kPngHead), true)}, picture_options(4, Id3v2Encoding::Latin1)).frames.empty());
}

TEST_CASE("build_id3v2_changes: an item operation the codec does not know is an internal error, never a silent copy of the tag (P4)", "[id3v2-write][picture]") {
    // review of Task 2: the other codecs throw behind their switch; the ID3v2 editor did nothing, so the tag read as unchanged and was copied
    const Id3v2WriteOptions o = picture_options(4, Id3v2Encoding::Utf8);
    Doc d(file_with_tag("field_add_field_input"));
    REQUIRE(d.model().tags.size() == 1);
    const MemorySource src = d.source();
    ItemChange unknown;
    unknown.op = static_cast<ItemOp>(99);
    unknown.target = 100;
    unknown.key = "APIC";
    CHECK(status_of([&] { (void)build_id3v2_changes(&d.model().tags[0], src, {TagChange(unknown)}, o); }) == AG4_INTERNAL);
    Doc none(audio());
    const MemorySource none_src = none.source();
    CHECK(status_of([&] { (void)build_id3v2_changes(nullptr, none_src, {TagChange(unknown)}, o); }) == AG4_INTERNAL);
}

TEST_CASE("build_id3v2_changes: removing a picture and adding one with its description puts the new one at the end of the tag", "[id3v2-write][picture]") {
    const Id3v2WriteOptions o = picture_options(4, Id3v2Encoding::Utf8);
    Doc d(file_with_tag("remove_and_add_same_description_input"));
    REQUIRE(d.model().tags.size() == 1);
    const TagInstance& tag = d.model().tags[0];
    const Item* front = nullptr;
    for (const Item& i : tag.items)
        if (i.key == "APIC" && i.description == "Front") front = &i;
    REQUIRE(front != nullptr);
    const MemorySource src = d.source();
    ItemChange remove;
    remove.op = ItemOp::Remove;
    remove.target = front->id;
    const Id3v2Built b = build_id3v2_changes(&tag, src, {TagChange(remove), add_picture(100, "image/jpeg", PictureType::FrontCover, "Front", unhex(kJpeg))}, o);
    CHECK(hex(b.frames) == hex(vec("remove_and_add_same_description_frames")));
}

TEST_CASE("build_id3v2_changes: a v2.2 tag with a PIC and an AddPicture is written in the configured version, the picture last", "[id3v2-write][picture]") {
    Doc d(file_with_tag("v22_pic_and_add_input"));
    REQUIRE(d.model().tags.size() == 1);
    REQUIRE(d.model().tags[0].version_major == 2);
    const MemorySource src = d.source();
    const Id3v2Built b = build_id3v2_changes(&d.model().tags[0], src, {add_picture(100, "image/jpeg", PictureType::BackCover, "Back", unhex(kJpeg))}, picture_options(3, Id3v2Encoding::Utf16));
    CHECK(b.version == 3);
    // rule 7: the PIC becomes an APIC with the media type image/png (the v2.2 image format PNG), and the title keeps its bytes
    const Bytes converted = cat({ib::frame("TIT2", ib::b({0, 'O', 'l', 'd', ' ', 'T', 'i', 't', 'l', 'e'}), 0, 3),
                                 ib::frame("APIC", cat({ib::b({0}), ib::text("image/png"), ib::b({0, 3}), ib::text("old"), ib::b({0}), unhex("89504e470d0a1a0a0000000d49484452ffe0")}), 0, 3)});
    CHECK(hex(b.frames) == hex(cat({converted, vec("v22_pic_and_add_frames")})));
    CHECK(mentions(b.warnings, "ID3v2.2 tag was converted"));
    CHECK_FALSE(b.unchanged);
}

TEST_CASE("export ID3v2 tags with pictures for the mutagen self-check", "[.id3v2-write-export]") {
    const std::string dir_name = env_var("AG4_EXPORT_DIR");
    if (dir_name.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    const fs::path dir(dir_name);
    fs::create_directories(dir);
    struct Export {
        const char* name;
        uint8_t version;
        Id3v2Encoding encoding;
        std::vector<ApicCase> pictures;
    };
    const std::vector<Export> exports = {
        {"apic_v23_utf16", 3, Id3v2Encoding::Utf16, {kApicCases[2], kApicCases[3]}},
        {"apic_v23_latin1", 3, Id3v2Encoding::Latin1, {kApicCases[0], kApicCases[1], kApicCases[4]}},
        {"apic_v23_utf8_configured", 3, Id3v2Encoding::Utf8, {kApicCases[2]}},
        {"apic_v24_utf8", 4, Id3v2Encoding::Utf8, {kApicCases[5], kApicCases[6]}},
        {"apic_v24_utf16be", 4, Id3v2Encoding::Utf16Be, {kApicCases[7], kApicCases[8]}},
        {"apic_v24_utf16", 4, Id3v2Encoding::Utf16, {kApicCases[9]}},
        {"apic_v24_latin1", 4, Id3v2Encoding::Latin1, {kApicCases[10]}},
    };
    for (const Export& e : exports) {
        Doc none(audio());
        const MemorySource src = none.source();
        std::vector<TagChange> changes;
        uint64_t id = 100;
        for (const ApicCase& a : e.pictures) changes.push_back(add_picture(id++, a));
        const Id3v2Built b = build_id3v2_changes(nullptr, src, changes, picture_options(e.version, e.encoding));
        const uint64_t total = id3v2_min_size(b) + 100;
        write_file(dir / (std::string(e.name) + ".id3"), finish_id3v2_tag(b, total));
        // the encoding of the frames: ID3v2.3 has no UTF-8 and no UTF-16BE
        const Id3v2Encoding effective = (e.version == 3 && (e.encoding == Id3v2Encoding::Utf8 || e.encoding == Id3v2Encoding::Utf16Be)) ? Id3v2Encoding::Utf16 : e.encoding;
        const char* name = "latin1";
        if (effective == Id3v2Encoding::Utf16) name = "utf16";
        if (effective == Id3v2Encoding::Utf16Be) name = "utf16be";
        if (effective == Id3v2Encoding::Utf8) name = "utf8";
        std::ostringstream o;
        o << "{\"version\": " << int(e.version) << ", \"size\": " << total << ", \"encoding\": " << static_cast<int>(static_cast<unsigned>(effective) - 1) << ", \"sets\": [], \"pictures\": [";
        bool first = true;
        for (const ApicCase& a : e.pictures) {
            o << (first ? "" : ", ") << "{\"mime\": " << json_string(a.mime) << ", \"type\": " << static_cast<int>(a.type) << ", \"description\": " << json_string(a.description)
              << ", \"encoding\": \"" << name << "\", \"data\": \"" << a.data << "\"}";
            first = false;
        }
        o << "]}\n";
        const std::string j = o.str();
        write_file(dir / (std::string(e.name) + ".json"), Bytes(reinterpret_cast<const std::byte*>(j.data()), reinterpret_cast<const std::byte*>(j.data()) + j.size()));
    }
    WARN("exported " << exports.size() << " tags with pictures to " << dir.string());
}
