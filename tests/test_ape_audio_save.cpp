// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing the tags of Monkey's Audio and WavPack files through the C API (step 7a).  The expected files are those of tools/check/around_audio_reference.py
// (tests/data/around_audio/vectors.txt, checked against mutagen by its selftest); the rest is built by bytes here.
#include "catch2/catch_amalgamated.hpp"

#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "support/ape_builder.hpp"
#include "support/executor_fixture.hpp"
#include "support/picture_checks.hpp"
#include "support/tag_save.hpp"
#include "support/tempdir.hpp"
#include "support/wavpack_builder.hpp"
#include "support/write_checks.hpp"
#include "write/ape_audio_plan.hpp"
#include "write/executor.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace apeb = testsupport::apeb;
namespace wvb = testsupport::wvb;
namespace wc = writecheck;

using namespace tagsave;

enum class Kind { Ape, WavPack };

struct Song : TagFile {
    Song(const Bytes& bytes, Kind kind) : TagFile(bytes, kind == Kind::Ape ? "song.ape" : "song.wv") {}
};

// ---- files of the builders

struct Around {
    bool ape = false, id3v1 = false;
    uint32_t ape_version = 2000;
    Bytes front;
};

Bytes song(Kind kind, const Around& a) {
    if (kind == Kind::Ape) {
        apeb::Spec s;
        s.ape_tag = a.ape;
        s.id3v1 = a.id3v1;
        s.ape_version = a.ape_version;
        s.front = a.front;
        return apeb::build(s).bytes;
    }
    wvb::Params p;
    p.tags.ape_tag = a.ape;
    p.tags.id3v1 = a.id3v1;
    p.tags.ape_version = a.ape_version;
    p.tags.front = a.front;
    return wvb::build(p).bytes;
}

// The audio is cut off by 20 bytes; nothing behind it.
Bytes cut_song(Kind kind) {
    Bytes b = song(kind, {});
    b.resize(b.size() - 20);
    return b;
}

}  // namespace

TEST_CASE("ape and wavpack: the calls per tag write the files of the reference", "[ape-audio][tag-edit]") {
    check_vectors([](const Vector& v) { return (v.kind == "ape" || v.kind == "wavpack") && !has_general_field(v); }, 160);
}

// ---- a new APE v1 tag (A9 of the audit "the caller decides"); raw AAC in test_aac_save.cpp, MPEG audio in test_tag_edit_api.cpp

TEST_CASE("mpeg: a new APE v1 tag: the files of the reference", "[ape1][tag-edit]") {
    check_vectors([](const Vector& v) { return v.kind == "mpeg"; }, 30);
}

// An APE tag that could be taken for an ID3v1 tag (131 bytes long; "TAG" at EOF-128) reads back as the APE v1 tag that was written.
TEST_CASE("a new APE v1 tag at the end of a file reads back, also where it looks like an ID3v1 tag (EOF-131)", "[ape1][tag-edit]") {
    static const std::map<std::string, std::string> kNames = {{"ape", "song.ape"}, {"wavpack", "song.wv"}, {"adts", "song.aac"}, {"adif", "song.aac"}, {"mpeg", "song.mp3"}};
    size_t run = 0;
    for (const Vector& v : load_vectors()) {
        const bool of_131 = v.name.find("/add_ape1_131") != std::string::npos;
        if (!of_131 && v.name.find("/add_ape1_tag_at_128") == std::string::npos) continue;
        if (kNames.find(v.kind) == kNames.end()) continue;   // FLAC, WAV and AIFF: test_outer_tags_save.cpp
        INFO(v.name);
        ++run;
        const TagFile saved(v.input, kNames.at(v.kind));
        CHECK(constant_name(run_calls(saved.h, v.calls)) == "AG4_OK");
        const TagFile s(saved.contents(), kNames.at(v.kind));   // opened again: what stands in the file, not what the save installed
        const int64_t ape = ape_of(s.h);
        REQUIRE(ape != 0);
        CHECK(tag_of(s.h, {AG4_TAG_APE1}) == ape);
        CHECK(tag_field(s.h, ape, AG4_FIELD_TITLE) == (of_131 ? std::string(85, 'x') : "TAG" + std::string(93, 'x')));
        const bool behind = v.name.find("id3v1/add") != std::string::npos;   // the files that end with an ID3v1 tag
        CHECK((tag_of(s.h, {AG4_TAG_ID3V1}) != 0) == behind);
        CHECK((tag_of(s.h, {AG4_TAG_LYRICS3V2}) != 0) == (v.name.find("lyrics3") != std::string::npos));
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(s.h.file, ape, &info, nullptr) == AG4_OK);
        if (of_131) CHECK(info.length == 131);
    }
    CHECK(run == 30);   // two lengths, the files without an APE tag, five kinds
}

TEST_CASE("ape and wavpack: a new APE v1 tag takes ASCII, no binary item and no picture, and is the one APE tag", "[ape1][ape-audio][tag-edit][picture]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const auto* data = reinterpret_cast<const uint8_t*>(image.data());
    const Bytes before = song(kind, {});
    const Song s(before, kind);
    int64_t id = 0, other = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_APE1, &id, nullptr) == AG4_OK);
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_APE1, &other, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_APE2, &other, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "\xC3\x84", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_item_text(s.h.file, id, "Mood", nullptr, nullptr, "\xC3\x84", nullptr, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(s.h.file, id, "Mood", nullptr, nullptr, "calm", &item, nullptr) == AG4_OK);
    CHECK(ag4_append_item_text(s.h.file, item, "\xC3\x84", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_replace_item_text(s.h.file, item, "\xC3\x84", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    const uint8_t one[1] = {1};
    CHECK(ag4_set_item_bytes(s.h.file, id, "Data", nullptr, one, 1, nullptr, nullptr) == AG4_UNSUPPORTED);
    ag4_error* e = nullptr;
    CHECK(ag4_add_picture(s.h.file, id, 3, "front", data, static_cast<int32_t>(image.size()), nullptr, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e).find("an APE v1 tag knows no binary items: it takes no picture") != std::string::npos);
    CHECK(s.contents() == before);
}

// The general fields go into the new tag like into a v1 tag the file holds; what it cannot hold is refused by the save, and nothing is written.
TEST_CASE("ape and wavpack: the general fields go into a new APE v1 tag", "[ape1][ape-audio][set-field]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes before = song(kind, {});
    const Song s(before, kind);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_APE1, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "\xC3\x84", nullptr) == AG4_OK);
    CHECK(save(s.h) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(s.contents() == before);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "Plain", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    const int64_t ape = tag_of(s.h, {AG4_TAG_APE1});
    REQUIRE(ape != 0);
    CHECK(tag_field(s.h, ape, AG4_FIELD_TITLE) == "Plain");
}

// Remove one version and create the other in one set, with Lyrics3 and ID3v1 behind the tag: both stay behind the new one.
TEST_CASE("ape and wavpack: an APE tag of one version replaces one of the other in one set", "[ape1][ape-audio][tag-edit]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const uint32_t from = GENERATE(1000u, 2000u);
    const Bytes lyrics = wc::mb::text("LYRICSBEGINLYR00005hello000024LYRICS200");
    const Bytes end = cat(lyrics, wc::id3v1_tag("V1", "V1"));
    const Bytes body = song(kind, {});
    const Song s(cat(song(kind, {true, false, from, {}}), end), kind);
    REQUIRE(tag_of(s.h, {from == 1000 ? AG4_TAG_APE1 : AG4_TAG_APE2}) != 0);
    const int32_t to = from == 1000 ? AG4_TAG_APE2 : AG4_TAG_APE1;
    int64_t id = 0;
    CHECK(ag4_add_tag(s.h.file, to, &id, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    REQUIRE(ag4_add_tag(s.h.file, to, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "Fresh", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    const Bytes now = s.contents();
    REQUIRE(now.size() > body.size() + end.size());
    CHECK(Bytes(now.begin(), now.begin() + static_cast<std::ptrdiff_t>(body.size())) == body);
    CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(end.size()), now.end()) == end);
    const TagFile back(now, kind == Kind::Ape ? "song.ape" : "song.wv");
    const int64_t ape = tag_of(back.h, {to});
    REQUIRE(ape != 0);
    CHECK(tag_field(back.h, ape, AG4_FIELD_TITLE) == "Fresh");
    CHECK(tag_of(back.h, {AG4_TAG_LYRICS3V2}) != 0);
    CHECK(tag_of(back.h, {AG4_TAG_ID3V1}) != 0);
}

TEST_CASE("ape and wavpack: ID3v2, APE v2 and ID3v1 can be created, once each", "[ape-audio][tag-edit]") {
    const auto [kind, name] = GENERATE(table<Kind, std::string>({{Kind::Ape, "a Monkey's Audio file"}, {Kind::WavPack, "a WavPack file"}}));
    const int32_t v2 = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4);
    const Bytes audio = song(kind, {});
    const Song s(audio, kind);
    for (const int32_t type : {AG4_TAG_VORBIS_COMMENT, AG4_TAG_RIFF_INFO}) {
        INFO(type);
        int64_t id = 0;
        ag4_error* e = nullptr;
        CHECK(ag4_add_tag(s.h.file, type, &id, &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == "a tag of this type cannot be created in " + name);
    }
    for (const int32_t type : {int32_t{AG4_TAG_ID3V1}, int32_t{AG4_TAG_APE2}, v2}) {
        int64_t id = 0;
        REQUIRE(ag4_add_tag(s.h.file, type, &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    }
    REQUIRE(save(s.h) == AG4_OK);
    for (const int64_t tag : {id3v2_of(s.h), ape_of(s.h), tag_of(s.h, {AG4_TAG_ID3V1})}) {
        REQUIRE(tag != 0);
        CHECK(tag_field(s.h, tag, AG4_FIELD_TITLE) == "T");
    }
    int64_t second = 0;   // all versions of ID3v2 are one type
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_ID3V2_3, &second, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_ID3V2_4, &second, nullptr) == AG4_UNSUPPORTED);
}

TEST_CASE("ape and wavpack: a picture goes into a new ID3v2 tag", "[ape-audio][tag-edit][picture]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const Bytes audio = song(kind, {});
    const Song s(audio, kind);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_ID3V2_3, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_add_picture(s.h.file, id, 3, "front", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(pictest::read_pictures(s.h.file).size() == 1);
    const Bytes now = s.contents();
    CHECK(std::search(now.begin(), now.end(), image.begin(), image.end()) != now.end());
    CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(audio.size()), now.end()) == audio);
}

TEST_CASE("ape and wavpack: the save of a new ID3v2 tag says that other programs may not open the file, and is no warning", "[ape-audio][tag-edit]") {
    const auto [kind, name] = GENERATE(table<Kind, std::string>({{Kind::Ape, "a Monkey's Audio file"}, {Kind::WavPack, "a WavPack file"}}));
    const std::string hint = "info\tother programs may not open " + name + " that begins with an ID3v2 tag";
    const Song s(song(kind, {}), kind);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_ID3V2_3, &id, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);   // without a frame the tag is not written
    CHECK(messages(s.h).find(hint) == std::string::npos);
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_ID3V2_3, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    CHECK(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find(hint) != std::string::npos);
    REQUIRE(ag4_set_tag_field(s.h.file, id3v2_of(s.h), AG4_FIELD_TITLE, "U", nullptr) == AG4_OK);
    CHECK(save(s.h) == AG4_OK);   // the tag was there
    CHECK(messages(s.h).find(hint) == std::string::npos);
}

TEST_CASE("ape and wavpack: a new ID3v2 tag beside a general field: each value where it was put (R3)", "[ape-audio][set-field]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const bool field_first = GENERATE(false, true);
    const Song s(song(kind, {}), kind);
    const auto field = [&] { REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "field", nullptr) == AG4_OK); };
    if (field_first) field();
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_ID3V2_4, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "tag", nullptr) == AG4_OK);
    if (!field_first) field();
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, id3v2_of(s.h), AG4_FIELD_TITLE) == "tag");
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "field");
}

TEST_CASE("an APE tag at the start is changed where it stands: every saved file is the file of the reference (A4)", "[ape-start][tag-edit]") {
    check_vectors([](const Vector& v) { return split(v.name, '/').at(2).rfind("start_", 0) == 0; }, 215);
}

TEST_CASE("ape and wavpack: the general fields stay refused beside an APE tag at the start, also when the set changes that tag", "[ape-start][ape-audio][set-field]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const bool field_first = GENERATE(false, true);
    const Bytes before = song(kind, {false, false, 2000, new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("Start")))});
    const Song s(before, kind);
    if (field_first) REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_ALBUM, "Album", nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(s.h.file, ape_of(s.h), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    if (!field_first) REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_ALBUM, "Album", nullptr) == AG4_OK);
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(s.h.file, nullptr, nullptr, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e) == "the general fields are not written while an APE tag stands at the start of the file");
    CHECK(s.contents() == before);
}

TEST_CASE("ape and wavpack: a new ID3v2 tag in front of an APE tag at the start", "[ape-audio][tag-edit]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes before = song(kind, {false, false, 2000, new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("Start")))});
    const Song s(before, kind);
    REQUIRE(ape_of(s.h) != 0);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_ID3V2_3, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, id3v2_of(s.h), AG4_FIELD_TITLE) == "New");
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "Start");
    const Bytes now = s.contents();
    REQUIRE(now.size() > before.size());
    CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(before.size()), now.end()) == before);
}

TEST_CASE("ape and wavpack: an ID3v2 tag in front is changed, also when it grows, and removed", "[ape-audio][tag-edit]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes front = wc::id3v2_tag(200, "Old title", "Old artist");
    const Bytes rest = song(kind, {true, true, 2000, {}});
    const Song s(cat(front, rest), kind);
    const int64_t v2 = tag_of(s.h, {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4});
    REQUIRE(v2 != 0);
    REQUIRE(ag4_set_tag_field(s.h.file, v2, AG4_FIELD_TITLE, std::string(3000, 'x').c_str(), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    Bytes now = s.contents();
    REQUIRE(now.size() > front.size() + rest.size() + 2000);
    CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(rest.size()), now.end()) == rest);
    REQUIRE(ag4_remove_tag(s.h.file, tag_of(s.h, {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4}), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == rest);
}

TEST_CASE("ape and wavpack: an ID3v1 tag in front of the APE tag is audio and stays", "[ape-audio][tag-edit]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes body = cat(song(kind, {}), wc::id3v1_tag("Inside", "Inside"));
    const Song s(cat(body, wc::ape_tag("Title", "Old")), kind);
    REQUIRE(tag_of(s.h, {AG4_TAG_ID3V1}) == 0);
    REQUIRE(ag4_set_tag_field(s.h.file, ape_of(s.h), AG4_FIELD_TITLE, "New title", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    const Bytes now = s.contents();
    CHECK(Bytes(now.begin(), now.begin() + static_cast<std::ptrdiff_t>(body.size())) == body);
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "New title");
}

TEST_CASE("ape and wavpack: a picture goes into an APE v2 tag, not into an APE v1 tag", "[ape-audio][tag-edit][picture]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const auto* data = reinterpret_cast<const uint8_t*>(image.data());
    const auto size = static_cast<int32_t>(image.size());
    {
        const Bytes before = song(kind, {});
        const Song s(before, kind);
        int64_t id = 0;
        REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_APE2, &id, nullptr) == AG4_OK);
        REQUIRE(ag4_add_picture(s.h.file, id, 3, "front", data, size, nullptr, nullptr) == AG4_OK);
        REQUIRE(save(s.h) == AG4_OK);
        CHECK(s.contents() == cat(before, new_ape_tag(pictest::ape_cover_item(3, "front", image))));
    }
    const Bytes before = song(kind, {true, false, 1000, {}});
    const Song s(before, kind);
    ag4_error* e = nullptr;
    CHECK(ag4_add_picture(s.h.file, ape_of(s.h), 3, "front", data, size, nullptr, &e) == AG4_UNSUPPORTED);
    const std::string where = std::string(kind == Kind::Ape ? "in a Monkey's Audio file" : "in a WavPack file") + " pictures go into an ID3v2 tag or an APE v2 tag)";
    const std::string message = message_of(e);
    REQUIRE(message.size() > where.size());
    CHECK(message.substr(message.size() - where.size()) == where);   // to its end: the tag may stand anywhere
}

TEST_CASE("ape and wavpack: a tag behind audio that is cut off is written with a warning (B8), a removal without one", "[ape-audio][tag-edit]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const char* const kWarning = "the audio is cut off: it should reach past the tags at the end of the file";
    const Bytes before = cut_song(kind);
    const Song s(before, kind);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_APE2, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK_WITH_WARNINGS);
    CHECK(messages(s.h).find(kWarning) != std::string::npos);
    CHECK(s.contents().size() > before.size());
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find("cut off") == std::string::npos);
    CHECK(s.contents() == before);

    const Song whole(song(kind, {true, false, 2000, {}}), kind);   // a whole file: no warning
    REQUIRE(ag4_set_tag_field(whole.h.file, ape_of(whole.h), AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    REQUIRE(save(whole.h) == AG4_OK);
    CHECK(messages(whole.h).find("cut off") == std::string::npos);
}

TEST_CASE("ape: a new tag that would fill a cut seek table is refused and nothing is written (Q7)", "[ape-audio][tag-edit]") {
    const apeb::Built b = apeb::build(apeb::Spec{});
    const Bytes before(b.bytes.begin(), b.bytes.begin() + static_cast<std::ptrdiff_t>(b.seek_table_offset + 2));
    const Song s(before, Kind::Ape);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_ID3V1, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    CHECK(save(s.h) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(s.contents() == before);
}

TEST_CASE("ape and wavpack: junk in front of the audio stays, and the new file is recognised again", "[ape-audio][tag-edit]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes before = song(kind, {false, false, 2000, Bytes(5000, std::byte{0x55})});
    const Song s(before, kind);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_APE2, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "Old", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == cat(before, new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("Old")))));
}

TEST_CASE("ape and wavpack: in place for a value of the same length, a new tag never", "[ape-audio][tag-edit]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes audio = song(kind, {});
    const Song s(cat(audio, wc::ape_tag("Title", "Old")), kind);
    REQUIRE(ag4_set_tag_field(s.h.file, ape_of(s.h), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_save_report report{};
    report.struct_size = sizeof report;
    REQUIRE(save(s.h, AG4_WRITE_IN_PLACE_ONLY, &report) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_IN_PLACE);
    CHECK(s.contents() == cat(audio, wc::ape_tag("Title", "New")));
    int64_t id = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_ID3V1, &id, nullptr) == AG4_OK);
    CHECK(save(s.h, AG4_WRITE_IN_PLACE_ONLY) == AG4_UNSUPPORTED);
}

// The planner refuses such a plan (check B), so the executor gets the plan of the same file without the four bytes, as in test_executor.cpp.
TEST_CASE("executor: Monkey's Audio and WavPack: a new tag that makes the reader take the end of the audio for a tag is refused", "[ape-audio][executor]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    // so long that the lost bytes do not change the average bitrate, which the comparison of the models would find first
    wvb::Params p;
    p.bitstream_bytes = 400;
    p.total_samples = 4'000'000'000;
    apeb::Spec a;
    a.blocks_per_frame = 1'000'000'000;
    const Bytes clean = kind == Kind::Ape ? apeb::build(a).bytes : wvb::build(p).bytes;
    Bytes marked = clean;
    REQUIRE(marked.size() > 400);
    for (size_t i = 0; i < 4; ++i) marked[marked.size() - 227 + i] = static_cast<std::byte>("TAG+"[i]);
    ag4::ConfigValues config;
    config.assign_int(AG4_OPT_VERIFY, AG4_VERIFY_STRUCTURE);
    const auto model_of = [&](const Bytes& b) {
        const ag4::MemorySource src{std::span<const std::byte>(b)};
        return ag4::read_model(src, kind == Kind::Ape ? "ape" : "wv", config, false);
    };
    ag4::TagEdits edits;
    edits.add_new(uint64_t{1} << 41, ag4::TagType::Id3v1);
    edits.append(uint64_t{1} << 41, ag4::FieldEdit{ag4::Field::Title, std::string("New")});
    const auto plan_of = [&](const Bytes& b) {
        const ag4::MemorySource src{std::span<const std::byte>(b)};
        return ag4::plan_ape_audio_tags(model_of(b), src, ag4::ResolvedEdits(edits), config);
    };
    CHECK(wc::status_of([&] { (void)plan_of(marked); }) == AG4_VALUE_NOT_REPRESENTABLE);

    const ag4::WritePlan plan = plan_of(clean);
    const ag4::FileModel model = model_of(marked);
    REQUIRE(model.tags.empty());
    execfix::Sim sim(marked);
    ag4::CallContext context(nullptr);
    ag4::FileModel written;
    ag4::Identity identity;
    std::string message;
    const ag4_status st = wc::status_of([&] {
        (void)ag4::execute_save(sim.fs, execfix::kFile, execfix::identity_in(sim.fs, execfix::kFile), model, model.audio_ranges, plan, config, context, written, identity, execfix::fixed());
    }, &message);
    CHECK(message.find("the reader takes the end of the audio for a tag") != std::string::npos);
    CHECK(st == AG4_VERIFICATION_FAILED);
    CHECK(sim.fs.contents(execfix::kFile) == marked);
}

// ---- the general fields (ag4_set_field, ag4_remove_field)

TEST_CASE("ape and wavpack: the general fields write the files of the reference", "[ape-audio][set-field]") { check_vectors(has_general_field, 100); }

TEST_CASE("ape and wavpack: a field and the same item per tag, in both orders: the later call wins", "[ape-audio][set-field]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const bool field_last = GENERATE(false, true);
    const Bytes audio = song(kind, {});
    const Song s(cat(audio, wc::ape_tag("Title", "Old")), kind);
    const auto field = [&] { REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "field", nullptr) == AG4_OK); };
    if (!field_last) field();
    REQUIRE(ag4_set_item_text(s.h.file, ape_of(s.h), "Title", nullptr, nullptr, "item", nullptr, nullptr) == AG4_OK);
    if (field_last) field();
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == cat(audio, wc::ape_tag("Title", field_last ? "field" : "item")));
}

TEST_CASE("ape and wavpack: ag4_remove_tag of the APE tag and a field: a new tag holds the field alone", "[ape-audio][set-field]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const bool field_first = GENERATE(false, true);
    const Bytes audio = song(kind, {});
    const Song s(cat(audio, wc::ape_tag("Artist", "Old")), kind);
    if (field_first) REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    if (!field_first) REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == cat(audio, new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("New")))));
}

TEST_CASE("ape and wavpack: a refused save writes nothing and keeps the changes; the next save refuses alike", "[ape-audio][set-field]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);
    const Bytes before = song(kind, {true, true, 2000, {}});
    const Song s(before, kind);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TRACK_TOTAL, "1/2", nullptr) == AG4_OK);   // a total holds no slash: refused at the save
    for (int i = 0; i < 2; ++i) {
        CHECK(save(s.h) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(s.contents() == before);
        int32_t changed = 0;
        CHECK(ag4_has_changes(s.h.file, &changed) == AG4_OK);
        CHECK(changed == 1);
    }
    REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_TRACK_TOTAL, nullptr) == AG4_OK);   // nothing to do
    CHECK(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "New");
}

TEST_CASE("ape and wavpack: a second save on the same handle changes the tag the first one made; an umlaut and a list of artists come back", "[ape-audio][set-field]") {
    const Kind kind = GENERATE(Kind::Ape, Kind::WavPack);   // Review Focus 3 and 5
    const Bytes audio = song(kind, {});
    const Song s(audio, kind);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_ARTIST, "K\xC3\xBCnstler", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    const int64_t tag = ape_of(s.h);
    REQUIRE(tag != 0);
    int64_t item = 0;
    int32_t items = 0;
    REQUIRE(ag4_list_items(s.h.file, tag, &item, 1, &items, nullptr) == AG4_OK);
    REQUIRE(items == 1);
    REQUIRE(ag4_append_item_text(s.h.file, item, "Zweite", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    const Bytes artist = pictest::ape_item("Artist", pictest::text_bytes(std::string("K\xC3\xBCnstler\0Zweite", 16)));
    CHECK(s.contents().size() == audio.size() + 64 + artist.size() + pictest::ape_item("Title", pictest::text_bytes("T")).size());   // one tag with a header
    int32_t count = 0;
    CHECK(ag4_get_field_count(s.h.file, AG4_FIELD_ARTIST, &count, nullptr) == AG4_OK);
    CHECK(count == 2);
}
