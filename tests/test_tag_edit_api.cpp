// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing per tag and per item, task 1: IDs are never used twice in the life of a handle; one general field of one named tag.
#include "catch2/catch_amalgamated.hpp"

#include "support/aiff_write_checks.hpp"
#include "support/flac_builder.hpp"
#include "support/flac_write_checks.hpp"
#include "support/memory_io.hpp"
#include "support/asf_builder.hpp"
#include "support/picture_checks.hpp"
#include "support/riff_builder.hpp"
#include "support/tempdir.hpp"
#include "support/wav_write_checks.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <chrono>
#include <clocale>
#include <filesystem>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;

struct Handle {
    ag4_file* file = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { ag4_close(file); }
};

// A file of a temporary directory and the handle opened on it.
struct Disk {
    testsupport::TempDir dir;
    std::filesystem::path local = dir.path() / "song.mp3";
    std::string path = testsupport::utf8(local);
    explicit Disk(const Bytes& bytes, const char* name = "song.mp3") : local(dir.path() / name), path(testsupport::utf8(local)) {
        testsupport::write_file(local, bytes);
    }
    Bytes contents() const { return testsupport::read_file(local); }
};

ag4_status open(Handle& h, const std::string& path, const ag4_call_options* options = nullptr) {
    return ag4_open(path.c_str(), options, &h.file, nullptr);
}

namespace wc = writecheck;

std::vector<int64_t> tag_ids(const Handle& h) {
    int32_t n = 0;
    REQUIRE(ag4_list_tags(h.file, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    REQUIRE(ag4_list_tags(h.file, ids.data(), n, &n, nullptr) == AG4_OK);
    return ids;
}

int64_t tag_of_type(const Handle& h, int32_t type) {
    for (const int64_t id : tag_ids(h)) {
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
        if (info.type == type) return id;
    }
    return 0;
}

std::string tag_field(const Handle& h, int64_t tag, int32_t f) {
    int32_t needed = 0;
    const ag4_status st = ag4_get_tag_field(h.file, tag, f, nullptr, 0, &needed, nullptr);
    if (st != AG4_OK && st != AG4_BUFFER_TOO_SMALL) return "<" + std::string(ag4_status_name(st)) + ">";
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_tag_field(h.file, tag, f, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

ag4_save_report fresh_report() {
    ag4_save_report r{};
    r.struct_size = sizeof r;
    r.strategy = -1;
    return r;
}

Bytes all_tags_file() {
    return wc::mb::cat({wc::id3v2_tag(4096, "V2 title", "V2 artist"), wc::audio_10000(), wc::ape_tag("Title", "Ape title"), wc::id3v1_tag("V1 title", "V1 artist")});
}

Bytes id3v2_id3v1_file() {
    return wc::mb::cat({wc::id3v2_tag(4096, "V2 title", "V2 artist"), wc::audio_10000(), wc::id3v1_tag("V1 title", "V1 artist")});
}

}  // namespace

TEST_CASE("tag edit: a field reads from the named tag, without the priority", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "V2 title");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "V1 title");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_LYRICS) == "<NotFound>");
    CHECK(tag_field(h, 999999, AG4_FIELD_TITLE) == "<NotFound>");
    int32_t n = -1;
    REQUIRE(ag4_get_tag_field_count(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, &n, nullptr) == AG4_OK);
    CHECK(n == 1);
}

TEST_CASE("tag edit: an ID from before a save never names anything again", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> before = tag_ids(h);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const std::vector<int64_t> after = tag_ids(h);
    REQUIRE(after.size() == before.size());
    CHECK(*std::min_element(after.begin(), after.end()) > *std::max_element(before.begin(), before.end()));
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    for (const int64_t id : before) CHECK(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_NOT_FOUND);
    for (const int64_t id : after) CHECK(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
}

TEST_CASE("tag edit: a failed save leaves the IDs as they are", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> before = tag_ids(h);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_RATING, "256", nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(tag_ids(h) == before);
}

// The bytes of a range of the file.
Bytes part(const Bytes& b, size_t from, size_t size) { return Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(from + size)); }

TEST_CASE("tag edit: removing the APE tag changes nothing else", "[tag-edit]") {
    const Bytes original = all_tags_file();
    const Bytes id3v2 = wc::id3v2_tag(4096, "V2 title", "V2 artist");
    const Bytes audio = wc::audio_10000();
    const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_APE2), nullptr) == AG4_OK);
    int32_t changed = 0;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 1);
    CHECK(d.contents() == original);   // nothing happens before the save
    ag4_save_report r = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
    CHECK(r.strategy == AG4_SAVE_REBUILD);
    CHECK(d.contents() == wc::mb::cat({id3v2, audio, v1}));
    CHECK(tag_of_type(h, AG4_TAG_APE2) == 0);
}

TEST_CASE("tag edit: each tag type can be removed alone, also with no field edit", "[tag-edit]") {
    const Bytes id3v2 = wc::id3v2_tag(4096, "V2 title", "V2 artist");
    const Bytes audio = wc::audio_10000();
    const Bytes ape = wc::ape_tag("Title", "Ape title");
    const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
    const auto removing = [&](int32_t type) {
        Disk d(wc::mb::cat({id3v2, audio, ape, v1}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, type), nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        return d.contents();
    };
    CHECK(removing(AG4_TAG_ID3V2_3) == wc::mb::cat({audio, ape, v1}));
    CHECK(removing(AG4_TAG_ID3V1) == wc::mb::cat({id3v2, audio, ape}));
}

TEST_CASE("tag edit: a save with a removal under InPlaceOnly is refused and leaves the file", "[tag-edit]") {
    const Bytes original = all_tags_file();
    Disk d(original);
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    Handle h;
    REQUIRE(open(h, d.path, &o) == AG4_OK);
    REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V1), nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_UNSUPPORTED);
    CHECK(d.contents() == original);
    int32_t changed = 0;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 1);
    ag4_config_free(config);
}

TEST_CASE("tag edit: the ID3v1 tag behind a Lyrics3 tag goes with a warning (N5)", "[tag-edit]") {
    // LYRICSBEGIN, the field LYR with five digits of length and its value, six digits of size, LYRICS200 (Lyrics3 v2)
    const std::string lyr = "LYRICSBEGINLYR00005hello";
    const std::string size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
    const Bytes lyrics = wc::mb::text(lyr + size + "LYRICS200");
    Disk d(wc::mb::cat({wc::audio_10000(), lyrics, wc::id3v1_tag()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V1), nullptr) == AG4_OK);
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_OK_WITH_WARNINGS);
    ag4_error_free(e);
    CHECK(d.contents() == wc::mb::cat({wc::audio_10000(), lyrics}));
}

TEST_CASE("tag edit: a damaged tag can be removed", "[tag-edit]") {
    // an APE footer whose item walk fails: the item size runs past the items
    Bytes ape = wc::ape_tag("Title", "Ape title");
    ape[0] = std::byte{0xFF};
    ape[1] = std::byte{0xFF};
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, ape}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t id = tag_of_type(h, AG4_TAG_APE2);
    REQUIRE(id != 0);
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
    REQUIRE(info.damaged == 1);
    REQUIRE(ag4_remove_tag(h.file, id, nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == audio);
}

// N7 ended for MPEG audio in step 6b (plan 2026-11-14, the one allowed edit of a field test): general fields and changes per tag go into one set, and the
// later call wins.
TEST_CASE("tag edit: general fields and changes per tag mix in one set, the later call wins (N7 ended), and discard clears both", "[tag-edit]") {
    const Bytes original = all_tags_file();
    const auto title_after = [&](bool field_first) {
        Disk d(original);
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int64_t v2 = tag_of_type(h, AG4_TAG_ID3V2_3);
            if (field_first) {
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "A", nullptr) == AG4_OK);
                REQUIRE(ag4_set_tag_field(h.file, v2, AG4_FIELD_TITLE, "B", nullptr) == AG4_OK);
            } else {
                REQUIRE(ag4_set_tag_field(h.file, v2, AG4_FIELD_TITLE, "B", nullptr) == AG4_OK);
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "A", nullptr) == AG4_OK);
            }
            REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_APE2), nullptr) == AG4_OK);
            const ag4_status st = ag4_save_changes(h.file, nullptr, nullptr, nullptr);
            REQUIRE((st == AG4_OK || st == AG4_OK_WITH_WARNINGS));
        }
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(tag_of_type(back, AG4_TAG_APE2) == 0);
        return tag_field(back, tag_of_type(back, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE);
    };
    CHECK(title_after(true) == "B");
    CHECK(title_after(false) == "A");
    SECTION("ag4_discard_changes clears both kinds") {
        Disk d(original);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_APE2), nullptr) == AG4_OK);
        REQUIRE(ag4_remove_field(h.file, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        ag4_save_report report = fresh_report();
        REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
        CHECK(report.strategy == AG4_SAVE_NONE);
        CHECK(d.contents() == original);
    }
}

TEST_CASE("tag edit: the arguments and the handle are checked", "[tag-edit]") {
    CHECK(ag4_remove_tag(nullptr, 1, nullptr) == AG4_INVALID_ARGUMENT);
    Disk d(all_tags_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    CHECK(ag4_remove_tag(h.file, 999999, nullptr) == AG4_NOT_FOUND);
    int32_t n = 0;
    REQUIRE(ag4_list_items(h.file, tag_of_type(h, AG4_TAG_APE2), nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> items(static_cast<size_t>(n));
    REQUIRE(ag4_list_items(h.file, tag_of_type(h, AG4_TAG_APE2), items.data(), n, &n, nullptr) == AG4_OK);
    CHECK(ag4_remove_tag(h.file, items[0], nullptr) == AG4_NOT_FOUND);   // the ID of an item
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    REQUIRE(ag4_remove_tag(h.file, ape, nullptr) == AG4_OK);
    CHECK(ag4_remove_tag(h.file, ape, nullptr) == AG4_NOT_FOUND);        // rule 5: later changes of the ID
}

TEST_CASE("tag edit: a field set in the ID3v1 tag changes only that tag", "[tag-edit]") {
    const Bytes id3v2 = wc::id3v2_tag(4096, "V2 title", "V2 artist");
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({id3v2, audio, wc::id3v1_tag("V1 title", "V1 artist")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_ARTIST, "New artist", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == wc::mb::cat({id3v2, audio, wc::id3v1_tag("V1 title", "New artist")}));
}

TEST_CASE("tag edit: a value that does not fit an ID3v1 slot is refused at the call (N3)", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t v1 = tag_of_type(h, AG4_TAG_ID3V1);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_TITLE, std::string(31, 'x').c_str(), nullptr) == AG4_VALUE_TOO_LARGE);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_TITLE, std::string(30, 'x').c_str(), nullptr) == AG4_OK);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_TITLE, "\xE6\x97\xA5\xE6\x9C\xAC", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_DATE, "2024-05-17", nullptr) == AG4_VALUE_TOO_LARGE);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_YEAR, "2024", nullptr) == AG4_OK);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_TRACK, "5/12", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_TRACK, "256", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_GENRE, "No such genre", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_ALBUM_ARTIST, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_tag_field(h.file, v1, AG4_FIELD_ALBUM_ARTIST, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_NONE, "x", nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_TITLE, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("tag edit: a track that would cut the 30-byte comment of ID3v1 is refused at the save, the file stays", "[tag-edit]") {
    Bytes v1 = wc::id3v1_tag("T", "A", 0);      // no track: a 30-byte comment
    const std::string full(30, 'c');
    std::transform(full.begin(), full.end(), v1.begin() + 97, [](char c) { return static_cast<std::byte>(c); });
    const Bytes original = wc::mb::cat({wc::audio_10000(), v1});
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TRACK, "5", nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(d.contents() == original);
}

TEST_CASE("tag edit: an ID3v1 tag is created at the very end, and a second one is refused", "[tag-edit]") {
    const Bytes id3v2 = wc::id3v2_tag(4096, "V2 title", "V2 artist");
    const Bytes audio = wc::audio_10000();
    const Bytes ape = wc::ape_tag("Title", "Ape title");
    Disk d(wc::mb::cat({id3v2, audio, ape}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V1, &id, nullptr) == AG4_OK);
    CHECK(id != 0);
    int64_t second = 0;
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V1, &second, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const Bytes c = d.contents();
    REQUIRE(c.size() == id3v2.size() + audio.size() + ape.size() + 128);
    CHECK(part(c, 0, id3v2.size() + audio.size() + ape.size()) == wc::mb::cat({id3v2, audio, ape}));
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "New");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "V2 title");
}

TEST_CASE("tag edit: removing an ID3v1 tag and creating one in one save works; removing a new tag leaves nothing", "[tag-edit]") {
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, wc::id3v1_tag("Old", "Old")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V1), nullptr) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V1, &id, nullptr) == AG4_OK);
    int64_t other = 0;
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V1, &other, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "<NotFound>");   // blank, ID3v1 can stay blank (N2)
    CHECK(d.contents().size() == audio.size() + 128);
}

TEST_CASE("tag edit: what cannot be created is refused (N4)", "[tag-edit]") {
    Disk d(wc::audio_10000());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t id = 0;
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_2, &id, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(h.file, AG4_TAG_LYRICS3V2, &id, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &id, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(h.file, 9999, &id, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V1, nullptr, nullptr) == AG4_INVALID_ARGUMENT);

    // a second APE tag beside the one the file holds is refused because the file holds one
    Disk with_ape(all_tags_file());
    Handle g;
    REQUIRE(open(g, with_ape.path) == AG4_OK);
    ag4_error* e = nullptr;
    CHECK(ag4_add_tag(g.file, AG4_TAG_APE2, &id, &e) == AG4_UNSUPPORTED);
    REQUIRE(e != nullptr);
    int32_t needed = 0;
    REQUIRE(ag4_error_message(e, nullptr, 0, &needed) == AG4_OK);
    std::string message(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_error_message(e, message.data(), needed, &needed) == AG4_OK);
    CHECK(message.find("the file holds a tag of this type") != std::string::npos);
    ag4_error_free(e);
}

TEST_CASE("tag edit: fields of a Lyrics3 tag are not written", "[tag-edit]") {
    const std::string lyr = "LYRICSBEGINLYR00005hello";
    const std::string size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
    Disk d(wc::mb::cat({wc::audio_10000(), wc::mb::text(lyr + size + "LYRICS200"), wc::id3v1_tag()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t lyrics = tag_of_type(h, AG4_TAG_LYRICS3V2);
    REQUIRE(lyrics != 0);
    CHECK(ag4_set_tag_field(h.file, lyrics, AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
    Disk with_ape(all_tags_file());
    Handle g;
    REQUIRE(open(g, with_ape.path) == AG4_OK);
    CHECK(ag4_set_tag_field(g.file, tag_of_type(g, AG4_TAG_APE2), AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
}

TEST_CASE("tag edit: a change of a removed tag is NotFound, and the removal drops its changes (rule 5)", "[tag-edit]") {
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, wc::id3v1_tag()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t v1 = tag_of_type(h, AG4_TAG_ID3V1);
    REQUIRE(ag4_set_tag_field(h.file, v1, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
    REQUIRE(ag4_remove_tag(h.file, v1, nullptr) == AG4_OK);
    CHECK(ag4_set_tag_field(h.file, v1, AG4_FIELD_TITLE, "y", nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == audio);
}

TEST_CASE("tag edit: a full title on a tag with TAG+ clears the continuation and says so", "[tag-edit]") {
    Bytes plus(227, std::byte{0});
    const std::string head = "TAG+";
    for (size_t i = 0; i < head.size(); ++i) plus[i] = static_cast<std::byte>(head[i]);
    for (size_t i = 0; i < 10; ++i) plus[4 + i] = static_cast<std::byte>('z');   // a continuation of the title
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, plus, wc::id3v1_tag("Old", "Old")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, std::string(30, 'x').c_str(), nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const Bytes c = d.contents();
    REQUIRE(c.size() == audio.size() + 227 + 128);
    CHECK(part(c, audio.size() + 4, 60) == Bytes(60, std::byte{0}));
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == std::string(30, 'x'));
    int32_t needed = 0;
    REQUIRE(ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr) == AG4_OK);
    REQUIRE(needed > 0);
    std::string msg(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_save_messages(h.file, msg.data(), needed, &needed, nullptr) == AG4_OK);
    CHECK(msg.find("continuation") != std::string::npos);
}

TEST_CASE("tag edit: removing the last new tag puts the handle back to Analyzed", "[tag-edit]") {
    Disk d(wc::audio_10000());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V1, &id, nullptr) == AG4_OK);
    int32_t changed = 0, state = 0;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 1);
    REQUIRE(ag4_get_state(h.file, &state) == AG4_OK);
    CHECK(state == AG4_STATE_MODIFIED);
    REQUIRE(ag4_remove_tag(h.file, id, nullptr) == AG4_OK);
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    REQUIRE(ag4_get_state(h.file, &state) == AG4_OK);
    CHECK(state == AG4_STATE_ANALYZED);
}

TEST_CASE("tag edit: the IDs of items after a save are above the old ones", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const auto items_of = [&](int64_t tag) {
        int32_t n = 0;
        REQUIRE(ag4_list_items(h.file, tag, nullptr, 0, &n, nullptr) == AG4_OK);
        std::vector<int64_t> ids(static_cast<size_t>(n));
        REQUIRE(ag4_list_items(h.file, tag, ids.data(), n, &n, nullptr) == AG4_OK);
        return ids;
    };
    const std::vector<int64_t> old_items = items_of(tag_of_type(h, AG4_TAG_ID3V2_3));
    REQUIRE(!old_items.empty());
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const std::vector<int64_t> new_items = items_of(tag_of_type(h, AG4_TAG_ID3V2_3));
    REQUIRE(new_items.size() == old_items.size());
    CHECK(*std::min_element(new_items.begin(), new_items.end()) > *std::max_element(old_items.begin(), old_items.end()));
    ag4_item_info info{};
    info.struct_size = sizeof info;
    for (const int64_t id : old_items) CHECK(ag4_get_item_info(h.file, id, &info, nullptr) == AG4_NOT_FOUND);
    for (const int64_t id : new_items) CHECK(ag4_get_item_info(h.file, id, &info, nullptr) == AG4_OK);
}

TEST_CASE("tag edit: a second save goes on above the IDs of the first, and a provisional ID is never given again", "[tag-edit]") {
    Disk d(wc::mb::cat({wc::id3v2_tag(4096, "V2 title", "V2 artist"), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t provisional = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V1, &provisional, nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const std::vector<int64_t> first = tag_ids(h);
    CHECK(std::find(first.begin(), first.end(), provisional) == first.end());
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    CHECK(ag4_get_tag_info(h.file, provisional, &info, nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "Again", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const std::vector<int64_t> second = tag_ids(h);
    CHECK(*std::min_element(second.begin(), second.end()) > *std::max_element(first.begin(), first.end()));
    CHECK(*std::min_element(first.begin(), first.end()) > provisional);
}

TEST_CASE("tag edit: Artist set in the ID3v2 tag leaves the other tags and frames as they are", "[tag-edit]") {
    const Bytes audio = wc::audio_10000();
    const Bytes ape = wc::ape_tag("Artist", "Ape artist");
    const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
    Disk d(wc::mb::cat({wc::id3v2_tag(4096, "V2 title", "V2 artist"), audio, ape, v1}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_ARTIST, "New artist", nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
    CHECK(r.strategy == AG4_SAVE_IN_PLACE);
    const Bytes c = d.contents();
    REQUIRE(c.size() == 4096 + audio.size() + ape.size() + v1.size());
    CHECK(part(c, 4096, audio.size() + ape.size() + v1.size()) == wc::mb::cat({audio, ape, v1}));
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_ARTIST) == "New artist");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "V2 title");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_ARTIST) == "V1 artist");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_ARTIST) == "Ape artist");
}

TEST_CASE("tag edit: a date a v2.3 tag cannot hold is refused at the save, the file stays (N3)", "[tag-edit]") {
    const Bytes original = id3v2_id3v1_file();
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t v2 = tag_of_type(h, AG4_TAG_ID3V2_3);
    REQUIRE(ag4_set_tag_field(h.file, v2, AG4_FIELD_DATE, "2024-05", nullptr) == AG4_OK);   // TDAT holds a day and a month, never a month alone
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_VALUE_TOO_LARGE);
    CHECK(d.contents() == original);
    REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, v2, AG4_FIELD_YEAR, "2024", nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    // a whole date is what TYER, TDAT and TIME hold together
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_DATE, "2024-05-17T08:09", nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_DATE) == "2024-05-17T08:09");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_YEAR) == "2024");
}

TEST_CASE("tag edit: an ID3v2 tag is created with the version asked for, at offset 0", "[tag-edit]") {
    for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4}) {
        const Bytes rest = wc::mb::cat({wc::audio_10000(), wc::id3v1_tag()});
        Disk d(rest);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t id = 0;
        REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        CHECK(tag_field(h, tag_of_type(h, type), AG4_FIELD_TITLE) == "New");
        const Bytes c = d.contents();
        REQUIRE(c.size() > rest.size());
        CHECK(part(c, c.size() - rest.size(), rest.size()) == rest);
    }
}

TEST_CASE("tag edit: a second ID3v2 tag at the start is its own target (N11)", "[tag-edit]") {
    const Bytes first = wc::id3v2_tag(512, "First", "First");
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({first, wc::id3v2_tag(512, "Second", "Second"), audio}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> ids = tag_ids(h);
    REQUIRE(ids.size() == 2);
    REQUIRE(ag4_set_tag_field(h.file, ids[1], AG4_FIELD_TITLE, "Changed", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const Bytes c = d.contents();
    REQUIRE(c.size() >= first.size());
    CHECK(part(c, 0, first.size()) == first);
    const std::vector<int64_t> after = tag_ids(h);
    REQUIRE(after.size() == 2);
    CHECK(tag_field(h, after[1], AG4_FIELD_TITLE) == "Changed");
    REQUIRE(c.size() >= first.size() + audio.size());
    CHECK(part(c, c.size() - audio.size(), audio.size()) == audio);
}

TEST_CASE("tag edit: a tag left without a frame is not written, with an info (N2)", "[tag-edit]") {
    const Bytes audio = wc::audio_10000();
    const Bytes v1 = wc::id3v1_tag();
    Disk d(wc::mb::cat({wc::id3v2_tag(4096, "T", "A"), audio, v1}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t v2 = tag_of_type(h, AG4_TAG_ID3V2_3);
    REQUIRE(ag4_remove_tag_field(h.file, v2, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_tag_field(h.file, v2, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
    CHECK(r.strategy == AG4_SAVE_REBUILD);
    CHECK(r.info_count >= 1);
    CHECK(d.contents() == wc::mb::cat({audio, v1}));
}

TEST_CASE("tag edit: a new ID3v2 tag without a frame is not written (N2)", "[tag-edit]") {
    const Bytes original = wc::audio_10000();
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &id, nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
    CHECK(r.strategy == AG4_SAVE_NONE);
    CHECK(r.info_count >= 1);
    CHECK(d.contents() == original);
    CHECK(tag_ids(h).empty());
}

TEST_CASE("tag edit: a rating that is no byte is refused at the call; the rating and the ReplayGain change the named tag alone", "[tag-edit][rating]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t v2 = tag_of_type(h, AG4_TAG_ID3V2_3);
    CHECK(ag4_set_tag_field(h.file, v2, AG4_FIELD_RATING, "256", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_tag_field(h.file, v2, AG4_FIELD_RATING, "4.5", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_RATING, "1", nullptr) == AG4_UNSUPPORTED);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    REQUIRE(ag4_set_tag_field(h.file, v2, AG4_FIELD_RATING, "255", nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, v2, AG4_FIELD_REPLAYGAIN_TRACK, "-6.50 dB", nullptr) == AG4_OK);
    REQUIRE(ag4_remove_tag_field(h.file, v2, AG4_FIELD_REPLAYGAIN_ALBUM, nullptr) == AG4_OK);
    const Bytes original = d.contents();
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    char buf[64];
    int32_t needed = 0;
    REQUIRE(ag4_get_field(h.file, AG4_FIELD_RATING, buf, sizeof buf, &needed, nullptr) == AG4_OK);
    CHECK(std::string(buf) == "255");
    REQUIRE(ag4_get_field(h.file, AG4_FIELD_REPLAYGAIN_TRACK, buf, sizeof buf, &needed, nullptr) == AG4_OK);
    CHECK(std::string(buf) == "-6.50 dB");
    CHECK(wc::slice(d.contents(), 4096, original.size() - 4096) == wc::slice(original, 4096, original.size() - 4096));   // the audio and the ID3v1 tag
}

TEST_CASE("tag edit: a new ID3v2 tag under InPlaceOnly is refused at the save, the file stays", "[tag-edit]") {
    const Bytes original = wc::audio_10000();
    Disk d(original);
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    Handle h;
    REQUIRE(open(h, d.path, &o) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &id, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_UNSUPPORTED);
    CHECK(d.contents() == original);
    ag4_config_free(config);
}

// The tag rewritten for a new title, in front of audio, an APE and an ID3v1 tag: one warning that names what the format changed, nothing else changes (rule 7).
void check_rewrite_warns(const Bytes& tag, int32_t type, const std::string& named) {
    const Bytes rest = wc::mb::cat({wc::audio_10000(), wc::ape_tag("Title", "Ape title"), wc::id3v1_tag("V1 title", "V1 artist")});
    Disk d(wc::mb::cat({tag, rest}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, type), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, &r, &e) == AG4_OK_WITH_WARNINGS);
    ag4_error_free(e);
    CHECK(r.warning_count == 1);
    int32_t needed = 0;
    REQUIRE(ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr) == AG4_OK);
    REQUIRE(needed > 0);
    std::string msg(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_save_messages(h.file, msg.data(), needed, &needed, nullptr) == AG4_OK);
    CHECK(msg.find(named) != std::string::npos);
    const Bytes c = d.contents();
    REQUIRE(c.size() > rest.size());
    CHECK(part(c, c.size() - rest.size(), rest.size()) == rest);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_TITLE) == "Ape title");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "V1 title");
}

Bytes latin1_text_frame(const char* id, const std::string& value, int version) {
    Bytes data = wc::ib::b({0});
    wc::ib::put(data, wc::ib::text(value));
    return version == 2 ? wc::ib::frame22(id, data) : wc::ib::frame(id, data, 0, version);
}

TEST_CASE("tag edit: an ID3v2.2 tag rewritten becomes the configured version, with a warning (rule 7)", "[tag-edit]") {
    const Bytes tag = wc::ib::tag_bytes(2, 0, wc::mb::cat({latin1_text_frame("TT2", "Old", 2), latin1_text_frame("TP1", "Artist", 2)}), 512);
    check_rewrite_warns(tag, AG4_TAG_ID3V2_2, "ID3v2.2");
    Disk d(wc::mb::cat({tag, wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_2), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_OK_WITH_WARNINGS);
    ag4_error_free(e);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "New");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_ARTIST) == "Artist");
}

TEST_CASE("tag edit: a v2.3 tag with v2.2 IDs padded with a zero byte is rewritten with a warning (rule 7), the frames are renamed", "[tag-edit]") {
    Bytes padded = wc::ib::text("TP1");   // "TP1\0": a v2.2 ID in a v2.3 frame header (old iTunes)
    padded.push_back(std::byte{0});
    wc::ib::put(padded, wc::ib::b({0, 0, 0, 7, 0, 0, 0}));
    wc::ib::put(padded, wc::ib::text("Artist"));
    const Bytes tag = wc::ib::tag_bytes(3, 0, wc::mb::cat({latin1_text_frame("TIT2", "Old", 3), padded}), 512);
    check_rewrite_warns(tag, AG4_TAG_ID3V2_3, "three-letter");
    Disk d(wc::mb::cat({tag, wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_OK_WITH_WARNINGS);
    ag4_error_free(e);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_ARTIST) == "Artist");
}

TEST_CASE("tag edit: a tag-wide unsynchronisation undone gives a warning, the text stays (rule 7)", "[tag-edit]") {
    Bytes artist = wc::ib::b({0, 'A', 0xFF, 0xE0});
    artist = wc::ib::frame("TPE1", artist, 0, 3);
    Bytes stuffed;
    for (const std::byte b : artist) {
        stuffed.push_back(b);
        if (b == std::byte{0xFF}) stuffed.push_back(std::byte{0});
    }
    const Bytes tag = wc::ib::tag_bytes(3, 0x80, wc::mb::cat({latin1_text_frame("TIT2", "Old", 3), stuffed}), 512);
    check_rewrite_warns(tag, AG4_TAG_ID3V2_3, "unsynchronisation");
    Disk d(wc::mb::cat({tag, wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_OK_WITH_WARNINGS);
    ag4_error_free(e);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_ARTIST) == "A\xC3\xBF\xC3\xA0");
}

TEST_CASE("tag edit: an extended header dropped gives a warning (rule 7)", "[tag-edit]") {
    // v2.3: size 6 (not counting itself), flags 2 bytes, padding size 4 bytes; v2.4: size 6 including itself (synchsafe), one flag byte count (1), the flag byte
    check_rewrite_warns(wc::ib::tag_bytes(3, 0x40, wc::mb::cat({wc::ib::b({0, 0, 0, 6, 0, 0, 0, 0, 0, 0}), latin1_text_frame("TIT2", "Old", 3)}), 512), AG4_TAG_ID3V2_3, "extended header");
    check_rewrite_warns(wc::ib::tag_bytes(4, 0x40, wc::mb::cat({wc::ib::b({0, 0, 0, 6, 1, 0}), latin1_text_frame("TIT2", "Old", 4)}), 512), AG4_TAG_ID3V2_4, "extended header");
}

TEST_CASE("tag edit: a footer dropped gives a warning (rule 7)", "[tag-edit]") {
    const Bytes body = latin1_text_frame("TIT2", "Old", 4);
    const Bytes footer = wc::mb::cat({wc::ib::text("3DI"), wc::ib::b({4, 0, 0x10}), wc::ib::synchsafe(static_cast<uint32_t>(body.size()))});
    check_rewrite_warns(wc::ib::tag_bytes(4, 0x10, body, 0, footer), AG4_TAG_ID3V2_4, "footer");
}

TEST_CASE("tag edit: a tag without those forms rewritten gives no warning; a tag that goes for want of a frame neither", "[tag-edit]") {
    {
        Disk d(id3v2_id3v1_file());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        CHECK(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
        CHECK(r.warning_count == 0);
    }
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({wc::ib::tag_bytes(2, 0, latin1_text_frame("TT2", "Old", 2), 512), audio}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_2), AG4_FIELD_TITLE, nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    CHECK(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
    CHECK(r.warning_count == 0);
    CHECK(r.info_count >= 1);
    CHECK(d.contents() == audio);
}

TEST_CASE("tag edit: Year and Date in one set of changes: the later call decides, without a warning (rule 4)", "[tag-edit]") {
    struct Case { int version; int32_t type; int32_t first; const char* first_value; int32_t second; const char* second_value; const char* written; };
    const Case cases[] = {
        {3, AG4_TAG_ID3V2_3, AG4_FIELD_DATE, "2021", AG4_FIELD_YEAR, "2020", "2020"},
        {3, AG4_TAG_ID3V2_3, AG4_FIELD_YEAR, "2020", AG4_FIELD_DATE, "2021", "2021"},
        {4, AG4_TAG_ID3V2_4, AG4_FIELD_DATE, "2021", AG4_FIELD_YEAR, "2020", "2020"},
        {4, AG4_TAG_ID3V2_4, AG4_FIELD_YEAR, "2020", AG4_FIELD_DATE, "2021-05-17", "2021-05-17"},
    };
    for (const Case& k : cases) {
        CAPTURE(k.version, k.first, k.written);
        Disk d(wc::mb::cat({wc::id3v2_tag(4096, "T", "A", k.version), wc::audio_10000()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, k.type);
        REQUIRE(ag4_set_tag_field(h.file, tag, k.first, k.first_value, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag, k.second, k.second_value, nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        CHECK(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
        CHECK(r.warning_count == 0);
        CHECK(tag_field(h, tag_of_type(h, k.type), AG4_FIELD_DATE) == k.written);
    }
}

namespace {

std::vector<int64_t> item_ids(const Handle& h, int64_t tag) {
    int32_t n = 0;
    REQUIRE(ag4_list_items(h.file, tag, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    REQUIRE(ag4_list_items(h.file, tag, ids.data(), n, &n, nullptr) == AG4_OK);
    return ids;
}

std::string item_string(const Handle& h, int64_t item, int32_t which) {
    int32_t needed = 0;
    ag4_get_item_string(h.file, item, which, nullptr, 0, &needed, nullptr);
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_item_string(h.file, item, which, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

std::string item_text(const Handle& h, int64_t item, int32_t index) {
    int32_t needed = 0;
    ag4_get_item_text(h.file, item, index, nullptr, 0, &needed, nullptr);
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_item_text(h.file, item, index, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

// The items of the tag with this key: their IDs.
std::vector<int64_t> items_named(const Handle& h, int64_t tag, const std::string& key) {
    std::vector<int64_t> out;
    for (const int64_t id : item_ids(h, tag))
        if (item_string(h, id, AG4_ITEM_KEY) == key) out.push_back(id);
    return out;
}

// An ID3v2.3 tag with a CHAP that holds a TIT2 subframe (as sample_file of tests/test_tag_api.cpp builds it).
Bytes chapter_tag() {
    namespace ib = id3v2_builder;
    const Bytes data = wc::mb::cat({wc::mb::text("c1"), ib::b({0}), ib::be32(1000), ib::be32(2000), ib::be32(0xFFFFFFFF), ib::be32(0xFFFFFFFF), ib::frame("TIT2", ib::b({0, 'K'}), 0, 3)});
    return ib::tag_bytes(3, 0, ib::frame("CHAP", data, 0, 3), 1024);
}

}  // namespace

TEST_CASE("tag edit: a TXXX is set or created by its description (N1)", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t a = 0, b = 0, c = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TXXX", "One", nullptr, "first", &a, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "TXXX", "Two", nullptr, "second", &b, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "TXXX", "One", nullptr, "changed", &c, nullptr) == AG4_OK);
    CHECK(a != b);
    CHECK(a == c);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<int64_t> txxx = items_named(h, tag, "TXXX");
    REQUIRE(txxx.size() == 2);
    CHECK(item_string(h, txxx[0], AG4_ITEM_DESCRIPTION) == "One");
    CHECK(item_text(h, txxx[0], 0) == "changed");
    CHECK(item_string(h, txxx[1], AG4_ITEM_DESCRIPTION) == "Two");
    CHECK(item_text(h, txxx[1], 0) == "second");
}

TEST_CASE("tag edit: COMM is told apart by language and description", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "COMM", "", "deu", "Deutsch", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "COMM", "", "eng", "English", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "COMM", "Note", "eng", "A note", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    CHECK(items_named(h, tag, "COMM").size() == 3);
    CHECK(tag_field(h, tag, AG4_FIELD_TITLE) == "V2 title");
    CHECK(ag4_set_item_text(h.file, tag, "COMM", "", "de", "x", &item, nullptr) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("tag edit: a COMM set with a description is not the plain COMM of the Comment field", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "COMM", "Note", nullptr, "A note", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "COMM", "", "deu", "Deutsch", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_COMMENT, "plain", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<int64_t> comm = items_named(h, tag, "COMM");
    REQUIRE(comm.size() == 3);
    CHECK(item_text(h, comm[0], 0) == "A note");
    CHECK(item_string(h, comm[0], AG4_ITEM_DESCRIPTION) == "Note");
    CHECK(item_text(h, comm[1], 0) == "Deutsch");
    CHECK(item_string(h, comm[1], AG4_ITEM_LANGUAGE) == "deu");
    CHECK(item_text(h, comm[2], 0) == "plain");
}

TEST_CASE("tag edit: a Lyrics field keeps the language and the description of a USLT set before", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "USLT", "Verse", "deu", "old", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_LYRICS, "new", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<int64_t> uslt = items_named(h, tag, "USLT");
    REQUIRE(uslt.size() == 1);
    CHECK(item_text(h, uslt[0], 0) == "new");
    CHECK(item_string(h, uslt[0], AG4_ITEM_DESCRIPTION) == "Verse");
    CHECK(item_string(h, uslt[0], AG4_ITEM_LANGUAGE) == "deu");
}

TEST_CASE("tag edit: a set without a language keeps the language of the frame it changes", "[tag-edit]") {
    namespace ib = id3v2_builder;
    const Bytes comm = ib::frame("COMM", wc::mb::cat({ib::b({0}), wc::mb::text("eng"), ib::b({0}), wc::mb::text("Old")}), 0, 3);
    Disk d(wc::mb::cat({ib::tag_bytes(3, 0, comm, 1024), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "COMM", nullptr, nullptr, "New", &item, nullptr) == AG4_OK);
    CHECK(item == items_named(h, tag, "COMM").at(0));
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<int64_t> after = items_named(h, tag, "COMM");
    REQUIRE(after.size() == 1);
    CHECK(item_text(h, after[0], 0) == "New");
    CHECK(item_string(h, after[0], AG4_ITEM_LANGUAGE) == "eng");
}

TEST_CASE("tag edit: the language of a set: in the pending set as in the file (COMM, USLT)", "[tag-edit]") {
    const char* key = GENERATE("COMM", "USLT");
    CAPTURE(key);
    const Bytes audio = wc::audio_10000();
    const auto one_frame = [&](const Handle& h, const char* language, const char* value) {
        const std::vector<int64_t> frames = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key);
        REQUIRE(frames.size() == 1);
        CHECK(item_string(h, frames[0], AG4_ITEM_LANGUAGE) == language);
        CHECK(item_text(h, frames[0], 0) == value);
    };
    SECTION("no language finds the frame of a language: no second frame, and no warning that there are two") {
        Disk d(wc::mb::cat({wc::id3v2_tag(1024, "T", "A"), audio}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        int64_t a = 0, b = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", "deu", "a", &a, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", nullptr, "b", &b, nullptr) == AG4_OK);
        CHECK(a == b);
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        one_frame(h, "deu", "b");
    }
    SECTION("no language is XXX: XXX finds that frame") {
        Disk d(wc::mb::cat({wc::id3v2_tag(1024, "T", "A"), audio}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        int64_t a = 0, b = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", nullptr, "a", &a, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", "XXX", "b", &b, nullptr) == AG4_OK);
        CHECK(a == b);
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        one_frame(h, "XXX", "b");
    }
    SECTION("a set without a language that found a deu frame does not make that frame the XXX one") {
        Disk d(wc::mb::cat({wc::id3v2_tag(1024, "T", "A"), audio}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        int64_t a = 0, b = 0, c = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", "deu", "a", &a, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", nullptr, "b", &b, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", "XXX", "c", &c, nullptr) == AG4_OK);
        CHECK(a == b);
        CHECK(c != a);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        const std::vector<int64_t> frames = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key);
        REQUIRE(frames.size() == 2);
        CHECK(item_string(h, frames[0], AG4_ITEM_LANGUAGE) == "deu");
        CHECK(item_text(h, frames[0], 0) == "b");
        CHECK(item_string(h, frames[1], AG4_ITEM_LANGUAGE) == "XXX");
        CHECK(item_text(h, frames[1], 0) == "c");
    }
    SECTION("a set without a language that found a frame of the file does not make that frame the XXX one") {
        namespace ib = id3v2_builder;
        const Bytes frame = ib::frame(key, wc::mb::cat({ib::b({0}), wc::mb::text("eng"), ib::b({0}), wc::mb::text("Old")}), 0, 3);
        Disk d(wc::mb::cat({ib::tag_bytes(3, 0, frame, 1024), audio}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        int64_t a = 0, b = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", nullptr, "a", &a, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, key, "", "XXX", "b", &b, nullptr) == AG4_OK);
        CHECK(a == items_named(h, tag, key).at(0));
        CHECK(b != a);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        const std::vector<int64_t> frames = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key);
        REQUIRE(frames.size() == 2);
        CHECK(item_string(h, frames[0], AG4_ITEM_LANGUAGE) == "eng");
        CHECK(item_text(h, frames[0], 0) == "a");
        CHECK(item_string(h, frames[1], AG4_ITEM_LANGUAGE) == "XXX");
        CHECK(item_text(h, frames[1], 0) == "b");
    }
    SECTION("the general field and a frame of XXX are one frame, in either order") {
        const int32_t field = std::string(key) == "COMM" ? AG4_FIELD_COMMENT : AG4_FIELD_LYRICS;
        const bool field_first = GENERATE(false, true);
        CAPTURE(field_first);
        Disk d(wc::mb::cat({wc::id3v2_tag(1024, "T", "A"), audio}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        int64_t item = 0;
        if (field_first) {
            REQUIRE(ag4_set_tag_field(h.file, tag, field, "a", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, tag, key, "", "XXX", "b", &item, nullptr) == AG4_OK);
        } else {
            REQUIRE(ag4_set_item_text(h.file, tag, key, "", "XXX", "a", &item, nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(h.file, tag, field, "b", nullptr) == AG4_OK);
        }
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        one_frame(h, "XXX", "b");
    }
}

TEST_CASE("tag edit: a further value on a frame that cannot be decoded is refused: the old content would be lost (rule 2)", "[tag-edit]") {
    namespace ib = id3v2_builder;
    const Bytes encrypted = ib::frame("TPE1", wc::mb::cat({ib::b({0x2A}), wc::mb::text("secret")}), 0x0004, 4);
    const Bytes original = wc::mb::cat({ib::tag_bytes(4, 0, encrypted, 1024), wc::audio_10000()});
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_4);
    const int64_t item = items_named(h, tag, "TPE1").at(0);
    CHECK(ag4_append_item_text(h.file, item, "more", nullptr) == AG4_UNSUPPORTED);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    // the whole value can be replaced: that is what the caller asks for then
    REQUIRE(ag4_replace_item_text(h.file, item, "new", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const std::vector<int64_t> after = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_4), "TPE1");
    REQUIRE(after.size() == 1);
    CHECK(item_text(h, after[0], 0) == "new");
}

TEST_CASE("tag edit: one item goes by its ID, an item removed before is refused (rule 4)", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const int64_t tpe1 = items_named(h, tag, "TPE1").at(0);
    REQUIRE(ag4_remove_item(h.file, tpe1, nullptr) == AG4_OK);
    CHECK(ag4_remove_item(h.file, tpe1, nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_replace_item_text(h.file, tpe1, "x", nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    CHECK(items_named(h, tag, "TPE1").empty());
    CHECK(items_named(h, tag, "TIT2").size() == 1);
}

TEST_CASE("tag edit: an item this set created is changed and removed by its ID; a set behind the removal creates a new one", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t first = 0, second = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TIT3", nullptr, nullptr, "a", &first, nullptr) == AG4_OK);
    REQUIRE(ag4_replace_item_text(h.file, first, "b", nullptr) == AG4_OK);
    REQUIRE(ag4_remove_item(h.file, first, nullptr) == AG4_OK);
    CHECK(ag4_replace_item_text(h.file, first, "c", nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_set_item_text(h.file, tag, "TIT3", nullptr, nullptr, "d", &second, nullptr) == AG4_OK);
    CHECK(second != first);
    REQUIRE(ag4_replace_item_text(h.file, second, "e", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const std::vector<int64_t> tit3 = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "TIT3");
    REQUIRE(tit3.size() == 1);
    CHECK(item_text(h, tit3[0], 0) == "e");
}

TEST_CASE("tag edit: the items of a new tag: removing the tag returns the handle to Analyzed and their IDs name nothing", "[tag-edit]") {
    Disk d(wc::mb::cat({wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = 0, item = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &tag, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "TIT2", nullptr, nullptr, "x", &item, nullptr) == AG4_OK);
    int32_t state = 0;
    REQUIRE(ag4_get_state(h.file, &state) == AG4_OK);
    CHECK(state == AG4_STATE_MODIFIED);
    REQUIRE(ag4_remove_tag(h.file, tag, nullptr) == AG4_OK);
    REQUIRE(ag4_get_state(h.file, &state) == AG4_OK);
    CHECK(state == AG4_STATE_ANALYZED);
    CHECK(ag4_replace_item_text(h.file, item, "y", nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_remove_item(h.file, item, nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_get_state(h.file, &state) == AG4_OK);
    CHECK(state == AG4_STATE_ANALYZED);
}

TEST_CASE("tag edit: a refused item call leaves the handle without a change", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t item = 0;
    CHECK(ag4_set_item_text(h.file, tag, "SYLT", nullptr, nullptr, "x", &item, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_item_text(h.file, tag_of_type(h, AG4_TAG_ID3V1), "TITLE", nullptr, nullptr, std::string(31, 'x').c_str(), &item, nullptr) == AG4_VALUE_TOO_LARGE);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
}

TEST_CASE("tag edit: two frames of one identity: set changes the first with a warning, the ID reaches the second", "[tag-edit]") {
    namespace ib = id3v2_builder;
    const auto text_frame = [](const std::string& value) {
        Bytes data = ib::b({0});
        ib::put(data, ib::text(value));
        return ib::frame("TIT2", data, 0, 3);
    };
    Bytes body = text_frame("One");
    ib::put(body, text_frame("Two"));
    Disk d(wc::mb::cat({ib::tag_bytes(3, 0, body, 1024), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<int64_t> tit2 = items_named(h, tag, "TIT2");
    REQUIRE(tit2.size() == 2);
    REQUIRE(ag4_replace_item_text(h.file, tit2[1], "Second", nullptr) == AG4_OK);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TIT2", nullptr, nullptr, "First", &item, nullptr) == AG4_OK);
    CHECK(item == tit2[0]);
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_OK_WITH_WARNINGS);
    ag4_error_free(e);
    tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<int64_t> after = items_named(h, tag, "TIT2");
    REQUIRE(after.size() == 2);
    CHECK(item_text(h, after[0], 0) == "First");
    CHECK(item_text(h, after[1], 0) == "Second");
}

TEST_CASE("tag edit: a further value in v2.4, Unsupported in v2.3 and ID3v1", "[tag-edit]") {
    Disk d(wc::mb::cat({wc::id3v2_tag(1024, "T", "A", 4), wc::audio_10000(), wc::id3v1_tag()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_4);
    REQUIRE(ag4_append_item_text(h.file, items_named(h, tag, "TPE1").at(0), "B", nullptr) == AG4_OK);
    CHECK(ag4_append_item_text(h.file, items_named(h, tag_of_type(h, AG4_TAG_ID3V1), "TITLE").at(0), "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_4);
    const int64_t tpe1 = items_named(h, tag, "TPE1").at(0);
    CHECK(item_text(h, tpe1, 0) == "A");
    CHECK(item_text(h, tpe1, 1) == "B");

    Disk old(id3v2_id3v1_file());
    Handle v23;
    REQUIRE(open(v23, old.path) == AG4_OK);
    CHECK(ag4_append_item_text(v23.file, items_named(v23, tag_of_type(v23, AG4_TAG_ID3V2_3), "TPE1").at(0), "B", nullptr) == AG4_UNSUPPORTED);
}

TEST_CASE("tag edit: a value set as an item is the current value of a later field and of a further value", "[tag-edit]") {
    Disk d(wc::mb::cat({wc::id3v2_tag(1024, "T", "A", 4), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_4);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TRCK", nullptr, nullptr, "3/12", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TRACK, "5", nullptr) == AG4_OK);
    // a field written before: the further value goes behind it, not behind the old text of the item
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_ARTIST, "X", nullptr) == AG4_OK);
    REQUIRE(ag4_append_item_text(h.file, items_named(h, tag, "TPE1").at(0), "Y", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_4);
    CHECK(tag_field(h, tag, AG4_FIELD_TRACK) == "5");
    CHECK(tag_field(h, tag, AG4_FIELD_TRACK_TOTAL) == "12");
    const int64_t tpe1 = items_named(h, tag, "TPE1").at(0);
    CHECK(item_text(h, tpe1, 0) == "X");
    CHECK(item_text(h, tpe1, 1) == "Y");
}

TEST_CASE("tag edit: an item set behind a field of the same frame in a new tag changes that frame", "[tag-edit]") {
    Disk d(wc::audio_10000());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = 0, item = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &tag, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "Field", nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "TIT2", nullptr, nullptr, "Item", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_replace_item_text(h.file, item, "By ID", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const std::vector<int64_t> tit2 = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "TIT2");
    REQUIRE(tit2.size() == 1);
    CHECK(item_text(h, tit2[0], 0) == "By ID");
}

TEST_CASE("tag edit: bytes: PRIV may repeat, UFID goes by its owner, text frames and APIC are refused (N13)", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const auto body = [](const std::string& owner, const std::string& rest) {
        Bytes b = wc::mb::text(owner);
        b.push_back(std::byte{0});
        wc::mb::append(b, wc::mb::text(rest));
        return b;
    };
    const auto put = [&](const char* key, const char* description, const Bytes& v) {
        int64_t item = 0;
        return ag4_set_item_bytes(h.file, tag, key, description, reinterpret_cast<const uint8_t*>(v.data()), static_cast<int32_t>(v.size()), &item, nullptr);
    };
    CHECK(put("PRIV", "me", body("me", "a")) == AG4_OK);
    CHECK(put("PRIV", "me", body("me", "b")) == AG4_OK);
    CHECK(put("UFID", "http://x", body("http://x", "1")) == AG4_OK);
    CHECK(put("UFID", "http://x", body("http://x", "2")) == AG4_OK);
    CHECK(put("APIC", nullptr, body("x", "y")) == AG4_INVALID_ARGUMENT);   // no encoding: the description cannot be read
    CHECK(put("priv", nullptr, body("x", "y")) == AG4_INVALID_ARGUMENT);
    CHECK(put("PRIV", nullptr, Bytes{}) == AG4_INVALID_ARGUMENT);
    int64_t unused = 0;
    CHECK(ag4_set_item_bytes(h.file, tag, "PRIV", nullptr, nullptr, 1, &unused, nullptr) == AG4_INVALID_ARGUMENT);
    const uint8_t one = 1;
    CHECK(ag4_set_item_bytes(h.file, tag, "PRIV", nullptr, &one, -1, &unused, nullptr) == AG4_INVALID_ARGUMENT);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    CHECK(items_named(h, tag, "PRIV").size() == 2);
    CHECK(items_named(h, tag, "UFID").size() == 1);
    // the UFID in the file now: the same owner is that frame, another owner a new one
    int64_t item = 0;
    const Bytes again = body("http://x", "3");
    REQUIRE(ag4_set_item_bytes(h.file, tag, "UFID", "http://x", reinterpret_cast<const uint8_t*>(again.data()), static_cast<int32_t>(again.size()), &item, nullptr) == AG4_OK);
    CHECK(item == items_named(h, tag, "UFID").at(0));
    CHECK(put("UFID", "http://y", body("http://y", "1")) == AG4_OK);
    // a frame of no text form has no text to change
    CHECK(ag4_replace_item_text(h.file, items_named(h, tag, "PRIV").at(0), "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "UFID").size() == 2);
}

TEST_CASE("tag edit: the refusals of a key, a description, a language and a URL", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const auto set = [&](const char* key, const char* description, const char* language, const char* value) {
        int64_t item = 0;
        return ag4_set_item_text(h.file, tag, key, description, language, value, &item, nullptr);
    };
    CHECK(set(nullptr, nullptr, nullptr, "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("TIT", nullptr, nullptr, "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("tit2", nullptr, nullptr, "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("TIT2", "d", nullptr, "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("TIT2", nullptr, "deu", "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("WOAR", "d", nullptr, "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("TXXX", "d", "deu", "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("WXXX", "d", "deu", "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("TXXX", "\xFF", nullptr, "x") == AG4_INVALID_ARGUMENT);
    CHECK(set("TIT2", nullptr, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(set("TIT2", nullptr, nullptr, "\xFF") == AG4_INVALID_ARGUMENT);
    CHECK(set("WOAR", nullptr, nullptr, "") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(set("WOAR", nullptr, nullptr, "http://\xE2\x82\xAC") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(set("WXXX", "d", nullptr, "http://\xE2\x82\xAC") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(set("APIC", nullptr, nullptr, "x") == AG4_UNSUPPORTED);
    CHECK(set("WOAR", nullptr, nullptr, "http://a") == AG4_OK);
    CHECK(set("WXXX", "d", nullptr, "") == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const int64_t after = tag_of_type(h, AG4_TAG_ID3V2_3);
    const int64_t woar = items_named(h, after, "WOAR").at(0);
    CHECK(item_text(h, woar, 0) == "http://a");
    CHECK(ag4_replace_item_text(h.file, woar, "", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
}

TEST_CASE("tag edit: an ID3v2.2 frame has the identity of its ID3v2.3 name", "[tag-edit]") {
    namespace ib = id3v2_builder;
    Bytes data = ib::b({0});
    ib::put(data, ib::text("Old"));
    Disk d(wc::mb::cat({ib::tag_bytes(2, 0, ib::frame("TT2", data, 0, 2), 1024), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_2);
    const int64_t old_item = items_named(h, tag, "TT2").at(0);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TIT2", nullptr, nullptr, "New", &item, nullptr) == AG4_OK);
    CHECK(item == old_item);
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_OK_WITH_WARNINGS);   // the conversion to v2.3
    ag4_error_free(e);
    const std::vector<int64_t> tit2 = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "TIT2");
    REQUIRE(tit2.size() == 1);
    CHECK(item_text(h, tit2[0], 0) == "New");
}

TEST_CASE("tag edit: a frame of the other version is written with a warning, a frame of neither without one (N12)", "[tag-edit]") {
    const auto warnings_for = [](const char* key) {
        Disk d(id3v2_id3v1_file());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), key, nullptr, nullptr, "1", &item, nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        ag4_error* e = nullptr;
        const ag4_status st = ag4_save_changes(h.file, nullptr, &r, &e);
        ag4_error_free(e);
        CHECK((st == AG4_OK || st == AG4_OK_WITH_WARNINGS));
        return r.warning_count;
    };
    CHECK(warnings_for("TDRC") == 1);
    CHECK(warnings_for("TCMP") == 0);

    // the other way round; once per key, however often it is set
    Disk d(wc::mb::cat({wc::id3v2_tag(1024, "T", "A", 4), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_4);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TYER", nullptr, nullptr, "1999", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "TYER", nullptr, nullptr, "2000", &item, nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, &r, &e) == AG4_OK_WITH_WARNINGS);
    ag4_error_free(e);
    CHECK(r.warning_count == 1);
}

TEST_CASE("tag edit: the items of an ID3v1 tag are its fields", "[tag-edit]") {
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, wc::id3v1_tag("Old", "Old")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t v1 = tag_of_type(h, AG4_TAG_ID3V1);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, v1, "TITLE", nullptr, nullptr, "New", &item, nullptr) == AG4_OK);
    CHECK(item == items_named(h, v1, "TITLE").at(0));
    REQUIRE(ag4_replace_item_text(h.file, items_named(h, v1, "ARTIST").at(0), "Who", nullptr) == AG4_OK);
    CHECK(ag4_set_item_text(h.file, v1, "NOPE", nullptr, nullptr, "x", &item, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_item_text(h.file, v1, "TITLE", nullptr, nullptr, std::string(31, 'x').c_str(), &item, nullptr) == AG4_VALUE_TOO_LARGE);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == wc::mb::cat({audio, wc::id3v1_tag("New", "Who")}));
}

TEST_CASE("tag edit: an ID3v1 item is removed by its ID; bytes, a description and a language are refused", "[tag-edit]") {
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, wc::id3v1_tag("Old", "Gone")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t v1 = tag_of_type(h, AG4_TAG_ID3V1);
    const int64_t artist = items_named(h, v1, "ARTIST").at(0);
    int64_t item = 0;
    const uint8_t one = 1;
    CHECK(ag4_set_item_bytes(h.file, v1, "TITLE", nullptr, &one, 1, &item, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_item_text(h.file, v1, "TITLE", "d", nullptr, "x", &item, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_item_text(h.file, v1, "TITLE", nullptr, "deu", "x", &item, nullptr) == AG4_INVALID_ARGUMENT);
    REQUIRE(ag4_remove_item(h.file, artist, nullptr) == AG4_OK);
    CHECK(ag4_remove_item(h.file, artist, nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_replace_item_text(h.file, artist, "x", nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == wc::mb::cat({audio, wc::id3v1_tag("Old", "")}));
}

TEST_CASE("tag edit: an ID3v1 item in a blank slot and in a new tag gets an ID the later calls accept", "[tag-edit]") {
    const Bytes audio = wc::audio_10000();
    {   // a slot of the tag that holds no item
        Disk d(wc::mb::cat({audio, wc::id3v1_tag("", "Who")}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t v1 = tag_of_type(h, AG4_TAG_ID3V1);
        REQUIRE(items_named(h, v1, "TITLE").empty());
        int64_t first = 0, again = 0;
        REQUIRE(ag4_set_item_text(h.file, v1, "TITLE", nullptr, nullptr, "a", &first, nullptr) == AG4_OK);
        CHECK(first != 0);
        REQUIRE(ag4_set_item_text(h.file, v1, "TITLE", nullptr, nullptr, "b", &again, nullptr) == AG4_OK);
        CHECK(again == first);
        REQUIRE(ag4_replace_item_text(h.file, first, "New", nullptr) == AG4_OK);
        CHECK(ag4_append_item_text(h.file, first, "x", nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        CHECK(d.contents() == wc::mb::cat({audio, wc::id3v1_tag("New", "Who")}));
    }
    {   // a new tag; a removal, and a set behind it gets another ID
        Disk d(audio);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t v1 = 0, title = 0, artist = 0, title2 = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V1, &v1, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, v1, "TITLE", nullptr, nullptr, "a", &title, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, v1, "ARTIST", nullptr, nullptr, "b", &artist, nullptr) == AG4_OK);
        CHECK(title != artist);
        REQUIRE(ag4_remove_item(h.file, title, nullptr) == AG4_OK);
        CHECK(ag4_replace_item_text(h.file, title, "c", nullptr) == AG4_NOT_FOUND);
        REQUIRE(ag4_set_item_text(h.file, v1, "TITLE", nullptr, nullptr, "d", &title2, nullptr) == AG4_OK);
        CHECK(title2 != title);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V1);
        CHECK(tag_field(h, tag, AG4_FIELD_TITLE) == "d");
        CHECK(tag_field(h, tag, AG4_FIELD_ARTIST) == "b");
    }
}

TEST_CASE("tag edit: the items of a tag type without a writer are refused", "[tag-edit]") {
    const std::string lyr = "LYRICSBEGINLYR00005hello";
    const std::string size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
    Disk d(wc::mb::cat({wc::audio_10000(), wc::mb::text(lyr + size + "LYRICS200"), wc::id3v1_tag()}));   // Lyrics3 is not written
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t lyrics = tag_of_type(h, AG4_TAG_LYRICS3V2);
    REQUIRE(lyrics != 0);
    int64_t item = 0;
    CHECK(ag4_set_item_text(h.file, lyrics, "LYR", nullptr, nullptr, "x", &item, nullptr) == AG4_UNSUPPORTED);
    const int64_t lyr_item = item_ids(h, lyrics).at(0);
    CHECK(ag4_replace_item_text(h.file, lyr_item, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_item(h.file, lyr_item, nullptr) == AG4_UNSUPPORTED);
}

TEST_CASE("tag edit: a subframe of a chapter cannot be changed yet", "[tag-edit]") {
    Disk d(wc::mb::cat({chapter_tag(), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t chap = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "CHAP").at(0);
    int32_t n = 0;
    REQUIRE(ag4_list_child_items(h.file, chap, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> children(static_cast<size_t>(n));
    REQUIRE(ag4_list_child_items(h.file, chap, children.data(), n, &n, nullptr) == AG4_OK);
    CHECK(ag4_remove_item(h.file, children.at(0), nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_item(h.file, chap, nullptr) == AG4_OK);
}

// What the design calls "found by reading the code": pinned until N6 decides whether ag4_set_field follows N2.
TEST_CASE("save api: ag4_remove_field of the last frame writes a tag without a frame today", "[save-api]") {
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({wc::id3v2_tag(4096, "T", "A"), audio}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_field(h.file, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const Bytes c = d.contents();
    REQUIRE(c.size() == 4096 + audio.size());
    CHECK(part(c, 0, 3) == wc::mb::text("ID3"));
    CHECK(tag_ids(h).size() == 1);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Task 6: the invariant as a property test.  Whatever is done to one tag, every other tag keeps its bytes and the audio keeps its bytes.  The
// expected values come from the builders (the bytes before, audio_10000), not from what the library reports after the save.
// ---------------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct OldTag {
    int64_t id = 0;
    int32_t type = 0;
    Bytes bytes;
};

ag4_tag_info info_of(const Handle& h, int64_t id) {
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
    return info;
}

std::vector<OldTag> old_tags(const Handle& h, const Bytes& contents) {
    std::vector<OldTag> out;
    for (const int64_t id : tag_ids(h)) {
        const ag4_tag_info info = info_of(h, id);
        REQUIRE(info.offset >= 0);
        REQUIRE(static_cast<size_t>(info.offset + info.length) <= contents.size());
        out.push_back(OldTag{id, info.type, part(contents, static_cast<size_t>(info.offset), static_cast<size_t>(info.length))});
    }
    return out;
}

// ID3v2.3 and 2.4 count as one type.
int32_t kind_of(int32_t type) { return type == AG4_TAG_ID3V2_3 || type == AG4_TAG_ID3V2_4 ? AG4_TAG_ID3V2_3 : type; }

int64_t tag_of_kind(const Handle& h, int32_t kind) {
    for (const int64_t id : tag_ids(h))
        if (kind_of(info_of(h, id).type) == kind) return id;
    return 0;
}

Bytes bytes_of_tag_of_kind(const Handle& h, const Bytes& contents, int32_t kind) {
    const int64_t id = tag_of_kind(h, kind);
    if (id == 0) return Bytes{};
    const ag4_tag_info info = info_of(h, id);
    return part(contents, static_cast<size_t>(info.offset), static_cast<size_t>(info.length));
}

Bytes audio_bytes(const Handle& h, const Bytes& contents) {
    int32_t n = 0;
    REQUIRE(ag4_get_audio_ranges(h.file, nullptr, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> pairs(static_cast<size_t>(n) * 2);
    REQUIRE(ag4_get_audio_ranges(h.file, nullptr, pairs.data(), n, &n, nullptr) == AG4_OK);
    Bytes out;
    for (int32_t i = 0; i < n; ++i) {
        const Bytes p = part(contents, static_cast<size_t>(pairs[static_cast<size_t>(i) * 2]), static_cast<size_t>(pairs[static_cast<size_t>(i) * 2 + 1]));
        out.insert(out.end(), p.begin(), p.end());
    }
    return out;
}

}  // namespace

TEST_CASE("tag edit property: every tag not named keeps its bytes, the audio keeps its bytes (500 runs, fixed seed)", "[tag-edit][property]") {
    constexpr unsigned kSeed = 20261104;
    std::mt19937 rng(kSeed);
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    // step 5: the pictures come from a stream of their own, so the files and calls of the fields are those of the runs before
    std::mt19937 prng(kSeed + 5);
    pictest::PicCounts pic_counts;
    int pic_serial = 0, pic_runs = 0;
    // step 6b: general fields mixed into the calls of an ID3v2 tag, from a stream of their own (the files and the calls per tag stay those of the runs before).
    // Composer has no ID3v1 slot, so the field calls change no tag but the named one (the sync of SecondaryTags leaves the ID3v1 tag alone).
    std::mt19937 frng(kSeed + 6);
    int field_calls = 0, recreated_runs = 0, not_recreated_runs = 0;
    for (int run = 0; run < 500; ++run) {
        // the file: a random subset of the tags around the audio, in file order
        const int version = pick(2) == 0 ? 3 : 4;
        bool has[4] = {pick(2) == 0, pick(2) == 0, pick(2) == 0, pick(2) == 0};   // ID3v2, APE, Lyrics3, ID3v1
        if (!has[0] && !has[1] && !has[2] && !has[3]) has[pick(4)] = true;
        // the pictures of the file: up to two APIC frames behind TIT2 and TPE1, up to two cover items behind the Title of the APE tag (of distinct types)
        using Built = std::vector<std::tuple<int32_t, std::string, std::string>>;
        Built v2_built, ape_built;
        std::vector<Bytes> v2_frames, ape_items = {pictest::ape_item("Title", pictest::text_bytes("Ape title"))};
        for (unsigned i = 0, n = static_cast<unsigned>(prng() % 3); i < n; ++i) {
            const pictest::ImageCase c = pictest::random_image(prng);
            const int32_t type = static_cast<int32_t>(prng() % 21);
            v2_frames.push_back(pictest::apic_frame(version, pictest::mime_of(c.format), type, "f" + std::to_string(i), pictest::image(c.name)));
            v2_built.emplace_back(type, "f" + std::to_string(i), c.name);
        }
        for (unsigned i = 0, n = static_cast<unsigned>(prng() % 3); i < n; ++i) {
            const pictest::ImageCase c = pictest::random_image(prng);
            const int32_t type = static_cast<int32_t>(i == 0 ? prng() % 10 : 10 + prng() % 11);
            const std::string name = "f" + std::to_string(i) + "." + pictest::extension_of(c.format);
            ape_items.push_back(pictest::ape_cover_item(type, name, pictest::image(c.name)));
            ape_built.emplace_back(type, name, c.name);
        }
        const Bytes v2 = pictest::id3v2_tag_with(1024 + pick(3) * 512, "Old title", "Old artist", version, v2_frames);
        const Bytes lyrics = wc::mb::cat({wc::mb::text("LYRICSBEGIN"), wc::mb::text("some lyrics"), wc::mb::text("LYRICSEND")});
        // the parts of the file in order, built here: the tags and, between them, the audio
        std::vector<Bytes> tag_parts;       // the tags in file order
        std::vector<Bytes> parts;           // all parts in file order
        std::vector<size_t> part_of_tag;    // the index in `parts` of each tag
        const auto add_part = [&](const Bytes& b, bool is_tag) {
            if (is_tag) {
                tag_parts.push_back(b);
                part_of_tag.push_back(parts.size());
            }
            parts.push_back(b);
        };
        if (has[0]) add_part(v2, true);
        add_part(wc::audio_10000(), false);
        if (has[1]) add_part(pictest::ape_tag_of(ape_items), true);
        if (has[2]) add_part(lyrics, true);
        if (has[3]) add_part(wc::id3v1_tag("V1 title", "V1 artist"), true);
        Bytes file;
        for (const Bytes& p : parts) file.insert(file.end(), p.begin(), p.end());

        Disk d(file);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<OldTag> before = old_tags(h, d.contents());
        REQUIRE(before.size() == tag_parts.size());   // the library finds exactly the tags that were built
        for (size_t i = 0; i < before.size(); ++i) REQUIRE(before[i].bytes == tag_parts[i]);
        std::ostringstream log;
        log << "seed " << kSeed << " run " << run << " version " << version << " has v2/ape/lyrics3/v1 " << has[0] << has[1] << has[2] << has[3] << ":";

        // a file without an APE tag gets one in a quarter of the runs: the new tag is the one named, and no old tag is
        const bool adding = !has[1] && pick(4) == 0;
        const size_t named_index = pick(static_cast<unsigned>(before.size()));
        OldTag named = before[named_index];
        if (adding) {
            named = OldTag{};
            named.type = AG4_TAG_APE2;
            INFO(log.str());
            REQUIRE(ag4_add_tag(h.file, AG4_TAG_APE2, &named.id, nullptr) == AG4_OK);
            log << " add_tag ape2;";
        }
        const bool is_v2 = kind_of(named.type) == AG4_TAG_ID3V2_3;
        const bool is_v1 = named.type == AG4_TAG_ID3V1;
        const bool is_ape = named.type == AG4_TAG_APE2;
        log << " tag type " << named.type << ";";
        // the pictures of the file's tags as they must read back after the save; the named tag's change with the picture calls
        pictest::TagPictures v2_pics, ape_pics;
        v2_pics.kind = pictest::Kind::Id3v2;
        ape_pics.kind = pictest::Kind::Ape;
        if (has[0]) v2_pics = pictest::wants_of(h.file, tag_of_kind(h, AG4_TAG_ID3V2_3), pictest::Kind::Id3v2, v2_built, version);
        if (has[1]) ape_pics = pictest::wants_of(h.file, tag_of_type(h, AG4_TAG_APE2), pictest::Kind::Ape, ape_built);
        pictest::TagPictures* named_pics = is_v2 ? &v2_pics : is_ape ? &ape_pics : nullptr;
        const bool picture_run = prng() % 2 == 0;   // half the runs get picture calls
        if (picture_run) ++pic_runs;
        std::string pic_trace;
        // the expectation for an APE tag: Title, Artist and Track as set, and the item AG4Test (its values, or absent)
        std::optional<std::string> ape_title, ape_artist, ape_track;
        if (is_ape && !adding) ape_title = std::string("Ape title");
        std::vector<std::string> ape_values;   // the values of the item AG4Test while ape_live
        bool ape_live = false;
        int64_t ape_item = 0;
        if (adding) {
            INFO(log.str());
            REQUIRE(ag4_set_tag_field(h.file, named.id, AG4_FIELD_TITLE, "New ape", nullptr) == AG4_OK);   // a tag is never left without an item
            ape_title = std::string("New ape");
        }

        // the expectation: the identities (key, newline, description) of an ID3v2 tag with their value or absence; the Title of an ID3v1 tag
        std::map<std::string, std::optional<std::string>> items;
        if (is_v2) items = {{std::string("TIT2\n"), std::string("Old title")}, {std::string("TPE1\n"), std::string("Old artist")}};
        std::string v1_title = "V1 title";
        bool tag_removed = false;
        std::vector<int64_t> removed_ids;
        // the union of the field calls (unset, removed, or a value): what a new tag holds when the set removes the ID3v2 tag (P5: the resolver sees the tags
        // as the whole set leaves them, so a field call before the removal counts too)
        std::optional<std::optional<std::string>> union_composer;
        // a general field into the ID3v2 tag (the primary): set or removed; later wins against the calls per tag
        const auto field_call = [&] {
            if (!is_v2 || tag_removed || frng() % 3 != 0) return;
            ++field_calls;
            if (frng() % 3 == 0) {
                log << " remove_field composer;";
                INFO(log.str());
                REQUIRE(ag4_remove_field(h.file, AG4_FIELD_COMPOSER, nullptr) == AG4_OK);
                items["TCOM\n"] = std::nullopt;
                union_composer = std::optional<std::string>();
            } else {
                const std::string value = "c" + std::to_string(frng() % 100000);
                log << " set_field composer " << value << ";";
                INFO(log.str());
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_COMPOSER, value.c_str(), nullptr) == AG4_OK);
                items["TCOM\n"] = value;
                union_composer = std::optional<std::string>(value);
            }
        };

        const unsigned ops = 1 + pick(4);
        for (unsigned i = 0; i < ops && !tag_removed; ++i) {
            field_call();
            if (picture_run && named_pics && prng() % 2 == 0) {
                INFO(log.str() << pic_trace);
                pictest::picture_op(h.file, named.id, *named_pics, prng, pic_serial, pic_counts, pic_trace);
            } else if (picture_run && !named_pics && prng() % 4 == 0) {   // P5: ID3v1 and Lyrics3 take no picture
                const Bytes png = pictest::image("rgb.png");
                CHECK(ag4_add_picture(h.file, named.id, 3, "x", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), nullptr, nullptr) == AG4_UNSUPPORTED);
                ++pic_counts.refused_tags;
            }
            const unsigned kind = pick(is_ape ? 7 : 4);
            if (is_ape) {
                const std::string value = "v" + std::to_string(pick(100000));
                if (kind == 0 && !adding) {
                    log << " remove_tag;";
                    INFO(log.str());
                    REQUIRE(ag4_remove_tag(h.file, named.id, nullptr) == AG4_OK);
                    tag_removed = true;
                } else if (kind == 0 || kind == 1) {
                    log << " set_title " << value << ";";
                    INFO(log.str());
                    REQUIRE(ag4_set_tag_field(h.file, named.id, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                    ape_title = value;
                } else if (kind == 5) {
                    log << " set_artist " << value << ";";
                    INFO(log.str());
                    REQUIRE(ag4_set_tag_field(h.file, named.id, AG4_FIELD_ARTIST, value.c_str(), nullptr) == AG4_OK);
                    ape_artist = value;
                } else if (kind == 6) {
                    const std::string track = std::to_string(1 + pick(99));
                    log << " set_track " << track << ";";
                    INFO(log.str());
                    REQUIRE(ag4_set_tag_field(h.file, named.id, AG4_FIELD_TRACK, track.c_str(), nullptr) == AG4_OK);
                    ape_track = track;
                } else if (kind == 2) {
                    log << " set_item AG4Test " << value << ";";
                    INFO(log.str());
                    REQUIRE(ag4_set_item_text(h.file, named.id, "AG4Test", nullptr, nullptr, value.c_str(), &ape_item, nullptr) == AG4_OK);
                    ape_values = {value};
                    ape_live = true;
                } else if (kind == 3) {
                    if (ape_live) {
                        log << " append_item " << value << ";";
                        INFO(log.str());
                        REQUIRE(ag4_append_item_text(h.file, ape_item, value.c_str(), nullptr) == AG4_OK);
                        ape_values.push_back(value);
                    } else {
                        log << " append_item (none live);";
                    }
                } else {
                    if (ape_live) {
                        log << " remove_item AG4Test;";
                        INFO(log.str());
                        REQUIRE(ag4_remove_item(h.file, ape_item, nullptr) == AG4_OK);
                        ape_live = false;
                    } else {
                        log << " remove_item (none live);";
                    }
                }
            } else if (kind == 0 || (!is_v2 && !is_v1)) {
                log << " remove_tag;";
                INFO(log.str());
                REQUIRE(ag4_remove_tag(h.file, named.id, nullptr) == AG4_OK);
                tag_removed = true;
            } else if (kind == 1 || (kind == 3 && is_v1)) {
                const std::string value = "v" + std::to_string(pick(100000));
                log << " set_title " << value << ";";
                INFO(log.str());
                REQUIRE(ag4_set_tag_field(h.file, named.id, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                if (is_v2) items["TIT2\n"] = value;
                else v1_title = value;
            } else if (kind == 2 && is_v2) {
                const std::string desc = "d" + std::to_string(pick(3)), value = "x" + std::to_string(pick(1000));
                log << " set_txxx " << desc << "=" << value << ";";
                int64_t item = 0;
                INFO(log.str());
                REQUIRE(ag4_set_item_text(h.file, named.id, "TXXX", desc.c_str(), nullptr, value.c_str(), &item, nullptr) == AG4_OK);
                items["TXXX\n" + desc] = value;
            } else if (is_v2) {
                // remove the first item whose identity is still present
                bool done = false;
                for (const int64_t item : item_ids(h, named.id)) {
                    const std::string identity = item_string(h, item, AG4_ITEM_KEY) + "\n" + item_string(h, item, AG4_ITEM_DESCRIPTION);
                    if (std::find(removed_ids.begin(), removed_ids.end(), item) != removed_ids.end()) continue;   // removed before: NotFound by contract
                    const auto it = items.find(identity);
                    if (it == items.end() || !it->second) continue;
                    log << " remove_item " << identity << ";";
                    INFO(log.str());
                    REQUIRE(ag4_remove_item(h.file, item, nullptr) == AG4_OK);
                    it->second.reset();
                    removed_ids.push_back(item);
                    done = true;
                    break;
                }
                if (!done) log << " remove_item (none left);";
            }
        }
        field_call();
        if (is_v2 && tag_removed && frng() % 3 == 0) {   // a field call after the removal
            const std::string value = "r" + std::to_string(frng() % 100000);
            log << " set_field composer " << value << " (after the removal);";
            INFO(log.str());
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_COMPOSER, value.c_str(), nullptr) == AG4_OK);
            union_composer = std::optional<std::string>(value);
        }
        // the ID3v2 tag removed and a field call in the set: a new tag of the field path holds the union alone; a union of removals leaves it without a
        // frame, and it is not written (owner, after 6b; the field path wrote a tag of padding alone, decision 3 of 2026-11-14)
        const bool recreated = is_v2 && tag_removed && union_composer.has_value() && union_composer->has_value();
        if (recreated) {
            items = {{std::string("TCOM\n"), *union_composer}};
            ++recreated_runs;
        } else if (is_v2 && tag_removed && union_composer.has_value()) {
            ++not_recreated_runs;
        }
        log << pic_trace;
        INFO(log.str());
        if (tag_removed && named_pics) named_pics->live.clear();
        // the pictures after the changes (P15); a save whose options lower the limit below them is refused and writes nothing
        const size_t predicted = v2_pics.live.size() + ape_pics.live.size();
        if (predicted >= 2 && prng() % 4 == 0 && pictest::has_changes(h.file)) {
            CHECK(pictest::save_with_picture_limit(h.file, static_cast<int64_t>(predicted) - 1) == AG4_LIMIT_EXCEEDED);
            CHECK(d.contents() == file);
            ++pic_counts.refused_saves;
        }

        ag4_save_report r = fresh_report();
        const ag4_status saved = ag4_save_changes(h.file, nullptr, &r, nullptr);   // a warning is a success (removing ID3v1 in front of Lyrics3)
        REQUIRE((saved == AG4_OK || saved == AG4_OK_WITH_WARNINGS));
        const Bytes after = d.contents();

        // every tag not named: its bytes at its new place are the old ones
        for (const OldTag& old : before)
            if (old.id != named.id) CHECK(bytes_of_tag_of_kind(h, after, kind_of(old.type)) == old.bytes);
        // the audio
        CHECK(audio_bytes(h, after) == wc::audio_10000());
        // every other byte: the file with the named tag cut out is the built file with the named part cut out (no stray bytes, no zeros left behind)
        {
            Bytes expected_rest;
            for (size_t i = 0; i < parts.size(); ++i)
                if (adding || i != part_of_tag[named_index]) expected_rest.insert(expected_rest.end(), parts[i].begin(), parts[i].end());
            Bytes rest = after;
            const int64_t at = tag_of_kind(h, kind_of(named.type));
            if (at != 0) {
                const ag4_tag_info info = info_of(h, at);
                REQUIRE(info.offset >= 0);
                REQUIRE(info.length >= 0);
                REQUIRE(static_cast<uint64_t>(info.offset) + static_cast<uint64_t>(info.length) <= rest.size());
                rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(info.offset), rest.begin() + static_cast<std::ptrdiff_t>(info.offset + info.length));
            }
            CHECK(rest == expected_rest);
        }
        // the tag named: gone, or as asked
        const int64_t now = tag_of_kind(h, kind_of(named.type));
        if (tag_removed && !recreated) {
            CHECK(now == 0);
        } else if (is_v2) {
            bool any = !v2_pics.live.empty() || recreated;   // a picture keeps the tag; so does a new tag of the field path
            for (const auto& entry : items) any = any || entry.second.has_value();
            if (!any) {
                CHECK(now == 0);   // a tag left without a frame is not written
            } else {
                REQUIRE(now != 0);
                for (const auto& [identity, value] : items) {
                    const size_t nl = identity.find('\n');
                    const std::string key = identity.substr(0, nl), desc = identity.substr(nl + 1);
                    std::vector<std::string> found;
                    for (const int64_t item : items_named(h, now, key))
                        if (item_string(h, item, AG4_ITEM_DESCRIPTION) == desc) found.push_back(item_text(h, item, 0));
                    if (value) CHECK(found == std::vector<std::string>{*value});
                    else CHECK(found.empty());
                }
                const auto& title = items["TIT2\n"];
                CHECK(tag_field(h, now, AG4_FIELD_TITLE) == (title ? *title : std::string("<NotFound>")));
            }
        } else if (is_v1) {
            REQUIRE(now != 0);
            CHECK(tag_field(h, now, AG4_FIELD_TITLE) == v1_title);
        } else if (is_ape) {
            REQUIRE(now != 0);
            const auto expected_field = [](const std::optional<std::string>& v) { return v ? *v : std::string("<NotFound>"); };
            CHECK(tag_field(h, now, AG4_FIELD_TITLE) == expected_field(ape_title));
            CHECK(tag_field(h, now, AG4_FIELD_ARTIST) == expected_field(ape_artist));
            CHECK(tag_field(h, now, AG4_FIELD_TRACK) == expected_field(ape_track));
            const std::vector<int64_t> found = items_named(h, now, "AG4Test");
            if (!ape_live) {
                CHECK(found.empty());
            } else {
                REQUIRE(found.size() == 1);
                std::vector<std::string> values;
                for (int32_t index = 0;; ++index) {
                    int32_t needed = 0;
                    const ag4_status st = ag4_get_item_text(h.file, found[0], index, nullptr, 0, &needed, nullptr);
                    if (st != AG4_OK && st != AG4_BUFFER_TOO_SMALL) break;
                    values.push_back(item_text(h, found[0], index));
                }
                CHECK(values == ape_values);
            }
        }
        // the pictures: those of the tags not named as they were, those of the named tag as the calls made them, and their count as predicted
        {
            Handle back;
            REQUIRE(open(back, d.path) == AG4_OK);
            const int64_t b_v2 = tag_of_kind(back, AG4_TAG_ID3V2_3), b_ape = tag_of_type(back, AG4_TAG_APE2);
            if (b_v2 != 0) pictest::check_tag_pictures(back.file, b_v2, v2_pics);
            else CHECK(v2_pics.live.empty());
            if (b_ape != 0) pictest::check_tag_pictures(back.file, b_ape, ape_pics);
            else CHECK(ape_pics.live.empty());
            CHECK(pictest::read_pictures(back.file).size() == predicted);
        }
    }
    INFO("picture runs " << pic_runs << " adds " << pic_counts.adds << " removals by picture " << pic_counts.removals_by_picture << " by item " << pic_counts.removals_by_item
                         << " replaces " << pic_counts.replaces << " duplicates refused " << pic_counts.duplicates_refused << " tags refused " << pic_counts.refused_tags
                         << " saves refused " << pic_counts.refused_saves);
    CHECK(pic_counts.adds > 100);
    CHECK(pic_counts.removals_by_picture > 20);
    CHECK(pic_counts.removals_by_item > 20);
    CHECK(pic_counts.replaces > 10);
    CHECK(pic_counts.duplicates_refused > 5);
    CHECK(pic_counts.refused_tags > 5);
    CHECK(pic_counts.refused_saves > 5);
    INFO("field calls " << field_calls << " recreated " << recreated_runs << " not recreated (removals only) " << not_recreated_runs);
    CHECK(field_calls > 60);
    CHECK(recreated_runs > 5);
    CHECK(not_recreated_runs > 0);
}

namespace {

Bytes body_of(const std::string& text) {
    Bytes b;
    for (const char c : text) b.push_back(static_cast<std::byte>(c));
    return b;
}

// body_of for what holds a zero byte: the parts, each behind the one before with a zero byte between.
Bytes zero_separated(std::initializer_list<std::string> parts) {
    Bytes b;
    bool first = true;
    for (const std::string& p : parts) {
        if (!first) b.push_back(std::byte{0});
        first = false;
        wc::mb::append(b, body_of(p));
    }
    return b;
}

Bytes id3v2_3_with(std::initializer_list<std::pair<const char*, Bytes>> frames) {
    namespace ib = id3v2_builder;
    Bytes all;
    for (const auto& [id, body] : frames) ib::put(all, ib::frame(id, body, 0, 3));
    return wc::mb::cat({ib::tag_bytes(3, 0, all, 1024), wc::audio_10000()});
}

Bytes latin1_frame(const std::string& value) {
    Bytes b{std::byte{0}};
    wc::mb::append(b, body_of(value));
    return b;
}

ag4_status put_bytes(Handle& h, int64_t tag, const char* key, const char* description, const Bytes& v, int64_t* item) {
    return ag4_set_item_bytes(h.file, tag, key, description, reinterpret_cast<const uint8_t*>(v.data()), static_cast<int32_t>(v.size()), item, nullptr);
}

std::vector<std::string> descriptions_of(Handle& h, int64_t tag, const char* key) {
    std::vector<std::string> out;
    for (const int64_t id : items_named(h, tag, key)) {
        int32_t needed = 0;
        (void)ag4_get_item_string(h.file, id, AG4_ITEM_DESCRIPTION, nullptr, 0, &needed, nullptr);
        std::string d(static_cast<size_t>(needed), '\0');
        if (needed > 0) REQUIRE(ag4_get_item_string(h.file, id, AG4_ITEM_DESCRIPTION, d.data(), needed, &needed, nullptr) == AG4_OK);
        while (!d.empty() && d.back() == '\0') d.pop_back();
        out.push_back(d);
    }
    return out;
}

ag4_status save_counting(Handle& h, int32_t* warnings) {
    ag4_save_report r = fresh_report();
    ag4_error* e = nullptr;
    const ag4_status st = ag4_save_changes(h.file, nullptr, &r, &e);
    ag4_error_free(e);
    *warnings = r.warning_count;
    return st;
}

}  // namespace

TEST_CASE("tag edit: a date changed in a tag leaves the frame of the other version there, with a warning (owner, 2026-11-05)", "[tag-edit]") {
    const Bytes file = id3v2_3_with({{"TYER", latin1_frame("1999")}, {"TDRC", latin1_frame("2001")}});
    int32_t warnings = 0;
    SECTION("the year is set: Year reads the new value, Date the frame that stayed") {
        Disk d(file);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_YEAR, "2026", nullptr) == AG4_OK);
        CHECK(save_counting(h, &warnings) == AG4_OK_WITH_WARNINGS);
        CHECK(warnings == 1);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        CHECK(item_text(h, items_named(h, tag, "TYER").at(0), 0) == "2026");
        CHECK(item_text(h, items_named(h, tag, "TDRC").at(0), 0) == "2001");
        CHECK(tag_field(h, tag, AG4_FIELD_YEAR) == "2026");
        CHECK(tag_field(h, tag, AG4_FIELD_DATE) == "2001");
    }
    SECTION("the date is set: it goes to TYER, and Date still reads the frame that stayed, which the warning says") {
        Disk d(file);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_DATE, "2026", nullptr) == AG4_OK);
        CHECK(save_counting(h, &warnings) == AG4_OK_WITH_WARNINGS);
        CHECK(warnings == 1);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        CHECK(item_text(h, items_named(h, tag, "TYER").at(0), 0) == "2026");
        CHECK(tag_field(h, tag, AG4_FIELD_YEAR) == "2026");
        CHECK(tag_field(h, tag, AG4_FIELD_DATE) == "2001");
    }
    SECTION("the year is removed: only TYER goes") {
        Disk d(file);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_YEAR, nullptr) == AG4_OK);
        CHECK(save_counting(h, &warnings) == AG4_OK_WITH_WARNINGS);
        CHECK(warnings == 1);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        CHECK(items_named(h, tag, "TYER").empty());
        CHECK(item_text(h, items_named(h, tag, "TDRC").at(0), 0) == "2001");
    }
    SECTION("ag4_set_field stays as it was: the frame goes") {
        Disk d(file);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "2026", nullptr) == AG4_OK);
        (void)save_counting(h, &warnings);
        CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "TDRC").empty());
    }
}

TEST_CASE("tag edit: bytes: a PRIV with the same bytes is no further frame, in the file or in the set of changes", "[tag-edit]") {
    const Bytes same = zero_separated({"me", "a"});
    Disk d(id3v2_3_with({{"PRIV", same}}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const int64_t in_file = items_named(h, tag, "PRIV").at(0);
    int64_t item = 0;
    REQUIRE(put_bytes(h, tag, "PRIV", nullptr, same, &item) == AG4_OK);
    CHECK(item == in_file);

    int64_t created = 0, again = 0, other_owner = 0;
    const Bytes other = zero_separated({"me", "b"});
    REQUIRE(put_bytes(h, tag, "PRIV", nullptr, other, &created) == AG4_OK);
    CHECK(created != in_file);
    REQUIRE(put_bytes(h, tag, "PRIV", nullptr, other, &again) == AG4_OK);
    CHECK(again == created);
    REQUIRE(put_bytes(h, tag, "PRIV", nullptr, zero_separated({"you", "a"}), &other_owner) == AG4_OK);
    CHECK(other_owner != in_file);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "PRIV").size() == 3);
}

TEST_CASE("tag edit: bytes: UFID, POPM and GEOB take their identity from the bytes, a contradicting description is refused", "[tag-edit]") {
    const Bytes ufid = zero_separated({"http://x", "1"});
    const Bytes popm = zero_separated({"a@b", std::string("\x10", 1)});
    Bytes geob{std::byte{0}};
    wc::mb::append(geob, zero_separated({"text/plain", "f.txt", "desc", "payload"}));
    Disk d(id3v2_3_with({{"UFID", ufid}, {"POPM", popm}, {"GEOB", geob}}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    for (const auto& [key, bytes] : {std::pair<const char*, Bytes>{"UFID", ufid}, {"POPM", popm}, {"GEOB", geob}}) {
        INFO(key);
        const int64_t in_file = items_named(h, tag, key).at(0);
        int64_t item = 0;
        REQUIRE(put_bytes(h, tag, key, nullptr, bytes, &item) == AG4_OK);   // no description: the one in the bytes
        CHECK(item == in_file);
        CHECK(put_bytes(h, tag, key, "something else", bytes, &item) == AG4_INVALID_ARGUMENT);
    }
    int64_t item = 0;
    REQUIRE(put_bytes(h, tag, "UFID", nullptr, zero_separated({"http://y", "1"}), &item) == AG4_OK);
    CHECK(item != items_named(h, tag, "UFID").at(0));
    CHECK(put_bytes(h, tag, "UFID", nullptr, body_of("no terminator"), &item) == AG4_INVALID_ARGUMENT);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "UFID").size() == 2);
    CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "POPM").size() == 1);
    CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "GEOB").size() == 1);
}

TEST_CASE("tag edit: WOAR and WCOM repeat with another URL, the same URL is that frame, by text and by bytes", "[tag-edit]") {
    for (const char* key : {"WOAR", "WCOM"}) {
        INFO(key);
        Disk d(id3v2_3_with({{key, body_of("http://a")}}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        const int64_t in_file = items_named(h, tag, key).at(0);
        int64_t item = 0, second = 0, again = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, key, nullptr, nullptr, "http://a", &item, nullptr) == AG4_OK);
        CHECK(item == in_file);
        REQUIRE(put_bytes(h, tag, key, nullptr, body_of("http://a"), &item) == AG4_OK);
        CHECK(item == in_file);
        REQUIRE(ag4_set_item_text(h.file, tag, key, nullptr, nullptr, "http://b", &second, nullptr) == AG4_OK);
        CHECK(second != in_file);
        REQUIRE(put_bytes(h, tag, key, nullptr, body_of("http://b"), &again) == AG4_OK);
        CHECK(again == second);
        ag4_save_report r = fresh_report();
        ag4_error* e = nullptr;
        const ag4_status st = ag4_save_changes(h.file, nullptr, &r, &e);
        ag4_error_free(e);
        CHECK((st == AG4_OK || st == AG4_OK_WITH_WARNINGS));
        const std::vector<int64_t> now = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key);
        REQUIRE(now.size() == 2);
        CHECK(item_text(h, now.at(0), 0) == "http://a");
        CHECK(item_text(h, now.at(1), 0) == "http://b");
    }
}

TEST_CASE("tag edit: bytes: CHAP and CTOC go by the element ID in the bytes, never the first chapter by default", "[tag-edit]") {
    const auto chapter = [](const std::string& element, char fill) {
        Bytes b = body_of(element);
        b.push_back(std::byte{0});
        b.insert(b.end(), 16, static_cast<std::byte>(fill));
        return b;
    };
    const auto toc = [](const std::string& element) {
        Bytes b = body_of(element);
        b.push_back(std::byte{0});
        b.push_back(std::byte{3});   // top level, ordered
        b.push_back(std::byte{0});   // no entries
        return b;
    };
    Disk d(id3v2_3_with({{"CHAP", chapter("one", 1)}, {"CHAP", chapter("two", 2)}, {"CTOC", toc("t1")}, {"CTOC", toc("t2")}}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const int64_t second = items_named(h, tag, "CHAP").at(1);
    const int64_t second_toc = items_named(h, tag, "CTOC").at(1);
    int64_t item = 0;
    REQUIRE(put_bytes(h, tag, "CHAP", nullptr, chapter("two", 9), &item) == AG4_OK);
    CHECK(item == second);
    REQUIRE(put_bytes(h, tag, "CTOC", nullptr, toc("t2"), &item) == AG4_OK);
    CHECK(item == second_toc);
    REQUIRE(put_bytes(h, tag, "CHAP", nullptr, chapter("three", 3), &item) == AG4_OK);
    CHECK(item != second);
    CHECK(put_bytes(h, tag, "CHAP", "one", chapter("two", 9), &item) == AG4_INVALID_ARGUMENT);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const int64_t after = tag_of_type(h, AG4_TAG_ID3V2_3);
    CHECK(descriptions_of(h, after, "CHAP") == std::vector<std::string>{"one", "two", "three"});
    CHECK(descriptions_of(h, after, "CTOC") == std::vector<std::string>{"t1", "t2"});
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// The fixes after the final review (owner, 2026-11-05).  The frame bodies are built here from the layouts of ID3v2.3.0 and 2.4.0 frames.
// ---------------------------------------------------------------------------------------------------------------------------------------------

namespace {

namespace fb = id3v2_builder;

Bytes cat_all(std::initializer_list<Bytes> parts) { return wc::mb::cat(parts); }

Bytes tag_file(int version, std::initializer_list<std::pair<std::string, Bytes>> frames, uint16_t flags = 0) {
    Bytes all;
    for (const auto& [id, body] : frames) fb::put(all, fb::frame(id, body, flags, version));
    return cat_all({fb::tag_bytes(version, 0, all, 1024), wc::audio_10000()});
}

int32_t type_of_version(int version) { return version == 4 ? AG4_TAG_ID3V2_4 : AG4_TAG_ID3V2_3; }

bool holds(const Bytes& file, const Bytes& what) { return std::search(file.begin(), file.end(), what.begin(), what.end()) != file.end(); }

Bytes language_head(const std::string& language, const std::string& descriptor, const std::string& text) {   // COMM, USLT
    return cat_all({fb::b({0}), body_of(language), body_of(descriptor), fb::b({0}), body_of(text)});
}
Bytes sylt_body(const std::string& language, const std::string& descriptor, const std::string& text) {
    return cat_all({fb::b({0}), body_of(language), fb::b({2, 1}), body_of(descriptor), fb::b({0}), body_of(text), fb::b({0, 0, 0, 0, 1})});
}
Bytes wxxx_body(const std::string& description, const std::string& url) { return cat_all({fb::b({0}), body_of(description), fb::b({0}), body_of(url)}); }
Bytes owner_body(const std::string& owner, const std::string& rest) { return cat_all({body_of(owner), fb::b({0}), body_of(rest)}); }   // RVA2, AENC
Bytes equ2_body(const std::string& identification, const std::string& rest) { return cat_all({fb::b({1}), body_of(identification), fb::b({0}), body_of(rest)}); }
Bytes user_body(const std::string& language, const std::string& text) { return cat_all({fb::b({0}), body_of(language), body_of(text)}); }
Bytes symbol_body(const std::string& owner, int symbol, const std::string& rest) { return cat_all({body_of(owner), fb::b({0, symbol}), body_of(rest)}); }   // ENCR, GRID

std::string messages_of(const Handle& h) {
    int32_t needed = 0;
    REQUIRE(ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string msg(static_cast<size_t>(needed), '\0');
    if (needed > 0) REQUIRE(ag4_get_save_messages(h.file, msg.data(), needed, &needed, nullptr) == AG4_OK);
    return msg;
}

bool saved(ag4_status st) { return st == AG4_OK || st == AG4_OK_WITH_WARNINGS; }

ag4_status save_quietly(Handle& h) {
    ag4_error* e = nullptr;
    const ag4_status st = ag4_save_changes(h.file, nullptr, nullptr, &e);
    ag4_error_free(e);
    return st;
}

// A frame whose identity lies in the head of its body: `first` and `first_changed` have one identity, `other` another; `unreadable` cannot be read as the frame.
struct HeadCase {
    const char* key;
    int version;
    Bytes first, first_changed, other;
    std::vector<Bytes> unreadable;
};

std::vector<HeadCase> head_cases() {
    std::vector<HeadCase> out;
    for (const int v : {3, 4}) {
        for (const char* key : {"COMM", "USLT"}) {
            out.push_back({key, v, language_head("eng", "", "the user's text"), language_head("eng", "", "changed"), language_head("deu", "iTunNORM", " 0000 1111"),
                           {fb::b({0, 'e', 'n'}), cat_all({fb::b({0}), body_of("engno terminator")}), cat_all({fb::b({9}), body_of("eng"), fb::b({0}), body_of("x")})}});
            out.push_back({key, v, language_head("eng", "a", "1"), language_head("eng", "a", "2"), language_head("eng", "b", "3"), {}});   // the same language, another descriptor
            out.push_back({key, v, language_head("eng", "a", "1"), language_head("eng", "a", "2"), language_head("deu", "a", "3"), {}});   // the same descriptor, another language
        }
        out.push_back({"SYLT", v, sylt_body("eng", "descA", "1"), sylt_body("eng", "descA", "2"), sylt_body("deu", "descB", "3"), {fb::b({0, 'e', 'n', 'g', 2}), cat_all({fb::b({0}), body_of("eng"), fb::b({2, 1}), body_of("no terminator")}), cat_all({fb::b({9}), body_of("eng"), fb::b({2, 1, 0})})}});
        out.push_back({"SYLT", v, sylt_body("eng", "a", "1"), sylt_body("eng", "a", "2"), sylt_body("deu", "a", "3"), {}});
        out.push_back({"WXXX", v, wxxx_body("", "http://a"), wxxx_body("", "http://b"), wxxx_body("shop", "http://c"), {fb::b({0}), cat_all({fb::b({0}), body_of("no terminator")}), cat_all({fb::b({9}), body_of("x"), fb::b({0})})}});
        out.push_back({"AENC", v, owner_body("owner-a", "1"), owner_body("owner-a", "2"), owner_body("owner-b", "3"), {body_of("no terminator")}});
    }
    out.push_back({"RVA2", 4, owner_body("track", "1"), owner_body("track", "2"), owner_body("album", "3"), {body_of("no terminator")}});
    out.push_back({"EQU2", 4, equ2_body("track", "1"), equ2_body("track", "2"), equ2_body("album", "3"), {cat_all({fb::b({1}), body_of("no terminator")})}});
    out.push_back({"USER", 4, user_body("eng", "terms"), user_body("eng", "other terms"), user_body("deu", "Bedingungen"), {fb::b({0, 'e', 'n'}), cat_all({fb::b({9}), body_of("eng")})}});
    return out;
}

}  // namespace

TEST_CASE("tag edit: bytes: the identity lies in the head of the body: another one is a further frame, the same one changes the frame, a contradiction and unreadable bytes are refused", "[tag-edit]") {
    for (const HeadCase& c : head_cases()) {
        INFO(c.key << " v2." << c.version);
        Disk d(tag_file(c.version, {{c.key, c.first}}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, type_of_version(c.version));
        const int64_t in_file = items_named(h, tag, c.key).at(0);
        int64_t other = 0, again = 0, changed = 0;
        REQUIRE(put_bytes(h, tag, c.key, nullptr, c.other, &other) == AG4_OK);
        CHECK(other != in_file);
        REQUIRE(put_bytes(h, tag, c.key, nullptr, c.other, &again) == AG4_OK);   // the identity holds against the pending changes too
        CHECK(again == other);
        REQUIRE(put_bytes(h, tag, c.key, nullptr, c.first_changed, &changed) == AG4_OK);
        CHECK(changed == in_file);
        CHECK(put_bytes(h, tag, c.key, "a description that contradicts", c.first_changed, &changed) == AG4_INVALID_ARGUMENT);
        for (const Bytes& bad : c.unreadable) CHECK(put_bytes(h, tag, c.key, nullptr, bad, &changed) == AG4_INVALID_ARGUMENT);
        REQUIRE(saved(save_quietly(h)));
        CHECK(items_named(h, tag_of_type(h, type_of_version(c.version)), c.key).size() == 2);
        const Bytes after = d.contents();
        CHECK(holds(after, c.first_changed));
        CHECK(holds(after, c.other));
        CHECK_FALSE(holds(after, c.first));
    }
}

TEST_CASE("tag edit: bytes: a descriptor in another encoding is the same identity, an agreeing description is accepted", "[tag-edit]") {
    Disk d(tag_file(3, {{"COMM", language_head("eng", "note", "1")}, {"SYLT", sylt_body("eng", "note", "1")}}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const Bytes wide = fb::b({'n', 0, 'o', 0, 't', 0, 'e', 0, 0, 0});
    const Bytes bom = fb::b({1, 'e', 'n', 'g', 0xFF, 0xFE});
    int64_t item = 0;
    REQUIRE(put_bytes(h, tag, "COMM", "note", cat_all({bom, wide, fb::b({0xFF, 0xFE, 'x', 0})}), &item) == AG4_OK);
    CHECK(item == items_named(h, tag, "COMM").at(0));
    REQUIRE(put_bytes(h, tag, "SYLT", "note", cat_all({fb::b({1, 'e', 'n', 'g', 2, 1, 0xFF, 0xFE}), wide}), &item) == AG4_OK);
    CHECK(item == items_named(h, tag, "SYLT").at(0));
}

TEST_CASE("tag edit: bytes: a frame removed before is no identity any more, for a frame of the file and for one of this set", "[tag-edit]") {
    Disk d(tag_file(3, {{"SYLT", sylt_body("eng", "a", "1")}}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const int64_t in_file = items_named(h, tag, "SYLT").at(0);
    REQUIRE(ag4_remove_item(h.file, in_file, nullptr) == AG4_OK);
    int64_t second = 0, third = 0;
    REQUIRE(put_bytes(h, tag, "SYLT", nullptr, sylt_body("eng", "a", "2"), &second) == AG4_OK);
    CHECK(second != in_file);
    REQUIRE(ag4_remove_item(h.file, second, nullptr) == AG4_OK);
    REQUIRE(put_bytes(h, tag, "SYLT", nullptr, sylt_body("eng", "a", "3"), &third) == AG4_OK);
    CHECK(third != second);
    REQUIRE(saved(save_quietly(h)));
    CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "SYLT").size() == 1);
    CHECK(holds(d.contents(), sylt_body("eng", "a", "3")));
}

TEST_CASE("tag edit: bytes: two frames of one identity kept opaque: the first changes, with a warning, as for the frames the reader decodes", "[tag-edit]") {
    Disk d(tag_file(3, {{"SYLT", sylt_body("eng", "a", "1")}, {"SYLT", sylt_body("eng", "a", "2")}, {"SYLT", sylt_body("deu", "a", "3")}}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t item = 0;
    REQUIRE(put_bytes(h, tag, "SYLT", nullptr, sylt_body("eng", "a", "9"), &item) == AG4_OK);
    CHECK(item == items_named(h, tag, "SYLT").at(0));
    int32_t warnings = 0;
    CHECK(save_counting(h, &warnings) == AG4_OK_WITH_WARNINGS);
    CHECK(warnings == 1);
    CHECK(messages_of(h).find("more than one frame") != std::string::npos);
    CHECK(holds(d.contents(), sylt_body("eng", "a", "9")));
    CHECK(holds(d.contents(), sylt_body("eng", "a", "2")));
    CHECK(holds(d.contents(), sylt_body("deu", "a", "3")));
}

TEST_CASE("tag edit: bytes: a frame of one instance in a tag is replaced, whatever its bytes say", "[tag-edit]") {
    const std::vector<std::pair<const char*, int>> cases = {
        {"MCDI", 3}, {"ETCO", 3}, {"MLLT", 3}, {"SYTC", 3}, {"RVRB", 3}, {"PCNT", 3}, {"RBUF", 3}, {"POSS", 3}, {"OWNE", 3}, {"RVAD", 3}, {"EQUA", 3}, {"IPLS", 3}, {"USER", 3},
        {"MCDI", 4}, {"ETCO", 4}, {"MLLT", 4}, {"SYTC", 4}, {"RVRB", 4}, {"PCNT", 4}, {"RBUF", 4}, {"POSS", 4}, {"OWNE", 4}, {"SEEK", 4}, {"ASPI", 4},
        {"WOAF", 3}, {"WPUB", 4}};
    for (const auto& [key, version] : cases) {
        INFO(key << " v2." << version);
        const bool user = std::string(key) == "USER";
        const Bytes one = user ? user_body("eng", "terms") : body_of("\x01\x02\x03\x04");
        const Bytes two = user ? user_body("deu", "other") : body_of("\x05\x06\x07\x08");
        Disk d(tag_file(version, {{key, one}}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, type_of_version(version));
        const int64_t in_file = items_named(h, tag, key).at(0);
        int64_t item = 0;
        REQUIRE(put_bytes(h, tag, key, nullptr, two, &item) == AG4_OK);
        CHECK(item == in_file);
        CHECK(put_bytes(h, tag, key, "no description", two, &item) == AG4_INVALID_ARGUMENT);
        REQUIRE(saved(save_quietly(h)));
        CHECK(items_named(h, tag_of_type(h, type_of_version(version)), key).size() == 1);
        CHECK(holds(d.contents(), two));
        CHECK_FALSE(holds(d.contents(), one));
    }
}

TEST_CASE("tag edit: bytes: a frame without an identity in its head: identical bytes change nothing, other bytes are a further frame, never an overwrite", "[tag-edit]") {
    const std::vector<std::pair<const char*, int>> cases = {
        {"LINK", 3}, {"COMR", 3}, {"LINK", 4}, {"COMR", 4}, {"SIGN", 4}, {"XYZZ", 3}, {"XYZZ", 4},
        {"RVA2", 3}, {"EQU2", 3}, {"SEEK", 3}, {"ASPI", 3}, {"SIGN", 3},   // not defined in ID3v2.3.0
        {"RVAD", 4}, {"EQUA", 4}, {"IPLS", 4}, {"WXYZ", 3}};               // not defined in ID3v2.4.0; and a URL frame no version declares
    for (const auto& [key, version] : cases) {
        INFO(key << " v2." << version);
        const Bytes one = body_of("first bytes");
        const Bytes two = body_of("other bytes");
        Disk d(tag_file(version, {{key, one}}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, type_of_version(version));
        const int64_t in_file = items_named(h, tag, key).at(0);
        int64_t item = 0;
        REQUIRE(put_bytes(h, tag, key, nullptr, one, &item) == AG4_OK);
        CHECK(item == in_file);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        int64_t second = 0, again = 0;
        REQUIRE(put_bytes(h, tag, key, nullptr, two, &second) == AG4_OK);
        CHECK(second != in_file);
        REQUIRE(put_bytes(h, tag, key, nullptr, two, &again) == AG4_OK);   // identical to a frame of this set
        CHECK(again == second);
        CHECK(put_bytes(h, tag, key, "no description", body_of("third bytes"), &item) == AG4_INVALID_ARGUMENT);
        REQUIRE(saved(save_quietly(h)));
        CHECK(items_named(h, tag_of_type(h, type_of_version(version)), key).size() == 2);
        CHECK(holds(d.contents(), one));
        CHECK(holds(d.contents(), two));
    }
}

TEST_CASE("tag edit: bytes: ENCR and GRID: only one with the same owner, only one with the same symbol", "[tag-edit]") {
    for (const char* key : {"ENCR", "GRID"})
        for (const int version : {3, 4}) {
            INFO(key << " v2." << version);
            Disk d(tag_file(version, {{key, symbol_body("a", 0x81, "1")}, {key, symbol_body("b", 0x82, "2")}}));
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int64_t tag = tag_of_type(h, type_of_version(version));
            const std::vector<int64_t> in_file = items_named(h, tag, key);
            int64_t item = 0;
            // the owner of one and the symbol of another breaks the rule whichever is changed
            CHECK(put_bytes(h, tag, key, nullptr, symbol_body("a", 0x82, "x"), &item) == AG4_INVALID_ARGUMENT);
            CHECK(put_bytes(h, tag, key, "b", symbol_body("a", 0x83, "x"), &item) == AG4_INVALID_ARGUMENT);   // the description is the owner
            CHECK(put_bytes(h, tag, key, nullptr, body_of("no terminator"), &item) == AG4_INVALID_ARGUMENT);
            CHECK(put_bytes(h, tag, key, nullptr, cat_all({body_of("no symbol"), fb::b({0})}), &item) == AG4_INVALID_ARGUMENT);
            // the same owner with a new symbol, the same symbol with a new owner: that frame
            REQUIRE(put_bytes(h, tag, key, nullptr, symbol_body("a", 0x83, "3"), &item) == AG4_OK);
            CHECK(item == in_file.at(0));
            REQUIRE(put_bytes(h, tag, key, nullptr, symbol_body("c", 0x82, "4"), &item) == AG4_OK);
            CHECK(item == in_file.at(1));
            // the changes so far count: the symbol 0x81 is free now, the owner b too
            int64_t added = 0;
            REQUIRE(put_bytes(h, tag, key, nullptr, symbol_body("b", 0x81, "5"), &added) == AG4_OK);
            CHECK(added != in_file.at(0));
            CHECK(added != in_file.at(1));
            CHECK(put_bytes(h, tag, key, nullptr, symbol_body("c", 0x83, "x"), &item) == AG4_INVALID_ARGUMENT);
            REQUIRE(saved(save_quietly(h)));
            const Bytes after = d.contents();
            CHECK(items_named(h, tag_of_type(h, type_of_version(version)), key).size() == 3);
            CHECK(holds(after, symbol_body("a", 0x83, "3")));
            CHECK(holds(after, symbol_body("c", 0x82, "4")));
            CHECK(holds(after, symbol_body("b", 0x81, "5")));
        }
}

TEST_CASE("tag edit: bytes: an encrypted frame matches nothing by its head or its content; a frame of one instance is still replaced", "[tag-edit]") {
    const auto file_with = [](const char* key, const Bytes& body) {
        return cat_all({fb::tag_bytes(3, 0, fb::frame(key, cat_all({fb::b({0x2A}), body}), 0x0040, 3), 1024), wc::audio_10000()});   // v2.3: the encryption flag and the method byte
    };
    const std::vector<std::pair<const char*, Bytes>> no_match = {{"SYLT", sylt_body("eng", "a", "1")}, {"AENC", owner_body("o", "1")}, {"COMM", language_head("eng", "a", "1")}, {"USLT", language_head("eng", "a", "1")},
                                                                 {"LINK", body_of("content")}, {"XYZZ", body_of("content")}, {"ENCR", symbol_body("o", 0x81, "1")}};
    for (const auto& [key, body] : no_match) {
        INFO(key);
        Disk d(file_with(key, body));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        const int64_t in_file = items_named(h, tag, key).at(0);
        int64_t item = 0;
        REQUIRE(put_bytes(h, tag, key, nullptr, body, &item) == AG4_OK);
        CHECK(item != in_file);
        REQUIRE(saved(save_quietly(h)));
        CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key).size() == 2);
    }
    Disk d(file_with("MCDI", body_of("old")));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t item = 0;
    REQUIRE(put_bytes(h, tag, "MCDI", nullptr, body_of("new"), &item) == AG4_OK);
    CHECK(item == items_named(h, tag, "MCDI").at(0));
}

TEST_CASE("tag edit: bytes: a compressed frame matches by what it holds if it can be read, and by nothing if not", "[tag-edit]") {
    const Bytes head = cat_all({fb::b({0}), body_of("eng"), fb::b({2, 1}), body_of("a")});   // decompresses to the head, a zero byte (the terminator), and zero bytes
    const auto file_with = [](const Bytes& stream) { return cat_all({fb::tag_bytes(3, 0, fb::frame("SYLT", cat_all({fb::be32(4096), stream}), 0x0080, 3), 1024), wc::audio_10000()}); };   // v2.3: the compression flag and the decompressed size
    {
        Disk d(file_with(fb::zlib_of_zeros(head, 1)));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        int64_t item = 0;
        REQUIRE(put_bytes(h, tag, "SYLT", nullptr, sylt_body("eng", "a", "new"), &item) == AG4_OK);
        CHECK(item == items_named(h, tag, "SYLT").at(0));
    }
    {
        Disk d(file_with(body_of("this is no zlib stream")));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        int64_t item = 0;
        REQUIRE(put_bytes(h, tag, "SYLT", nullptr, sylt_body("eng", "a", "new"), &item) == AG4_OK);
        CHECK(item != items_named(h, tag, "SYLT").at(0));
    }
}

TEST_CASE("tag edit: an opaque frame never matches by a description it does not show, by text either (M5)", "[tag-edit]") {
    for (const char* key : {"TXXX", "COMM", "USLT", "WXXX"}) {
        INFO(key);
        Disk d(cat_all({fb::tag_bytes(3, 0, fb::frame(key, cat_all({fb::b({0x2A}), body_of("secret")}), 0x0040, 3), 1024), wc::audio_10000()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        const int64_t in_file = items_named(h, tag, key).at(0);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, key, nullptr, nullptr, "new", &item, nullptr) == AG4_OK);
        CHECK(item != in_file);
        REQUIRE(saved(save_quietly(h)));
        CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key).size() == 2);
        CHECK(holds(d.contents(), body_of("secret")));
    }
}

TEST_CASE("tag edit: WOAR and WCOM: the identity goes by the URL of the changes so far (M3)", "[tag-edit]") {
    for (const char* key : {"WOAR", "WCOM"})
        for (const bool by_bytes : {false, true}) {
            INFO(key << " by bytes " << by_bytes);
            const auto set = [&](Handle& h, int64_t tag, const char* url, int64_t* item) {
                return by_bytes ? put_bytes(h, tag, key, nullptr, body_of(url), item) : ag4_set_item_text(h.file, tag, key, nullptr, nullptr, url, item, nullptr);
            };
            {   // a replaced by b, then set b: that frame, no second one
                Disk d(id3v2_3_with({{key, body_of("http://a")}}));
                Handle h;
                REQUIRE(open(h, d.path) == AG4_OK);
                const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
                const int64_t in_file = items_named(h, tag, key).at(0);
                REQUIRE(ag4_replace_item_text(h.file, in_file, "http://b", nullptr) == AG4_OK);
                int64_t item = 0;
                REQUIRE(set(h, tag, "http://b", &item) == AG4_OK);
                CHECK(item == in_file);
                int32_t warnings = 0;
                CHECK(save_counting(h, &warnings) == AG4_OK);
                const std::vector<int64_t> now = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key);
                REQUIRE(now.size() == 1);
                CHECK(item_text(h, now.at(0), 0) == "http://b");
            }
            {   // a replaced by b, then set a: a is no frame any more: a further one, and b stays
                Disk d(id3v2_3_with({{key, body_of("http://a")}}));
                Handle h;
                REQUIRE(open(h, d.path) == AG4_OK);
                const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
                const int64_t in_file = items_named(h, tag, key).at(0);
                REQUIRE(ag4_replace_item_text(h.file, in_file, "http://b", nullptr) == AG4_OK);
                int64_t item = 0;
                REQUIRE(set(h, tag, "http://a", &item) == AG4_OK);
                CHECK(item != in_file);
                int32_t warnings = 0;
                CHECK(save_counting(h, &warnings) == AG4_OK);
                const std::vector<int64_t> now = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key);
                REQUIRE(now.size() == 2);
                CHECK(item_text(h, now.at(0), 0) == "http://b");
                CHECK(item_text(h, now.at(1), 0) == "http://a");
            }
        }
}

TEST_CASE("tag edit: a v2.2 frame written as v2.4 goes by its v2.4 name: one TDRC, one TDOR, one TIPL; a frame that is dropped is nobody's identity (M7)", "[tag-edit]") {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_ID3V2_VERSION, 4, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    const std::vector<std::pair<const char*, const char*>> renamed = {{"TYE", "TDRC"}, {"TOR", "TDOR"}, {"IPL", "TIPL"}};
    for (const auto& [old_id, new_id] : renamed) {
        INFO(old_id);
        Disk d(cat_all({fb::tag_bytes(2, 0, cat_all({latin1_text_frame("TT2", "Old", 2), latin1_text_frame(old_id, "1999", 2)}), 1024), wc::audio_10000()}));
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_2);
        const int64_t in_file = items_named(h, tag, old_id).at(0);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, new_id, nullptr, nullptr, "2001", &item, nullptr) == AG4_OK);
        CHECK(item == in_file);
        REQUIRE(saved(save_quietly(h)));
        const std::vector<int64_t> now = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_4), new_id);
        REQUIRE(now.size() == 1);
        CHECK(item_text(h, now.at(0), 0) == "2001");
    }
    // the name of the version the frame leaves is no longer its name
    {
        Disk d(cat_all({fb::tag_bytes(2, 0, cat_all({latin1_text_frame("TT2", "Old", 2), latin1_text_frame("TYE", "1999", 2)}), 1024), wc::audio_10000()}));
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_2);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, "TYER", nullptr, nullptr, "2001", &item, nullptr) == AG4_OK);
        CHECK(item != items_named(h, tag, "TYE").at(0));
        REQUIRE(saved(save_quietly(h)));
        const int64_t after = tag_of_type(h, AG4_TAG_ID3V2_4);
        CHECK(items_named(h, after, "TDRC").size() == 1);
        CHECK(items_named(h, after, "TYER").size() == 1);
    }
    // the frames v2.4 does not have go with the conversion: a set is a new frame
    for (const auto& [old_id, gone] : std::vector<std::pair<const char*, const char*>>{{"TDA", "TDAT"}, {"TIM", "TIME"}, {"TRD", "TRDA"}, {"TSI", "TSIZ"}}) {
        INFO(old_id);
        Disk d(cat_all({fb::tag_bytes(2, 0, cat_all({latin1_text_frame("TT2", "Old", 2), latin1_text_frame(old_id, "0101", 2)}), 1024), wc::audio_10000()}));
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_2);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, gone, nullptr, nullptr, "new", &item, nullptr) == AG4_OK);
        CHECK(item != items_named(h, tag, old_id).at(0));
        REQUIRE(saved(save_quietly(h)));
        const std::vector<int64_t> now = items_named(h, tag_of_type(h, AG4_TAG_ID3V2_4), gone);
        REQUIRE(now.size() == 1);
        CHECK(item_text(h, now.at(0), 0) == "new");
    }
    ag4_config_free(config);
    // a target of v2.3 keeps the v2.3 names
    Disk d(cat_all({fb::tag_bytes(2, 0, cat_all({latin1_text_frame("TT2", "Old", 2), latin1_text_frame("TYE", "1999", 2)}), 1024), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_2);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TYER", nullptr, nullptr, "2001", &item, nullptr) == AG4_OK);
    CHECK(item == items_named(h, tag, "TYE").at(0));
    REQUIRE(saved(save_quietly(h)));
    CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "TYER").size() == 1);
}

namespace {

// A change without effect on this file: the file stays byte for byte, no warning, an info, and the save wrote nothing.
void check_no_effect(const Bytes& file, int32_t type) {
    Disk d(file);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> before = tag_ids(h);
    REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, type), AG4_FIELD_ARTIST, nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, &r, &e) == AG4_OK);
    ag4_error_free(e);
    CHECK(r.strategy == AG4_SAVE_NONE);
    CHECK(r.bytes_written == 0);
    CHECK(r.warning_count == 0);
    CHECK(r.info_count == 1);
    CHECK(messages_of(h).find("as they are") != std::string::npos);
    CHECK(d.contents() == file);
    CHECK(tag_ids(h) == before);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    int32_t state = 0;
    REQUIRE(ag4_get_state(h.file, &state) == AG4_OK);
    CHECK(state == AG4_STATE_ANALYZED);
}

}  // namespace

TEST_CASE("tag edit: a change that changes nothing copies the tag: no frame is lost, no warning of rule 7 (I2)", "[tag-edit]") {
    const Bytes title3 = latin1_text_frame("TIT2", "Old", 3);
    const Bytes title4 = latin1_text_frame("TIT2", "Old", 4);
    const Bytes alter3 = fb::frame("XYZZ", body_of("unknown"), 0x8000, 3);
    const Bytes alter4 = fb::frame("XYZZ", body_of("unknown"), 0x4000, 4);
    SECTION("an unknown frame with the tag alter preservation flag") {
        check_no_effect(cat_all({fb::tag_bytes(3, 0, cat_all({title3, alter3}), 512), wc::audio_10000()}), AG4_TAG_ID3V2_3);
        check_no_effect(cat_all({fb::tag_bytes(4, 0, cat_all({title4, alter4}), 512), wc::audio_10000()}), AG4_TAG_ID3V2_4);
    }
    SECTION("that frame alone: the tag does not go") {
        check_no_effect(cat_all({fb::tag_bytes(3, 0, alter3, 512), wc::audio_10000()}), AG4_TAG_ID3V2_3);
    }
    SECTION("a v2.2 tag is not converted") {
        check_no_effect(cat_all({fb::tag_bytes(2, 0, cat_all({latin1_text_frame("TT2", "Old", 2), fb::frame22("XYZ", body_of("no equivalent"))}), 512), wc::audio_10000()}), AG4_TAG_ID3V2_2);
    }
    SECTION("an extended header, the tag-wide unsynchronisation and a footer stay") {
        check_no_effect(cat_all({fb::tag_bytes(3, 0x40, cat_all({fb::b({0, 0, 0, 6, 0, 0, 0, 0, 0, 0}), title3}), 512), wc::audio_10000()}), AG4_TAG_ID3V2_3);
        check_no_effect(cat_all({fb::tag_bytes(4, 0x40, cat_all({fb::b({0, 0, 0, 6, 1, 0}), title4}), 512), wc::audio_10000()}), AG4_TAG_ID3V2_4);
        check_no_effect(cat_all({fb::tag_bytes(3, 0x80, title3, 512), wc::audio_10000()}), AG4_TAG_ID3V2_3);
        const Bytes footer = cat_all({fb::text("3DI"), fb::b({4, 0, 0x10}), fb::synchsafe(static_cast<uint32_t>(title4.size()))});
        check_no_effect(cat_all({fb::tag_bytes(4, 0x10, title4, 0, footer), wc::audio_10000()}), AG4_TAG_ID3V2_4);
    }
    SECTION("the filler behind the frames of a tag stays") {
        check_no_effect(cat_all({fb::tag_bytes(3, 0, cat_all({title3, body_of("MP3ext V3.3.19(unicode) ")}), 64), wc::audio_10000()}), AG4_TAG_ID3V2_3);
    }
    SECTION("the other tags do not matter") {
        check_no_effect(cat_all({fb::tag_bytes(3, 0, title3, 512), wc::audio_10000(), wc::ape_tag("Title", "Ape"), wc::id3v1_tag("V1", "V1")}), AG4_TAG_ID3V2_3);
    }
}

TEST_CASE("tag edit: a value set that is there already: the same bytes copy the tag, another encoding is a real change", "[tag-edit]") {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    const Bytes file = tag_file(3, {{"TIT2", latin1_frame("Old")}, {"TPE1", latin1_frame("Artist")}});
    {
        REQUIRE(ag4_config_set_int(config, AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1, nullptr) == AG4_OK);
        Disk d(file);
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "Old", nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        CHECK(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
        CHECK(r.strategy == AG4_SAVE_NONE);
        CHECK(d.contents() == file);
    }
    {
        REQUIRE(ag4_config_set_int(config, AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF16, nullptr) == AG4_OK);
        Disk d(file);
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "Old", nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        CHECK(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
        CHECK(r.strategy != AG4_SAVE_NONE);
        CHECK(d.contents() != file);
        CHECK(holds(d.contents(), fb::b({1, 0xFF, 0xFE, 'O', 0, 'l', 0, 'd', 0})));
    }
    {   // the encoding the version lacks is told only if a text is written
        REQUIRE(ag4_config_set_int(config, AG4_OPT_ID3V2_VERSION, 4, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8, nullptr) == AG4_OK);
        const Bytes wide = tag_file(3, {{"TIT2", fb::b({1, 0xFF, 0xFE, 'O', 0, 'l', 0, 'd', 0})}});
        Disk d(wide);
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "Old", nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        CHECK(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
        CHECK(r.strategy == AG4_SAVE_NONE);
        CHECK(r.warning_count == 0);
        CHECK(d.contents() == wide);
    }
    ag4_config_free(config);
}

TEST_CASE("tag edit: a real change in that tag still applies rule 7", "[tag-edit]") {
    const Bytes file = cat_all({fb::tag_bytes(3, 0, cat_all({latin1_text_frame("TIT2", "Old", 3), fb::frame("XYZZ", body_of("unknown"), 0x8000, 3)}), 512), wc::audio_10000()});
    Disk d(file);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_ARTIST, nullptr) == AG4_OK);   // no effect alone
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    int32_t warnings = 0;
    CHECK(save_counting(h, &warnings) == AG4_OK_WITH_WARNINGS);
    CHECK(warnings == 1);
    CHECK(messages_of(h).find("tag alter preservation") != std::string::npos);
    CHECK_FALSE(holds(d.contents(), body_of("unknown")));
}

TEST_CASE("tag edit: a tag copied and a tag written in one save: only the one that changes is written", "[tag-edit]") {
    const Bytes tag = cat_all({fb::tag_bytes(3, 0, cat_all({latin1_text_frame("TIT2", "Old", 3), fb::frame("XYZZ", body_of("unknown"), 0x8000, 3)}), 512)});
    Disk d(cat_all({tag, wc::audio_10000(), wc::id3v1_tag("V1", "V1")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_ARTIST, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    int32_t warnings = 0;
    CHECK(save_counting(h, &warnings) == AG4_OK);
    CHECK(warnings == 0);
    CHECK(part(d.contents(), 0, tag.size()) == tag);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "New");
}

TEST_CASE("tag edit: a save that writes nothing keeps the model and the IDs, again and again (M2)", "[tag-edit]") {
    const Bytes file = id3v2_id3v1_file();
    Disk d(file);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> before = tag_ids(h);
    const std::vector<int64_t> items_before = item_ids(h, before.at(0));
    std::vector<int64_t> provisional;
    for (int i = 0; i < 40; ++i) {
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), nullptr) == AG4_OK);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_COMMENT, nullptr) == AG4_OK);   // no such frame: nothing to write
        ag4_save_report r = fresh_report();
        REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
        REQUIRE(r.strategy == AG4_SAVE_NONE);
        REQUIRE(tag_ids(h) == before);
        REQUIRE(item_ids(h, before.at(0)) == items_before);
    }
    CHECK(d.contents() == file);
    // a provisional ID of a save that wrote nothing is gone, and is not given again
    Disk e(wc::audio_10000(), "empty.mp3");
    Handle g;
    REQUIRE(open(g, e.path) == AG4_OK);
    int64_t a = 0, b = 0;
    REQUIRE(ag4_add_tag(g.file, AG4_TAG_ID3V2_3, &a, nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(ag4_save_changes(g.file, nullptr, &r, nullptr) == AG4_OK);
    CHECK(r.strategy == AG4_SAVE_NONE);
    CHECK(ag4_set_tag_field(g.file, a, AG4_FIELD_TITLE, "x", nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_add_tag(g.file, AG4_TAG_ID3V2_3, &b, nullptr) == AG4_OK);
    CHECK(b > a);
}

TEST_CASE("tag edit: ID3v1: of Year and Date the later call decides, also Year, Date, Year (M1)", "[tag-edit]") {
    Disk d(wc::mb::cat({wc::audio_10000(), wc::id3v1_tag("T", "A")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V1);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_YEAR, "2001", nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_DATE, "2002", nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_YEAR, "2003", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_YEAR) == "2003");
    const int64_t again = tag_of_type(h, AG4_TAG_ID3V1);
    REQUIRE(ag4_set_tag_field(h.file, again, AG4_FIELD_DATE, "2004", nullptr) == AG4_OK);
    REQUIRE(ag4_remove_tag_field(h.file, again, AG4_FIELD_YEAR, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, again, AG4_FIELD_DATE, "2005", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_YEAR) == "2005");
}

TEST_CASE("tag edit: an ID3v1 tag removed and a new one created behind a Lyrics3 tag gives no warning that it is missing (M4)", "[tag-edit]") {
    const std::string lyr = "LYRICSBEGINLYR00005hello";
    const std::string size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
    const Bytes lyrics = wc::mb::text(lyr + size + "LYRICS200");
    Disk d(wc::mb::cat({wc::audio_10000(), lyrics, wc::id3v1_tag("Old", "Old")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V1), nullptr) == AG4_OK);
    int64_t fresh = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V1, &fresh, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, fresh, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    int32_t warnings = 0;
    CHECK(save_counting(h, &warnings) == AG4_OK);
    CHECK(warnings == 0);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "New");
}

TEST_CASE("tag edit: ID3v1: a value with a trailing blank is refused at the call, ag4_set_field is unchanged (M6)", "[tag-edit]") {
    Disk d(wc::mb::cat({wc::audio_10000(), wc::id3v1_tag("Old", "Old")}));
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V1);
        int64_t item = 0;
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "abc  ", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, " ", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(ag4_set_item_text(h.file, tag, "TITLE", nullptr, nullptr, "abc ", &item, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(ag4_replace_item_text(h.file, items_named(h, tag, "TITLE").at(0), "abc ", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, " abc", nullptr) == AG4_OK);   // a leading blank is kept
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == " abc");
    }
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "abc  ", nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h)));
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "abc");
}

TEST_CASE("tag edit: a language goes by A-Z and a-z, not by the locale of the host application (M10)", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
#ifdef _WIN32
    const char* locale = std::setlocale(LC_CTYPE, "German_Germany.1252");
#else
    const char* locale = std::setlocale(LC_CTYPE, "de_DE.ISO-8859-1");
#endif
    INFO("the single-byte locale: " << (locale ? locale : "not available here"));
    int64_t item = 0;
    const ag4_status st = ag4_set_item_text(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), "COMM", "", "d\xE4u", "x", &item, nullptr);
    std::setlocale(LC_CTYPE, "C");
    CHECK(st == AG4_INVALID_ARGUMENT);
}

// ---- M11: the behaviour the review found without a test

TEST_CASE("tag edit: a value above MaxTagSize is LIMIT_EXCEEDED for the item calls", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_TAG_SIZE, 1024 * 1024, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    Handle h;
    REQUIRE(open(h, d.path, &o) == AG4_OK);
    ag4_config_free(config);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const int64_t title = items_named(h, tag, "TIT2").at(0);
    const std::string large((1024 * 1024) + 1, 'x');
    const Bytes large_bytes(large.size(), std::byte{'x'});
    int64_t item = 0;
    CHECK(ag4_set_item_text(h.file, tag, "TXXX", "d", nullptr, large.c_str(), &item, nullptr) == AG4_LIMIT_EXCEEDED);
    CHECK(ag4_set_item_text(h.file, tag, "TXXX", large.c_str(), nullptr, "v", &item, nullptr) == AG4_LIMIT_EXCEEDED);
    CHECK(put_bytes(h, tag, "XYZZ", nullptr, large_bytes, &item) == AG4_LIMIT_EXCEEDED);
    CHECK(ag4_replace_item_text(h.file, title, large.c_str(), nullptr) == AG4_LIMIT_EXCEEDED);
    CHECK(ag4_append_item_text(h.file, title, large.c_str(), nullptr) == AG4_LIMIT_EXCEEDED);
    CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, large.c_str(), nullptr) == AG4_LIMIT_EXCEEDED);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
}

TEST_CASE("tag edit: item_id may be NULL in the set calls", "[tag-edit]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const int64_t v1 = tag_of_type(h, AG4_TAG_ID3V1);
    REQUIRE(ag4_set_item_text(h.file, tag, "TXXX", "d", nullptr, "text", nullptr, nullptr) == AG4_OK);
    REQUIRE(put_bytes(h, tag, "PRIV", nullptr, zero_separated({"me", "a"}), nullptr) == AG4_OK);
    REQUIRE(put_bytes(h, tag, "PRIV", nullptr, zero_separated({"me", "a"}), nullptr) == AG4_OK);   // nothing changes: no ID to give either
    REQUIRE(put_bytes(h, tag, "XYZZ", nullptr, body_of("x"), nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, v1, "TITLE", nullptr, nullptr, "New", nullptr, nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h)));
    const int64_t after = tag_of_type(h, AG4_TAG_ID3V2_3);
    CHECK(items_named(h, after, "TXXX").size() == 1);
    CHECK(items_named(h, after, "PRIV").size() == 1);
    CHECK(items_named(h, after, "XYZZ").size() == 1);
}

TEST_CASE("tag edit: ID3v1: a replace by ID after a field removal writes the slot (owner, 2026-11-05)", "[tag-edit]") {
    Disk d(wc::mb::cat({wc::audio_10000(), wc::id3v1_tag("Old", "Old artist")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V1);
    const int64_t title = items_named(h, tag, "TITLE").at(0);
    REQUIRE(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    REQUIRE(ag4_replace_item_text(h.file, title, "New", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "New");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_ARTIST) == "Old artist");
}

TEST_CASE("tag edit: ID3v1: a stale continuation of TAG+ together with a real refusal: the save is refused and names the refusal", "[tag-edit]") {
    Bytes plus(227, std::byte{0});
    const std::string head = "TAG+";
    for (size_t i = 0; i < head.size(); ++i) plus[i] = static_cast<std::byte>(head[i]);
    for (size_t i = 0; i < 10; ++i) plus[4 + i] = static_cast<std::byte>('z');   // a continuation of the title
    Bytes v1 = wc::id3v1_tag("Old", "Old", 0);                                   // no track: a 30-byte comment
    const std::string full(30, 'c');
    std::transform(full.begin(), full.end(), v1.begin() + 97, [](char c) { return static_cast<std::byte>(c); });
    const Bytes original = wc::mb::cat({wc::audio_10000(), plus, v1});
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V1);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, std::string(30, 'x').c_str(), nullptr) == AG4_OK);   // clears the continuation: an info
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TRACK, "5", nullptr) == AG4_OK);                            // would cut the comment: a refusal
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_VALUE_NOT_REPRESENTABLE);
    REQUIRE(e != nullptr);
    int32_t needed = 0;
    REQUIRE(ag4_error_message(e, nullptr, 0, &needed) == AG4_OK);
    std::string message(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_error_message(e, message.data(), needed, &needed) == AG4_OK);
    ag4_error_free(e);
    CHECK(message.find("enhanced tag") == std::string::npos);
    CHECK(d.contents() == original);
}

TEST_CASE("tag edit property: two tags named in one save, one growing past its padding: what is not named keeps its bytes (200 runs, fixed seed)", "[tag-edit][property]") {
    constexpr unsigned kSeed = 20261105;
    std::mt19937 rng(kSeed);
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    for (int run = 0; run < 200; ++run) {
        const int version = pick(2) == 0 ? 3 : 4;
        const Bytes v2 = wc::id3v2_tag(128 + pick(3) * 32, "Old title", "Old artist", version);
        const Bytes ape = wc::ape_tag("Title", "Ape title");
        const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
        const Bytes audio = wc::audio_10000();
        Disk d(wc::mb::cat({v2, audio, ape, v1}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int32_t v2_type = type_of_version(version);
        const unsigned pair = pick(3);               // ID3v2 and ID3v1, ID3v2 and APE, APE and ID3v1
        const bool grows = pick(2) == 0;
        const std::string title = grows ? std::string(300 + pick(2000), 't') : "v" + std::to_string(pick(100000));
        const std::string v1_title = "n" + std::to_string(pick(100000));
        INFO("seed " << kSeed << " run " << run << " version " << version << " pair " << pair << " grows " << grows);
        if (pair != 2) REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, v2_type), AG4_FIELD_TITLE, title.c_str(), nullptr) == AG4_OK);
        if (pair != 1) REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, v1_title.c_str(), nullptr) == AG4_OK);
        if (pair != 0) REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_APE2), nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        const Bytes after = d.contents();
        CHECK(audio_bytes(h, after) == audio);
        // the frame not named stays, the fields are as asked
        const int64_t now_v2 = tag_of_type(h, v2_type);
        CHECK(tag_field(h, now_v2, AG4_FIELD_ARTIST) == "Old artist");
        CHECK(tag_field(h, now_v2, AG4_FIELD_TITLE) == (pair != 2 ? title : std::string("Old title")));
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == (pair != 1 ? v1_title : std::string("V1 title")));
        // the tags not named: their bytes
        if (pair == 2) CHECK(bytes_of_tag_of_kind(h, after, AG4_TAG_ID3V2_3) == v2);
        if (pair == 1) CHECK(bytes_of_tag_of_kind(h, after, AG4_TAG_ID3V1) == v1);
        if (pair == 0) CHECK(bytes_of_tag_of_kind(h, after, AG4_TAG_APE2) == ape);
        else CHECK(tag_of_type(h, AG4_TAG_APE2) == 0);
        // the file behind the ID3v2 tag: nothing but what the list says
        if (pair != 2 && grows) CHECK(info_of(h, now_v2).length > static_cast<int64_t>(v2.size()));
        const Bytes expected_end = pair == 0 ? wc::mb::cat({audio, ape}) : audio;
        const int64_t v2_end = info_of(h, now_v2).offset + info_of(h, now_v2).length;
        CHECK(part(after, static_cast<size_t>(v2_end), expected_end.size()) == expected_end);
        CHECK(after.size() == static_cast<size_t>(v2_end) + expected_end.size() + 128);
    }
}

// ---- the re-review: a change that names a frame the rewriting drops is an alteration; the limit of the inflating; PRIV

namespace {

const uint16_t kAlter3 = 0x8000, kEncrypted3 = 0x0040;

// [TPE1, TIT2 encrypted with the tag alter preservation flag]: opaque, so the rewriting discards it.
Bytes file_with_dropped_title(bool with_artist = true) {
    const Bytes title = fb::frame("TIT2", cat_all({fb::b({0x2A}), body_of("secret")}), kAlter3 | kEncrypted3, 3);
    return cat_all({fb::tag_bytes(3, 0, with_artist ? cat_all({latin1_text_frame("TPE1", "Artist", 3), title}) : title, 512), wc::audio_10000()});
}

}  // namespace

TEST_CASE("tag edit: ag4_remove_item of an unknown frame with the tag alter preservation flag writes the tag without it (R1a)", "[tag-edit]") {
    for (const int version : {3, 4}) {
        INFO("v2." << version);
        const Bytes alter = fb::frame("XYZZ", body_of("unknown"), version == 3 ? 0x8000 : 0x4000, version);
        Disk d(cat_all({fb::tag_bytes(version, 0, cat_all({latin1_text_frame("TIT2", "Old", version), alter}), 512), wc::audio_10000()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, type_of_version(version));
        REQUIRE(ag4_remove_item(h.file, items_named(h, tag, "XYZZ").at(0), nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        ag4_error* e = nullptr;
        CHECK(saved(ag4_save_changes(h.file, nullptr, &r, &e)));
        ag4_error_free(e);
        CHECK(r.strategy != AG4_SAVE_NONE);
        CHECK(messages_of(h).find("already gone") == std::string::npos);
        CHECK(messages_of(h).find("tag alter preservation") != std::string::npos);   // rule 7
        const int64_t now = tag_of_type(h, type_of_version(version));
        CHECK(items_named(h, now, "XYZZ").empty());
        CHECK(tag_field(h, now, AG4_FIELD_TITLE) == "Old");
        CHECK_FALSE(holds(d.contents(), body_of("unknown")));
    }
}

TEST_CASE("tag edit: a set by identity on a frame the rewriting drops, then ag4_remove_item of the ID it gave: the frame goes (N6)", "[tag-edit]") {
    const auto check_gone = [](Disk& d, Handle& h, int64_t item, int64_t in_file, const Bytes& old_content) {
        CHECK(item == in_file);
        REQUIRE(ag4_remove_item(h.file, item, nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        ag4_error* e = nullptr;
        CHECK(saved(ag4_save_changes(h.file, nullptr, &r, &e)));
        ag4_error_free(e);
        CHECK(r.strategy != AG4_SAVE_NONE);
        CHECK_FALSE(holds(d.contents(), old_content));
    };
    SECTION("text") {
        Disk d(file_with_dropped_title());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        const int64_t in_file = items_named(h, tag, "TIT2").at(0);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, "TIT2", nullptr, nullptr, "x", &item, nullptr) == AG4_OK);
        check_gone(d, h, item, in_file, body_of("secret"));
        CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "TIT2").empty());
    }
    SECTION("bytes") {
        Disk d(cat_all({fb::tag_bytes(3, 0, cat_all({latin1_text_frame("TPE1", "Artist", 3), fb::frame("MCDI", body_of("old-toc"), kAlter3, 3)}), 512), wc::audio_10000()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        const int64_t in_file = items_named(h, tag, "MCDI").at(0);
        int64_t item = 0;
        REQUIRE(put_bytes(h, tag, "MCDI", nullptr, body_of("new-toc"), &item) == AG4_OK);
        check_gone(d, h, item, in_file, body_of("old-toc"));
        CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "MCDI").empty());
    }
}

TEST_CASE("tag edit: ag4_remove_item of such a frame that is the last one: the tag goes (R1b, N2)", "[tag-edit]") {
    const Bytes audio = wc::audio_10000();
    Disk d(cat_all({fb::tag_bytes(3, 0, fb::frame("XYZZ", body_of("unknown"), kAlter3, 3), 512), audio}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_item(h.file, items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), "XYZZ").at(0), nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h)));
    CHECK(messages_of(h).find("already gone") == std::string::npos);
    CHECK(messages_of(h).find("holds no frame") != std::string::npos);
    CHECK(d.contents() == audio);
    CHECK(tag_ids(h).empty());
}

TEST_CASE("tag edit: ag4_remove_item of a v2.2 frame without an equivalent writes the tag without it (R2)", "[tag-edit]") {
    Disk d(cat_all({fb::tag_bytes(2, 0, cat_all({latin1_text_frame("TT2", "Old", 2), fb::frame22("XYZ", body_of("no equivalent"))}), 512), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_remove_item(h.file, items_named(h, tag_of_type(h, AG4_TAG_ID3V2_2), "XYZ").at(0), nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h)));
    CHECK(messages_of(h).find("already gone") == std::string::npos);
    CHECK(messages_of(h).find("converted") != std::string::npos);   // rule 7
    CHECK_FALSE(holds(d.contents(), body_of("no equivalent")));
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "Old");
}

TEST_CASE("tag edit: a replace or a further value on a frame the rewriting discards is refused at the save, and nothing is written (R3, rule 2)", "[tag-edit]") {
    SECTION("replace, alone and together with a real change") {
        for (const bool with_real_change : {false, true}) {
            INFO("with a real change " << with_real_change);
            const Bytes file = file_with_dropped_title();
            Disk d(file);
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
            REQUIRE(ag4_replace_item_text(h.file, items_named(h, tag, "TIT2").at(0), "New", nullptr) == AG4_OK);
            if (with_real_change) REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_ARTIST, "Other", nullptr) == AG4_OK);
            ag4_error* e = nullptr;
            CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_UNSUPPORTED);
            REQUIRE(e != nullptr);
            int32_t needed = 0;
            REQUIRE(ag4_error_message(e, nullptr, 0, &needed) == AG4_OK);
            std::string message(static_cast<size_t>(needed), '\0');
            REQUIRE(ag4_error_message(e, message.data(), needed, &needed) == AG4_OK);
            ag4_error_free(e);
            CHECK(message.find("TIT2") != std::string::npos);
            CHECK(message.find("tag alter preservation") != std::string::npos);
            CHECK(d.contents() == file);
            int32_t changed = 0;
            REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
            CHECK(changed == 1);
        }
    }
    SECTION("a further value on a v2.2 frame v2.4 does not have") {
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_ID3V2_VERSION, 4, nullptr) == AG4_OK);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.config = config;
        const Bytes file = cat_all({fb::tag_bytes(2, 0, cat_all({latin1_text_frame("TT2", "Old", 2), latin1_text_frame("TDA", "0101", 2)}), 512), wc::audio_10000()});
        Disk d(file);
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        ag4_config_free(config);
        REQUIRE(ag4_append_item_text(h.file, items_named(h, tag_of_type(h, AG4_TAG_ID3V2_2), "TDA").at(0), "0202", nullptr) == AG4_OK);
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_UNSUPPORTED);
        CHECK(d.contents() == file);
    }
    SECTION("a set by identity makes the value a new frame: it is written exactly") {
        Disk d(file_with_dropped_title());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "New");
        CHECK_FALSE(holds(d.contents(), body_of("secret")));
    }
}

TEST_CASE("tag edit: the removal of a field whose frame the rewriting discards is an alteration; a field that names nothing still copies the tag (R4)", "[tag-edit]") {
    SECTION("the frame goes, with rule 7") {
        Disk d(file_with_dropped_title());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        ag4_error* e = nullptr;
        CHECK(ag4_save_changes(h.file, nullptr, &r, &e) == AG4_OK_WITH_WARNINGS);
        ag4_error_free(e);
        CHECK(r.strategy != AG4_SAVE_NONE);
        CHECK(messages_of(h).find("tag alter preservation") != std::string::npos);
        CHECK_FALSE(holds(d.contents(), body_of("secret")));
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_ARTIST) == "Artist");
    }
    SECTION("the last frame: the tag goes") {
        Disk d(file_with_dropped_title(false));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK(d.contents() == wc::audio_10000());
    }
    SECTION("a track held by such a frame") {
        Disk d(cat_all({fb::tag_bytes(3, 0, cat_all({latin1_text_frame("TIT2", "Old", 3), fb::frame("TRCK", cat_all({fb::b({0x2A}), body_of("secret")}), kAlter3 | kEncrypted3, 3)}), 512), wc::audio_10000()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TRACK, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK_FALSE(holds(d.contents(), body_of("secret")));
    }
    SECTION("the removal of another, absent field names nothing") {
        check_no_effect(file_with_dropped_title(false), AG4_TAG_ID3V2_3);   // check_no_effect removes Artist, which this file does not hold
    }
}

TEST_CASE("tag edit: a COMM or USLT that cannot be decoded is named by no field of the calls per tag", "[tag-edit]") {
    const auto [key, field] = GENERATE(std::pair<const char*, int32_t>{"COMM", AG4_FIELD_COMMENT}, std::pair<const char*, int32_t>{"USLT", AG4_FIELD_LYRICS});
    INFO(key);
    const auto file_with = [&, k = key](uint16_t flags) { return cat_all({fb::tag_bytes(3, 0, cat_all({latin1_text_frame("TIT2", "Old", 3), fb::frame(k, cat_all({fb::b({0x2A}), body_of("secret")}), flags, 3)}), 512), wc::audio_10000()}); };

    SECTION("the removal of the field leaves it and writes nothing, and says so") {
        for (const uint16_t flags : {kEncrypted3, static_cast<uint16_t>(kAlter3 | kEncrypted3)}) {
            INFO(flags);
            const Bytes original = file_with(flags);
            Disk d(original);
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), field, nullptr) == AG4_OK);
            ag4_save_report r = fresh_report();
            ag4_error* e = nullptr;
            const ag4_status st = ag4_save_changes(h.file, nullptr, &r, &e);
            ag4_error_free(e);
            CHECK(saved(st));
            CHECK(r.strategy == AG4_SAVE_NONE);
            CHECK(d.contents() == original);
            if (flags == kEncrypted3) CHECK(messages_of(h).find("does not name it") != std::string::npos);
        }
    }
    SECTION("a set of the field makes a further frame; the frame stays") {
        Disk d(file_with(kEncrypted3));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), field, "New", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK(holds(d.contents(), body_of("secret")));
        CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key).size() == 2);
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), field) == "New");
    }
    SECTION("with the tag alter preservation flag a real change discards it, as rule 7 says") {
        Disk d(file_with(kAlter3 | kEncrypted3));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), field, "New", nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        ag4_error* e = nullptr;
        CHECK(ag4_save_changes(h.file, nullptr, &r, &e) == AG4_OK_WITH_WARNINGS);
        ag4_error_free(e);
        CHECK(messages_of(h).find("tag alter preservation") != std::string::npos);
        CHECK_FALSE(holds(d.contents(), body_of("secret")));
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), field) == "New");
    }
    SECTION("ag4_remove_item removes it") {
        Disk d(file_with(kEncrypted3));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_item(h.file, items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key).at(0), nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK_FALSE(holds(d.contents(), body_of("secret")));
    }
    SECTION("once a change has written it, the field names it") {
        Disk d(file_with(kEncrypted3));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        REQUIRE(ag4_replace_item_text(h.file, items_named(h, tag, key).at(0), "First", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag, field, "New", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "Other", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK_FALSE(holds(d.contents(), body_of("secret")));
        CHECK(items_named(h, tag_of_type(h, AG4_TAG_ID3V2_3), key).size() == 1);
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), field) == "New");
    }
    SECTION("ag4_set_field is not changed: it still takes the frame for one without a description (step 6)") {
        Disk d(file_with(kEncrypted3));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, field, "New", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK_FALSE(holds(d.contents(), body_of("secret")));
    }
}

TEST_CASE("tag edit: bytes: the inflated bytes of one call stay within MaxDecompressedPerTag: past it a compressed frame matches nothing (N2)", "[tag-edit]") {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_DECOMPRESSED_PER_TAG, 2048, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    const auto frame_of = [](const std::string& descriptor) {   // each inflates to about 1,560 bytes: one fits the limit, two do not
        const Bytes head = cat_all({fb::b({0}), body_of("eng"), fb::b({2, 1}), body_of(descriptor)});
        return fb::frame("SYLT", cat_all({fb::be32(1560), fb::zlib_of_zeros(head, 6)}), 0x0080, 3);
    };
    Disk d(cat_all({fb::tag_bytes(3, 0, cat_all({frame_of("a"), frame_of("b")}), 512), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path, &o) == AG4_OK);
    ag4_config_free(config);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<int64_t> in_file = items_named(h, tag, "SYLT");
    REQUIRE(in_file.size() == 2);
    int64_t item = 0;
    REQUIRE(put_bytes(h, tag, "SYLT", nullptr, sylt_body("eng", "b", "new"), &item) == AG4_OK);   // the first frame took the limit
    CHECK(item != in_file.at(1));
    REQUIRE(put_bytes(h, tag, "SYLT", nullptr, sylt_body("eng", "a", "new"), &item) == AG4_OK);   // per call: the next call starts again
    CHECK(item == in_file.at(0));
}

TEST_CASE("tag edit: bytes: a failed inflating uses up the limit of the call: a good compressed frame behind it matches nothing (N2)", "[tag-edit]") {
    const auto frame_of = [](const std::string& descriptor, bool damaged) {
        const Bytes head = cat_all({fb::b({0}), body_of("eng"), fb::b({2, 1}), body_of(descriptor)});
        Bytes stream = fb::zlib_of_zeros(head, 6);
        if (damaged) stream.back() ^= std::byte{0xFF};   // the Adler-32 of the stream
        return fb::frame("SYLT", cat_all({fb::be32(1560), stream}), 0x0080, 3);
    };
    Disk d(cat_all({fb::tag_bytes(3, 0, cat_all({frame_of("a", true), frame_of("b", false)}), 512), wc::audio_10000()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<int64_t> in_file = items_named(h, tag, "SYLT");
    REQUIRE(in_file.size() == 2);
    int64_t item = 0;
    REQUIRE(put_bytes(h, tag, "SYLT", nullptr, sylt_body("eng", "b", "new"), &item) == AG4_OK);
    CHECK(item != in_file.at(0));
    CHECK(item != in_file.at(1));
}

TEST_CASE("tag edit: bytes: PRIV: a description that contradicts the owner, and bytes without its terminator, are refused (N3, N5)", "[tag-edit]") {
    Disk d(id3v2_3_with({{"PRIV", zero_separated({"me", "data"})}}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t item = 0;
    CHECK(put_bytes(h, tag, "PRIV", "contradiction", zero_separated({"me", "data"}), &item) == AG4_INVALID_ARGUMENT);
    CHECK(put_bytes(h, tag, "PRIV", "contradiction", zero_separated({"me", "other"}), &item) == AG4_INVALID_ARGUMENT);
    CHECK(put_bytes(h, tag, "PRIV", nullptr, body_of("no terminator"), &item) == AG4_INVALID_ARGUMENT);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    REQUIRE(put_bytes(h, tag, "PRIV", "me", zero_separated({"me", "data"}), &item) == AG4_OK);   // an agreeing description
    CHECK(item == items_named(h, tag, "PRIV").at(0));
}

// ---- APE tags in MPEG audio files: the calls (plan 2026-11-06-ape-in-mpeg, task 4)

namespace {

Bytes le32_bytes(uint32_t v) {
    Bytes b;
    wc::put_le32(b, v);
    return b;
}

// A block of an APE tag: the header or the footer.
Bytes ape_block(uint32_t version, uint32_t size, uint32_t count, uint32_t flags) {
    Bytes b = wc::mb::text("APETAGEX");
    for (const uint32_t v : {version, size, count, flags}) wc::put_le32(b, v);
    b.resize(32, std::byte{0});
    return b;
}

Bytes ape_item(const std::string& key, const std::string& value, uint32_t flags = 0) {
    Bytes b = wc::mb::cat({le32_bytes(static_cast<uint32_t>(value.size())), le32_bytes(flags), wc::mb::text(key)});
    b.push_back(std::byte{0});
    wc::mb::append(b, wc::mb::text(value));
    return b;
}

// An APE tag of one text item with a footer only, in the version asked for (1000: APE 1.0, no flags).
Bytes ape_tag_version(uint32_t version, const std::string& key, const std::string& value) {
    const Bytes item = ape_item(key, value);
    return wc::mb::cat({item, ape_block(version, static_cast<uint32_t>(item.size() + 32), 1, 0)});
}

// An APE v2 tag with header and footer.
Bytes ape_tag_with_header(const std::string& key, const std::string& value) {
    const Bytes item = ape_item(key, value);
    const uint32_t size = static_cast<uint32_t>(item.size() + 32);
    return wc::mb::cat({ape_block(2000, size, 1, 0xA0000000u), item, ape_block(2000, size, 1, 0x80000000u)});
}

ag4_tag_info tag_info_of(const Handle& h, int64_t id) {
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
    return info;
}

std::string message_of(ag4_error* e) {
    REQUIRE(e != nullptr);
    int32_t needed = 0;
    REQUIRE(ag4_error_message(e, nullptr, 0, &needed) == AG4_OK);
    std::string message(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_error_message(e, message.data(), needed, &needed) == AG4_OK);
    ag4_error_free(e);
    while (!message.empty() && message.back() == '\0') message.pop_back();
    return message;
}

}  // namespace

TEST_CASE("tag edit: APE: a title set in the APE tag changes that tag alone, at its old offset", "[tag-edit][ape]") {
    const Bytes id3v2 = wc::id3v2_tag(4096, "V2 title", "V2 artist");
    const Bytes audio = wc::audio_10000();
    const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
    Disk d(all_tags_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    const int64_t old_offset = tag_info_of(h, ape).offset;
    REQUIRE(ag4_set_tag_field(h.file, ape, AG4_FIELD_TITLE, "New title", nullptr) == AG4_OK);
    CHECK(d.contents() == all_tags_file());   // nothing happens before the save
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const Bytes after = d.contents();
    CHECK(after == wc::mb::cat({id3v2, audio, wc::ape_tag("Title", "New title"), v1}));
    CHECK(part(after, 0, id3v2.size() + audio.size()) == wc::mb::cat({id3v2, audio}));
    CHECK(tag_info_of(h, tag_of_type(h, AG4_TAG_APE2)).offset == old_offset);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_TITLE) == "New title");
    CHECK(item_ids(h, tag_of_type(h, AG4_TAG_APE2)).size() == 1);
    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(tag_field(again, tag_of_type(again, AG4_TAG_APE2), AG4_FIELD_TITLE) == "New title");
    CHECK(tag_field(again, tag_of_type(again, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "V2 title");
}

TEST_CASE("tag edit: APE: a new APE tag stands in front of the ID3v1 tag with header and footer; what cannot be created is refused", "[tag-edit][ape]") {
    const Bytes id3v2 = wc::id3v2_tag(4096, "V2 title", "V2 artist");
    const Bytes audio = wc::audio_10000();
    const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
    {
        Disk d(id3v2_id3v1_file());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t id = 0, other = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_APE2, &id, nullptr) == AG4_OK);
        CHECK(id != 0);
        CHECK(ag4_add_tag(h.file, AG4_TAG_APE1, &other, nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_add_tag(h.file, AG4_TAG_APE2, &other, nullptr) == AG4_UNSUPPORTED);   // a second new one
        REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_ARTIST, "New", nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        const Bytes c = d.contents();
        const size_t ape_size = 32 + (4 + 4 + 6 + 1 + 3) + 32;   // header, the item Artist, footer
        REQUIRE(c.size() == id3v2.size() + audio.size() + ape_size + 128);
        CHECK(part(c, 0, id3v2.size() + audio.size()) == wc::mb::cat({id3v2, audio}));
        const size_t at = id3v2.size() + audio.size();
        CHECK(part(c, at, 8) == wc::mb::text("APETAGEX"));
        CHECK(part(c, at + ape_size - 32, 8) == wc::mb::text("APETAGEX"));
        CHECK(part(c, at + ape_size, 128) == v1);
        const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
        REQUIRE(ape != 0);
        const ag4_tag_info info = tag_info_of(h, ape);
        CHECK(info.offset == static_cast<int64_t>(at));
        CHECK(info.length == static_cast<int64_t>(ape_size));
        CHECK(tag_field(h, ape, AG4_FIELD_ARTIST) == "New");
        Handle again;
        REQUIRE(open(again, d.path) == AG4_OK);
        CHECK(tag_field(again, tag_of_type(again, AG4_TAG_APE2), AG4_FIELD_ARTIST) == "New");
    }
    {   // a file that holds an APE tag: a second one is refused until that one is removed
        Disk d(all_tags_file());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t id = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_APE2, &id, nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_add_tag(h.file, AG4_TAG_APE1, &id, nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_APE2), nullptr) == AG4_OK);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_APE2, &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "Fresh", nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_TITLE) == "Fresh");
    }
    {   // a damaged APE tag is a tag of the model: a second one is refused too
        Bytes broken = wc::ape_tag("Title", "Ape title");
        broken[0] = std::byte{0xFF};
        broken[1] = std::byte{0xFF};
        Disk d(wc::mb::cat({wc::audio_10000(), broken}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t id = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_APE2, &id, nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_add_tag(h.file, AG4_TAG_APE1, &id, nullptr) == AG4_UNSUPPORTED);
    }
}

TEST_CASE("tag edit: APE: an item has no description and no language, a valid key", "[tag-edit][ape]") {
    Disk d(all_tags_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    int64_t item = 0;
    ag4_error* e = nullptr;
    CHECK(ag4_set_item_text(h.file, ape, "Artist", "desc", nullptr, "x", &item, &e) == AG4_INVALID_ARGUMENT);
    CHECK(message_of(e) == "an item of an APE tag has no description and no language");
    CHECK(ag4_set_item_text(h.file, ape, "Artist", nullptr, "eng", "x", &item, nullptr) == AG4_INVALID_ARGUMENT);
    e = nullptr;
    CHECK(ag4_set_item_text(h.file, ape, "A", nullptr, nullptr, "x", &item, &e) == AG4_INVALID_ARGUMENT);
    CHECK(message_of(e) == "\"A\" is no APE key: 2 to 255 characters from 0x20 to 0x7E, not ID3, TAG, OggS or MP+");
    CHECK(ag4_set_item_text(h.file, ape, "TAG", nullptr, nullptr, "x", &item, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_item_text(h.file, ape, "Ke\xC3\xA4y", nullptr, nullptr, "x", &item, nullptr) == AG4_INVALID_ARGUMENT);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);   // every refusal left the handle without a change
}

TEST_CASE("tag edit: APE: a set by a key of another case changes the item and keeps its key", "[tag-edit][ape]") {
    Disk d(all_tags_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    const int64_t title = items_named(h, ape, "Title").at(0);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, ape, "title", nullptr, nullptr, "Changed", &item, nullptr) == AG4_OK);
    CHECK(item == title);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const int64_t after = tag_of_type(h, AG4_TAG_APE2);
    const std::vector<int64_t> items = item_ids(h, after);
    REQUIRE(items.size() == 1);
    CHECK(item_string(h, items[0], AG4_ITEM_KEY) == "Title");
    CHECK(item_text(h, items[0], 0) == "Changed");
}

TEST_CASE("tag edit: APE: text and bytes on one key refuse each other, a picture has its own calls, zero bytes are no value", "[tag-edit][ape]") {
    Disk d(all_tags_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    const uint8_t data[3] = {1, 2, 3};
    int64_t item = 0;
    REQUIRE(ag4_set_item_bytes(h.file, ape, "Data", nullptr, data, 3, &item, nullptr) == AG4_OK);
    ag4_error* e = nullptr;
    CHECK(ag4_set_item_text(h.file, ape, "Data", nullptr, nullptr, "x", nullptr, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e) == "the item Data is binary: use ag4_set_item_bytes");
    int64_t again = 0;
    CHECK(ag4_set_item_bytes(h.file, ape, "data", nullptr, data, 3, &again, nullptr) == AG4_OK);   // bytes again: the same item
    CHECK(again == item);
    e = nullptr;
    CHECK(ag4_set_item_bytes(h.file, ape, "Title", nullptr, data, 3, nullptr, &e) == AG4_UNSUPPORTED);   // a text item of the file
    CHECK(message_of(e) == "the item Title is a text: use ag4_set_item_text");
    // a text item this set created is a text
    REQUIRE(ag4_set_item_text(h.file, ape, "Note", nullptr, nullptr, "n", nullptr, nullptr) == AG4_OK);
    CHECK(ag4_set_item_bytes(h.file, ape, "NOTE", nullptr, data, 3, nullptr, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const int64_t after = tag_of_type(h, AG4_TAG_APE2);
    CHECK(items_named(h, after, "Data").size() == 1);
    // the binary item that is in the file now is a binary: a text call is refused
    CHECK(ag4_set_item_text(h.file, after, "Data", nullptr, nullptr, "x", nullptr, nullptr) == AG4_UNSUPPORTED);
}

TEST_CASE("tag edit: APE: a further value on a text item is read back as a list", "[tag-edit][ape]") {
    Disk d(wc::mb::cat({wc::audio_10000(), wc::ape_tag("Artist", "First")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    const int64_t artist = items_named(h, ape, "Artist").at(0);
    REQUIRE(ag4_append_item_text(h.file, artist, "Second", nullptr) == AG4_OK);
    CHECK(ag4_append_item_text(h.file, artist, "", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const int64_t after = tag_of_type(h, AG4_TAG_APE2);
    int32_t n = 0;
    REQUIRE(ag4_get_tag_field_count(h.file, after, AG4_FIELD_ARTIST, &n, nullptr) == AG4_OK);
    CHECK(n == 2);
    const int64_t item = items_named(h, after, "Artist").at(0);
    CHECK(item_text(h, item, 0) == "First");
    CHECK(item_text(h, item, 1) == "Second");
    // a replace takes the whole item
    REQUIRE(ag4_replace_item_text(h.file, item, "Only", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_ARTIST) == "Only");
}

TEST_CASE("tag edit: APE: a binary item takes no text change, any item can be removed", "[tag-edit][ape]") {
    const Bytes audio = wc::audio_10000();
    const Bytes binary = ape_item("Data", std::string("\x01\x02\x03", 3), 2);   // type 1: binary
    const Bytes title = ape_item("Title", "T");
    const Bytes body = wc::mb::cat({title, binary});
    Disk d(wc::mb::cat({audio, body, ape_block(2000, static_cast<uint32_t>(body.size() + 32), 2, 0)}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    const int64_t data = items_named(h, ape, "Data").at(0);
    CHECK(ag4_append_item_text(h.file, data, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_replace_item_text(h.file, data, "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_item(h.file, data, nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == wc::mb::cat({audio, wc::ape_tag("Title", "T")}));
}

TEST_CASE("tag edit: APE: the only item removed removes the tag, with an info", "[tag-edit][ape]") {
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, wc::ape_tag("Title", "Ape title")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    REQUIRE(ag4_remove_item(h.file, item_ids(h, ape).at(0), nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
    CHECK(r.info_count >= 1);
    CHECK(d.contents() == audio);
    CHECK(tag_of_type(h, AG4_TAG_APE2) == 0);
}

TEST_CASE("tag edit: APE: the rating is written as it is given; a total with a slash is refused at the call", "[tag-edit][ape][rating]") {
    Disk d(all_tags_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    CHECK(ag4_set_tag_field(h.file, ape, AG4_FIELD_TRACK_TOTAL, "1/2", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_tag_field(h.file, ape, AG4_FIELD_NONE, "x", nullptr) == AG4_INVALID_ARGUMENT);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    const auto rating = [&] {
        char buf[64];
        int32_t needed = 0;
        return ag4_get_field(h.file, AG4_FIELD_RATING, buf, sizeof buf, &needed, nullptr) == AG4_OK ? std::string(buf) : std::string("<none>");
    };
    REQUIRE(ag4_set_tag_field(h.file, ape, AG4_FIELD_RATING, "3.5", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(rating() == "3.5");
    REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_RATING, nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(rating() == "<none>");
}

TEST_CASE("tag edit: APE: a damaged APE tag cannot be changed, only removed", "[tag-edit][ape]") {
    Bytes ape = wc::ape_tag("Title", "Ape title");
    ape[0] = std::byte{0xFF};
    ape[1] = std::byte{0xFF};
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, ape}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t id = tag_of_type(h, AG4_TAG_APE2);
    REQUIRE(id != 0);
    CHECK(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_tag_field(h.file, id, AG4_FIELD_TITLE, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_item_text(h.file, id, "Title", nullptr, nullptr, "x", nullptr, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_tag(h.file, id, nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == audio);
}

namespace {

// The call options with WriteStrategy InPlaceOnly.
struct InPlaceOnly {
    ag4_config* config = nullptr;
    ag4_call_options call{};
    InPlaceOnly() {
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY, nullptr) == AG4_OK);
        call.struct_size = sizeof call;
        call.config = config;
    }
    ~InPlaceOnly() { ag4_config_free(config); }
    InPlaceOnly(const InPlaceOnly&) = delete;
    InPlaceOnly& operator=(const InPlaceOnly&) = delete;
};

}  // namespace

TEST_CASE("tag edit: APE: a tag at the start of the file takes every call, and is rewritten where it stands (A4)", "[tag-edit][ape][ape-start]") {
    const Bytes audio = wc::audio_10000();
    const Bytes original = wc::mb::cat({ape_tag_with_header("Title", "Start"), audio});
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t id = tag_of_type(h, AG4_TAG_APE2);
    REQUIRE(id != 0);
    REQUIRE(tag_info_of(h, id).position == AG4_TAG_POSITION_START);
    const auto items = [](std::initializer_list<Bytes> all) {
        const Bytes body = wc::mb::cat(all);
        const uint32_t size = static_cast<uint32_t>(body.size() + 32), count = static_cast<uint32_t>(all.size());
        return wc::mb::cat({ape_block(2000, size, count, 0xA0000000u), body, ape_block(2000, size, count, 0x80000000u)});
    };
    SECTION("a value of the same length is written in place") {
        REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "START", nullptr) == AG4_OK);
        InPlaceOnly only;
        ag4_save_report r{};
        r.struct_size = sizeof r;
        REQUIRE(ag4_save_changes(h.file, &only.call, &r, nullptr) == AG4_OK);
        CHECK(r.strategy == AG4_SAVE_IN_PLACE);
        CHECK(d.contents() == wc::mb::cat({ape_tag_with_header("Title", "START"), audio}));
    }
    SECTION("a value of another length needs a rebuild: InPlaceOnly refuses it, and nothing is written") {
        REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "longer than before", nullptr) == AG4_OK);
        InPlaceOnly only;
        CHECK(ag4_save_changes(h.file, &only.call, nullptr, nullptr) == AG4_UNSUPPORTED);
        CHECK(d.contents() == original);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        CHECK(d.contents() == wc::mb::cat({ape_tag_with_header("Title", "longer than before"), audio}));
    }
    SECTION("the item calls") {
        const int64_t title = item_ids(h, id).at(0);
        REQUIRE(ag4_replace_item_text(h.file, title, "a", nullptr) == AG4_OK);
        REQUIRE(ag4_append_item_text(h.file, title, "b", nullptr) == AG4_OK);
        int64_t mood = 0;
        REQUIRE(ag4_set_item_text(h.file, id, "Mood", nullptr, nullptr, "calm", &mood, nullptr) == AG4_OK);
        const uint8_t data[2] = {0, 7};
        REQUIRE(ag4_set_item_bytes(h.file, id, "Data", nullptr, data, 2, nullptr, nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        CHECK(d.contents() == wc::mb::cat({items({ape_item("Title", std::string("a\0b", 3)), ape_item("Mood", "calm"), ape_item("Data", std::string("\0\7", 2), 2)}), audio}));
    }
    SECTION("the last item goes: the tag is not written") {
        REQUIRE(ag4_remove_item(h.file, item_ids(h, id).at(0), nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        CHECK(d.contents() == audio);
    }
    SECTION("beside a general field: the field goes to the ID3v2 tag, the call to the tag it names") {
        REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "per tag", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_ALBUM, "Album", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        const int64_t v2 = tag_of_kind(back, AG4_TAG_ID3V2_3);
        REQUIRE(v2 != 0);
        CHECK(tag_field(back, v2, AG4_FIELD_ALBUM) == "Album");
        CHECK(tag_field(back, tag_of_type(back, AG4_TAG_APE2), AG4_FIELD_TITLE) == "per tag");
    }
    SECTION("the removal") {
        REQUIRE(ag4_remove_tag(h.file, id, nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        CHECK(d.contents() == audio);
    }
}

TEST_CASE("tag edit: APE: a v1 tag keeps its version, takes ASCII, and no binary item (A4)", "[tag-edit][ape]") {
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, ape_tag_version(1000, "Title", "Old")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE1);
    REQUIRE(ape != 0);
    CHECK(ag4_set_tag_field(h.file, ape, AG4_FIELD_TITLE, "\xC3\x84", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_item_text(h.file, ape, "Title", nullptr, nullptr, "\xC3\x84", nullptr, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    const uint8_t data[1] = {1};
    CHECK(ag4_set_item_bytes(h.file, ape, "Data", nullptr, data, 1, nullptr, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_set_tag_field(h.file, ape, AG4_FIELD_TITLE, "Abc", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == wc::mb::cat({audio, ape_tag_version(1000, "Title", "Abc")}));
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_APE1), AG4_FIELD_TITLE) == "Abc");
}

TEST_CASE("tag edit: APE: a new v1 tag has no header and stands in front of Lyrics3 and ID3v1 (A9)", "[ape1][tag-edit][ape]") {
    const Bytes audio = wc::audio_10000();
    const Bytes lyrics = wc::mb::text("LYRICSBEGINLYR00005hello000024LYRICS200");
    const Bytes end = wc::mb::cat({lyrics, wc::id3v1_tag("V1 title", "V1 artist")});
    Disk d(wc::mb::cat({audio, end}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_APE1, &id, nullptr) == AG4_OK);
    CHECK(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "\xC3\x84", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    const uint8_t one[1] = {1};
    CHECK(ag4_set_item_bytes(h.file, id, "Data", nullptr, one, 1, nullptr, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "Abc", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(d.contents() == wc::mb::cat({audio, ape_tag_version(1000, "Title", "Abc"), end}));
    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(tag_field(again, tag_of_type(again, AG4_TAG_APE1), AG4_FIELD_TITLE) == "Abc");
    CHECK(tag_of_type(again, AG4_TAG_LYRICS3V2) != 0);
    CHECK(tag_of_type(again, AG4_TAG_ID3V1) != 0);
}

TEST_CASE("tag edit: APE: a change of the same size is written in place, a new tag cannot be", "[tag-edit][ape]") {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    {
        const Bytes id3v2 = wc::id3v2_tag(4096, "V2 title", "V2 artist");
        const Bytes audio = wc::audio_10000();
        const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
        Disk d(all_tags_file());
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_TITLE, "Ape_title", nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
        CHECK(r.strategy == AG4_SAVE_IN_PLACE);
        CHECK(d.contents() == wc::mb::cat({id3v2, audio, wc::ape_tag("Title", "Ape_title"), v1}));
    }
    {
        const Bytes original = id3v2_id3v1_file();
        Disk d(original);
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        int64_t id = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_APE2, &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_UNSUPPORTED);
        CHECK(d.contents() == original);
    }
    ag4_config_free(config);
}

namespace {

// An APE v2 tag with a header and a footer and the given text items (the layout of the APE specification).
Bytes ape_with_header(const std::vector<std::pair<std::string, std::string>>& items) {
    Bytes body;
    for (const auto& [key, value] : items) {
        wc::put_le32(body, static_cast<uint32_t>(value.size()));
        wc::put_le32(body, 0);
        wc::mb::append(body, wc::mb::text(key));
        body.push_back(std::byte{0});
        wc::mb::append(body, wc::mb::text(value));
    }
    const auto block = [&](uint32_t flags) {
        Bytes b = wc::mb::text("APETAGEX");
        for (const uint32_t v : {2000u, static_cast<uint32_t>(body.size() + 32), static_cast<uint32_t>(items.size()), flags}) wc::put_le32(b, v);
        b.resize(b.size() + 8, std::byte{0});
        return b;
    };
    return wc::mb::cat({block(0xA0000000u), body, block(0x80000000u)});
}

// A Lyrics3 v2 tag with one field LYR of `text` (the size digits count LYRICSBEGIN and the field).
Bytes lyrics3v2_tag(const std::string& text) {
    std::string len = std::to_string(text.size());
    const std::string fields = "LYRICSBEGINLYR" + std::string(5 - len.size(), '0') + len + text;
    const std::string size = std::to_string(fields.size());
    return wc::mb::text(fields + std::string(6 - size.size(), '0') + size + "LYRICS200");
}

// The types of the tags a new handle on the file reads, in the order of the list.
std::vector<int32_t> types_read_back(const std::string& path) {
    Handle h;
    REQUIRE(open(h, path) == AG4_OK);
    std::vector<int32_t> types;
    for (const int64_t id : tag_ids(h)) types.push_back(tag_info_of(h, id).type);
    return types;
}

std::string field_read_back(const std::string& path, int32_t type, int32_t field) {
    Handle h;
    REQUIRE(open(h, path) == AG4_OK);
    return tag_field(h, tag_of_type(h, type), field);
}

bool tag_at_eof_128(const Bytes& b) { return b.size() >= 128 && part(b, b.size() - 128, 3) == wc::mb::text("TAG"); }

}  // namespace

TEST_CASE("tag edit: APE: a TAG at EOF-128 inside the APE tag after a save is no ID3v1 tag: the tags read back (owner, 2026-11-06)", "[tag-edit][ape]") {
    const Bytes audio = wc::audio_10000();
    {   // 1: a new APE tag with a header of 131 bytes: its header's "APETAGEX" at EOF-131
        Disk d(audio);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t id = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_APE2, &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, std::string(53, 'x').c_str(), nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        REQUIRE(d.contents().size() == audio.size() + 131);
        REQUIRE(tag_at_eof_128(d.contents()));
        CHECK(types_read_back(d.path) == std::vector<int32_t>{AG4_TAG_APE2});
        CHECK(field_read_back(d.path, AG4_TAG_APE2, AG4_FIELD_TITLE) == std::string(53, 'x'));
    }
    {   // 2: an APE tag without a header whose new value holds "TAG" at EOF-128
        Disk d(wc::mb::cat({audio, wc::ape_tag("Title", "Old")}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::string value = "xxxxTAG" + std::string(93, 'y');
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        REQUIRE(tag_at_eof_128(d.contents()));
        CHECK(types_read_back(d.path) == std::vector<int32_t>{AG4_TAG_APE2});
        CHECK(field_read_back(d.path, AG4_TAG_APE2, AG4_FIELD_TITLE) == value);
    }
    {   // 3: [APE with a header][Lyrics3 v2 of 39 bytes]: a changed title moves the header's "APETAGEX" to EOF-131
        const Bytes lyrics = lyrics3v2_tag("hello");
        REQUIRE(lyrics.size() == 39);
        Disk d(wc::mb::cat({audio, ape_with_header({{"Title", "Old"}}), lyrics}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_TITLE, std::string(14, 'z').c_str(), nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        REQUIRE(tag_at_eof_128(d.contents()));
        CHECK(types_read_back(d.path) == std::vector<int32_t>{AG4_TAG_APE2, AG4_TAG_LYRICS3V2});
        CHECK(field_read_back(d.path, AG4_TAG_APE2, AG4_FIELD_TITLE) == std::string(14, 'z'));
        CHECK(part(d.contents(), d.contents().size() - 39, 39) == lyrics);
    }
    {   // 4: [APE with a header, 131 bytes][ID3v1]: the ID3v1 tag removed
        Disk d(wc::mb::cat({audio, ape_with_header({{"Title", std::string(53, 'x')}}), wc::id3v1_tag("V1 title", "V1 artist")}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V1), nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        REQUIRE(tag_at_eof_128(d.contents()));
        CHECK(types_read_back(d.path) == std::vector<int32_t>{AG4_TAG_APE2});
        CHECK(field_read_back(d.path, AG4_TAG_APE2, AG4_FIELD_TITLE) == std::string(53, 'x'));
    }
}

TEST_CASE("tag edit: a save whose tags at the end would not read back as written is refused, and nothing is written (owner, 2026-11-06)", "[tag-edit]") {
    // [audio][Lyrics3 v2 of 200 bytes][ID3v1]: the lyrics hold "TAG" 128 bytes before their end, so without the ID3v1 tag behind them the
    // reader would take that "TAG" for an ID3v1 tag and lose the Lyrics3 tag (no APE tag: the rule of the reader does not apply)
    std::string text(166, 'l');
    text.replace(53, 3, "TAG");
    const Bytes lyrics = lyrics3v2_tag(text);
    REQUIRE(lyrics.size() == 200);
    REQUIRE(tag_at_eof_128(lyrics));
    const Bytes original = wc::mb::cat({wc::audio_10000(), lyrics, wc::id3v1_tag("V1 title", "V1 artist")});
    REQUIRE(types_read_back(Disk(original).path) == std::vector<int32_t>{AG4_TAG_LYRICS3V2, AG4_TAG_ID3V1});
    {   // the call per tag (plan_mpeg_tags)
        Disk d(original);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V1), nullptr) == AG4_OK);
        ag4_error* e = nullptr;
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(message_of(e) == "the tags at the end of the file would not read back as written");
        CHECK(d.contents() == original);
    }
    {   // ag4_set_field with SecondaryTags Remove (plan_mpeg_save)
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE, nullptr) == AG4_OK);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.config = config;
        Disk d(original);
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        ag4_error* e = nullptr;
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(message_of(e) == "the tags at the end of the file would not read back as written");
        CHECK(d.contents() == original);
        ag4_config_free(config);
    }
}

// ---- the findings of the final review of the branch ape-in-mpeg (2026-11-06)

TEST_CASE("tag edit: APE: an item set by key over an item a field made in the same set takes the further value by the ID it gave (I1)", "[tag-edit][ape]") {
    Disk d(id3v2_id3v1_file());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t tag = 0, item = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_APE2, &tag, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "Title", nullptr, nullptr, "y", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_append_item_text(h.file, item, "z", nullptr) == AG4_OK);
    ag4_error* e = nullptr;
    const ag4_status st = ag4_save_changes(h.file, nullptr, nullptr, &e);
    if (st != AG4_OK) FAIL("the save failed: " + message_of(e));
    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(again, AG4_TAG_APE2);
    const std::vector<int64_t> titles = items_named(again, ape, "Title");
    REQUIRE(titles.size() == 1);
    CHECK(item_text(again, titles[0], 0) == "y");
    CHECK(item_text(again, titles[0], 1) == "z");
}

TEST_CASE("tag edit: APE: a text change of an item a field removal of the same set erased is refused at the call, a removal is nothing (I1)", "[tag-edit][ape]") {
    const Bytes audio = wc::audio_10000();
    const Bytes original = wc::mb::cat({audio, wc::ape_tag("Artist", "First")});
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    const int64_t artist = items_named(h, ape, "Artist").at(0);
    REQUIRE(ag4_remove_tag_field(h.file, ape, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
    ag4_error* e = nullptr;
    CHECK(ag4_append_item_text(h.file, artist, "z", &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e) == "the item Artist was removed by a field removal in this set of changes");
    CHECK(ag4_replace_item_text(h.file, artist, "z", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_item(h.file, artist, nullptr) == AG4_OK);
    e = nullptr;
    const ag4_status st = ag4_save_changes(h.file, nullptr, nullptr, &e);
    if (st != AG4_OK) FAIL("the save failed: " + message_of(e));
    CHECK(d.contents() == audio);   // the only item went, and with it the tag
}

TEST_CASE("tag edit: APE: an item set by key again after the field removal takes a text change by its ID (I1)", "[tag-edit][ape]") {
    const Bytes audio = wc::audio_10000();
    Disk d(wc::mb::cat({audio, wc::ape_tag("Artist", "First")}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    const int64_t artist = items_named(h, ape, "Artist").at(0);
    REQUIRE(ag4_remove_tag_field(h.file, ape, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
    int64_t again_id = 0;
    REQUIRE(ag4_set_item_text(h.file, ape, "Artist", nullptr, nullptr, "New", &again_id, nullptr) == AG4_OK);
    CHECK(again_id == artist);
    REQUIRE(ag4_append_item_text(h.file, artist, "More", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    const int64_t after = tag_of_type(h, AG4_TAG_APE2);
    const int64_t item = items_named(h, after, "Artist").at(0);
    CHECK(item_text(h, item, 0) == "New");
    CHECK(item_text(h, item, 1) == "More");
}

TEST_CASE("tag edit: APE: an item with more values than MaxItemsPerTag is LimitExceeded at the save, nothing is written (I2, P6)", "[tag-edit][ape]") {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_ITEMS_PER_TAG, 2, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    const Bytes original = wc::mb::cat({wc::audio_10000(), wc::ape_tag("Artist", "a")});
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path, &o) == AG4_OK);
    ag4_config_free(config);
    const int64_t ape = tag_of_type(h, AG4_TAG_APE2);
    const int64_t artist = items_named(h, ape, "Artist").at(0);
    REQUIRE(ag4_append_item_text(h.file, artist, "b", nullptr) == AG4_OK);
    REQUIRE(ag4_append_item_text(h.file, artist, "c", nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_LIMIT_EXCEEDED);
    CHECK(d.contents() == original);
}

TEST_CASE("tag edit: APE: a new APE tag is refused while an APE tag of the file cannot be read; the message names where it stands (T4)", "[tag-edit][ape]") {
    // an APE tag at the start whose header is valid but whose footer is missing: the reader finds its extent and cannot read it
    const Bytes item = ape_item("Title", "Start");
    const uint32_t size = static_cast<uint32_t>(item.size() + 32);
    Bytes no_footer(32, std::byte{0x55});
    const Bytes original = wc::mb::cat({ape_block(2000, size, 1, 0xA0000000u), item, no_footer, wc::audio_10000()});
    Disk d(original);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(tag_of_type(h, AG4_TAG_APE2) == 0);
    int64_t id = 0;
    ag4_error* e = nullptr;
    CHECK(ag4_add_tag(h.file, AG4_TAG_APE2, &id, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e) == "the APE tag at the start of the file cannot be read: it is not rewritten");
    e = nullptr;
    CHECK(ag4_add_tag(h.file, AG4_TAG_APE1, &id, &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e) == "the APE tag at the start of the file cannot be read: it is not rewritten");
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    CHECK(d.contents() == original);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Writing per tag in FLAC files (tag-level FLAC, task 7).  The expected values are the rules of the design (Q3, Q4, Q11, P2 to P10), not the output.
// ---------------------------------------------------------------------------------------------------------------------------------------------

namespace {

namespace fbl = testsupport::flacb;

Bytes flac_with(const std::vector<fbl::Block>& blocks) { return flacwrite::flac_stream(blocks); }

fbl::Block comment_block(const std::vector<std::string>& fields) { return fbl::vorbis_comment("ref", fields); }

// The items of the Vorbis comment of the file: "KEY=value", the vendor as "|vendor".
std::vector<std::string> comment_items(const Handle& h) {
    std::vector<std::string> out;
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    REQUIRE(tag != 0);
    for (const int64_t id : item_ids(h, tag)) {
        const std::string key = item_string(h, id, AG4_ITEM_KEY);
        out.push_back(key.empty() ? "|" + item_text(h, id, 0) : key + "=" + item_text(h, id, 0));
    }
    return out;
}

// The bytes of everything but the Vorbis comment block and PADDING: type and payload of each block, then the frames.
Bytes untouched_of(const Bytes& file) {
    const flacwrite::Chain c = flacwrite::parse_chain(file);
    Bytes out;
    for (const flacwrite::ChainBlock& b : c.blocks) {
        if (b.type == 4 || b.type == 1) continue;
        out.push_back(static_cast<std::byte>(b.type));
        const size_t from = static_cast<size_t>(b.offset) + 4;
        out.insert(out.end(), file.begin() + static_cast<std::ptrdiff_t>(from), file.begin() + static_cast<std::ptrdiff_t>(from + b.length));
    }
    out.insert(out.end(), file.begin() + static_cast<std::ptrdiff_t>(c.audio_start), file.end());
    return out;
}

std::vector<int> chain_types(const Bytes& file) {
    std::vector<int> out;
    for (const flacwrite::ChainBlock& b : flacwrite::parse_chain(file).blocks) out.push_back(b.type);
    return out;
}

using Items = std::vector<std::string>;

}  // namespace

TEST_CASE("tag edit: FLAC: a field set per tag, and an empty value stays an empty item (Q11)", "[tag-edit][flac]") {
    const Bytes original = flac_with({fbl::application("abcd", Bytes{std::byte{1}, std::byte{2}}), comment_block({"TITLE=Old", "ARTIST=Old artist", "ALBUM=Keep"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_ARTIST, "", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    const Bytes after = d.contents();
    CHECK(untouched_of(after) == untouched_of(original));
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(comment_items(back) == Items{"|ref", "TITLE=New", "ARTIST=", "ALBUM=Keep"});
    const int64_t tag = tag_of_type(back, AG4_TAG_VORBIS_COMMENT);
    CHECK(tag_field(back, tag, AG4_FIELD_TITLE) == "New");
    CHECK(tag_field(back, tag, AG4_FIELD_ARTIST) == "<NotFound>");   // the field layer skips an empty value
    CHECK(tag_field(back, tag, AG4_FIELD_ALBUM) == "Keep");
}

TEST_CASE("tag edit: FLAC: an item set by key keeps the key as given for a new one and the name of an old one (Q3)", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    int64_t created = 0, created_again = 0, title_item = 0;
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        const int64_t existing = items_named(h, tag, "TITLE").at(0);
        REQUIRE(ag4_set_item_text(h.file, tag, "MyKey", "", nullptr, "x", &created, nullptr) == AG4_OK);
        CHECK(created > 0);
        REQUIRE(ag4_set_item_text(h.file, tag, "title", "", nullptr, "T2", &title_item, nullptr) == AG4_OK);
        CHECK(title_item == existing);
        REQUIRE(ag4_set_item_text(h.file, tag, "MYKEY", nullptr, nullptr, "y", &created_again, nullptr) == AG4_OK);
        CHECK(created_again == created);   // the field this set created
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(comment_items(back) == Items{"|ref", "TITLE=T2", "ALBUM=Keep", "MyKey=y"});
}

TEST_CASE("tag edit: FLAC: a set by key with a further field of the key changes the first and warns (P2)", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"ARTIST=a1", "ARTIST=a2"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    REQUIRE(ag4_set_item_text(h.file, tag, "artist", nullptr, nullptr, "new", nullptr, nullptr) == AG4_OK);
    CHECK(save_quietly(h) == AG4_OK_WITH_WARNINGS);
    CHECK(messages_of(h).find("the Vorbis comment holds 1 further fields ARTIST: only the first was changed") != std::string::npos);
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(comment_items(back) == Items{"|ref", "ARTIST=new", "ARTIST=a2"});
}

TEST_CASE("tag edit: FLAC: a value appended to the first of two fields goes behind the second (Q4b)", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"ARTIST=a1", "TITLE=t", "ARTIST=a2"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        const int64_t first = items_named(h, tag, "ARTIST").at(0);
        REQUIRE(ag4_append_item_text(h.file, first, "a3", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(comment_items(back) == Items{"|ref", "ARTIST=a1", "TITLE=t", "ARTIST=a2", "ARTIST=a3"});
    CHECK(untouched_of(d.contents()) == untouched_of(original));
}

TEST_CASE("tag edit: FLAC: the vendor string is replaced and never removed or appended to (Q4a)", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=t"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        const int64_t vendor = item_ids(h, tag).at(0);
        REQUIRE(item_string(h, vendor, AG4_ITEM_KEY).empty());
        CHECK(ag4_remove_item(h.file, vendor, nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_append_item_text(h.file, vendor, "x", nullptr) == AG4_UNSUPPORTED);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);   // the refusals left nothing behind
        REQUIRE(ag4_replace_item_text(h.file, vendor, "me", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(comment_items(back) == Items{"|me", "TITLE=t"});
    CHECK(untouched_of(d.contents()) == untouched_of(original));
}

TEST_CASE("tag edit: FLAC: the refusals of the field and item calls", "[tag-edit][flac]") {
    const std::string cover = fbl::base64(Bytes{std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47}});
    const Bytes original = flac_with({comment_block({"TITLE=t", "novalue", "COVERART=" + cover}), fbl::padding(300)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    SECTION("names, descriptions, bytes, pictures") {
        ag4_error* e = nullptr;
        CHECK(ag4_set_item_text(h.file, tag, "A=B", nullptr, nullptr, "x", nullptr, &e) == AG4_INVALID_ARGUMENT);
        CHECK(message_of(e) == "\"A=B\" is no Vorbis field name: one or more characters from 0x20 to 0x7D, not '='");
        CHECK(ag4_set_item_text(h.file, tag, "", nullptr, nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_set_item_text(h.file, tag, "A~B", nullptr, nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);   // 0x7E is outside the range
        e = nullptr;
        CHECK(ag4_set_item_text(h.file, tag, "KEY", "description", nullptr, "x", nullptr, &e) == AG4_INVALID_ARGUMENT);
        CHECK(message_of(e) == "a field of a Vorbis comment has no description and no language");
        CHECK(ag4_set_item_text(h.file, tag, "KEY", nullptr, "eng", "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
        const uint8_t bytes[] = {1, 2};
        e = nullptr;
        CHECK(ag4_set_item_bytes(h.file, tag, "KEY", nullptr, bytes, 2, nullptr, &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == "the fields of a Vorbis comment are texts: use ag4_set_item_text");
        CHECK(ag4_set_item_text(h.file, tag, "novalue", nullptr, nullptr, "x", nullptr, nullptr) == AG4_UNSUPPORTED);   // P3 by key: the first item of the key is Opaque
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
    }
    SECTION("fields") {
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TRACK_TOTAL, "1/2", nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_DISC_TOTAL, "1/2", nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TRACK, "1/2/3", nullptr) == AG4_INVALID_ARGUMENT);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TRACK, "1/2", nullptr) == AG4_OK);   // one slash is the number and the total
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_RATING, "any scale", nullptr) == AG4_OK);
    }
    SECTION("replace and append on an item that is no text") {
        const int64_t opaque = items_named(h, tag, "novalue").at(0);
        CHECK(ag4_replace_item_text(h.file, opaque, "x", nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_append_item_text(h.file, opaque, "x", nullptr) == AG4_UNSUPPORTED);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        CHECK(ag4_remove_item(h.file, opaque, nullptr) == AG4_OK);   // it can be removed
    }
    CHECK(d.contents() == original);
}

TEST_CASE("tag edit: FLAC: METADATA_BLOCK_PICTURE and COVERART are fields in the text calls, whatever the value and the kind", "[tag-edit][flac]") {
    const std::string cover = fbl::base64(Bytes{std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47}});
    const std::string block = fbl::base64(fbl::picture(3, "image/png", "front", 1, 1, 24, 0, Bytes{std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47}}).payload);
    const Bytes original = flac_with({comment_block({"TITLE=t", "COVERART=" + cover, "COVERART=" + cover, "METADATA_BLOCK_PICTURE=" + block}), fbl::padding(600)});
    Disk d(original, "song.flac");
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        const int64_t first = items_named(h, tag, "COVERART").at(0);
        const int64_t second = items_named(h, tag, "COVERART").at(1);
        const int64_t picture = items_named(h, tag, "METADATA_BLOCK_PICTURE").at(0);
        int64_t set = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, "coverart", nullptr, nullptr, "abc", &set, nullptr) == AG4_OK);   // by key: the first field of the key
        CHECK(set == first);
        REQUIRE(ag4_replace_item_text(h.file, second, "def", nullptr) == AG4_OK);
        REQUIRE(ag4_append_item_text(h.file, picture, "ghi", nullptr) == AG4_OK);
        REQUIRE(ag4_replace_item_text(h.file, picture, "jkl", nullptr) == AG4_OK);
        const ag4_status st = save_quietly(h);
        REQUIRE(saved(st));
    }
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(comment_items(back) == Items{"|ref", "TITLE=t", "COVERART=abc", "COVERART=def", "METADATA_BLOCK_PICTURE=jkl", "METADATA_BLOCK_PICTURE=ghi"});
    CHECK(untouched_of(d.contents()) == untouched_of(original));
}

TEST_CASE("tag edit: FLAC: a picture field created by a set takes the calls by its ID", "[tag-edit][flac]") {
    Disk d(flac_with({comment_block({"TITLE=t"}), fbl::padding(300)}), "song.flac");
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        int64_t id = 0;
        REQUIRE(ag4_set_item_text(h.file, tag, "METADATA_BLOCK_PICTURE", nullptr, nullptr, "abc", &id, nullptr) == AG4_OK);
        REQUIRE(ag4_append_item_text(h.file, id, "def", nullptr) == AG4_OK);
        REQUIRE(ag4_replace_item_text(h.file, id, "ghi", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(comment_items(back) == Items{"|ref", "TITLE=t", "METADATA_BLOCK_PICTURE=ghi", "METADATA_BLOCK_PICTURE=def"});
}

TEST_CASE("tag edit: FLAC: a damaged comment can be removed and not changed (rule 9)", "[tag-edit][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=t"}, 5), fbl::padding(300)});   // five fields declared, one there
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    REQUIRE(tag != 0);
    const int64_t title = items_named(h, tag, "TITLE").at(0);
    const int64_t vendor = item_ids(h, tag).at(0);
    CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_replace_item_text(h.file, title, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_append_item_text(h.file, title, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_replace_item_text(h.file, vendor, "x", nullptr) == AG4_UNSUPPORTED);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    REQUIRE(ag4_remove_tag(h.file, tag, nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h)));
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(tag_of_type(back, AG4_TAG_VORBIS_COMMENT) == 0);
    CHECK(untouched_of(d.contents()) == untouched_of(original));
}

TEST_CASE("tag edit: FLAC: creating a Vorbis comment, and the tags around the stream (P7, A2)", "[tag-edit][flac]") {
    SECTION("a file without a comment") {
        const Bytes original = flac_with({fbl::padding(300)});
        Disk d(original, "song.flac");
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            int64_t id = 0;
            REQUIRE(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &id, nullptr) == AG4_OK);
            int64_t second = 0;
            CHECK(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &second, nullptr) == AG4_UNSUPPORTED);   // the new one counts
            REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, "X", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, id, "MyKey", nullptr, nullptr, "v", nullptr, nullptr) == AG4_OK);
            REQUIRE(saved(save_quietly(h)));
        }
        CHECK(chain_types(d.contents()) == std::vector<int>{0, 4, 1});   // directly behind STREAMINFO
        CHECK(untouched_of(d.contents()) == untouched_of(original));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        const Items items = comment_items(back);
        REQUIRE(items.size() == 3);
        CHECK(items[0].rfind("|AudioGenie4 ", 0) == 0);
        CHECK(items[1] == "TITLE=X");
        CHECK(items[2] == "MyKey=v");
    }
    SECTION("a file with one: refused, and allowed after its removal") {
        const Bytes original = flac_with({comment_block({"TITLE=Old", "ALBUM=Gone"}), fbl::padding(300)});
        Disk d(original, "song.flac");
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int64_t old = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
            int64_t id = 0;
            CHECK(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &id, nullptr) == AG4_UNSUPPORTED);
            REQUIRE(ag4_remove_tag(h.file, old, nullptr) == AG4_OK);
            REQUIRE(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &id, nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_ARTIST, "New", nullptr) == AG4_OK);
            REQUIRE(saved(save_quietly(h)));
        }
        CHECK(chain_types(d.contents()) == std::vector<int>{0, 4, 1});   // the new comment stands where the old one stood
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        const Items items = comment_items(back);
        REQUIRE(items.size() == 2);
        CHECK(items[0].rfind("|AudioGenie4 ", 0) == 0);
        CHECK(items[1] == "ARTIST=New");   // nothing of the old comment is left
        CHECK(untouched_of(d.contents()) == untouched_of(original));
    }
    SECTION("the other tag types, with a comment in the file") {
        Disk d(flac_with({comment_block({"TITLE=Old"}), fbl::padding(300)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t id = 0;
        for (const int32_t type : {AG4_TAG_ID3V1, AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_APE1, AG4_TAG_APE2}) {   // the tags around the stream (A2)
            CHECK(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
            REQUIRE(ag4_remove_tag(h.file, id, nullptr) == AG4_OK);
        }
        for (const int32_t type : {AG4_TAG_ID3V2_2, AG4_TAG_ID3V2_IN_CONTAINER, AG4_TAG_RIFF_INFO}) {
            ag4_error* e = nullptr;
            CHECK(ag4_add_tag(h.file, type, &id, &e) == AG4_UNSUPPORTED);
            CHECK(message_of(e) == "a tag of this type cannot be created in a FLAC file");
        }
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
    }
    SECTION("the other tag types, without one") {
        Disk d(flac_with({fbl::padding(300)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t id = 0;
        for (const int32_t type : {AG4_TAG_ID3V1, AG4_TAG_ID3V2_3, AG4_TAG_APE2}) CHECK(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);   // the tags around the stream (A2)
    }
}

TEST_CASE("tag edit: FLAC: the removal of the comment leaves a PADDING block in place, also under InPlaceOnly", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=Old", "ARTIST=Old artist"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY, nullptr) == AG4_OK);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    {
        Handle h;
        REQUIRE(open(h, d.path, &o) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_VORBIS_COMMENT), nullptr) == AG4_OK);
        ag4_save_report report = fresh_report();
        REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
        CHECK(report.strategy == AG4_SAVE_IN_PLACE);
    }
    ag4_config_free(config);
    const Bytes after = d.contents();
    CHECK(after.size() == original.size());
    const std::vector<int> types = chain_types(after);
    REQUIRE(types.size() >= 2);
    CHECK(types[0] == 0);
    CHECK(types[1] == 1);   // PADDING where the comment stood
    CHECK(std::count(types.begin(), types.end(), 4) == 0);
    CHECK(flacwrite::chain_is_valid(flacwrite::parse_chain(after)));
    CHECK(untouched_of(after) == untouched_of(original));
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(tag_of_type(back, AG4_TAG_VORBIS_COMMENT) == 0);
}

TEST_CASE("tag edit: FLAC: the removal of a run of pictures, and no change of one but the removal of a block (P10; P1 of step 5)", "[tag-edit][flac]") {
    const fbl::Block picture = fbl::picture(3, "image/png", "", 1, 1, 24, 0, Bytes{std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47}});
    const Bytes original = flac_with({comment_block({"TITLE=Keep"}), picture, fbl::padding(300)});
    Disk d(original, "song.flac");
    SECTION("changes are refused") {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t pictures = tag_of_type(h, AG4_TAG_FLAC_PICTURES);
        REQUIRE(pictures != 0);
        const std::string text = "a picture is replaced by ag4_remove_picture and ag4_add_picture";   // P1 of step 5
        ag4_error* e = nullptr;
        CHECK(ag4_set_tag_field(h.file, pictures, AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_set_tag_field(h.file, pictures, AG4_FIELD_TITLE, "x", &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == text);
        CHECK(ag4_remove_tag_field(h.file, pictures, AG4_FIELD_TITLE, nullptr) == AG4_UNSUPPORTED);
        e = nullptr;
        CHECK(ag4_set_item_text(h.file, pictures, "KEY", nullptr, nullptr, "x", nullptr, &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == text);
        const uint8_t bytes[] = {1};
        CHECK(ag4_set_item_bytes(h.file, pictures, "KEY", nullptr, bytes, 1, nullptr, nullptr) == AG4_UNSUPPORTED);
        const int64_t item = item_ids(h, pictures).at(0);
        e = nullptr;
        CHECK(ag4_replace_item_text(h.file, item, "x", &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == text);
        CHECK(ag4_append_item_text(h.file, item, "x", nullptr) == AG4_UNSUPPORTED);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        CHECK(ag4_remove_item(h.file, item, nullptr) == AG4_OK);   // P1 of step 5: the block goes (the planner of Task 4 lays the run out)
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 1);
    }
    SECTION("the run is removed") {
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_FLAC_PICTURES), nullptr) == AG4_OK);
            REQUIRE(saved(save_quietly(h)));
        }
        const std::vector<int> types = chain_types(d.contents());
        CHECK(std::count(types.begin(), types.end(), 6) == 0);
        const Bytes before_payload = flacwrite::payload_of(original, flacwrite::parse_chain(original), 4);
        const Bytes after_payload = flacwrite::payload_of(d.contents(), flacwrite::parse_chain(d.contents()), 4);
        CHECK(after_payload == before_payload);   // the comment is untouched
        // STREAMINFO and the frames are as they were: the same stream without the picture
        CHECK(untouched_of(d.contents()) == untouched_of(flac_with({comment_block({"TITLE=Keep"}), fbl::padding(300)})));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(tag_of_type(back, AG4_TAG_FLAC_PICTURES) == 0);
        CHECK(comment_items(back) == Items{"|ref", "TITLE=Keep"});
    }
}

TEST_CASE("tag edit: FLAC: the ID3v2 tag in front and the ID3v1 tag behind are changed per tag, the comment stays", "[tag-edit][flac]") {
    const Bytes v2 = wc::id3v2_tag(1024, "V2 title", "V2 artist");
    const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
    const Bytes stream = flac_with({comment_block({"TITLE=Old", "ARTIST=Old artist"}), fbl::padding(64)});
    const Bytes original = wc::mb::cat({v2, stream, v1});
    Disk d(original, "song.flac");
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New2", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New1", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    const Bytes after = d.contents();
    const auto marker = [](const Bytes& b) {
        const Bytes m = wc::mb::text("fLaC");
        return static_cast<size_t>(std::search(b.begin(), b.end(), m.begin(), m.end()) - b.begin());
    };
    const size_t before_at = marker(original), after_at = marker(after);
    REQUIRE(after_at < after.size());
    // the stream from fLaC to the ID3v1 tag, and so the comment, is as it was
    CHECK(Bytes(after.begin() + static_cast<std::ptrdiff_t>(after_at), after.end() - 128) == Bytes(original.begin() + static_cast<std::ptrdiff_t>(before_at), original.end() - 128));
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(tag_field(back, tag_of_type(back, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "New2");
    CHECK(tag_field(back, tag_of_type(back, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "New1");
    CHECK(tag_field(back, tag_of_type(back, AG4_TAG_ID3V1), AG4_FIELD_ARTIST) == "V1 artist");
    CHECK(comment_items(back) == Items{"|ref", "TITLE=Old", "ARTIST=Old artist"});
}

// N7 ended for FLAC in step 6a (plan 2026-11-14, the one allowed edit of a field test): general fields and changes per tag go into one set, and the later call wins.
TEST_CASE("tag edit: FLAC: general fields and changes per tag mix in one set, and the later call wins (N7 ended)", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=Old"}), fbl::padding(300)});
    const auto after = [&](bool field_first) {
        Disk d(original, "song.flac");
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
            if (field_first) {
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "A", nullptr) == AG4_OK);
                REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "B", nullptr) == AG4_OK);
            } else {
                REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "B", nullptr) == AG4_OK);
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "A", nullptr) == AG4_OK);
            }
            REQUIRE(saved(save_quietly(h)));
        }
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        return comment_items(back);
    };
    CHECK(after(true) == Items{"|ref", "TITLE=B"});
    CHECK(after(false) == Items{"|ref", "TITLE=A"});
    SECTION("ag4_discard_changes clears both kinds") {
        Disk d(original, "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "A", nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_VORBIS_COMMENT), nullptr) == AG4_OK);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        ag4_save_report report{};
        report.struct_size = sizeof report;
        REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
        CHECK(report.strategy == AG4_SAVE_NONE);
        CHECK(d.contents() == original);
    }
}

TEST_CASE("tag edit: FLAC: a field removed and then its old item replaced is refused at the save (P4)", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    const int64_t title = items_named(h, tag, "TITLE").at(0);
    REQUIRE(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    REQUIRE(ag4_replace_item_text(h.file, title, "x", nullptr) == AG4_OK);
    CHECK(save_quietly(h) == AG4_UNSUPPORTED);
    CHECK(d.contents() == original);
}

// The ID a set call hands out names the live field until that field is removed (fix round 1, findings 1 and 2).
TEST_CASE("tag edit: FLAC: after a removal the set by key makes a new field, and its ID is the one to use (finding 1, sequence A)", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    const int64_t old_title = items_named(h, tag, "TITLE").at(0);
    int64_t first = 0, again = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TITLE", nullptr, nullptr, "x", &first, nullptr) == AG4_OK);
    CHECK(first == old_title);
    REQUIRE(ag4_remove_item(h.file, old_title, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "TITLE", nullptr, nullptr, "y", &again, nullptr) == AG4_OK);
    CHECK(again != old_title);
    CHECK(ag4_replace_item_text(h.file, old_title, "z", nullptr) == AG4_NOT_FOUND);   // the removed item stays removed
    SECTION("replace by the returned ID") {
        REQUIRE(ag4_replace_item_text(h.file, again, "z", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(comment_items(back) == Items{"|ref", "ALBUM=Keep", "TITLE=z"});
    }
    SECTION("remove by the returned ID") {
        REQUIRE(ag4_remove_item(h.file, again, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(comment_items(back) == Items{"|ref", "ALBUM=Keep"});
    }
}

TEST_CASE("tag edit: FLAC: a field made and set again, removed by its first ID, is new at the next set (finding 1, sequence B)", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"ALBUM=Keep"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    int64_t first = 0, second = 0, third = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "K", nullptr, nullptr, "a", &first, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "K", nullptr, nullptr, "b", &second, nullptr) == AG4_OK);
    CHECK(second == first);
    REQUIRE(ag4_remove_item(h.file, first, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, tag, "K", nullptr, nullptr, "c", &third, nullptr) == AG4_OK);
    SECTION("replace by the returned ID") {
        REQUIRE(ag4_replace_item_text(h.file, third, "d", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(comment_items(back) == Items{"|ref", "ALBUM=Keep", "K=d"});
    }
    SECTION("remove by the returned ID") {
        REQUIRE(ag4_remove_item(h.file, third, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(comment_items(back) == Items{"|ref", "ALBUM=Keep"});
    }
}

TEST_CASE("tag edit: FLAC: after a field removal the set by key gives the ID of the field it made (finding 2)", "[tag-edit][flac]") {
    const bool provisional = GENERATE(false, true);   // the dropped item is of the file, or one this set made
    const Bytes original = flac_with({comment_block(provisional ? std::vector<std::string>{"ALBUM=Keep"} : std::vector<std::string>{"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    int64_t dropped = 0;
    if (provisional) REQUIRE(ag4_set_item_text(h.file, tag, "TITLE", nullptr, nullptr, "x", &dropped, nullptr) == AG4_OK);
    else dropped = items_named(h, tag, "TITLE").at(0);
    REQUIRE(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "TITLE", nullptr, nullptr, "y", &id, nullptr) == AG4_OK);
    CHECK(id != dropped);
    SECTION("remove") {
        REQUIRE(ag4_remove_item(h.file, id, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(comment_items(back) == Items{"|ref", "ALBUM=Keep"});   // the removal happened
    }
    SECTION("replace") {
        REQUIRE(ag4_replace_item_text(h.file, id, "z", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(comment_items(back) == Items{"|ref", "ALBUM=Keep", "TITLE=z"});
    }
}

// Fix round 2: the calls that need no file do not touch it, so a changed or missing file is found by the save, not by them.
TEST_CASE("tag edit: FLAC: a file changed after the open: the calls work, the handle stays valid, the save says so", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    const int64_t title = items_named(h, tag, "TITLE").at(0);
    Bytes changed = original;
    changed.push_back(std::byte{0});
    testsupport::write_file(d.local, changed);   // somebody touched the file
    SECTION("a set by key") {
        CHECK(ag4_set_item_text(h.file, tag, "TITLE", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
    }
    SECTION("a removal") {
        CHECK(ag4_remove_item(h.file, title, nullptr) == AG4_OK);
    }
    CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_ALBUM, "a", nullptr) == AG4_OK);   // the handle is not invalid
    CHECK(save_quietly(h) == AG4_FILE_CHANGED);
    CHECK(d.contents() == changed);
}

TEST_CASE("tag edit: FLAC: a file gone after the open: the calls work, the save says what the other per-tag calls say", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    ag4_status reference = AG4_OK;
    {
        Disk d(original, "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_VORBIS_COMMENT), AG4_FIELD_ALBUM, "a", nullptr) == AG4_OK);
        std::filesystem::remove(d.local);
        reference = save_quietly(h);
    }
    REQUIRE(reference != AG4_OK);
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    const int64_t title = items_named(h, tag, "TITLE").at(0);
    std::filesystem::remove(d.local);
    CHECK(ag4_set_item_text(h.file, tag, "TITLE", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
    CHECK(ag4_remove_item(h.file, title, nullptr) == AG4_OK);
    CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_ALBUM, "a", nullptr) == AG4_OK);   // the handle is not invalid
    CHECK(save_quietly(h) == reference);
}

TEST_CASE("tag edit: FLAC: a change the save refuses (P4) does not stop the later calls, and the save still refuses", "[tag-edit][flac]") {
    const Bytes original = flac_with({comment_block({"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    const int64_t title = items_named(h, tag, "TITLE").at(0);
    REQUIRE(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    REQUIRE(ag4_replace_item_text(h.file, title, "x", nullptr) == AG4_OK);   // doomed: P4
    int64_t id = 0;
    CHECK(ag4_set_item_text(h.file, tag, "TITLE", nullptr, nullptr, "y", &id, nullptr) == AG4_OK);
    CHECK(id > 0);
    CHECK(id != title);   // not the ID of the item the field removal dropped
    CHECK(ag4_remove_item(h.file, id, nullptr) == AG4_OK);
    CHECK(save_quietly(h) == AG4_UNSUPPORTED);
    CHECK(d.contents() == original);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Tag-level FLAC, task 8: the invariant as a property test.  Whatever is done to one tag of a FLAC file, every other tag and every block not named keeps
// its bytes, the frames keep theirs, the chain is valid, and each change reads back.  The expected values come from the builders and from the sequence of
// calls with the rules of the design (Q3, Q4, P2), never from what the library reports after the save.
// ---------------------------------------------------------------------------------------------------------------------------------------------

namespace {

std::string upper(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

// The comment of the file by key (upper case) with the texts of its fields in file order, and the vendor.
struct CommentRead {
    std::string vendor;
    std::map<std::string, std::vector<std::string>> fields;
    size_t count = 0;   // the items including the vendor
};

// The bytes of everything but the Vorbis comment block, PADDING and the PICTURE blocks (step 5): type and payload of each block, then the frames.
Bytes untouched_but_pictures(const Bytes& file) {
    const flacwrite::Chain c = flacwrite::parse_chain(file);
    Bytes out;
    for (const flacwrite::ChainBlock& b : c.blocks) {
        if (b.type == 4 || b.type == 1 || b.type == 6) continue;
        out.push_back(static_cast<std::byte>(b.type));
        const size_t from = static_cast<size_t>(b.offset) + 4;
        out.insert(out.end(), file.begin() + static_cast<std::ptrdiff_t>(from), file.begin() + static_cast<std::ptrdiff_t>(from + b.length));
    }
    out.insert(out.end(), file.begin() + static_cast<std::ptrdiff_t>(c.audio_start), file.end());
    return out;
}

// The payloads of the PICTURE blocks of the chain, in their order.
std::vector<Bytes> picture_payloads(const Bytes& file) {
    std::vector<Bytes> out;
    for (const flacwrite::ChainBlock& b : flacwrite::parse_chain(file).blocks)
        if (b.type == 6) out.push_back(part(file, static_cast<size_t>(b.offset) + 4, static_cast<size_t>(b.length)));
    return out;
}

// How many tags of the type the handle shows.
size_t count_of_type(const Handle& h, int32_t type) {
    size_t n = 0;
    for (const int64_t id : tag_ids(h)) {
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
        if (info.type == type) ++n;
    }
    return n;
}

CommentRead read_comment(const Handle& h, int64_t tag) {
    CommentRead out;
    for (const int64_t id : item_ids(h, tag)) {
        ++out.count;
        const std::string key = item_string(h, id, AG4_ITEM_KEY);
        if (key.empty()) out.vendor = item_text(h, id, 0);
        else out.fields[upper(key)].push_back(item_text(h, id, 0));
    }
    return out;
}

}  // namespace

TEST_CASE("tag edit property: FLAC, every tag and block not named keeps its bytes, the audio keeps its bytes (500 runs, fixed seed)", "[tag-edit][property][flac]") {
    namespace fbl = testsupport::flacb;
    constexpr unsigned kSeed = 20261109;
    std::mt19937 rng(kSeed);
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    // step 5: the pictures come from a stream of their own, so the files and calls of the fields are those of the runs before
    std::mt19937 prng(kSeed + 5);
    pictest::PicCounts pic_counts;
    int pic_serial = 0, picture_mode_runs = 0, new_runs = 0, front_runs = 0;
    // step 6a: general fields mixed into the calls of the comment, from a stream of their own (the files and the calls per tag stay those of the runs before)
    std::mt19937 frng(kSeed + 6);
    int field_calls = 0, recreated_runs = 0;
    for (int run = 0; run < 500; ++run) {
        // the file
        const bool has_app = pick(2) == 0, has_comment = pick(3) != 0, has_padding = pick(2) == 0, has_pictures = pick(2) == 0, has_v2 = pick(2) == 0, has_v1 = pick(2) == 0;
        const size_t padding = 100 + pick(4) * 150;
        const Bytes v2 = wc::id3v2_tag(1024 + pick(3) * 512, "V2 title", "V2 artist", pick(2) == 0 ? 3 : 4);
        const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
        const std::vector<std::string> original_fields = {"TITLE=Old title", "ARTIST=Old artist", "ALBUM=Keep"};
        std::vector<fbl::Block> blocks, blocks_without_pictures;
        if (has_app) blocks.push_back(fbl::application("abcd", Bytes{std::byte{1}, std::byte{2}, std::byte{3}}));
        if (has_comment) blocks.push_back(fbl::vorbis_comment("ref", original_fields));
        blocks_without_pictures = blocks;
        // the run of pictures: one to three PICTURE blocks of the images of cases.inc
        std::vector<std::tuple<int32_t, std::string, std::string>> run_built;
        if (has_pictures)
            for (unsigned i = 0, n = 1 + static_cast<unsigned>(prng() % 3); i < n; ++i) {
                const pictest::ImageCase c = pictest::random_image(prng);
                const int32_t type = static_cast<int32_t>(prng() % 21);
                blocks.push_back(pictest::flac_picture_block(type, "f" + std::to_string(i), c.name));
                run_built.emplace_back(type, "f" + std::to_string(i), c.name);
            }
        if (has_padding) {
            blocks.push_back(fbl::padding(padding));
            blocks_without_pictures.push_back(fbl::padding(padding));
        }
        const Bytes stream = flacwrite::flac_stream(blocks);
        const Bytes stream_without_pictures = flacwrite::flac_stream(blocks_without_pictures);
        const size_t frames_at = static_cast<size_t>(flacwrite::parse_chain(stream).audio_start);
        const Bytes frames = part(stream, frames_at, stream.size() - frames_at);
        const Bytes file = wc::mb::cat({has_v2 ? v2 : Bytes{}, stream, has_v1 ? v1 : Bytes{}});

        // the tag named: one of the tags the file has, or a new comment when it has no comment
        enum Target { Comment, Pictures, V2, V1, NewComment };
        std::vector<Target> targets;
        targets.push_back(has_comment ? Comment : NewComment);
        if (has_pictures) targets.push_back(Pictures);
        if (has_v2) targets.push_back(V2);
        if (has_v1) targets.push_back(V1);
        const Target target = targets[pick(static_cast<unsigned>(targets.size()))];

        Disk d(file, "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        std::ostringstream log;
        log << "seed " << kSeed << " run " << run << " app/comment/padding/pictures/v2/v1 " << has_app << has_comment << has_padding << has_pictures << has_v2 << has_v1
            << " padding " << padding << " target " << target << ":";
        int64_t named = 0;
        switch (target) {
            case Comment: named = tag_of_type(h, AG4_TAG_VORBIS_COMMENT); break;
            case Pictures: named = tag_of_type(h, AG4_TAG_FLAC_PICTURES); break;
            case V2: named = tag_of_kind(h, AG4_TAG_ID3V2_3); break;
            case V1: named = tag_of_type(h, AG4_TAG_ID3V1); break;
            case NewComment:
                INFO(log.str());
                REQUIRE(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &named, nullptr) == AG4_OK);
                log << " add_tag comment;";
                break;
        }
        REQUIRE(named != 0);

        // the pictures: the run of the file as it must read back; with the target Pictures three runs in four get picture calls instead of the removal of the run,
        // and a comment target in a file without a run gets a new run in one run in three (P13)
        pictest::TagPictures run_pics, new_pics;
        run_pics.kind = new_pics.kind = pictest::Kind::Flac;
        pictest::TagPictures front_pics;   // of the ID3v2 tag in front of the stream (A3)
        front_pics.kind = pictest::Kind::Id3v2;
        if (has_pictures) run_pics = pictest::wants_of(h.file, tag_of_type(h, AG4_TAG_FLAC_PICTURES), pictest::Kind::Flac, run_built);
        const bool picture_mode = target == Pictures && prng() % 4 != 0;
        std::string pic_trace;

        // the expectation of the comment: the texts per key in field order
        std::optional<std::string> title, artist;
        std::vector<std::string> extra;   // the fields AG4TEST
        int64_t extra_id = 0;             // the ID of the first of them, while known
        bool extra_id_known = false;
        if (target == Comment) {
            title = "Old title";
            artist = "Old artist";
        }
        bool tag_removed = false;
        if (target == NewComment) {
            INFO(log.str());
            REQUIRE(ag4_set_tag_field(h.file, named, AG4_FIELD_TITLE, "New title", nullptr) == AG4_OK);   // a comment is never left without a field
            title = "New title";
        }
        std::string v_title = target == V2 ? "V2 title" : "V1 title";   // the Title of an ID3 tag
        const bool is_comment = target == Comment || target == NewComment;
        // a general field into the comment (the primary, the caller's new one for NewComment), later wins against the calls per tag.  The union of the field
        // calls (unset, removed, or a value) is what a new comment holds when the set removes the comment (P5: the resolver sees the tags as the whole set leaves them)
        std::optional<std::optional<std::string>> union_title, union_artist;
        const auto field_call = [&] {
            if (!is_comment || tag_removed || frng() % 4 != 0) return;
            const std::string value = "f" + std::to_string(frng() % 100000);
            ++field_calls;
            switch (frng() % 3) {
                case 0:
                    log << " set_field title " << value << ";";
                    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                    title = value;
                    union_title = std::optional<std::string>(value);
                    break;
                case 1:
                    log << " set_field artist " << value << ";";
                    REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, value.c_str(), nullptr) == AG4_OK);
                    artist = value;
                    union_artist = std::optional<std::string>(value);
                    break;
                default:
                    log << " remove_field artist;";
                    REQUIRE(ag4_remove_field(h.file, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
                    artist.reset();
                    union_artist = std::optional<std::string>();
                    break;
            }
        };
        bool recreated = false;   // the comment was removed, then a field call made a new one (P5)
        const unsigned ops = 1 + pick(5);
        for (unsigned i = 0; i < ops && !tag_removed; ++i) {
            const std::string value = "v" + std::to_string(pick(100000));
            if (picture_mode) break;   // the run of before took this one value and was removed: the picture calls follow below
            field_call();
            if (!is_comment) {
                if (target == Pictures || pick(3) == 0) {
                    log << " remove_tag;";
                    INFO(log.str());
                    REQUIRE(ag4_remove_tag(h.file, named, nullptr) == AG4_OK);
                    tag_removed = true;
                } else {
                    log << " set_title " << value << ";";
                    INFO(log.str());
                    REQUIRE(ag4_set_tag_field(h.file, named, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                    v_title = value;
                }
                continue;
            }
            const unsigned kind = pick(8);
            if (kind == 0 && target == Comment) {
                log << " remove_tag;";
                INFO(log.str());
                REQUIRE(ag4_remove_tag(h.file, named, nullptr) == AG4_OK);
                tag_removed = true;
            } else if (kind <= 1) {
                log << " set_title " << value << ";";
                INFO(log.str());
                REQUIRE(ag4_set_tag_field(h.file, named, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                title = value;
            } else if (kind == 2) {
                log << " set_artist " << value << ";";
                INFO(log.str());
                REQUIRE(ag4_set_tag_field(h.file, named, AG4_FIELD_ARTIST, value.c_str(), nullptr) == AG4_OK);
                artist = value;
            } else if (kind == 3 && target == Comment) {
                log << " remove_artist;";
                INFO(log.str());
                REQUIRE(ag4_remove_tag_field(h.file, named, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
                artist.reset();
            } else if (kind == 4) {
                const char* key = pick(2) == 0 ? "AG4Test" : "ag4test";
                log << " set_item " << key << " " << value << ";";
                INFO(log.str());
                REQUIRE(ag4_set_item_text(h.file, named, key, nullptr, nullptr, value.c_str(), &extra_id, nullptr) == AG4_OK);
                if (extra.empty()) extra.push_back(value);
                else extra[0] = value;   // P2: the first field of the key changes
                extra_id_known = true;
            } else if (kind == 5) {
                if (extra_id_known) {
                    log << " append_item " << value << ";";
                    INFO(log.str());
                    REQUIRE(ag4_append_item_text(h.file, extra_id, value.c_str(), nullptr) == AG4_OK);
                    extra.push_back(value);
                } else {
                    log << " append_item (no ID);";
                }
            } else if (kind == 6) {
                if (extra_id_known) {
                    log << " remove_item;";
                    INFO(log.str());
                    REQUIRE(ag4_remove_item(h.file, extra_id, nullptr) == AG4_OK);
                    extra.erase(extra.begin());   // the ID names the first field; the next one has no ID until a set hands it out
                    extra_id_known = false;
                } else {
                    log << " remove_item (no ID);";
                }
            } else {
                log << " nothing;";
            }
        }
        field_call();
        if (target == Comment && tag_removed) {
            if (frng() % 3 == 0) {   // a field call after the removal
                const std::string value = "r" + std::to_string(frng() % 100000);
                log << " set_field title " << value << " (after the removal);";
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                ++field_calls;
                union_title = std::optional<std::string>(value);
            }
            // P5: the removed comment does not exist for the resolver; field calls before or after the removal that set a value make a new comment of the union
            if ((union_title && *union_title) || (union_artist && *union_artist)) {
                ++recreated_runs;
                recreated = true;
                tag_removed = false;
                title = union_title ? *union_title : std::nullopt;
                artist = union_artist ? *union_artist : std::nullopt;
                extra.clear();
            }
        }
        if (target == Pictures && tag_removed) run_pics.live.clear();
        {
            INFO(log.str());
            const Bytes png = pictest::image("rgb.png");
            const auto add_png = [&](int64_t tag) {
                return ag4_add_picture(h.file, tag, 3, "x", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), nullptr, nullptr);
            };
            if (picture_mode) {
                ++picture_mode_runs;
                for (unsigned i = 0, n = 1 + static_cast<unsigned>(prng() % 4); i < n; ++i) {
                    INFO(pic_trace);
                    pictest::picture_op(h.file, named, run_pics, prng, pic_serial, pic_counts, pic_trace);
                }
                int64_t second = 0;
                if (!run_pics.live.empty() && prng() % 3 == 0) CHECK(ag4_add_tag(h.file, AG4_TAG_FLAC_PICTURES, &second, nullptr) == AG4_UNSUPPORTED);   // P13: one run
            } else if (is_comment && !has_pictures && prng() % 3 == 0) {
                ++new_runs;
                int64_t run_tag = 0;
                REQUIRE(ag4_add_tag(h.file, AG4_TAG_FLAC_PICTURES, &run_tag, nullptr) == AG4_OK);
                pic_trace += " add_tag pictures;";
                for (unsigned i = 0, n = 1 + static_cast<unsigned>(prng() % 3); i < n; ++i) {
                    INFO(pic_trace);
                    pictest::picture_op(h.file, run_tag, new_pics, prng, pic_serial, pic_counts, pic_trace);
                }
            } else if (target == V2 && !tag_removed) {
                for (unsigned i = 0, n = 1 + static_cast<unsigned>(prng() % 3); i < n; ++i) {
                    INFO(pic_trace);
                    pictest::picture_op(h.file, named, front_pics, prng, pic_serial, pic_counts, pic_trace);
                }
                ++front_runs;
            } else if (target != V2 && prng() % 5 == 0) {   // P5: the Vorbis comment and the ID3v1 tag take no picture
                if (!tag_removed && !recreated) CHECK(add_png(named) == AG4_UNSUPPORTED);   // a recreated comment has no ID the caller holds
                ++pic_counts.refused_tags;
            }
        }
        log << pic_trace;
        INFO(log.str());
        // the pictures after the changes (P15); a save whose options lower the limit below them is refused and writes nothing
        const size_t predicted = run_pics.live.size() + new_pics.live.size() + front_pics.live.size();
        if (predicted >= 2 && prng() % 4 == 0 && pictest::has_changes(h.file)) {
            CHECK(pictest::save_with_picture_limit(h.file, static_cast<int64_t>(predicted) - 1) == AG4_LIMIT_EXCEEDED);
            CHECK(d.contents() == file);
            ++pic_counts.refused_saves;
        }

        REQUIRE(saved(save_quietly(h)));
        const Bytes after = d.contents();
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);

        // the stream of the new file: from "fLaC" to the ID3v1 tag
        const Bytes magic = wc::mb::text("fLaC");
        const size_t marker = static_cast<size_t>(std::search(after.begin(), after.end(), magic.begin(), magic.end()) - after.begin());
        REQUIRE(marker < after.size());
        const bool v1_after = has_v1 && !(target == V1 && tag_removed);
        const size_t tail = v1_after ? 128 : 0;
        REQUIRE(after.size() >= marker + tail);
        const Bytes region = part(after, marker, after.size() - marker - tail);
        // the tags around the stream that are not named
        if (target != V2) CHECK(part(after, 0, marker) == (has_v2 ? v2 : Bytes{}));
        if (target != V1 && has_v1) CHECK(part(after, after.size() - 128, 128) == v1);
        // the chain is valid, and what is not named is as it was
        CHECK(flacwrite::chain_is_valid(flacwrite::parse_chain(region)));
        if (target == V2 || target == V1) {
            CHECK(region == stream);
        } else if (target == Pictures) {
            if (picture_mode) {   // every block but the run's as it was; the run's blocks are those the builder makes of the expectation
                CHECK(untouched_but_pictures(region) == untouched_but_pictures(stream));
                CHECK(picture_payloads(region) == pictest::flac_payloads(run_pics));
            } else {
                CHECK(untouched_of(region) == untouched_of(stream_without_pictures));
            }
            CHECK(flacwrite::payload_of(region, flacwrite::parse_chain(region), 4) == flacwrite::payload_of(stream, flacwrite::parse_chain(stream), 4));
        } else if (!new_pics.live.empty()) {
            CHECK(untouched_but_pictures(region) == untouched_but_pictures(stream));
            CHECK(picture_payloads(region) == pictest::flac_payloads(new_pics));
        } else {
            CHECK(untouched_of(region) == untouched_of(stream));
        }
        // the frames, as the library names the audio
        CHECK(audio_bytes(back, after) == frames);

        // each change reads back
        if (is_comment) {
            const int64_t tag = tag_of_type(back, AG4_TAG_VORBIS_COMMENT);
            if (tag_removed) {
                CHECK(tag == 0);
            } else {
                REQUIRE(tag != 0);
                const CommentRead now = read_comment(back, tag);
                std::map<std::string, std::vector<std::string>> expected;
                if (title) expected["TITLE"] = {*title};
                if (artist) expected["ARTIST"] = {*artist};
                if (!extra.empty()) expected["AG4TEST"] = extra;
                if (target == Comment && !recreated) expected["ALBUM"] = {"Keep"};
                CHECK(now.fields == expected);
                size_t fields = 0;
                for (const auto& entry : expected) fields += entry.second.size();
                CHECK(now.count == 1 + fields);   // the vendor and the fields, no stray item
                if (target == Comment && !recreated) CHECK(now.vendor == "ref");
                else CHECK(now.vendor.rfind("AudioGenie4 ", 0) == 0);
            }
        } else if (target == Pictures) {
            CHECK(count_of_type(back, AG4_TAG_FLAC_PICTURES) == (run_pics.live.empty() ? 0u : 1u));   // one run, never two (P12)
            if (!run_pics.live.empty()) pictest::check_tag_pictures(back.file, tag_of_type(back, AG4_TAG_FLAC_PICTURES), run_pics);
        } else {
            const int32_t kind = target == V2 ? AG4_TAG_ID3V2_3 : AG4_TAG_ID3V1;
            const int64_t tag = tag_of_kind(back, kind);
            if (tag_removed) {
                CHECK(tag == 0);
            } else {
                REQUIRE(tag != 0);
                CHECK(tag_field(back, tag, AG4_FIELD_TITLE) == v_title);
                if (target == V2) pictest::check_tag_pictures(back.file, tag, front_pics);
            }
        }
        // the tags not named are still there for the reader
        if (!is_comment && has_comment) CHECK(tag_of_type(back, AG4_TAG_VORBIS_COMMENT) != 0);
        if (target != V2 && has_v2) CHECK(tag_of_kind(back, AG4_TAG_ID3V2_3) != 0);
        if (target != V1 && has_v1) CHECK(tag_of_type(back, AG4_TAG_ID3V1) != 0);
        if (target != Pictures && has_pictures) CHECK(tag_of_type(back, AG4_TAG_FLAC_PICTURES) != 0);
        // the pictures not named read back as they were, a new run as the calls made it, and the count is the predicted one
        if (target != Pictures && has_pictures) pictest::check_tag_pictures(back.file, tag_of_type(back, AG4_TAG_FLAC_PICTURES), run_pics);
        if (!new_pics.live.empty()) {
            CHECK(count_of_type(back, AG4_TAG_FLAC_PICTURES) == 1u);
            pictest::check_tag_pictures(back.file, tag_of_type(back, AG4_TAG_FLAC_PICTURES), new_pics);
        }
        CHECK(pictest::read_pictures(back.file).size() == predicted);
    }
    INFO("picture mode runs " << picture_mode_runs << " new runs " << new_runs << " adds " << pic_counts.adds << " removals by picture " << pic_counts.removals_by_picture
                              << " by item " << pic_counts.removals_by_item << " replaces " << pic_counts.replaces << " tags refused " << pic_counts.refused_tags
                              << " saves refused " << pic_counts.refused_saves);
    CHECK(picture_mode_runs > 30);
    CHECK(new_runs > 30);
    CHECK(front_runs > 20);
    CHECK(pic_counts.adds > 100);
    CHECK(pic_counts.removals_by_picture > 15);
    CHECK(pic_counts.removals_by_item > 15);
    CHECK(pic_counts.replaces > 10);
    CHECK(pic_counts.refused_tags > 10);
    CHECK(pic_counts.refused_saves > 5);
    INFO("field calls " << field_calls << " recreated " << recreated_runs);
    CHECK(field_calls > 150);
    CHECK(recreated_runs > 5);
}

// ---- Tag-level FLAC, the fix wave of the final review.  Every result is read back through a second ag4_open.
TEST_CASE("tag edit: FLAC: Year and Date in one batch: the later call wins, a set or a removal, in both orders (D1)", "[tag-edit][flac]") {
    enum Step { SetDate, SetYear, RemoveDate, RemoveYear };
    struct Case {
        std::vector<Step> steps;
        Items expected;
    };
    const std::vector<Case> cases = {
        {{SetDate, SetYear}, {"|ref", "DATE=1999", "ALBUM=Keep"}},
        {{SetYear, SetDate}, {"|ref", "DATE=2001", "ALBUM=Keep"}},
        {{RemoveDate, SetYear}, {"|ref", "DATE=1999", "ALBUM=Keep"}},
        {{RemoveYear, SetDate}, {"|ref", "DATE=2001", "ALBUM=Keep"}},
        {{SetYear, RemoveDate}, {"|ref", "ALBUM=Keep"}},
        {{SetDate, RemoveYear}, {"|ref", "ALBUM=Keep"}},
    };
    for (size_t n = 0; n < cases.size(); ++n) {
        INFO("case " << n);
        Disk d(flac_with({comment_block({"DATE=2000", "ALBUM=Keep"}), fbl::padding(300)}), "song.flac");
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
            for (const Step s : cases[n].steps) {
                ag4_status st = AG4_OK;
                switch (s) {
                    case SetDate: st = ag4_set_tag_field(h.file, tag, AG4_FIELD_DATE, "2001", nullptr); break;
                    case SetYear: st = ag4_set_tag_field(h.file, tag, AG4_FIELD_YEAR, "1999", nullptr); break;
                    case RemoveDate: st = ag4_remove_tag_field(h.file, tag, AG4_FIELD_DATE, nullptr); break;
                    case RemoveYear: st = ag4_remove_tag_field(h.file, tag, AG4_FIELD_YEAR, nullptr); break;
                }
                REQUIRE(st == AG4_OK);
            }
            REQUIRE(saved(save_quietly(h)));
        }
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(comment_items(back) == cases[n].expected);
    }
}

TEST_CASE("tag edit: FLAC: a field call keeps an Opaque field of its names byte for byte", "[tag-edit][flac]") {
    const auto payload_after = [](const std::vector<std::string>& fields, auto calls, std::string* title) {
        Disk d(flac_with({comment_block(fields), fbl::padding(300)}), "song.flac");
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            calls(h, tag_of_type(h, AG4_TAG_VORBIS_COMMENT));
            REQUIRE(saved(save_quietly(h)));
        }
        const Bytes after = d.contents();
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        *title = tag_field(back, tag_of_type(back, AG4_TAG_VORBIS_COMMENT), AG4_FIELD_TITLE);
        return flacwrite::payload_of(after, flacwrite::parse_chain(after), 4);
    };
    const auto set_title = [](const Handle& h, int64_t tag) { REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK); };
    const auto remove_title = [](const Handle& h, int64_t tag) { REQUIRE(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_OK); };
    std::string title;
    CHECK(payload_after({"TITLE", "ALBUM=Keep"}, set_title, &title) == comment_block({"TITLE", "ALBUM=Keep", "TITLE=x"}).payload);
    CHECK(title == "x");
    CHECK(payload_after({"TITLE", "TITLE=b", "ALBUM=Keep"}, set_title, &title) == comment_block({"TITLE", "TITLE=x", "ALBUM=Keep"}).payload);
    CHECK(title == "x");
    CHECK(payload_after({"TITLE", "TITLE=b", "ALBUM=Keep"}, remove_title, &title) == comment_block({"TITLE", "ALBUM=Keep"}).payload);
    CHECK(title == "<NotFound>");
}

TEST_CASE("tag edit: FLAC: a set by key on a damaged comment is refused at the call and changes nothing (rule 9)", "[tag-edit][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=t"}, 5), fbl::padding(300)});   // five fields declared, one there
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    REQUIRE(tag != 0);
    int64_t item = 77;
    CHECK(ag4_set_item_text(h.file, tag, "NEW", nullptr, nullptr, "x", &item, nullptr) == AG4_UNSUPPORTED);
    CHECK(item == 77);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    CHECK(d.contents() == original);
}

TEST_CASE("tag edit: FLAC: ag4_remove_item of a field a field call dropped changes nothing (P4)", "[tag-edit][flac]") {
    Disk d(flac_with({comment_block({"YEAR=1999", "DATE=2001", "ALBUM=Keep"}), fbl::padding(300)}), "song.flac");
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        const int64_t date = items_named(h, tag, "DATE").at(0);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_YEAR, "2020", nullptr) == AG4_OK);   // the set is DATE, YEAR: YEAR is rewritten, DATE is dropped
        REQUIRE(ag4_remove_item(h.file, date, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(comment_items(back) == Items{"|ref", "DATE=2020", "ALBUM=Keep"});
}

TEST_CASE("tag edit property: FLAC without padding and PaddingFlac 0: the block that carries the last flag changes, every other byte stays", "[tag-edit][property][flac]") {
    const Bytes png{std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47}};
    const fbl::Block app = fbl::application("abcd", Bytes{std::byte{1}, std::byte{2}, std::byte{3}});
    const fbl::Block comment = fbl::vorbis_comment("ref", {"TITLE=Old", "ALBUM=Keep"});
    const fbl::Block picture = fbl::picture(3, "image/png", "", 1, 1, 24, 0, png);
    const int32_t v = ag4_version();
    const std::string vendor = "AudioGenie4 " + std::to_string(v / 10000) + "." + std::to_string(v / 100 % 100) + "." + std::to_string(v % 100);
    const fbl::Block fresh = fbl::vorbis_comment(vendor, {"TITLE=New"});

    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_PADDING_FLAC, 0, nullptr) == AG4_OK);
    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.config = config;

    enum Target { RemoveComment, RemovePictures, NewComment };
    int runs = 0;
    for (const bool has_app : {false, true})
        for (const bool has_comment : {false, true})
            for (const bool has_pictures : {false, true})
                for (const bool pictures_first : {false, true}) {
                    if (pictures_first && !(has_comment && has_pictures)) continue;
                    for (const Target target : {RemoveComment, RemovePictures, NewComment}) {
                        if ((target == RemoveComment && !has_comment) || (target == RemovePictures && !has_pictures) || (target == NewComment && has_comment)) continue;
                        std::vector<fbl::Block> before, expected;
                        if (target == NewComment) expected.push_back(fresh);
                        const auto add = [&](const fbl::Block& b, bool goes) {
                            before.push_back(b);
                            if (!goes) expected.push_back(b);
                        };
                        if (has_app) add(app, false);
                        if (has_pictures && pictures_first) add(picture, target == RemovePictures);
                        if (has_comment) add(comment, target == RemoveComment);
                        if (has_pictures && !pictures_first) add(picture, target == RemovePictures);
                        INFO("app/comment/pictures/pictures first " << has_app << has_comment << has_pictures << pictures_first << " target " << target);
                        Disk d(flac_with(before), "song.flac");
                        {
                            Handle h;
                            REQUIRE(open(h, d.path, &options) == AG4_OK);
                            int64_t named = 0;
                            if (target == RemoveComment) REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_VORBIS_COMMENT), nullptr) == AG4_OK);
                            if (target == RemovePictures) REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_FLAC_PICTURES), nullptr) == AG4_OK);
                            if (target == NewComment) {
                                REQUIRE(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &named, nullptr) == AG4_OK);
                                REQUIRE(ag4_set_tag_field(h.file, named, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
                            }
                            REQUIRE(saved(save_quietly(h)));
                        }
                        const Bytes after = d.contents();
                        CHECK(flacwrite::chain_is_valid(flacwrite::parse_chain(after)));
                        CHECK(after == flac_with(expected));   // the last flag is part of the bytes: exactly the final block of the new chain carries it
                        Handle back;
                        REQUIRE(open(back, d.path) == AG4_OK);
                        ++runs;
                    }
                }
    CHECK(runs > 10);
    ag4_config_free(config);
}

// ---- writing per tag in WAV files (step 4b, plan 2026-11-11-tag-level-wav.md, Task 6)

namespace {

namespace rb = testsupport::riffb;
namespace ww = wavwrite;

using WavItems = std::vector<std::pair<std::string, std::string>>;

rb::Chunk info_list(const WavItems& items, bool big = false) {
    std::vector<rb::Chunk> subs;
    for (const auto& [id, value] : items) subs.push_back(rb::zstr(id, value));
    return rb::list("INFO", subs, big);
}

rb::Chunk junk_chunk(size_t payload) { return rb::Chunk{"JUNK", Bytes(payload), {}}; }

// The file: fmt, `middle`, the wave data; RF64 and BW64 get a ds64 chunk with the real size of the form.
Bytes wav_form(rb::Form form, const std::vector<rb::Chunk>& middle) {
    const bool big = form == rb::Form::Rifx, sixty_four = form == rb::Form::Rf64 || form == rb::Form::Bw64;
    const auto build = [&](uint64_t riff_size) {
        std::vector<rb::Chunk> cs;
        if (sixty_four) cs.push_back(rb::ds64(riff_size, 400, form == rb::Form::Bw64 ? 0 : 100));
        cs.push_back(rb::fmt_pcm(2, 44100, 16, 1, big));
        for (const rb::Chunk& c : middle) cs.push_back(c);
        cs.push_back(rb::data(rb::pcm_payload(100, 2, 16, big)));
        return rb::file(form, cs);
    };
    Bytes f = build(0);
    if (sixty_four) f = build(f.size() - 8);
    return f;
}

// The chunks of the form that begins at `begin` without those named in `skip`, as (id, payload): what a save of a tag must not touch.
std::vector<std::pair<std::string, Bytes>> kept_chunks(const Bytes& file, uint64_t begin, const std::set<std::string>& skip) {
    const ww::Form f = ww::parse_form(file, begin);
    std::vector<std::pair<std::string, Bytes>> out;
    for (const ww::ParsedChunk& c : f.chunks)
        if (!skip.count(c.id)) out.emplace_back(c.id, ww::payload(file, c));
    return out;
}

std::vector<std::string> chunk_ids(const Bytes& file, uint64_t begin = 0) {
    std::vector<std::string> out;
    for (const ww::ParsedChunk& c : ww::parse_form(file, begin).chunks) out.push_back(c.id);
    return out;
}

std::string error_message(ag4_error* e) {
    int32_t needed = 0;
    if (ag4_error_message(e, nullptr, 0, &needed) != AG4_OK) return {};
    std::string message(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_error_message(e, message.data(), needed, &needed) == AG4_OK);
    while (!message.empty() && message.back() == '\0') message.pop_back();
    return message;
}

// The text of the first item of the key, or "<none>".
std::string item_of(const Handle& h, int64_t tag, const std::string& key) {
    const std::vector<int64_t> ids = items_named(h, tag, key);
    return ids.empty() ? "<none>" : item_text(h, ids.front(), 0);
}

Handle& open_wav(Handle& h, const Disk& d, const ag4_call_options* options = nullptr) {
    REQUIRE(open(h, d.path, options) == AG4_OK);
    return h;
}

// The ID3v2 tag with a version: the total size, then title and artist.
Bytes id3_tag_v(int version, size_t total = 300) { return wc::id3v2_tag(total, "Chunk title", "Chunk artist", version); }

Bytes bytes_of_text(const std::string& s) {
    Bytes out;
    for (const char c : s) out.push_back(static_cast<std::byte>(c));
    return out;
}

const WavItems kOldInfo = {{"INAM", "Old One"}, {"IART", "Abc"}, {"ICRD", "2020-05-17"}};   // a list of 60 bytes

}  // namespace

TEST_CASE("tag edit wav: title and artist in the INFO list, in place, and nothing else moves", "[tag-edit][wav]") {
    const Bytes original = wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)});
    Disk d(original, "song.wav");
    Handle h;
    open_wav(h, d);
    const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
    REQUIRE(info != 0);
    CHECK(tag_field(h, info, AG4_FIELD_TITLE) == "Old One");
    REQUIRE(ag4_set_tag_field(h.file, info, AG4_FIELD_TITLE, "New Title", nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, info, AG4_FIELD_ARTIST, "", nullptr) == AG4_OK);   // Q11: the subchunk stays, an empty one
    CHECK(d.contents() == original);                                                       // nothing happens before the save
    ag4_save_report r = fresh_report();
    REQUIRE(saved(ag4_save_changes(h.file, nullptr, &r, nullptr)));
    CHECK(r.strategy == AG4_SAVE_IN_PLACE);
    const Bytes after = d.contents();
    CHECK(after == wav_form(rb::Form::Riff, {info_list({{"INAM", "New Title"}, {"IART", ""}, {"ICRD", "2020-05-17"}}), junk_chunk(100)}));
    CHECK(kept_chunks(after, 0, {"LIST", "JUNK"}) == kept_chunks(original, 0, {"LIST", "JUNK"}));
    const int64_t back = tag_of_type(h, AG4_TAG_RIFF_INFO);
    CHECK(tag_field(h, back, AG4_FIELD_TITLE) == "New Title");
    int32_t n = -1;
    REQUIRE(ag4_get_tag_field_count(h.file, back, AG4_FIELD_ARTIST, &n, nullptr) == AG4_OK);
    CHECK(n == 0);
    CHECK(items_named(h, back, "IART").size() == 1);
    Handle second;   // a second open reads the same
    open_wav(second, d);
    CHECK(tag_field(second, tag_of_type(second, AG4_TAG_RIFF_INFO), AG4_FIELD_TITLE) == "New Title");
}

TEST_CASE("tag edit wav: Year and Date share ICRD, the later call decides (P1)", "[tag-edit][wav]") {
    const auto date_after = [&](const std::vector<std::pair<int32_t, const char*>>& calls) {
        Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
        for (const auto& [field, value] : calls) REQUIRE(ag4_set_tag_field(h.file, info, field, value, nullptr) == AG4_OK);
        REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
        return item_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "ICRD");
    };
    CHECK(date_after({{AG4_FIELD_DATE, "2021-01-02"}, {AG4_FIELD_YEAR, "1999"}}) == "1999-01-02");   // a year after a date keeps the rest of the date
    CHECK(date_after({{AG4_FIELD_YEAR, "1999"}, {AG4_FIELD_DATE, "2021-01-02"}}) == "2021-01-02");   // a date writes the whole value
    CHECK(date_after({{AG4_FIELD_YEAR, "1999"}}) == "1999-05-17");
    CHECK(date_after({{AG4_FIELD_YEAR, "99"}}) == "99");                                              // not four digits: the whole value
    {   // a removal of either removes ICRD
        Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        REQUIRE(ag4_remove_tag_field(h.file, tag_of_type(h, AG4_TAG_RIFF_INFO), AG4_FIELD_YEAR, nullptr) == AG4_OK);
        REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
        CHECK(item_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "ICRD") == "<none>");
    }
}

TEST_CASE("tag edit wav: a set by key appends a subchunk, or changes the first of two (P2)", "[tag-edit][wav]") {
    {
        Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, info, "IXYZ", "", nullptr, "x", &item, nullptr) == AG4_OK);
        CHECK(item != 0);
        ag4_error* e = nullptr;
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_OK_WITH_WARNINGS);
        ag4_error_free(e);
        CHECK(messages_of(h).find("the INFO ID IXYZ is not registered in RIFF 1.0") != std::string::npos);
        const int64_t back = tag_of_type(h, AG4_TAG_RIFF_INFO);
        CHECK(item_of(h, back, "IXYZ") == "x");
        const std::vector<int64_t> ids = item_ids(h, back);
        CHECK(item_string(h, ids.back(), AG4_ITEM_KEY) == "IXYZ");   // at the end of the list
    }
    {
        Disk d(wav_form(rb::Form::Riff, {info_list({{"INAM", "First"}, {"INAM", "Second"}, {"IART", "Abc"}}), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
        const std::vector<int64_t> names = items_named(h, info, "INAM");
        REQUIRE(names.size() == 2);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, info, "INAM", "", nullptr, "Changed", &item, nullptr) == AG4_OK);
        CHECK(item == names[0]);   // the ID of the live subchunk the call changes
        ag4_error* e = nullptr;
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_OK_WITH_WARNINGS);
        ag4_error_free(e);
        const std::string messages = messages_of(h);
        CHECK(messages.find("the INFO list holds 1 further subchunks INAM: only the first was changed") != std::string::npos);
        CHECK(messages.find("not registered") == std::string::npos);
        const int64_t back = tag_of_type(h, AG4_TAG_RIFF_INFO);
        const std::vector<int64_t> after = items_named(h, back, "INAM");
        REQUIRE(after.size() == 2);
        CHECK(item_text(h, after[0], 0) == "Changed");
        CHECK(item_text(h, after[1], 0) == "Second");
    }
}

TEST_CASE("tag edit wav: what an INFO list cannot take is refused at the call and changes nothing (P2)", "[tag-edit][wav]") {
    Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)}), "song.wav");
    Handle h;
    open_wav(h, d);
    const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
    const std::vector<int64_t> names = items_named(h, info, "INAM");
    REQUIRE(names.size() == 1);
    const uint8_t some[] = {1, 2};
    CHECK(ag4_append_item_text(h.file, names[0], "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_item_bytes(h.file, info, "INAM", "", some, 2, nullptr, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_item_bytes(h.file, info, "IKEY", "", some, 2, nullptr, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_item_text(h.file, info, "ABC", "", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);      // three bytes
    CHECK(ag4_set_item_text(h.file, info, "ABCDE", "", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);    // five
    CHECK(ag4_set_item_text(h.file, info, "A-CD", "", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);     // not a letter or digit for a new subchunk
    CHECK(ag4_set_item_text(h.file, info, "A CD", "", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);     // a blank inside
    CHECK(ag4_set_item_text(h.file, info, "inam", "", nullptr, "x", nullptr, nullptr) == AG4_OK);                   // byte for byte: a new subchunk, "inam" is no other ID's
    CHECK(ag4_discard_changes(h.file, nullptr) == AG4_OK);
    CHECK(ag4_set_item_text(h.file, info, "INAM", "a description", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_item_text(h.file, info, "INAM", "", "eng", "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_tag_field(h.file, info, AG4_FIELD_RATING, "1", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_tag_field(h.file, info, AG4_FIELD_LYRICS, "1", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_tag_field(h.file, info, AG4_FIELD_RATING, nullptr) == AG4_UNSUPPORTED);
    int32_t changed = -1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
}

TEST_CASE("tag edit wav: the last subchunk removed makes the list JUNK, a field dropped from the set refuses a replace (N2, P3)", "[tag-edit][wav]") {
    {
        const Bytes original = wav_form(rb::Form::Riff, {info_list({{"IART", "x"}}), junk_chunk(100)});
        Disk d(original, "song.wav");
        Handle h;
        open_wav(h, d);
        const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
        const std::vector<int64_t> items = item_ids(h, info);
        REQUIRE(items.size() == 1);
        REQUIRE(ag4_remove_item(h.file, items[0], nullptr) == AG4_OK);
        CHECK(ag4_remove_item(h.file, items[0], nullptr) == AG4_NOT_FOUND);   // rule 5
        ag4_save_report r = fresh_report();
        REQUIRE(saved(ag4_save_changes(h.file, nullptr, &r, nullptr)));
        CHECK(r.strategy == AG4_SAVE_IN_PLACE);
        CHECK(messages_of(h).find("the INFO list holds no subchunk after the changes: it was removed") != std::string::npos);
        CHECK(d.contents() == wav_form(rb::Form::Riff, {junk_chunk(122)}));   // the list and its room, one JUNK of the same length
        CHECK(tag_of_type(h, AG4_TAG_RIFF_INFO) == 0);
    }
    {
        const Bytes original = wav_form(rb::Form::Riff, {info_list({{"INAM", "A"}, {"INAM", "B"}, {"IART", "x"}}), junk_chunk(100)});
        Disk d(original, "song.wav");
        Handle h;
        open_wav(h, d);
        const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
        const std::vector<int64_t> names = items_named(h, info, "INAM");
        REQUIRE(names.size() == 2);
        REQUIRE(ag4_remove_tag_field(h.file, info, AG4_FIELD_TITLE, nullptr) == AG4_OK);   // both go
        REQUIRE(ag4_replace_item_text(h.file, names[1], "changed", nullptr) == AG4_OK);     // refused at the save (P3), as in the Vorbis comment
        ag4_error* e = nullptr;
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_UNSUPPORTED);
        CHECK(error_message(e).find("removed by a field change in this set of changes") != std::string::npos);
        ag4_error_free(e);
        CHECK(d.contents() == original);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, info, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_item(h.file, names[1], nullptr) == AG4_OK);                       // a removal of a dropped one changes nothing more
        REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
        const int64_t back = tag_of_type(h, AG4_TAG_RIFF_INFO);
        CHECK(items_named(h, back, "INAM").empty());
        CHECK(items_named(h, back, "IART").size() == 1);
    }
    {   // a set by key after the removal makes a new subchunk
        Disk d(wav_form(rb::Form::Riff, {info_list({{"INAM", "A"}, {"INAM", "B"}, {"IART", "x"}}), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
        REQUIRE(ag4_remove_tag_field(h.file, info, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(h.file, info, "INAM", "", nullptr, "Again", &item, nullptr) == AG4_OK);
        REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
        const int64_t back = tag_of_type(h, AG4_TAG_RIFF_INFO);
        REQUIRE(items_named(h, back, "INAM").size() == 1);
        CHECK(item_of(h, back, "INAM") == "Again");
    }
}

TEST_CASE("tag edit wav: an INFO list is created, never beside one that stays (P8, P10)", "[tag-edit][wav]") {
    {   // a file without a list: the list stands in front of the wave data
        const Bytes original = wav_form(rb::Form::Riff, {});
        Disk d(original, "song.wav");
        Handle h;
        open_wav(h, d);
        int64_t tag = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_OK);
        CHECK(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_UNSUPPORTED);   // one new list only
        int64_t second = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &second, nullptr) == AG4_OK);           // the chunk is another type
        REQUIRE(ag4_remove_tag(h.file, second, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        REQUIRE(saved(ag4_save_changes(h.file, nullptr, &r, nullptr)));
        CHECK(r.strategy == AG4_SAVE_REBUILD);
        const std::vector<std::string> ids = chunk_ids(d.contents());
        REQUIRE(ids.size() >= 3);
        CHECK(ids.front() == "fmt ");
        CHECK(ids[1] == "LIST");
        CHECK(ids.back() == "data");
        CHECK(kept_chunks(d.contents(), 0, {"LIST", "JUNK"}) == kept_chunks(original, 0, {"LIST", "JUNK"}));
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_RIFF_INFO), AG4_FIELD_TITLE) == "New");
    }
    {   // a file with a list: refused; after the removal of it allowed, and the new list stands where the old one stood
        const Bytes original = wav_form(rb::Form::Riff, {rb::fact(100), info_list(kOldInfo), junk_chunk(100)});
        Disk d(original, "song.wav");
        Handle h;
        open_wav(h, d);
        int64_t tag = 0;
        ag4_error* e = nullptr;
        CHECK(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, &e) == AG4_UNSUPPORTED);
        CHECK(error_message(e).find("WAV file holds an INFO list") != std::string::npos);
        ag4_error_free(e);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_RIFF_INFO), nullptr) == AG4_OK);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, "INAM", "", nullptr, "Fresh", nullptr, nullptr) == AG4_OK);
        REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
        const std::vector<std::string> ids = chunk_ids(d.contents());
        CHECK(ids[0] == "fmt ");
        CHECK(ids[1] == "fact");
        CHECK(ids[2] == "LIST");   // where the old one stood
        CHECK(ids.back() == "data");
        CHECK(std::count(ids.begin(), ids.end(), "LIST") == 1);
        CHECK(item_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "INAM") == "Fresh");
    }
    {   // the types a WAV file cannot create (P10)
        for (int32_t type = AG4_TAG_NONE + 1; type <= AG4_TAG_ASF_METADATA; ++type) {
            Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)}), "song.wav");
            Handle h;
            open_wav(h, d);
            // the INFO list is in the file: remove it, so that only the type decides
            REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_RIFF_INFO), nullptr) == AG4_OK);
            int64_t tag = 0;
            const bool allowed = type == AG4_TAG_RIFF_INFO || type == AG4_TAG_ID3V2_3 || type == AG4_TAG_ID3V2_4 || type == AG4_TAG_ID3V2_IN_CONTAINER ||
                                 type == AG4_TAG_ID3V1 || type == AG4_TAG_APE1 || type == AG4_TAG_APE2;   // behind the form (A2)
            INFO("type " << type);
            CHECK(ag4_add_tag(h.file, type, &tag, nullptr) == (allowed ? AG4_OK : AG4_UNSUPPORTED));
        }
    }
}

TEST_CASE("tag edit wav: an id3 chunk is created beside a front ID3v2 tag, one only, with its version (P10, Q8)", "[tag-edit][wav]") {
    const Bytes front = id3_tag_v(3);
    const Bytes form = wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)});
    const Bytes original = wc::mb::cat({front, form});
    Disk d(original, "song.wav");
    Handle h;
    open_wav(h, d);
    REQUIRE(tag_of_type(h, AG4_TAG_ID3V2_3) != 0);   // the front tag
    int64_t tag = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &tag, nullptr) == AG4_OK);   // two types: allowed
    int64_t other = 0;
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &other, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &other, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_IN_CONTAINER, &other, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "In the chunk", nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(saved(ag4_save_changes(h.file, nullptr, &r, nullptr)));
    CHECK(r.strategy == AG4_SAVE_REBUILD);
    const Bytes after = d.contents();
    CHECK(part(after, 0, front.size()) == front);   // the front tag is byte for byte what it was
    const int64_t chunk = tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER);
    REQUIRE(chunk != 0);
    CHECK(info_of(h, chunk).version_major == 4);
    CHECK(tag_field(h, chunk, AG4_FIELD_TITLE) == "In the chunk");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "Chunk title");
    CHECK(kept_chunks(after, front.size(), {"LIST", "JUNK", "id3 "}) == kept_chunks(form, 0, {"LIST", "JUNK"}));
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &other, nullptr) == AG4_UNSUPPORTED);   // the file holds the chunk now
}

TEST_CASE("tag edit wav: the type of the new chunk, or the option, gives its version (P12)", "[tag-edit][wav]") {
    for (const int option : {3, 4}) {
        Disk d(wav_form(rb::Form::Riff, {}), "song.wav");
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_ID3V2_VERSION, option, nullptr) == AG4_OK);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.config = config;
        {
            Handle h;
            open_wav(h, d, &o);
            int64_t tag = 0;
            REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_IN_CONTAINER, &tag, nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
            REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
            INFO("option " << option);
            CHECK(info_of(h, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER)).version_major == option);
        }
        ag4_config_free(config);
    }
}

TEST_CASE("tag edit wav: the id3 chunk keeps its version, takes fields and items, and goes with its last frame (P12, N2)", "[tag-edit][wav]") {
    for (const int version : {3, 4}) {
        const Bytes original = wav_form(rb::Form::Riff, {rb::id3(id3_tag_v(version)), junk_chunk(100)});
        {
            Disk d(original, "song.wav");
            Handle h;
            open_wav(h, d);
            const int64_t chunk = tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER);
            REQUIRE(chunk != 0);
            REQUIRE(info_of(h, chunk).version_major == version);
            REQUIRE(ag4_set_tag_field(h.file, chunk, AG4_FIELD_TITLE, "Changed", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, chunk, "TALB", "", nullptr, "An album", nullptr, nullptr) == AG4_OK);
            ag4_save_report r = fresh_report();
            REQUIRE(saved(ag4_save_changes(h.file, nullptr, &r, nullptr)));
            CHECK(r.strategy == AG4_SAVE_IN_PLACE);   // within the window of the chunk and its room
            const int64_t back = tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER);
            CHECK(info_of(h, back).version_major == version);
            CHECK(tag_field(h, back, AG4_FIELD_TITLE) == "Changed");
            CHECK(tag_field(h, back, AG4_FIELD_ARTIST) == "Chunk artist");
            CHECK(tag_field(h, back, AG4_FIELD_ALBUM) == "An album");
            CHECK(kept_chunks(d.contents(), 0, {"id3 ", "JUNK"}) == kept_chunks(original, 0, {"id3 ", "JUNK"}));
            CHECK(d.contents().size() == original.size());
        }
        {   // every frame removed: the chunk becomes JUNK
            Disk d(original, "song.wav");
            Handle h;
            open_wav(h, d);
            const int64_t chunk = tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER);
            for (const int64_t item : item_ids(h, chunk)) REQUIRE(ag4_remove_item(h.file, item, nullptr) == AG4_OK);
            REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
            CHECK(messages_of(h).find("the ID3v2 tag holds no frame after the changes: the chunk was removed") != std::string::npos);
            CHECK(tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER) == 0);
            CHECK(chunk_ids(d.contents()) == (std::vector<std::string>{"fmt ", "JUNK", "data"}));
            CHECK(d.contents().size() == original.size());
        }
    }
}

TEST_CASE("tag edit wav: a chunk that holds no readable tag refuses a new id3 chunk with its position (C2)", "[tag-edit][wav]") {
    Disk d(wav_form(rb::Form::Riff, {rb::Chunk{"id3 ", Bytes(40, std::byte{0x55}), {}}, junk_chunk(100)}), "song.wav");
    Handle h;
    open_wav(h, d);
    CHECK(tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER) == 0);
    int64_t tag = 0;
    ag4_error* e = nullptr;
    CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &tag, &e) == AG4_UNSUPPORTED);
    CHECK(error_message(e).find("chunk holds no readable ID3v2 tag") != std::string::npos);
    ag4_error_free(e);
    CHECK(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_OK);   // an INFO list is no concern of it
}

TEST_CASE("tag edit wav: a removal of a tag of the form is one JUNK chunk in place, also under InPlaceOnly (P7, P11)", "[tag-edit][wav]") {
    const rb::Chunk bext = rb::bext(rb::BextSpec{});
    const rb::Chunk info = info_list(kOldInfo);
    const rb::Chunk id3 = rb::id3(id3_tag_v(3));
    const rb::Chunk disp = rb::disp(1, bytes_of_text("hello world!"));
    const Bytes original = wav_form(rb::Form::Riff, {bext, info, junk_chunk(100), id3, disp});
    const std::vector<std::string> before = chunk_ids(original);
    const std::vector<std::pair<int32_t, size_t>> targets = {{AG4_TAG_RIFF_BEXT, 1}, {AG4_TAG_RIFF_INFO, 2}, {AG4_TAG_ID3V2_IN_CONTAINER, 4}, {AG4_TAG_RIFF_DISP, 5}};
    for (const auto& [type, index] : targets) {
        INFO("tag type " << type);
        Disk d(original, "song.wav");
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY, nullptr) == AG4_OK);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.config = config;
        {
            Handle h;
            open_wav(h, d, &o);
            REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, type), nullptr) == AG4_OK);
            ag4_save_report r = fresh_report();
            const ag4_status st = ag4_save_changes(h.file, nullptr, &r, nullptr);
            REQUIRE(saved(st));
            CHECK(r.strategy == AG4_SAVE_IN_PLACE);
            CHECK((type == AG4_TAG_RIFF_BEXT) == (st == AG4_OK_WITH_WARNINGS));
            if (type == AG4_TAG_RIFF_BEXT) CHECK(messages_of(h).find("the file is no Broadcast Wave file any more") != std::string::npos);
            CHECK(tag_of_type(h, type) == 0);
        }
        const Bytes after = d.contents();
        CHECK(after.size() == original.size());
        const std::vector<std::string> ids = chunk_ids(after);
        // the chunk (with the room behind it) became one JUNK chunk; everything else is where it was
        std::vector<std::string> expected = before;
        expected[index] = "JUNK";
        if (type == AG4_TAG_RIFF_INFO) expected.erase(expected.begin() + 3);   // the INFO list and the JUNK behind it are one JUNK
        CHECK(ids == expected);
        const std::set<std::string> skip = {"bext", "LIST", "id3 ", "DISP", "JUNK"};
        CHECK(kept_chunks(after, 0, skip) == kept_chunks(original, 0, skip));
        ag4_config_free(config);
    }
}

TEST_CASE("tag edit wav: bext, cart and DISP take no field and no item (P11)", "[tag-edit][wav]") {
    Disk d(wav_form(rb::Form::Riff, {rb::bext(rb::BextSpec{}), rb::cart(rb::CartSpec{}), rb::disp(1, bytes_of_text("hello world!")), junk_chunk(10)}), "song.wav");
    Handle h;
    open_wav(h, d);
    const uint8_t some[] = {1};
    for (const int32_t type : {AG4_TAG_RIFF_BEXT, AG4_TAG_RIFF_CART, AG4_TAG_RIFF_DISP}) {
        INFO("tag type " << type);
        const int64_t tag = tag_of_type(h, type);
        REQUIRE(tag != 0);
        CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_set_item_text(h.file, tag, "TITL", "", nullptr, "x", nullptr, nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_set_item_bytes(h.file, tag, "TITL", "", some, 1, nullptr, nullptr) == AG4_UNSUPPORTED);
        for (const int64_t item : item_ids(h, tag)) {
            CHECK(ag4_replace_item_text(h.file, item, "x", nullptr) == AG4_UNSUPPORTED);
            CHECK(ag4_append_item_text(h.file, item, "x", nullptr) == AG4_UNSUPPORTED);
            CHECK(ag4_remove_item(h.file, item, nullptr) == AG4_UNSUPPORTED);
        }
    }
    int32_t changed = -1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
}

TEST_CASE("tag edit wav: the ID3v2 tag in front and the ID3v1 tag behind change per tag, the form stays byte for byte (P13)", "[tag-edit][wav]") {
    const Bytes front = id3_tag_v(3);
    const Bytes form = wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)});
    const Bytes original = wc::mb::cat({front, form, wc::id3v1_tag("V1 title", "V1 artist")});
    Disk d(original, "song.wav");
    Handle h;
    open_wav(h, d);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "Front new", nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "Back new", nullptr) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(saved(ag4_save_changes(h.file, nullptr, &r, nullptr)));
    CHECK(r.strategy == AG4_SAVE_IN_PLACE);
    const Bytes after = d.contents();
    REQUIRE(after.size() == original.size());
    CHECK(part(after, front.size(), form.size()) == form);   // the form, byte for byte
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "Front new");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "Back new");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_ARTIST) == "V1 artist");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_RIFF_INFO), AG4_FIELD_TITLE) == "Old One");
    // an APE tag behind the form changes and is removed per tag as well
    Disk d2(wc::mb::cat({form, wc::ape_tag("Title", "Ape title")}), "song.wav");
    Handle h2;
    open_wav(h2, d2);
    REQUIRE(ag4_set_tag_field(h2.file, tag_of_type(h2, AG4_TAG_APE2), AG4_FIELD_TITLE, "Ape new", nullptr) == AG4_OK);
    REQUIRE(saved(ag4_save_changes(h2.file, nullptr, nullptr, nullptr)));
    CHECK(tag_field(h2, tag_of_type(h2, AG4_TAG_APE2), AG4_FIELD_TITLE) == "Ape new");
    CHECK(part(d2.contents(), 0, form.size()) == form);
    REQUIRE(ag4_remove_tag(h2.file, tag_of_type(h2, AG4_TAG_APE2), nullptr) == AG4_OK);
    REQUIRE(saved(ag4_save_changes(h2.file, nullptr, nullptr, nullptr)));
    CHECK(d2.contents() == form);
}

// N7 ended for WAV files in step 6c (plan 2026-11-14, the one allowed edit of a field test): general fields and changes per tag go into one set, and the later
// call wins.
TEST_CASE("tag edit wav: general fields and changes per tag mix in one set, the later call wins (N7 ended), and discard clears both", "[tag-edit][wav]") {
    const Bytes original = wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)});
    const auto after = [&](bool field_first) {
        Disk d(original, "song.wav");
        {
            Handle h;
            open_wav(h, d);
            const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
            if (field_first) {
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
                REQUIRE(ag4_set_tag_field(h.file, info, AG4_FIELD_TITLE, "y", nullptr) == AG4_OK);
            } else {
                REQUIRE(ag4_set_tag_field(h.file, info, AG4_FIELD_TITLE, "y", nullptr) == AG4_OK);
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
            }
            REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
        }
        Handle back;
        open_wav(back, d);
        return tag_field(back, tag_of_type(back, AG4_TAG_RIFF_INFO), AG4_FIELD_TITLE);
    };
    CHECK(after(true) == "y");
    CHECK(after(false) == "x");
    SECTION("ag4_discard_changes clears both kinds") {
        Disk d(original, "song.wav");
        Handle h;
        open_wav(h, d);
        const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, info, nullptr) == AG4_OK);
        int64_t made = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &made, nullptr) == AG4_OK);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        ag4_save_report report{};
        report.struct_size = sizeof report;
        REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
        CHECK(report.strategy == AG4_SAVE_NONE);
        CHECK(d.contents() == original);
    }
}

TEST_CASE("tag edit wav: RIFX, RF64 and BW64 take the same calls and the form size is right after each save", "[tag-edit][wav]") {
    for (const rb::Form form : {rb::Form::Riff, rb::Form::Rifx, rb::Form::Rf64, rb::Form::Bw64}) {
        const bool big = form == rb::Form::Rifx;
        for (const bool room : {true, false}) {   // in place within the room, and a rebuild when the list grows
            INFO("form " << static_cast<int>(form) << (room ? " with room" : " without room"));
            std::vector<rb::Chunk> middle = {info_list(kOldInfo, big)};
            if (room) middle.push_back(junk_chunk(100));
            const Bytes original = wav_form(form, middle);
            Disk d(original, "song.wav");
            Handle h;
            open_wav(h, d);
            const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
            REQUIRE(info != 0);
            REQUIRE(ag4_set_tag_field(h.file, info, AG4_FIELD_TITLE, "A much longer title than the old one", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, info, "ICMT", "", nullptr, "a comment", nullptr, nullptr) == AG4_OK);
            ag4_save_report r = fresh_report();
            REQUIRE(saved(ag4_save_changes(h.file, nullptr, &r, nullptr)));
            CHECK(r.strategy == (room ? AG4_SAVE_IN_PLACE : AG4_SAVE_REBUILD));
            const Bytes after = d.contents();
            const ww::Form parsed = ww::parse_form(after);
            CHECK(parsed.size == after.size() - 8);
            CHECK(kept_chunks(after, 0, {"LIST", "JUNK", "ds64"}) == kept_chunks(original, 0, {"LIST", "JUNK", "ds64"}));
            CHECK(tag_field(h, tag_of_type(h, AG4_TAG_RIFF_INFO), AG4_FIELD_TITLE) == "A much longer title than the old one");
            // a removal, and a new chunk, change the form size too
            REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_RIFF_INFO), nullptr) == AG4_OK);
            int64_t chunk = 0;
            REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &chunk, nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(h.file, chunk, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
            REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
            const Bytes last = d.contents();
            CHECK(ww::parse_form(last).size == last.size() - 8);
            CHECK(kept_chunks(last, 0, {"LIST", "JUNK", "id3 ", "ds64"}) == kept_chunks(original, 0, {"LIST", "JUNK", "ds64"}));
            CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_TITLE) == "T");
        }
    }
}

// ---- AG4_INTERNAL of the planner is unreachable from the C API (the planner treats these cases as invariants of the call layer)

TEST_CASE("tag edit wav: sequences of add_tag and remove_tag never reach the planner's invariants", "[tag-edit][wav]") {
    const auto save_ok = [](Handle& h) { REQUIRE(saved(save_quietly(h))); };
    SECTION("two INFO lists: one new list only, never beside one that stays") {
        Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(20), info_list({{"IART", "second"}}), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        std::vector<int64_t> lists;
        for (const int64_t id : tag_ids(h))
            if (info_of(h, id).type == AG4_TAG_RIFF_INFO) lists.push_back(id);
        REQUIRE(lists.size() == 2);
        int64_t tag = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_UNSUPPORTED);    // both stay
        REQUIRE(ag4_remove_tag(h.file, lists[0], nullptr) == AG4_OK);
        CHECK(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_UNSUPPORTED);    // the other one stays
        REQUIRE(ag4_set_tag_field(h.file, lists[1], AG4_FIELD_TITLE, "kept", nullptr) == AG4_OK);
        CHECK(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_UNSUPPORTED);    // also with changes in it
        save_ok(h);                                                                         // the removal and the change alone
        CHECK(info_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO)).item_count >= 1);
    }
    SECTION("two INFO lists all removed: the new list takes the first place, the second becomes JUNK") {
        Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(20), info_list({{"IART", "second"}}), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        for (const int64_t id : tag_ids(h))
            if (info_of(h, id).type == AG4_TAG_RIFF_INFO) REQUIRE(ag4_remove_tag(h.file, id, nullptr) == AG4_OK);
        int64_t tag = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_OK);
        CHECK(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &tag, nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        save_ok(h);
        CHECK(item_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "INAM") == "New");
        {
            const std::vector<std::string> ids = chunk_ids(d.contents());
            CHECK(std::count(ids.begin(), ids.end(), "LIST") == 1);
        }
    }
    SECTION("add, remove the new tag, add again, remove again: the planner sees at most one new list") {
        Disk d(wav_form(rb::Form::Riff, {}), "song.wav");
        Handle h;
        open_wav(h, d);
        int64_t a = 0, b = 0, c = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &a, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, a, nullptr) == AG4_OK);
        CHECK(ag4_remove_tag(h.file, a, nullptr) == AG4_NOT_FOUND);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &b, nullptr) == AG4_OK);
        CHECK(b != a);
        CHECK(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &c, nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_set_tag_field(h.file, a, AG4_FIELD_TITLE, "x", nullptr) == AG4_NOT_FOUND);   // the removed new tag names nothing
        REQUIRE(ag4_set_tag_field(h.file, b, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
        save_ok(h);
        CHECK(item_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "INAM") == "x");
    }
    SECTION("remove, add, remove the new one, add again, with the old list gone in the same set") {
        Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_RIFF_INFO), nullptr) == AG4_OK);
        int64_t a = 0, b = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &a, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, a, nullptr) == AG4_OK);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &b, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, b, nullptr) == AG4_OK);
        save_ok(h);   // only the removal is left
        CHECK(tag_of_type(h, AG4_TAG_RIFF_INFO) == 0);
    }
    SECTION("a new list that holds no subchunk is not written") {
        Disk d(wav_form(rb::Form::Riff, {}), "song.wav");
        Handle h;
        open_wav(h, d);
        int64_t a = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &a, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK(tag_of_type(h, AG4_TAG_RIFF_INFO) == 0);
    }
    SECTION("the id3 chunk: one new chunk of any of the three types, never beside one that stays") {
        Disk d(wav_form(rb::Form::Riff, {rb::id3(id3_tag_v(3)), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        int64_t a = 0;
        for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_ID3V2_IN_CONTAINER}) CHECK(ag4_add_tag(h.file, type, &a, nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER), nullptr) == AG4_OK);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &a, nullptr) == AG4_OK);
        for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_ID3V2_IN_CONTAINER}) CHECK(ag4_add_tag(h.file, type, &a, nullptr) == AG4_UNSUPPORTED);
        int64_t b = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &b, nullptr) == AG4_OK);   // the INFO list is another type
        REQUIRE(ag4_set_tag_field(h.file, b, AG4_FIELD_TITLE, "Info title", nullptr) == AG4_OK);
        save_ok(h);   // the new chunk has no frame: it is not written; the removed one goes
        CHECK(tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER) == 0);
        CHECK(item_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "INAM") == "Info title");
    }
    SECTION("the id3 chunk removed and created in one set takes the old place") {
        Disk d(wav_form(rb::Form::Riff, {rb::id3(id3_tag_v(3)), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER), nullptr) == AG4_OK);
        int64_t a = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &a, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, a, AG4_FIELD_TITLE, "Four", nullptr) == AG4_OK);
        save_ok(h);
        const int64_t chunk = tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER);
        CHECK(info_of(h, chunk).version_major == 4);
        CHECK(tag_field(h, chunk, AG4_FIELD_TITLE) == "Four");
        {
            const std::vector<std::string> ids = chunk_ids(d.contents());
            CHECK(std::count(ids.begin(), ids.end(), "id3 ") == 1);
        }
    }
    SECTION("two id3 chunks: each is addressed alone, and a new chunk is refused") {
        Disk d(wav_form(rb::Form::Riff, {rb::id3(id3_tag_v(3)), rb::id3(id3_tag_v(4), true), junk_chunk(100)}), "song.wav");
        Handle h;
        open_wav(h, d);
        std::vector<int64_t> chunks;
        for (const int64_t id : tag_ids(h))
            if (info_of(h, id).type == AG4_TAG_ID3V2_IN_CONTAINER) chunks.push_back(id);
        REQUIRE(chunks.size() == 2);
        int64_t a = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &a, nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_remove_tag(h.file, chunks[0], nullptr) == AG4_OK);
        CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &a, nullptr) == AG4_UNSUPPORTED);   // the second stays
        REQUIRE(ag4_set_tag_field(h.file, chunks[1], AG4_FIELD_TITLE, "Second", nullptr) == AG4_OK);
        save_ok(h);
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_TITLE) == "Second");
    }
}

TEST_CASE("tag edit wav: an item sequence on a list never reaches the codec's invariants", "[tag-edit][wav]") {
    Disk d(wav_form(rb::Form::Riff, {info_list({{"INAM", "A"}, {"INAM", "B"}, {"IART", "x"}}), junk_chunk(100)}), "song.wav");
    Handle h;
    open_wav(h, d);
    const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
    const std::vector<int64_t> names = items_named(h, info, "INAM");
    REQUIRE(names.size() == 2);
    int64_t created = 0, alias = 0;
    REQUIRE(ag4_set_item_text(h.file, info, "IKEY", "", nullptr, "k", &created, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, info, "IKEY", "", nullptr, "k2", &alias, nullptr) == AG4_OK);
    CHECK(alias == created);   // the live subchunk of the key
    REQUIRE(ag4_remove_tag_field(h.file, info, AG4_FIELD_TITLE, nullptr) == AG4_OK);   // drops both INAM
    CHECK(ag4_remove_item(h.file, names[0], nullptr) == AG4_OK);
    CHECK(ag4_remove_item(h.file, names[0], nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_replace_item_text(h.file, names[1], "z", nullptr) == AG4_OK);   // refused at the save, never INTERNAL
    CHECK(ag4_remove_item(h.file, created, nullptr) == AG4_OK);
    CHECK(ag4_remove_item(h.file, alias, nullptr) == AG4_NOT_FOUND);
    ag4_error* e = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &e) == AG4_UNSUPPORTED);
    ag4_error_free(e);
    REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
    // a removed tag takes its items' IDs with it
    REQUIRE(ag4_remove_tag(h.file, info, nullptr) == AG4_OK);
    CHECK(ag4_remove_item(h.file, names[0], nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_replace_item_text(h.file, names[0], "z", nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_set_item_text(h.file, info, "INAM", "", nullptr, "z", nullptr, nullptr) == AG4_NOT_FOUND);
    REQUIRE(saved(save_quietly(h)));
}

TEST_CASE("tag edit wav: every call on every tag of a file with all tags is refused or written, never INTERNAL", "[tag-edit][wav]") {
    const Bytes form = wav_form(rb::Form::Riff, {rb::bext(rb::BextSpec{}), info_list({{"INAM", "One"}, {"INAM", "Two"}, {"IART", "Art"}, {"ICRD", "2020-05-17"}}), junk_chunk(64), info_list({{"ICMT", "c"}}),
                                                  rb::id3(id3_tag_v(3, 200)), rb::cart(rb::CartSpec{}), rb::disp(1, bytes_of_text("hello world!")), junk_chunk(30)});
    const Bytes original = wc::mb::cat({id3_tag_v(3), form, wc::ape_tag("Title", "Ape"), wc::id3v1_tag()});
    const uint8_t some[] = {1, 2};
    Disk probe(original, "song.wav");
    int tags_seen = 0;
    {
        Handle h;
        open_wav(h, probe);
        tags_seen = static_cast<int>(tag_ids(h).size());
    }
    REQUIRE(tags_seen >= 8);
    for (int which = 0; which < tags_seen; ++which) {
        for (int call = 0; call < 8; ++call) {
            Disk d(original, "song.wav");
            Handle h;
            open_wav(h, d);
            const int64_t tag = tag_ids(h)[static_cast<size_t>(which)];
            const std::vector<int64_t> items = item_ids(h, tag);
            ag4_status st = AG4_OK;
            switch (call) {
                case 0: st = ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "x", nullptr); break;
                case 1: st = ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr); break;
                case 2: st = ag4_set_item_text(h.file, tag, "INAM", "", nullptr, "x", nullptr, nullptr); break;
                case 3: st = ag4_set_item_bytes(h.file, tag, "INAM", "", some, 2, nullptr, nullptr); break;
                case 4: st = items.empty() ? AG4_OK : ag4_replace_item_text(h.file, items.front(), "x", nullptr); break;
                case 5: st = items.empty() ? AG4_OK : ag4_append_item_text(h.file, items.front(), "x", nullptr); break;
                case 6: st = items.empty() ? AG4_OK : ag4_remove_item(h.file, items.back(), nullptr); break;
                case 7: st = ag4_remove_tag(h.file, tag, nullptr); break;
            }
            INFO("tag " << which << " type " << info_of(h, tag).type << " call " << call << " status " << ag4_status_name(st));
            CHECK(st != AG4_INTERNAL);
            const ag4_status save = save_quietly(h);
            CHECK(save != AG4_INTERNAL);
            if (saved(save)) {
                Handle back;
                CHECK(open(back, d.path) == AG4_OK);
            } else {
                CHECK(d.contents() == original);
            }
        }
    }
}

TEST_CASE("tag edit wav: random sequences of calls never reach AG4_INTERNAL and never harm the audio", "[tag-edit][wav]") {
    const Bytes form = wav_form(rb::Form::Riff, {rb::bext(rb::BextSpec{}), info_list({{"INAM", "One"}, {"INAM", "Two"}, {"IART", "Art"}, {"ICRD", "2020-05-17"}}), junk_chunk(64), info_list({{"ICMT", "c"}}),
                                                  rb::id3(id3_tag_v(4, 200)), rb::cart(rb::CartSpec{}), rb::disp(1, bytes_of_text("hello world!")), junk_chunk(30)});
    const Bytes front = id3_tag_v(3);
    const Bytes original = wc::mb::cat({front, form, wc::ape_tag("Title", "Ape"), wc::id3v1_tag()});
    std::vector<std::pair<std::string, Bytes>> audio;   // fmt and the wave data of the original: the only chunks no save of a tag may touch
    for (const auto& c : kept_chunks(original, front.size(), {"LIST", "JUNK", "id3 ", "bext", "cart", "DISP"})) audio.push_back(c);
    REQUIRE(audio.size() == 2);
    const char* keys[] = {"INAM", "IART", "ICRD", "IKEY", "ABC", "A-CD", "inam", "TIT2", "TXXX", "COMM", "TITLE", "WOAR", "ICMT", "I   "};
    std::mt19937 rng(20261111);
    int saved_runs = 0;
    // step 6c: general fields mixed into the calls, from a stream of their own (the files and the calls per tag stay those of the runs before), and saves
    // under every SecondaryTags policy
    std::mt19937 frng(20261111 + 6);
    int field_calls = 0;
    const char* field_values[] = {"v", "", "\xd0\x96", "2001-02-03", "1/2", "Old One"};
    for (int run = 0; run < 300; ++run) {
        Disk d(original, "song.wav");
        Handle h;
        open_wav(h, d);
        std::vector<int64_t> tags = tag_ids(h);
        std::vector<int64_t> items;
        for (const int64_t t : tags)
            for (const int64_t i : item_ids(h, t)) items.push_back(i);
        tags.push_back(999999);   // an ID that names nothing
        items.push_back(888888);
        const auto pick = [&](const std::vector<int64_t>& v) { return v[rng() % v.size()]; };
        const int ops = 1 + static_cast<int>(rng() % 9);
        std::string trace;
        for (int k = 0; k < ops; ++k) {
            const int op = static_cast<int>(rng() % 10);
            const int64_t tag = pick(tags), item = pick(items);
            const int32_t field = 1 + static_cast<int32_t>(rng() % AG4_FIELD_REPLAYGAIN_ALBUM);
            const char* key = keys[rng() % (sizeof keys / sizeof keys[0])];
            const char* value = (rng() % 4 == 0) ? "" : "v";
            int64_t made = 0;
            ag4_status st = AG4_OK;
            switch (op) {
                case 0: st = ag4_set_tag_field(h.file, tag, field, value, nullptr); break;
                case 1: st = ag4_remove_tag_field(h.file, tag, field, nullptr); break;
                case 2: case 3: st = ag4_set_item_text(h.file, tag, key, (rng() % 6 == 0) ? "d" : "", nullptr, value, &made, nullptr); if (st == AG4_OK) items.push_back(made); break;
                case 4: { const uint8_t b[] = {1, 2, 3}; st = ag4_set_item_bytes(h.file, tag, key, "", b, 3, &made, nullptr); if (st == AG4_OK) items.push_back(made); break; }
                case 5: st = ag4_replace_item_text(h.file, item, value, nullptr); break;
                case 6: st = ag4_append_item_text(h.file, item, value, nullptr); break;
                case 7: st = ag4_remove_item(h.file, item, nullptr); break;
                case 8: st = ag4_add_tag(h.file, 1 + static_cast<int32_t>(rng() % AG4_TAG_ASF_METADATA), &made, nullptr); if (st == AG4_OK) tags.push_back(made); break;
                case 9: st = ag4_remove_tag(h.file, tag, nullptr); break;
            }
            trace += " op" + std::to_string(op) + ":" + ag4_status_name(st);
            REQUIRE(st != AG4_INTERNAL);
            if (frng() % 3 == 0) {   // a general field: set or removed
                ++field_calls;
                const int32_t f = 1 + static_cast<int32_t>(frng() % AG4_FIELD_REPLAYGAIN_ALBUM);
                const ag4_status fs = frng() % 4 == 0 ? ag4_remove_field(h.file, f, nullptr) : ag4_set_field(h.file, f, field_values[frng() % 6], nullptr);
                trace += " field" + std::to_string(f) + ":" + ag4_status_name(fs);
                REQUIRE(fs != AG4_INTERNAL);
            }
        }
        INFO("run " << run << trace);
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        static const int32_t kPolicies[] = {AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE};
        REQUIRE(ag4_config_set_int(config, AG4_OPT_SECONDARY_TAGS, kPolicies[frng() % 3], nullptr) == AG4_OK);
        ag4_call_options options{};
        options.struct_size = sizeof options;
        options.config = config;
        ag4_error* e = nullptr;
        const ag4_status st = ag4_save_changes(h.file, &options, nullptr, &e);
        ag4_error_free(e);
        ag4_config_free(config);
        REQUIRE(st != AG4_INTERNAL);
        if (saved(st)) {
            ++saved_runs;
            const Bytes after = d.contents();
            size_t begin = 0;
            while (begin + 4 < after.size() && !(after[begin] == std::byte{'R'} && after[begin + 1] == std::byte{'I'} && after[begin + 2] == std::byte{'F'} && after[begin + 3] == std::byte{'F'})) ++begin;
            REQUIRE(begin + 12 < after.size());
            CHECK(kept_chunks(after, begin, {"LIST", "JUNK", "id3 ", "bext", "cart", "DISP"}) == audio);
            Handle back;
            CHECK(open(back, d.path) == AG4_OK);
        } else {
            CHECK(d.contents() == original);
        }
    }
    CHECK(saved_runs > 20);
    CHECK(field_calls > 200);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Tag-level WAV, task 7: the invariant as a property test.  Whatever is done to one or several tags of a WAV file, every other tag and chunk keeps its
// bytes, the wave data keeps its bytes, the form size is the independent definition (parse_form), and each change reads back.  The expected values come
// from the builders and from the sequence of calls with the rules of the design (P1, P2, P7, P8, P10), never from what the library reports after the save.
// ---------------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("tag edit property: WAV, every tag and chunk not named keeps its bytes, the audio keeps its bytes (500 runs, fixed seed)", "[tag-edit][property][wav]") {
    constexpr unsigned kSeed = 20261111;
    std::mt19937 rng(kSeed);
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    const WavItems initial_info = {{"INAM", "Old title"}, {"IART", "Old artist"}, {"ICMT", "Keep"}};
    const std::string form_ids[] = {"RIFF", "RIFX", "RF64", "BW64"};
    const rb::Form forms[] = {rb::Form::Riff, rb::Form::Rifx, rb::Form::Rf64, rb::Form::Bw64};
    int runs_with_info_target = 0, runs_with_id3_target = 0;
    // step 5: the pictures come from a stream of their own, so the files and calls of the fields are those of the runs before
    std::mt19937 prng(kSeed + 5);
    pictest::PicCounts pic_counts;
    int pic_serial = 0;
    for (int run = 0; run < 500; ++run) {
        // the file
        const unsigned form_n = pick(4);
        const bool big = forms[form_n] == rb::Form::Rifx;
        const bool has_info = pick(3) != 0, has_junk = pick(2) == 0, has_id3 = pick(2) == 0, has_bext = pick(2) == 0, has_cset = !big && pick(3) == 0, has_v2 = pick(2) == 0, has_v1 = pick(2) == 0;
        const int id3_version = pick(2) == 0 ? 3 : 4;
        // the pictures of the file: up to two APIC frames in the chunk's tag and in the ID3v2 tag in front of the form
        pictest::Built chunk_built, v2_built;
        const Bytes chunk_tag = pictest::with_random_apics(id3_tag_v(id3_version, 300 + pick(3) * 100), "Chunk title", "Chunk artist", prng, chunk_built);
        const Bytes v2 = pictest::with_random_apics(wc::id3v2_tag(300 + pick(3) * 200, "V2 title", "V2 artist", pick(2) == 0 ? 3 : 4), "V2 title", "V2 artist", prng, v2_built);
        const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");
        std::vector<rb::Chunk> middle;
        if (has_cset) middle.push_back(rb::cset(1252));
        if (has_bext) middle.push_back(rb::bext(rb::BextSpec{}));
        if (has_info) middle.push_back(info_list(initial_info, big));
        if (has_junk) middle.push_back(junk_chunk(40 + pick(4) * 40));
        if (has_id3) middle.push_back(rb::id3(chunk_tag));
        const Bytes form = wav_form(forms[form_n], middle);
        const Bytes file = wc::mb::cat({has_v2 ? v2 : Bytes{}, form, has_v1 ? v1 : Bytes{}});
        const size_t original_begin = has_v2 ? v2.size() : 0;

        // the tags named: at least one of the tags the file has or can get, and each other with a chance of one in three
        enum Target { Info, Id3, Bext, V2, V1 };
        std::vector<Target> available = {Info, Id3};   // the INFO list and the id3 chunk exist or are created
        if (has_bext) available.push_back(Bext);
        if (has_v2) available.push_back(V2);
        if (has_v1) available.push_back(V1);
        const Target first = available[pick(static_cast<unsigned>(available.size()))];
        std::map<Target, bool> named = {{Info, false}, {Id3, false}, {Bext, false}, {V2, false}, {V1, false}};
        for (const Target t : available) named[t] = t == first || pick(3) == 0;

        Disk d(file, "song.wav");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        std::ostringstream log;
        log << "seed " << kSeed << " run " << run << " form " << form_ids[form_n] << " info/junk/id3/bext/cset/v2/v1 " << has_info << has_junk << has_id3 << has_bext << has_cset << has_v2 << has_v1
            << " named info/id3/bext/v2/v1 " << named[Info] << named[Id3] << named[Bext] << named[V2] << named[V1] << ":";
        INFO(log.str());
        // the IDs of the tags the file has, before any is created
        int64_t info_tag = has_info ? tag_of_type(h, AG4_TAG_RIFF_INFO) : 0;
        int64_t id3_tag = has_id3 ? tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER) : 0;
        const int64_t bext_tag = has_bext ? tag_of_type(h, AG4_TAG_RIFF_BEXT) : 0;
        const int64_t v2_tag = has_v2 ? tag_of_kind(h, AG4_TAG_ID3V2_3) : 0;
        const int64_t v1_tag = has_v1 ? tag_of_type(h, AG4_TAG_ID3V1) : 0;
        // the pictures of the chunk and of the front tag as they must read back
        pictest::TagPictures id3_pics, v2_pics;
        id3_pics.kind = v2_pics.kind = pictest::Kind::Id3v2;
        if (has_id3) id3_pics = pictest::wants_of(h.file, id3_tag, pictest::Kind::Id3v2, chunk_built, id3_version);
        if (has_v2) v2_pics = pictest::wants_of(h.file, v2_tag, pictest::Kind::Id3v2, v2_built);
        std::string pic_trace;

        // the expectation of each tag
        WavItems info_items = initial_info;
        bool info_removed = false;
        int64_t extra_id = 0;
        bool extra_known = false;
        std::string id3_title = "Chunk title", id3_artist = "Chunk artist";
        bool id3_artist_removed = false, id3_removed = false;
        bool bext_removed = false;
        std::string v2_title = "V2 title", v1_title = "V1 title";
        bool v2_removed = false, v1_removed = false;
        const auto upsert = [&](const std::string& id, const std::string& value) {
            for (auto& item : info_items)
                if (item.first == id) {
                    item.second = value;
                    return;
                }
            info_items.emplace_back(id, value);
        };
        const auto drop = [&](const std::string& id) {
            info_items.erase(std::remove_if(info_items.begin(), info_items.end(), [&](const auto& item) { return item.first == id; }), info_items.end());
        };
        // a new list or chunk starts with a Title (a tag is never left without a field)
        if (named[Info] && !has_info) {
            REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &info_tag, nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(h.file, info_tag, AG4_FIELD_TITLE, "New title", nullptr) == AG4_OK);
            info_items = {{"INAM", "New title"}};
            log << " add_tag info;";
        }
        if (named[Id3] && !has_id3) {
            REQUIRE(ag4_add_tag(h.file, id3_version == 3 ? AG4_TAG_ID3V2_3 : AG4_TAG_ID3V2_4, &id3_tag, nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(h.file, id3_tag, AG4_FIELD_TITLE, "New chunk title", nullptr) == AG4_OK);
            id3_title = "New chunk title";
            id3_artist_removed = true;   // a new tag has no artist
            log << " add_tag id3;";
        }
        std::vector<Target> names;
        for (const Target t : available)
            if (named[t]) names.push_back(t);
        const unsigned ops = 2 + pick(6);
        for (unsigned i = 0; i < ops; ++i) {
            const Target t = names[pick(static_cast<unsigned>(names.size()))];
            const std::string value = "v" + std::to_string(pick(100000));
            const unsigned kind = pick(9);
            INFO(log.str());
            {   // a picture call beside the call of the fields: an add, a removal or a replace in the id3 chunk; a removal in the front tag; an add refused (P5)
                INFO(pic_trace);
                const unsigned what = static_cast<unsigned>(prng() % 6);
                if (t == Id3 && !id3_removed && what < 3) pictest::picture_op(h.file, id3_tag, id3_pics, prng, pic_serial, pic_counts, pic_trace);
                else if (t == V2 && !v2_removed && (what < 2 || what == 5)) pictest::picture_op(h.file, v2_tag, v2_pics, prng, pic_serial, pic_counts, pic_trace);   // A3
                else if (what == 5 && t == Info && !info_removed) pictest::refused_add(h.file, info_tag, pic_counts, pic_trace);
                else if (what == 5 && t == Bext && !bext_removed) pictest::refused_add(h.file, bext_tag, pic_counts, pic_trace);
                else if (what == 5 && t == V1 && !v1_removed) pictest::refused_add(h.file, v1_tag, pic_counts, pic_trace);
            }
            switch (t) {
                case Info: {
                    if (info_removed) break;
                    if (kind == 0 && has_info) {
                        log << " remove_tag info;";
                        REQUIRE(ag4_remove_tag(h.file, info_tag, nullptr) == AG4_OK);
                        info_removed = true;
                    } else if (kind <= 1) {
                        log << " info set_title " << value << ";";
                        REQUIRE(ag4_set_tag_field(h.file, info_tag, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                        upsert("INAM", value);
                    } else if (kind == 2) {
                        log << " info set_artist " << value << ";";
                        REQUIRE(ag4_set_tag_field(h.file, info_tag, AG4_FIELD_ARTIST, value.c_str(), nullptr) == AG4_OK);
                        upsert("IART", value);
                    } else if (kind == 3 && has_info) {
                        log << " info remove_artist;";
                        REQUIRE(ag4_remove_tag_field(h.file, info_tag, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
                        drop("IART");
                    } else if (kind == 4) {
                        log << " info set_item AG4T " << value << ";";
                        REQUIRE(ag4_set_item_text(h.file, info_tag, "AG4T", nullptr, nullptr, value.c_str(), &extra_id, nullptr) == AG4_OK);
                        upsert("AG4T", value);
                        extra_known = true;
                    } else if (kind == 5 && extra_known) {
                        log << " info replace_item " << value << ";";
                        REQUIRE(ag4_replace_item_text(h.file, extra_id, value.c_str(), nullptr) == AG4_OK);
                        upsert("AG4T", value);
                    } else if (kind == 6 && extra_known) {
                        log << " info remove_item;";
                        REQUIRE(ag4_remove_item(h.file, extra_id, nullptr) == AG4_OK);
                        drop("AG4T");
                        extra_known = false;
                    } else if (kind == 7) {
                        log << " info set_date " << value << ";";
                        REQUIRE(ag4_set_tag_field(h.file, info_tag, AG4_FIELD_DATE, value.c_str(), nullptr) == AG4_OK);
                        upsert("ICRD", value);
                    }
                    break;
                }
                case Id3: {
                    if (id3_removed) break;
                    if (kind == 0 && has_id3) {
                        log << " remove_tag id3;";
                        REQUIRE(ag4_remove_tag(h.file, id3_tag, nullptr) == AG4_OK);
                        id3_removed = true;
                    } else if (kind <= 3) {
                        log << " id3 set_title " << value << ";";
                        REQUIRE(ag4_set_tag_field(h.file, id3_tag, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                        id3_title = value;
                    } else if (kind <= 5) {
                        log << " id3 set_artist " << value << ";";
                        REQUIRE(ag4_set_tag_field(h.file, id3_tag, AG4_FIELD_ARTIST, value.c_str(), nullptr) == AG4_OK);
                        id3_artist = value;
                        id3_artist_removed = false;
                    } else if (kind == 6 && has_id3) {
                        log << " id3 remove_artist;";
                        REQUIRE(ag4_remove_tag_field(h.file, id3_tag, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
                        id3_artist_removed = true;
                    }
                    break;
                }
                case Bext:
                    if (!bext_removed) {
                        log << " remove_tag bext;";
                        REQUIRE(ag4_remove_tag(h.file, bext_tag, nullptr) == AG4_OK);
                        bext_removed = true;
                    }
                    break;
                case V2:
                    if (v2_removed) break;
                    if (kind <= 1) {
                        log << " remove_tag v2;";
                        REQUIRE(ag4_remove_tag(h.file, v2_tag, nullptr) == AG4_OK);
                        v2_removed = true;
                    } else {
                        log << " v2 set_title " << value << ";";
                        REQUIRE(ag4_set_tag_field(h.file, v2_tag, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                        v2_title = value;
                    }
                    break;
                case V1:
                    if (v1_removed) break;
                    if (kind <= 1) {
                        log << " remove_tag v1;";
                        REQUIRE(ag4_remove_tag(h.file, v1_tag, nullptr) == AG4_OK);
                        v1_removed = true;
                    } else {
                        log << " v1 set_title " << value << ";";
                        REQUIRE(ag4_set_tag_field(h.file, v1_tag, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                        v1_title = value;
                    }
                    break;
            }
        }
        INFO(log.str());
        if (named[Info]) ++runs_with_info_target;
        if (named[Id3]) ++runs_with_id3_target;
        // the pictures after the changes (P15); a save whose options lower the limit below them is refused and writes nothing
        if (id3_removed) id3_pics.live.clear();
        if (v2_removed) v2_pics.live.clear();
        const size_t predicted = id3_pics.live.size() + v2_pics.live.size();
        if (predicted >= 2 && prng() % 4 == 0 && pictest::has_changes(h.file)) {
            INFO(pic_trace);
            CHECK(pictest::save_with_picture_limit(h.file, static_cast<int64_t>(predicted) - 1) == AG4_LIMIT_EXCEEDED);
            CHECK(d.contents() == file);
            ++pic_counts.refused_saves;
        }

        REQUIRE(saved(save_quietly(h)));
        const Bytes after = d.contents();

        // the form: where it begins, its size by the independent definition, where it ends
        const std::string wanted = form_ids[form_n];
        // behind the ID3v2 tag in front of it, by its header (ID3v2.4.0 3.1: a synchsafe size, a footer with flag 0x10); a search for the form ID would stop in an
        // APIC frame of that tag, whose WebP image starts with "RIFF"
        size_t begin = 0;
        if (after.size() >= 10 && std::string(reinterpret_cast<const char*>(after.data()), 3) == "ID3") {
            size_t size = 0;
            for (size_t i = 6; i < 10; ++i) size = (size << 7) | (static_cast<size_t>(after[i]) & 0x7F);
            begin = 10 + size + ((static_cast<uint8_t>(after[3]) == 4 && (static_cast<uint8_t>(after[5]) & 0x10)) ? 10 : 0);
        }
        REQUIRE(begin + 12 < after.size());
        REQUIRE(std::string(reinterpret_cast<const char*>(after.data()) + begin, 4) == wanted);
        const ww::Form parsed = ww::parse_form(after, begin);
        const bool v1_after = has_v1 && !v1_removed;
        CHECK(begin + 8 + parsed.size == after.size() - (v1_after ? 128 : 0));
        // the tags around the form that are not named
        if (!named[V2]) CHECK(part(after, 0, begin) == (has_v2 ? v2 : Bytes{}));
        if (!named[V1] && has_v1) CHECK(part(after, after.size() - 128, 128) == v1);
        // every chunk not named is as it was, in its place among the others, and the wave data is the one of the original
        std::set<std::string> skip = {"JUNK", "ds64"};
        if (named[Info]) skip.insert("LIST");
        if (named[Id3]) skip.insert("id3 ");
        if (named[Bext]) skip.insert("bext");
        CHECK(kept_chunks(after, begin, skip) == kept_chunks(file, original_begin, skip));
        if (bext_removed) CHECK(ww::find(parsed, "bext") == nullptr);
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(audio_bytes(back, after) == rb::pcm_payload(100, 2, 16, big));

        // each change reads back
        const int64_t b_info = tag_of_type(back, AG4_TAG_RIFF_INFO);
        if (named[Info] ? info_removed : !has_info) {
            CHECK(b_info == 0);
        } else {
            REQUIRE(b_info != 0);
            WavItems now;
            for (const int64_t id : item_ids(back, b_info)) now.emplace_back(item_string(back, id, AG4_ITEM_KEY), item_text(back, id, 0));
            CHECK(now == (named[Info] ? info_items : initial_info));
        }
        const int64_t b_id3 = tag_of_type(back, AG4_TAG_ID3V2_IN_CONTAINER);
        if (named[Id3] ? id3_removed : !has_id3) {
            CHECK(b_id3 == 0);
        } else {
            REQUIRE(b_id3 != 0);
            if (named[Id3]) {
                CHECK(tag_field(back, b_id3, AG4_FIELD_TITLE) == id3_title);
                CHECK(tag_field(back, b_id3, AG4_FIELD_ARTIST) == (id3_artist_removed ? "<NotFound>" : id3_artist));
            } else {
                CHECK(tag_field(back, b_id3, AG4_FIELD_TITLE) == "Chunk title");
            }
        }
        const int64_t b_v2 = tag_of_kind(back, AG4_TAG_ID3V2_3);
        if (has_v2 && !v2_removed) {
            REQUIRE(b_v2 != 0);
            if (named[V2]) CHECK(tag_field(back, b_v2, AG4_FIELD_TITLE) == v2_title);
        } else {
            CHECK(b_v2 == 0);
        }
        const int64_t b_v1 = tag_of_type(back, AG4_TAG_ID3V1);
        if (v1_after) {
            REQUIRE(b_v1 != 0);
            if (named[V1]) CHECK(tag_field(back, b_v1, AG4_FIELD_TITLE) == v1_title);
        } else {
            CHECK(b_v1 == 0);
        }
        if (has_bext && !bext_removed) CHECK(tag_of_type(back, AG4_TAG_RIFF_BEXT) != 0);
        // the pictures: of the chunk and of the front tag as the calls made them or as they were, and their count as predicted
        {
            INFO(pic_trace);
            if (b_id3 != 0) pictest::check_tag_pictures(back.file, b_id3, id3_pics);
            else CHECK(id3_pics.live.empty());
            if (b_v2 != 0) pictest::check_tag_pictures(back.file, b_v2, v2_pics);
            else CHECK(v2_pics.live.empty());
            CHECK(pictest::read_pictures(back.file).size() == predicted);
        }
    }
    CHECK(runs_with_info_target > 100);
    CHECK(runs_with_id3_target > 100);
    INFO("adds " << pic_counts.adds << " removals by picture " << pic_counts.removals_by_picture << " by item " << pic_counts.removals_by_item << " replaces "
                 << pic_counts.replaces << " duplicates refused " << pic_counts.duplicates_refused << " tags refused " << pic_counts.refused_tags << " saves refused "
                 << pic_counts.refused_saves);
    CHECK(pic_counts.adds > 100);
    CHECK(pic_counts.removals_by_picture > 20);
    CHECK(pic_counts.removals_by_item > 20);
    CHECK(pic_counts.replaces > 10);
    CHECK(pic_counts.duplicates_refused > 5);
    CHECK(pic_counts.refused_tags > 20);
    CHECK(pic_counts.refused_saves > 5);
}

// ---- the fix wave of the whole-branch review (WAV)

TEST_CASE("tag edit wav: a list with an odd declared size is copied by a set to the value it has (I1)", "[tag-edit][wav]") {
    // INAM "xy" (size 3), no pad byte inside the list
    const Bytes payload = bytes_of_text(std::string("INFOINAM\x03\0\0\0xy\0", 15));
    const Bytes original = wav_form(rb::Form::Riff, {rb::Chunk{"LIST", payload, {}}, junk_chunk(20)});
    Disk d(original, "song.wav");
    Handle h;
    open_wav(h, d);
    const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
    REQUIRE(info != 0);
    ag4_error* e = nullptr;
    const ag4_status st = ag4_set_tag_field(h.file, info, AG4_FIELD_TITLE, "xy", &e);
    INFO(error_message(e));
    REQUIRE(st == AG4_OK);
    REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
    CHECK(d.contents() == original);
    CHECK(messages_of(h).find("the changes leave the subchunks of the INFO list as they are: the list was copied") != std::string::npos);
}

TEST_CASE("tag edit wav: a warning of a set that a removal of the same save takes back is not in the messages (M3)", "[tag-edit][wav]") {
    Disk d(wav_form(rb::Form::Riff, {info_list(kOldInfo), junk_chunk(100)}), "song.wav");
    Handle h;
    open_wav(h, d);
    const int64_t info = tag_of_type(h, AG4_TAG_RIFF_INFO);
    int64_t item = 0;
    REQUIRE(ag4_set_item_text(h.file, info, "IXYZ", "", nullptr, "x", &item, nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, info, "INAM", "", nullptr, "Other", nullptr, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_item(h.file, item, nullptr) == AG4_OK);
    REQUIRE(saved(ag4_save_changes(h.file, nullptr, nullptr, nullptr)));
    CHECK(messages_of(h).find("not registered") == std::string::npos);
    CHECK(item_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "IXYZ") == "<none>");
    CHECK(item_of(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "INAM") == "Other");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Tag-level AIFF, task 6: the calls on AIFF and AIFF-C files (plan 2026-11-12-tag-level-aiff.md, P1 to P7, design 2026-11-07 Q8 to Q11, Q14, Q15).  The files
// are made by the riff builder, the expected chunks are put together by hand from AIFF 1.3 and the rules of the plan, and the forms are read back with
// aiffwrite::parse_form and aiffwrite::comments_of, written from AIFF 1.3 and sharing nothing with the library.
// ---------------------------------------------------------------------------------------------------------------------------------------------

namespace {

namespace aw = aiffwrite;

rb::Chunk a_junk(size_t payload) { return rb::Chunk{"JUNK", Bytes(payload), {}}; }
rb::Chunk a_appl() { return rb::Chunk{"APPL", bytes_of_text("abcdefgh"), {}}; }

// A COMT whose numComments says 2 and that holds one comment: the run it is in is damaged (rule 9).
rb::Chunk a_damaged_comt() {
    rb::Chunk c = rb::comt({rb::CommentSpec{1, 0, "x"}});
    c.payload[1] = std::byte{2};
    return c;
}

// COMM, `middle`, SSND (100 frames, 16 bits, two channels).  AIFF-C: FVER and a COMM with the compression type sowt first.  Without SSND: no sample frames.
Bytes aiff_of(const std::vector<rb::Chunk>& middle, bool aifc = false, bool with_ssnd = true) {
    std::vector<rb::Chunk> cs;
    const uint32_t frames = with_ssnd ? 100 : 0;
    if (aifc) {
        cs.push_back(rb::fver());
        cs.push_back(rb::comm_c(2, frames, 16, 44100, "sowt", ""));
    } else {
        cs.push_back(rb::comm(2, frames, 16, 44100));
    }
    for (const rb::Chunk& c : middle) cs.push_back(c);
    if (with_ssnd) cs.push_back(rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)));
    return rb::file(aifc ? rb::Form::Aifc : rb::Form::Aiff, cs);
}

// Where the form begins: behind the ID3v2 tags in front of it.
size_t form_begin(const Bytes& f) {
    for (size_t at = 0; at + 12 <= f.size(); ++at)
        if (f[at] == std::byte{'F'} && f[at + 1] == std::byte{'O'} && f[at + 2] == std::byte{'R'} && f[at + 3] == std::byte{'M'} && f[at + 8] == std::byte{'A'} && f[at + 9] == std::byte{'I'})
            return at;
    throw std::runtime_error("no FORM");
}

aw::Form form_of(const Bytes& f) { return aw::parse_form(f, form_begin(f)); }

std::vector<std::string> a_ids(const Bytes& f) {
    std::vector<std::string> out;
    for (const aw::ParsedChunk& c : form_of(f).chunks) out.push_back(c.id);
    return out;
}

// The chunks of the form without those named in `skip`, as (id, payload): what a save of the tags named must not touch.
std::vector<std::pair<std::string, Bytes>> a_kept(const Bytes& f, const std::set<std::string>& skip) {
    std::vector<std::pair<std::string, Bytes>> out;
    for (const aw::ParsedChunk& c : form_of(f).chunks)
        if (!skip.count(c.id)) out.emplace_back(c.id, aw::payload(f, c));
    return out;
}

const std::set<std::string> kAiffTagChunks = {"NAME", "AUTH", "(c) ", "ANNO", "COMT", "JUNK", "ID3 ", "id3 "};

// The payloads of the chunks of an ID, as text, in file order.
std::vector<std::string> payloads_of(const Bytes& f, const std::string& id) {
    std::vector<std::string> out;
    for (const aw::ParsedChunk& c : form_of(f).chunks)
        if (c.id == id) out.push_back(aw::as_text(aw::payload(f, c)));
    return out;
}

std::vector<aw::ParsedComment> comments_in(const Bytes& f) {
    const aw::Form form = form_of(f);
    const aw::ParsedChunk* c = aw::find(form, "COMT");
    if (!c) return {};
    return aw::comments_of(aw::payload(f, *c));
}

std::vector<int64_t> aiff_runs(const Handle& h) {
    std::vector<int64_t> out;
    for (const int64_t id : tag_ids(h))
        if (info_of(h, id).type == AG4_TAG_AIFF_TEXT) out.push_back(id);
    return out;
}

// The items of a run as "KEY=text", in the order the library lists them.
std::vector<std::string> run_items(const Handle& h, int64_t tag) {
    std::vector<std::string> out;
    for (const int64_t id : item_ids(h, tag)) out.push_back(item_string(h, id, AG4_ITEM_KEY) + "=" + item_text(h, id, 0));
    return out;
}

// The time stamp of AIFF 1.3: seconds since 1904-01-01 00:00:00 UTC (66 years with 17 leap days: 24,107 days of 86,400 seconds before 1970).
uint64_t mac_seconds_now() {
    const auto unix_seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return static_cast<uint64_t>(unix_seconds) + 24107ull * 86400ull;
}

std::string save_error(Handle& h, ag4_status* st) {
    ag4_error* e = nullptr;
    *st = ag4_save_changes(h.file, nullptr, nullptr, &e);
    std::string m = e ? error_message(e) : std::string();
    ag4_error_free(e);
    return m;
}

std::string call_error(ag4_status st, ag4_error* e) {
    std::string m = e ? error_message(e) : std::string();
    ag4_error_free(e);
    return std::string(ag4_status_name(st)) + ": " + m;
}

ag4_call_options with_config(ag4_config* config) {
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = config;
    return o;
}

}  // namespace

TEST_CASE("tag edit aiff: Title and an empty Artist in a run, in place, nothing else moves (Q11)", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "Old"), rb::text("AUTH", "Abc"), a_junk(100)});
    Disk d(original, "song.aiff");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> runs = aiff_runs(h);
    REQUIRE(runs.size() == 1);
    CHECK(tag_field(h, runs[0], AG4_FIELD_TITLE) == "Old");
    REQUIRE(ag4_set_tag_field(h.file, runs[0], AG4_FIELD_TITLE, "New Title", nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, runs[0], AG4_FIELD_ARTIST, "", nullptr) == AG4_OK);   // Q11: a chunk of size 0
    CHECK(d.contents() == original);                                                         // nothing happens before the save
    ag4_save_report r = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
    CHECK(r.strategy == AG4_SAVE_IN_PLACE);
    const Bytes after = d.contents();
    // the window (NAME 12, AUTH 12, JUNK 108 bytes) holds the new run (NAME 18, AUTH 8) and one JUNK of the rest (8 + 98)
    CHECK(after == aiff_of({rb::text("NAME", "New Title"), rb::text("AUTH", ""), a_junk(98)}));
    CHECK(a_kept(after, kAiffTagChunks) == a_kept(original, kAiffTagChunks));
    const int64_t back = aiff_runs(h).at(0);
    CHECK(tag_field(h, back, AG4_FIELD_TITLE) == "New Title");
    int32_t n = -1;
    REQUIRE(ag4_get_tag_field_count(h.file, back, AG4_FIELD_ARTIST, &n, nullptr) == AG4_OK);
    CHECK(n == 0);   // "" reads no value
    CHECK(items_named(h, back, "AUTH").size() == 1);
    Handle second;
    REQUIRE(open(second, d.path) == AG4_OK);
    CHECK(run_items(second, aiff_runs(second).at(0)) == (std::vector<std::string>{"NAME=New Title", "AUTH="}));
}

TEST_CASE("tag edit aiff: the Comment field sets the first comment, keeps its stamp and marker, and drops the other comments and ANNO (P1)", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "T"), rb::comt({rb::CommentSpec{100, 3, "one"}, rb::CommentSpec{200, 0, "two"}}), rb::text("ANNO", "x")});
    Disk d(original, "song.aiff");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = aiff_runs(h).at(0);
    CHECK(tag_field(h, run, AG4_FIELD_COMMENT) == "one");
    REQUIRE(ag4_set_tag_field(h.file, run, AG4_FIELD_COMMENT, "v", nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h)));
    const Bytes after = d.contents();
    const std::vector<aw::ParsedComment> comments = comments_in(after);
    REQUIRE(comments.size() == 1);
    CHECK(comments[0].time_stamp == 100);
    CHECK(comments[0].marker == 3);
    CHECK(comments[0].text == "v");
    CHECK(payloads_of(after, "ANNO").empty());
    CHECK(payloads_of(after, "NAME") == (std::vector<std::string>{"T"}));
    CHECK(a_kept(after, kAiffTagChunks) == a_kept(original, kAiffTagChunks));
    Handle second;
    REQUIRE(open(second, d.path) == AG4_OK);
    CHECK(tag_field(second, aiff_runs(second).at(0), AG4_FIELD_COMMENT) == "v");
    CHECK(run_items(second, aiff_runs(second).at(0)) == (std::vector<std::string>{"NAME=T", "COMT=v"}));
}

TEST_CASE("tag edit aiff: a set by key changes the first ANNO with a warning, and fills a COMT without a comment with the time of the save (Q10, P2)", "[tag-edit][aiff]") {
    {
        Disk d(aiff_of({rb::text("NAME", "t"), rb::text("ANNO", "a"), rb::text("ANNO", "b"), a_junk(50)}), "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        const std::vector<int64_t> annos = items_named(h, run, "ANNO");
        REQUIRE(annos.size() == 2);
        int64_t id = 0;
        REQUIRE(ag4_set_item_text(h.file, run, "ANNO", "", nullptr, "z", &id, nullptr) == AG4_OK);
        CHECK(id == annos[0]);   // the item it changes
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK_WITH_WARNINGS);
        CHECK(messages_of(h).find("warning\tthe run holds 1 further ANNO chunks: only the first was changed") != std::string::npos);
        CHECK(payloads_of(d.contents(), "ANNO") == (std::vector<std::string>{"z", "b"}));
    }
    {
        const Bytes original = aiff_of({rb::text("NAME", "t"), rb::comt({}), a_junk(40)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        CHECK(items_named(h, run, "COMT").empty());   // a COMT without a comment has no item
        REQUIRE(ag4_set_item_text(h.file, run, "COMT", "", nullptr, "c", nullptr, nullptr) == AG4_OK);
        const uint64_t before = mac_seconds_now();
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        const uint64_t after_save = mac_seconds_now();
        const Bytes after = d.contents();
        const std::vector<std::string> ids = a_ids(after);
        CHECK(std::count(ids.begin(), ids.end(), "COMT") == 1);   // the comment went into the chunk the run had (P2a)
        const std::vector<aw::ParsedComment> comments = comments_in(after);
        REQUIRE(comments.size() == 1);
        CHECK(comments[0].text == "c");
        CHECK(comments[0].marker == 0);
        CHECK(comments[0].time_stamp >= before);
        CHECK(comments[0].time_stamp <= after_save);
        CHECK(tag_field(h, aiff_runs(h).at(0), AG4_FIELD_COMMENT) == "c");
    }
}

TEST_CASE("tag edit aiff: further values, and what a run cannot take, refused at the call (Q10, A5, N3, P6)", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "t"), rb::comt({rb::CommentSpec{50, 2, "c1"}}), rb::text("ANNO", "a"), a_junk(60)});
    const std::string big(65536, 'a');
    {
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        const int64_t name = items_named(h, run, "NAME").at(0);
        const int64_t comment = items_named(h, run, "COMT").at(0);
        const int64_t anno = items_named(h, run, "ANNO").at(0);
        const uint8_t some[] = {1};
        CHECK(ag4_append_item_text(h.file, name, "x", nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_set_item_bytes(h.file, run, "NAME", "", some, 1, nullptr, nullptr) == AG4_UNSUPPORTED);
        for (const char* key : {"(c)", "name", "APPL", "ANN", "COMTX", ""}) {
            INFO("key '" << key << "'");
            CHECK(ag4_set_item_text(h.file, run, key, "", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
        }
        CHECK(ag4_set_item_text(h.file, run, "ANNO", "d", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_set_item_text(h.file, run, "ANNO", "", "eng", "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_set_item_text(h.file, run, "NAME", "", nullptr, "Caf\xC3\xA9", nullptr, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(ag4_set_tag_field(h.file, run, AG4_FIELD_TITLE, "Caf\xC3\xA9", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(ag4_replace_item_text(h.file, anno, "Caf\xC3\xA9", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(ag4_set_item_text(h.file, run, "COMT", "", nullptr, big.c_str(), nullptr, nullptr) == AG4_VALUE_TOO_LARGE);
        CHECK(ag4_append_item_text(h.file, comment, big.c_str(), nullptr) == AG4_VALUE_TOO_LARGE);
        CHECK(ag4_set_tag_field(h.file, run, AG4_FIELD_ALBUM, "x", nullptr) == AG4_UNSUPPORTED);
        CHECK(ag4_remove_tag_field(h.file, run, AG4_FIELD_GENRE, nullptr) == AG4_UNSUPPORTED);
        int32_t changed = -1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);   // every refusal left the handle as it was
        // the further values: a comment behind the last comment of the COMT, an ANNO behind the last ANNO of the run
        REQUIRE(ag4_append_item_text(h.file, comment, "c2", nullptr) == AG4_OK);
        REQUIRE(ag4_append_item_text(h.file, anno, "a2", nullptr) == AG4_OK);
        const uint64_t before = mac_seconds_now();
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        const uint64_t after_save = mac_seconds_now();
        const Bytes after = d.contents();
        const std::vector<aw::ParsedComment> comments = comments_in(after);
        REQUIRE(comments.size() == 2);
        CHECK((comments[0].time_stamp == 50 && comments[0].marker == 2 && comments[0].text == "c1"));
        CHECK((comments[1].marker == 0 && comments[1].text == "c2" && comments[1].time_stamp >= before && comments[1].time_stamp <= after_save));
        CHECK(payloads_of(after, "ANNO") == (std::vector<std::string>{"a", "a2"}));
        const std::vector<std::string> ids = a_ids(after);
        REQUIRE(ids.size() >= 6);
        CHECK(std::vector<std::string>(ids.begin(), ids.begin() + 5) == (std::vector<std::string>{"COMM", "NAME", "COMT", "ANNO", "ANNO"}));
        CHECK(a_kept(after, kAiffTagChunks) == a_kept(original, kAiffTagChunks));
    }
    {   // a comment above 65,535 bytes by the Comment field: its target depends on the changes so far, so the save refuses it
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, aiff_runs(h).at(0), AG4_FIELD_COMMENT, big.c_str(), nullptr) == AG4_OK);
        CHECK(save_quietly(h) == AG4_VALUE_TOO_LARGE);
        CHECK(d.contents() == original);
    }
}

TEST_CASE("tag edit aiff: the last chunk removed makes the run JUNK, a replace of an ANNO the Comment field dropped is refused at the save (N2, P3)", "[tag-edit][aiff]") {
    {
        const Bytes original = aiff_of({rb::text("NAME", "t"), a_junk(20)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_item(h.file, items_named(h, aiff_runs(h).at(0), "NAME").at(0), nullptr) == AG4_OK);
        ag4_save_report r = fresh_report();
        REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
        CHECK(r.strategy == AG4_SAVE_IN_PLACE);
        CHECK(messages_of(h).find("info\tthe run of text chunks holds no chunk after the changes: it was removed") != std::string::npos);
        CHECK(aiff_runs(h).empty());
        CHECK(d.contents().size() == original.size());
        CHECK(a_ids(d.contents()) == (std::vector<std::string>{"COMM", "JUNK", "SSND"}));
    }
    {
        const Bytes original = aiff_of({rb::text("NAME", "t"), rb::text("ANNO", "a"), rb::text("ANNO", "b"), a_junk(40)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        const std::vector<int64_t> annos = items_named(h, run, "ANNO");
        REQUIRE(ag4_set_tag_field(h.file, run, AG4_FIELD_COMMENT, "v", nullptr) == AG4_OK);   // sets "a", drops "b"
        REQUIRE(ag4_replace_item_text(h.file, annos.at(1), "z", nullptr) == AG4_OK);
        ag4_status st = AG4_OK;
        const std::string message = save_error(h, &st);
        CHECK(st == AG4_UNSUPPORTED);
        CHECK(message.find("the ANNO item was removed by a field change in this set of changes") != std::string::npos);
        CHECK(d.contents() == original);
    }
}

TEST_CASE("tag edit aiff: a run is created where there is none, or where every run goes in the same set (P7, Q8)", "[tag-edit][aiff]") {
    {
        Disk d(aiff_of({}), "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t tag = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &tag, nullptr) == AG4_OK);
        int64_t other = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &other, nullptr) == AG4_UNSUPPORTED);   // a second new run
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, "AUTH", "", nullptr, "Someone", nullptr, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        const std::vector<std::string> ids = a_ids(d.contents());
        REQUIRE(ids.size() >= 4);
        CHECK(ids[1] == "NAME");   // in front of SSND, the new chunks in call order
        CHECK(ids[2] == "AUTH");
        CHECK(ids.back() == "SSND");
        REQUIRE(aiff_runs(h).size() == 1);
        CHECK(run_items(h, aiff_runs(h)[0]) == (std::vector<std::string>{"NAME=New", "AUTH=Someone"}));
    }
    {
        Disk d(aiff_of({rb::text("NAME", "a"), a_appl(), rb::text("AUTH", "b")}), "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<int64_t> runs = aiff_runs(h);
        REQUIRE(runs.size() == 2);
        int64_t tag = 0;
        ag4_error* e = nullptr;
        ag4_status st = ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &tag, &e);
        CHECK(st == AG4_UNSUPPORTED);
        CHECK(call_error(st, e) == "Unsupported: the AIFF file holds text chunks: change them, or remove them first");
        REQUIRE(ag4_remove_tag(h.file, runs[0], nullptr) == AG4_OK);
        CHECK(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &tag, nullptr) == AG4_UNSUPPORTED);   // the second run stays
        REQUIRE(ag4_remove_tag(h.file, runs[1], nullptr) == AG4_OK);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &tag, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "N", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        const std::vector<std::string> ids = a_ids(d.contents());
        CHECK(ids[1] == "NAME");   // the new run takes the place of the first run that went
        CHECK(std::count(ids.begin(), ids.end(), "AUTH") == 0);
        REQUIRE(aiff_runs(h).size() == 1);
        CHECK(tag_field(h, aiff_runs(h)[0], AG4_FIELD_TITLE) == "N");
    }
    {
        Disk d(aiff_of({}), "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        for (const int32_t type : {AG4_TAG_ID3V2_2, AG4_TAG_VORBIS_COMMENT, AG4_TAG_RIFF_INFO}) {
            INFO("type " << type);
            int64_t tag = 0;
            ag4_error* e = nullptr;
            const ag4_status st = ag4_add_tag(h.file, type, &tag, &e);
            CHECK(call_error(st, e) == "Unsupported: a tag of this type cannot be created in an AIFF file");
        }
    }
}

TEST_CASE("tag edit aiff: an ID3 chunk is created beside a front ID3v2 tag, one only, and never beside a chunk without a readable tag (Q8, C2)", "[tag-edit][aiff]") {
    {
        const Bytes front = id3_tag_v(3);
        const Bytes form = aiff_of({rb::text("NAME", "t"), a_junk(20)});
        Disk d(wc::mb::cat({front, form}), "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(tag_of_type(h, AG4_TAG_ID3V2_3) != 0);
        int64_t tag = 0, other = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &tag, nullptr) == AG4_OK);   // two types
        for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_ID3V2_IN_CONTAINER}) CHECK(ag4_add_tag(h.file, type, &other, nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "In the chunk", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        const Bytes after = d.contents();
        CHECK(part(after, 0, front.size()) == front);
        const int64_t chunk = tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER);
        REQUIRE(chunk != 0);
        CHECK(info_of(h, chunk).version_major == 4);
        CHECK(tag_field(h, chunk, AG4_FIELD_TITLE) == "In the chunk");
        const std::vector<std::string> ids = a_ids(after);
        CHECK(std::count(ids.begin(), ids.end(), "ID3 ") == 1);   // A10: spelled "ID3 "
        CHECK(a_kept(after, {"ID3 ", "JUNK"}) == a_kept(form, {"JUNK"}));   // the run of text chunks too
        CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &other, nullptr) == AG4_UNSUPPORTED);   // the file holds the chunk now
    }
    {
        Disk d(aiff_of({rb::Chunk{"ID3 ", Bytes(40, std::byte{0x55}), {}}, a_junk(20)}), "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        CHECK(tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER) == 0);
        int64_t tag = 0;
        ag4_error* e = nullptr;
        CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &tag, &e) == AG4_UNSUPPORTED);
        ag4_error_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_error_get(e, &info) == AG4_OK);
        CHECK(info.file_position == 12 + 26);   // behind the form header and COMM
        CHECK(error_message(e).find("chunk holds no readable ID3v2 tag") != std::string::npos);
        ag4_error_free(e);
        CHECK(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &tag, nullptr) == AG4_OK);   // the text is no concern of it
    }
}

TEST_CASE("tag edit aiff: NAME, AUTH, (c) and COMT are once per form across the runs (Q9)", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "a"), a_appl(), rb::text("AUTH", "b")});
    Disk d(original, "song.aiff");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> runs = aiff_runs(h);
    REQUIRE(runs.size() == 2);
    const std::string in_first = "the NAME chunk is in another run of text chunks (the tag " + std::to_string(runs[0]) + "): change it there";
    ag4_error* e = nullptr;
    ag4_status st = ag4_set_tag_field(h.file, runs[1], AG4_FIELD_TITLE, "x", &e);
    CHECK(call_error(st, e) == "Unsupported: " + in_first);
    st = ag4_set_item_text(h.file, runs[1], "NAME", "", nullptr, "x", nullptr, &e);
    CHECK(call_error(st, e) == "Unsupported: " + in_first);
    CHECK(ag4_set_tag_field(h.file, runs[0], AG4_FIELD_ARTIST, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_tag_field(h.file, runs[1], AG4_FIELD_COMMENT, "an ANNO", nullptr) == AG4_OK);   // the Comment never makes a COMT (open point 1)
    CHECK(ag4_remove_tag_field(h.file, runs[1], AG4_FIELD_TITLE, nullptr) == AG4_OK);          // a removal is never refused by Q9
    REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
    // the NAME of the first run removed: the second run can take one, and the first run cannot take it back in the same set
    REQUIRE(ag4_remove_item(h.file, items_named(h, runs[0], "NAME").at(0), nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, runs[1], AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
    st = ag4_set_item_text(h.file, runs[0], "NAME", "", nullptr, "y", nullptr, &e);
    CHECK(call_error(st, e) == "Unsupported: the NAME chunk is in another run of text chunks (the tag " + std::to_string(runs[1]) + "): change it there");
    REQUIRE(saved(save_quietly(h)));
    const std::vector<int64_t> back = aiff_runs(h);
    REQUIRE(back.size() == 1);
    CHECK(run_items(h, back[0]) == (std::vector<std::string>{"AUTH=b", "NAME=x"}));
    const Bytes after = d.contents();
    CHECK(payloads_of(after, "APPL") == (std::vector<std::string>{"abcdefgh"}));
    CHECK(a_kept(after, kAiffTagChunks) == a_kept(original, kAiffTagChunks));
}

TEST_CASE("tag edit aiff: a further NAME decides on the planned form: a NAME behind it is refused at the save, the removal of the first warns (P4, Q14)", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "a"), a_appl(), rb::text("NAME", "b"), a_appl(), rb::text("AUTH", "x")});
    {
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<int64_t> runs = aiff_runs(h);
        REQUIRE(runs.size() == 2);   // [NAME a] and [AUTH x]; NAME b is a further chunk in no run
        REQUIRE(ag4_remove_item(h.file, items_named(h, runs[0], "NAME").at(0), nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, runs[1], AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);   // no run holds a NAME after the changes so far
        ag4_status st = AG4_OK;
        const std::string message = save_error(h, &st);
        CHECK(st == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(message == "the text chunks would not read back as written: the NAME chunk at offset 64 in the file as read would be read first");
        CHECK(d.contents() == original);
    }
    {
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_item(h.file, items_named(h, aiff_runs(h).at(0), "NAME").at(0), nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK_WITH_WARNINGS);
        // the offset is that of the file as read: FORM header 12, COMM 26, NAME a 10, APPL 16
        CHECK(messages_of(h).find("warning\tthe further NAME chunk at offset 64 in the file as read will be read as a run of its own") != std::string::npos);
    }
}

TEST_CASE("tag edit aiff: the twin without the APPL: the further NAME between the runs becomes a run of its own (P4, Q14 as built)", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "a"), rb::text("NAME", "b"), rb::text("AUTH", "x")});
    {
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<int64_t> runs = aiff_runs(h);
        REQUIRE(runs.size() == 2);   // [NAME a] and [AUTH x]; NAME b is a further chunk in no run
        REQUIRE(ag4_remove_item(h.file, items_named(h, runs[0], "NAME").at(0), nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, runs[1], AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
        ag4_status st = AG4_OK;
        const std::string message = save_error(h, &st);
        CHECK(st == AG4_VALUE_NOT_REPRESENTABLE);
        // FORM header 12, COMM 26, NAME a 10: NAME b stood at 48
        CHECK(message == "the text chunks would not read back as written: the NAME chunk at offset 48 in the file as read would be read first");
        CHECK(d.contents() == original);
    }
    {
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(ag4_remove_item(h.file, items_named(h, aiff_runs(h).at(0), "NAME").at(0), nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK_WITH_WARNINGS);
        CHECK(messages_of(h).find("warning\tthe further NAME chunk at offset 48 in the file as read will be read as a run of its own") != std::string::npos);
        Handle second;
        REQUIRE(open(second, d.path) == AG4_OK);
        const std::vector<int64_t> runs = aiff_runs(second);
        REQUIRE(runs.size() == 2);
        CHECK(run_items(second, runs[0]) == (std::vector<std::string>{"NAME=b"}));
        CHECK(run_items(second, runs[1]) == (std::vector<std::string>{"AUTH=x"}));
    }
}

TEST_CASE("tag edit aiff: a run and an ID3 chunk removed become JUNK in place, also under InPlaceOnly (Q15)", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "t"), a_junk(20), rb::id3(id3_tag_v(3), true), a_junk(10)});
    const std::vector<std::string> before = a_ids(original);
    REQUIRE(before == (std::vector<std::string>{"COMM", "NAME", "JUNK", "ID3 ", "JUNK", "SSND"}));
    for (const bool only : {false, true}) {
        for (const int32_t type : {AG4_TAG_AIFF_TEXT, AG4_TAG_ID3V2_IN_CONTAINER}) {
            INFO("InPlaceOnly " << only << " type " << type);
            Disk d(original, "song.aiff");
            ag4_config* config = nullptr;
            REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
            if (only) REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY, nullptr) == AG4_OK);
            const ag4_call_options o = with_config(config);
            {
                Handle h;
                REQUIRE(open(h, d.path, &o) == AG4_OK);
                REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, type), nullptr) == AG4_OK);
                ag4_save_report r = fresh_report();
                REQUIRE(ag4_save_changes(h.file, nullptr, &r, nullptr) == AG4_OK);
                CHECK(r.strategy == AG4_SAVE_IN_PLACE);
                CHECK(tag_of_type(h, type) == 0);
            }
            const Bytes after = d.contents();
            CHECK(after.size() == original.size());
            // the tag and the room behind it are one JUNK chunk; everything else is where it was
            const std::vector<std::string> expected = type == AG4_TAG_AIFF_TEXT ? std::vector<std::string>{"COMM", "JUNK", "ID3 ", "JUNK", "SSND"}
                                                                                  : std::vector<std::string>{"COMM", "NAME", "JUNK", "JUNK", "SSND"};
            CHECK(a_ids(after) == expected);
            const std::set<std::string> named = type == AG4_TAG_AIFF_TEXT ? std::set<std::string>{"NAME", "JUNK"} : std::set<std::string>{"ID3 ", "JUNK"};
            CHECK(a_kept(after, named) == a_kept(original, named));   // the tag not named, too
            ag4_config_free(config);
        }
    }
}

TEST_CASE("tag edit aiff: the ID3v2 tag in front and the ID3v1 and APE tags behind change per tag, the form stays byte for byte (Q6)", "[tag-edit][aiff]") {
    const Bytes front = id3_tag_v(3);
    const Bytes form = aiff_of({rb::text("NAME", "In the form"), a_junk(40)});
    const Bytes original = wc::mb::cat({front, form, wc::id3v1_tag("V1 title", "V1 artist")});
    Disk d(original, "song.aiff");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "Front new", nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "Back new", nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h)));
    const Bytes after = d.contents();
    REQUIRE(after.size() == original.size());
    CHECK(part(after, front.size(), form.size()) == form);
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE) == "Front new");
    CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "Back new");
    CHECK(tag_field(h, aiff_runs(h).at(0), AG4_FIELD_TITLE) == "In the form");
    Disk d2(wc::mb::cat({form, wc::ape_tag("Title", "Ape title")}), "song.aiff");
    Handle h2;
    REQUIRE(open(h2, d2.path) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h2.file, tag_of_type(h2, AG4_TAG_APE2), AG4_FIELD_TITLE, "Ape new", nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h2)));
    CHECK(tag_field(h2, tag_of_type(h2, AG4_TAG_APE2), AG4_FIELD_TITLE) == "Ape new");
    CHECK(part(d2.contents(), 0, form.size()) == form);
    REQUIRE(ag4_remove_tag(h2.file, tag_of_type(h2, AG4_TAG_APE2), nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h2)));
    CHECK(d2.contents() == form);
}

// N7 ended for AIFF files in step 6d (plan 2026-11-14, the one allowed edit of a field test): general fields and changes per tag go into one set, and the later
// call wins.
TEST_CASE("tag edit aiff: general fields and changes per tag mix in one set, the later call wins (N7 ended), and discard clears both", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "t"), a_junk(20)});
    const auto after = [&](bool field_first) {
        Disk d(original, "song.aiff");
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int64_t run = aiff_runs(h).at(0);
            if (field_first) {
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
                REQUIRE(ag4_set_tag_field(h.file, run, AG4_FIELD_TITLE, "y", nullptr) == AG4_OK);
            } else {
                REQUIRE(ag4_set_tag_field(h.file, run, AG4_FIELD_TITLE, "y", nullptr) == AG4_OK);
                REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
            }
            REQUIRE(saved(save_quietly(h)));
        }
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        REQUIRE(aiff_runs(back).size() == 1);
        return tag_field(back, aiff_runs(back).at(0), AG4_FIELD_TITLE);
    };
    CHECK(after(true) == "y");
    CHECK(after(false) == "x");
    SECTION("ag4_discard_changes clears both kinds") {
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, run, nullptr) == AG4_OK);
        int64_t made = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &made, nullptr) == AG4_OK);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        ag4_save_report report{};
        report.struct_size = sizeof report;
        REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
        CHECK(report.strategy == AG4_SAVE_NONE);
        CHECK(d.contents() == original);
    }
}

TEST_CASE("tag edit aiff: an AIFF-C file takes the same calls, FVER and COMM stay byte for byte", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "Old"), rb::comt({rb::CommentSpec{7, 1, "c"}}), a_junk(100)}, true);
    REQUIRE(form_of(original).type == "AIFC");
    Disk d(original, "song.aifc");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = aiff_runs(h).at(0);
    REQUIRE(ag4_set_tag_field(h.file, run, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(ag4_set_item_text(h.file, run, "ANNO", "", nullptr, "note", nullptr, nullptr) == AG4_OK);
    REQUIRE(ag4_append_item_text(h.file, items_named(h, run, "COMT").at(0), "c2", nullptr) == AG4_OK);
    int64_t chunk = 0;
    REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &chunk, nullptr) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, chunk, AG4_FIELD_ARTIST, "Chunk artist", nullptr) == AG4_OK);
    REQUIRE(saved(save_quietly(h)));
    const Bytes after = d.contents();
    CHECK(form_of(after).type == "AIFC");
    CHECK(a_kept(after, kAiffTagChunks) == a_kept(original, kAiffTagChunks));   // FVER, COMM, SSND
    Handle second;
    REQUIRE(open(second, d.path) == AG4_OK);
    CHECK(run_items(second, aiff_runs(second).at(0)) == (std::vector<std::string>{"NAME=New", "COMT=c", "COMT=c2", "ANNO=note"}));
    CHECK(tag_field(second, tag_of_type(second, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_ARTIST) == "Chunk artist");
}

TEST_CASE("tag edit aiff: a set by key on the chunks of a run gives the IDs of the items, also for an odd last chunk", "[tag-edit][aiff]") {
    // the layout leaf of the odd ANNO is longer than the tag's range by its pad byte
    Disk d(aiff_of({rb::text("NAME", "t"), rb::text("ANNO", "abc"), a_appl()}), "song.aiff");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = aiff_runs(h).at(0);
    const int64_t name = items_named(h, run, "NAME").at(0);
    const int64_t anno = items_named(h, run, "ANNO").at(0);
    int64_t id = 0;
    REQUIRE(ag4_set_item_text(h.file, run, "ANNO", "", nullptr, "xyz", &id, nullptr) == AG4_OK);
    CHECK(id == anno);
    REQUIRE(ag4_set_item_text(h.file, run, "NAME", "", nullptr, "u", &id, nullptr) == AG4_OK);
    CHECK(id == name);
    REQUIRE(ag4_set_item_text(h.file, run, "ANNO", "", nullptr, "again", &id, nullptr) == AG4_OK);
    CHECK(id == anno);
    REQUIRE(saved(save_quietly(h)));
    CHECK(run_items(h, aiff_runs(h).at(0)) == (std::vector<std::string>{"NAME=u", "ANNO=again"}));
}

TEST_CASE("tag edit aiff: Q14 as built: the removal of the first NAME makes a further NAME a run of its own under every strategy; InPlaceOnly refuses",
          "[tag-edit][aiff]") {
    // [NAME a][AUTH b] is run 1, NAME c is a further chunk (the second NAME of the form) and ends the run, [ANNO d] is run 2 (the reproduction of the review
    // of the branch, 2026-11-12).  The removal of NAME a makes NAME c the first NAME of the form: the layout keeps it apart with an empty JUNK on each side
    // where it would touch another run (decided by the owner, 2026-11-12, "Weg 3"), so run 2 neither gains it nor goes.
    const Bytes original = aiff_of({rb::text("NAME", "a"), rb::text("AUTH", "b"), rb::text("NAME", "c"), rb::text("ANNO", "d")});
    for (const auto& [strategy, padding] : {std::pair<int32_t, int64_t>{AG4_WRITE_AUTO, 4096}, {AG4_WRITE_ALWAYS_REBUILD, 4096}, {AG4_WRITE_ALWAYS_REBUILD, 0},
                                            {AG4_WRITE_IN_PLACE_ONLY, 4096}}) {
        for (const bool whole : {false, true}) {
            INFO("strategy " << strategy << " PaddingRiff " << padding << " remove_tag " << whole);
            Disk d(original, "song.aiff");
            ag4_config* config = nullptr;
            REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
            REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, strategy, nullptr) == AG4_OK);
            REQUIRE(ag4_config_set_int(config, AG4_OPT_PADDING_RIFF, padding, nullptr) == AG4_OK);
            const ag4_call_options o = with_config(config);
            {
                Handle h;
                REQUIRE(open(h, d.path, &o) == AG4_OK);
                const std::vector<int64_t> runs = aiff_runs(h);
                REQUIRE(runs.size() == 2);
                REQUIRE(run_items(h, runs[0]) == (std::vector<std::string>{"NAME=a", "AUTH=b"}));
                REQUIRE(run_items(h, runs[1]) == (std::vector<std::string>{"ANNO=d"}));
                if (whole)
                    REQUIRE(ag4_remove_tag(h.file, runs[0], nullptr) == AG4_OK);
                else
                    REQUIRE(ag4_remove_item(h.file, items_named(h, runs[0], "NAME").at(0), nullptr) == AG4_OK);
                if (strategy == AG4_WRITE_IN_PLACE_ONLY) {
                    ag4_status st = AG4_OK;
                    CHECK(save_error(h, &st) ==
                          "the further NAME chunk at offset 58 in the file as read would be read as a run of its own: it needs an empty JUNK chunk beside it, so "
                          "it cannot be written in place");
                    CHECK(st == AG4_UNSUPPORTED);
                } else {
                    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK_WITH_WARNINGS);
                    // FORM header 12, COMM 26, NAME a 10, AUTH b 10: NAME c stood at 58
                    CHECK(messages_of(h).find("warning\tthe further NAME chunk at offset 58 in the file as read will be read as a run of its own") != std::string::npos);
                }
            }
            ag4_config_free(config);
            if (strategy == AG4_WRITE_IN_PLACE_ONLY) {
                CHECK(d.contents() == original);
                continue;
            }
            Handle second;
            REQUIRE(open(second, d.path) == AG4_OK);
            std::vector<std::vector<std::string>> back;
            for (const int64_t run : aiff_runs(second)) back.push_back(run_items(second, run));
            if (whole)
                CHECK(back == (std::vector<std::vector<std::string>>{{"NAME=c"}, {"ANNO=d"}}));
            else
                CHECK(back == (std::vector<std::vector<std::string>>{{"AUTH=b"}, {"NAME=c"}, {"ANNO=d"}}));
            CHECK(a_kept(d.contents(), kAiffTagChunks) == a_kept(original, kAiffTagChunks));
        }
    }
}

TEST_CASE("tag edit aiff: Q14 as built: a further NAME between two ANNO runs becomes a run of its own; no run is absorbed", "[tag-edit][aiff]") {
    // the second reproduction of the review: [NAME a] APPL [ANNO x] NAME b [ANNO y]; ag4_remove_tag of run 1 read back one run [ANNO x, NAME b, ANNO y]
    const Bytes original = aiff_of({rb::text("NAME", "a"), a_appl(), rb::text("ANNO", "x"), rb::text("NAME", "b"), rb::text("ANNO", "y")});
    for (const auto& [strategy, padding] : {std::pair<int32_t, int64_t>{AG4_WRITE_AUTO, 4096}, {AG4_WRITE_ALWAYS_REBUILD, 4096}, {AG4_WRITE_ALWAYS_REBUILD, 0},
                                            {AG4_WRITE_IN_PLACE_ONLY, 4096}}) {
        INFO("strategy " << strategy << " PaddingRiff " << padding);
        Disk d(original, "song.aiff");
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, strategy, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_PADDING_RIFF, padding, nullptr) == AG4_OK);
        const ag4_call_options o = with_config(config);
        {
            Handle h;
            REQUIRE(open(h, d.path, &o) == AG4_OK);
            const std::vector<int64_t> runs = aiff_runs(h);
            REQUIRE(runs.size() == 3);
            REQUIRE(ag4_remove_tag(h.file, runs[0], nullptr) == AG4_OK);
            const ag4_status st = ag4_save_changes(h.file, nullptr, nullptr, nullptr);
            CHECK(st == (strategy == AG4_WRITE_IN_PLACE_ONLY ? AG4_UNSUPPORTED : AG4_OK_WITH_WARNINGS));
        }
        ag4_config_free(config);
        if (strategy == AG4_WRITE_IN_PLACE_ONLY) {
            CHECK(d.contents() == original);
            continue;
        }
        Handle second;
        REQUIRE(open(second, d.path) == AG4_OK);
        std::vector<std::vector<std::string>> back;
        for (const int64_t run : aiff_runs(second)) back.push_back(run_items(second, run));
        CHECK(back == (std::vector<std::vector<std::string>>{{"ANNO=x"}, {"NAME=b"}, {"ANNO=y"}}));
        CHECK(a_kept(d.contents(), kAiffTagChunks) == a_kept(original, kAiffTagChunks));
    }
}

TEST_CASE("tag edit aiff: a file changed or cut after the open is FILE_CHANGED at the save, never INTERNAL", "[tag-edit][aiff]") {
    const Bytes original = aiff_of({rb::text("NAME", "t"), rb::comt({rb::CommentSpec{1, 0, "c"}}), a_junk(20)});
    for (const bool cut : {false, true}) {
        INFO("cut " << cut);
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        REQUIRE(ag4_set_tag_field(h.file, run, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
        REQUIRE(ag4_replace_item_text(h.file, items_named(h, run, "COMT").at(0), "y", nullptr) == AG4_OK);
        Bytes changed = original;
        if (cut) changed.resize(60);
        else changed[50] = std::byte{'Z'};   // inside the run
        testsupport::write_file(d.local, changed);
        CHECK(save_quietly(h) == AG4_FILE_CHANGED);
        CHECK(d.contents() == changed);
    }
}

TEST_CASE("tag edit aiff: the call layer excludes every INTERNAL of the planner and the codec (the table of task 6)", "[tag-edit][aiff]") {
    // Each section tries to reach one AG4_INTERNAL of plan_aiff_tags or build_aiff_text_changes through the C API.  A call that a guard should refuse but
    // accepts goes on to use what it made, so that a missing guard shows as -900 at the save, not only as a wrong status.
    const auto save_checked = [](Handle& h, const Disk& d, const Bytes& original) {
        const ag4_status st = save_quietly(h);
        INFO("save " << ag4_status_name(st));
        CHECK(st != AG4_INTERNAL);
        if (!saved(st)) CHECK(d.contents() == original);
        return st;
    };
    SECTION("a new tag of another type (ag4_add_tag's AIFF list)") {
        const Bytes original = aiff_of({rb::text("NAME", "t"), a_junk(20)});
        for (int32_t type = 1; type <= AG4_TAG_ASF_METADATA; ++type) {
            INFO("type " << type);
            Disk d(original, "song.aiff");
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            if (type == AG4_TAG_AIFF_TEXT) REQUIRE(ag4_remove_tag(h.file, aiff_runs(h).at(0), nullptr) == AG4_OK);
            int64_t tag = 0;
            const ag4_status st = ag4_add_tag(h.file, type, &tag, nullptr);
            const bool allowed = type == AG4_TAG_AIFF_TEXT || type == AG4_TAG_ID3V2_3 || type == AG4_TAG_ID3V2_4 || type == AG4_TAG_ID3V2_IN_CONTAINER ||
                                 type == AG4_TAG_ID3V1 || type == AG4_TAG_APE1 || type == AG4_TAG_APE2;   // behind the form (A2)
            CHECK(st == (allowed ? AG4_OK : AG4_UNSUPPORTED));
            if (st == AG4_OK) CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_COMMENT, "c", nullptr) != AG4_INTERNAL);
            save_checked(h, d, original);
        }
    }
    SECTION("more than one new run or chunk (holds counts a new tag)") {
        const Bytes original = aiff_of({a_junk(20)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t a = 0, b = 0, c = 0, x = 0, y = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &a, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, a, AG4_FIELD_COMMENT, "first", nullptr) == AG4_OK);
        CHECK(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &b, nullptr) == AG4_UNSUPPORTED);
        if (b != 0) CHECK(ag4_set_tag_field(h.file, b, AG4_FIELD_COMMENT, "second", nullptr) != AG4_INTERNAL);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &x, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, x, AG4_FIELD_TITLE, "one", nullptr) == AG4_OK);
        for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_ID3V2_IN_CONTAINER}) {
            y = 0;
            CHECK(ag4_add_tag(h.file, type, &y, nullptr) == AG4_UNSUPPORTED);
            if (y != 0) CHECK(ag4_set_tag_field(h.file, y, AG4_FIELD_TITLE, "two", nullptr) != AG4_INTERNAL);
        }
        // add, remove the new tag, add again: the planner sees one new run
        REQUIRE(ag4_remove_tag(h.file, a, nullptr) == AG4_OK);
        CHECK(ag4_remove_tag(h.file, a, nullptr) == AG4_NOT_FOUND);
        CHECK(ag4_set_tag_field(h.file, a, AG4_FIELD_TITLE, "x", nullptr) == AG4_NOT_FOUND);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &c, nullptr) == AG4_OK);
        CHECK(c != a);
        REQUIRE(ag4_set_tag_field(h.file, c, AG4_FIELD_TITLE, "again", nullptr) == AG4_OK);
        b = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &b, nullptr) == AG4_UNSUPPORTED);
        if (b != 0) CHECK(ag4_set_tag_field(h.file, b, AG4_FIELD_COMMENT, "third", nullptr) != AG4_INTERNAL);
        REQUIRE(saved(save_checked(h, d, original)));
        REQUIRE(aiff_runs(h).size() == 1);
        CHECK(run_items(h, aiff_runs(h)[0]) == (std::vector<std::string>{"NAME=again"}));
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_TITLE) == "one");
    }
    SECTION("a new run beside a run that stays (holds, P7; a removed tag cannot come back, rule 5)") {
        const Bytes original = aiff_of({rb::text("NAME", "a"), a_appl(), rb::text("AUTH", "b"), a_junk(20)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<int64_t> runs = aiff_runs(h);
        REQUIRE(runs.size() == 2);
        const auto try_add = [&](const char* comment) {
            int64_t tag = 0;
            const ag4_status st = ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &tag, nullptr);
            CHECK(st == AG4_UNSUPPORTED);
            if (st == AG4_OK) CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_COMMENT, comment, nullptr) != AG4_INTERNAL);
        };
        try_add("both stay");
        REQUIRE(ag4_remove_tag(h.file, runs[0], nullptr) == AG4_OK);
        try_add("the second stays");
        REQUIRE(ag4_set_tag_field(h.file, runs[1], AG4_FIELD_TITLE, "kept", nullptr) == AG4_OK);   // the NAME of the removed run is free
        try_add("the second stays, with changes");
        CHECK(ag4_set_tag_field(h.file, runs[0], AG4_FIELD_TITLE, "back", nullptr) == AG4_NOT_FOUND);   // rule 5
        CHECK(ag4_remove_tag(h.file, runs[0], nullptr) == AG4_NOT_FOUND);
        REQUIRE(saved(save_checked(h, d, original)));
        REQUIRE(aiff_runs(h).size() == 1);
        CHECK(run_items(h, aiff_runs(h)[0]) == (std::vector<std::string>{"AUTH=b", "NAME=kept"}));
    }
    SECTION("a new chunk beside a readable chunk that stays (holds)") {
        const Bytes original = aiff_of({rb::id3(id3_tag_v(3), true), a_junk(20), rb::id3(id3_tag_v(4), true)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        std::vector<int64_t> chunks;
        for (const int64_t id : tag_ids(h))
            if (info_of(h, id).type == AG4_TAG_ID3V2_IN_CONTAINER) chunks.push_back(id);
        REQUIRE(chunks.size() == 2);
        int64_t tag = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &tag, nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_remove_tag(h.file, chunks[0], nullptr) == AG4_OK);
        tag = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &tag, nullptr) == AG4_UNSUPPORTED);   // the second stays
        if (tag != 0) CHECK(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "new", nullptr) != AG4_INTERNAL);
        REQUIRE(ag4_set_tag_field(h.file, chunks[1], AG4_FIELD_TITLE, "Second", nullptr) == AG4_OK);
        REQUIRE(saved(save_checked(h, d, original)));
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_TITLE) == "Second");
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER), nullptr) == AG4_OK);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_IN_CONTAINER, &tag, nullptr) == AG4_OK);   // every chunk goes: allowed (P7)
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "Third", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK(tag_field(h, tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_TITLE) == "Third");
    }
    SECTION("an edit that names a tag neither in the form nor around it, or a tag of the form the planner does not write (target_of: tags of the model and new tags)") {
        const Bytes form = aiff_of({rb::text("NAME", "One"), rb::comt({rb::CommentSpec{5, 1, "c1"}, rb::CommentSpec{6, 0, "c2"}}), rb::text("ANNO", "a"), a_junk(64), a_appl(),
                                    rb::text("AUTH", "Art"), rb::text("ANNO", "b"), rb::id3(id3_tag_v(3, 200), true), a_junk(30)});
        const std::string lyr = "LYRICSBEGINLYR00005hello";
        const std::string size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
        const Bytes original = wc::mb::cat({id3_tag_v(3), id3_tag_v(4), form, wc::ape_tag("Title", "Ape"), wc::mb::text(lyr + size + "LYRICS200"), wc::id3v1_tag()});
        const uint8_t some[] = {1, 2};
        Disk probe(original, "song.aiff");
        size_t tags_seen = 0;
        {
            Handle h;
            REQUIRE(open(h, probe.path) == AG4_OK);
            const uint64_t begin = form_begin(original), end = begin + form.size();
            for (const int64_t id : tag_ids(h)) {
                const ag4_tag_info info = info_of(h, id);
                const bool inside = static_cast<uint64_t>(info.offset) >= begin && static_cast<uint64_t>(info.offset) < end;
                INFO("tag " << id << " type " << info.type << " at " << info.offset);
                if (inside) CHECK((info.type == AG4_TAG_AIFF_TEXT || info.type == AG4_TAG_ID3V2_IN_CONTAINER));   // the only types of the form
            }
            tags_seen = tag_ids(h).size();
        }
        REQUIRE(tags_seen >= 7);
        for (size_t which = 0; which < tags_seen; ++which) {
            for (int call = 0; call < 9; ++call) {
                Disk d(original, "song.aiff");
                Handle h;
                REQUIRE(open(h, d.path) == AG4_OK);
                const int64_t tag = tag_ids(h)[which];
                const std::vector<int64_t> items = item_ids(h, tag);
                ag4_status st = AG4_OK;
                switch (call) {
                    case 0: st = ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "x", nullptr); break;
                    case 1: st = ag4_remove_tag_field(h.file, tag, AG4_FIELD_COMMENT, nullptr); break;
                    case 2: st = ag4_set_item_text(h.file, tag, "NAME", "", nullptr, "x", nullptr, nullptr); break;
                    case 3: st = ag4_set_item_bytes(h.file, tag, "NAME", "", some, 2, nullptr, nullptr); break;
                    case 4: st = items.empty() ? AG4_OK : ag4_replace_item_text(h.file, items.front(), "x", nullptr); break;
                    case 5: st = items.empty() ? AG4_OK : ag4_append_item_text(h.file, items.back(), "x", nullptr); break;
                    case 6: st = items.empty() ? AG4_OK : ag4_remove_item(h.file, items.back(), nullptr); break;
                    case 7: st = ag4_remove_tag(h.file, tag, nullptr); break;
                    case 8: st = ag4_set_item_text(h.file, tag, "COMT", "", nullptr, "x", nullptr, nullptr); break;
                }
                INFO("tag " << which << " type " << info_of(h, tag).type << " call " << call << " status " << ag4_status_name(st));
                CHECK(st != AG4_INTERNAL);
                if (saved(save_checked(h, d, original))) {
                    Handle back;
                    CHECK(open(back, d.path) == AG4_OK);
                }
            }
        }
    }
    SECTION("the codec's target names no item: a removal takes the alias IDs of the item with it (item_target, the alias group)") {
        const Bytes original = aiff_of({rb::text("NAME", "a"), rb::comt({rb::CommentSpec{1, 0, "c1"}, rb::CommentSpec{2, 0, "c2"}}), rb::text("ANNO", "x"), rb::text("ANNO", "y"), a_junk(60)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        const int64_t c1 = items_named(h, run, "COMT").at(0), c2 = items_named(h, run, "COMT").at(1);
        const int64_t x = items_named(h, run, "ANNO").at(0);
        // the provisional IDs are taken one per call: a set of a key the run lacks hands out its own, T0; the next set by key has T0 + 1 as target
        int64_t t0 = 0, id = 0;
        REQUIRE(ag4_set_item_text(h.file, run, "AUTH", "", nullptr, "t0", &t0, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, run, "ANNO", "", nullptr, "x2", &id, nullptr) == AG4_OK);
        CHECK(id == x);
        const int64_t x_alias = t0 + 1;
        REQUIRE(ag4_replace_item_text(h.file, x_alias, "x3", nullptr) == AG4_OK);   // the alias names the ANNO
        REQUIRE(ag4_set_item_text(h.file, run, "COMT", "", nullptr, "c1b", &id, nullptr) == AG4_OK);
        CHECK(id == c1);
        const int64_t c1_alias = t0 + 2;
        REQUIRE(ag4_remove_item(h.file, x, nullptr) == AG4_OK);
        for (const int64_t gone : {x, x_alias}) {
            INFO("item " << gone);
            CHECK(ag4_replace_item_text(h.file, gone, "z", nullptr) == AG4_NOT_FOUND);
            CHECK(ag4_append_item_text(h.file, gone, "z", nullptr) == AG4_NOT_FOUND);
            CHECK(ag4_remove_item(h.file, gone, nullptr) == AG4_NOT_FOUND);
        }
        REQUIRE(ag4_remove_item(h.file, c1_alias, nullptr) == AG4_OK);   // by the alias: the model ID goes too
        CHECK(ag4_replace_item_text(h.file, c1, "z", nullptr) == AG4_NOT_FOUND);
        REQUIRE(ag4_remove_item(h.file, c2, nullptr) == AG4_OK);   // the last comment: the COMT goes
        CHECK(ag4_append_item_text(h.file, c2, "z", nullptr) == AG4_NOT_FOUND);
        int64_t fresh = 0;
        REQUIRE(ag4_set_item_text(h.file, run, "COMT", "", nullptr, "new", &fresh, nullptr) == AG4_OK);   // a new COMT at the end of the run
        CHECK(fresh != c1);
        CHECK(fresh != c2);
        REQUIRE(ag4_append_item_text(h.file, fresh, "newer", nullptr) == AG4_OK);
        for (const int64_t none : {int64_t{0}, int64_t{-1}, int64_t{999999}, run}) {
            INFO("item " << none);
            CHECK(ag4_replace_item_text(h.file, none, "z", nullptr) == AG4_NOT_FOUND);
            CHECK(ag4_remove_item(h.file, none, nullptr) == AG4_NOT_FOUND);
        }
        REQUIRE(saved(save_checked(h, d, original)));
        CHECK(run_items(h, aiff_runs(h).at(0)) == (std::vector<std::string>{"NAME=a", "ANNO=y", "AUTH=t0", "COMT=new", "COMT=newer"}));
    }
    SECTION("the codec's target names no item: the items of a removed tag, and of a removed new tag") {
        const Bytes original = aiff_of({rb::text("NAME", "a"), rb::comt({rb::CommentSpec{1, 0, "c1"}}), rb::text("ANNO", "x"), a_junk(20)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        const std::vector<int64_t> items = item_ids(h, run);
        int64_t made = 0;
        REQUIRE(ag4_set_item_text(h.file, run, "AUTH", "", nullptr, "m", &made, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, run, nullptr) == AG4_OK);
        std::vector<int64_t> all = items;
        all.push_back(made);
        for (const int64_t item : all) {
            INFO("item " << item);
            CHECK(ag4_replace_item_text(h.file, item, "z", nullptr) == AG4_NOT_FOUND);
            CHECK(ag4_append_item_text(h.file, item, "z", nullptr) == AG4_NOT_FOUND);
            CHECK(ag4_remove_item(h.file, item, nullptr) == AG4_NOT_FOUND);
        }
        CHECK(ag4_set_item_text(h.file, run, "NAME", "", nullptr, "z", nullptr, nullptr) == AG4_NOT_FOUND);
        int64_t fresh = 0, name = 0, comment = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &fresh, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, fresh, "NAME", "", nullptr, "n", &name, nullptr) == AG4_OK);
        REQUIRE(ag4_replace_item_text(h.file, name, "n2", nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, fresh, "COMT", "", nullptr, "c", &comment, nullptr) == AG4_OK);
        REQUIRE(ag4_append_item_text(h.file, comment, "d", nullptr) == AG4_OK);
        REQUIRE(ag4_remove_item(h.file, comment, nullptr) == AG4_OK);
        CHECK(ag4_append_item_text(h.file, comment, "e", nullptr) == AG4_NOT_FOUND);
        REQUIRE(ag4_remove_item(h.file, name, nullptr) == AG4_OK);
        CHECK(ag4_replace_item_text(h.file, name, "n3", nullptr) == AG4_NOT_FOUND);
        int64_t again = 0;
        REQUIRE(ag4_set_item_text(h.file, fresh, "NAME", "", nullptr, "n4", &again, nullptr) == AG4_OK);   // a new NAME
        CHECK(again != name);
        REQUIRE(saved(save_checked(h, d, original)));
        REQUIRE(aiff_runs(h).size() == 1);
        CHECK(run_items(h, aiff_runs(h)[0]) == (std::vector<std::string>{"COMT=d", "NAME=n4"}));
        // a new tag removed takes the items of its changes with it
        int64_t gone = 0, item = 0;
        REQUIRE(ag4_remove_tag(h.file, aiff_runs(h)[0], nullptr) == AG4_OK);
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &gone, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, gone, "ANNO", "", nullptr, "q", &item, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, gone, nullptr) == AG4_OK);
        CHECK(ag4_replace_item_text(h.file, item, "z", nullptr) == AG4_NOT_FOUND);
        CHECK(ag4_remove_item(h.file, item, nullptr) == AG4_NOT_FOUND);
        CHECK(save_checked(h, d, d.contents()) != AG4_INTERNAL);
    }
    SECTION("the codec's target names no item: field changes, then item calls on what they dropped (P3)") {
        const Bytes original = aiff_of({rb::text("NAME", "a"), rb::comt({rb::CommentSpec{1, 0, "c1"}, rb::CommentSpec{2, 0, "c2"}}), rb::text("ANNO", "x"), rb::text("ANNO", "y"), a_junk(60)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = aiff_runs(h).at(0);
        const int64_t name = items_named(h, run, "NAME").at(0);
        const int64_t c1 = items_named(h, run, "COMT").at(0), c2 = items_named(h, run, "COMT").at(1);
        const int64_t y = items_named(h, run, "ANNO").at(1);
        REQUIRE(ag4_set_tag_field(h.file, run, AG4_FIELD_COMMENT, "v", nullptr) == AG4_OK);   // c1 takes it, c2, x and y go
        REQUIRE(ag4_remove_item(h.file, y, nullptr) == AG4_OK);                               // nothing is left to remove
        CHECK(ag4_remove_item(h.file, y, nullptr) == AG4_NOT_FOUND);
        REQUIRE(ag4_append_item_text(h.file, c2, "z", nullptr) == AG4_OK);
        ag4_status st = AG4_OK;
        CHECK(save_error(h, &st).find("the COMT item was removed by a field change in this set of changes") != std::string::npos);
        CHECK(st == AG4_UNSUPPORTED);
        CHECK(d.contents() == original);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, run, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(ag4_replace_item_text(h.file, name, "back", nullptr) == AG4_OK);
        CHECK(save_checked(h, d, original) == AG4_UNSUPPORTED);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, run, AG4_FIELD_COMMENT, nullptr) == AG4_OK);     // every comment and ANNO, and the COMT
        REQUIRE(ag4_remove_item(h.file, c1, nullptr) == AG4_OK);
        int64_t again = 0;
        REQUIRE(ag4_set_item_text(h.file, run, "COMT", "", nullptr, "new", &again, nullptr) == AG4_OK);
        REQUIRE(ag4_append_item_text(h.file, again, "newer", nullptr) == AG4_OK);
        REQUIRE(saved(save_checked(h, d, original)));
        CHECK(run_items(h, aiff_runs(h).at(0)) == (std::vector<std::string>{"NAME=a", "COMT=new", "COMT=newer"}));
    }
    SECTION("a damaged neighbouring run: the cross-run check of Q9 takes its failing replay as holding nothing") {
        const Bytes original = aiff_of({rb::text("NAME", "a"), a_appl(), rb::text("ANNO", "b"), a_damaged_comt(), a_junk(20)});
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<int64_t> runs = aiff_runs(h);
        REQUIRE(runs.size() == 2);
        CHECK(info_of(h, runs[1]).damaged != 0);
        CHECK(ag4_set_tag_field(h.file, runs[1], AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);   // rule 9
        CHECK(ag4_set_item_text(h.file, runs[1], "ANNO", "", nullptr, "x", nullptr, nullptr) == AG4_UNSUPPORTED);
        const std::vector<int64_t> damaged_items = item_ids(h, runs[1]);
        REQUIRE(!damaged_items.empty());
        CHECK(ag4_replace_item_text(h.file, damaged_items.front(), "x", nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_remove_item(h.file, damaged_items.front(), nullptr) == AG4_OK);   // accepted at the call, refused at the save (rule 9)
        ag4_error* e = nullptr;
        const ag4_status st = ag4_set_tag_field(h.file, runs[0], AG4_FIELD_ARTIST, "x", &e);   // replays the damaged run: its failure is no answer
        CHECK(call_error(st, e) == "Ok: ");
        REQUIRE(ag4_set_item_text(h.file, runs[0], "COMT", "", nullptr, "c", nullptr, nullptr) == AG4_OK);
        ag4_status save = AG4_OK;
        CHECK(save_error(h, &save).find("the text chunks are damaged: they can be removed, not changed") != std::string::npos);
        CHECK(save == AG4_UNSUPPORTED);
        CHECK(d.contents() == original);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, runs[1], nullptr) == AG4_OK);   // a damaged run can be removed
        REQUIRE(ag4_set_tag_field(h.file, runs[0], AG4_FIELD_ARTIST, "x", nullptr) == AG4_OK);
        REQUIRE(saved(save_checked(h, d, original)));
        REQUIRE(aiff_runs(h).size() == 1);
        CHECK(run_items(h, aiff_runs(h)[0]) == (std::vector<std::string>{"NAME=a", "AUTH=x"}));
    }
}

TEST_CASE("tag edit aiff: random sequences of calls never reach AG4_INTERNAL and never touch COMM and SSND (300 runs, fixed seed)", "[tag-edit][aiff]") {
    const std::string lyr = "LYRICSBEGINLYR00005hello";
    const std::string lyr_size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
    // three files: two runs (a COMT of two comments in the first), a further NAME, an ID3 chunk, room, the tags around the form; AIFF-C; a damaged run
    const std::vector<Bytes> files = {
        wc::mb::cat({id3_tag_v(3),
                     aiff_of({rb::text("NAME", "One"), rb::comt({rb::CommentSpec{10, 1, "c1"}, rb::CommentSpec{20, 0, "c2"}}), rb::text("ANNO", "a"), a_junk(40), a_appl(), rb::text("AUTH", "Art"),
                              rb::text("ANNO", "b"), rb::text("NAME", "further"), a_junk(20), rb::id3(id3_tag_v(4, 200), true), a_junk(30)}),
                     wc::ape_tag("Title", "Ape"), wc::id3v1_tag()}),
        aiff_of({rb::text("NAME", "C"), rb::text("ANNO", "odd"), a_appl(), rb::text("(c) ", "2026"), rb::comt({}), a_junk(16), rb::id3(id3_tag_v(3, 200), false)}, true),
        wc::mb::cat({aiff_of({rb::text("NAME", "D"), a_junk(10), a_appl(), rb::text("AUTH", "d"), a_damaged_comt(), rb::text("ANNO", "z"), a_appl(), rb::text("ANNO", "e")}),
                     wc::mb::text(lyr + lyr_size + "LYRICS200"), wc::id3v1_tag()}),
    };
    const char* keys[] = {"NAME", "AUTH", "(c) ", "ANNO", "COMT", "(c)", "name", "APPL", "TIT2", "INAM", "TXXX", "COMM"};
    const std::string big(65536, 'b');
    std::mt19937 rng(20261112);
    int saved_runs = 0, written_runs = 0, refused_saves = 0;
    // step 6d: general fields mixed into the calls, from a stream of their own (the files and the calls per tag stay those of the runs before), and saves
    // under every SecondaryTags policy and write strategy
    std::mt19937 frng(20261112 + 6);
    int field_calls = 0;
    const char* field_values[] = {"v", "", "\xd0\x96", "New title12", "1/2", "One", "x"};
    for (int run = 0; run < 300; ++run) {
        const Bytes& original = files[static_cast<size_t>(run) % files.size()];
        const aw::Form before = form_of(original);
        std::vector<std::pair<std::string, Bytes>> audio;   // COMM and SSND: no save of a tag may touch them
        for (const aw::ParsedChunk& c : before.chunks)
            if (c.id == "COMM" || c.id == "SSND") audio.emplace_back(c.id, aw::payload(original, c));
        REQUIRE(audio.size() == 2);
        Disk d(original, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        std::vector<int64_t> tags = tag_ids(h);
        std::vector<int64_t> items;
        for (const int64_t t : tags)
            for (const int64_t i : item_ids(h, t)) items.push_back(i);
        tags.push_back(999999);   // an ID that names nothing
        items.push_back(888888);
        const auto pick = [&](const std::vector<int64_t>& v) { return v[rng() % v.size()]; };
        const int ops = 1 + static_cast<int>(rng() % 10);
        std::string trace;
        for (int k = 0; k < ops; ++k) {
            const int op = static_cast<int>(rng() % 11);
            const int64_t tag = pick(tags), item = pick(items);
            const int32_t field = (rng() % 2 == 0) ? static_cast<int32_t>(1 + rng() % AG4_FIELD_REPLAYGAIN_ALBUM) : std::vector<int32_t>{AG4_FIELD_TITLE, AG4_FIELD_ARTIST, AG4_FIELD_COPYRIGHT, AG4_FIELD_COMMENT}[rng() % 4];
            const char* key = keys[rng() % (sizeof keys / sizeof keys[0])];
            const unsigned v = static_cast<unsigned>(rng() % 20);
            const char* value = v < 4 ? "" : v == 4 ? "Caf\xC3\xA9" : v == 5 ? big.c_str() : v < 12 ? "v" : "odd";
            int64_t made = 0;
            ag4_status st = AG4_OK;
            switch (op) {
                case 0: case 1: st = ag4_set_tag_field(h.file, tag, field, value, nullptr); break;
                case 2: st = ag4_remove_tag_field(h.file, tag, field, nullptr); break;
                case 3: case 4: st = ag4_set_item_text(h.file, tag, key, (rng() % 8 == 0) ? "d" : "", nullptr, value, &made, nullptr); if (st == AG4_OK) items.push_back(made); break;
                case 5: { const uint8_t b[] = {1, 2, 3}; st = ag4_set_item_bytes(h.file, tag, key, "", b, 3, &made, nullptr); if (st == AG4_OK) items.push_back(made); break; }
                case 6: st = ag4_replace_item_text(h.file, item, value, nullptr); break;
                case 7: st = ag4_append_item_text(h.file, item, value, nullptr); break;
                case 8: st = ag4_remove_item(h.file, item, nullptr); break;
                case 9: { const int32_t types[] = {AG4_TAG_AIFF_TEXT, AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_ID3V2_IN_CONTAINER, static_cast<int32_t>(1 + rng() % AG4_TAG_ASF_METADATA)};
                          st = ag4_add_tag(h.file, types[rng() % 5], &made, nullptr); if (st == AG4_OK) tags.push_back(made); break; }
                case 10: st = ag4_remove_tag(h.file, tag, nullptr); break;
            }
            trace += " op" + std::to_string(op) + ":" + ag4_status_name(st);
            INFO("run " << run << trace);
            REQUIRE(st != AG4_INTERNAL);
            if (frng() % 3 == 0) {   // a general field: set or removed, the text fields more often
                ++field_calls;
                const int32_t f = frng() % 2 == 0 ? std::vector<int32_t>{AG4_FIELD_TITLE, AG4_FIELD_ARTIST, AG4_FIELD_COPYRIGHT, AG4_FIELD_COMMENT}[frng() % 4]
                                                  : 1 + static_cast<int32_t>(frng() % AG4_FIELD_REPLAYGAIN_ALBUM);
                const ag4_status fs = frng() % 4 == 0 ? ag4_remove_field(h.file, f, nullptr) : ag4_set_field(h.file, f, field_values[frng() % 7], nullptr);
                trace += " field" + std::to_string(f) + ":" + ag4_status_name(fs);
                REQUIRE(fs != AG4_INTERNAL);
            }
        }
        INFO("run " << run << trace);
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        static const int32_t kPolicies[] = {AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE};
        static const int32_t kStrategies[] = {AG4_WRITE_AUTO, AG4_WRITE_AUTO, AG4_WRITE_ALWAYS_REBUILD, AG4_WRITE_IN_PLACE_ONLY};
        REQUIRE(ag4_config_set_int(config, AG4_OPT_SECONDARY_TAGS, kPolicies[frng() % 3], nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, kStrategies[frng() % 4], nullptr) == AG4_OK);
        ag4_call_options options{};
        options.struct_size = sizeof options;
        options.config = config;
        ag4_error* e = nullptr;
        const ag4_status st = ag4_save_changes(h.file, &options, nullptr, &e);
        ag4_error_free(e);
        ag4_config_free(config);
        REQUIRE(st != AG4_INTERNAL);
        if (saved(st)) {
            ++saved_runs;
            const Bytes after = d.contents();
            std::vector<std::pair<std::string, Bytes>> kept;
            for (const aw::ParsedChunk& c : form_of(after).chunks)
                if (c.id == "COMM" || c.id == "SSND") kept.emplace_back(c.id, aw::payload(after, c));
            CHECK(kept == audio);
            if (after != original) ++written_runs;
            Handle back;
            CHECK(open(back, d.path) == AG4_OK);
        } else {
            ++refused_saves;
            CHECK(d.contents() == original);
        }
    }
    CHECK(saved_runs > 150);
    CHECK(written_runs > 150);   // saves that wrote something, not only saves without a change
    CHECK(refused_saves > 3);
    CHECK(field_calls > 200);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Tag-level AIFF, task 7: the property test.  A model of the text runs (items per key, in reading order, the IDs the calls handed out, the stamps of the
// comments) is carried through random sequences of calls; after the save every chunk and tag not named is byte for byte as it was, every run is read
// back with the items the model says in the order the model says, and the audio is untouched.  The model is written from the rules of the plan (P1 to P4,
// Q9 to Q11, Q14 as built), not from the codec: an expectation that disagrees with the library is looked at, never adapted blindly.
// ---------------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct MItem {
    std::string key{};
    std::string text{};
    int64_t id = 0;         // 0: no ID is known (an item that a field call or an append made)
    uint32_t stamp = 0;     // comments only
    uint16_t marker = 0;
    bool fresh = false;     // a comment of this set of changes: its stamp is the time of the save
    bool slot = false;      // a COMT chunk without a comment (key "COMT"): part of the run at its place, no item
};

MItem make_item(const std::string& key, const std::string& text, uint32_t stamp = 0, uint16_t marker = 0, bool fresh = false) {
    MItem m;
    m.key = key;
    m.text = text;
    m.stamp = stamp;
    m.marker = marker;
    m.fresh = fresh;
    return m;
}

MItem empty_comt_slot() {
    MItem m = make_item("COMT", "");
    m.slot = true;
    return m;
}

struct MRun {
    int64_t tag = 0;
    bool removed = false;
    std::vector<MItem> items{};       // in reading order; a COMT's comments stand together at the place of the chunk
    std::vector<int64_t> dropped{};   // IDs of items that a Comment field or its removal dropped in this set (P3)

    bool exists() const { return !removed && !items.empty(); }
    int first(const std::string& key) const {   // the first item of the key (a slot is no item)
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].key == key && !items[i].slot) return static_cast<int>(i);
        return -1;
    }
    int slot_at() const {
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].slot) return static_cast<int>(i);
        return -1;
    }
    bool has_chunk(const std::string& key) const { return first(key) >= 0 || (key == "COMT" && slot_at() >= 0); }
    // an append: behind the last item of the key (a comment behind the last comment of the COMT, an ANNO behind the last ANNO of the run, Q10)
    void insert_after_last(const MItem& m) {
        int last = -1;
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].key == m.key && !items[i].slot) last = static_cast<int>(i);
        if (last < 0) items.push_back(m);
        else items.insert(items.begin() + last + 1, m);
    }
    void drop_comments() {   // the Comment field removed: every comment and ANNO and every COMT chunk
        std::vector<MItem> kept;
        for (const MItem& m : items) {
            if (m.key == "ANNO" || m.key == "COMT") {
                if (m.id != 0) dropped.push_back(m.id);
            } else {
                kept.push_back(m);
            }
        }
        items = kept;
    }
    std::vector<std::string> listed() const {   // "KEY=text" in reading order
        std::vector<std::string> out;
        for (const MItem& m : items)
            if (!m.slot) out.push_back(m.key + "=" + m.text);
        return out;
    }
};

// The chunks of a run: one chunk per text item, one COMT for the comments (at the place of the first), an empty COMT where the slot stands.
std::vector<rb::Chunk> aiff_run_chunks(const MRun& r) {
    std::vector<rb::Chunk> out;
    bool comt_done = false;
    for (const MItem& m : r.items) {
        if (m.slot) {
            out.push_back(rb::comt({}));
        } else if (m.key == "COMT") {
            if (comt_done) continue;
            comt_done = true;
            std::vector<rb::CommentSpec> specs;
            for (const MItem& c : r.items)
                if (c.key == "COMT" && !c.slot) specs.push_back(rb::CommentSpec{c.stamp, c.marker, c.text});
            out.push_back(rb::comt(specs));
        } else {
            out.push_back(rb::text(m.key, m.text));
        }
    }
    return out;
}

using AiffGroup = std::vector<std::pair<std::string, Bytes>>;

// The text chunks as the reader groups them (AIFF 1.3 and the reader's rule): a run is a sequence of adjacent text chunks; a second NAME, AUTH, "(c) " or
// COMT of the form ends the run and is a unit of its own, as is every run.
std::vector<AiffGroup> aiff_text_units(const Bytes& f) {
    static const std::set<std::string> texts = {"NAME", "AUTH", "(c) ", "ANNO", "COMT"};
    static const std::set<std::string> once = {"NAME", "AUTH", "(c) ", "COMT"};
    std::vector<AiffGroup> out;
    AiffGroup cur;
    std::set<std::string> seen;
    const auto flush = [&] {
        if (!cur.empty()) out.push_back(cur);
        cur.clear();
    };
    for (const aw::ParsedChunk& c : form_of(f).chunks) {
        if (!texts.count(c.id)) {
            flush();
            continue;
        }
        if (once.count(c.id) && seen.count(c.id)) {
            flush();
            out.push_back(AiffGroup{{c.id, aw::payload(f, c)}});
            continue;
        }
        if (once.count(c.id)) seen.insert(c.id);
        cur.emplace_back(c.id, aw::payload(f, c));
    }
    flush();
    return out;
}

struct AiffCounts {
    int q9_refused = 0;     // calls refused because another run holds the once-per-form chunk (Q9)
    int empty_values = 0;   // calls with the value "" (Q11)
};

// One random call on the run `which` of text chunks and the same change in the model.  Every run may be sent NAME, AUTH, "(c) " and COMT; while another
// run holds the chunk after the changes so far the call is refused (Q9) and the model stays as it is.
void aiff_text_op(Handle& h, std::mt19937& rng, MRun (&model)[3], size_t which, std::string& trace, AiffCounts& counts) {
    MRun& r = model[which];
    if (r.removed) return;
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    const std::string value = pick(5) == 0 ? std::string() : "v" + std::to_string(pick(100000));
    if (value.empty()) ++counts.empty_values;
    const unsigned kind = pick(15);
    std::vector<size_t> known;   // items whose ID the model knows
    for (size_t i = 0; i < r.items.size(); ++i)
        if (r.items[i].id != 0) known.push_back(i);
    const auto other_holds = [&](const std::string& key) {
        for (size_t j = 0; j < 3; ++j)
            if (j != which && !model[j].removed && model[j].has_chunk(key)) return true;
        return false;
    };
    const auto set_by_key = [&](const std::string& key) {
        int64_t id = 0;
        trace += " set_item " + key + "=" + value + ";";
        const ag4_status st = ag4_set_item_text(h.file, r.tag, key.c_str(), "", nullptr, value.c_str(), &id, nullptr);
        if (key != "ANNO" && !r.has_chunk(key) && other_holds(key)) {   // Q9, Q10: a chunk the run lacks while another run holds one
            CHECK(st == AG4_UNSUPPORTED);
            ++counts.q9_refused;
            return;
        }
        REQUIRE(st == AG4_OK);
        REQUIRE(id != 0);
        const int i = r.first(key);
        if (i >= 0) {   // the first item of the key changes where it stands; a comment keeps its stamp and marker
            MItem& m = r.items[static_cast<size_t>(i)];
            if (m.id != 0) CHECK(id == m.id);   // the item it changes
            else m.id = id;
            m.text = value;
        } else {
            MItem m = make_item(key, value, 0, 0, key == "COMT");
            m.id = id;
            const int slot = key == "COMT" ? r.slot_at() : -1;
            if (slot >= 0) r.items[static_cast<size_t>(slot)] = m;   // P2a: the comment goes into the COMT chunk the run has, at its place
            else r.items.push_back(m);                               // P2e: a new chunk at the end of the run
        }
    };
    const auto set_field = [&](int32_t field, const char* name, const std::string& key) {
        trace += std::string(" set_") + name + " " + value + ";";
        const ag4_status st = ag4_set_tag_field(h.file, r.tag, field, value.c_str(), nullptr);
        if (other_holds(key)) {   // Q9: a value while another run holds the chunk ("" is a value)
            CHECK(st == AG4_UNSUPPORTED);
            ++counts.q9_refused;
            return;
        }
        REQUIRE(st == AG4_OK);
        const int i = r.first(key);
        if (i >= 0) r.items[static_cast<size_t>(i)].text = value;
        else r.items.push_back(make_item(key, value));
    };
    switch (kind) {
        case 0:
            set_field(AG4_FIELD_TITLE, "title", "NAME");
            break;
        case 1:
            set_field(AG4_FIELD_ARTIST, "artist", "AUTH");
            break;
        case 2:
            set_field(AG4_FIELD_COPYRIGHT, "copyright", "(c) ");
            break;
        case 3: {   // P1: the target of C1 within the run keeps its place, stamp and marker; every other comment and ANNO goes
            trace += " set_comment " + value + ";";
            REQUIRE(ag4_set_tag_field(h.file, r.tag, AG4_FIELD_COMMENT, value.c_str(), nullptr) == AG4_OK);   // never makes a COMT, never refused
            int target = r.first("COMT");   // the first comment of the COMT, whatever it reads
            if (target < 0)                 // else the first ANNO that does not read empty
                for (size_t i = 0; i < r.items.size(); ++i)
                    if (r.items[i].key == "ANNO" && !r.items[i].text.empty()) {
                        target = static_cast<int>(i);
                        break;
                    }
            std::vector<MItem> kept;
            for (size_t i = 0; i < r.items.size(); ++i) {
                const MItem& m = r.items[i];
                if (static_cast<int>(i) == target) {
                    MItem t = m;
                    t.text = value;
                    kept.push_back(t);
                } else if ((m.key == "ANNO" || m.key == "COMT") && !m.slot) {
                    if (m.id != 0) r.dropped.push_back(m.id);
                } else {
                    kept.push_back(m);   // NAME, AUTH, "(c) " and a COMT without a comment stay
                }
            }
            if (target < 0) kept.push_back(make_item("ANNO", value));   // else a new ANNO at the end of the run
            r.items = kept;
            break;
        }
        case 4:
            set_by_key("ANNO");
            break;
        case 5:
            set_by_key("COMT");
            break;
        case 6: {
            const char* keys[] = {"NAME", "AUTH", "(c) "};
            set_by_key(keys[pick(3)]);
            break;
        }
        case 7: {   // append: a comment behind the last comment of the COMT, an ANNO behind the last ANNO of the run
            std::vector<size_t> cands;
            for (const size_t i : known)
                if (r.items[i].key == "ANNO" || r.items[i].key == "COMT") cands.push_back(i);
            if (cands.empty()) break;
            const MItem m = r.items[cands[pick(static_cast<unsigned>(cands.size()))]];
            trace += " append " + m.key + " " + value + ";";
            REQUIRE(ag4_append_item_text(h.file, m.id, value.c_str(), nullptr) == AG4_OK);
            r.insert_after_last(make_item(m.key, value, 0, 0, m.key == "COMT"));
            break;
        }
        case 8: {
            if (known.empty()) break;
            MItem& m = r.items[known[pick(static_cast<unsigned>(known.size()))]];
            trace += " replace " + m.key + " " + value + ";";
            REQUIRE(ag4_replace_item_text(h.file, m.id, value.c_str(), nullptr) == AG4_OK);
            m.text = value;
            break;
        }
        case 9: {
            if (known.empty()) break;
            const size_t at = known[pick(static_cast<unsigned>(known.size()))];
            trace += " remove_item " + r.items[at].key + ";";
            REQUIRE(ag4_remove_item(h.file, r.items[at].id, nullptr) == AG4_OK);
            r.items.erase(r.items.begin() + static_cast<std::ptrdiff_t>(at));   // the last comment takes the COMT with it
            break;
        }
        case 10: {   // a field removal, where the run has something to remove
            const int name = r.first("NAME"), auth = r.first("AUTH"), copy = r.first("(c) ");
            const bool comment = r.first("ANNO") >= 0 || r.has_chunk("COMT");
            const unsigned what = pick(4);
            if (what == 0 && name >= 0) {
                trace += " remove_title;";
                REQUIRE(ag4_remove_tag_field(h.file, r.tag, AG4_FIELD_TITLE, nullptr) == AG4_OK);
                r.items.erase(r.items.begin() + name);
            } else if (what == 1 && auth >= 0) {
                trace += " remove_artist;";
                REQUIRE(ag4_remove_tag_field(h.file, r.tag, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
                r.items.erase(r.items.begin() + auth);
            } else if (what == 2 && copy >= 0) {
                trace += " remove_copyright;";
                REQUIRE(ag4_remove_tag_field(h.file, r.tag, AG4_FIELD_COPYRIGHT, nullptr) == AG4_OK);
                r.items.erase(r.items.begin() + copy);
            } else if (what == 3 && comment) {
                trace += " remove_comment;";
                REQUIRE(ag4_remove_tag_field(h.file, r.tag, AG4_FIELD_COMMENT, nullptr) == AG4_OK);
                r.drop_comments();
            }
            break;
        }
        case 11:
            if (pick(3) == 0) {
                trace += " remove_tag;";
                REQUIRE(ag4_remove_tag(h.file, r.tag, nullptr) == AG4_OK);
                r.removed = true;
                r.items.clear();
            }
            break;
        case 12:   // a value cannot be appended to NAME, AUTH and "(c) "
            for (const size_t i : known)
                if (r.items[i].key == "NAME" || r.items[i].key == "AUTH" || r.items[i].key == "(c) ") {
                    trace += " append_on_" + r.items[i].key + ";";
                    CHECK(ag4_append_item_text(h.file, r.items[i].id, "x", nullptr) == AG4_UNSUPPORTED);
                    break;
                }
            break;
        case 13:
            trace += " refused_key_and_value;";
            CHECK(ag4_set_item_text(h.file, r.tag, "ANNOX", "", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
            CHECK(ag4_set_item_text(h.file, r.tag, "ANNO", "", nullptr, "Caf\xC3\xA9", nullptr, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
            break;
        default:
            trace += " refused_album;";
            CHECK(ag4_set_tag_field(h.file, r.tag, AG4_FIELD_ALBUM, "x", nullptr) == AG4_UNSUPPORTED);
            break;
    }
}

}  // namespace

TEST_CASE("tag edit property: AIFF, every tag and chunk not named keeps its bytes, every run not named reads back, the audio keeps its bytes (500 runs, fixed seed)", "[tag-edit][property][aiff]") {
    constexpr unsigned kSeed = 20261113;
    std::mt19937 rng(kSeed);
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    int a_named = 0, b_named = 0, c_named = 0, id3_named = 0, refused_saves = 0, with_comments = 0, p4_refused = 0, q14_isolated = 0, further_stayed = 0;
    AiffCounts counts;
    // step 5: the pictures come from a stream of their own, so the files and calls of the fields are those of the runs before
    std::mt19937 prng(kSeed + 5);
    pictest::PicCounts pic_counts;
    int pic_serial = 0;
    for (int run = 0; run < 500; ++run) {
        // the file: runs A (once-per-form chunks, comments, ANNO), B (ANNO) and C (behind SSND, an odd last chunk without its pad byte or not), a further NAME
        // (directly behind A, directly behind B, directly in front of B, or between two APPL chunks), room behind a run, an ID3 chunk, the tags around the form
        const bool aifc = pick(3) == 0, has_b = pick(2) == 0, has_c = pick(3) == 0, has_further = pick(2) == 0, c_no_pad = has_c && pick(2) == 0;
        const unsigned further_place = pick(4);
        const bool further_before_b = has_further && has_b && (further_place == 0 || further_place == 2);
        const bool has_id3 = pick(2) == 0, id3_upper = pick(2) == 0, has_v2 = pick(2) == 0, has_v1 = pick(2) == 0;
        const int id3_version = pick(2) == 0 ? 3 : 4;
        // the pictures of the file: up to two APIC frames in the chunk's tag and in the ID3v2 tag in front of the form
        pictest::Built chunk_built, v2_built;
        const Bytes chunk_tag = pictest::with_random_apics(id3_tag_v(id3_version, 300 + pick(3) * 100), "Chunk title", "Chunk artist", prng, chunk_built);
        const Bytes v2 = pictest::with_random_apics(wc::id3v2_tag(300 + pick(3) * 200, "V2 title", "V2 artist", pick(2) == 0 ? 3 : 4), "V2 title", "V2 artist", prng, v2_built);
        const Bytes v1 = wc::id3v1_tag("V1 title", "V1 artist");

        MRun model[3];   // A, B, C
        {
            MRun& a = model[0];
            if (has_further || pick(4) != 0) a.items.push_back(make_item("NAME", "n0"));   // a further NAME needs a NAME in front of it
            if (pick(2) == 0) a.items.push_back(make_item("AUTH", "au"));
            if (pick(3) == 0) a.items.push_back(make_item("(c) ", "(c) 2026"));
            const unsigned comments = pick(3);
            for (unsigned i = 0; i < comments; ++i) a.items.push_back(make_item("COMT", "c" + std::string(1 + i, 'y'), 1000 + i, static_cast<uint16_t>(i + 1)));
            const bool slot = comments == 0 && pick(3) == 0;
            const bool slot_first = slot && pick(2) == 0;   // the empty COMT in front of the ANNO chunks or at the end of the run
            if (slot_first) a.items.push_back(empty_comt_slot());
            for (unsigned i = 0, n = pick(3); i < n; ++i) a.items.push_back(make_item("ANNO", pick(4) == 0 ? std::string() : "a" + std::string(1 + i, 'x')));
            if (slot && !slot_first) a.items.push_back(empty_comt_slot());
            if (a.items.empty()) a.items.push_back(make_item("NAME", "n0"));
            MRun& b = model[1];
            if (has_b)
                for (unsigned i = 0, n = 1 + pick(2); i < n; ++i) b.items.push_back(make_item("ANNO", "b" + std::string(1 + i, 'z')));
            MRun& c = model[2];
            if (has_c) {
                if (pick(2) == 0) c.items.push_back(make_item("ANNO", "cc"));
                c.items.push_back(make_item("ANNO", "ccc"));
            }
        }
        std::vector<rb::Chunk> cs;
        if (aifc) {
            cs.push_back(rb::fver());
            cs.push_back(rb::comm_c(2, 100, 16, 44100, "sowt", ""));
        } else {
            cs.push_back(rb::comm(2, 100, 16, 44100));
        }
        const auto room = [&]() {
            const unsigned r = pick(3);
            const size_t size = 20 + pick(4) * 30;
            if (r == 1) cs.push_back(a_junk(size));
            else if (r == 2) cs.push_back(rb::Chunk{"    ", Bytes(size), {}});
        };
        const auto add = [&](const std::vector<rb::Chunk>& more) { cs.insert(cs.end(), more.begin(), more.end()); };
        const auto further = [&] { cs.push_back(rb::text("NAME", "further")); };
        std::vector<size_t> owners = {0};   // the units of text chunks in file order: A, B, the further NAME (3), C
        add(aiff_run_chunks(model[0]));
        if (has_further && further_place == 0) {   // directly behind A: it ends the run
            owners.push_back(3);
            further();
        }
        room();
        cs.push_back(a_appl());
        if (has_further && further_place == 2) {   // directly in front of B (without B: in front of the ID3 chunk or SSND)
            owners.push_back(3);
            further();
        }
        if (has_b) {
            owners.push_back(1);
            add(aiff_run_chunks(model[1]));
        }
        if (has_further && further_place == 1) {   // directly behind B (without B: behind the APPL)
            owners.push_back(3);
            further();
        }
        if (has_b) {
            room();
            cs.push_back(a_appl());
        }
        if (has_further && further_place == 3) {   // between two APPL chunks, as the file had it before Q14 was built
            owners.push_back(3);
            further();
            cs.push_back(a_appl());
        }
        if (has_id3) {
            cs.push_back(rb::id3(chunk_tag, id3_upper));
            room();
        }
        cs.push_back(rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)));
        if (has_c) {
            owners.push_back(2);
            add(aiff_run_chunks(model[2]));
        }
        Bytes form = rb::file(aifc ? rb::Form::Aifc : rb::Form::Aiff, cs);
        if (c_no_pad) {   // D1: the odd last chunk without its pad byte, the form size one shorter
            form.pop_back();
            const uint32_t size = static_cast<uint32_t>(form.size() - 8);
            for (size_t i = 0; i < 4; ++i) form[4 + i] = static_cast<std::byte>((size >> (24 - 8 * i)) & 0xFF);
        }
        const Bytes file = wc::mb::cat({has_v2 ? v2 : Bytes{}, form, has_v1 ? v1 : Bytes{}});
        const std::vector<AiffGroup> units_before = aiff_text_units(file);
        REQUIRE(units_before.size() == owners.size());

        enum Target { TextA, TextB, TextC, Id3, V2, V1 };
        std::vector<Target> available = {TextA, Id3};
        if (has_b) available.push_back(TextB);
        if (has_c) available.push_back(TextC);
        if (has_v2) available.push_back(V2);
        if (has_v1) available.push_back(V1);
        const Target first = available[pick(static_cast<unsigned>(available.size()))];
        std::map<Target, bool> named = {{TextA, false}, {TextB, false}, {TextC, false}, {Id3, false}, {V2, false}, {V1, false}};
        for (const Target t : available) named[t] = t == first || pick(3) == 0;
        const bool run_named[3] = {named[TextA], named[TextB], named[TextC]};

        Disk d(file, "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        std::ostringstream log;
        log << "seed " << kSeed << " run " << run << (aifc ? " AIFC" : " AIFF") << " b/c/further(place)/id3/v2/v1/nopad " << has_b << has_c << has_further << "("
            << further_place << ")" << has_id3 << has_v2 << has_v1 << c_no_pad << " named A/B/C/id3/v2/v1 " << named[TextA] << named[TextB] << named[TextC] << named[Id3]
            << named[V2] << named[V1] << ":";
        INFO(log.str());
        const Bytes audio_before = audio_bytes(h, file);

        // the runs of the file as the reader finds them, with the IDs of their items
        const std::vector<int64_t> text_tags = aiff_runs(h);
        std::vector<size_t> present;   // the model runs that exist at the start
        for (size_t i = 0; i < 3; ++i)
            if (model[i].exists()) present.push_back(i);
        REQUIRE(text_tags.size() == present.size());
        for (size_t k = 0; k < present.size(); ++k) {
            MRun& r = model[present[k]];
            r.tag = text_tags[k];
            std::map<std::string, size_t> seen;
            for (MItem& m : r.items)
                if (!m.slot) m.id = items_named(h, r.tag, m.key).at(seen[m.key]++);
            REQUIRE(run_items(h, r.tag) == r.listed());
        }
        const std::vector<MRun> initial(model, model + 3);

        int64_t id3_tag = has_id3 ? tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER) : 0;
        const int64_t v2_tag = has_v2 ? tag_of_kind(h, AG4_TAG_ID3V2_3) : 0;
        const int64_t v1_tag = has_v1 ? tag_of_type(h, AG4_TAG_ID3V1) : 0;
        std::string id3_title = "Chunk title", id3_artist = "Chunk artist", v2_title = "V2 title", v1_title = "V1 title";
        bool id3_artist_removed = false, id3_removed = false, v2_removed = false, v1_removed = false;
        std::string trace;
        // the pictures of the chunk and of the front tag as they must read back
        pictest::TagPictures id3_pics, v2_pics;
        id3_pics.kind = v2_pics.kind = pictest::Kind::Id3v2;
        if (has_id3) id3_pics = pictest::wants_of(h.file, id3_tag, pictest::Kind::Id3v2, chunk_built, id3_version);
        if (has_v2) v2_pics = pictest::wants_of(h.file, v2_tag, pictest::Kind::Id3v2, v2_built);
        std::string pic_trace;

        if (named[Id3] && !has_id3) {
            REQUIRE(ag4_add_tag(h.file, id3_version == 3 ? AG4_TAG_ID3V2_3 : AG4_TAG_ID3V2_4, &id3_tag, nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(h.file, id3_tag, AG4_FIELD_TITLE, "New chunk title", nullptr) == AG4_OK);
            id3_title = "New chunk title";
            id3_artist_removed = true;
            trace += " add_tag id3;";
        }
        std::vector<Target> names;
        for (const Target t : available)
            if (named[t]) names.push_back(t);
        if (has_further && named[TextA] && pick(2) == 0) {   // the first NAME goes first: the further NAME is then the first NAME unless a run takes one
            trace += " remove_item NAME;";
            const int at = model[0].first("NAME");
            REQUIRE(ag4_remove_item(h.file, model[0].items[static_cast<size_t>(at)].id, nullptr) == AG4_OK);
            model[0].items.erase(model[0].items.begin() + at);
            // and sometimes a run behind the further NAME takes the Title: the save must refuse it (P4)
            std::vector<size_t> behind;
            if (named[TextC]) behind.push_back(2);
            if (named[TextB] && further_before_b) behind.push_back(1);
            if (!behind.empty() && pick(2) == 0) {
                MRun& r = model[behind[pick(static_cast<unsigned>(behind.size()))]];
                trace += " set_title behind;";
                REQUIRE(ag4_set_tag_field(h.file, r.tag, AG4_FIELD_TITLE, "behind", nullptr) == AG4_OK);
                r.items.push_back(make_item("NAME", "behind"));
            }
        }
        const unsigned ops = 2 + pick(8);
        for (unsigned i = 0; i < ops; ++i) {
            const Target t = names[pick(static_cast<unsigned>(names.size()))];
            const std::string value = "v" + std::to_string(pick(100000));
            const unsigned kind = pick(9);
            INFO(log.str() << trace);
            {   // a picture call beside the call of the fields: an add, a removal or a replace in the ID3 chunk; a removal in the front tag; an add refused (P5)
                INFO(pic_trace);
                const unsigned what = static_cast<unsigned>(prng() % 6);
                const int text_run = t == TextA ? 0 : t == TextB ? 1 : t == TextC ? 2 : -1;
                if (t == Id3 && !id3_removed && what < 3) pictest::picture_op(h.file, id3_tag, id3_pics, prng, pic_serial, pic_counts, pic_trace);
                else if (t == V2 && !v2_removed && (what < 2 || what == 5)) pictest::picture_op(h.file, v2_tag, v2_pics, prng, pic_serial, pic_counts, pic_trace);   // A3
                else if (what == 5 && text_run >= 0 && !model[text_run].removed && model[text_run].tag != 0) pictest::refused_add(h.file, model[text_run].tag, pic_counts, pic_trace);
                else if (what == 5 && t == V1 && !v1_removed) pictest::refused_add(h.file, v1_tag, pic_counts, pic_trace);
            }
            switch (t) {
                case TextA: aiff_text_op(h, rng, model, 0, trace, counts); break;
                case TextB: aiff_text_op(h, rng, model, 1, trace, counts); break;
                case TextC: aiff_text_op(h, rng, model, 2, trace, counts); break;
                case Id3:
                    if (id3_removed) break;
                    if (kind == 0 && has_id3) {
                        trace += " remove_tag id3;";
                        REQUIRE(ag4_remove_tag(h.file, id3_tag, nullptr) == AG4_OK);
                        id3_removed = true;
                    } else if (kind <= 3) {
                        trace += " id3 set_title " + value + ";";
                        REQUIRE(ag4_set_tag_field(h.file, id3_tag, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                        id3_title = value;
                    } else if (kind <= 5) {
                        trace += " id3 set_artist " + value + ";";
                        REQUIRE(ag4_set_tag_field(h.file, id3_tag, AG4_FIELD_ARTIST, value.c_str(), nullptr) == AG4_OK);
                        id3_artist = value;
                        id3_artist_removed = false;
                    } else if (kind == 6 && has_id3) {
                        trace += " id3 remove_artist;";
                        REQUIRE(ag4_remove_tag_field(h.file, id3_tag, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
                        id3_artist_removed = true;
                    }
                    break;
                case V2:
                    if (v2_removed) break;
                    if (kind <= 1) {
                        trace += " remove_tag v2;";
                        REQUIRE(ag4_remove_tag(h.file, v2_tag, nullptr) == AG4_OK);
                        v2_removed = true;
                    } else {
                        trace += " v2 set_title " + value + ";";
                        REQUIRE(ag4_set_tag_field(h.file, v2_tag, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                        v2_title = value;
                    }
                    break;
                case V1:
                    if (v1_removed) break;
                    if (kind <= 1) {
                        trace += " remove_tag v1;";
                        REQUIRE(ag4_remove_tag(h.file, v1_tag, nullptr) == AG4_OK);
                        v1_removed = true;
                    } else {
                        trace += " v1 set_title " + value + ";";
                        REQUIRE(ag4_set_tag_field(h.file, v1_tag, AG4_FIELD_TITLE, value.c_str(), nullptr) == AG4_OK);
                        v1_title = value;
                    }
                    break;
            }
        }
        INFO(log.str() << trace);
        if (named[TextA]) ++a_named;
        if (named[TextB]) ++b_named;
        if (named[TextC]) ++c_named;
        if (named[Id3]) ++id3_named;

        // a refused save leaves the file as it was: a replace of an item that a Comment field of the same set dropped (P3) is refused at the save
        if (pick(4) == 0) {
            const MRun* poisoned = nullptr;
            for (const MRun& r : model)
                if (!r.removed && !r.dropped.empty()) poisoned = &r;
            if (poisoned) {
                REQUIRE(ag4_replace_item_text(h.file, poisoned->dropped.front(), "z", nullptr) == AG4_OK);
                CHECK(save_quietly(h) == AG4_UNSUPPORTED);
                CHECK(d.contents() == file);
                ++refused_saves;
                continue;
            }
        }

        // the further NAME on the planned form (P4, Q14 as built): the run that holds a NAME after the changes (Q9 leaves at most one)
        int holder = -1;
        for (size_t i = 0; i < 3; ++i)
            if (!model[i].removed && model[i].first("NAME") >= 0) holder = static_cast<int>(i);
        const bool holder_behind_further = holder == 2 || (holder == 1 && further_before_b);
        if (has_further && holder_behind_further) {   // a written NAME behind the further NAME, which would be read first: refused, nothing written
            ag4_status st = AG4_OK;
            const std::string message = save_error(h, &st);
            CHECK(st == AG4_VALUE_NOT_REPRESENTABLE);
            CHECK(message.find("would be read first") != std::string::npos);
            CHECK(d.contents() == file);
            ++p4_refused;
            continue;
        }
        const bool isolated = has_further && holder < 0;   // the further NAME becomes the first NAME: a run of its own

        // the pictures after the changes (P15); a save whose options lower the limit below them is refused and writes nothing
        if (id3_removed) id3_pics.live.clear();
        if (v2_removed) v2_pics.live.clear();
        const size_t predicted = id3_pics.live.size() + v2_pics.live.size();
        if (predicted >= 2 && prng() % 4 == 0 && pictest::has_changes(h.file)) {
            INFO(pic_trace);
            CHECK(pictest::save_with_picture_limit(h.file, static_cast<int64_t>(predicted) - 1) == AG4_LIMIT_EXCEEDED);
            CHECK(d.contents() == file);
            ++pic_counts.refused_saves;
        }
        const uint64_t stamp_from = mac_seconds_now();
        REQUIRE(saved(save_quietly(h)));
        const uint64_t stamp_to = mac_seconds_now();
        const bool warned = messages_of(h).find("will be read as a run of its own") != std::string::npos;
        CHECK(warned == isolated);
        if (isolated) ++q14_isolated;
        else if (has_further) ++further_stayed;
        const Bytes after = d.contents();

        // the form: where it begins, its size by the independent definition, where it ends
        const size_t begin = form_begin(after);
        const aw::Form parsed = aw::parse_form(after, begin);
        const bool v1_after = has_v1 && !v1_removed;
        CHECK(begin + 8 + parsed.size == after.size() - (v1_after ? 128 : 0));
        CHECK(parsed.type == (aifc ? "AIFC" : "AIFF"));
        // the tags around the form that are not named
        if (!named[V2]) CHECK(part(after, 0, begin) == (has_v2 ? v2 : Bytes{}));
        if (!named[V1] && has_v1) CHECK(part(after, after.size() - 128, 128) == v1);
        // every chunk that is no text chunk, no room and not the ID3 chunk when it is named is as it was: COMM, FVER, SSND, APPL
        std::set<std::string> skip = {"NAME", "AUTH", "(c) ", "ANNO", "COMT", "JUNK", "    "};
        if (named[Id3]) {
            skip.insert("ID3 ");
            skip.insert("id3 ");
        }
        CHECK(a_kept(after, skip) == a_kept(file, skip));
        // every run that no call named, and the further NAME (a unit of its own whether it stays a further chunk or becomes a run), byte for byte
        const std::vector<AiffGroup> units_after = aiff_text_units(after);
        for (size_t g = 0; g < units_before.size(); ++g) {
            const bool is_named = owners[g] < 3 && run_named[owners[g]];
            if (!is_named) CHECK(std::find(units_after.begin(), units_after.end(), units_before[g]) != units_after.end());
        }
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(audio_bytes(back, after) == audio_before);

        // the runs read back with the items of the model in its order, those not named with the items they had; the further NAME that became the first NAME
        // is a run of its own at its place
        std::vector<std::vector<std::string>> want_runs;
        const std::vector<std::string> further_run = {"NAME=further"};
        for (size_t o = 0; o < owners.size(); ++o) {
            if (owners[o] == 3) {
                if (isolated) want_runs.push_back(further_run);
            } else if (model[owners[o]].exists()) {
                want_runs.push_back(model[owners[o]].listed());
            }
        }
        const std::vector<int64_t> back_runs = aiff_runs(back);
        REQUIRE(back_runs.size() == want_runs.size());
        for (size_t i = 0; i < back_runs.size(); ++i) CHECK(run_items(back, back_runs[i]) == want_runs[i]);
        for (size_t i = 0; i < 3; ++i)
            if (!run_named[i]) CHECK(model[i].listed() == initial[i].listed());
        // the comments: text, and the stamp and marker of a comment that was there; the stamp of a new one lies between the clocks before and after the save
        {
            std::vector<MItem> want;
            for (const MRun& r : model)
                for (const MItem& m : r.items)
                    if (m.key == "COMT" && !m.slot) want.push_back(m);
            const std::vector<aw::ParsedComment> got = comments_in(after);
            REQUIRE(got.size() == want.size());
            if (!want.empty()) ++with_comments;
            for (size_t i = 0; i < got.size(); ++i) {
                CHECK(got[i].text == want[i].text);
                if (want[i].fresh) {
                    CHECK(got[i].time_stamp >= stamp_from);
                    CHECK(got[i].time_stamp <= stamp_to);
                    CHECK(got[i].marker == 0);
                } else {
                    CHECK(got[i].time_stamp == want[i].stamp);
                    CHECK(got[i].marker == want[i].marker);
                }
            }
        }
        // the ID3 chunk
        const int64_t b_id3 = tag_of_type(back, AG4_TAG_ID3V2_IN_CONTAINER);
        if (named[Id3] ? id3_removed : !has_id3) {
            CHECK(b_id3 == 0);
        } else {
            REQUIRE(b_id3 != 0);
            if (named[Id3]) {
                CHECK(tag_field(back, b_id3, AG4_FIELD_TITLE) == id3_title);
                CHECK(tag_field(back, b_id3, AG4_FIELD_ARTIST) == (id3_artist_removed ? "<NotFound>" : id3_artist));
            } else {
                CHECK(tag_field(back, b_id3, AG4_FIELD_TITLE) == "Chunk title");
            }
            const std::vector<std::string> ids = a_ids(after);
            const std::string spelled = (has_id3 && !id3_upper) ? "id3 " : "ID3 ";   // a chunk keeps its spelling, a new one is "ID3 " (A10)
            CHECK(std::count(ids.begin(), ids.end(), spelled) == 1);
        }
        const int64_t b_v2 = tag_of_kind(back, AG4_TAG_ID3V2_3);
        if (has_v2 && !v2_removed) {
            REQUIRE(b_v2 != 0);
            if (named[V2]) CHECK(tag_field(back, b_v2, AG4_FIELD_TITLE) == v2_title);
        } else {
            CHECK(b_v2 == 0);
        }
        const int64_t b_v1 = tag_of_type(back, AG4_TAG_ID3V1);
        if (v1_after) {
            REQUIRE(b_v1 != 0);
            if (named[V1]) CHECK(tag_field(back, b_v1, AG4_FIELD_TITLE) == v1_title);
        } else {
            CHECK(b_v1 == 0);
        }
        // the pictures: of the chunk and of the front tag as the calls made them or as they were, and their count as predicted
        {
            INFO(pic_trace);
            if (b_id3 != 0) pictest::check_tag_pictures(back.file, b_id3, id3_pics);
            else CHECK(id3_pics.live.empty());
            if (b_v2 != 0) pictest::check_tag_pictures(back.file, b_v2, v2_pics);
            else CHECK(v2_pics.live.empty());
            CHECK(pictest::read_pictures(back.file).size() == predicted);
        }
    }
    INFO("adds " << pic_counts.adds << " removals by picture " << pic_counts.removals_by_picture << " by item " << pic_counts.removals_by_item << " replaces "
                 << pic_counts.replaces << " duplicates refused " << pic_counts.duplicates_refused << " tags refused " << pic_counts.refused_tags << " saves refused "
                 << pic_counts.refused_saves);
    CHECK(pic_counts.adds > 100);
    CHECK(pic_counts.removals_by_picture > 20);
    CHECK(pic_counts.removals_by_item > 20);
    CHECK(pic_counts.replaces > 10);
    CHECK(pic_counts.duplicates_refused > 5);
    CHECK(pic_counts.refused_tags > 20);
    CHECK(pic_counts.refused_saves > 5);
    INFO("A " << a_named << " B " << b_named << " C " << c_named << " id3 " << id3_named << " P3 refused " << refused_saves << " comments " << with_comments << " Q9 refused "
              << counts.q9_refused << " P4 refused " << p4_refused << " Q14 isolated " << q14_isolated << " further stayed " << further_stayed << " empty values "
              << counts.empty_values);
    CHECK(a_named > 150);
    CHECK(b_named > 50);
    CHECK(c_named > 50);
    CHECK(id3_named > 100);
    CHECK(refused_saves > 5);
    CHECK(with_comments > 50);
    CHECK(counts.q9_refused > 50);
    CHECK(p4_refused > 5);
    CHECK(q14_isolated > 20);
    CHECK(further_stayed > 50);
    CHECK(counts.empty_values > 100);
}

TEST_CASE("tag edit: APE: empty values through the calls, in both versions, read back as one empty value (A8)", "[tag-edit][ape][empty]") {
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_APE1, AG4_TAG_APE2);
    const bool v2 = type == AG4_TAG_APE2;
    Disk d(wc::audio_10000());
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t tag = 0, mood = 0;
        REQUIRE(ag4_add_tag(h.file, type, &tag, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "", nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, "Mood", nullptr, nullptr, "calm", &mood, nullptr) == AG4_OK);
        REQUIRE(ag4_replace_item_text(h.file, mood, "", nullptr) == AG4_OK);
        ag4_error* e = nullptr;
        CHECK(ag4_append_item_text(h.file, mood, "", &e) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(message_of(e) == "an empty value cannot be appended: a zero byte at the end of an APE item ends no value");
        REQUIRE(ag4_append_item_text(h.file, mood, "x", nullptr) == AG4_OK);
        CHECK(ag4_set_item_bytes(h.file, tag, "Data", nullptr, nullptr, 0, nullptr, nullptr) == (v2 ? AG4_OK : AG4_UNSUPPORTED));
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    }
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, type);
    const auto info_of = [&](const char* key) {
        ag4_item_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_item_info(h.file, items_named(h, tag, key).at(0), &info, nullptr) == AG4_OK);
        return info;
    };
    CHECK(info_of("Title").text_count == 1);
    CHECK(item_text(h, items_named(h, tag, "Title").at(0), 0).empty());
    CHECK(info_of("Mood").text_count == 2);
    CHECK(item_text(h, items_named(h, tag, "Mood").at(0), 1) == "x");
    if (v2) CHECK(info_of("Data").kind == AG4_ITEM_BINARY);
    char buf[8];
    int32_t needed = 0;
    CHECK(ag4_get_field(h.file, AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) == AG4_NOT_FOUND);   // an empty value is no value of a general field, as before
}

// ---- the caller decides, A2 (plan 2026-12-24-caller-decides-a2.md)

namespace {

// A WAV or an AIFF form that holds the title "In the form", with `behind` behind it.
Bytes form_with_title(bool aiff) { return aiff ? aiff_of({rb::text("NAME", "In the form"), a_junk(40)}) : wav_form(rb::Form::Riff, {info_list({{"INAM", "In the form"}}), junk_chunk(40)}); }

size_t count_of(const std::string& all, const std::string& part) {
    size_t n = 0;
    for (size_t at = all.find(part); at != std::string::npos; at = all.find(part, at + 1)) ++n;
    return n;
}

}  // namespace

TEST_CASE("tag edit wav, aiff: a removed field the APE tag behind the form holds: the warning goes by the file the set writes (R8)", "[tag-edit][wav][aiff][a2]") {
    const bool aiff = GENERATE(false, true);
    CAPTURE(aiff);
    const Bytes items = wc::mb::cat({ape_item("Title", "Ape title"), ape_item("Artist", "Ape artist")});
    const Bytes ape = wc::mb::cat({items, ape_block(2000, static_cast<uint32_t>(items.size() + 32), 2, 0)});
    Disk d(wc::mb::cat({form_with_title(aiff), ape}), aiff ? "song.aiff" : "song.wav");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_APE2);
    REQUIRE(tag != 0);
    SECTION("the set removes the item too") {
        REQUIRE(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        CHECK(messages_of(h).find("still holds") == std::string::npos);
        int32_t n = -1;
        REQUIRE(ag4_get_field_count(h.file, AG4_FIELD_TITLE, &n, nullptr) == AG4_OK);
        CHECK(n == 0);
    }
    SECTION("the set changes another item") {
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_ARTIST, "New artist", nullptr) == AG4_OK);
        REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        const std::string all = messages_of(h);
        CAPTURE(all);
        CHECK(count_of(all, "still holds") == 1);
        CHECK(count_of(all, "the APE tag still holds Title, so the field still reads its value") == 1);
    }
    SECTION("general fields alone: as before") {
        REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
        const std::string all = messages_of(h);
        CAPTURE(all);
        CHECK(count_of(all, "still holds") == 1);
        CHECK(count_of(all, "the APE tag still holds Title: it is not changed, so the field still reads its value") == 1);
    }
}
