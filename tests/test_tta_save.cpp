// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing the tags of TTA files through the C API (step 11).  The expected files are those of tools/check/around_audio_reference.py
// (tests/data/around_audio/vectors.txt) or are put together by bytes here; the files come from tools/check/tta_reference.py (tests/data/tta/vectors.txt).
#include "catch2/catch_amalgamated.hpp"

#include "support/picture_checks.hpp"
#include "support/tag_save.hpp"
#include "support/tta_vectors.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <string>
#include <vector>

namespace {

namespace ttab = testsupport::ttab;
namespace wc = writecheck;
using namespace tagsave;

int64_t add(const Handle& h, int32_t type) {
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
    return id;
}

void set_title(const Handle& h, int64_t tag, const std::string& title) { REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, title.c_str(), nullptr) == AG4_OK); }

bool ends_with(const Bytes& all, const Bytes& end) { return all.size() >= end.size() && Bytes(all.end() - static_cast<std::ptrdiff_t>(end.size()), all.end()) == end; }
bool begins_with(const Bytes& all, const Bytes& begin) { return all.size() >= begin.size() && Bytes(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(begin.size())) == begin; }

ag4_audio_properties properties(const Handle& h) {
    ag4_audio_properties a{};
    a.struct_size = sizeof a;
    REQUIRE(ag4_get_audio_properties(h.file, &a, nullptr) == AG4_OK);
    return a;
}

}  // namespace

TEST_CASE("tta: the calls per tag write the files of the reference", "[tta-write][tag-edit]") {
    check_vectors([](const Vector& v) { return v.kind == "tta"; }, 150);
}

TEST_CASE("tta: ID3v2, APE and ID3v1 can be created, each at its place, and go again", "[tta-write][tag-edit]") {
    const Bytes audio = ttab::file("plain");
    const TagFile s(audio, "song.tta");
    set_title(s.h, add(s.h, AG4_TAG_ID3V1), "one");
    set_title(s.h, add(s.h, AG4_TAG_APE2), "ape");
    set_title(s.h, add(s.h, AG4_TAG_ID3V2_3), "two");
    REQUIRE(save(s.h) == AG4_OK);   // no message: programs read each of them (G9)
    CHECK(messages(s.h).find("warning") == std::string::npos);
    const Bytes ape = new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("ape")));
    const Bytes now = s.contents();
    CHECK(begins_with(now, pictest::text_bytes("ID3")));
    CHECK(ends_with(Bytes(now.begin(), now.end() - 128), cat(audio, ape)));
    CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "one");
    int64_t id = 0;
    ag4_error* e = nullptr;
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_VORBIS_COMMENT, &id, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e) == "a tag of this type cannot be created in a TTA file");
    for (const int64_t tag : {tag_of(s.h, {AG4_TAG_ID3V1}), ape_of(s.h), id3v2_of(s.h)}) REQUIRE(ag4_remove_tag(s.h.file, tag, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == audio);
}

TEST_CASE("tta: a picture goes into the tag the caller names", "[tta-write][tag-edit][picture]") {
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_4, AG4_TAG_APE2);
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const Bytes audio = ttab::file("plain");
    const TagFile s(audio, "song.tta");
    REQUIRE(ag4_add_picture(s.h.file, add(s.h, type), 3, "front", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    REQUIRE(pictest::read_pictures(s.h.file).size() == 1);
    CHECK((type == AG4_TAG_APE2 ? s.contents() == cat(audio, new_ape_tag(pictest::ape_cover_item(3, "front", image))) : ends_with(s.contents(), audio)));
    ag4_error* e = nullptr;
    CHECK(ag4_add_picture(s.h.file, add(s.h, AG4_TAG_ID3V1), 3, "x", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e).find("in a TTA file pictures go into an ID3v2 tag or an APE v2 tag") != std::string::npos);
}

TEST_CASE("tta: every file of the reference takes each tag, and gives the first bytes back", "[tta-write][tag-edit]") {
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_ID3V1);
    for (const ttab::Vector& v : ttab::vectors()) {
        INFO(v.name << ", tag type " << type);
        const std::string kind = type == AG4_TAG_ID3V2_3 ? "ID3V2" : type == AG4_TAG_APE2 ? "APE" : "ID3V1";
        if (!v.status.empty() || v.text("tags").find(kind) != std::string::npos) continue;   // refused, or a tag of the kind is there
        const TagFile s(v.file, "song.tta");
        const ag4_audio_properties before = properties(s.h);
        set_title(s.h, add(s.h, type), "New");
        const ag4_status st = save(s.h);
        CHECK((st == AG4_OK || st == AG4_OK_WITH_WARNINGS));
        const ag4_audio_properties after = properties(s.h);
        CHECK(after.audio_end - after.audio_start == before.audio_end - before.audio_start);
        const int64_t tag = tag_of(s.h, {type});
        REQUIRE(tag != 0);
        CHECK(tag_field(s.h, tag, AG4_FIELD_TITLE) == "New");
        // G6: a tag written behind audio that is cut off
        const bool told = v.number("cut") == 1 && type != AG4_TAG_ID3V2_3;
        CHECK((messages(s.h).find("the audio is cut off") != std::string::npos) == told);
        REQUIRE(ag4_remove_tag(s.h.file, tag, nullptr) == AG4_OK);
        CHECK(save(s.h) == AG4_OK);
        CHECK(s.contents() == v.file);
    }
}

TEST_CASE("tta: bytes of the last frame that look like a tag stay, whatever is written behind them", "[tta-write][tag-edit]") {
    const std::string name = GENERATE("frame_like_id3v1", "frame_like_ape");
    const TagFile s(ttab::file(name), "song.tta");
    set_title(s.h, add(s.h, AG4_TAG_ID3V1), "New");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(begins_with(s.contents(), ttab::file(name)));
    CHECK(s.contents().size() == ttab::file(name).size() + 128);
}

TEST_CASE("tta: bytes behind the last frame stay in front of the new tag", "[tta-write][tag-edit]") {
    const Bytes before = ttab::file("junk_behind");
    const TagFile s(before, "song.tta");
    set_title(s.h, add(s.h, AG4_TAG_APE2), "ape");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == cat(before, new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("ape")))));
}

TEST_CASE("tta: a damaged APE tag is only removed", "[tta-write][tag-edit]") {
    Bytes damaged = wc::ape_tag("Title", "Old");
    for (size_t i = 0; i < 2; ++i) damaged[i] = std::byte{0xFF};   // the size of the first item leads out of the tag
    const TagFile s(cat(ttab::file("plain"), damaged), "song.tta");
    REQUIRE(ape_of(s.h) != 0);
    CHECK(ag4_set_tag_field(s.h.file, ape_of(s.h), AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == ttab::file("plain"));
}

TEST_CASE("tta: a file under another name, or without an extension, is written too", "[tta-write][tag-edit]") {
    const std::string name = GENERATE("song.mp3", "song", "song.bin");
    const TagFile s(ttab::file("plain"), name);
    set_title(s.h, add(s.h, AG4_TAG_ID3V2_3), "T");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, id3v2_of(s.h), AG4_FIELD_TITLE) == "T");
}
