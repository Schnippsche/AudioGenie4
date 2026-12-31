// SPDX-License-Identifier: LGPL-2.1-or-later
// The map of the general fields and the lists per field (docs/formats/tag-rules.md): the text of the configuration, and the reading by them.
#include "catch2/catch_amalgamated.hpp"

#include "config/field_map.hpp"
#include "config/text.hpp"
#include "config/values.hpp"
#include "support/plain_files.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"
#include "tags/fields_write.hpp"

#include <ag4/ag4.h>

#include <string>
#include <vector>

using namespace tagsave;
namespace wc = writecheck;

namespace {

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

ag4::ConfigValues loaded(const std::string& text) {
    ag4::ConfigValues v;
    INFO(text);
    CHECK(ag4::load_text(v, text).empty());
    return v;
}

// "" when the text loads, else the message.
std::string refusal(const std::string& text) {
    ag4::ConfigValues v;
    const ag4::ConfigValues before = v;
    try {
        (void)ag4::load_text(v, text);
        return {};
    } catch (const ag4::Failure& f) {
        CHECK(f.status() == AG4_INVALID_ARGUMENT);
        CHECK(v == before);
        return f.what();
    }
}

// The lines of the saved text behind "Maps =".
std::string lines_of(const ag4::ConfigValues& v) {
    const std::string text = ag4::save_text(v);
    const size_t at = text.find("\nMaps =\n");
    REQUIRE(at != std::string::npos);
    return text.substr(at + 8);
}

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

std::string field(const Handle& h, int32_t f) {
    char buf[1024];
    int32_t needed = 0;
    const ag4_status st = ag4_get_field(h.file, f, buf, sizeof buf, &needed, nullptr);
    return st == AG4_OK ? std::string(buf) : st == AG4_NOT_FOUND ? std::string("<none>") : "status " + std::to_string(st);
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

}  // namespace

TEST_CASE("field map: the lines are kept, shown in one form and restored", "[field-map]") {
    const std::string text =
        "Map.Id3v2.AlbumArtist = TPE2, TXXX:ALBUMARTIST\n"
        "Map.VorbisComment.Comment = DESCRIPTION, Default\n"
        "Map.Info.Composer = IMUS\n"
        "Map.AiffText.Album = (c)\n"
        "Map.Id3v1.Composer = COMMENT\n"
        "Map.Ilst.Mood = ----:com.apple.iTunes:MOOD\n"
        "Map.Id3v2.Mood = TMOO, \"TXXX:a, \"\"b\"\"\"\n"
        "Mp3.Read.Lyrics = Lyrics3, Id3v2\n"
        "Mp3.Write.Comment = Id3v2:create\n";
    const ag4::ConfigValues v = loaded(text);
    CHECK(lines_of(v) == text);
    CHECK(loaded(ag4::save_text(v)) == v);
    // a saved text takes the lines away that it does not have
    ag4::ConfigValues other = loaded("Map.Ape.Title = Name\n");
    CHECK(ag4::load_text(other, ag4::save_text(v)).empty());
    CHECK(other == v);
    CHECK(ag4::ConfigValues() == loaded(""));
    CHECK_FALSE(v == ag4::ConfigValues());

    const ag4::MapLine* line = v.field_setup().map(ag4::MapKind::Id3v2, "MOOD");   // O6
    REQUIRE(line != nullptr);
    REQUIRE(line->entries.size() == 2);
    CHECK(line->entries[1].key == "TXXX");
    CHECK(line->entries[1].description == "a, \"b\"");
}

TEST_CASE("field map: a later line replaces, an empty one takes away, and Maps takes all", "[field-map]") {
    ag4::ConfigValues v = loaded("Map.Id3v2.Mood = TMOO\nMap.Ape.Mood = Mood\nMp3.Read.mood = Ape\n");
    CHECK(ag4::load_text(v, "Map.Id3v2.MOOD = TXXX:Mood").empty());   // one line alone, and the rest stays
    CHECK(lines_of(v) == "Map.Ape.Mood = Mood\nMap.Id3v2.MOOD = TXXX:Mood\nMp3.Read.mood = Ape\n");
    CHECK(ag4::load_text(v, "map.id3v2.mood = TMOO").size() == 1);    // the keys are written as the others: an unknown key is told
    CHECK(ag4::load_text(v, "Map.Id3v2.Mood =\nMp3.Read.Mood =").empty());
    CHECK(lines_of(v) == "Map.Ape.Mood = Mood\n");
    CHECK(ag4::load_text(v, "Maps =\nMap.Ape.title = Name").empty());
    CHECK(lines_of(v) == "Map.Ape.Title = Name\n");                   // a field of AG4 has one spelling
    CHECK(ag4::load_text(v, "Maps =").empty());
    CHECK(v == ag4::ConfigValues());
}

TEST_CASE("field map: a line nothing can be done with is refused with its number", "[field-map]") {
    CHECK(has(refusal("# x\nMap.Lyrics3.Title = ETT"), "line 2: Map.Lyrics3.Title names no kind of tag with a map: 'Lyrics3' (possible: Id3v2, Ape,"));
    CHECK(has(refusal("Map.Title = TIT2"), "line 1: "));
    CHECK(has(refusal("Map.Id3v2. = TIT2"), "names no field"));
    CHECK(has(refusal("Maps = all"), "takes no value"));
    CHECK(has(refusal("Mp3.Remove.Title = Ape"), "is no list of a field"));
    CHECK(has(refusal("Mp3.Read.Title = Ilst"), "has no tag 'Ilst'"));
    CHECK(has(refusal("Mp3.Remove = Id3v1\nMp3.Write.Title = Id3v1"), "Id3v1 cannot stand in Mp3.Write.Title and in Mp3.Remove"));
    for (const char* entry : {"POPM", "APIC", "TXXX", "TXXX:", "tit2", "TIT", "TIT2:x", "PRIV", "TIT2,", ",TIT2", "TIT2, TIT2", "\"TXXX:a", "\"TXXX:a\" b", "Default, Default"}) {
        INFO(entry);
        CHECK(has(refusal(std::string("Map.Id3v2.Title = ") + entry), "line 1: Map.Id3v2.Title"));
    }
    const std::pair<const char*, const char*> bad[] = {{"Ape", "x"},       {"Ape", "Cover Art (Front)"}, {"VorbisComment", "A=B"}, {"VorbisComment", "METADATA_BLOCK_PICTURE"},
                                                       {"Ilst", "covr"},   {"Ilst", "trkn"},             {"Ilst", "abc"},          {"Mdta", "#1"},
                                                       {"Udta", "nam"},    {"Gpp3", "thmb"},             {"Info", "INAME"},        {"AiffText", "SSND"},
                                                       {"Id3v1", "SPEED"}, {"Asf", "WM/Picture"}};
    for (const auto& [kind, entry] : bad) {
        INFO(kind << " " << entry);
        CHECK_FALSE(refusal(std::string("Map.") + kind + ".Title = " + entry).empty());
    }
    std::string many = "Map.Ape.Title = K0";
    for (int i = 1; i < 16; ++i) many += ", K" + std::to_string(i);
    CHECK(refusal(many).empty());
    CHECK(has(refusal(many + ", K16"), "more than 16 entries"));
    // a value with an entry of another program's name is no error where the format allows the key
    CHECK(refusal("Map.Asf.Mood = WM/Mood\nMap.Mdta.Mood = com.example.mood\nMap.Gpp3.Title = titl\nMap.Gpp3.Year = yrrc\nMap.Udta.Title = \xC2\xA9nam\nMap.Ilst.Bpm = tmpo").empty());
}

TEST_CASE("field map: reading takes the first entry of the line that has a value", "[field-map]") {
    const TagFile make(wc::audio_10000(), "make.mp3");
    const int64_t v2 = add(make.h, AG4_TAG_ID3V2_3);
    item(make.h, v2, "TPE2", nullptr, "Band");
    item(make.h, v2, "TCON", nullptr, "17");
    item(make.h, v2, "TXXX", "AlbumArtist", "Extended");
    item(make.h, v2, "COMM", "note", "Described");
    const int64_t ape = add(make.h, AG4_TAG_APE2);
    item(make.h, ape, "Mood", nullptr, "calm");
    REQUIRE(save(make.h) >= 0);
    const TagFile s(make.contents(), "song.mp3");
    const Handle& h = s.h;
    CHECK(field(h, AG4_FIELD_ALBUM_ARTIST) == "Band");
    CHECK(field(h, AG4_FIELD_GENRE) == "Rock");
    CHECK(field(h, AG4_FIELD_COMMENT) == "<none>");

    rules(h, "Map.Id3v2.AlbumArtist = TXXX:ALBUMARTIST, Default");
    CHECK(field(h, AG4_FIELD_ALBUM_ARTIST) == "Extended");
    CHECK(tag_field(h, tag_of(h, {AG4_TAG_ID3V2_3}), AG4_FIELD_ALBUM_ARTIST) == "Extended");   // M6
    rules(h, "Map.Id3v2.AlbumArtist = TXXX:OTHER, Default");
    CHECK(field(h, AG4_FIELD_ALBUM_ARTIST) == "Band");
    rules(h, "Map.Id3v2.AlbumArtist = TXXX:OTHER");   // without Default the own way is gone
    CHECK(field(h, AG4_FIELD_ALBUM_ARTIST) == "<none>");
    rules(h, "Map.Id3v2.Genre = TCON");   // plain text: no conversion
    CHECK(field(h, AG4_FIELD_GENRE) == "17");
    rules(h, "Map.Id3v2.Genre = Default");
    CHECK(field(h, AG4_FIELD_GENRE) == "Rock");
    rules(h, "Map.Id3v2.Comment = COMM:NOTE\nMap.Ape.Title = MOOD");
    CHECK(field(h, AG4_FIELD_COMMENT) == "Described");
    CHECK(field(h, AG4_FIELD_TITLE) == "calm");
    rules(h, "");
    CHECK(field(h, AG4_FIELD_TITLE) == "<none>");
}

TEST_CASE("field map: reading by an entry in every kind of tag", "[field-map]") {
    struct Case {
        const char* name;
        Bytes bytes;
        int32_t type;
        const char* kind;
        const char* key;
    };
    const Case cases[] = {
        {"a.mp3", wc::audio_10000(), AG4_TAG_APE2, "Ape", "Orchestra"},
        {"a.flac", plainfiles::flac(), AG4_TAG_VORBIS_COMMENT, "VorbisComment", "ENSEMBLE"},
        {"a.wav", plainfiles::wave(), AG4_TAG_RIFF_INFO, "Info", "IMUS"},
        {"a.aiff", plainfiles::aiff(), AG4_TAG_AIFF_TEXT, "AiffText", "ANNO"},
        {"a.m4a", plainfiles::plain_mp4(), AG4_TAG_MP4_ILST, "Ilst", "----:com.apple.iTunes:Orchestra"},
        {"b.m4a", plainfiles::plain_mp4(), AG4_TAG_MP4_MDTA, "Mdta", "com.example.orchestra"},
        {"c.m4a", plainfiles::plain_mp4(), AG4_TAG_MP4_UDTA, "Udta", "\xC2\xA9prf"},
        {"d.m4a", plainfiles::plain_mp4(), AG4_TAG_3GPP_ASSET, "Gpp3", "auth"},
    };
    for (const Case& c : cases) {
        INFO(c.name << " " << c.kind);
        const TagFile make(c.bytes, c.name);
        item(make.h, add(make.h, c.type), c.key, nullptr, "Quartet");
        REQUIRE(save(make.h) >= 0);
        const TagFile s(make.contents(), c.name);
        CHECK(field(s.h, AG4_FIELD_COMPOSER) == "<none>");
        rules(s.h, std::string("Map.") + c.kind + ".Composer = " + c.key);
        CHECK(field(s.h, AG4_FIELD_COMPOSER) == "Quartet");
    }
}

TEST_CASE("field map: a map of the built-in way alone reads as no map", "[field-map]") {
    std::string text;
    for (const char* kind : {"Id3v2", "Ape", "Id3v1", "VorbisComment", "Info", "AiffText", "Ilst", "Mdta", "Udta", "Gpp3", "Asf"})
        for (int32_t f = 1; f <= AG4_FIELD_REPLAYGAIN_ALBUM; ++f) text += std::string("Map.") + kind + "." + ag4::field_name(static_cast<ag4::Field>(f)) + " = Default\n";
    const auto same = [&](const Bytes& bytes, const std::string& name) {
        INFO(name);
        const TagFile a(bytes, name), b(bytes, name);
        rules(b.h, text);
        for (int32_t f = 1; f <= AG4_FIELD_REPLAYGAIN_ALBUM; ++f) CHECK(field(a.h, f) == field(b.h, f));
    };
    for (const auto& [name, bytes] : testsupport::mp4v::vectors_8b().inputs) same(bytes, "x.m4a");
    for (const auto& [name, bytes] : testsupport::asfv::vectors().inputs) same(bytes, "x.wma");
    for (const auto& [name, bytes] : testsupport::oggv::vectors().inputs) same(bytes, "x.ogg");
}

TEST_CASE("field map: a list of one field alone decides where it is read", "[field-map]") {
    const TagFile make(wc::audio_10000(), "make.mp3");
    for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_APE2}) {
        const int64_t id = add(make.h, type);
        const std::string of = type == AG4_TAG_APE2 ? "ape" : "v2";
        REQUIRE(ag4_set_tag_field(make.h.file, id, AG4_FIELD_TITLE, of.c_str(), nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(make.h.file, id, AG4_FIELD_ALBUM, of.c_str(), nullptr) == AG4_OK);
    }
    REQUIRE(save(make.h) >= 0);
    const TagFile s(make.contents(), "song.mp3");
    rules(s.h, "Mp3.Read.Album = Ape, Id3v2\nFlac.Read.Title = Ape");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "v2");
    CHECK(field(s.h, AG4_FIELD_ALBUM) == "ape");
    int64_t id = 0;
    REQUIRE(ag4_get_field_tag(s.h.file, AG4_FIELD_ALBUM, &id, nullptr) == AG4_OK);
    CHECK(id == ape_of(s.h));
    rules(s.h, "Mp3.Read = Ape\nMp3.Read.Title = None");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "<none>");
    CHECK(field(s.h, AG4_FIELD_ALBUM) == "ape");
}
