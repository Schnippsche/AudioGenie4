// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing by a map, by a name and by a list of one field (docs/formats/tag-rules.md): M2 to M8, N1 to N4, F1 to F3, E1 to E3.  A mapped or named set must give the
// file of the item call it stands for: those are proven against the references of tools/check/ by the tests of each format.
#include "catch2/catch_amalgamated.hpp"

#include "support/plain_files.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"
#include "tags/fields_write.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace tagsave;
namespace wc = writecheck;

namespace {

bool good(ag4_status st) { return st == AG4_OK || st == AG4_OK_WITH_WARNINGS; }
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void rules(const Handle& h, const std::string& text) {
    ag4_config* c = nullptr;
    REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
    ag4_error* err = nullptr;
    const ag4_status st = ag4_config_load(c, text.c_str(), -1, &err);
    INFO(text << " " << (st == AG4_OK ? std::string() : message_of(err)));
    REQUIRE(st == AG4_OK);
    REQUIRE(ag4_set_tag_rules(h.file, c, nullptr) == AG4_OK);
    ag4_config_free(c);
}

std::string text_of(ag4_status st, const char* buf) { return st == AG4_OK ? std::string(buf) : st == AG4_NOT_FOUND ? std::string("<none>") : ag4_status_name(st); }
std::string field(const Handle& h, int32_t f) {
    char buf[1024];
    int32_t needed = 0;
    return text_of(ag4_get_field(h.file, f, buf, sizeof buf, &needed, nullptr), buf);
}
std::string named(const Handle& h, const char* name) {
    char buf[1024];
    int32_t needed = 0;
    return text_of(ag4_get_named_field(h.file, name, buf, sizeof buf, &needed, nullptr), buf);
}
std::string edited(const Handle& h, int32_t f) {
    char buf[1024];
    int32_t needed = 0;
    return text_of(ag4_get_edited_field(h.file, f, buf, sizeof buf, &needed, nullptr), buf);
}
std::string edited_named(const Handle& h, const char* name) {
    char buf[1024];
    int32_t needed = 0;
    return text_of(ag4_get_edited_named_field(h.file, name, buf, sizeof buf, &needed, nullptr), buf);
}

struct Result {
    ag4_status status = AG4_OK;
    std::string message;
};
Result try_save(const Handle& h) {
    ag4_error* e = nullptr;
    Result r;
    r.status = ag4_save_changes(h.file, nullptr, nullptr, &e);
    if (e) r.message = message_of(e);
    return r;
}
void saved(const Handle& h) {
    const Result r = try_save(h);
    INFO(r.message);
    REQUIRE(good(r.status));
}

int64_t add(const Handle& h, int32_t type) {
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
    return id;
}
void item(const Handle& h, int64_t tag, const char* key, const char* description, const char* value) {
    ag4_error* err = nullptr;
    const ag4_status st = ag4_set_item_text(h.file, tag, key, description, nullptr, value, nullptr, &err);
    INFO(key << " " << (st == AG4_OK ? std::string() : message_of(err)));
    REQUIRE(st == AG4_OK);
}

// "key:description=text" of every item of the tag.
std::vector<std::string> items(const Handle& h, int64_t tag) {
    std::vector<std::string> out;
    int32_t n = 0;
    REQUIRE(ag4_list_items(h.file, tag, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    if (n > 0) REQUIRE(ag4_list_items(h.file, tag, ids.data(), n, &n, nullptr) == AG4_OK);
    for (const int64_t id : ids) {
        char key[300]{}, description[300]{}, text[1024]{};
        int32_t needed = 0;
        REQUIRE(ag4_get_item_string(h.file, id, AG4_ITEM_KEY, key, sizeof key, &needed, nullptr) == AG4_OK);
        (void)ag4_get_item_string(h.file, id, AG4_ITEM_DESCRIPTION, description, sizeof description, &needed, nullptr);
        (void)ag4_get_item_text(h.file, id, 0, text, sizeof text, &needed, nullptr);
        out.push_back(std::string(key) + (*description ? ":" + std::string(description) : "") + "=" + text);
    }
    return out;
}
size_t count_of(const std::vector<std::string>& all, const std::string& start) {
    return static_cast<size_t>(std::count_if(all.begin(), all.end(), [&](const std::string& s) { return s.rfind(start, 0) == 0; }));
}

struct Kind {
    const char* file;
    Bytes bytes;
    int32_t type;
    const char* kind;          // of the map
    const char* key;           // of the entry
    const char* description;
    std::string entry;         // as the map names it
    const char* write;         // the list that writes this tag alone
};
const std::vector<Kind>& kinds() {
    static const std::vector<Kind> all = {
        {"a.mp3", wc::audio_10000(), AG4_TAG_ID3V2_3, "Id3v2", "TXXX", "Orchestra", "TXXX:Orchestra", "Mp3.Write = Id3v2:create"},
        {"b.mp3", wc::audio_10000(), AG4_TAG_ID3V2_3, "Id3v2", "TPE3", nullptr, "TPE3", "Mp3.Write = Id3v2:create"},
        {"c.mp3", wc::audio_10000(), AG4_TAG_ID3V2_3, "Id3v2", "COMM", "note", "COMM:note", "Mp3.Write = Id3v2:create"},
        {"d.mp3", wc::audio_10000(), AG4_TAG_APE2, "Ape", "Orchestra", nullptr, "Orchestra", "Mp3.Write = Ape:create"},
        {"a.ape", plainfiles::monkeys(), AG4_TAG_APE2, "Ape", "Orchestra", nullptr, "Orchestra", "Ape.Write = Ape:create"},
        {"a.wv", plainfiles::wavpack(), AG4_TAG_APE2, "Ape", "Orchestra", nullptr, "Orchestra", "WavPack.Write = Ape:create"},
        {"a.tta", plainfiles::tta(), AG4_TAG_APE2, "Ape", "Orchestra", nullptr, "Orchestra", "Tta.Write = Ape:create"},
        {"a.mpc", plainfiles::musepack(), AG4_TAG_APE2, "Ape", "Orchestra", nullptr, "Orchestra", "Musepack.Write = Ape:create"},
        {"a.aac", plainfiles::aac(), AG4_TAG_ID3V2_3, "Id3v2", "TXXX", "Orchestra", "TXXX:Orchestra", "Aac.Write = Id3v2:create"},
        {"a.flac", plainfiles::flac(), AG4_TAG_VORBIS_COMMENT, "VorbisComment", "ENSEMBLE", nullptr, "ENSEMBLE", "Flac.Write = VorbisComment:create"},
        {"a.wav", plainfiles::wave(), AG4_TAG_RIFF_INFO, "Info", "IMUS", nullptr, "IMUS", "Wav.Write = Info:create"},
        {"b.wav", plainfiles::wave(), AG4_TAG_ID3V2_3, "Id3v2", "TXXX", "Orchestra", "TXXX:Orchestra", "Wav.Write = Id3v2Chunk:create"},
        {"a.aiff", plainfiles::aiff(), AG4_TAG_AIFF_TEXT, "AiffText", "ANNO", nullptr, "ANNO", "Aiff.Write = AiffText:create"},
        {"a.m4a", plainfiles::plain_mp4(), AG4_TAG_MP4_ILST, "Ilst", "----:com.apple.iTunes:Orchestra", nullptr, "----:com.apple.iTunes:Orchestra", "Mp4.Write = Ilst:create"},
        {"b.m4a", plainfiles::plain_mp4(), AG4_TAG_MP4_MDTA, "Mdta", "com.example.orchestra", nullptr, "com.example.orchestra", "Mp4.Write = Mdta:create"},
        {"c.m4a", plainfiles::plain_mp4(), AG4_TAG_MP4_UDTA, "Udta", "\xC2\xA9prf", nullptr, "\xC2\xA9prf", "Mp4.Write = Udta:create"},
        {"d.m4a", plainfiles::plain_mp4(), AG4_TAG_3GPP_ASSET, "Gpp3", "auth", nullptr, "auth", "Mp4.Write = Gpp3:create"},
    };
    return all;
}

}  // namespace

TEST_CASE("field map, saving: a mapped set, change and removal give the file of the item calls, in every kind of tag", "[field-map][save]") {
    for (const Kind& k : kinds()) {
        INFO(k.file << " " << k.kind << " " << k.entry);
        const std::string map = std::string("Map.") + k.kind + ".Composer = " + k.entry + "\n" + k.write;
        const TagFile a(k.bytes, k.file), b(k.bytes, k.file);
        rules(b.h, map);
        item(a.h, add(a.h, k.type), k.key, k.description, "Quartet");
        saved(a.h);
        REQUIRE(ag4_set_field(b.h.file, AG4_FIELD_COMPOSER, "Quartet", nullptr) == AG4_OK);
        saved(b.h);
        CHECK((a.contents() == b.contents()));
        CHECK(field(b.h, AG4_FIELD_COMPOSER) == "Quartet");

        item(a.h, tag_of(a.h, {k.type, AG4_TAG_ID3V2_IN_CONTAINER}), k.key, k.description, "Another and longer quartet");
        saved(a.h);
        REQUIRE(ag4_set_field(b.h.file, AG4_FIELD_COMPOSER, "Another and longer quartet", nullptr) == AG4_OK);
        saved(b.h);
        CHECK((a.contents() == b.contents()));
        CHECK(field(b.h, AG4_FIELD_COMPOSER) == "Another and longer quartet");

        // M6: the calls for one tag
        const TagFile c(k.bytes, k.file);
        rules(c.h, map);
        const int64_t tag = add(c.h, k.type);
        REQUIRE(ag4_set_tag_field(c.h.file, tag, AG4_FIELD_COMPOSER, "First", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(c.h.file, tag, AG4_FIELD_COMPOSER, "Quartet", nullptr) == AG4_OK);
        saved(c.h);
        CHECK(field(c.h, AG4_FIELD_COMPOSER) == "Quartet");
        CHECK(count_of(items(c.h, tag_of(c.h, {k.type, AG4_TAG_ID3V2_IN_CONTAINER})), k.key) == 1);
        REQUIRE(ag4_remove_tag_field(c.h.file, tag_of(c.h, {k.type, AG4_TAG_ID3V2_IN_CONTAINER}), AG4_FIELD_COMPOSER, nullptr) == AG4_OK);
        saved(c.h);
        CHECK(field(c.h, AG4_FIELD_COMPOSER) == "<none>");

        REQUIRE(ag4_remove_field(b.h.file, AG4_FIELD_COMPOSER, nullptr) == AG4_OK);
        saved(b.h);
        CHECK(field(b.h, AG4_FIELD_COMPOSER) == "<none>");
    }
}

TEST_CASE("field map, saving: a field call and an item call for one entry in one set, the later one counts and there is one entry", "[field-map][save]") {
    for (const Kind& k : kinds()) {
        for (int order = 0; order < 3; ++order) {
            INFO(k.file << " " << k.kind << " " << k.entry << " order " << order);
            const TagFile s(k.bytes, k.file);
            rules(s.h, std::string("Map.") + k.kind + ".Composer = " + k.entry + "\n" + k.write);
            const int64_t tag = add(s.h, k.type);
            std::string wanted = "by field";
            if (order == 0) {
                item(s.h, tag, k.key, k.description, "by item");
                REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_COMPOSER, "by field", nullptr) == AG4_OK);
            } else if (order == 1) {
                REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_COMPOSER, "by field", nullptr) == AG4_OK);
                item(s.h, tag, k.key, k.description, "by item");
                wanted = "by item";
            } else {
                REQUIRE(ag4_set_tag_field(s.h.file, tag, AG4_FIELD_COMPOSER, "by field", nullptr) == AG4_OK);
                item(s.h, tag, k.key, k.description, "by item");
                wanted = "by item";
            }
            saved(s.h);
            CHECK(field(s.h, AG4_FIELD_COMPOSER) == wanted);
            CHECK(count_of(items(s.h, tag_of(s.h, {k.type, AG4_TAG_ID3V2_IN_CONTAINER})), k.key) == 1);
        }
    }
}

TEST_CASE("field map, saving: every line and name of one entry becomes one, and none after a removal", "[field-map][save]") {
    const TagFile s(plainfiles::flac(), "a.flac");
    const int64_t tag = add(s.h, AG4_TAG_VORBIS_COMMENT);
    int64_t id = 0;
    REQUIRE(ag4_set_item_text(s.h.file, tag, "MOOD", nullptr, nullptr, "a", &id, nullptr) == AG4_OK);
    REQUIRE(ag4_append_item_text(s.h.file, id, "b", nullptr) == AG4_OK);
    item(s.h, tag, "TITLE", nullptr, "T");
    saved(s.h);
    REQUIRE(count_of(items(s.h, tag_of(s.h, {AG4_TAG_VORBIS_COMMENT})), "MOOD") == 2);
    int32_t n = 0;
    REQUIRE(ag4_get_named_field_count(s.h.file, "mood", &n, nullptr) == AG4_OK);
    CHECK(n == 2);
    char buf[16];
    int32_t needed = 0;
    REQUIRE(ag4_get_named_field_value(s.h.file, "Mood", 1, buf, sizeof buf, &needed, nullptr) == AG4_OK);
    CHECK(std::string(buf) == "b");
    CHECK(ag4_get_named_field_value(s.h.file, "Mood", 2, buf, sizeof buf, &needed, nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_set_named_field(s.h.file, "Mood", "calm", nullptr) == AG4_OK);
    saved(s.h);
    CHECK(count_of(items(s.h, tag_of(s.h, {AG4_TAG_VORBIS_COMMENT})), "MOOD=calm") == 1);
    CHECK(count_of(items(s.h, tag_of(s.h, {AG4_TAG_VORBIS_COMMENT})), "MOOD") == 1);
    REQUIRE(ag4_remove_named_field(s.h.file, "MoOd", nullptr) == AG4_OK);
    saved(s.h);
    CHECK(named(s.h, "Mood") == "<none>");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "T");
}

TEST_CASE("field map, saving: the first entry of the version is written, the others stay and are told, a removal takes all", "[field-map][save]") {
    const std::string map = "Map.Id3v2.Composer = TMOO, TXXX:MOOD, Default";
    for (const int32_t version : {3, 4}) {
        INFO(version);
        const TagFile s(wc::audio_10000(), "a.mp3");
        const int64_t tag = add(s.h, version == 3 ? AG4_TAG_ID3V2_3 : AG4_TAG_ID3V2_4);
        item(s.h, tag, "TCOM", nullptr, "Bach");
        saved(s.h);
        rules(s.h, map);
        CHECK(field(s.h, AG4_FIELD_COMPOSER) == "Bach");
        REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_COMPOSER, "calm", nullptr) == AG4_OK);
        saved(s.h);
        const std::vector<std::string> all = items(s.h, id3v2_of(s.h));
        CHECK(count_of(all, version == 3 ? "TXXX:MOOD=calm" : "TMOO=calm") == 1);
        CHECK(count_of(all, "TCOM=Bach") == 1);   // O1
        CHECK(has(messages(s.h), "the ID3v2 tag holds another value of Composer in the entry AG4 uses for it"));
        CHECK(field(s.h, AG4_FIELD_COMPOSER) == "calm");
        REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_COMPOSER, nullptr) == AG4_OK);   // M3
        saved(s.h);
        CHECK(field(s.h, AG4_FIELD_COMPOSER) == "<none>");
    }
}

TEST_CASE("field map, saving: two fields with one entry, the later call counts with a warning", "[field-map][save]") {
    for (const bool title_last : {false, true}) {
        const TagFile s(wc::audio_10000(), "a.mp3");
        rules(s.h, "Map.Id3v2.Composer = TIT2");
        const auto title = [&] { REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "title", nullptr) == AG4_OK); };
        if (!title_last) title();
        REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_COMPOSER, "composer", nullptr) == AG4_OK);
        if (title_last) title();
        saved(s.h);
        CHECK(field(s.h, AG4_FIELD_TITLE) == (title_last ? "title" : "composer"));
        CHECK(field(s.h, AG4_FIELD_COMPOSER) == (title_last ? "title" : "composer"));
        CHECK(count_of(items(s.h, id3v2_of(s.h)), "TIT2") == 1);
        CHECK(has(messages(s.h), "are the same entry of the ID3v2 tag: the later call, for"));
    }
}

TEST_CASE("field map, saving: a named field goes into the free entry of every kind of tag, and by a map where there is none", "[field-map][save][named]") {
    struct Free {
        const char* file;
        Bytes bytes;
        const char* write;
        int32_t type;
        const char* start;   // of the item
    };
    const Free cases[] = {
        {"a.mp3", wc::audio_10000(), "", AG4_TAG_ID3V2_3, "TXXX:Mood="},
        {"b.mp3", wc::audio_10000(), "Mp3.Write = Ape:create", AG4_TAG_APE2, "Mood="},
        {"a.ape", plainfiles::monkeys(), "", AG4_TAG_APE2, "Mood="},
        {"a.wv", plainfiles::wavpack(), "", AG4_TAG_APE2, "Mood="},
        {"a.tta", plainfiles::tta(), "", AG4_TAG_APE2, "Mood="},
        {"a.mpc", plainfiles::musepack(), "", AG4_TAG_APE2, "Mood="},
        {"a.aac", plainfiles::aac(), "", AG4_TAG_ID3V2_3, "TXXX:Mood="},
        {"a.flac", plainfiles::flac(), "", AG4_TAG_VORBIS_COMMENT, "Mood="},
        {"a.ogg", plainfiles::ogg("vorbis"), "", AG4_TAG_VORBIS_COMMENT, "Mood="},
        {"a.opus", plainfiles::ogg("opus"), "", AG4_TAG_VORBIS_COMMENT, "Mood="},
        {"a.wav", plainfiles::wave(), "", AG4_TAG_ID3V2_IN_CONTAINER, "TXXX:Mood="},
        {"a.aiff", plainfiles::aiff(), "", AG4_TAG_ID3V2_IN_CONTAINER, "TXXX:Mood="},
        {"a.m4a", plainfiles::plain_mp4(), "", AG4_TAG_MP4_ILST, "----:com.apple.iTunes:Mood="},
        {"b.m4a", plainfiles::plain_mp4(), "Mp4.Write = Mdta:create", AG4_TAG_MP4_MDTA, "Mood="},
        {"a.wma", plainfiles::asf("plain"), "", AG4_TAG_ASF_EXTENDED, "Mood="},
    };
    for (const Free& c : cases) {
        INFO(c.file);
        const TagFile s(c.bytes, c.file);
        rules(s.h, c.write);
        CHECK(named(s.h, "Mood") == "<none>");
        REQUIRE(ag4_set_named_field(s.h.file, "Mood", "calm", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "Beside it", nullptr) == AG4_OK);   // N3: one set
        saved(s.h);
        CHECK(named(s.h, "mood") == "calm");
        CHECK(field(s.h, AG4_FIELD_TITLE) == "Beside it");
        CHECK(count_of(items(s.h, tag_of(s.h, {c.type})), std::string(c.start) + "calm") == 1);
        REQUIRE(ag4_set_named_field(s.h.file, "MOOD", "wild", nullptr) == AG4_OK);
        saved(s.h);
        CHECK(count_of(items(s.h, tag_of(s.h, {c.type})), std::string(c.start) + "wild") == 1);   // O6: the spelling of the file
        REQUIRE(ag4_remove_named_field(s.h.file, "mood", nullptr) == AG4_OK);
        saved(s.h);
        CHECK(named(s.h, "Mood") == "<none>");
        CHECK(field(s.h, AG4_FIELD_TITLE) == "Beside it");
    }
    // N2: no free entries
    const TagFile s(plainfiles::wave(), "x.wav");
    rules(s.h, "Wav.Write = Info:create");
    REQUIRE(ag4_set_named_field(s.h.file, "Mood", "calm", nullptr) == AG4_OK);
    const Result r = try_save(s.h);
    CHECK(r.status == AG4_UNSUPPORTED);
    CHECK(has(r.message, "takes the field Mood"));
    REQUIRE(ag4_discard_changes(s.h.file, nullptr) == AG4_OK);
    rules(s.h, "Wav.Write = Info:create\nMap.Info.Mood = IMOO");
    REQUIRE(ag4_set_named_field(s.h.file, "Mood", "calm", nullptr) == AG4_OK);
    saved(s.h);
    CHECK(named(s.h, "Mood") == "calm");
    CHECK(count_of(items(s.h, tag_of(s.h, {AG4_TAG_RIFF_INFO})), "IMOO=calm") == 1);
}

TEST_CASE("field map, saving: the name of a field of AG4 is that field, and a name nobody can use is refused", "[field-map][save][named]") {
    const TagFile s(wc::audio_10000(), "a.mp3");
    REQUIRE(ag4_set_named_field(s.h.file, "albumartist", "Band", nullptr) == AG4_OK);
    saved(s.h);
    CHECK(field(s.h, AG4_FIELD_ALBUM_ARTIST) == "Band");
    CHECK(named(s.h, "AlbumArtist") == "Band");
    char buf[8];
    int32_t needed = 0;
    for (const std::string& name : {std::string(), std::string(" Mood"), std::string("Mood "), std::string("a\nb"), std::string("\xFF"), std::string(256, 'x')}) {
        INFO(name);
        CHECK(ag4_get_named_field(s.h.file, name.c_str(), buf, sizeof buf, &needed, nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_set_named_field(s.h.file, name.c_str(), "v", nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_remove_named_field(s.h.file, name.c_str(), nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_get_edited_named_field(s.h.file, name.c_str(), buf, sizeof buf, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    }
    CHECK(ag4_get_named_field(s.h.file, nullptr, buf, sizeof buf, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(s.h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    // a name the keys of the tag cannot hold: no place there, and the message says so
    const TagFile f(plainfiles::flac(), "a.flac");
    CHECK(named(f.h, "Stimmung \xC3\xBC") == "<none>");
    REQUIRE(ag4_set_named_field(f.h.file, "Stimmung \xC3\xBC", "v", nullptr) == AG4_OK);
    CHECK(try_save(f.h).status == AG4_UNSUPPORTED);
}

TEST_CASE("field map, saving: named fields with a map move out of a tag that goes, others are counted", "[field-map][save][named]") {
    const TagFile s(wc::audio_10000(), "a.mp3");
    const int64_t ape = add(s.h, AG4_TAG_APE2);
    item(s.h, ape, "Mood", nullptr, "calm");
    item(s.h, ape, "Place", nullptr, "Rome");
    item(s.h, ape, "Album", nullptr, "Moved");
    saved(s.h);
    rules(s.h, "Mp3.Write = Id3v2:create\nMp3.Remove = Ape\nMap.Ape.Mood = MOOD\nMap.Id3v2.Mood = TXXX:Mood");
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
    saved(s.h);
    CHECK(ape_of(s.h) == 0);
    CHECK(named(s.h, "Mood") == "calm");
    CHECK(field(s.h, AG4_FIELD_ALBUM) == "Moved");
    CHECK(named(s.h, "Place") == "<none>");
    CHECK(has(messages(s.h), "with it 1 item"));
}

TEST_CASE("field map, saving: a list of one field decides which tags it goes into", "[field-map][save][lists]") {
    const auto make = [] {
        auto s = std::make_unique<TagFile>(wc::audio_10000(), "a.mp3");
        for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_ID3V1}) {
            const int64_t id = add(s->h, type);
            REQUIRE(ag4_set_tag_field(s->h.file, id, AG4_FIELD_COMMENT, "old", nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(s->h.file, id, AG4_FIELD_TITLE, "old", nullptr) == AG4_OK);
        }
        saved(s->h);
        return s;
    };
    const auto s = make();
    rules(s->h, "Mp3.Write.Comment = Id3v2:create");
    REQUIRE(ag4_set_field(s->h.file, AG4_FIELD_COMMENT, "new", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(s->h.file, AG4_FIELD_TITLE, "new", nullptr) == AG4_OK);
    saved(s->h);
    CHECK(tag_field(s->h, id3v2_of(s->h), AG4_FIELD_COMMENT) == "new");
    CHECK(tag_field(s->h, tag_of(s->h, {AG4_TAG_ID3V1}), AG4_FIELD_COMMENT) == "old");   // F2, O4
    CHECK(tag_field(s->h, tag_of(s->h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "new");     // the list of the group
    REQUIRE(ag4_remove_field(s->h.file, AG4_FIELD_COMMENT, nullptr) == AG4_OK);
    saved(s->h);
    CHECK(field(s->h, AG4_FIELD_COMMENT) == "old");
    CHECK(has(messages(s->h), "the ID3v1 tag still holds Comment"));

    // a tag made for one field alone holds that field alone
    const auto t = make();
    rules(t->h, "Mp3.Write.Mood = Ape:create");
    REQUIRE(ag4_set_named_field(t->h.file, "Mood", "calm", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(t->h.file, AG4_FIELD_TITLE, "new", nullptr) == AG4_OK);
    saved(t->h);
    CHECK((items(t->h, ape_of(t->h)) == std::vector<std::string>{"Mood=calm"}));
    CHECK(count_of(items(t->h, id3v2_of(t->h)), "TXXX") == 0);

    // a field without a list that names a tag is read-only, the others are not
    const auto u = make();
    rules(u->h, "Mp3.Write.Title = None");
    CHECK(ag4_set_field(u->h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_field(u->h.file, AG4_FIELD_ALBUM, "x", nullptr) == AG4_OK);
    rules(u->h, "Mp3.Write = None\nMp3.Write.Title = Id3v1");
    CHECK(ag4_set_field(u->h.file, AG4_FIELD_ALBUM, "y", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_discard_changes(u->h.file, nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(u->h.file, AG4_FIELD_TITLE, "only there", nullptr) == AG4_OK);
    saved(u->h);
    CHECK(tag_field(u->h, id3v2_of(u->h), AG4_FIELD_TITLE) == "old");
    CHECK(tag_field(u->h, tag_of(u->h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "only there");
}

TEST_CASE("field map, saving: an ID3v1 slot can stand for another field", "[field-map][save]") {
    const TagFile s(wc::audio_10000(), "a.mp3");
    rules(s.h, "Mp3.Write = Id3v1:create\nMap.Id3v1.Composer = COMMENT\nMap.Id3v1.Comment = Default");
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_COMPOSER, "Bach", nullptr) == AG4_OK);
    saved(s.h);
    CHECK(field(s.h, AG4_FIELD_COMPOSER) == "Bach");
    CHECK(field(s.h, AG4_FIELD_COMMENT) == "Bach");
}

TEST_CASE("field map: reading what was set gives what the save leaves", "[field-map][save][edited]") {
    const TagFile s(wc::audio_10000(), "a.mp3");
    CHECK(edited(s.h, AG4_FIELD_TITLE) == "<none>");
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "A", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TRACK, "3/12", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_DATE, "2004-05-01", nullptr) == AG4_OK);
    REQUIRE(ag4_set_named_field(s.h.file, "Mood", "calm", nullptr) == AG4_OK);
    CHECK(field(s.h, AG4_FIELD_TITLE) == "<none>");   // the file
    CHECK(edited(s.h, AG4_FIELD_TITLE) == "A");
    CHECK(edited(s.h, AG4_FIELD_TRACK) == "3/12");      // E1: as given
    CHECK(edited(s.h, AG4_FIELD_TRACK_TOTAL) == "12");  // E2
    CHECK(edited(s.h, AG4_FIELD_YEAR) == "2004");
    CHECK(edited_named(s.h, "MOOD") == "calm");
    CHECK(edited_named(s.h, "title") == "A");
    CHECK(edited_named(s.h, "Other") == "<none>");
    saved(s.h);
    CHECK(edited(s.h, AG4_FIELD_TITLE) == "A");
    CHECK(edited(s.h, AG4_FIELD_TRACK) == "3");         // the file again
    REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_named_field(s.h.file, "mood", nullptr) == AG4_OK);
    CHECK(edited(s.h, AG4_FIELD_TITLE) == "<none>");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "A");
    CHECK(edited_named(s.h, "Mood") == "<none>");
    CHECK(named(s.h, "Mood") == "calm");
    REQUIRE(ag4_discard_changes(s.h.file, nullptr) == AG4_OK);
    CHECK(edited(s.h, AG4_FIELD_TITLE) == "A");
    CHECK(edited_named(s.h, "Mood") == "calm");
}

TEST_CASE("field map: of a year and a date in one set the one that the save keeps is read, in either order", "[field-map][save][edited]") {
    const std::pair<const char*, Bytes> files[] = {{"a.mp3", wc::audio_10000()}, {"a.flac", plainfiles::flac()}, {"a.ape", plainfiles::monkeys()}, {"a.wav", plainfiles::wave()}, {"a.aiff", plainfiles::aiff()},
                                                   {"a.m4a", plainfiles::plain_mp4()}, {"a.ogg", plainfiles::ogg("vorbis")}, {"a.wma", plainfiles::asf("plain")}, {"a.aac", plainfiles::aac()}, {"a.tta", plainfiles::tta()}, {"a.mpc", plainfiles::musepack()}};
    for (const auto& [name, bytes] : files) {
        for (const bool date_last : {false, true}) {
            for (const char* other : {"1999", ""}) {   // another year, or none
                INFO(name << (date_last ? " Date" : " Year") << " last, Year " << (*other ? other : "removed"));
                const TagFile s(bytes, name);
                REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
                const auto year = [&] { REQUIRE((*other ? ag4_set_field(s.h.file, AG4_FIELD_YEAR, other, nullptr) : ag4_remove_field(s.h.file, AG4_FIELD_YEAR, nullptr)) == AG4_OK); };
                if (date_last) year();
                REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_DATE, "2004-05-01", nullptr) == AG4_OK);
                if (!date_last) year();
                const std::string y = edited(s.h, AG4_FIELD_YEAR), d = edited(s.h, AG4_FIELD_DATE);
                saved(s.h);
                CHECK(field(s.h, AG4_FIELD_YEAR) == y);
                CHECK(field(s.h, AG4_FIELD_DATE) == d);
            }
        }
    }
}

// A removal of Date must not take a Year with it that is set after it: the save leaves what two saves, one per call, would leave.
TEST_CASE("field map: a year set after the date was removed is written, without the rest of the old date", "[field-map][save][edited][year]") {
    const std::pair<const char*, Bytes> files[] = {{"a.mp3", wc::audio_10000()}, {"a.flac", plainfiles::flac()}, {"a.ape", plainfiles::monkeys()}, {"a.wav", plainfiles::wave()}, {"a.aiff", plainfiles::aiff()},
                                                   {"a.m4a", plainfiles::plain_mp4()}, {"a.ogg", plainfiles::ogg("vorbis")}, {"a.wma", plainfiles::asf("plain")}, {"a.aac", plainfiles::aac()}, {"a.tta", plainfiles::tta()}, {"a.mpc", plainfiles::musepack()}};
    const auto set = [](const Handle& h, int32_t f, const char* v) { REQUIRE((v ? ag4_set_field(h.file, f, v, nullptr) : ag4_remove_field(h.file, f, nullptr)) == AG4_OK); };
    for (const auto& [name, bytes] : files)
        for (const char* old : {"", "2001-02-03"})
            for (const int calls : {0, 1, 2, 3}) {   // 0: the removal, then the year; 1: a year in front too; 2: a call per tag between them; 3: the removal last
                INFO(name << " old \"" << old << "\" calls " << calls);
                const TagFile s(bytes, name);
                set(s.h, AG4_FIELD_TITLE, "T");
                if (*old) set(s.h, AG4_FIELD_DATE, old);
                saved(s.h);
                if (calls == 1 || calls == 3) set(s.h, AG4_FIELD_YEAR, "1977");
                set(s.h, AG4_FIELD_DATE, nullptr);
                if (calls == 2) {
                    int64_t tags[8] = {};
                    int32_t n = 0;
                    REQUIRE(ag4_list_tags(s.h.file, tags, 8, &n, nullptr) == AG4_OK);
                    REQUIRE(ag4_set_tag_field(s.h.file, tags[0], AG4_FIELD_TITLE, "U", nullptr) == AG4_OK);
                }
                if (calls != 3) set(s.h, AG4_FIELD_YEAR, "1999");
                const std::string expected = calls == 3 ? "<none>" : "1999";
                CHECK(edited(s.h, AG4_FIELD_YEAR) == expected);
                CHECK(edited(s.h, AG4_FIELD_DATE) == expected);
                const Result r = try_save(s.h);
                CHECK(good(r.status));
                CHECK(r.message.find("ear") == std::string::npos);    // nothing is lost: no word of it
                CHECK(r.message.find("ate") == std::string::npos);
                CHECK(field(s.h, AG4_FIELD_YEAR) == expected);
                CHECK(field(s.h, AG4_FIELD_DATE) == expected);
            }
}

TEST_CASE("field map: a year, a date and a year again: Date decides, in MP4 and ASF files the last call", "[field-map][save][edited][year]") {
    const std::pair<const char*, Bytes> files[] = {{"a.m4a", plainfiles::plain_mp4()}, {"a.wma", plainfiles::asf("plain")}, {"a.flac", plainfiles::flac()}};
    for (const auto& [name, bytes] : files) {
        INFO(name);
        const TagFile s(bytes, name);
        REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_YEAR, "1977", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
        const bool date_decides = std::string(name) == "a.flac";
        CHECK(edited(s.h, AG4_FIELD_YEAR) == (date_decides ? "2001" : "1999"));
        CHECK(edited(s.h, AG4_FIELD_DATE) == (date_decides ? "2001-02-03" : "1999"));
        saved(s.h);
        CHECK(field(s.h, AG4_FIELD_YEAR) == (date_decides ? "2001" : "1999"));
        CHECK(field(s.h, AG4_FIELD_DATE) == (date_decides ? "2001-02-03" : "1999"));
    }
}

TEST_CASE("field map: a year and a date with entries of their own stay apart when the date is removed", "[field-map][save][edited][year]") {
    const TagFile s(plainfiles::flac(), "a.flac");
    rules(s.h, "Map.VorbisComment.Year = RELEASEYEAR\nMap.VorbisComment.Date = RECORDED");
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_YEAR, "1977", nullptr) == AG4_OK);
    saved(s.h);
    REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_DATE, nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
    CHECK(edited(s.h, AG4_FIELD_YEAR) == "1999");
    CHECK(edited(s.h, AG4_FIELD_DATE) == "<none>");
    saved(s.h);
    CHECK(field(s.h, AG4_FIELD_YEAR) == "1999");
    CHECK(field(s.h, AG4_FIELD_DATE) == "<none>");
}

TEST_CASE("field map: the parts of one value answer as the save leaves them, over random calls in every format", "[field-map][save][edited]") {
    std::mt19937 rng(20261228);
    const std::pair<const char*, Bytes> files[] = {{"a.mp3", wc::audio_10000()}, {"a.flac", plainfiles::flac()},           {"a.ape", plainfiles::monkeys()},
                                                   {"a.m4a", plainfiles::plain_mp4()}, {"a.ogg", plainfiles::ogg("vorbis")}, {"a.wma", plainfiles::asf("plain")}, {"a.aac", plainfiles::aac()}};
    const std::pair<int32_t, std::vector<const char*>> units[] = {
        {AG4_FIELD_TRACK, {"3", "3/12", "7/9"}}, {AG4_FIELD_TRACK_TOTAL, {"12", "10"}}, {AG4_FIELD_YEAR, {"2004", "1999"}}, {AG4_FIELD_DATE, {"2004-05-01", "1987"}}};
    for (const auto& [name, bytes] : files) {
        for (int run = 0; run < 25; ++run) {
            const TagFile s(bytes, name);
            std::string what = name;
            for (int round = 0; round < 2; ++round) {
                bool year = false;   // of Year and Date in one set the format decides
                for (unsigned left = 1 + rng() % 3; left > 0; --left) {
                    const auto& [f, values] = units[rng() % 4];
                    const bool date = f == AG4_FIELD_YEAR || f == AG4_FIELD_DATE;
                    if (date && std::exchange(year, true)) continue;
                    const unsigned pick = static_cast<unsigned>(rng() % (values.size() + 1));
                    what += " " + std::string(ag4::field_name(static_cast<ag4::Field>(f))) + "=" + (pick < values.size() ? values[pick] : "-");
                    REQUIRE((pick < values.size() ? ag4_set_field(s.h.file, f, values[pick], nullptr) : ag4_remove_field(s.h.file, f, nullptr)) == AG4_OK);
                }
                std::vector<std::string> before;
                for (const auto& [f, values] : units) before.push_back(edited(s.h, f));
                INFO(what);
                saved(s.h);
                for (size_t i = 0; i < 4; ++i) {
                    const std::string now = field(s.h, units[i].first);
                    INFO(ag4::field_name(static_cast<ag4::Field>(units[i].first)));
                    CHECK(now == (units[i].first == AG4_FIELD_TRACK ? before[i].substr(0, before[i].find('/')) : before[i]));
                }
                what += " |";
            }
        }
    }
}
