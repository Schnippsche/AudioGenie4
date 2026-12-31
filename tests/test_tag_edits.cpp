// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 6, task 6a.1 (plan 2026-11-14-set-field-as-client.md): the journal of TagEdits (P1), the batch type of the resolver (P2) and the codecs that do not
// take it yet, and the route of a save by container (P9).
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "session/file.hpp"
#include "session/tag_edits.hpp"
#include "support/flac_builder.hpp"
#include "support/flac_write_checks.hpp"
#include "support/picture_checks.hpp"
#include "support/tempdir.hpp"
#include "support/write_checks.hpp"
#include "tags/aiff_text_write.hpp"
#include "tags/ape_write.hpp"
#include "tags/id3v2_write.hpp"
#include "tags/riff_info_write.hpp"
#include "tags/vorbis_comment_write.hpp"
#include "write/flac_tag_plan.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/resolve_fields.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <variant>
#include <vector>

using namespace ag4;

namespace {

ResolvedBatch batch_of(Field f, const std::string& v) {
    ResolvedBatch b;
    b.edits.set(f, v);
    b.taken = b.edits;
    return b;
}

std::vector<FieldEdit> edits_of(const EditSet& e) { return e.edits(); }

bool same(const EditSet& a, const EditSet& b) {
    if (a.edits().size() != b.edits().size()) return false;
    for (size_t i = 0; i < a.edits().size(); ++i)
        if (a.edits()[i].field != b.edits()[i].field || a.edits()[i].value != b.edits()[i].value) return false;
    return true;
}

}  // namespace

TEST_CASE("tag edits journal: field calls alone are one segment, in the order of the first edit, a later value replacing the earlier", "[tag-edits][set-field]") {
    TagEdits t;
    CHECK(t.empty());
    t.set_field(Field::Title, "a");
    t.set_field(Field::Artist, "b");
    t.remove_field(Field::Album);
    t.set_field(Field::Title, "c");
    CHECK(!t.empty());
    CHECK(!t.has_per_tag());
    REQUIRE(t.segments().size() == 1);
    EditSet expected;
    expected.set(Field::Title, "a");
    expected.set(Field::Artist, "b");
    expected.remove(Field::Album);
    expected.set(Field::Title, "c");
    CHECK(same(t.segments()[0].edits, expected));
    CHECK(t.segments()[0].seq > 0);
}

TEST_CASE("tag edits journal: a change per tag closes the segment; the sequence numbers grow over both and stay parallel to the changes", "[tag-edits][set-field]") {
    TagEdits t;
    t.set_field(Field::Title, "a");
    t.append(7, FieldEdit{Field::Artist, std::string("x")});
    t.set_field(Field::Title, "b");
    t.set_field(Field::Album, "c");
    t.append(7, FieldEdit{Field::Artist, std::string("y")});
    t.append(8, ItemChange{});
    REQUIRE(t.segments().size() == 2);
    CHECK(t.has_per_tag());
    const TagEdit* e = t.find(7);
    REQUIRE(e);
    REQUIRE(e->seqs.size() == e->changes.size());
    REQUIRE(e->seqs.size() == 2);
    CHECK(t.segments()[0].seq < e->seqs[0]);
    CHECK(e->seqs[0] < t.segments()[1].seq);
    CHECK(t.segments()[1].seq < e->seqs[1]);
    CHECK(e->seqs[1] < t.find(8)->seqs.at(0));
    CHECK(edits_of(t.segments()[1].edits).size() == 2);   // Title b and Album c: one run of field calls
}

TEST_CASE("tag edits journal: add_tag, remove_tag and a withdrawn picture close the segment; remove_tag clears the sequence numbers with the changes", "[tag-edits][set-field]") {
    TagEdits t;
    t.set_field(Field::Title, "a");
    t.add_new(100, TagType::VorbisComment);
    t.set_field(Field::Title, "b");
    CHECK(t.segments().size() == 2);
    t.append(5, FieldEdit{Field::Title, std::string("x")});
    t.remove_tag(5);
    CHECK(t.find(5)->changes.empty());
    CHECK(t.find(5)->seqs.empty());
    t.set_field(Field::Title, "c");
    CHECK(t.segments().size() == 3);
    ItemChange add;
    add.op = ItemOp::AddPicture;
    add.target = 300;
    t.append(6, add);
    t.set_field(Field::Album, "d");
    CHECK(t.segments().size() == 4);
    REQUIRE(t.withdraw_picture(300));
    t.set_field(Field::Album, "e");
    CHECK(t.segments().size() == 5);
}

TEST_CASE("tag edits journal: clear empties the segments and the changes; empty() counts both", "[tag-edits][set-field]") {
    TagEdits t;
    t.set_field(Field::Title, "a");
    t.clear();
    CHECK(t.empty());
    CHECK(t.segments().empty());
    t.append(3, FieldEdit{Field::Title, std::string("x")});
    CHECK(!t.empty());
    t.clear();
    CHECK(t.empty());
    t.set_field(Field::Title, "a");   // after clear the next field call opens a segment
    CHECK(t.segments().size() == 1);
}

// ---- every codec takes a batch of the resolver: never a silent drop or a loop that does not end
TEST_CASE("tag edits: every codec takes a batch of the resolver", "[tag-edits][set-field]") {
    const std::vector<std::byte> none;
    const MemorySource src(none);
    const std::vector<TagChange> changes{batch_of(Field::Title, "x")};
    // ID3v2 takes one since 6b (tests/test_id3v2_write.cpp, [set-field]), INFO since 6c (tests/test_riff_info_write.cpp, [set-field]), the AIFF text since 6d
    // (tests/test_aiff_text_write.cpp, [set-field]), the APE tag since 7a (tests/test_ape_write.cpp)
    CHECK(writecheck::status_of([&] { (void)build_id3v2_changes(nullptr, src, changes, Id3v2WriteOptions{}); }) == AG4_OK);
    CHECK(writecheck::status_of([&] { (void)build_ape_changes(nullptr, src, changes, Limits{}); }) == AG4_OK);
    CHECK(writecheck::status_of([&] { (void)build_riff_info_changes(nullptr, src, changes, Encoding::Latin1, true, ChunkOrder::Little, Limits{}); }) == AG4_OK);
    CHECK(writecheck::status_of([&] { (void)build_aiff_text_changes(nullptr, {}, src, changes, 0, Limits{}); }) == AG4_OK);
    // behind a run of field edits and an item change too: the batch is reached, not skipped
    std::vector<TagChange> mixed;
    mixed.emplace_back(FieldEdit{Field::Artist, std::string("y")});
    mixed.emplace_back(batch_of(Field::Title, "x"));
    CHECK(build_ape_changes(nullptr, src, mixed, Limits{}).count == 2);
}

TEST_CASE("tag edits: the Vorbis comment takes a batch of the resolver with the field path's rules, between changes per tag (6a.3)", "[tag-edits][set-field]") {
    namespace fbl = testsupport::flacb;
    const std::vector<std::byte> bytes = flacwrite::flac_stream({fbl::vorbis_comment("ref", {"TITLE", "YEAR=1999", "DATE=2000", "TRACKNUMBER=3/9"}), fbl::padding(100)});
    const flacwrite::Flac f(bytes);
    const MemorySource src = f.source();
    const TagInstance* tag = f.vorbis_tag();
    REQUIRE(tag);
    EditSet e;
    e.set(Field::Title, "t");
    e.set(Field::Year, "1998");
    e.set(Field::Date, "2001");
    e.set(Field::TrackTotal, "12");
    ResolvedBatch b;
    b.edits = e;
    b.taken = e;
    Limits none;
    none.max_items_per_tag = UINT32_MAX;
    none.max_tag_size = UINT64_MAX;
    // alone: the bytes and the messages of the field path's entry point
    const VorbisCommentBuilt field_path = build_vorbis_comment(tag, src, e);
    const VorbisCommentBuilt batch = build_vorbis_comment_changes(tag, src, {b}, none);
    CHECK(batch.body == field_path.body);
    CHECK(batch.infos == field_path.infos);
    CHECK(batch.warnings == field_path.warnings);
    // between two runs of per-tag field edits, which it does not merge: the per-tag Year after it is the later call (D1)
    std::vector<TagChange> changes;
    changes.emplace_back(FieldEdit{Field::Artist, std::string("x")});
    changes.emplace_back(b);
    changes.emplace_back(FieldEdit{Field::Year, std::string("1977")});
    const VorbisCommentBuilt mixed = build_vorbis_comment_changes(tag, src, changes, none);
    const flacwrite::Flac written(flacwrite::flac_stream({fbl::block(4, mixed.body), fbl::padding(100)}));
    std::vector<std::string> fields;
    for (const Item& i : written.vorbis_tag()->items)
        if (!i.key.empty()) fields.push_back(i.key + "=" + (i.texts.empty() ? std::string() : i.texts.front()));
    CHECK(fields == std::vector<std::string>{"TITLE=t", "DATE=1977", "TRACKNUMBER=3", "ARTIST=x", "TRACKTOTAL=12"});
}

TEST_CASE("tag edits: a batch of the resolver in the changes of an ID3v1 tag is the field path's sync in the MPEG planner: cut with a warning (6b)", "[tag-edits][set-field]") {
    const writecheck::Mp3 f(writecheck::mb::cat({writecheck::audio_10000(), writecheck::id3v1_tag("V1 title", "V1 artist")}));
    uint64_t v1 = 0;
    for (const TagInstance& t : f.model().tags)
        if (t.type == TagType::Id3v1) v1 = t.id;
    REQUIRE(v1 != 0);
    TagEdits e;
    e.append(v1, batch_of(Field::Title, std::string(31, 'x')));   // a batch the resolver would place (the caller never stores one)
    const MemorySource src = f.source();
    const WritePlan plan = plan_mpeg_tags(f.model(), src, e, ConfigValues());
    CHECK(plan.warnings == std::vector<std::string>{"ID3v1 Title: the value was cut to 30 bytes"});
    // a change per tag of the same value is refused (rule 2)
    TagEdits per_tag;
    per_tag.append(v1, FieldEdit{Field::Title, std::string(31, 'x')});
    CHECK(writecheck::status_of([&] { (void)plan_mpeg_tags(f.model(), src, per_tag, ConfigValues()); }) == AG4_VALUE_NOT_REPRESENTABLE);
}

// ---- through the C API: the journal is the bridge between the calls and the resolver
namespace {

struct Opened {
    testsupport::TempDir dir;
    std::filesystem::path local;
    std::string path;
    ag4_file* file = nullptr;
    Opened(const std::vector<std::byte>& bytes, const char* name) : local(dir.path() / name), path(testsupport::utf8(local)) {
        testsupport::write_file(local, bytes);
        REQUIRE(ag4_open(path.c_str(), nullptr, &file, nullptr) == AG4_OK);
    }
    Opened(const Opened&) = delete;
    Opened& operator=(const Opened&) = delete;
    ~Opened() { ag4_close(file); }
};

std::vector<std::byte> flac_file() {
    namespace fbl = testsupport::flacb;
    return flacwrite::flac_stream({fbl::vorbis_comment("ref", {"TITLE=Old", "ALBUM=Keep"}), fbl::padding(300)});
}

}  // namespace

TEST_CASE("tag edits through the API: any sequence of field calls alone is one segment that holds the last change of each field, in the order of the first", "[tag-edits][set-field]") {
    Opened o(flac_file(), "song.flac");
    REQUIRE(ag4_set_field(o.file, AG4_FIELD_TITLE, "a", nullptr) == AG4_OK);
    REQUIRE(ag4_remove_field(o.file, AG4_FIELD_ALBUM, nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(o.file, AG4_FIELD_YEAR, "1999", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(o.file, AG4_FIELD_TITLE, "b", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(o.file, AG4_FIELD_DATE, "2001-02-03", nullptr) == AG4_OK);
    CHECK(ag4_set_field(o.file, AG4_FIELD_TITLE, "\xff", nullptr) == AG4_INVALID_ARGUMENT);   // refused: not kept
    REQUIRE(o.file->tag_edits.segments().size() == 1);
    EditSet expected;
    expected.set(Field::Title, "b");
    expected.remove(Field::Album);
    expected.set(Field::Year, "1999");
    expected.set(Field::Date, "2001-02-03");
    CHECK(same(o.file->tag_edits.segments()[0].edits, expected));
    CHECK(!o.file->tag_edits.has_per_tag());
    REQUIRE(ag4_discard_changes(o.file, nullptr) == AG4_OK);
    CHECK(o.file->tag_edits.empty());
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(o.file, &changed) == AG4_OK);
    CHECK(changed == 0);
}

TEST_CASE("tag edits through the API: a field-only set on each container reaches its field path, and a second field call is not refused (P9)", "[tag-edits][set-field]") {
    namespace wc = writecheck;
    struct Case {
        const char* name;
        std::vector<std::byte> bytes;
    };
    const std::vector<Case> cases = {
        {"song.mp3", wc::mb::cat({wc::id3v2_tag(1024, "Old", "Artist"), wc::audio_10000()})},
        {"song.flac", flac_file()},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        Opened o(c.bytes, c.name);
        REQUIRE(ag4_set_field(o.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
        REQUIRE(ag4_set_field(o.file, AG4_FIELD_ARTIST, "Who", nullptr) == AG4_OK);
        ag4_save_report report{};
        report.struct_size = sizeof report;
        REQUIRE(ag4_save_changes(o.file, nullptr, &report, nullptr) == AG4_OK);
        CHECK(report.strategy != AG4_SAVE_NONE);
        CHECK(o.file->tag_edits.empty());
        ag4_file* back = nullptr;
        REQUIRE(ag4_open(o.path.c_str(), nullptr, &back, nullptr) == AG4_OK);
        char buf[64] = {};
        int32_t needed = 0;
        CHECK(ag4_get_field(back, AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) == AG4_OK);
        CHECK(std::string(buf) == "New");
        ag4_close(back);
    }
}

TEST_CASE("tag edits through the API: a set of general fields alone is not held against MaxPicturesPerFile of the save (P15 counts sets per tag only)", "[tag-edits][set-field]") {
    namespace fbl = testsupport::flacb;
    const std::vector<std::byte> bytes = flacwrite::flac_stream({fbl::vorbis_comment("ref", {"TITLE=Old"}), pictest::flac_picture_block(3, "a", "rgb.png"),
                                                                 pictest::flac_picture_block(4, "b", "rgb.png"), fbl::padding(300)});
    Opened o(bytes, "song.flac");
    REQUIRE(ag4_set_field(o.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    // two pictures in the file, the save's limit 1: as before step 6 no planner refuses it (that would be AG4_LIMIT_EXCEEDED); the analysis of the written file
    // under the save's limits does, and the file is as it was
    CHECK(pictest::save_with_picture_limit(o.file, 1) == AG4_VERIFICATION_FAILED);
    CHECK(testsupport::read_file(o.local) == bytes);
}

// ---- 6b: the resolver of MPEG audio
TEST_CASE("resolve_mpeg: the copy of a caller's entry the resolver writes into holds no image: it points to the caller's bytes", "[tag-edits][set-field][mpeg]") {
    const writecheck::Mp3 f(writecheck::mb::cat({writecheck::id3v2_tag(1024, "Old", "Artist"), writecheck::audio_10000()}));
    uint64_t v2 = 0;
    for (const TagInstance& t : f.model().tags)
        if (t.type == TagType::Id3v2_3) v2 = t.id;
    REQUIRE(v2 != 0);
    TagEdits caller;
    ItemChange picture;
    picture.op = ItemOp::AddPicture;
    picture.target = 1000;
    picture.key = "APIC";
    picture.bytes = pictest::image("rgb.png");
    picture.picture.type = PictureType::FrontCover;
    picture.picture.mime = "image/png";
    picture.picture.format = ImageFormat::Png;
    caller.append(v2, picture);
    caller.set_field(Field::Title, "New");
    const MemorySource src = f.source();
    const ResolvedEdits r = resolve_mpeg(f.model(), src, caller, ConfigValues());
    const TagEdit* own = r.find(v2);
    REQUIRE(own != caller.find(v2));   // the resolver's entry
    REQUIRE(own->changes.size() == 2);
    const ItemChange& copy = std::get<ItemChange>(own->changes[0]);
    const ItemChange& original = std::get<ItemChange>(caller.find(v2)->changes[0]);
    CHECK(copy.bytes.empty());
    CHECK(copy.shared_bytes == &original.bytes);
    CHECK(&bytes_of(copy) == &original.bytes);
    CHECK(std::holds_alternative<ResolvedBatch>(own->changes[1]));
    CHECK(own->seqs == std::vector<uint64_t>{1, 2});
    // the plan writes the picture from the caller's bytes
    const WritePlan plan = plan_mpeg_tags(f.model(), src, r, ConfigValues());
    const std::vector<std::byte> image = pictest::image("rgb.png");
    bool found = false;
    for (const Step& s : plan.steps)
        found = found || (s.kind == StepKind::Emit && std::search(s.bytes.begin(), s.bytes.end(), image.begin(), image.end()) != s.bytes.end());
    CHECK(found);
}

TEST_CASE("resolve_mpeg: the copy of a caller's entry holds no payload of ag4_set_item_bytes either: it points to the caller's bytes (6e)", "[tag-edits][set-field][mpeg]") {
    const writecheck::Mp3 f(writecheck::mb::cat({writecheck::id3v2_tag(1024, "Old", "Artist"), writecheck::audio_10000()}));
    uint64_t v2 = 0;
    for (const TagInstance& t : f.model().tags)
        if (t.type == TagType::Id3v2_3) v2 = t.id;
    REQUIRE(v2 != 0);
    TagEdits caller;
    ItemChange set;
    set.op = ItemOp::SetBytes;
    set.target = 1000;
    set.key = "PRIV";
    set.description = "owner";
    for (const char c : std::string("owner\0payload of the caller", 27)) set.bytes.push_back(static_cast<std::byte>(c));
    caller.append(v2, set);
    caller.set_field(Field::Title, "New");
    const MemorySource src = f.source();
    const ResolvedEdits r = resolve_mpeg(f.model(), src, caller, ConfigValues());
    const TagEdit* own = r.find(v2);
    REQUIRE(own != caller.find(v2));
    REQUIRE(own->changes.size() == 2);
    const ItemChange& copy = std::get<ItemChange>(own->changes[0]);
    const ItemChange& original = std::get<ItemChange>(caller.find(v2)->changes[0]);
    CHECK(copy.bytes.empty());
    CHECK(copy.shared_bytes == &original.bytes);
    // the plan writes the frame from the caller's bytes
    const WritePlan plan = plan_mpeg_tags(f.model(), src, r, ConfigValues());
    bool found = false;
    for (const Step& s : plan.steps)
        found = found || (s.kind == StepKind::Emit && std::search(s.bytes.begin(), s.bytes.end(), set.bytes.begin(), set.bytes.end()) != s.bytes.end());
    CHECK(found);
}

// ---- review I1: a picture added and removed again in one set "simply does not happen" (ag4.h, ag4_remove_picture)
namespace {

ItemChange withdrawn_png(uint64_t id, const char* key) {
    ItemChange c;
    c.op = ItemOp::AddPicture;
    c.target = id;
    c.key = key;
    c.picture.type = PictureType::FrontCover;
    c.picture.mime = "image/png";
    c.picture.format = ImageFormat::Png;
    c.withdrawn = true;   // as TagEdits::withdraw_picture leaves it (P3)
    return c;
}

}  // namespace

TEST_CASE("only_withdrawn: an entry of a tag of the model whose every change is a withdrawn AddPicture", "[tag-edits][set-field]") {
    TagEdit e{7, TagType::None, false, {}, {}, {}};
    CHECK(only_withdrawn(e));
    e.changes.emplace_back(withdrawn_png(1000, "APIC"));
    CHECK(only_withdrawn(e));
    TagEdit live = e;
    std::get<ItemChange>(live.changes[0]).withdrawn = false;
    CHECK_FALSE(only_withdrawn(live));
    TagEdit field = e;
    field.changes.emplace_back(FieldEdit{Field::Title, std::string("x")});
    CHECK_FALSE(only_withdrawn(field));
    TagEdit fresh = e;
    fresh.new_type = TagType::Id3v2_3;
    CHECK_FALSE(only_withdrawn(fresh));
    TagEdit removed = e;
    removed.removed = true;
    CHECK_FALSE(only_withdrawn(removed));
}

TEST_CASE("resolve_mpeg: an entry of an added picture removed again is no entry in a set of general fields (review I1), and stays one in a set per tag alone", "[tag-edits][set-field][mpeg]") {
    const writecheck::Mp3 f(writecheck::mb::cat({writecheck::id3v2_tag(1024, "Old", "Artist"), writecheck::audio_10000()}));
    uint64_t v2 = 0;
    for (const TagInstance& t : f.model().tags)
        if (t.type == TagType::Id3v2_3) v2 = t.id;
    REQUIRE(v2 != 0);
    const MemorySource src = f.source();
    TagEdits caller;
    caller.append(v2, withdrawn_png(1000, "APIC"));
    {   // calls per tag alone: the entry is there, as before (P20)
        const ResolvedEdits r = resolve_mpeg(f.model(), src, caller, ConfigValues());
        CHECK(r.per_tag());
        CHECK(r.find(v2) == caller.find(v2));
    }
    caller.remove_field(Field::Title);
    const ResolvedEdits r = resolve_mpeg(f.model(), src, caller, ConfigValues());
    CHECK_FALSE(r.per_tag());   // a set of general fields alone
    CHECK(r.caller_entry(v2) == nullptr);
    const TagEdit* own = r.find(v2);
    REQUIRE(own != nullptr);
    REQUIRE(own != caller.find(v2));
    REQUIRE(own->changes.size() == 1);   // the batch alone, no tombstone
    CHECK(std::holds_alternative<ResolvedBatch>(own->changes[0]));
    CHECK(r.seam(*own));   // the field path's rules: the emptied tag stays as padding, in place
    CHECK(r.tags().size() == 1);
    const WritePlan plan = plan_mpeg_tags(f.model(), src, r, ConfigValues());
    CHECK(plan.mode == PlanMode::InPlace);
    CHECK(plan.infos.empty());
}

TEST_CASE("resolve_flac: an entry of an added picture removed again is no entry in a set of general fields (review I1), and stays one in a set per tag alone", "[tag-edits][set-field][flac]") {
    namespace fbl = testsupport::flacb;
    const flacwrite::Flac f(flacwrite::flac_stream({fbl::vorbis_comment("ref", {"TITLE=Old"}), pictest::flac_picture_block(3, "a", "rgb.png"), fbl::padding(300)}));
    uint64_t run = 0;
    for (const TagInstance& t : f.model().tags)
        if (t.type == TagType::FlacPictures) run = t.id;
    REQUIRE(run != 0);
    REQUIRE(f.vorbis_tag() != nullptr);
    const uint64_t comment = f.vorbis_tag()->id;
    const MemorySource src = f.source();
    TagEdits caller;
    caller.append(run, withdrawn_png(1000, "PICTURE"));
    {
        const ResolvedEdits r = resolve_flac(f.model(), src, caller, ConfigValues());
        CHECK(r.per_tag());
        CHECK(r.find(run) == caller.find(run));
    }
    caller.set_field(Field::Title, "New");
    const ResolvedEdits r = resolve_flac(f.model(), src, caller, ConfigValues());
    CHECK_FALSE(r.per_tag());   // a set of general fields alone: the field path's checks and mode (P8)
    CHECK(r.find(run) == nullptr);
    CHECK(r.caller_entry(run) == nullptr);
    const TagEdit* own = r.find(comment);
    REQUIRE(own != nullptr);
    CHECK(r.seam(*own));
    CHECK(r.tags().size() == 1);
}
