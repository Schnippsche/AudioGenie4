// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 6 (plan 2026-11-14-set-field-as-client.md, "Mixing: the semantics"): ag4_set_field and ag4_remove_field as clients of the base.  General fields and
// changes per tag go into one set, in call order, and the later call wins between them; between two field calls the field path's rules hold.  Every result
// is read back through a second ag4_open.  FLAC (6a), MPEG audio (6b) and WAV files (6c) so far.
#include "catch2/catch_amalgamated.hpp"

#include "support/flac_builder.hpp"
#include "support/flac_write_checks.hpp"
#include "support/picture_checks.hpp"
#include "support/tempdir.hpp"
#include "support/write_checks.hpp"
#include "support/aiff_write_checks.hpp"
#include "write/aiff_plan.hpp"
#include "write/flac_plan.hpp"
#include "write/mpeg_plan.hpp"
#include "write/wav_plan.hpp"
#include "support/riff_builder.hpp"
#include "support/wav_write_checks.hpp"
#include "config/values.hpp"
#include "session/edit_set.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;
using Items = std::vector<std::string>;
namespace fbl = testsupport::flacb;
namespace wc = writecheck;

struct Handle {
    ag4_file* file = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { ag4_close(file); }
};

struct Disk {
    testsupport::TempDir dir;
    std::filesystem::path local;
    std::string path;
    explicit Disk(const Bytes& bytes, const char* name = "song.flac") : local(dir.path() / name), path(testsupport::utf8(local)) { testsupport::write_file(local, bytes); }
    Bytes contents() const { return testsupport::read_file(local); }
};

void open(Handle& h, const Disk& d) { REQUIRE(ag4_open(d.path.c_str(), nullptr, &h.file, nullptr) == AG4_OK); }

bool saved(ag4_status st) { return st == AG4_OK || st == AG4_OK_WITH_WARNINGS; }

ag4_status save_quietly(Handle& h, std::string* messages = nullptr) {
    ag4_error* e = nullptr;
    const ag4_status st = ag4_save_changes(h.file, nullptr, nullptr, &e);
    ag4_error_free(e);
    if (messages) {
        int32_t needed = 0;
        ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr);
        std::string out(static_cast<size_t>(needed), '\0');
        if (needed > 0) REQUIRE(ag4_get_save_messages(h.file, out.data(), needed, &needed, nullptr) == AG4_OK);
        while (!out.empty() && out.back() == '\0') out.pop_back();
        *messages = out;
    }
    return st;
}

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

std::string item_text(const Handle& h, int64_t item) {
    int32_t needed = 0;
    ag4_get_item_text(h.file, item, 0, nullptr, 0, &needed, nullptr);
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_item_text(h.file, item, 0, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

std::string tag_field(const Handle& h, int64_t tag, int32_t f) {
    int32_t needed = 0;
    if (ag4_get_tag_field(h.file, tag, f, nullptr, 0, &needed, nullptr) == AG4_NOT_FOUND) return "<NotFound>";
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_tag_field(h.file, tag, f, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

// The items of the Vorbis comment: "KEY=value", the vendor as "|vendor" (an AudioGenie4 vendor as "|AG4").
Items comment_items(const Handle& h) {
    Items out;
    const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
    REQUIRE(tag != 0);
    for (const int64_t id : item_ids(h, tag)) {
        const std::string key = item_string(h, id, AG4_ITEM_KEY);
        const std::string text = item_text(h, id);
        if (!key.empty()) out.push_back(key + "=" + text);
        else out.push_back(text.rfind("AudioGenie4 ", 0) == 0 ? "|AG4" : "|" + text);
    }
    return out;
}

Items comment_after(const Bytes& original, const std::function<void(Handle&)>& calls) {
    Disk d(original);
    {
        Handle h;
        open(h, d);
        calls(h);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    open(back, d);
    return comment_items(back);
}

Bytes flac_with(const std::vector<fbl::Block>& blocks) { return flacwrite::flac_stream(blocks); }

int64_t comment_of(const Handle& h) { return tag_of_type(h, AG4_TAG_VORBIS_COMMENT); }

int64_t first_item(const Handle& h, const std::string& key) {
    for (const int64_t id : item_ids(h, comment_of(h)))
        if (item_string(h, id, AG4_ITEM_KEY) == key) return id;
    return 0;
}

}  // namespace

TEST_CASE("set field: FLAC: a field and an item of the same key, in both orders: the later call wins, and the item is changed, not duplicated", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    CHECK(comment_after(original, [](Handle& h) {
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
              REQUIRE(ag4_set_item_text(h.file, comment_of(h), "TITLE", nullptr, nullptr, "b", nullptr, nullptr) == AG4_OK);
          }) == Items{"|ref", "TITLE=b", "ALBUM=Keep"});
    CHECK(comment_after(original, [](Handle& h) {
              REQUIRE(ag4_set_item_text(h.file, comment_of(h), "TITLE", nullptr, nullptr, "b", nullptr, nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
          }) == Items{"|ref", "TITLE=a", "ALBUM=Keep"});
    // an item the set makes is the item a later field call names (concept 9): one field, not two
    const Bytes bare = flac_with({fbl::vorbis_comment("ref", {"ALBUM=Keep"}), fbl::padding(300)});
    CHECK(comment_after(bare, [](Handle& h) {
              REQUIRE(ag4_set_item_text(h.file, comment_of(h), "title", nullptr, nullptr, "b", nullptr, nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
          }) == Items{"|ref", "ALBUM=Keep", "TITLE=a"});
    CHECK(comment_after(bare, [](Handle& h) {
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
              REQUIRE(ag4_set_item_text(h.file, comment_of(h), "TITLE", nullptr, nullptr, "b", nullptr, nullptr) == AG4_OK);
          }) == Items{"|ref", "ALBUM=Keep", "TITLE=b"});
}

TEST_CASE("set field: FLAC: Year and Date across the two kinds of call; Year and Date of field calls are one unit at the later call (Date wins)", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"DATE=2000", "ALBUM=Keep"}), fbl::padding(300)});
    CHECK(comment_after(original, [](Handle& h) {   // the per-tag call is later: it writes Date
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
              REQUIRE(ag4_set_tag_field(h.file, comment_of(h), AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
          }) == Items{"|ref", "DATE=2001-02-03", "ALBUM=Keep"});
    CHECK(comment_after(original, [](Handle& h) {   // the field call is later: its Year is the DATE field (the field path)
              REQUIRE(ag4_set_tag_field(h.file, comment_of(h), AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
          }) == Items{"|ref", "DATE=1999", "ALBUM=Keep"});
    CHECK(comment_after(original, [](Handle& h) {   // Date, an item, Year: one unit at the later call, and Date wins as without the item
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
              REQUIRE(ag4_set_item_text(h.file, comment_of(h), "X", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
          }) == Items{"|ref", "DATE=2001-02-03", "ALBUM=Keep", "X=x"});
}

TEST_CASE("set field: FLAC: Track and TrackTotal across the two kinds of call, and a unit of field calls split by a per-tag call", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TRACKNUMBER=3", "ALBUM=Keep"}), fbl::padding(300)});
    CHECK(comment_after(original, [](Handle& h) {   // the per-tag TrackTotal reads the TRACKNUMBER the field batch left
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TRACK, "5", nullptr) == AG4_OK);
              REQUIRE(ag4_set_tag_field(h.file, comment_of(h), AG4_FIELD_TRACK_TOTAL, "12", nullptr) == AG4_OK);
          }) == Items{"|ref", "TRACKNUMBER=5", "ALBUM=Keep", "TRACKTOTAL=12"});
    CHECK(comment_after(original, [](Handle& h) {   // Track and TrackTotal of field calls: one unit, behind the item
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TRACK, "5/9", nullptr) == AG4_OK);
              REQUIRE(ag4_set_item_text(h.file, comment_of(h), "X", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TRACK_TOTAL, "12", nullptr) == AG4_OK);
          }) == Items{"|ref", "TRACKNUMBER=5", "ALBUM=Keep", "X=x", "TRACKTOTAL=12"});
}

TEST_CASE("set field: FLAC: ag4_add_tag of a comment and field calls: the new comment takes them, in both orders (P5)", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::application("abcd", Bytes{std::byte{1}}), fbl::padding(300)});
    for (const bool field_first : {true, false}) {
        INFO(field_first);
        Disk d(original);
        {
            Handle h;
            open(h, d);
            int64_t fresh = 0;
            if (field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
            REQUIRE(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &fresh, nullptr) == AG4_OK);
            REQUIRE(ag4_set_tag_field(h.file, fresh, AG4_FIELD_ARTIST, "a", nullptr) == AG4_OK);
            if (!field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
            REQUIRE(saved(save_quietly(h)));
        }
        Handle back;
        open(back, d);
        CHECK(count_of_type(back, AG4_TAG_VORBIS_COMMENT) == 1);
        CHECK(comment_items(back) == (field_first ? Items{"|AG4", "TITLE=t", "ARTIST=a"} : Items{"|AG4", "ARTIST=a", "TITLE=t"}));
    }
}

TEST_CASE("set field: FLAC: ag4_remove_tag of the comment and field calls: a new comment holds the fields, in either order (P5)", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=Old", "ARTIST=Gone"}), fbl::padding(300)});
    for (const bool field_first : {true, false}) {
        INFO(field_first);
        CHECK(comment_after(original, [&](Handle& h) {
                  if (field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
                  REQUIRE(ag4_remove_tag(h.file, comment_of(h), nullptr) == AG4_OK);
                  if (!field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
              }) == Items{"|AG4", "TITLE=t"});
    }
    // removed, then a new comment of the caller: that one is the primary, and no second comment is made (P5 on the planned file)
    CHECK(comment_after(original, [](Handle& h) {
              REQUIRE(ag4_remove_tag(h.file, comment_of(h), nullptr) == AG4_OK);
              int64_t fresh = 0;
              REQUIRE(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &fresh, nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
              REQUIRE(ag4_set_tag_field(h.file, fresh, AG4_FIELD_ALBUM, "b", nullptr) == AG4_OK);
          }) == Items{"|AG4", "TITLE=t", "ALBUM=b"});
    // removals alone on a removed comment: nothing is written into the file but the removal
    Disk d(original);
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_remove_tag(h.file, comment_of(h), nullptr) == AG4_OK);
        REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        std::string messages;
        REQUIRE(saved(save_quietly(h, &messages)));
        CHECK(messages.find("there is nothing to remove") != std::string::npos);
    }
    Handle back;
    open(back, d);
    CHECK(count_of_type(back, AG4_TAG_VORBIS_COMMENT) == 0);
}

TEST_CASE("set field: FLAC: a picture and field calls in one set: both are written, the picture run is as the calls made it", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=Old"}), pictest::flac_picture_block(3, "front", "rgb.png"), fbl::padding(300)});
    const Bytes png = pictest::image("rgb.png");
    Disk d(original);
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
        REQUIRE(ag4_add_picture(h.file, tag_of_type(h, AG4_TAG_FLAC_PICTURES), 4, "back", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), nullptr,
                                nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "a", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    open(back, d);
    CHECK(comment_items(back) == Items{"|ref", "TITLE=t", "ARTIST=a"});
    CHECK(pictest::read_pictures(back.file).size() == 2);
    CHECK(count_of_type(back, AG4_TAG_FLAC_PICTURES) == 1);
}

TEST_CASE("set field: FLAC: a refusal caused by a field call comes at the save (C1); nothing is written, the changes stay, the next save refuses alike", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=Old"}), fbl::padding(300)});
    struct Case {
        int32_t field;
        const char* value;
        ag4_status status;
    };
    for (const Case& c : {Case{AG4_FIELD_TRACK, "1/2/3", AG4_INVALID_ARGUMENT}, Case{AG4_FIELD_TRACK_TOTAL, "1/2", AG4_INVALID_ARGUMENT}}) {
        INFO(c.field);
        Disk d(original);
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_tag_field(h.file, comment_of(h), AG4_FIELD_ARTIST, "a", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, c.field, c.value, nullptr) == AG4_OK);
        CHECK(save_quietly(h) == c.status);
        CHECK(d.contents() == original);
        int32_t changed = 0;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 1);
        CHECK(save_quietly(h) == c.status);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        CHECK(saved(save_quietly(h)));
        CHECK(d.contents() == original);
    }
    // a damaged comment: the field call is refused at the save, also beside a change of another tag
    const Bytes damaged = wc::mb::cat({flac_with({fbl::vorbis_comment("ref", {"TITLE=t"}, 5), fbl::padding(300)}), wc::id3v1_tag("V1 title", "V1 artist")});
    Disk d(damaged);
    Handle h;
    open(h, d);
    REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_ALBUM, "b", nullptr) == AG4_OK);
    CHECK(save_quietly(h) == AG4_UNSUPPORTED);
    CHECK(d.contents() == damaged);
}

TEST_CASE("set field: FLAC: ag4_remove_item after a field call that changed the item removes it; a field call after the removal writes the field anew", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
    CHECK(comment_after(original, [](Handle& h) {
              const int64_t title = first_item(h, "TITLE");
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
              REQUIRE(ag4_remove_item(h.file, title, nullptr) == AG4_OK);
          }) == Items{"|ref", "ALBUM=Keep"});
    CHECK(comment_after(original, [](Handle& h) {
              REQUIRE(ag4_remove_item(h.file, first_item(h, "TITLE"), nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "b", nullptr) == AG4_OK);
          }) == Items{"|ref", "ALBUM=Keep", "TITLE=b"});
}

TEST_CASE("set field: FLAC: field calls beside a change of an ID3 tag around the stream: each tag as its calls say, and the comment as a field save writes it", "[set-field][flac]") {
    const Bytes stream = flac_with({fbl::vorbis_comment("ref", {"TITLE=Old"}), fbl::padding(300)});
    const Bytes original = wc::mb::cat({stream, wc::id3v1_tag("V1 title", "V1 artist")});
    Disk d(original);
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "v1", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    open(back, d);
    CHECK(comment_items(back) == Items{"|ref", "TITLE=t"});
    CHECK(tag_field(back, tag_of_type(back, AG4_TAG_ID3V1), AG4_FIELD_TITLE) == "v1");
    CHECK(tag_field(back, tag_of_type(back, AG4_TAG_ID3V1), AG4_FIELD_ARTIST) == "V1 artist");
}

TEST_CASE("set field: FLAC: a set of field calls alone is not limited by the per-tag limits, a mixed comment is (P8)", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=Old", "ALBUM=Keep", "ARTIST=a"}), fbl::padding(300)});
    const auto save_with_items = [](Handle& h, int64_t limit) {
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_ITEMS_PER_TAG, limit, nullptr) == AG4_OK);
        ag4_call_options options{};
        options.struct_size = sizeof options;
        options.config = config;
        ag4_error* e = nullptr;
        const ag4_status st = ag4_save_changes(h.file, &options, nullptr, &e);
        ag4_error_free(e);
        ag4_config_free(config);
        return st;
    };
    {   // field calls alone: the field path knows only the 24 bits of a block; the analysis of the written file under the save's limit refuses it
        Disk d(original);
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_GENRE, "g", nullptr) == AG4_OK);
        CHECK(save_with_items(h, 2) == AG4_VERIFICATION_FAILED);
        CHECK(d.contents() == original);
    }
    {   // a change per tag in the comment: its limit refuses the plan
        Disk d(original);
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_GENRE, "g", nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, comment_of(h), "X", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
        CHECK(save_with_items(h, 2) == AG4_LIMIT_EXCEEDED);
        CHECK(d.contents() == original);
    }
    // the owner, 2026-11-14 (after 6b): a comment the caller makes with ag4_add_tag follows the per-tag rules also when only field calls go into it, as in
    // MPEG audio (ResolvedEdits::seam); a new comment the resolver makes for field calls alone keeps the field path's
    const Bytes bare = flac_with({fbl::padding(300)});
    const auto three_fields = [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "a", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_GENRE, "g", nullptr) == AG4_OK);
    };
    {
        Disk d(bare);
        Handle h;
        open(h, d);
        three_fields(h);
        CHECK(save_with_items(h, 2) == AG4_VERIFICATION_FAILED);   // the field path's new comment: no per-tag limit in the plan
        CHECK(d.contents() == bare);
    }
    for (const bool add_first : {true, false}) {
        INFO("ag4_add_tag first " << add_first);
        Disk d(bare);
        Handle h;
        open(h, d);
        int64_t tag = 0;
        if (add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &tag, nullptr) == AG4_OK);
        three_fields(h);
        if (!add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_VORBIS_COMMENT, &tag, nullptr) == AG4_OK);
        CHECK(save_with_items(h, 2) == AG4_LIMIT_EXCEEDED);        // the caller's new comment: the per-tag limit refuses the plan
        CHECK(d.contents() == bare);
    }
}

// ---- MPEG audio (6b.3)

namespace {

namespace ib = id3v2_builder;

Bytes latin1_frame(const char* id, const std::string& text, int version) { return ib::frame(id, wc::mb::cat({ib::b({0}), wc::mb::text(text)}), 0, version); }

// ID3v2 (TIT2, TPE1, and the extra frames), the audio, then the tags behind it.
Bytes mp3_with(int version, const std::vector<Bytes>& extra, const std::vector<Bytes>& behind = {wc::id3v1_tag("V1 title", "V1 artist")}) {
    Bytes body = wc::mb::cat({latin1_frame("TIT2", "Old title", version), latin1_frame("TPE1", "Old artist", version)});
    for (const Bytes& f : extra) ib::put(body, f);
    Bytes all = wc::mb::cat({ib::tag_bytes(version, 0, body, 1024), wc::audio_10000()});
    for (const Bytes& b : behind) ib::put(all, b);
    return all;
}

Bytes mp3_without_id3v2(const std::vector<Bytes>& behind = {wc::id3v1_tag("V1 title", "V1 artist")}) {
    Bytes all = wc::audio_10000();
    for (const Bytes& b : behind) ib::put(all, b);
    return all;
}

int64_t id3v2_of(const Handle& h) {
    const int64_t v3 = tag_of_type(h, AG4_TAG_ID3V2_3);
    return v3 ? v3 : tag_of_type(h, AG4_TAG_ID3V2_4);
}

int64_t id3v1_of(const Handle& h) { return tag_of_type(h, AG4_TAG_ID3V1); }

// The frames of the ID3v2 tag as "KEY[:description]=text", in tag order; empty without a tag.
Items frames_of(const Handle& h) {
    Items out;
    const int64_t tag = id3v2_of(h);
    if (!tag) return out;
    for (const int64_t id : item_ids(h, tag)) {
        const std::string key = item_string(h, id, AG4_ITEM_KEY), description = item_string(h, id, AG4_ITEM_DESCRIPTION);
        int32_t needed = 0;
        const ag4_status st = ag4_get_item_text(h.file, id, 0, nullptr, 0, &needed, nullptr);
        const bool text = key != "APIC" && (st == AG4_OK || st == AG4_BUFFER_TOO_SMALL);
        out.push_back(key + (description.empty() ? "" : ":" + description) + "=" + (key == "APIC" ? std::string("<picture>") : text ? item_text(h, id) : std::string("<opaque>")));
    }
    return out;
}

ag4_status save_with(Handle& h, int32_t option, int64_t value, std::string* messages = nullptr) {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, option, value, nullptr) == AG4_OK);
    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.config = config;
    ag4_error* e = nullptr;
    const ag4_status st = ag4_save_changes(h.file, &options, nullptr, &e);
    ag4_error_free(e);
    ag4_config_free(config);
    if (messages) {
        int32_t needed = 0;
        ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr);
        std::string out(static_cast<size_t>(needed), '\0');
        if (needed > 0) REQUIRE(ag4_get_save_messages(h.file, out.data(), needed, &needed, nullptr) == AG4_OK);
        while (!out.empty() && out.back() == '\0') out.pop_back();
        *messages = out;
    }
    return st;
}

// What a second ag4_open reads after the calls and a save (which must succeed): the ID3v2 frames and the ID3v1 Title.
struct Mp3After {
    Items frames;
    std::string v1_title;
    std::string messages;
    Bytes bytes;
};

Mp3After mp3_after(const Bytes& original, const std::function<void(Handle&)>& calls) {
    Disk d(original, "song.mp3");
    Mp3After out;
    {
        Handle h;
        open(h, d);
        calls(h);
        REQUIRE(saved(save_quietly(h, &out.messages)));
    }
    Handle back;
    open(back, d);
    out.frames = frames_of(back);
    out.v1_title = id3v1_of(back) ? tag_field(back, id3v1_of(back), AG4_FIELD_TITLE) : "<no ID3v1>";
    out.bytes = d.contents();
    return out;
}

}  // namespace

TEST_CASE("set field: MPEG: a field and a TXXX in one set, in both orders; a field and its own frame per tag: the later call wins", "[set-field][mpeg]") {
    const Bytes original = mp3_with(3, {});
    for (const bool field_first : {true, false}) {
        INFO("field first " << field_first);
        const Mp3After a = mp3_after(original, [&](Handle& h) {
            if (field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, id3v2_of(h), "TXXX", "d", nullptr, "x", nullptr, nullptr) == AG4_OK);
            if (!field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
        });
        CHECK(a.frames == Items{"TIT2=f", "TPE1=Old artist", "TXXX:d=x"});
        CHECK(a.v1_title == "f");   // the sync of the field path (SecondaryTags SyncExisting)
    }
    CHECK(mp3_after(original, [](Handle& h) {
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
              REQUIRE(ag4_set_item_text(h.file, id3v2_of(h), "TIT2", nullptr, nullptr, "b", nullptr, nullptr) == AG4_OK);
          }).frames == Items{"TIT2=b", "TPE1=Old artist"});
    CHECK(mp3_after(original, [](Handle& h) {
              REQUIRE(ag4_set_item_text(h.file, id3v2_of(h), "TIT2", nullptr, nullptr, "b", nullptr, nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
          }).frames == Items{"TIT2=a", "TPE1=Old artist"});
    // a frame the set makes is the frame a later field call names (concept 9): one TIT2, not two
    const Bytes bare = mp3_without_id3v2();
    CHECK(mp3_after(bare, [](Handle& h) {
              int64_t tag = 0;
              REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &tag, nullptr) == AG4_OK);
              REQUIRE(ag4_set_item_text(h.file, tag, "TIT2", nullptr, nullptr, "b", nullptr, nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
          }).frames == Items{"TIT2=a"});
}

TEST_CASE("set field: MPEG: a field and the ID3v1 slot per tag, in both orders: the later call wins; the sync cuts, the call per tag refuses", "[set-field][mpeg]") {
    const Bytes original = mp3_with(3, {});
    CHECK(mp3_after(original, [](Handle& h) {
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "A", nullptr) == AG4_OK);
              REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "B", nullptr) == AG4_OK);
          }).v1_title == "B");
    CHECK(mp3_after(original, [](Handle& h) {
              REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "B", nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "A", nullptr) == AG4_OK);
          }).v1_title == "A");
    const std::string long_title(31, 'x');
    // the field path cuts what ID3v1 cannot hold, with a warning, also behind a change per tag of the slot
    const Mp3After cut = mp3_after(original, [&](Handle& h) {
        REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "B", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, long_title.c_str(), nullptr) == AG4_OK);
    });
    CHECK(cut.v1_title == std::string(30, 'x'));
    CHECK(cut.messages.find("ID3v1 Title: the value was cut to 30 bytes") != std::string::npos);
    CHECK(cut.frames.front() == "TIT2=" + long_title);
    // a call per tag refuses it, at the call (rule 2); and a later call per tag wins over the cut
    {
        Disk d(original, "song.mp3");
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, long_title.c_str(), nullptr) == AG4_OK);
        CHECK(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, long_title.c_str(), nullptr) == AG4_VALUE_TOO_LARGE);
    }
    const Mp3After later = mp3_after(original, [&](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, long_title.c_str(), nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "B", nullptr) == AG4_OK);
    });
    CHECK(later.v1_title == "B");
    CHECK(later.messages.find("cut") == std::string::npos);
}

TEST_CASE("set field: MPEG: the sync goes at the last field call (P6): Title a, ID3v1 Title b, Title c leave c in ID3v1", "[set-field][mpeg]") {
    const Bytes original = mp3_with(4, {});
    const Mp3After a = mp3_after(original, [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "b", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "c", nullptr) == AG4_OK);
    });
    CHECK(a.v1_title == "c");
    CHECK(a.frames.front() == "TIT2=c");
    // Year and Date of field calls are one unit at the later call: a change per tag of the ID3v1 year in between is overwritten
    Disk d(original, "song.mp3");
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_YEAR, "1977", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
        std::string messages;
        REQUIRE(saved(save_quietly(h, &messages)));
        CHECK(messages.find("Year and Date are both set to different values: Date is written") != std::string::npos);
    }
    Handle back;
    open(back, d);
    CHECK(tag_field(back, id3v2_of(back), AG4_FIELD_DATE) == "2001-02-03");
    CHECK(tag_field(back, id3v1_of(back), AG4_FIELD_YEAR) == "1999");   // ID3v1: of Year and Date the later edit of the union counts (build_id3v1)
}

TEST_CASE("set field: MPEG: Year and Date across the two kinds of call in a v2.4 tag with a TYER: each call by the rules of its origin", "[set-field][mpeg]") {
    const Bytes original = mp3_with(4, {latin1_frame("TYER", "1990", 4)}, {});
    // the call per tag is later: TDRC as given, TYER stays (strict), with the warning
    const Mp3After per_tag_later = mp3_after(original, [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id3v2_of(h), AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
    });
    CHECK(per_tag_later.frames == Items{"TIT2=Old title", "TPE1=Old artist", "TDRC=2001-02-03"});
    // the field call is later: its Year replaces the year part of TDRC, and TYER is dropped (the field path)
    const Mp3After field_later = mp3_after(original, [](Handle& h) {
        REQUIRE(ag4_set_tag_field(h.file, id3v2_of(h), AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
    });
    CHECK(field_later.frames == Items{"TIT2=Old title", "TPE1=Old artist", "TDRC=1999-02-03"});
    CHECK(field_later.messages.find("TYER was dropped") != std::string::npos);
}

TEST_CASE("set field: MPEG: a field and an APE tag per tag: the field path leaves the APE tag to the calls per tag", "[set-field][mpeg]") {
    const Bytes original = mp3_with(3, {}, {wc::ape_tag("Title", "Ape title"), wc::id3v1_tag("V1 title", "V1 artist")});
    Disk d(original, "song.mp3");
    std::string messages;
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, tag_of_type(h, AG4_TAG_APE2), AG4_FIELD_ARTIST, "ape artist", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h, &messages)));
    }
    CHECK(messages.find("the APE tag was not changed") == std::string::npos);   // it was, per tag
    Handle back;
    open(back, d);
    const int64_t ape = tag_of_type(back, AG4_TAG_APE2);
    CHECK(tag_field(back, ape, AG4_FIELD_TITLE) == "Ape title");   // no field call reaches it
    CHECK(tag_field(back, ape, AG4_FIELD_ARTIST) == "ape artist");
    CHECK(tag_field(back, id3v2_of(back), AG4_FIELD_TITLE) == "f");
    CHECK(tag_field(back, id3v1_of(back), AG4_FIELD_TITLE) == "f");
    // the field call alone: the APE tag is copied, and told
    const Mp3After alone = mp3_after(original, [](Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK); });
    CHECK(alone.messages.find("the APE tag was not changed") != std::string::npos);
}

TEST_CASE("set field: MPEG: ag4_add_tag of an ID3v2 tag and field calls on a file without one: the new tag takes them, in both orders (P5)", "[set-field][mpeg]") {
    const Bytes original = mp3_without_id3v2();
    for (const bool field_first : {true, false}) {
        INFO("field first " << field_first);
        Disk d(original, "song.mp3");
        {
            Handle h;
            open(h, d);
            if (field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
            int64_t tag = 0;
            REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_4, &tag, nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, tag, "TXXX", "d", nullptr, "x", nullptr, nullptr) == AG4_OK);
            if (!field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
            REQUIRE(saved(save_quietly(h)));
        }
        Handle back;
        open(back, d);
        CHECK(count_of_type(back, AG4_TAG_ID3V2_4) == 1);   // one tag: the caller's, not a second one of the resolver
        CHECK(count_of_type(back, AG4_TAG_ID3V2_3) == 0);
        CHECK(frames_of(back) == (field_first ? Items{"TIT2=f", "TXXX:d=x"} : Items{"TXXX:d=x", "TIT2=f"}));
        CHECK(tag_field(back, id3v1_of(back), AG4_FIELD_TITLE) == "f");
    }
    // the caller's new tag follows the rules per tag: one left without a frame is not written (N2) ...
    {
        Disk d(original, "song.mp3");
        Handle h;
        open(h, d);
        int64_t tag = 0;
        REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &tag, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_field(h.file, AG4_FIELD_COMPOSER, nullptr) == AG4_OK);
        std::string messages;
        REQUIRE(saved(save_quietly(h, &messages)));
        CHECK(messages.find("the new ID3v2 tag holds no frame: it was not written") != std::string::npos);
        CHECK(d.contents() == original);
    }
    // ... and so does the new tag of the resolver for a set of field calls alone (owner, after 6b: the field path wrote a tag of 4,096 bytes of padding
    // here, decision 3 of 2026-11-14; a listed difference in the vectors of tests/test_set_field_vectors.cpp)
    {
        Disk d(original, "song.mp3");
        Handle h;
        open(h, d);
        REQUIRE(ag4_remove_field(h.file, AG4_FIELD_COMPOSER, nullptr) == AG4_OK);
        std::string messages;
        REQUIRE(saved(save_quietly(h, &messages)));
        CHECK(messages.find("the new ID3v2 tag holds no frame: it was not written") != std::string::npos);
        CHECK(d.contents() == original);
    }
}

TEST_CASE("set field: MPEG: a new ID3v2 tag of the resolver that would hold no frame is not written (owner, after 6b)", "[set-field][mpeg]") {
    // field removals on a file without an ID3v2 tag: nothing is created, the ID3v1 tag takes the removal (SyncExisting), every other byte stays
    {
        const Bytes original = mp3_without_id3v2();
        const Mp3After a = mp3_after(original, [](Handle& h) { REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK); });
        CHECK(a.messages.find("the new ID3v2 tag holds no frame: it was not written") != std::string::npos);
        CHECK(a.frames.empty());
        CHECK(a.v1_title == "<NotFound>");
        REQUIRE(a.bytes.size() == original.size());
        CHECK(Bytes(a.bytes.begin(), a.bytes.end() - 128) == Bytes(original.begin(), original.end() - 128));
    }
    // ... also under InPlaceOnly, which the insertion of the field path's empty tag refused; the file is unchanged
    {
        const Bytes original = mp3_without_id3v2();
        Disk d(original, "song.mp3");
        std::string messages;
        {
            Handle h;
            open(h, d);
            REQUIRE(ag4_remove_field(h.file, AG4_FIELD_COMPOSER, nullptr) == AG4_OK);
            REQUIRE(saved(save_with(h, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY, &messages)));
        }
        CHECK(messages.find("the new ID3v2 tag holds no frame: it was not written") != std::string::npos);
        CHECK(d.contents() == original);
    }
    // ag4_remove_tag of the ID3v2 tag and field removals, in either order: the tag goes and no new one comes
    const Bytes original = mp3_with(3, {latin1_frame("TALB", "Old album", 3)});
    for (const bool field_first : {true, false}) {
        INFO("field first " << field_first);
        const Mp3After a = mp3_after(original, [&](Handle& h) {
            if (field_first) REQUIRE(ag4_remove_field(h.file, AG4_FIELD_COMPOSER, nullptr) == AG4_OK);
            REQUIRE(ag4_remove_tag(h.file, id3v2_of(h), nullptr) == AG4_OK);
            if (!field_first) REQUIRE(ag4_remove_field(h.file, AG4_FIELD_COMPOSER, nullptr) == AG4_OK);
        });
        CHECK(a.messages.find("the new ID3v2 tag holds no frame: it was not written") != std::string::npos);
        CHECK(a.frames.empty());
        CHECK(a.v1_title == "V1 title");
        CHECK(a.bytes == mp3_without_id3v2());
    }
    // an existing tag that the field calls empty stays a tag of padding (the field path's rule, kept: the decision is about a new tag only)
    {
        const Bytes with_title = wc::mb::cat({ib::tag_bytes(3, 0, latin1_frame("TIT2", "Old title", 3), 100), wc::audio_10000()});
        const Mp3After a = mp3_after(with_title, [](Handle& h) { REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK); });
        CHECK(a.messages.find("holds no frame") == std::string::npos);
        CHECK(a.bytes.size() == with_title.size());
        CHECK(a.bytes[0] == std::byte{'I'});
        CHECK(a.bytes[10] == std::byte{0});
    }
}

TEST_CASE("set field: MPEG: ag4_remove_tag of the ID3v2 tag and field calls: a new tag holds the fields alone, in either order (P5)", "[set-field][mpeg]") {
    const Bytes original = mp3_with(3, {latin1_frame("TALB", "Old album", 3)});
    for (const bool field_first : {true, false}) {
        INFO("field first " << field_first);
        const Mp3After a = mp3_after(original, [&](Handle& h) {
            if (field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
            REQUIRE(ag4_remove_tag(h.file, id3v2_of(h), nullptr) == AG4_OK);
            if (!field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
        });
        CHECK(a.frames == Items{"TIT2=f"});
        CHECK(a.v1_title == "f");
    }
}

TEST_CASE("set field: MPEG: a picture and field calls in one set, with SecondaryTags Remove: the ID3v2 tag holds both, the ID3v1 tag goes", "[set-field][mpeg]") {
    const Bytes original = mp3_with(3, {});
    Disk d(original, "song.mp3");
    std::string messages;
    {
        Handle h;
        open(h, d);
        const Bytes png = pictest::image("rgb.png");
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
        REQUIRE(ag4_add_picture(h.file, id3v2_of(h), 3, "front", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), nullptr, nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "g", nullptr) == AG4_OK);
        REQUIRE(saved(save_with(h, AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE, &messages)));
    }
    Handle back;
    open(back, d);
    CHECK(frames_of(back) == Items{"TIT2=f", "TPE1=g", "APIC:front=<picture>"});
    CHECK(id3v1_of(back) == 0);
}

TEST_CASE("set field: MPEG: SecondaryTags Remove never drops an ID3v1 tag the set changes per tag: it stays, with an info (P5)", "[set-field][mpeg]") {
    const Bytes original = mp3_with(3, {});
    Disk d(original, "song.mp3");
    std::string messages;
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_ARTIST, "per tag", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
        REQUIRE(saved(save_with(h, AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE, &messages)));
    }
    CHECK(messages.find("info\tthe ID3v1 tag was not removed: the set changes it per tag") != std::string::npos);
    Handle back;
    open(back, d);
    REQUIRE(id3v1_of(back) != 0);
    CHECK(tag_field(back, id3v1_of(back), AG4_FIELD_ARTIST) == "per tag");
    CHECK(tag_field(back, id3v1_of(back), AG4_FIELD_TITLE) == "V1 title");   // as under Leave: no sync
    CHECK(tag_field(back, id3v2_of(back), AG4_FIELD_TITLE) == "f");
}

TEST_CASE("set field: MPEG: a refusal caused by a field call comes at the save (C1); nothing is written, the changes stay, the next save refuses alike", "[set-field][mpeg]") {
    const Bytes original = mp3_with(3, {});
    Disk d(original, "song.mp3");
    Handle h;
    open(h, d);
    REQUIRE(ag4_set_item_text(h.file, id3v2_of(h), "TXXX", "d", nullptr, "x", nullptr, nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_RATING, "256", nullptr) == AG4_OK);
    CHECK(save_quietly(h) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(d.contents() == original);
    int32_t changed = 0;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 1);
    CHECK(save_quietly(h) == AG4_VALUE_NOT_REPRESENTABLE);
    REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    CHECK(d.contents() == original);
}

TEST_CASE("set field: MPEG: ag4_remove_item after a field call that changed the frame removes it; a field call after the removal writes it anew", "[set-field][mpeg]") {
    const Bytes original = mp3_with(3, {});
    const auto title_item = [](const Handle& h) {
        for (const int64_t id : item_ids(h, id3v2_of(h)))
            if (item_string(h, id, AG4_ITEM_KEY) == "TIT2") return id;
        return int64_t{0};
    };
    CHECK(mp3_after(original, [&](Handle& h) {
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
              REQUIRE(ag4_remove_item(h.file, title_item(h), nullptr) == AG4_OK);
          }).frames == Items{"TPE1=Old artist"});
    CHECK(mp3_after(original, [&](Handle& h) {
              REQUIRE(ag4_remove_item(h.file, title_item(h), nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
          }).frames == Items{"TPE1=Old artist", "TIT2=f"});
}

TEST_CASE("set field: MPEG: an undecodable COMM is taken by a field call and left by a call per tag, also in one mixed set (N6)", "[set-field][mpeg]") {
    const Bytes encrypted = ib::frame("COMM", wc::mb::cat({ib::b({0x2A}), wc::mb::text("secret")}), 0x0040, 3);
    const Bytes original = mp3_with(3, {encrypted});
    const Bytes secret = wc::mb::text("secret");
    const auto holds_secret = [&](const Bytes& b) { return std::search(b.begin(), b.end(), secret.begin(), secret.end()) != b.end(); };
    CHECK_FALSE(holds_secret(mp3_after(original, [](Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_COMMENT, "c", nullptr) == AG4_OK); }).bytes));
    CHECK(holds_secret(mp3_after(original, [](Handle& h) { REQUIRE(ag4_set_tag_field(h.file, id3v2_of(h), AG4_FIELD_COMMENT, "c", nullptr) == AG4_OK); }).bytes));
    // mixed: the field batch still takes it
    CHECK_FALSE(holds_secret(mp3_after(original, [](Handle& h) {
                                 REQUIRE(ag4_set_item_text(h.file, id3v2_of(h), "TXXX", "d", nullptr, "x", nullptr, nullptr) == AG4_OK);
                                 REQUIRE(ag4_set_field(h.file, AG4_FIELD_COMMENT, "c", nullptr) == AG4_OK);
                             }).bytes));
}

// ---- review I1: a picture added and removed again by its ID "simply does not happen" (ag4.h, ag4_remove_picture), also beside field calls

namespace {

// What a save of the calls on a copy of `original` gives: the status, the report, the messages and the bytes of the file.
struct SaveOutcome {
    ag4_status status = AG4_OK;
    int32_t strategy = -1, warnings = -1, infos = -1;
    std::string messages;
    Bytes bytes;
};

SaveOutcome save_outcome(const Bytes& original, const char* name, const std::function<void(Handle&)>& calls, int32_t option = 0, int64_t value = 0) {
    Disk d(original, name);
    SaveOutcome out;
    {
        Handle h;
        open(h, d);
        calls(h);
        ag4_config* config = nullptr;
        ag4_call_options options{};
        options.struct_size = sizeof options;
        if (option != 0) {
            REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
            REQUIRE(ag4_config_set_int(config, option, value, nullptr) == AG4_OK);
            options.config = config;
        }
        ag4_save_report report{};
        report.struct_size = sizeof report;
        ag4_error* e = nullptr;
        out.status = ag4_save_changes(h.file, option != 0 ? &options : nullptr, &report, &e);
        ag4_error_free(e);
        ag4_config_free(config);
        if (saved(out.status)) {
            out.strategy = report.strategy;
            out.warnings = report.warning_count;
            out.infos = report.info_count;
            int32_t needed = 0;
            ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr);
            out.messages.assign(static_cast<size_t>(needed), '\0');
            if (needed > 0) REQUIRE(ag4_get_save_messages(h.file, out.messages.data(), needed, &needed, nullptr) == AG4_OK);
            while (!out.messages.empty() && out.messages.back() == '\0') out.messages.pop_back();
        }
    }
    out.bytes = d.contents();
    return out;
}

void check_same(const SaveOutcome& with, const SaveOutcome& without) {
    CHECK(with.status == without.status);
    CHECK(with.strategy == without.strategy);
    CHECK(with.warnings == without.warnings);
    CHECK(with.infos == without.infos);
    CHECK(with.messages == without.messages);
    CHECK(with.bytes == without.bytes);
}

// ag4_add_picture into `tag`, then ag4_remove_picture of the ID it gave.
void add_and_withdraw(Handle& h, int64_t tag) {
    const Bytes png = pictest::image("rgb.png");
    int64_t id = 0;
    REQUIRE(ag4_add_picture(h.file, tag, 3, "front", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), &id, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_picture(h.file, id, nullptr) == AG4_OK);
}

void remove_eight_fields(Handle& h) {
    for (const int32_t f : {AG4_FIELD_TITLE, AG4_FIELD_ARTIST, AG4_FIELD_ALBUM, AG4_FIELD_YEAR, AG4_FIELD_DATE, AG4_FIELD_TRACK, AG4_FIELD_COMMENT, AG4_FIELD_GENRE})
        REQUIRE(ag4_remove_field(h.file, f, nullptr) == AG4_OK);
}

void set_title(Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK); }

}  // namespace

TEST_CASE("set field: MPEG: a picture added and removed again beside field calls changes nothing: the set is one of field calls alone (review I1)", "[set-field][mpeg]") {
    const Bytes v23 = mp3_with(3, {});
    const Bytes v23_picture = mp3_with(3, {pictest::apic_frame(3, "image/png", 3, "old", pictest::image("rgb.png"))});
    const Bytes v22 = wc::mb::cat({ib::tag_bytes(2, 0, ib::frame22("TT2", wc::mb::cat({ib::b({0}), wc::mb::text("Old title")})), 512), wc::audio_10000()});
    const Bytes ape = mp3_with(3, {}, {pictest::ape_tag_of({pictest::ape_item("Title", pictest::text_bytes("Ape title"))}), wc::id3v1_tag("V1 title", "V1 artist")});
    struct Case {
        const char* what;
        const Bytes* original;
        int32_t tag_type;
        void (*fields)(Handle&);
        int32_t option;
        int64_t value;
    };
    const std::vector<Case> cases = {
        // the field path keeps the emptied tag as padding and writes in place; the mixed set dropped it with a rebuild
        {"v2.3, eight removals", &v23, AG4_TAG_ID3V2_3, remove_eight_fields, 0, 0},
        {"v2.3, eight removals, InPlaceOnly", &v23, AG4_TAG_ID3V2_3, remove_eight_fields, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY},   // the mixed set: -109
        {"v2.3, eight removals, SecondaryTags Remove", &v23, AG4_TAG_ID3V2_3, remove_eight_fields, AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE},
        {"v2.3, a title", &v23, AG4_TAG_ID3V2_3, set_title, 0, 0},
        {"v2.2, a title", &v22, AG4_TAG_ID3V2_2, set_title, 0, 0},   // the mixed set warned of the conversion to ID3v2.3
        {"APE cover, a title", &ape, AG4_TAG_APE2, set_title, 0, 0},   // the mixed set lost "the APE tag was not changed" and told a copy
        // P15 counts a set per tag only: the mixed set was refused by the planner (AG4_LIMIT_EXCEEDED), the field set by the analysis of the written file
        {"v2.3 with a picture, picture limit 0, a title", &v23_picture, AG4_TAG_ID3V2_3, set_title, AG4_OPT_MAX_PICTURES_PER_FILE, 0},
    };
    for (const Case& c : cases) {
        INFO(c.what);
        const SaveOutcome without = save_outcome(*c.original, "song.mp3", c.fields, c.option, c.value);
        const SaveOutcome with = save_outcome(
            *c.original, "song.mp3",
            [&](Handle& h) {
                REQUIRE(tag_of_type(h, c.tag_type) != 0);
                add_and_withdraw(h, tag_of_type(h, c.tag_type));
                c.fields(h);
            },
            c.option, c.value);
        check_same(with, without);
    }
    // the picture calls behind the field calls, too
    const SaveOutcome without = save_outcome(v23, "song.mp3", remove_eight_fields);
    CHECK(without.strategy == AG4_SAVE_IN_PLACE);
    check_same(save_outcome(v23, "song.mp3",
                            [](Handle& h) {
                                remove_eight_fields(h);
                                add_and_withdraw(h, id3v2_of(h));
                            }),
               without);
    // calls per tag alone: as before (P20), the tag is copied with an info and nothing is written
    const SaveOutcome alone = save_outcome(v23, "song.mp3", [](Handle& h) { add_and_withdraw(h, id3v2_of(h)); });
    CHECK(alone.status == AG4_OK);
    CHECK(alone.strategy == AG4_SAVE_NONE);
    CHECK(alone.messages.find("the changes leave the frames of the ID3v2 tag as they are: the tag was copied") != std::string::npos);
    CHECK(alone.bytes == v23);
}

TEST_CASE("set field: FLAC: a picture added and removed again beside field calls changes nothing: the set is one of field calls alone (review I1)", "[set-field][flac]") {
    const Bytes original = flac_with({fbl::vorbis_comment("ref", {"TITLE=Old", "ALBUM=Keep"}), pictest::flac_picture_block(3, "a", "rgb.png"), fbl::padding(300)});
    const Bytes no_comment = flac_with({pictest::flac_picture_block(3, "a", "rgb.png"), fbl::padding(300)});
    struct Case {
        const char* what;
        const Bytes* original;
        void (*fields)(Handle&);
        int32_t option;
        int64_t value;
    };
    const std::vector<Case> cases = {
        {"a title", &original, set_title, 0, 0},
        {"eight removals", &original, remove_eight_fields, 0, 0},
        {"a title, InPlaceOnly", &original, set_title, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY},
        {"removals on a file without a comment", &no_comment, remove_eight_fields, 0, 0},
        // P15 counts a set per tag only: the mixed set was refused by the planner (AG4_LIMIT_EXCEEDED), the field set by the analysis of the written file
        {"a title, picture limit 0", &original, set_title, AG4_OPT_MAX_PICTURES_PER_FILE, 0},
    };
    for (const Case& c : cases) {
        INFO(c.what);
        const SaveOutcome without = save_outcome(*c.original, "song.flac", c.fields, c.option, c.value);
        const SaveOutcome with = save_outcome(
            *c.original, "song.flac",
            [&](Handle& h) {
                add_and_withdraw(h, tag_of_type(h, AG4_TAG_FLAC_PICTURES));
                c.fields(h);
            },
            c.option, c.value);
        check_same(with, without);
    }
    // calls per tag alone: as before (P20), nothing is written
    const SaveOutcome alone = save_outcome(original, "song.flac", [](Handle& h) { add_and_withdraw(h, tag_of_type(h, AG4_TAG_FLAC_PICTURES)); });
    CHECK(alone.status == AG4_OK);
    CHECK(alone.strategy == AG4_SAVE_NONE);
    CHECK(alone.bytes == original);
}

// ---- ag4_remove_tag of the last new tag beside field calls: the field calls are still changes (ag4_remove_tag goes back to Analyzed only when nothing is left)

TEST_CASE("set field: a field call, then ag4_add_tag and ag4_remove_tag of the new tag: the handle stays modified, and the save writes the field", "[set-field][mpeg][flac]") {
    struct Case {
        const char* name;
        Bytes original;
        int32_t tag_type;
    };
    const std::vector<Case> cases = {
        {"song.mp3", mp3_without_id3v2(), AG4_TAG_ID3V2_3},
        {"song.mp3", mp3_without_id3v2({}), AG4_TAG_APE2},
        {"song.flac", flac_with({fbl::application("abcd", Bytes{std::byte{1}}), fbl::padding(300)}), AG4_TAG_VORBIS_COMMENT},
        {"song.flac", flac_with({fbl::vorbis_comment("ref", {"TITLE=Old"}), fbl::padding(300)}), AG4_TAG_FLAC_PICTURES},
    };
    for (const Case& c : cases) {
        INFO(c.name << ", new tag of type " << c.tag_type);
        Disk d(c.original, c.name);
        {
            Handle h;
            open(h, d);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "Kept", nullptr) == AG4_OK);
            int64_t fresh = 0;
            REQUIRE(ag4_add_tag(h.file, c.tag_type, &fresh, nullptr) == AG4_OK);
            REQUIRE(ag4_remove_tag(h.file, fresh, nullptr) == AG4_OK);
            int32_t state = 0, changed = 0;
            REQUIRE(ag4_get_state(h.file, &state) == AG4_OK);
            CHECK(state == AG4_STATE_MODIFIED);
            REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
            CHECK(changed == 1);
            ag4_save_report report{};
            report.struct_size = sizeof report;
            REQUIRE(saved(ag4_save_changes(h.file, nullptr, &report, nullptr)));
            CHECK(report.strategy != AG4_SAVE_NONE);
        }
        Handle back;
        open(back, d);
        char buf[64] = {};
        int32_t needed = 0;
        REQUIRE(ag4_get_field(back.file, AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) == AG4_OK);
        CHECK(std::string(buf) == "Kept");
    }
}

// ---- WAV files (6c.3): RIFF, RIFX, RF64, BW64

namespace {

namespace rb = testsupport::riffb;
using WavItems = std::vector<std::pair<std::string, std::string>>;

rb::Chunk info_of(const WavItems& items) {
    std::vector<rb::Chunk> subs;
    for (const auto& [id, value] : items) subs.push_back(rb::zstr(id, value));
    return rb::list("INFO", subs, false);
}

rb::Chunk junk_of(size_t payload) { return rb::Chunk{"JUNK", Bytes(payload), {}}; }

// A RIFF form: fmt, `middle`, the wave data; then the bytes `behind` (an ID3v1 tag).
Bytes wav_with(const std::vector<rb::Chunk>& middle, const Bytes& front = {}, const Bytes& behind = {}) {
    std::vector<rb::Chunk> cs{rb::fmt_pcm(2, 44100, 16)};
    for (const rb::Chunk& c : middle) cs.push_back(c);
    cs.push_back(rb::data(rb::pcm_payload(100, 2, 16)));
    return wc::mb::cat({front, rb::file(rb::Form::Riff, cs), behind});
}

// The items of a tag as "KEY=text" (a picture as "APIC=<picture>"); empty for no tag.
Items items_of(const Handle& h, int64_t tag) {
    Items out;
    if (!tag) return out;
    for (const int64_t id : item_ids(h, tag)) {
        const std::string key = item_string(h, id, AG4_ITEM_KEY);
        out.push_back(key + "=" + (key == "APIC" ? std::string("<picture>") : item_text(h, id)));
    }
    return out;
}

int64_t info_tag(const Handle& h) { return tag_of_type(h, AG4_TAG_RIFF_INFO); }
int64_t chunk_tag(const Handle& h) { return tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER); }

// What a second ag4_open reads after the calls and a save (which must succeed): the INFO items, the frames of the id3 chunk, the ID3v1 Title.
struct WavAfter {
    Items info, chunk;
    std::string v1_title;
    std::string messages;
    Bytes bytes;
};

WavAfter wav_after(const Bytes& original, const std::function<void(Handle&)>& calls, int32_t option = 0, int64_t value = 0) {
    Disk d(original, "song.wav");
    WavAfter out;
    {
        Handle h;
        open(h, d);
        calls(h);
        if (option != 0) REQUIRE(saved(save_with(h, option, value, &out.messages)));
        else REQUIRE(saved(save_quietly(h, &out.messages)));
    }
    Handle back;
    open(back, d);
    out.info = items_of(back, info_tag(back));
    out.chunk = items_of(back, chunk_tag(back));
    out.v1_title = id3v1_of(back) ? tag_field(back, id3v1_of(back), AG4_FIELD_TITLE) : "<no ID3v1>";
    out.bytes = d.contents();
    return out;
}

const WavItems kWavInfo = {{"INAM", "Old title"}, {"IART", "Old artist"}, {"ICMT", "Keep"}};

bool has(const Items& items, const std::string& item) { return std::find(items.begin(), items.end(), item) != items.end(); }

}  // namespace

TEST_CASE("set field: WAV: an INFO field and an INFO item in one set, in both orders: the later call wins, and the subchunk is changed, not duplicated", "[set-field][wav]") {
    const Bytes original = wav_with({info_of(kWavInfo), junk_of(100)});
    for (const bool field_first : {true, false}) {
        INFO("field first " << field_first);
        const WavAfter after = wav_after(original, [&](Handle& h) {
            if (field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "By field", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, info_tag(h), "INAM", nullptr, nullptr, "By item", nullptr, nullptr) == AG4_OK);
            if (!field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "By field", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, info_tag(h), "IXYZ", nullptr, nullptr, "custom", nullptr, nullptr) == AG4_OK);
        });
        CHECK(after.info == Items{std::string("INAM=") + (field_first ? "By item" : "By field"), "IART=Old artist", "ICMT=Keep", "IXYZ=custom"});
        CHECK(after.chunk.empty());   // the INFO list can hold every value: no id3 chunk
    }
    // Year and Date of field calls are one unit at the later call (Date wins), across a call per tag
    const WavAfter date = wav_after(original, [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, info_tag(h), "IXYZ", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
    });
    CHECK(has(date.info, "ICRD=2001-02-03"));
}

TEST_CASE("set field: WAV: ag4_add_tag of an INFO list and field calls on a file without one: the new list takes them, in both orders (P5)", "[set-field][wav]") {
    const Bytes original = wav_with({});
    for (const bool add_first : {true, false}) {
        INFO("add first " << add_first);
        const WavAfter after = wav_after(original, [&](Handle& h) {
            int64_t made = 0;
            if (add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &made, nullptr) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "A", nullptr) == AG4_OK);
            if (!add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_RIFF_INFO, &made, nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, made, "IXYZ", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
        });
        CHECK(after.info == Items{"INAM=T", "IART=A", "IXYZ=x"});
        CHECK(after.chunk.empty());
    }
}

TEST_CASE("set field: WAV: ag4_add_tag of an id3 chunk and field calls: the new chunk is the primary and takes the INFO values (P5, P1)", "[set-field][wav]") {
    const Bytes original = wav_with({info_of(kWavInfo), junk_of(100)});
    for (const bool add_first : {true, false}) {
        for (const int32_t policy : {AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE}) {
            INFO("add first " << add_first << " policy " << policy);
            const WavAfter after = wav_after(
                original,
                [&](Handle& h) {
                    int64_t made = 0;
                    if (add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &made, nullptr) == AG4_OK);
                    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New title", nullptr) == AG4_OK);
                    if (!add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &made, nullptr) == AG4_OK);
                },
                AG4_OPT_SECONDARY_TAGS, policy);
            // the chunk: the field, and the INFO values no edit touches (P1 on the caller's new chunk)
            CHECK(has(after.chunk, "TIT2=New title"));
            CHECK(has(after.chunk, "TPE1=Old artist"));
            CHECK(has(after.chunk, "COMM=Keep"));
            // the INFO list: synced under SyncExisting, copied under Leave
            CHECK(has(after.info, policy == AG4_SECONDARY_SYNC_EXISTING ? "INAM=New title" : "INAM=Old title"));
        }
    }
}

TEST_CASE("set field: WAV: SecondaryTags Remove never drops an INFO list the set changes per tag: it stays, with an info (P5)", "[set-field][wav]") {
    const Bytes original = wav_with({info_of(kWavInfo), junk_of(40), rb::id3(wc::id3v2_tag(300, "Chunk title", "Chunk artist", 3))});
    // field calls alone: the INFO list goes (the field path), and its values move into the id3 chunk (E1)
    const WavAfter alone = wav_after(original, [](Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_GENRE, "Rock", nullptr) == AG4_OK); }, AG4_OPT_SECONDARY_TAGS,
                                     AG4_SECONDARY_REMOVE);
    CHECK(alone.info.empty());
    CHECK(has(alone.chunk, "TCON=Rock"));
    CHECK(has(alone.chunk, "COMM=Keep"));
    // with a change per tag of the INFO list: it stays, the change is written, the info tells it, and no value moves out of it
    const WavAfter mixed = wav_after(
        original,
        [](Handle& h) {
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_GENRE, "Rock", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, info_tag(h), "IXYZ", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
        },
        AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    CHECK(mixed.info == Items{"INAM=Old title", "IART=Old artist", "ICMT=Keep", "IXYZ=x"});
    CHECK(has(mixed.chunk, "TCON=Rock"));
    CHECK(!has(mixed.chunk, "COMM=Keep"));
    CHECK(mixed.messages.find("info\tthe INFO list was not removed: the set changes it per tag") != std::string::npos);
    // ag4_remove_tag of the INFO list beside field calls: the removal is written, the field goes into the id3 chunk
    const WavAfter removed = wav_after(original, [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, info_tag(h), nullptr) == AG4_OK);
    });
    CHECK(removed.info.empty());
    CHECK(has(removed.chunk, "TIT2=T"));
}

TEST_CASE("set field: WAV: ag4_remove_tag of the INFO list and field calls on a file without an id3 chunk: a new list holds the fields alone, in either order (P5)", "[set-field][wav]") {
    const Bytes original = wav_with({info_of(kWavInfo), junk_of(40)});
    for (const bool remove_first : {true, false}) {
        INFO("remove first " << remove_first);
        const WavAfter after = wav_after(original, [&](Handle& h) {
            const int64_t info = info_tag(h);
            if (remove_first) REQUIRE(ag4_remove_tag(h.file, info, nullptr) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "Alone", nullptr) == AG4_OK);
            if (!remove_first) REQUIRE(ag4_remove_tag(h.file, info, nullptr) == AG4_OK);
        });
        CHECK(after.info == Items{"INAM=Alone"});
        CHECK(after.chunk.empty());
    }
}

TEST_CASE("set field: WAV: field calls beside the removal of bext: both are written", "[set-field][wav]") {
    rb::BextSpec bext;
    bext.description = "broadcast";
    const Bytes original = wav_with({rb::bext(bext), info_of(kWavInfo), junk_of(40)});
    Disk d(original, "song.wav");
    std::string messages;
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_remove_tag(h.file, tag_of_type(h, AG4_TAG_RIFF_BEXT), nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "With bext gone", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h, &messages)));
    }
    Handle back;
    open(back, d);
    CHECK(tag_of_type(back, AG4_TAG_RIFF_BEXT) == 0);
    CHECK(has(items_of(back, info_tag(back)), "INAM=With bext gone"));
    CHECK(messages.find("warning\tthe file is no Broadcast Wave file any more") != std::string::npos);
}

TEST_CASE("set field: WAV: a value the INFO list cannot hold beside a change per tag of the list: a new id3 chunk takes it, the list keeps its old value", "[set-field][wav]") {
    const Bytes original = wav_with({rb::cset(28591), info_of(kWavInfo), junk_of(40)});
    const WavAfter after = wav_after(original, [](Handle& h) {
        REQUIRE(ag4_set_item_text(h.file, info_tag(h), "IXYZ", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "\xd0\x96uk", nullptr) == AG4_OK);   // Cyrillic: not in ISO 8859-1
    });
    CHECK(has(after.chunk, "TIT2=\xd0\x96uk"));
    CHECK(has(after.chunk, "TPE1=Old artist"));   // P1
    CHECK(after.info == Items{"INAM=Old title", "IART=Old artist", "ICMT=Keep", "IXYZ=x"});
    CHECK(after.messages.find("warning\tthe INFO list keeps its old Title: the new value cannot be written in its text encoding") != std::string::npos);
}

TEST_CASE("set field: WAV: the sync goes at the last field call (P6): Title a, ID3v1 Title b, Title c leave c in the ID3v1 tag behind the form", "[set-field][wav]") {
    const Bytes original = wav_with({info_of(kWavInfo), junk_of(40)}, {}, wc::id3v1_tag("V1 title", "V1 artist"));
    const WavAfter after = wav_after(original, [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "b", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "c", nullptr) == AG4_OK);
    });
    CHECK(after.v1_title == "c");
    CHECK(has(after.info, "INAM=c"));
    // and the other way round: the call per tag after the last field call wins in its tag
    const WavAfter later = wav_after(original, [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "b", nullptr) == AG4_OK);
    });
    CHECK(later.v1_title == "b");
    CHECK(has(later.info, "INAM=a"));
}

TEST_CASE("set field: WAV: a picture into the id3 chunk and field calls in one set: both are written, the picture as the caller gave it", "[set-field][wav]") {
    const Bytes original = wav_with({info_of(kWavInfo), rb::id3(wc::id3v2_tag(300, "Chunk title", "Chunk artist", 3))});
    const Bytes png = pictest::image("rgb.png");
    Disk d(original, "song.wav");
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "With picture", nullptr) == AG4_OK);
        int64_t id = 0;
        REQUIRE(ag4_add_picture(h.file, chunk_tag(h), 3, "front", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "After picture", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    open(back, d);
    const Items chunk = items_of(back, chunk_tag(back));
    CHECK(has(chunk, "TIT2=With picture"));
    CHECK(has(chunk, "TPE1=After picture"));
    CHECK(has(chunk, "APIC=<picture>"));
    // the picture's bytes are the caller's (the resolver's copy of the entry points to them: bytes_of)
    const auto pictures = pictest::read_pictures(back.file);
    REQUIRE(pictures.size() == 1);
    CHECK(pictures[0].data == png);
    CHECK(pictures[0].description == "front");
}

TEST_CASE("set field: WAV: a picture added to the id3 chunk and removed again beside field calls changes nothing: no AG4_WRONG_STATE, the bytes of the field calls alone (review I1)", "[set-field][wav]") {
    const Bytes with_chunk = wav_with({info_of(kWavInfo), junk_of(40), rb::id3(wc::id3v2_tag(300, "Chunk title", "Chunk artist", 3))});
    const Bytes info_only = wav_with({info_of(kWavInfo), junk_of(40), rb::id3(wc::id3v2_tag(300, "Chunk title", "", 3))});
    struct Case {
        const char* what;
        const Bytes* original;
        void (*fields)(Handle&);
        int32_t option;
        int64_t value;
    };
    const std::vector<Case> cases = {
        {"a title", &with_chunk, set_title, 0, 0},
        {"eight removals", &with_chunk, remove_eight_fields, 0, 0},
        {"a title, InPlaceOnly", &with_chunk, set_title, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY},
        {"a title, SecondaryTags Remove", &info_only, set_title, AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE},
        {"a title, picture limit 0", &with_chunk, set_title, AG4_OPT_MAX_PICTURES_PER_FILE, 0},
    };
    for (const Case& c : cases) {
        INFO(c.what);
        const SaveOutcome without = save_outcome(*c.original, "song.wav", c.fields, c.option, c.value);
        // the picture calls first: on main the field call after them was AG4_WRONG_STATE (N7 counted the tombstone as a change per tag)
        const SaveOutcome with = save_outcome(
            *c.original, "song.wav",
            [&](Handle& h) {
                add_and_withdraw(h, chunk_tag(h));
                c.fields(h);
            },
            c.option, c.value);
        check_same(with, without);
        // and behind the field calls
        check_same(save_outcome(*c.original, "song.wav",
                                [&](Handle& h) {
                                    c.fields(h);
                                    add_and_withdraw(h, chunk_tag(h));
                                },
                                c.option, c.value),
                   without);
    }
}

TEST_CASE("set field: WAV: a refusal caused by a field call comes at the save (C1); nothing is written, the changes stay, the next save refuses alike", "[set-field][wav]") {
    const Bytes original = wav_with({info_of(kWavInfo), junk_of(40)});
    Disk d(original, "song.wav");
    Handle h;
    open(h, d);
    REQUIRE(ag4_set_item_text(h.file, info_tag(h), "IXYZ", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_RATING, "256", nullptr) == AG4_OK);   // accepted at the call
    CHECK(save_quietly(h) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(d.contents() == original);
    int32_t changed = 0;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 1);
    CHECK(save_quietly(h) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(d.contents() == original);
}

// ---- AIFF and AIFF-C files (6d)

namespace {

// An AIFF form: COMM, `middle`, SSND; then the bytes `behind`.
Bytes aiff_with(const std::vector<rb::Chunk>& middle, const Bytes& front = {}, const Bytes& behind = {}) {
    std::vector<rb::Chunk> cs{rb::comm(2, 100, 16, 44100)};
    for (const rb::Chunk& c : middle) cs.push_back(c);
    cs.push_back(rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)));
    return wc::mb::cat({front, rb::file(rb::Form::Aiff, cs), behind});
}

int64_t aiff_run(const Handle& h, size_t n) {
    size_t seen = 0;
    for (const int64_t id : tag_ids(h)) {
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
        if (info.type == AG4_TAG_AIFF_TEXT && seen++ == n) return id;
    }
    return 0;
}

// The items of every run of text chunks, "KEY=text", one list per run.
std::vector<Items> runs_of(const Handle& h) {
    std::vector<Items> out;
    for (size_t n = 0; aiff_run(h, n) != 0; ++n) out.push_back(items_of(h, aiff_run(h, n)));
    return out;
}

// What a second ag4_open reads after the calls and a save (which must succeed): the runs, the frames of the ID3 chunk.
struct AiffAfter {
    std::vector<Items> runs;
    Items chunk;
    std::string messages;
    Bytes bytes;
};

AiffAfter aiff_after(const Bytes& original, const std::function<void(Handle&)>& calls, int32_t option = 0, int64_t value = 0) {
    Disk d(original, "song.aiff");
    AiffAfter out;
    {
        Handle h;
        open(h, d);
        calls(h);
        if (option != 0) REQUIRE(saved(save_with(h, option, value, &out.messages)));
        else REQUIRE(saved(save_quietly(h, &out.messages)));
    }
    Handle back;
    open(back, d);
    out.runs = runs_of(back);
    out.chunk = items_of(back, chunk_tag(back));
    out.bytes = d.contents();
    return out;
}

}  // namespace

// The one listed difference of 6d (owner decision N6 of 2026-11-14, P7): the field path joined two runs of text chunks when a rewritten run filled the room
// between them (known limit 2 of the AIFF chapter of tag-level-writing.md).  With the resolver on the per-tag base the layout keeps the runs apart.
TEST_CASE("set field: AIFF: a field that fills the room between two runs of text chunks keeps them two runs (the join of the field path, fixed in 6d)", "[set-field][aiff]") {
    const Bytes original = aiff_with({rb::text("NAME", "Old"), junk_of(0), rb::text("ANNO", "x")});
    {
        Disk d(original, "song.aiff");
        Handle h;
        open(h, d);
        REQUIRE(count_of_type(h, AG4_TAG_AIFF_TEXT) == 2);
    }
    // in place the new NAME fills its room exactly (12 + 8 bytes): the field path wrote it there, and NAME stood directly in front of ANNO
    const AiffAfter exact = aiff_after(original, [](Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New title12", nullptr) == AG4_OK); });
    CHECK(exact.runs == std::vector<Items>{{"NAME=New title12"}, {"ANNO=x"}});
    CHECK(aiffwrite::ids(aiffwrite::parse_form(exact.bytes)) == "COMM|NAME|JUNK|ANNO|SSND");
    // a rebuild with PaddingRiff 0: the field path gave the run no room behind it
    const AiffAfter rebuilt = aiff_after(original, [](Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "A much longer new title", nullptr) == AG4_OK); },
                                         AG4_OPT_PADDING_RIFF, 0);
    CHECK(rebuilt.runs == std::vector<Items>{{"NAME=A much longer new title"}, {"ANNO=x"}});
    CHECK(aiffwrite::ids(aiffwrite::parse_form(rebuilt.bytes)) == "COMM|NAME|JUNK|ANNO|SSND");
    // InPlaceOnly: the field path wrote the join in place; now the save is refused and the file stays as it was
    Disk d(original, "song.aiff");
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New title12", nullptr) == AG4_OK);
        CHECK(save_with(h, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY) == AG4_UNSUPPORTED);
    }
    CHECK(d.contents() == original);
}

namespace {

const std::vector<rb::Chunk> kAiffText = {rb::text("NAME", "Old title"), rb::text("AUTH", "Old artist"), rb::text("ANNO", "Keep"), junk_of(100)};

}  // namespace

TEST_CASE("set field: AIFF: a field and a chunk of the run per tag, in both orders: the later call wins, and the chunk is changed, not duplicated", "[set-field][aiff]") {
    const Bytes original = aiff_with(kAiffText);
    for (const bool field_first : {true, false}) {
        INFO("field first " << field_first);
        const AiffAfter after = aiff_after(original, [&](Handle& h) {
            if (field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "By field", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 0), "NAME", nullptr, nullptr, "By item", nullptr, nullptr) == AG4_OK);
            if (!field_first) REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "By field", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 0), "(c) ", nullptr, nullptr, "custom", nullptr, nullptr) == AG4_OK);
        });
        CHECK(after.runs == std::vector<Items>{{std::string("NAME=") + (field_first ? "By item" : "By field"), "AUTH=Old artist", "ANNO=Keep", "(c) =custom"}});
        CHECK(after.chunk.empty());   // the text can hold every value: no ID3 chunk
    }
    // the Comment by field and an ANNO appended per tag: the field takes the first ANNO, the appended one stays (the field path keeps further ANNO)
    const AiffAfter comment = aiff_after(original, [](Handle& h) {
        int64_t anno = 0;
        for (const int64_t id : item_ids(h, aiff_run(h, 0)))
            if (item_string(h, id, AG4_ITEM_KEY) == "ANNO") anno = id;
        REQUIRE(ag4_append_item_text(h.file, anno, "Appended", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_COMMENT, "By field", nullptr) == AG4_OK);
    });
    CHECK(comment.runs == std::vector<Items>{{"NAME=Old title", "AUTH=Old artist", "ANNO=By field", "ANNO=Appended"}});
}

TEST_CASE("set field: AIFF: Title by field with the NAME in the second run, beside a change per tag of the first run (6d.1)", "[set-field][aiff]") {
    const Bytes original = aiff_with({rb::text("ANNO", "x"), junk_of(20), rb::text("NAME", "Old"), junk_of(20)});
    // the field goes to the NAME where it stands, in run 2; run 1 is replayed with its change per tag alone
    const AiffAfter after = aiff_after(original, [](Handle& h) {
        REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 0), "AUTH", nullptr, nullptr, "Per tag", nullptr, nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    });
    CHECK(after.runs == std::vector<Items>{{"ANNO=x", "AUTH=Per tag"}, {"NAME=New"}});
    // and with a change per tag of run 2 too: the batch goes into the replay of run 2
    const AiffAfter both = aiff_after(original, [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 1), "(c) ", nullptr, nullptr, "c", nullptr, nullptr) == AG4_OK);
    });
    CHECK(both.runs == std::vector<Items>{{"ANNO=x"}, {"NAME=New", "(c) =c"}});
    // a field the text lacks is appended to the first run, also when it is replayed
    const AiffAfter appended = aiff_after(original, [](Handle& h) {
        REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 0), "ANNO", nullptr, nullptr, "y", nullptr, nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "Art", nullptr) == AG4_OK);
    });
    CHECK(appended.runs == std::vector<Items>{{"ANNO=y", "AUTH=Art"}, {"NAME=Old"}});
    // a Comment removed by field goes out of every run, also out of a run that is replayed (A7): run 2 here
    const Bytes two = aiff_with({rb::text("NAME", "t"), junk_of(20), rb::text("AUTH", "a"), rb::text("ANNO", "c2"), junk_of(20)});
    const AiffAfter removed = aiff_after(two, [](Handle& h) {
        REQUIRE(ag4_remove_field(h.file, AG4_FIELD_COMMENT, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 1), "(c) ", nullptr, nullptr, "c", nullptr, nullptr) == AG4_OK);
    });
    CHECK(removed.runs == std::vector<Items>{{"NAME=t"}, {"AUTH=a", "(c) =c"}});
}

TEST_CASE("set field: AIFF: a NAME per tag in run 2 beside a Title by field that goes to run 1 is refused at the save (C1, Q9 on the planned form)", "[set-field][aiff]") {
    const Bytes original = aiff_with({rb::text("ANNO", "x"), junk_of(20), rb::text("AUTH", "y"), junk_of(20)});
    Disk d(original, "song.aiff");
    Handle h;
    open(h, d);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "By field", nullptr) == AG4_OK);   // appended to run 1 at the save
    REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 1), "NAME", nullptr, nullptr, "By item", nullptr, nullptr) == AG4_OK);   // the call sees no NAME (C1)
    std::string messages;
    CHECK(save_quietly(h, &messages) == AG4_UNSUPPORTED);
    CHECK(d.contents() == original);
    int32_t changed = 0;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 1);
    CHECK(save_quietly(h) == AG4_UNSUPPORTED);   // the next save refuses alike
    CHECK(d.contents() == original);
}

TEST_CASE("set field: AIFF: ag4_add_tag of a run and field calls on a file without text: the new run takes them, in both orders (P5)", "[set-field][aiff]") {
    const Bytes original = aiff_with({junk_of(40)});
    for (const bool add_first : {true, false}) {
        INFO("add first " << add_first);
        const AiffAfter after = aiff_after(original, [&](Handle& h) {
            int64_t made = 0;
            if (add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &made, nullptr) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_COMMENT, "C", nullptr) == AG4_OK);
            if (!add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_AIFF_TEXT, &made, nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, made, "AUTH", nullptr, nullptr, "A", nullptr, nullptr) == AG4_OK);
        });
        CHECK(after.runs == std::vector<Items>{{"NAME=T", "ANNO=C", "AUTH=A"}});
        CHECK(after.chunk.empty());
    }
}

TEST_CASE("set field: AIFF: ag4_add_tag of an ID3 chunk and field calls: the new chunk is the primary and takes the text values (P5, P1)", "[set-field][aiff]") {
    const Bytes original = aiff_with(kAiffText);
    for (const bool add_first : {true, false}) {
        for (const int32_t policy : {AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE}) {
            INFO("add first " << add_first << " policy " << policy);
            const AiffAfter after = aiff_after(
                original,
                [&](Handle& h) {
                    int64_t made = 0;
                    if (add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &made, nullptr) == AG4_OK);
                    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New title", nullptr) == AG4_OK);
                    if (!add_first) REQUIRE(ag4_add_tag(h.file, AG4_TAG_ID3V2_3, &made, nullptr) == AG4_OK);
                },
                AG4_OPT_SECONDARY_TAGS, policy);
            CHECK(has(after.chunk, "TIT2=New title"));
            CHECK(has(after.chunk, "TPE1=Old artist"));   // P1 on the caller's new chunk
            CHECK(has(after.chunk, "COMM=Keep"));
            REQUIRE(after.runs.size() == 1);
            CHECK(has(after.runs[0], policy == AG4_SECONDARY_SYNC_EXISTING ? "NAME=New title" : "NAME=Old title"));
        }
    }
}

TEST_CASE("set field: AIFF: SecondaryTags Remove never drops a run the set changes per tag: it stays, with an info (P5)", "[set-field][aiff]") {
    const Bytes original = aiff_with({rb::text("NAME", "Old title"), rb::text("ANNO", "Keep"), junk_of(40), rb::id3(wc::id3v2_tag(300, "Chunk title", "Chunk artist", 3), true)});
    // field calls alone: the run goes (B2), and its values move into the ID3 chunk (E1)
    const AiffAfter alone = aiff_after(original, [](Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_GENRE, "Rock", nullptr) == AG4_OK); }, AG4_OPT_SECONDARY_TAGS,
                                       AG4_SECONDARY_REMOVE);
    CHECK(alone.runs.empty());
    CHECK(has(alone.chunk, "TCON=Rock"));
    CHECK(has(alone.chunk, "COMM=Keep"));
    // with a change per tag of the run: it stays, the change is written, the info tells it, and no value moves out of it
    const AiffAfter mixed = aiff_after(
        original,
        [](Handle& h) {
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_GENRE, "Rock", nullptr) == AG4_OK);
            REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 0), "AUTH", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
        },
        AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    CHECK(mixed.runs == std::vector<Items>{{"NAME=Old title", "ANNO=Keep", "AUTH=x"}});
    CHECK(has(mixed.chunk, "TCON=Rock"));
    CHECK(!has(mixed.chunk, "COMM=Keep"));
    CHECK(mixed.messages.find("info\tthe text chunks were not removed: the set changes them per tag") != std::string::npos);
    // ag4_remove_tag of the run beside field calls: the removal is written, the field goes into the ID3 chunk
    const AiffAfter removed = aiff_after(original, [](Handle& h) {
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "T", nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, aiff_run(h, 0), nullptr) == AG4_OK);
    });
    CHECK(removed.runs.empty());
    CHECK(has(removed.chunk, "TIT2=T"));
}

TEST_CASE("set field: AIFF: ag4_remove_tag of the run and field calls on a file without an ID3 chunk: a new run holds the fields alone, in either order (P5)", "[set-field][aiff]") {
    const Bytes original = aiff_with(kAiffText);
    for (const bool remove_first : {true, false}) {
        INFO("remove first " << remove_first);
        const AiffAfter after = aiff_after(original, [&](Handle& h) {
            const int64_t run = aiff_run(h, 0);
            if (remove_first) REQUIRE(ag4_remove_tag(h.file, run, nullptr) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "Alone", nullptr) == AG4_OK);
            if (!remove_first) REQUIRE(ag4_remove_tag(h.file, run, nullptr) == AG4_OK);
        });
        CHECK(after.runs == std::vector<Items>{{"NAME=Alone"}});
        CHECK(after.chunk.empty());
    }
}

TEST_CASE("set field: AIFF: the sync goes at the last field call (P6): Title a, ID3v1 Title b, Title c leave c in the ID3v1 tag behind the form", "[set-field][aiff]") {
    const Bytes original = aiff_with(kAiffText, {}, wc::id3v1_tag("V1 title", "V1 artist"));
    const auto v1_title = [&](const std::function<void(Handle&)>& calls) {
        Disk d(original, "song.aiff");
        {
            Handle h;
            open(h, d);
            calls(h);
            REQUIRE(saved(save_quietly(h)));
        }
        Handle back;
        open(back, d);
        return std::make_pair(tag_field(back, id3v1_of(back), AG4_FIELD_TITLE), tag_field(back, aiff_run(back, 0), AG4_FIELD_TITLE));
    };
    CHECK(v1_title([](Handle& h) {
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
              REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "b", nullptr) == AG4_OK);
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "c", nullptr) == AG4_OK);
          }) == std::make_pair(std::string("c"), std::string("c")));
    CHECK(v1_title([](Handle& h) {
              REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
              REQUIRE(ag4_set_tag_field(h.file, id3v1_of(h), AG4_FIELD_TITLE, "b", nullptr) == AG4_OK);
          }) == std::make_pair(std::string("b"), std::string("a")));
}

TEST_CASE("set field: AIFF: a picture into the ID3 chunk and field calls in one set: both are written, the picture as the caller gave it", "[set-field][aiff]") {
    const Bytes original = aiff_with({rb::text("NAME", "Old title"), junk_of(40), rb::id3(wc::id3v2_tag(300, "Chunk title", "Chunk artist", 3), true)});
    const Bytes png = pictest::image("rgb.png");
    Disk d(original, "song.aiff");
    {
        Handle h;
        open(h, d);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "With picture", nullptr) == AG4_OK);
        int64_t id = 0;
        REQUIRE(ag4_add_picture(h.file, chunk_tag(h), 3, "front", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), &id, nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "After picture", nullptr) == AG4_OK);
        REQUIRE(saved(save_quietly(h)));
    }
    Handle back;
    open(back, d);
    const Items chunk = items_of(back, chunk_tag(back));
    CHECK(has(chunk, "TIT2=With picture"));
    CHECK(has(chunk, "TPE1=After picture"));
    CHECK(has(chunk, "APIC=<picture>"));
    const auto pictures = pictest::read_pictures(back.file);
    REQUIRE(pictures.size() == 1);
    CHECK(pictures[0].data == png);
    CHECK(items_of(back, aiff_run(back, 0)) == (Items{"NAME=With picture", "AUTH=After picture"}));   // the run follows SyncExisting (a field it lacks is appended)
}

// The contradiction left by 6c (the review of 6b): in an AIFF file a field call after a picture added to the ID3 chunk and removed again was AG4_WRONG_STATE.
TEST_CASE("set field: AIFF: a picture added to the ID3 chunk and removed again beside field calls changes nothing: no AG4_WRONG_STATE, the bytes of the field calls alone (review I1)", "[set-field][aiff]") {
    const Bytes with_chunk = aiff_with({rb::text("NAME", "Old title"), junk_of(40), rb::id3(wc::id3v2_tag(300, "Chunk title", "Chunk artist", 3), true)});
    const Bytes text_only = aiff_with({rb::text("NAME", "Old title"), junk_of(40), rb::id3(wc::id3v2_tag(300, "Chunk title", "", 3), true)});
    struct Case {
        const char* what;
        const Bytes* original;
        void (*fields)(Handle&);
        int32_t option;
        int64_t value;
    };
    const std::vector<Case> cases = {
        {"a title", &with_chunk, set_title, 0, 0},
        {"eight removals", &with_chunk, remove_eight_fields, 0, 0},
        {"a title, InPlaceOnly", &with_chunk, set_title, AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY},
        {"a title, SecondaryTags Remove", &text_only, set_title, AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE},
        {"a title, picture limit 0", &with_chunk, set_title, AG4_OPT_MAX_PICTURES_PER_FILE, 0},
    };
    for (const Case& c : cases) {
        INFO(c.what);
        const SaveOutcome without = save_outcome(*c.original, "song.aiff", c.fields, c.option, c.value);
        // the picture calls first: before 6d the field call after them was AG4_WRONG_STATE (N7 counted the tombstone as a change per tag)
        const SaveOutcome with = save_outcome(
            *c.original, "song.aiff",
            [&](Handle& h) {
                add_and_withdraw(h, chunk_tag(h));
                c.fields(h);
            },
            c.option, c.value);
        check_same(with, without);
        check_same(save_outcome(*c.original, "song.aiff",
                                [&](Handle& h) {
                                    c.fields(h);
                                    add_and_withdraw(h, chunk_tag(h));
                                },
                                c.option, c.value),
                   without);
    }
}

TEST_CASE("set field: AIFF: a refusal caused by a field call comes at the save (C1); nothing is written, the changes stay, the next save refuses alike", "[set-field][aiff]") {
    const Bytes original = aiff_with(kAiffText);
    Disk d(original, "song.aiff");
    Handle h;
    open(h, d);
    REQUIRE(ag4_set_item_text(h.file, aiff_run(h, 0), "(c) ", nullptr, nullptr, "x", nullptr, nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_RATING, "256", nullptr) == AG4_OK);   // accepted at the call
    CHECK(save_quietly(h) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(d.contents() == original);
    int32_t changed = 0;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 1);
    CHECK(save_quietly(h) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(d.contents() == original);
}

// ---- the route of a set of field calls alone, per container (P9, review mutant X): through the C API the saved file is the original with the plan of
// plan_X_save applied, whose outcomes tests/test_set_field_vectors.cpp holds against fixed vectors.  A route that sends field calls alone to a planner
// per tag without the resolver writes nothing and fails here.

TEST_CASE("set field: a set of field calls alone writes what plan_X_save plans in MPEG audio, FLAC, WAV and AIFF files (the vectors of set-field hold those plans)", "[set-field][mpeg][flac][wav][aiff]") {
    using ag4::MemorySource;
    ag4::EditSet edits;
    edits.set(ag4::Field::Title, "Route title");
    edits.set(ag4::Field::Artist, "Route artist");
    edits.remove(ag4::Field::Comment);
    const ag4::ConfigValues config;
    struct Case {
        const char* name;
        Bytes original;
        std::function<ag4::WritePlan(const Bytes&)> plan;
    };
    const std::vector<Case> cases = {
        {"song.mp3", mp3_with(3, {}), [&](const Bytes& b) { const wc::Mp3 f(b); const MemorySource src = f.source(); return ag4::plan_mpeg_save(f.model(), src, edits, config); }},
        {"song.flac", flac_with({fbl::vorbis_comment("ref", {"TITLE=Old", "COMMENT=c"}), fbl::padding(300)}),
         [&](const Bytes& b) { const flacwrite::Flac f(b); const MemorySource src = f.source(); return ag4::plan_flac_save(f.model(), src, edits, config); }},
        {"song.wav", wav_with({info_of(kWavInfo), junk_of(100)}),
         [&](const Bytes& b) { const wavwrite::Wav f(b); const MemorySource src = f.source(); return ag4::plan_wav_save(f.model(), src, edits, config); }},
        {"song.aiff", rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::text("NAME", "Old title"), junk_of(100), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))}),
         [&](const Bytes& b) { const aiffwrite::Aiff f(b); const MemorySource src = f.source(); return ag4::plan_aiff_save(f.model(), src, edits, config); }},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        const Bytes expected = wc::apply_plan(c.plan(c.original), c.original);
        REQUIRE(expected != c.original);
        Disk d(c.original, c.name);
        {
            Handle h;
            open(h, d);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "Route title", nullptr) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "Route artist", nullptr) == AG4_OK);
            REQUIRE(ag4_remove_field(h.file, AG4_FIELD_COMMENT, nullptr) == AG4_OK);
            REQUIRE(saved(save_quietly(h)));
        }
        CHECK(d.contents() == expected);
    }
}