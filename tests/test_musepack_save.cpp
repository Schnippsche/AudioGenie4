// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing the tags of Musepack files, SV7 and SV8, through the C API (step 12).  The expected files are those of tools/check/around_audio_reference.py
// (tests/data/around_audio/vectors.txt) or are put together by bytes here; the files come from tools/check/musepack_reference.py (tests/data/musepack/vectors.txt).
#include "catch2/catch_amalgamated.hpp"

#include "support/musepack_vectors.hpp"
#include "support/picture_checks.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <functional>
#include <string>
#include <vector>

namespace {

namespace mpcb = testsupport::mpcb;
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

std::vector<int64_t> items_of(const Handle& h, int64_t tag) {
    int32_t n = 0;
    REQUIRE(ag4_list_items(h.file, tag, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> out(static_cast<size_t>(n));
    if (n > 0) REQUIRE(ag4_list_items(h.file, tag, out.data(), n, &n, nullptr) == AG4_OK);
    return out;
}

std::string field(const Handle& h, int32_t f) {
    char buf[256] = "";
    return ag4_get_field(h.file, f, buf, sizeof buf, nullptr, nullptr) == AG4_OK ? buf : "";
}

const std::string kFrontHint = "info\tother programs may not open a Musepack file that begins with an ID3v2 tag";
const std::string kGainHint = "info\tthe stream holds a ReplayGain value of its own, which stays: programs may use that one";

}  // namespace

TEST_CASE("musepack: the calls per tag write the files of the reference", "[musepack-write][tag-edit]") {
    const std::string kind = GENERATE("musepack", "musepack7");
    check_vectors([&](const Vector& v) { return v.kind == kind; }, 150);
}

TEST_CASE("musepack: ID3v2, APE and ID3v1 can be created, each at its place, and go again", "[musepack-write][tag-edit]") {
    const Bytes audio = mpcb::file(GENERATE("sv8", "sv7"));
    const TagFile s(audio, "song.mpc");
    set_title(s.h, add(s.h, AG4_TAG_ID3V1), "one");
    set_title(s.h, add(s.h, AG4_TAG_APE2), "ape");
    set_title(s.h, add(s.h, AG4_TAG_ID3V2_3), "two");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find(kFrontHint) != std::string::npos);
    const Bytes ape = new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("ape")));
    const Bytes now = s.contents();
    CHECK(begins_with(now, pictest::text_bytes("ID3")));
    CHECK(ends_with(Bytes(now.begin(), now.end() - 128), cat(audio, ape)));
    CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "one");
    int64_t id = 0;
    ag4_error* e = nullptr;
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_VORBIS_COMMENT, &id, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e) == "a tag of this type cannot be created in a Musepack file");
    set_title(s.h, id3v2_of(s.h), "deux");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find(kFrontHint) == std::string::npos);   // the tag was there
    for (const int64_t tag : {tag_of(s.h, {AG4_TAG_ID3V1}), ape_of(s.h), id3v2_of(s.h)}) REQUIRE(ag4_remove_tag(s.h.file, tag, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == audio);
}

TEST_CASE("musepack: a picture goes into the tag the caller names", "[musepack-write][tag-edit][picture]") {
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_4, AG4_TAG_APE2);
    const Bytes audio = mpcb::file(GENERATE("sv8", "sv7"));
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const TagFile s(audio, "song.mpc");
    REQUIRE(ag4_add_picture(s.h.file, add(s.h, type), 3, "front", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    REQUIRE(pictest::read_pictures(s.h.file).size() == 1);
    CHECK((type == AG4_TAG_APE2 ? s.contents() == cat(audio, new_ape_tag(pictest::ape_cover_item(3, "front", image))) : ends_with(s.contents(), audio)));
    ag4_error* e = nullptr;
    CHECK(ag4_add_picture(s.h.file, add(s.h, AG4_TAG_ID3V1), 3, "x", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e).find("in a Musepack file pictures go into an ID3v2 tag or an APE v2 tag") != std::string::npos);
}

TEST_CASE("musepack: every file of the reference takes each tag, and gives the first bytes back", "[musepack-write][tag-edit]") {
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_ID3V1);
    for (const mpcb::Vector& v : mpcb::vectors()) {
        INFO(v.name << ", tag type " << type);
        const std::string kind = type == AG4_TAG_ID3V2_3 ? "ID3V2" : type == AG4_TAG_APE2 ? "APE" : "ID3V1";
        if (!v.status.empty() || v.text("tags").find(kind) != std::string::npos) continue;   // refused, or a tag of the kind is there
        const TagFile s(v.file, "song.mpc");
        const ag4_audio_properties before = properties(s.h);
        set_title(s.h, add(s.h, type), "New");
        ag4_error* e = nullptr;
        const ag4_status st = ag4_save_changes(s.h.file, nullptr, nullptr, &e);
        const std::string told = e ? message_of(e) : std::string();
        INFO(told);
        if (v.name == "sv8_cut_in_ei" && type != AG4_TAG_ID3V2_3) {   // the packet the file ends in would take the first bytes of the tag: nobody would find it
            CHECK(st == AG4_VALUE_NOT_REPRESENTABLE);
            CHECK(told == "the tags at the end of the file would not read back as written");
            CHECK(s.contents() == v.file);
            continue;
        }
        CHECK((st == AG4_OK || st == AG4_OK_WITH_WARNINGS));
        const ag4_audio_properties after = properties(s.h);
        CHECK(after.audio_end - after.audio_start == before.audio_end - before.audio_start);
        const int64_t tag = tag_of(s.h, {type});
        REQUIRE(tag != 0);
        CHECK(tag_field(s.h, tag, AG4_FIELD_TITLE) == "New");
        REQUIRE(ag4_remove_tag(s.h.file, tag, nullptr) == AG4_OK);
        CHECK(save(s.h) >= AG4_OK);
        CHECK(s.contents() == v.file);
    }
}

TEST_CASE("musepack: a tag behind audio that is cut off is written, with a warning", "[musepack-write][tag-edit]") {
    const TagFile s(mpcb::file("sv8_cut"), "song.mpc");
    set_title(s.h, add(s.h, AG4_TAG_APE2), "ape");
    REQUIRE(save(s.h) == AG4_OK_WITH_WARNINGS);
    CHECK(messages(s.h).find("the audio is cut off") != std::string::npos);
    CHECK(begins_with(s.contents(), mpcb::file("sv8_cut")));
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "ape");
}

TEST_CASE("musepack: bytes of the sound that look like a tag stay, whatever is written behind them", "[musepack-write][tag-edit]") {
    const std::string name = GENERATE("sv8_audio_like_id3v1", "sv7_audio_like_id3v1");
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V1, AG4_TAG_APE2);
    const TagFile s(mpcb::file(name), "song.mpc");
    set_title(s.h, add(s.h, type), "New");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(begins_with(s.contents(), mpcb::file(name)));
    REQUIRE(ag4_remove_tag(s.h.file, tag_of(s.h, {type}), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == mpcb::file(name));
}

TEST_CASE("musepack: the chapters and the gain of the stream are read, every change is refused and says why", "[musepack-write][tag-edit]") {   // O1, O2
    const Bytes before = mpcb::file("sv8_chapters_and_tags");
    const TagFile s(before, "song.mpc");
    const uint8_t bytes[] = {1, 2, 3};
    const std::pair<int32_t, std::string> kinds[] = {
        {AG4_TAG_MUSEPACK_CHAPTERS, "the chapters of a Musepack file are read, not written"},
        {AG4_TAG_MUSEPACK_GAIN, "the gain in the stream of a Musepack file is read, not written: ReplayGain values go into a tag"}};
    for (const auto& [type, want] : kinds) {
        const int64_t tag = tag_of(s.h, {type});
        REQUIRE(tag != 0);
        const std::vector<int64_t> items = items_of(s.h, tag);
        REQUIRE_FALSE(items.empty());
        ag4_file* f = s.h.file;
        const std::function<ag4_status(ag4_error**)> calls[] = {
            [&](ag4_error** e) { return ag4_remove_tag(f, tag, e); },
            [&](ag4_error** e) { return ag4_set_tag_field(f, tag, AG4_FIELD_REPLAYGAIN_TRACK, "1.00 dB", e); },
            [&](ag4_error** e) { return ag4_remove_tag_field(f, tag, AG4_FIELD_REPLAYGAIN_TRACK, e); },
            [&](ag4_error** e) { return ag4_set_item_text(f, tag, "Title", nullptr, nullptr, "x", nullptr, e); },
            [&](ag4_error** e) { return ag4_set_item_bytes(f, tag, "Title", nullptr, bytes, 3, nullptr, e); },
            [&](ag4_error** e) { return ag4_replace_item_text(f, items[0], "x", e); },
            [&](ag4_error** e) { return ag4_append_item_text(f, items[0], "x", e); },
            [&](ag4_error** e) { return ag4_remove_item(f, items[0], e); },
            [&](ag4_error** e) { return ag4_add_picture(f, tag, AG4_PICTURE_FRONT_COVER, "", bytes, 3, nullptr, e); },
        };
        for (size_t i = 0; i < std::size(calls); ++i) {
            INFO("tag type " << type << ", call " << i);
            ag4_error* e = nullptr;
            CHECK(calls[i](&e) == AG4_UNSUPPORTED);
            REQUIRE(e);
            CHECK(message_of(e) == want);
        }
        int64_t id = 0;
        CHECK(ag4_add_tag(f, type, &id, nullptr) == AG4_UNSUPPORTED);
    }
    int32_t changed = 1;
    CHECK(ag4_has_changes(s.h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    // and both stay in a save that changes the tags around them
    const size_t chapters = items_of(s.h, tag_of(s.h, {AG4_TAG_MUSEPACK_CHAPTERS})).size();
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "Another title", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() != before);
    CHECK(items_of(s.h, tag_of(s.h, {AG4_TAG_MUSEPACK_CHAPTERS})).size() == chapters);
    CHECK(tag_of(s.h, {AG4_TAG_MUSEPACK_GAIN}) != 0);
}

TEST_CASE("musepack: a ReplayGain field goes into a tag, and a hint names the value in the stream", "[musepack-write][set-field]") {   // O2
    const Bytes before = mpcb::file(GENERATE("sv8_gain", "sv7_gain"));
    const TagFile s(before, "song.mpc");
    const std::string stream = field(s.h, AG4_FIELD_REPLAYGAIN_TRACK);
    REQUIRE_FALSE(stream.empty());
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find(kGainHint) == std::string::npos);   // the set has no such field
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_REPLAYGAIN_TRACK, "-6.50 dB", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find(kGainHint) != std::string::npos);
    CHECK(field(s.h, AG4_FIELD_REPLAYGAIN_TRACK) == "-6.50 dB");
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_REPLAYGAIN_TRACK) == "-6.50 dB");
    CHECK(begins_with(s.contents(), before));
    // removed from the tag, the stream still has it
    REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_REPLAYGAIN_TRACK, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK_WITH_WARNINGS);
    CHECK(messages(s.h).find("the gain in the stream still holds ReplayGainTrack, and the field is read from there") != std::string::npos);
    CHECK(field(s.h, AG4_FIELD_REPLAYGAIN_TRACK) == stream);
}

TEST_CASE("musepack: without a gain in the stream there is no hint", "[musepack-write][set-field]") {
    const TagFile s(mpcb::file(GENERATE("sv8_no_gain", "sv7")), "song.mpc");
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_REPLAYGAIN_TRACK, "-6.50 dB", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find(kGainHint) == std::string::npos);
}

TEST_CASE("musepack: a removed tag gives its ReplayGain value to the written tag, also when the stream has one", "[musepack-write][tag-rules]") {
    const TagFile s(mpcb::file("sv8_gain"), "song.mpc");
    REQUIRE(ag4_set_tag_field(s.h.file, add(s.h, AG4_TAG_ID3V2_3), AG4_FIELD_REPLAYGAIN_TRACK, "-6.50 dB", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    ag4_config* c = nullptr;
    REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
    REQUIRE(ag4_config_load(c, "Musepack.Write = Ape:create\nMusepack.Remove = Id3v2", -1, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_rules(s.h.file, c, nullptr) == AG4_OK);
    ag4_config_free(c);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    CHECK(save(s.h) >= AG4_OK);
    CHECK(id3v2_of(s.h) == 0);
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_REPLAYGAIN_TRACK) == "-6.50 dB");
}

TEST_CASE("musepack: a damaged APE tag is only removed", "[musepack-write][tag-edit]") {
    Bytes damaged = wc::ape_tag("Title", "Old");
    for (size_t i = 0; i < 2; ++i) damaged[i] = std::byte{0xFF};   // the size of the first item leads out of the tag
    const TagFile s(cat(mpcb::file("sv8"), damaged), "song.mpc");
    REQUIRE(ape_of(s.h) != 0);
    CHECK(ag4_set_tag_field(s.h.file, ape_of(s.h), AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == mpcb::file("sv8"));
}

TEST_CASE("musepack: a file under another name, or without an extension, is written too", "[musepack-write][tag-edit]") {
    const std::string name = GENERATE("song.mp3", "song", "song.mp+", "song.mpp");
    const TagFile s(mpcb::file(GENERATE("sv8", "sv7")), name);
    set_title(s.h, add(s.h, AG4_TAG_APE2), "T");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "T");
}
