// SPDX-License-Identifier: LGPL-2.1-or-later
// A call per tag changes the tag it names and no other (owner, 2026-12-27): every kind of tag of every format group, in files that hold several.  Each call is saved alone
// and every other tag must have the bytes it had.  And what a Lyrics3 tag answers, which is read and not written.
#include "catch2/catch_amalgamated.hpp"

#include "support/picture_checks.hpp"
#include "support/plain_files.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace tagsave;
using namespace plainfiles;

namespace {

bool good(ag4_status st) { return st == AG4_OK || st == AG4_OK_WITH_WARNINGS; }

struct TagNow {
    int64_t id = 0;
    int32_t type = 0;
    Bytes bytes;
    bool operator==(const TagNow& o) const { return type == o.type && bytes == o.bytes; }
};

std::vector<TagNow> tags_now(const Handle& h, const Bytes& file) {
    int32_t n = 0;
    REQUIRE(ag4_list_tags(h.file, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    if (n > 0) REQUIRE(ag4_list_tags(h.file, ids.data(), n, &n, nullptr) == AG4_OK);
    std::vector<TagNow> out;
    for (const int64_t id : ids) {
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
        out.push_back({id, info.type, writecheck::slice(file, static_cast<uint64_t>(info.offset), static_cast<uint64_t>(info.length))});
    }
    return out;
}

struct Call {
    const char* name;
    std::function<ag4_status(ag4_file*, int64_t)> run;
};

const std::vector<Call>& calls() {
    static const std::vector<Call> all = {
        {"title", [](ag4_file* f, int64_t t) { return ag4_set_tag_field(f, t, AG4_FIELD_TITLE, "Another title", nullptr); }},
        {"no title", [](ag4_file* f, int64_t t) { return ag4_remove_tag_field(f, t, AG4_FIELD_TITLE, nullptr); }},
        {"title by a map",
         [](ag4_file* f, int64_t t) {
             ag4_config* c = nullptr;
             REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
             const char* map = "Map.Id3v2.Title = TIT3\nMap.Ape.Title = Subtitle\nMap.Id3v1.Title = ALBUM\nMap.VorbisComment.Title = SUBTITLE\nMap.Info.Title = ISBJ\nMap.AiffText.Title = ANNO\n"
                               "Map.Ilst.Title = ----:com.apple.iTunes:SUBTITLE\nMap.Mdta.Title = com.example.subtitle\nMap.Udta.Title = \xC2\xA9inf\nMap.Gpp3.Title = dscp\nMap.Asf.Title = Description";
             REQUIRE(ag4_config_load(c, map, -1, nullptr) == AG4_OK);
             REQUIRE(ag4_set_tag_rules(f, c, nullptr) == AG4_OK);
             ag4_config_free(c);
             return ag4_set_tag_field(f, t, AG4_FIELD_TITLE, "Another title", nullptr);
         }},
        {"rating", [](ag4_file* f, int64_t t) { return ag4_set_tag_field(f, t, AG4_FIELD_RATING, "196", nullptr); }},
        {"gain", [](ag4_file* f, int64_t t) { return ag4_set_tag_field(f, t, AG4_FIELD_REPLAYGAIN_TRACK, "-6.50 dB", nullptr); }},
        {"picture",
         [](ag4_file* f, int64_t t) {
             const Bytes image = pictest::image("baseline.jpg");
             return ag4_add_picture(f, t, AG4_PICTURE_FRONT_COVER, "", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, nullptr);
         }},
        {"item of the user", [](ag4_file* f, int64_t t) { return ag4_set_item_text(f, t, "TXXX", "Shelf", nullptr, "7", nullptr, nullptr); }},
        {"item", [](ag4_file* f, int64_t t) { return ag4_set_item_text(f, t, "SHELF", nullptr, nullptr, "7", nullptr, nullptr); }},
        {"tag removed", [](ag4_file* f, int64_t t) { return ag4_remove_tag(f, t, nullptr); }},
    };
    return all;
}

struct Group {
    const char* file;
    Bytes plain;
    std::vector<int32_t> types;   // the tags to add; the plain file may hold others
};

Bytes with_every_tag(const Group& g) {
    const TagFile s(g.plain, g.file);
    for (const int32_t type : g.types) {
        int64_t id = 0;
        INFO(g.file << ", tag type " << type);
        REQUIRE(ag4_add_tag(s.h.file, type, &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, ("Old " + std::to_string(type)).c_str(), nullptr) == AG4_OK);
    }
    REQUIRE(good(ag4_save_changes(s.h.file, nullptr, nullptr, nullptr)));
    return s.contents();
}

Bytes lyrics3() {
    const std::string body = "LYRICSBEGINLYR00005hello", size = std::to_string(body.size());
    return writecheck::mb::text(body + std::string(6 - size.size(), '0') + size + "LYRICS200");
}

std::string said(const std::function<ag4_status(ag4_error**)>& call) {
    ag4_error* e = nullptr;
    CHECK(call(&e) == AG4_UNSUPPORTED);
    if (!e) return {};
    return message_of(e);   // frees it
}

}  // namespace

TEST_CASE("a call per tag leaves every other tag as it is, in every format", "[other-tags]") {
    const std::vector<int32_t> around{AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_ID3V1};
    const auto with = [&](std::vector<int32_t> inner) {
        inner.insert(inner.end(), around.begin(), around.end());
        return inner;
    };
    const std::vector<Group> groups = {
        {"a.mp3", writecheck::audio_10000(), around},
        {"a.aac", aac(), around},
        {"a.ape", monkeys(), around},
        {"a.wv", wavpack(), around},
        {"a.tta", tta(), around},
        {"a.mpc", musepack(), around},
        {"b.mpc", musepack7(), around},
        {"a.flac", flac(), with({AG4_TAG_VORBIS_COMMENT})},
        {"a.ogg", ogg("vorbis"), around},
        {"a.opus", ogg("opus"), around},
        {"a.oga", ogg("flac"), around},
        {"a.wav", wave(), with({AG4_TAG_RIFF_INFO})},
        {"a.aiff", aiff(), with({AG4_TAG_AIFF_TEXT})},
        {"a.m4a", plain_mp4(), with({AG4_TAG_MP4_ILST, AG4_TAG_MP4_MDTA, AG4_TAG_MP4_UDTA, AG4_TAG_3GPP_ASSET})},
        {"a.wma", asf("plain"), with({AG4_TAG_ASF_CONTENT, AG4_TAG_ASF_EXTENDED, AG4_TAG_ASF_METADATA_LIBRARY})},
    };
    for (const Group& g : groups) {
        const Bytes input = with_every_tag(g);
        const size_t tags = tags_now(TagFile(input, g.file).h, input).size();
        INFO(g.file << " with " << tags << " tags");
        REQUIRE(tags >= g.types.size());
        for (const Call& c : calls()) {
            size_t taken = 0;
            for (size_t k = 0; k < tags; ++k) {
                const TagFile s(input, g.file);
                std::vector<TagNow> before = tags_now(s.h, input);
                const TagNow named = before.at(k);
                INFO(c.name << ", tag type " << named.type);
                if (c.run(s.h.file, named.id) != AG4_OK) continue;   // the tag has no place for it
                ++taken;
                REQUIRE(good(ag4_save_changes(s.h.file, nullptr, nullptr, nullptr)));
                before.erase(before.begin() + static_cast<std::ptrdiff_t>(k));
                const Bytes now = s.contents();
                CHECK((now != input));
                std::vector<TagNow> after = tags_now(TagFile(now, g.file).h, now);
                for (const TagNow& other : before) {
                    INFO("the other tag is of type " << other.type);
                    const auto at = std::find(after.begin(), after.end(), other);
                    CHECK(at != after.end());
                    if (at != after.end()) after.erase(at);
                }
                CHECK(after.size() <= 1);   // the named one, or none
            }
            INFO(c.name << " was taken by " << taken);
            const std::string name = c.name;
            CHECK(taken >= (name == "title" || name == "no title" || name == "tag removed" ? tags : name == "rating" || name == "gain" ? size_t{2} : size_t{1}));
        }
    }
}

TEST_CASE("a Lyrics3 tag is read and can be removed, not written, and every call says so (R7)", "[other-tags][lyrics3]") {
    const std::string want = "Lyrics3 tags are read and can be removed, not written: use the field Lyrics of an ID3v2 or APE tag";
    const Bytes audio = writecheck::audio_10000();
    const TagFile s(writecheck::mb::cat({audio, lyrics3(), writecheck::id3v1_tag()}), "a.mp3");
    const int64_t tag = tag_of(s.h, {AG4_TAG_LYRICS3V2});
    REQUIRE(tag != 0);
    int32_t n = 0;
    REQUIRE(ag4_list_items(s.h.file, tag, nullptr, 0, &n, nullptr) == AG4_OK);
    REQUIRE(n > 0);
    std::vector<int64_t> items(static_cast<size_t>(n));
    REQUIRE(ag4_list_items(s.h.file, tag, items.data(), n, &n, nullptr) == AG4_OK);
    const uint8_t bytes[] = {1, 2, 3};
    ag4_file* f = s.h.file;
    CHECK(said([&](ag4_error** e) { return ag4_set_tag_field(f, tag, AG4_FIELD_LYRICS, "x", e); }) == want);
    CHECK(said([&](ag4_error** e) { return ag4_remove_tag_field(f, tag, AG4_FIELD_LYRICS, e); }) == want);
    CHECK(said([&](ag4_error** e) { return ag4_set_item_text(f, tag, "LYR", nullptr, nullptr, "x", nullptr, e); }) == want);
    CHECK(said([&](ag4_error** e) { return ag4_set_item_bytes(f, tag, "LYR", nullptr, bytes, 3, nullptr, e); }) == want);
    CHECK(said([&](ag4_error** e) { return ag4_replace_item_text(f, items[0], "x", e); }) == want);
    CHECK(said([&](ag4_error** e) { return ag4_append_item_text(f, items[0], "x", e); }) == want);
    CHECK(said([&](ag4_error** e) { return ag4_remove_item(f, items[0], e); }) == want);
    CHECK(said([&](ag4_error** e) { return ag4_add_picture(f, tag, AG4_PICTURE_FRONT_COVER, "", bytes, 3, nullptr, e); }) == want);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(f, &changed) == AG4_OK);
    CHECK(changed == 0);
    // a new one, in a file of every kind
    for (const auto& [name, plain] : std::vector<std::pair<std::string, Bytes>>{{"a.mp3", audio}, {"a.flac", flac()}, {"a.wav", wave()}, {"a.aiff", aiff()}, {"a.m4a", plain_mp4()}, {"a.ogg", ogg("vorbis")}}) {
        INFO(name);
        const TagFile other(plain, name);
        int64_t id = 0;
        for (const int32_t type : {AG4_TAG_LYRICS3V1, AG4_TAG_LYRICS3V2}) CHECK(said([&](ag4_error** e) { return ag4_add_tag(other.h.file, type, &id, e); }) == want);
    }
    // the way the message names, and the removal
    REQUIRE(ag4_remove_tag(f, tag, nullptr) == AG4_OK);
    int64_t v2 = 0;
    REQUIRE(ag4_add_tag(f, AG4_TAG_ID3V2_3, &v2, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(f, v2, AG4_FIELD_LYRICS, "hello", nullptr) == AG4_OK);
    REQUIRE(good(ag4_save_changes(f, nullptr, nullptr, nullptr)));
    CHECK(tag_of(s.h, {AG4_TAG_LYRICS3V2}) == 0);
}
