// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing the tags of MP4 files through the C API (step 8a, Tasks 5 to 7).  The expected files are those of tools/check/mp4_reference.py
// (tests/data/mp4_write/vectors.txt) or are put together by bytes here.
#include "catch2/catch_amalgamated.hpp"

#include "digest/hashes.hpp"
#include "session/file.hpp"
#include "support/mp4_vectors.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"
#include "write/mp4_tag_plan.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

namespace mv = testsupport::mp4v;
namespace mb = testsupport::mp4b;
using namespace tagsave;

const Bytes& input(const std::string& name) { return mv::vectors().inputs.at(name); }
std::string sha(const Bytes& b) {
    ag4::Sha256 h;
    h.update(b);
    std::string hex = mb::hex_of(h.finish());
    for (char& c : hex) c = c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
    return hex;
}

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// The `ilst` of the movie, or the other one; 0 without it.
int64_t list_of(const Handle& h, bool of_track = false) {
    const ag4::TagInstance* movie = ag4::mp4_movie_list(h.file->model);
    for (const ag4::TagInstance& t : h.file->model.tags)
        if (t.type == ag4::TagType::Mp4Ilst && (&t != movie) == of_track) return static_cast<int64_t>(t.id);
    return 0;
}

struct Called {
    ag4_status status = AG4_OK;
    std::string message;
};
Called call(const std::function<ag4_status(ag4_error**)>& f) {
    ag4_error* e = nullptr;
    Called c;
    c.status = f(&e);
    if (e) c.message = message_of(e);
    return c;
}

int64_t add(const Handle& h, int32_t type) {
    int64_t id = 0;
    const Called c = call([&](ag4_error** e) { return ag4_add_tag(h.file, type, &id, e); });
    INFO(c.message);
    REQUIRE(c.status == AG4_OK);
    return id;
}
void set_field(const Handle& h, int64_t tag, int32_t field, const std::string& value) { REQUIRE(ag4_set_tag_field(h.file, tag, field, value.c_str(), nullptr) == AG4_OK); }
int64_t set_text(const Handle& h, int64_t tag, const std::string& key, const std::string& value) {
    int64_t id = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, key.c_str(), nullptr, nullptr, value.c_str(), &id, nullptr) == AG4_OK);
    return id;
}

// The calls of a vector, until one is refused.
ag4_status run_calls(const Handle& h, int64_t tag, const std::vector<mv::Call>& calls) {
    std::vector<int64_t> items;
    for (const ag4::TagInstance& t : h.file->model.tags)
        if (static_cast<int64_t>(t.id) == tag)
            for (const ag4::Item& i : t.items) items.push_back(static_cast<int64_t>(i.id));
    for (const mv::Call& c : calls) {
        ag4_status s = AG4_OK;
        int64_t id = 0;
        if (c.op == "add") s = ag4_add_tag(h.file, AG4_TAG_MP4_ILST, &tag, nullptr);
        else if (c.op == "remove") s = ag4_remove_tag(h.file, tag, nullptr);
        else if (c.op == "field") s = c.text ? ag4_set_tag_field(h.file, tag, c.field, c.text->c_str(), nullptr) : ag4_remove_tag_field(h.file, tag, c.field, nullptr);
        else if (c.op == "set") s = ag4_set_item_text(h.file, tag, c.key.c_str(), nullptr, nullptr, c.text->c_str(), &id, nullptr);
        else if (c.op == "set_bytes") s = ag4_set_item_bytes(h.file, tag, c.key.c_str(), nullptr, reinterpret_cast<const uint8_t*>(c.bytes.data()), static_cast<int32_t>(c.bytes.size()), &id, nullptr);
        else if (c.op == "append") s = ag4_append_item_text(h.file, items.at(c.index), c.text->c_str(), nullptr);
        else if (c.op == "replace") s = ag4_replace_item_text(h.file, items.at(c.index), c.text->c_str(), nullptr);
        else if (c.op == "remove_item") s = ag4_remove_item(h.file, items.at(c.index), nullptr);
        else if (c.op == "add_picture") s = ag4_add_picture(h.file, tag, AG4_PICTURE_FRONT_COVER, nullptr, reinterpret_cast<const uint8_t*>(c.bytes.data()), static_cast<int32_t>(c.bytes.size()), &id, nullptr);
        if (id != 0 && std::find(items.begin(), items.end(), id) == items.end()) items.push_back(id);
        if (s != AG4_OK) return s;
    }
    return AG4_OK;
}

struct Options {
    ag4_config* config = nullptr;
    ag4_call_options call{};
    explicit Options(std::initializer_list<std::pair<int32_t, int64_t>> values) {
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        for (const auto& [option, value] : values) REQUIRE(ag4_config_set_int(config, option, value, nullptr) == AG4_OK);
        call.struct_size = sizeof call;
        call.config = config;
    }
    Options(const Options&) = delete;
    Options& operator=(const Options&) = delete;
    ~Options() { ag4_config_free(config); }
};

ag4_status status_named(const std::string& name) { return name == "AG4_UNSUPPORTED" ? AG4_UNSUPPORTED : name == "AG4_NOT_FOUND" ? AG4_NOT_FOUND : AG4_VALUE_NOT_REPRESENTABLE; }

const std::map<std::string, std::string> kTexts = {
    {"info:composer-com", "\xC2\xA9" "com was removed"}, {"info:encoder-enc", "\xC2\xA9" "enc was removed"},   {"info:genre-gnre", "gnre was removed"},
    {"info:empty-not-written", "have no item: they were not written"}, {"info:ilst-in-quicktime", "QuickTime movie"}, {"warning:gapless", "iTunSMPB"},
    {"info:cover-type", "type numbers only for"}, {"warning:pair-unreadable", "no pair of numbers"}};

}  // namespace

TEST_CASE("mp4 save: every file case of the reference through the calls per tag", "[mp4-write][api]") {
    size_t saved = 0, refused = 0;
    for (const mv::FileCase& c : mv::vectors().files) {
        if (c.result == "AG4_NOT_FOUND") continue;   // a call on a tag that is not there: the C API has no ID for it
        INFO(c.name);
        const Bytes& b = input(c.input);
        const TagFile f(b, "song.m4a");
        ag4_status s = run_calls(f.h, list_of(f.h, c.path.starts_with("moov/trak")), c.calls);
        ag4_save_report report{};
        report.struct_size = sizeof report;
        const Options o({{AG4_OPT_PADDING_ID3V2, 0}, {AG4_OPT_PADDING_FLAC, 0}, {AG4_OPT_PADDING_ASF, 0}, {AG4_OPT_PADDING_OPUS_TAGS, 0}, {AG4_OPT_PADDING_RIFF, 0},
                         {AG4_OPT_PADDING_MP4, c.padding}, {AG4_OPT_MAX_PADDING, c.max_padding}});
        std::string message;
        if (s == AG4_OK) {
            const Called done = call([&](ag4_error** e) { return ag4_save_changes(f.h.file, &o.call, &report, e); });
            s = done.status;
            message = done.message;
        }
        INFO(message);
        // S16: a file with a sound track in another file has no audio that could be checked.
        const bool no_audio = c.input.starts_with("external_track");
        if (no_audio || c.result.starts_with("AG4_")) {
            CHECK(s == (no_audio ? AG4_UNSUPPORTED : status_named(c.result)));
            CHECK((f.contents() == b));
            ++refused;
            continue;
        }
        REQUIRE(AG4_SUCCEEDED(s));
        ++saved;
        const Bytes now = f.contents();
        CHECK(now.size() == c.length);
        CHECK(sha(now) == c.sha256);
        if (now != b) CHECK(report.strategy == (c.result == "in-place" ? AG4_SAVE_IN_PLACE : AG4_SAVE_REBUILD));
        const std::string told = messages(f.h);
        INFO(told);
        for (const auto& [code, text] : kTexts) CHECK(has(told, text) == (std::find(c.messages.begin(), c.messages.end(), code) != c.messages.end()));
        // the handle shows the saved file: a second handle reads the same
        const TagFile again(now, "again.m4a");
        CHECK(again.h.file->model.tags.size() == f.h.file->model.tags.size());
    }
    CHECK(saved > 250);
    CHECK(refused > 10);
}

TEST_CASE("mp4 save: the IDs of the items before and after the save", "[mp4-write][api]") {
    const TagFile f(input("front_room"), "song.m4a");
    const int64_t tag = list_of(f.h);
    const int64_t title = static_cast<int64_t>(f.h.file->model.tags.front().items.front().id);
    CHECK(set_text(f.h, tag, "\xC2\xA9" "nam", "By key") == title);          // the item of the file
    CHECK(set_text(f.h, tag, "0xA96E616D", "The same key") == title);
    const int64_t mood = set_text(f.h, tag, "----:com.example:Mood", "calm");
    CHECK(mood != title);
    CHECK(set_text(f.h, tag, "----:com.example:Mood", "wild") == mood);
    REQUIRE(ag4_append_item_text(f.h.file, mood, "and free", nullptr) == AG4_OK);
    REQUIRE(ag4_replace_item_text(f.h.file, title, "By ID", nullptr) == AG4_OK);
    const int64_t gone = set_text(f.h, tag, "\xC2\xA9" "grp", "Group");
    REQUIRE(ag4_remove_item(f.h.file, gone, nullptr) == AG4_OK);
    CHECK(ag4_replace_item_text(f.h.file, gone, "x", nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_save_changes(f.h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(tag_field(f.h, list_of(f.h), AG4_FIELD_TITLE) == "By ID");
    const std::vector<ag4::Item>& items = f.h.file->model.tags.front().items;
    std::vector<std::string> moods;
    for (const ag4::Item& i : items)
        if (i.key == "----:com.example:Mood") moods.insert(moods.end(), i.texts.begin(), i.texts.end());
    CHECK(moods == std::vector<std::string>{"wild", "and free"});
    CHECK(std::none_of(items.begin(), items.end(), [](const ag4::Item& i) { return i.key == "\xC2\xA9" "grp"; }));
    // an ID of the time before the save names something else or nothing, never the change
    CHECK(ag4_replace_item_text(f.h.file, mood + 1000, "x", nullptr) == AG4_NOT_FOUND);
}

TEST_CASE("mp4 save: refused calls change nothing and say why", "[mp4-write][api]") {
    const TagFile f(input("front_room"), "song.m4a");
    const int64_t tag = list_of(f.h);
    const auto item = [&](const char* key, const char* description, const char* language, const char* value) {
        return call([&](ag4_error** e) { return ag4_set_item_text(f.h.file, tag, key, description, language, value, nullptr, e); });
    };
    CHECK(item("nam", nullptr, nullptr, "x").status == AG4_INVALID_ARGUMENT);
    CHECK(item("free", nullptr, nullptr, "x").status == AG4_INVALID_ARGUMENT);
    CHECK(item("cprt", "d", nullptr, "x").status == AG4_INVALID_ARGUMENT);
    CHECK(item("cprt", nullptr, "eng", "x").status == AG4_INVALID_ARGUMENT);
    CHECK(item("tmpo", nullptr, nullptr, "fast").status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(call([&](ag4_error** e) { return ag4_set_tag_field(f.h.file, tag, AG4_FIELD_RATING, "5", e); }).status == AG4_UNSUPPORTED);
    int64_t id = 0;
    const Called second = call([&](ag4_error** e) { return ag4_add_tag(f.h.file, AG4_TAG_MP4_ILST, &id, e); });
    CHECK(second.status == AG4_UNSUPPORTED);
    CHECK(has(second.message, "change them, or remove them first"));
    CHECK(ag4_add_tag(f.h.file, AG4_TAG_VORBIS_COMMENT, &id, nullptr) == AG4_UNSUPPORTED);
    ag4_save_report report{};
    report.struct_size = sizeof report;
    REQUIRE(ag4_save_changes(f.h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_NONE);
    CHECK((f.contents() == input("front_room")));
}

TEST_CASE("mp4 save: the chapters are refused, also their removal", "[mp4-write][api]") {
    const TagFile f(input("video_chapters"), "song.m4a");
    size_t seen = 0;
    for (const ag4::TagInstance& t : f.h.file->model.tags) {
        if (t.type != ag4::TagType::Mp4Chapters) continue;
        ++seen;
        const Called r = call([&](ag4_error** e) { return ag4_remove_tag(f.h.file, static_cast<int64_t>(t.id), e); });
        CHECK(r.status == AG4_UNSUPPORTED);
        CHECK(has(r.message, "the chapters of an MP4 file"));
        CHECK(ag4_set_tag_field(f.h.file, static_cast<int64_t>(t.id), AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
        if (!t.items.empty()) CHECK(ag4_remove_item(f.h.file, static_cast<int64_t>(t.items.front().id), nullptr) == AG4_UNSUPPORTED);
    }
    CHECK(seen > 0);
    const TagFile other(input("other_handler"), "song.m4a");
    int64_t id = 0;
    CHECK(call([&](ag4_error** e) { return ag4_add_tag(other.h.file, AG4_TAG_MP4_ILST, &id, e); }).status == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 save: the gapless data", "[mp4-write][api]") {   // Review Focus 3, S14, O1
    const TagFile f(input("smpb"), "song.m4a");
    CHECK(f.h.file->model.audio.encoder_delay == 0x840);
    REQUIRE(ag4_remove_tag(f.h.file, list_of(f.h), nullptr) == AG4_OK);
    CHECK(AG4_SUCCEEDED(ag4_save_changes(f.h.file, nullptr, nullptr, nullptr)));
    CHECK(has(messages(f.h), "warning\t"));
    CHECK(has(messages(f.h), "iTunSMPB"));
    CHECK(f.h.file->model.audio.encoder_delay == 0);
    // an unrelated change says nothing
    const TagFile g(input("smpb"), "song.m4a");
    set_field(g.h, list_of(g.h), AG4_FIELD_TITLE, "T");
    CHECK(save(g.h) == AG4_OK);
    CHECK_FALSE(has(messages(g.h), "iTunSMPB"));
}

TEST_CASE("mp4 save: the lists of the movie and of a track in one set", "[mp4-write][api]") {
    const TagFile f(input("movie_and_track"), "song.m4a");
    set_field(f.h, list_of(f.h), AG4_FIELD_TITLE, "The movie has a longer title now");
    set_field(f.h, list_of(f.h, true), AG4_FIELD_TITLE, "The track too, longer than its room allows, so the file is written anew");
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(tag_field(f.h, list_of(f.h), AG4_FIELD_TITLE) == "The movie has a longer title now");
    CHECK(tag_field(f.h, list_of(f.h, true), AG4_FIELD_TITLE) == "The track too, longer than its room allows, so the file is written anew");
}

TEST_CASE("mp4 save: InPlaceOnly refuses with the numbers, and the file stays", "[mp4-write][api]") {
    const TagFile f(input("front_noroom"), "song.m4a");
    set_field(f.h, list_of(f.h), AG4_FIELD_TITLE, "A new title, longer than the old one was");
    const Options o({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}});
    const Called c = call([&](ag4_error** e) { return ag4_save_changes(f.h.file, &o.call, nullptr, e); });
    CHECK(c.status == AG4_UNSUPPORTED);
    CHECK(has(c.message, "are free in its place"));
    CHECK((f.contents() == input("front_noroom")));
    CHECK(save(f.h) == AG4_OK);   // the changes are still there
    CHECK(tag_field(f.h, list_of(f.h), AG4_FIELD_TITLE) == "A new title, longer than the old one was");
}

TEST_CASE("mp4 save: an empty list takes the new items, no second list is made", "[mp4-write][api]") {   // FFmpeg writes such files with -fflags +bitexact
    const Bytes bare = input("front_noroom-bare");   // meta and hdlr without a list
    const TagFile maker(bare, "song.m4a");
    set_field(maker.h, add(maker.h, AG4_TAG_MP4_ILST), AG4_FIELD_TITLE, "Made");
    const Options none({{AG4_OPT_PADDING_MP4, 0}});
    REQUIRE(AG4_SUCCEEDED(ag4_save_changes(maker.h.file, &none.call, nullptr, nullptr)));
    Bytes b = maker.contents();
    const Bytes tag = mb::text("ilst");
    const auto at = std::search(b.begin(), b.end(), tag.begin(), tag.end()) - 4;   // the list with the title "Made" has 8 + 8 + 16 + 4 = 36 bytes
    const Bytes hollow = mb::cat({mb::box("ilst", {}), mb::box("free", Bytes(36 - 16))});
    std::copy(hollow.begin(), hollow.end(), at);
    const TagFile f(b, "song.m4a");
    REQUIRE(list_of(f.h) == 0);
    set_field(f.h, add(f.h, AG4_TAG_MP4_ILST), AG4_FIELD_TITLE, "Made");
    REQUIRE(AG4_SUCCEEDED(save(f.h)));
    CHECK((f.contents() == maker.contents()));   // in the bytes of the empty list and its room
}

TEST_CASE("mp4 save: the list of a meta of another handler is never replaced", "[mp4-write][api]") {   // found by the roundtrip: it looked like an empty iTunes list
    Bytes hollow = input("other_handler");
    const Bytes tag = mb::text("ilst");
    const auto at = std::search(hollow.begin(), hollow.end(), tag.begin(), tag.end());
    REQUIRE(at != hollow.end());
    for (const bool emptied : {false, true}) {
        Bytes b = input("other_handler");
        if (emptied) {   // the content of the list as one `free` box: no tag of the model stands in the way of the call
            const auto list = b.begin() + (at - hollow.begin()) - 4;
            size_t size = 0;
            for (int i = 0; i < 4; ++i) size = size << 8 | static_cast<size_t>(list[i]);
            const Bytes filler = mb::box("free", Bytes(size - 16));
            std::copy(filler.begin(), filler.end(), list + 8);
        }
        const TagFile f(b, "song.m4a");
        int64_t id = 0;
        ag4_status s = ag4_add_tag(f.h.file, AG4_TAG_MP4_ILST, &id, nullptr);
        if (s == AG4_OK) {
            set_field(f.h, id, AG4_FIELD_TITLE, "x");
            const Called c = call([&](ag4_error** e) { return ag4_save_changes(f.h.file, nullptr, nullptr, e); });
            CHECK(has(c.message, "another handler"));
            s = c.status;
        }
        CHECK(s == AG4_UNSUPPORTED);
        CHECK((f.contents() == b));
    }
}

TEST_CASE("mp4 save: a meta whose handler cannot be read takes no new list", "[mp4-write][api]") {   // found by fuzz_write: the plan was refused as an internal error
    Bytes b = input("front_noroom-bare");
    const Bytes tag = mb::text("hdlr"), handler = mb::text("mdirappl");
    const auto kind = std::search(b.begin(), b.end(), handler.begin(), handler.end());
    REQUIRE(kind != b.end());
    const auto size = kind - 16;
    REQUIRE(std::equal(tag.begin(), tag.end(), size + 4));
    *size = std::byte{5};   // the box is longer than its parent
    const TagFile f(b, "song.m4a");
    int64_t id = 0;
    const Called c = call([&](ag4_error** e) { return ag4_add_tag(f.h.file, AG4_TAG_MP4_ILST, &id, e); });
    CHECK(c.status == AG4_UNSUPPORTED);
    CHECK(has(c.message, "damaged"));
    CHECK((f.contents() == b));
}

TEST_CASE("mp4 save: a fragmented file takes a new tag between its boxes and a tag behind them", "[mp4-write][api]") {   // found by fuzz_write: only the old tag moves, no box
    Bytes v1(128);
    std::copy_n(mb::text("TAGOld").begin(), 6, v1.begin());
    const Bytes boxes = input("fragmented");
    const TagFile f(mb::cat({boxes, v1}), "song.m4a");
    set_field(f.h, add(f.h, AG4_TAG_APE2), AG4_FIELD_TITLE, "New");
    const Called c = call([&](ag4_error** e) { return ag4_save_changes(f.h.file, nullptr, nullptr, e); });
    INFO(c.message);
    REQUIRE(AG4_SUCCEEDED(c.status));
    const Bytes saved = f.contents();
    REQUIRE(saved.size() > boxes.size() + 128);
    CHECK(std::equal(boxes.begin(), boxes.end(), saved.begin()));
    CHECK(std::equal(v1.begin(), v1.end(), saved.end() - 128));
}

TEST_CASE("mp4 save: sound placed over a point where bytes are inserted is refused", "[mp4-write]") {   // found by fuzz_write: an insertion has no bytes of its own
    ag4::WritePlan plan;
    plan.old_size = 100;
    ag4::Step in;
    in.kind = ag4::StepKind::Emit;
    in.source = {50, 0};
    in.bytes.resize(8);
    plan.steps.push_back(in);
    const auto status = [&](std::vector<ag4::ByteRange> ranges) {
        ag4::AudioRanges audio;
        audio.ranges = std::move(ranges);
        try {
            ag4::refuse_changed_audio(plan, audio);
        } catch (const ag4::Failure& e) {
            return e.status();
        }
        return ag4_status{AG4_OK};
    };
    CHECK(status({{40, 20}}) == AG4_UNSUPPORTED);
    CHECK(status({{80, 5}, {50, 10}, {40, 10}}) == AG4_UNSUPPORTED);   // two samples side by side, in the order of a chunk table
    CHECK(status({{50, 10}}) == AG4_OK);
    CHECK(status({{40, 10}}) == AG4_OK);
    CHECK(status({{40, 9}, {50, 10}}) == AG4_OK);
}

TEST_CASE("mp4 save: an item without a value is written anew, so that other programs read it", "[mp4-write][api]") {
    Bytes b = input("front_noroom");
    const Bytes item = mb::text("\xA9" "ART"), data = mb::text("data"), other = mb::text("mean");
    const auto at = std::search(std::search(b.begin(), b.end(), item.begin(), item.end()), b.end(), data.begin(), data.end());
    REQUIRE(at != b.end());
    std::copy(other.begin(), other.end(), at);
    const TagFile f(b, "song.m4a");
    set_field(f.h, list_of(f.h), AG4_FIELD_ARTIST, "Artist");
    REQUIRE(AG4_SUCCEEDED(save(f.h)));
    CHECK((f.contents() == input("front_noroom")));
    CHECK(has(messages(f.h), "held no value"));
}

// ---- the tags around the boxes (Task 7)

namespace {

// A new ID3v1 tag with a title alone: no track, no genre.
Bytes new_id3v1(const std::string& title) {
    Bytes b(128, std::byte{0});
    const std::string head = "TAG" + title;
    for (size_t i = 0; i < head.size(); ++i) b[i] = static_cast<std::byte>(head[i]);
    b[127] = std::byte{255};
    return b;
}

Bytes without_tag(const Bytes& b, size_t front, size_t back) { return Bytes(b.begin() + static_cast<std::ptrdiff_t>(front), b.end() - static_cast<std::ptrdiff_t>(back)); }

}  // namespace

TEST_CASE("mp4 save: new tags around the boxes: every saved file is the file of the reference", "[mp4-write][api][outer]") {
    check_vectors([](const Vector& v) { return v.kind == "mp4"; }, 50);
}

TEST_CASE("mp4 save: new tags around the boxes, and away again", "[mp4-write][api][outer]") {
    const char* name = GENERATE("front_noroom", "video_chapters", "behind_mdat", "iloc_v1");
    INFO(name);
    const Bytes b = input(name);
    {   // behind: the boxes keep their bytes
        const TagFile f(b, "song.m4a");
        set_field(f.h, add(f.h, AG4_TAG_APE2), AG4_FIELD_TITLE, "ape");
        set_field(f.h, add(f.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "one");
        REQUIRE(save(f.h) == AG4_OK);
        CHECK(has(messages(f.h), "may not find a tag behind the boxes"));
        CHECK(tag_field(f.h, ape_of(f.h), AG4_FIELD_TITLE) == "ape");
        CHECK(tag_field(f.h, tag_of(f.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "one");
        const Bytes expected = cat(b, cat(new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("ape"))), new_id3v1("one")));
        CHECK((f.contents() == expected));
        REQUIRE(ag4_remove_tag(f.h.file, ape_of(f.h), nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(f.h.file, tag_of(f.h, {AG4_TAG_ID3V1}), nullptr) == AG4_OK);
        REQUIRE(save(f.h) == AG4_OK);
        CHECK((f.contents() == b));
    }
    {   // in front: every position moves (the check of the positions runs in the save), and back again
        const TagFile f(b, "song.m4a");
        set_field(f.h, add(f.h, AG4_TAG_ID3V2_4), AG4_FIELD_TITLE, "front");
        CHECK(AG4_SUCCEEDED(save(f.h)));
        CHECK(has(messages(f.h), "do not open an MP4 file with an ID3v2 tag in front"));
        const size_t grown = f.contents().size() - b.size();
        CHECK(grown > 10);
        CHECK((without_tag(f.contents(), grown, 0) != b));   // the tables hold other positions
        REQUIRE(ag4_remove_tag(f.h.file, id3v2_of(f.h), nullptr) == AG4_OK);
        REQUIRE(save(f.h) == AG4_OK);
        CHECK((f.contents() == b));
    }
}

TEST_CASE("mp4 save: a tag behind a box that reaches to the end of the file is refused", "[mp4-write][api][outer]") {
    const Bytes b = input("moov_to_end");
    for (const int32_t type : {AG4_TAG_APE2, AG4_TAG_ID3V1}) {
        const TagFile f(b, "song.m4a");
        int64_t id = 0;
        const Called c = call([&](ag4_error** e) { return ag4_add_tag(f.h.file, type, &id, e); });   // at the call: no save could write it
        CHECK(c.status == AG4_UNSUPPORTED);
        CHECK(has(c.message, "reaches to the end of the file"));
        CHECK((f.contents() == b));
    }
}

TEST_CASE("mp4 save: the list and the tags around the boxes in one set", "[mp4-write][api][outer]") {
    const TagFile f(input("video_chapters"), "song.m4a");
    set_field(f.h, list_of(f.h), AG4_FIELD_TITLE, "A new title, longer than the old one was");
    set_field(f.h, add(f.h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "front");
    set_field(f.h, add(f.h, AG4_TAG_APE2), AG4_FIELD_TITLE, "ape");
    CHECK(AG4_SUCCEEDED(save(f.h)));
    CHECK(tag_field(f.h, list_of(f.h), AG4_FIELD_TITLE) == "A new title, longer than the old one was");
    CHECK(tag_field(f.h, id3v2_of(f.h), AG4_FIELD_TITLE) == "front");
    CHECK(tag_field(f.h, ape_of(f.h), AG4_FIELD_TITLE) == "ape");
}

TEST_CASE("mp4 save: a tag in front whose program did not correct the positions", "[mp4-write][api][outer]") {   // Review Focus 4
    // The positions are those of the file without the tag: they point too far to the front, some into the tag.  Nothing is guessed.
    const Bytes b = input("front_noroom");
    const Bytes tag = writecheck::id3v2_tag(4096);
    const TagFile f(cat(tag, b), "song.m4a");
    REQUIRE(ag4_remove_tag(f.h.file, id3v2_of(f.h), nullptr) == AG4_OK);
    const Called c = call([&](ag4_error** e) { return ag4_save_changes(f.h.file, nullptr, nullptr, e); });
    CHECK(c.status == AG4_UNSUPPORTED);
    INFO(c.message);
    CHECK((has(c.message, "the position ") || has(c.message, "place sound at ")));
    CHECK((f.contents() == cat(tag, b)));
}

TEST_CASE("mp4 save: the tags around the boxes change in their room and beyond it", "[mp4-write][api][outer]") {
    const Bytes b = input("front_noroom");
    const TagFile f(b, "song.m4a");
    set_field(f.h, add(f.h, AG4_TAG_ID3V2_4), AG4_FIELD_TITLE, "front");
    set_field(f.h, add(f.h, AG4_TAG_APE2), AG4_FIELD_TITLE, "ape");
    set_field(f.h, add(f.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "one");
    REQUIRE(AG4_SUCCEEDED(save(f.h)));
    const size_t size = f.contents().size();
    ag4_save_report report{};
    report.struct_size = sizeof report;
    set_field(f.h, id3v2_of(f.h), AG4_FIELD_TITLE, "first");   // as long as before: in its room
    REQUIRE(AG4_SUCCEEDED(save(f.h, 0, &report)));
    CHECK(report.strategy == AG4_SAVE_IN_PLACE);
    CHECK(f.contents().size() == size);
    set_field(f.h, id3v2_of(f.h), AG4_FIELD_TITLE, std::string(20000, 'x'));   // beyond it: every position moves
    REQUIRE(AG4_SUCCEEDED(save(f.h, 0, &report)));
    CHECK(report.strategy == AG4_SAVE_REBUILD);
    CHECK(f.contents().size() > size + 10000);
    set_field(f.h, ape_of(f.h), AG4_FIELD_TITLE, "a longer title in the tag behind");
    REQUIRE(AG4_SUCCEEDED(save(f.h)));
    CHECK(tag_field(f.h, ape_of(f.h), AG4_FIELD_TITLE) == "a longer title in the tag behind");
    CHECK(tag_field(f.h, tag_of(f.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "one");
    for (const int64_t id : {id3v2_of(f.h), ape_of(f.h), tag_of(f.h, {AG4_TAG_ID3V1})}) REQUIRE(ag4_remove_tag(f.h.file, id, nullptr) == AG4_OK);
    REQUIRE(AG4_SUCCEEDED(save(f.h)));
    CHECK((f.contents() == b));   // and the positions are those of the beginning
}

TEST_CASE("mp4 save: a file with several movies takes a tag behind the boxes, none in front", "[mp4-write][api][outer]") {
    const Bytes b = input("two_moov");
    const TagFile f(b, "song.m4a");
    int64_t id = 0;
    const Called c = call([&](ag4_error** e) { return ag4_add_tag(f.h.file, AG4_TAG_ID3V2_4, &id, e); });   // at the call: no save could write it
    INFO(c.message);
    CHECK(c.status == AG4_UNSUPPORTED);
    CHECK(has(c.message, "several 'moov'"));
    CHECK((f.contents() == b));
    const TagFile g(b, "song.m4a");
    set_field(g.h, add(g.h, AG4_TAG_APE2), AG4_FIELD_TITLE, "ape");
    CHECK(AG4_SUCCEEDED(save(g.h)));
    CHECK(tag_field(g.h, ape_of(g.h), AG4_FIELD_TITLE) == "ape");
}

TEST_CASE("mp4 save: what no save could write is refused at the call", "[mp4-write][api]") {   // the review of 2026-12-25
    for (const char* now : {"abcd", "free"}) {   // a meta of `mdta` that is no tag of the model: an unknown box stays, room alone gives its place
        Bytes b = input("other_handler");
        const std::string list = "ilst";
        const auto at = std::search(b.begin(), b.end(), list.begin(), list.end(), [](std::byte x, char y) { return x == static_cast<std::byte>(y); });
        REQUIRE(at != b.end());
        std::copy_n(mb::text(now).begin(), 4, at);
        const TagFile f(b, "song.m4a");
        REQUIRE(f.h.file->model.tags.empty());
        int64_t id = 0;
        const Called c = call([&](ag4_error** e) { return ag4_add_tag(f.h.file, AG4_TAG_MP4_ILST, &id, e); });
        const bool room = std::string(now) == "free";
        CHECK(c.status == (room ? AG4_OK : AG4_UNSUPPORTED));
        CHECK(has(c.message, "another handler") == !room);
    }
    const TagFile f(input("front_room"), "song.m4a");
    const int64_t tag = list_of(f.h);
    CHECK(ag4_set_tag_field(f.h.file, tag, AG4_FIELD_BPM, "70000", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);   // a new tmpo has 2 bytes
    CHECK(ag4_set_tag_field(f.h.file, tag, AG4_FIELD_BPM, "120", nullptr) == AG4_OK);
    CHECK(ag4_set_item_text(f.h.file, tag, "tmpo", nullptr, nullptr, "70000", nullptr, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    REQUIRE(AG4_SUCCEEDED(save(f.h)));
    CHECK(ag4_set_item_text(f.h.file, list_of(f.h), "tmpo", nullptr, nullptr, "70000", nullptr, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);   // the width of the item in the file
    CHECK(ag4_set_tag_field(f.h.file, list_of(f.h), AG4_FIELD_BPM, "70000", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(ag4_set_item_text(f.h.file, list_of(f.h), "tmpo", nullptr, nullptr, "32767", nullptr, nullptr) == AG4_OK);
    CHECK(AG4_SUCCEEDED(save(f.h)));
}
