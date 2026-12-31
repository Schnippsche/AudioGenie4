// SPDX-License-Identifier: LGPL-2.1-or-later
// The rules of the general fields as options (docs/formats/tag-rules.md): the lists, and the reading by them.
#include "catch2/catch_amalgamated.hpp"

#include "config/tag_rules.hpp"
#include "config/text.hpp"
#include "config/values.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <string>
#include <vector>

using namespace tagsave;
namespace wc = writecheck;

namespace {

struct Config {
    ag4_config* c = nullptr;
    explicit Config(const std::string& text = {}) {
        REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
        ag4_error* err = nullptr;
        const ag4_status st = ag4_config_load(c, text.c_str(), -1, &err);
        INFO(text << " " << (st == AG4_OK ? std::string() : message_of(err)));
        REQUIRE(st == AG4_OK);
    }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;
    ~Config() { ag4_config_free(c); }
};

void rules(const Handle& h, const std::string& text) {
    const Config cfg(text);
    REQUIRE(ag4_set_tag_rules(h.file, cfg.c, nullptr) == AG4_OK);
}

std::string field(const Handle& h, int32_t f) {
    char buf[256];
    int32_t needed = 0;
    const ag4_status st = ag4_get_field(h.file, f, buf, sizeof buf, &needed, nullptr);
    return st == AG4_OK ? std::string(buf) : st == AG4_NOT_FOUND ? std::string("<none>") : "status " + std::to_string(st);
}

// "" when the option takes the text, else the message.
std::string refusal(int32_t option, const std::string& text, ag4::ConfigValues v = {}) {
    try {
        v.set_string(option, text);
        return {};
    } catch (const ag4::Failure& f) {
        CHECK(f.status() == AG4_INVALID_ARGUMENT);
        return f.what();
    }
}

// An MP3 with an ID3v2, an APE and an ID3v1 tag of different titles; only the ID3v1 tag has an album.
Bytes three_tags() {
    const Bytes audio = wc::audio_10000();
    TagFile s(audio, "make.mp3");
    const auto put = [&](int32_t type, const char* title) {
        int64_t id = 0;
        REQUIRE(ag4_add_tag(s.h.file, type, &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, title, nullptr) == AG4_OK);
        if (type == AG4_TAG_ID3V1) REQUIRE(ag4_set_tag_field(s.h.file, id, AG4_FIELD_ALBUM, "Album v1", nullptr) == AG4_OK);
    };
    put(AG4_TAG_ID3V2_3, "Title v2");
    put(AG4_TAG_APE2, "Title ape");
    put(AG4_TAG_ID3V1, "Title v1");
    REQUIRE(save(s.h) >= 0);
    return s.contents();
}

}  // namespace

TEST_CASE("tag rules: the options and their keys", "[tag-rules]") {
    const char* groups[] = {"Mp3", "Aac", "Ape", "WavPack", "Flac", "Ogg", "Wav", "Aiff", "Mp4", "Asf", "Tta", "Musepack"};
    const char* lists[] = {"Read", "Write", "Remove"};
    for (int g = 0; g < 12; ++g)
        for (int l = 0; l < 3; ++l) {
            const ag4::OptionInfo* o = ag4::find_option(700 + 10 * g + l);
            REQUIRE(o != nullptr);
            CHECK(std::string(o->key) == std::string(groups[g]) + "." + lists[l]);
            CHECK(o->type == ag4::OptionType::String);
            CHECK(ag4::ConfigValues().get_string(o->id).empty());
        }
    CHECK(AG4_OPT_TAGS_MP3_READ == 700);
    CHECK(AG4_OPT_TAGS_WAVPACK_WRITE == 731);
    CHECK(AG4_OPT_TAGS_ASF_REMOVE == 792);
    CHECK(AG4_OPT_TAGS_TTA_WRITE == 801);
    CHECK(AG4_OPT_TAGS_MUSEPACK_REMOVE == 812);
}

TEST_CASE("tag rules: a list is parsed and shown again in one form", "[tag-rules]") {
    ag4::ConfigValues v;
    v.set_string(AG4_OPT_TAGS_MP3_WRITE, "Id3v2:create,Id3v1");
    CHECK(v.get_string(AG4_OPT_TAGS_MP3_WRITE) == "Id3v2:create, Id3v1:existing");
    v.set_string(AG4_OPT_TAGS_MP3_WRITE, "None");
    CHECK(v.get_string(AG4_OPT_TAGS_MP3_WRITE) == "None");
    v.set_string(AG4_OPT_TAGS_MP3_WRITE, "");
    CHECK(v.tag_rules()[ag4::RuleGroup::Mp3].write.automatic);
    v.set_string(AG4_OPT_TAGS_MP4_READ, "Ilst ,\tMdta, Udta, Gpp3, Id3v2Box, Id3v2, Ape, Id3v1, Lyrics3");
    CHECK(v.get_string(AG4_OPT_TAGS_MP4_READ) == "Ilst, Mdta, Udta, Gpp3, Id3v2Box, Id3v2, Ape, Id3v1, Lyrics3");
    v.set_string(AG4_OPT_TAGS_AAC_WRITE, "Ape, Id3v2:fallback");
    const std::string text = ag4::save_text(v);
    CHECK(text.find("\nAac.Write = Ape:existing, Id3v2:fallback\n") != std::string::npos);
    CHECK(text.find("\nMp3.Read =\n") != std::string::npos);
    ag4::ConfigValues again;
    CHECK(ag4::load_text(again, text).empty());
    CHECK(again == v);
}

TEST_CASE("tag rules: what a list cannot say is refused, and the option keeps its value", "[tag-rules]") {
    CHECK(refusal(AG4_OPT_TAGS_MP3_READ, "Id3v2, Ilst") == "Mp3.Read has no tag 'Ilst' (possible: Id3v2, Ape, Id3v1, Lyrics3, or None)");
    CHECK(refusal(AG4_OPT_TAGS_MP3_READ, "id3v2").find("has no tag 'id3v2'") != std::string::npos);
    CHECK(refusal(AG4_OPT_TAGS_MP3_READ, "Id3v2,").find("has no tag ''") != std::string::npos);
    CHECK(refusal(AG4_OPT_TAGS_MP3_READ, "Ape, Id3v2, Ape") == "Mp3.Read names Ape twice");
    CHECK(refusal(AG4_OPT_TAGS_MP3_READ, "Id3v2:create") == "Mp3.Read takes no mode: 'Id3v2:create'");
    CHECK(refusal(AG4_OPT_TAGS_MP3_WRITE, "Id3v2:make") == "Mp3.Write has no mode 'make' (possible: existing, create, fallback)");
    CHECK(refusal(AG4_OPT_TAGS_MP3_WRITE, "Lyrics3").find("has no tag 'Lyrics3'") != std::string::npos);
    CHECK(refusal(AG4_OPT_TAGS_MP3_WRITE, "Lyrics3").find("; Lyrics3 tags are read and can be removed, not written") != std::string::npos);
    CHECK(refusal(AG4_OPT_TAGS_MP3_REMOVE, "Lyrics3").empty());
    CHECK(refusal(AG4_OPT_TAGS_WAV_READ, "Bext").find("has no tag 'Bext'") != std::string::npos);
    CHECK(refusal(AG4_OPT_TAGS_WAV_REMOVE, "Bext, Cart, Disp").empty());
    CHECK(refusal(AG4_OPT_TAGS_MUSEPACK_READ, "StreamGain, Ape").empty());
    CHECK(refusal(AG4_OPT_TAGS_MUSEPACK_WRITE, "StreamGain") == "Musepack.Write has no tag 'StreamGain' (possible: Id3v2, Ape, Id3v1, or None)");
    CHECK(refusal(AG4_OPT_TAGS_MUSEPACK_REMOVE, "StreamGain") == "Musepack.Remove has no tag 'StreamGain' (possible: Id3v2, Ape, Id3v1, Lyrics3, or None)");
    CHECK(refusal(AG4_OPT_TAGS_TTA_READ, "StreamGain").find("has no tag 'StreamGain'") != std::string::npos);
    CHECK(refusal(AG4_OPT_TAGS_MP3_READ, "None, Ape").find("has no tag 'None'") != std::string::npos);

    ag4::ConfigValues v;
    v.set_string(AG4_OPT_TAGS_MP3_WRITE, "Id3v2:create");
    CHECK(refusal(AG4_OPT_TAGS_MP3_REMOVE, "Ape, Id3v2", v) == "Id3v2 cannot stand in Mp3.Write and in Mp3.Remove");
    CHECK_THROWS_AS(v.set_string(AG4_OPT_TAGS_MP3_REMOVE, "Id3v2"), ag4::Failure);
    CHECK(v.get_string(AG4_OPT_TAGS_MP3_REMOVE).empty());
    // a text is checked behind its last line, so one profile replaces another that contradicts it line by line
    CHECK(ag4::load_text(v, "Mp3.Remove = Id3v2\nMp3.Write = Ape:create\n").empty());
    CHECK(v.get_string(AG4_OPT_TAGS_MP3_REMOVE) == "Id3v2");
    CHECK_THROWS_AS(ag4::load_text(v, "Mp3.Write = Id3v2\n"), ag4::Failure);
    CHECK(v.get_string(AG4_OPT_TAGS_MP3_WRITE) == "Ape:create");
}

TEST_CASE("tag rules: the general fields are read by the list, and the handle changes it without a new analysis", "[tag-rules]") {
    const TagFile s(three_tags(), "song.mp3");
    const auto from = [&](int32_t f) {
        int64_t id = 0;
        REQUIRE(ag4_get_field_tag(s.h.file, f, &id, nullptr) == AG4_OK);
        return id;
    };
    const int64_t v2 = tag_of(s.h, {AG4_TAG_ID3V2_3}), ape = ape_of(s.h), v1 = tag_of(s.h, {AG4_TAG_ID3V1});
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Title v2");
    CHECK(from(AG4_FIELD_TITLE) == v2);
    CHECK(field(s.h, AG4_FIELD_ALBUM) == "Album v1");
    CHECK(from(AG4_FIELD_ALBUM) == v1);

    rules(s.h, "Mp3.Read = Ape, Id3v1");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Title ape");
    CHECK(from(AG4_FIELD_TITLE) == ape);
    CHECK(field(s.h, AG4_FIELD_ALBUM) == "Album v1");   // per field the next tag of the list

    rules(s.h, "Mp3.Read = Id3v2");
    CHECK(field(s.h, AG4_FIELD_ALBUM) == "<none>");
    int64_t id = 0;
    CHECK(ag4_get_field_tag(s.h.file, AG4_FIELD_ALBUM, &id, nullptr) == AG4_NOT_FOUND);
    int32_t count = -1;
    REQUIRE(ag4_get_field_count(s.h.file, AG4_FIELD_ALBUM, &count, nullptr) == AG4_OK);
    CHECK(count == 0);
    CHECK(tag_field(s.h, v1, AG4_FIELD_ALBUM) == "Album v1");   // the calls per tag do not ask the list

    rules(s.h, "Mp3.Read = None");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "<none>");
    rules(s.h, "Flac.Read = Ape");   // the list of another group
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Title v2");
}

TEST_CASE("tag rules: ag4_set_tag_rules takes the rules and nothing else, and ag4_open takes them with its options", "[tag-rules]") {
    const TagFile s(three_tags(), "song.mp3");
    const Config cfg("Mp3.Read = Ape\nSecondaryTags = Leave\nPaddingId3v2 = 17\n");
    REQUIRE(ag4_set_tag_rules(s.h.file, cfg.c, nullptr) == AG4_OK);
    ag4_config* now = nullptr;
    REQUIRE(ag4_get_config(s.h.file, &now, nullptr) == AG4_OK);
    int64_t value = 0;
    CHECK(ag4_config_get_int(now, AG4_OPT_SECONDARY_TAGS, &value, nullptr) == AG4_OK);
    CHECK(value == AG4_SECONDARY_LEAVE);
    CHECK(ag4_config_get_int(now, AG4_OPT_PADDING_ID3V2, &value, nullptr) == AG4_OK);
    CHECK(value == 4096);
    ag4_config_free(now);
    CHECK(ag4_set_tag_rules(nullptr, cfg.c, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_tag_rules(s.h.file, nullptr, nullptr) == AG4_INVALID_ARGUMENT);

    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.config = cfg.c;
    ag4_file* file = nullptr;
    REQUIRE(ag4_open(s.local.string().c_str(), &options, &file, nullptr) == AG4_OK);
    char buf[64];
    int32_t needed = 0;
    REQUIRE(ag4_get_field(file, AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) == AG4_OK);
    CHECK(std::string(buf) == "Title ape");
    ag4_close(file);
}
