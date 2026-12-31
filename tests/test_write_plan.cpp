// SPDX-License-Identifier: LGPL-2.1-or-later
// M3 Task 4: the WritePlan and the MPEG planner.  The files are built with the MPEG and ID3v2 builders; the expected steps are the worked examples
// of the plan (docs/concept/AudioGenie4-Concept.md, Task 4), the offsets are computed from the builder sizes by hand.  The bytes
// of an Emit are compared with the serializers (whose layouts are checked against mutagen by tools/check/id3v2_write_selftest.py) and read back
// with the project's reader from the new file the plan describes.
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "core/enums.hpp"
#include "session/edit_set.hpp"
#include "support/write_checks.hpp"
#include "tags/fields.hpp"
#include "tags/id3v1_write.hpp"
#include "tags/id3v2_write.hpp"
#include "write/mpeg_plan.hpp"
#include "write/plan.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace ag4;
using namespace writecheck;

namespace {

constexpr uint64_t kTag = 4096;
constexpr uint64_t kAudio = 10000;
constexpr uint64_t kId3v1At = kTag + kAudio;   // 14096

// [ID3v2.3 tag 4096][audio 10000][ID3v1 128]: the file of the worked examples.
Bytes example_file() { return mb::cat({id3v2_tag(kTag), audio_10000(), id3v1_tag()}); }

EditSet title(const std::string& v) {
    EditSet e;
    e.set(Field::Title, v);
    return e;
}

// The options in the given order, then validate().  A MaxPadding below the default paddings of the other formats needs them lower too: they are set to 0
// when the list sets MaxPadding.
ConfigValues config_with(std::initializer_list<std::pair<int32_t, int64_t>> values) {
    ConfigValues c;
    for (const auto& [option, value] : values) {
        if (option == AG4_OPT_MAX_PADDING)
            for (const int32_t other : {AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) c.assign_int(other, 0);
        c.assign_int(option, value);
    }
    c.validate();
    return c;
}

WritePlan plan_of(const Mp3& f, const EditSet& e, const ConfigValues& c = ConfigValues()) {
    const MemorySource src = f.source();
    return plan_mpeg_save(f.model(), src, e, c);
}

Id3v2Built frames_of(const Mp3& f, const EditSet& e, uint8_t version = 3, Id3v2Encoding encoding = Id3v2Encoding::Utf16) {
    const MemorySource src = f.source();
    return build_id3v2_frames(f.model(), src, e, Id3v2WriteOptions{version, encoding, 4096});
}

const TagInstance* tag_of(const FileModel& m, TagType type) {
    for (const TagInstance& t : m.tags)
        if (t.type == type) return &t;
    return nullptr;
}

std::vector<std::string> values(const FileModel& m, TagType type, Field f) {
    const TagInstance* t = tag_of(m, type);
    return t ? field_values(*t, f) : std::vector<std::string>{};
}

bool mentions(const std::vector<std::string>& v, const std::string& what) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(what) != std::string::npos; });
}

void check_step(const Step& s, StepKind kind, uint64_t offset, uint64_t length, RangeKind range) {
    INFO(step_name(s.kind) << " [" << s.source.offset << "," << s.source.end() << ")");
    CHECK(s.kind == kind);
    CHECK(s.source.offset == offset);
    CHECK(s.source.length == length);
    CHECK(s.range == range);
}

bool same_steps(const WritePlan& a, const WritePlan& b) {
    if (a.steps.size() != b.steps.size() || a.old_size != b.old_size || a.warnings != b.warnings || a.infos != b.infos) return false;
    for (size_t i = 0; i < a.steps.size(); ++i) {
        const Step& x = a.steps[i];
        const Step& y = b.steps[i];
        if (x.kind != y.kind || x.source.offset != y.source.offset || x.source.length != y.source.length || x.range != y.range || x.bytes != y.bytes ||
            x.reason != y.reason)
            return false;
    }
    return true;
}

}  // namespace

// ---- the WritePlan helpers

TEST_CASE("WritePlan: new_size, changed_bytes and in_place_capable of hand-made plans", "[writeplan]") {
    WritePlan p;
    CHECK(p.mode == PlanMode::Rebuild);   // a plan made by hand is a rebuild unless it says otherwise
    p.old_size = 300;
    p.steps = {emit_step({0, 100}, RangeKind::Tag, Bytes(100)), copy_step({100, 150}, RangeKind::Audio), emit_step({250, 50}, RangeKind::Tag, Bytes(50))};
    CHECK(p.new_size() == 300);
    CHECK(p.changed_bytes() == 150);
    CHECK(p.in_place_capable());

    WritePlan grown = p;
    grown.steps[0].bytes.resize(101);   // a longer tag: the audio moves
    CHECK(grown.new_size() == 301);
    CHECK(grown.changed_bytes() == 151);
    CHECK_FALSE(grown.in_place_capable());

    WritePlan shrunk = p;
    shrunk.steps[2].bytes.resize(49);   // shorter at the end: nothing moves, but the length differs
    CHECK_FALSE(shrunk.in_place_capable());

    WritePlan inserted;
    inserted.old_size = 150;
    inserted.steps = {emit_step({0, 0}, RangeKind::Tag, Bytes(10)), copy_step({0, 150}, RangeKind::Audio)};
    CHECK(inserted.new_size() == 160);
    CHECK_FALSE(inserted.in_place_capable());

    WritePlan removed;
    removed.old_size = 300;
    removed.steps = {copy_step({0, 250}, RangeKind::Audio), removed_step({250, 50}, RangeKind::Tag, "SecondaryTagPolicy::Remove")};
    CHECK(removed.new_size() == 250);
    CHECK(removed.changed_bytes() == 0);
    CHECK_FALSE(removed.in_place_capable());

    WritePlan copies;
    copies.old_size = 300;
    copies.steps = {copy_step({0, 100}, RangeKind::Tag), copy_step({100, 200}, RangeKind::Audio)};
    CHECK(copies.in_place_capable());
    CHECK(copies.changed_bytes() == 0);
    copies.old_size = 301;   // the steps do not reach the end of the old file
    CHECK_FALSE(copies.in_place_capable());

    WritePlan swapped;   // the same lengths, but a Copy away from its offset
    swapped.old_size = 300;
    swapped.steps = {copy_step({100, 200}, RangeKind::Audio), copy_step({0, 100}, RangeKind::Tag)};
    CHECK(swapped.new_size() == 300);
    CHECK_FALSE(swapped.in_place_capable());

    WritePlan empty_removed;   // a Removed step of length 0 changes nothing
    empty_removed.old_size = 10;
    empty_removed.steps = {copy_step({0, 10}, RangeKind::Audio), removed_step({10, 0}, RangeKind::Tag, "x")};
    CHECK(empty_removed.in_place_capable());
}

// ---- the worked examples of the plan

TEST_CASE("a short new title: the tag in place, the audio copied, the ID3v1 tag in sync (worked example)", "[writeplan]") {
    const Mp3 f(example_file());
    REQUIRE(f.model().audio_ranges.ranges.size() == 1);
    REQUIRE(f.model().audio_ranges.ranges[0].offset == kTag);
    REQUIRE(f.model().audio_ranges.ranges[0].length == kAudio);
    const EditSet e = title("New");
    const WritePlan p = plan_of(f, e);
    INFO(describe(p));
    REQUIRE(p.steps.size() == 3);
    check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
    check_step(p.steps[1], StepKind::Copy, kTag, kAudio, RangeKind::Audio);
    check_step(p.steps[2], StepKind::Emit, kId3v1At, 128, RangeKind::Tag);
    CHECK(p.steps[0].bytes.size() == kTag);
    CHECK(p.steps[2].bytes.size() == 128);
    CHECK(p.in_place_capable());
    CHECK(p.new_size() == 14224);
    CHECK(p.old_size == 14224);
    CHECK(p.changed_bytes() == kTag + 128);
    CHECK(accounts_for_every_byte(p));
    CHECK(audio_copied(p, f.model()));

    // the bytes are those of the serializers: the frames in the old total size, the ID3v1 tag from its old bytes
    CHECK(p.steps[0].bytes == finish_id3v2_tag(frames_of(f, e), kTag));
    const TagInstance* v1 = tag_of(f.model(), TagType::Id3v1);
    REQUIRE(v1 != nullptr);
    const Bytes v1_expected = [&] {
        const std::array<std::byte, 128> a = build_id3v1(*v1, slice(f.bytes(), kId3v1At, 128), e, TextFallback::Windows1252).bytes;
        return Bytes(a.begin(), a.end());
    }();
    CHECK(p.steps[2].bytes == v1_expected);
    CHECK(slice(p.steps[2].bytes, 3, 30) == mb::cat({mb::text("New"), mb::zeros(27)}));   // by hand: the title slot
    CHECK(slice(p.steps[2].bytes, 33, 95) == slice(f.bytes(), kId3v1At + 33, 95));        // the rest unchanged

    // the new file, read with the project's reader
    const Bytes out = apply_plan(p, f.bytes());
    REQUIRE(out.size() == 14224);
    CHECK(slice(out, kTag, kAudio) == slice(f.bytes(), kTag, kAudio));
    const Mp3 n(out);
    CHECK(values(n.model(), TagType::Id3v2_3, Field::Title) == std::vector<std::string>{"New"});
    CHECK(values(n.model(), TagType::Id3v2_3, Field::Artist) == std::vector<std::string>{"Old artist"});
    CHECK(values(n.model(), TagType::Id3v1, Field::Title) == std::vector<std::string>{"New"});
    CHECK(values(n.model(), TagType::Id3v1, Field::Artist) == std::vector<std::string>{"Old artist"});
    CHECK(tag_of(n.model(), TagType::Id3v2_3)->range.length == kTag);
    CHECK(p.warnings.empty());
    CHECK(p.infos.empty());
}

TEST_CASE("a title of 5000 bytes: a rebuild with a tag of 10 + frames + PaddingId3v2 bytes (worked example)", "[writeplan]") {
    const Mp3 f(example_file());
    const std::string big(5000, 'x');
    const EditSet e = title(big);
    const WritePlan p = plan_of(f, e);
    INFO(describe(p));
    const Id3v2Built built = frames_of(f, e);
    REQUIRE(p.steps.size() == 3);
    check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
    CHECK(p.steps[0].bytes.size() == 10 + built.frames.size() + 4096);
    CHECK(p.steps[0].bytes == finish_id3v2_tag(built, 10 + built.frames.size() + 4096));
    check_step(p.steps[1], StepKind::Copy, kTag, kAudio, RangeKind::Audio);
    check_step(p.steps[2], StepKind::Emit, kId3v1At, 128, RangeKind::Tag);
    CHECK_FALSE(p.in_place_capable());
    CHECK(p.new_size() == 10 + built.frames.size() + 4096 + kAudio + 128);
    CHECK(mentions(p.warnings, "ID3v1 Title"));   // cut to 30 bytes: the warning of the ID3v1 serializer reaches the plan
    const Mp3 n(apply_plan(p, f.bytes()));
    CHECK(values(n.model(), TagType::Id3v2_3, Field::Title) == std::vector<std::string>{big});
    CHECK(values(n.model(), TagType::Id3v1, Field::Title) == std::vector<std::string>{std::string(30, 'x')});
}

TEST_CASE("a file without an ID3v2 tag: a new tag is inserted at offset 0 with PaddingId3v2 bytes of padding (worked example)", "[writeplan]") {
    const Mp3 f(mb::cat({audio_10000(), id3v1_tag()}));
    const EditSet e = title("New");
    const WritePlan p = plan_of(f, e);
    INFO(describe(p));
    const Id3v2Built built = frames_of(f, e);
    REQUIRE(p.steps.size() == 3);
    check_step(p.steps[0], StepKind::Emit, 0, 0, RangeKind::Tag);
    CHECK(p.steps[0].bytes == finish_id3v2_tag(built, 10 + built.frames.size() + 4096));
    CHECK(std::all_of(p.steps[0].bytes.end() - 4096, p.steps[0].bytes.end(), [](std::byte b) { return b == std::byte{0}; }));
    check_step(p.steps[1], StepKind::Copy, 0, kAudio, RangeKind::Audio);
    check_step(p.steps[2], StepKind::Emit, kAudio, 128, RangeKind::Tag);
    CHECK_FALSE(p.in_place_capable());
    CHECK(accounts_for_every_byte(p));
    const Mp3 n(apply_plan(p, f.bytes()));
    CHECK(values(n.model(), TagType::Id3v2_3, Field::Title) == std::vector<std::string>{"New"});
    CHECK(values(n.model(), TagType::Id3v1, Field::Title) == std::vector<std::string>{"New"});
}

TEST_CASE("a new tag takes the configured version and encoding", "[writeplan]") {
    const Mp3 f(audio_10000());
    const EditSet e = title("New");
    const WritePlan p = plan_of(f, e, config_with({{AG4_OPT_ID3V2_VERSION, 4}, {AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8}, {AG4_OPT_PADDING_ID3V2, 100}}));
    INFO(describe(p));
    REQUIRE(p.steps.size() == 2);
    const Id3v2Built built = frames_of(f, e, 4, Id3v2Encoding::Utf8);
    CHECK(p.steps[0].bytes == finish_id3v2_tag(built, 10 + built.frames.size() + 100));
    CHECK(p.steps[0].bytes[3] == std::byte{4});
    const Mp3 n(apply_plan(p, f.bytes()));
    CHECK(values(n.model(), TagType::Id3v2_4, Field::Title) == std::vector<std::string>{"New"});
}

TEST_CASE("SecondaryTagPolicy::Remove removes the ID3v1 tag, Leave copies it (worked example)", "[writeplan]") {
    const Mp3 f(example_file());
    {
        const WritePlan p = plan_of(f, title("New"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE}}));
        INFO(describe(p));
        REQUIRE(p.steps.size() == 3);
        check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
        check_step(p.steps[2], StepKind::Removed, kId3v1At, 128, RangeKind::Tag);
        CHECK(p.steps[2].reason == "SecondaryTagPolicy::Remove");
        CHECK(p.steps[2].bytes.empty());
        CHECK_FALSE(p.in_place_capable());
        CHECK(p.new_size() == kId3v1At);
        CHECK(accounts_for_every_byte(p));
        const Mp3 n(apply_plan(p, f.bytes()));
        CHECK(tag_of(n.model(), TagType::Id3v1) == nullptr);
        CHECK(values(n.model(), TagType::Id3v2_3, Field::Title) == std::vector<std::string>{"New"});
    }
    {
        const WritePlan p = plan_of(f, title("New"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE}}));
        INFO(describe(p));
        REQUIRE(p.steps.size() == 3);
        check_step(p.steps[2], StepKind::Copy, kId3v1At, 128, RangeKind::Tag);
        CHECK(p.in_place_capable());
        CHECK(p.changed_bytes() == kTag);
        const Mp3 n(apply_plan(p, f.bytes()));
        CHECK(values(n.model(), TagType::Id3v1, Field::Title) == std::vector<std::string>{"Old title"});
    }
}

TEST_CASE("an edit of a field that ID3v1 does not have copies the ID3v1 tag", "[writeplan]") {
    const Mp3 f(example_file());
    EditSet e;
    e.set(Field::Composer, "Someone");
    const WritePlan p = plan_of(f, e);
    INFO(describe(p));
    REQUIRE(p.steps.size() == 3);
    check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
    check_step(p.steps[2], StepKind::Copy, kId3v1At, 128, RangeKind::Tag);
    CHECK(p.changed_bytes() == kTag);
    for (const Field f2 : {Field::Artist, Field::Album, Field::Year, Field::Comment, Field::Track, Field::Genre}) {
        EditSet one;
        one.set(f2, f2 == Field::Year ? "2001" : (f2 == Field::Track ? "4" : (f2 == Field::Genre ? "Jazz" : "v")));
        const WritePlan q = plan_of(f, one);
        INFO(describe(q));
        REQUIRE(q.steps.size() == 3);
        CHECK(q.steps[2].kind == StepKind::Emit);
    }
}

TEST_CASE("an APE tag at the end stays a Copy with an information (worked example)", "[writeplan]") {
    const Bytes ape = ape_tag("Title", "Ape title");
    {
        const Mp3 f(mb::cat({id3v2_tag(kTag), audio_10000(), ape}));
        REQUIRE(tag_of(f.model(), TagType::Ape2) != nullptr);
        const WritePlan p = plan_of(f, title("New"));
        INFO(describe(p));
        REQUIRE(p.steps.size() == 3);
        check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
        check_step(p.steps[1], StepKind::Copy, kTag, kAudio, RangeKind::Audio);
        check_step(p.steps[2], StepKind::Copy, kId3v1At, ape.size(), RangeKind::Tag);
        CHECK(mentions(p.infos, "the APE tag was not changed"));
        CHECK(p.in_place_capable());
    }
    {   // APE in front of an ID3v1 tag: the APE tag copied, the ID3v1 tag in sync
        const Mp3 f(mb::cat({id3v2_tag(kTag), audio_10000(), ape, id3v1_tag()}));
        const WritePlan p = plan_of(f, title("New"));
        INFO(describe(p));
        REQUIRE(p.steps.size() == 4);
        check_step(p.steps[2], StepKind::Copy, kId3v1At, ape.size(), RangeKind::Tag);
        check_step(p.steps[3], StepKind::Emit, kId3v1At + ape.size(), 128, RangeKind::Tag);
        CHECK(mentions(p.infos, "the APE tag was not changed"));
        // Remove removes the ID3v1 tag only: the APE tag stays in this slice
        const WritePlan r = plan_of(f, title("New"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE}}));
        INFO(describe(r));
        REQUIRE(r.steps.size() == 4);
        check_step(r.steps[2], StepKind::Copy, kId3v1At, ape.size(), RangeKind::Tag);
        check_step(r.steps[3], StepKind::Removed, kId3v1At + ape.size(), 128, RangeKind::Tag);
        CHECK(mentions(r.infos, "the APE tag was not changed"));
    }
}

TEST_CASE("a Lyrics3 tag in front of the ID3v1 tag stays a Copy with an information", "[writeplan]") {
    const Bytes lyrics = mb::cat({mb::text("LYRICSBEGIN"), mb::text("LYR00005Hello"), mb::text("000024LYRICS200")});
    const Mp3 f(mb::cat({id3v2_tag(kTag), audio_10000(), lyrics, id3v1_tag()}));
    const WritePlan p = plan_of(f, title("New"));
    INFO(describe(p));
    REQUIRE(p.steps.size() == 4);
    check_step(p.steps[2], StepKind::Copy, kId3v1At, lyrics.size(), RangeKind::Tag);
    check_step(p.steps[3], StepKind::Emit, kId3v1At + lyrics.size(), 128, RangeKind::Tag);
    CHECK(mentions(p.infos, "Lyrics3"));
    CHECK(p.warnings.empty());
    // Remove: the ID3v1 tag goes, the Lyrics3 tag stays and is named in a warning (players look for it in front of an ID3v1 tag)
    const WritePlan r = plan_of(f, title("New"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE}}));
    INFO(describe(r));
    REQUIRE(r.steps.size() == 4);
    check_step(r.steps[2], StepKind::Copy, kId3v1At, lyrics.size(), RangeKind::Tag);
    CHECK(r.steps[3].kind == StepKind::Removed);
    CHECK(mentions(r.warnings, "Lyrics3"));
}

TEST_CASE("a shrinking tag whose padding would exceed MaxPadding becomes a rebuild with the configured padding (worked example)", "[writeplan]") {
    const Mp3 f(example_file());
    const EditSet e = title("New");
    const Id3v2Built built = frames_of(f, e);
    const uint64_t min = id3v2_min_size(built);
    const uint64_t leftover = kTag - min;
    {
        const WritePlan p = plan_of(f, e, config_with({{AG4_OPT_PADDING_ID3V2, 500}, {AG4_OPT_MAX_PADDING, 1000}}));
        INFO(describe(p));
        REQUIRE(p.steps.size() == 3);
        check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
        CHECK(p.steps[0].bytes == finish_id3v2_tag(built, min + 500));
        CHECK_FALSE(p.in_place_capable());
        CHECK(p.new_size() == min + 500 + kAudio + 128);
    }
    {   // the boundary: exactly MaxPadding of padding left stays in place, one byte more is a rebuild
        const WritePlan p = plan_of(f, e, config_with({{AG4_OPT_PADDING_ID3V2, 0}, {AG4_OPT_MAX_PADDING, static_cast<int64_t>(leftover)}}));
        INFO(describe(p));
        CHECK(p.in_place_capable());
        CHECK(p.steps[0].bytes.size() == kTag);
        const WritePlan q = plan_of(f, e, config_with({{AG4_OPT_PADDING_ID3V2, 0}, {AG4_OPT_MAX_PADDING, static_cast<int64_t>(leftover - 1)}}));
        INFO(describe(q));
        CHECK_FALSE(q.in_place_capable());
        CHECK(q.steps[0].bytes == finish_id3v2_tag(built, min));
    }
}

TEST_CASE("a tag that grows by exactly its padding still fits; one byte more is a rebuild", "[writeplan]") {
    const Mp3 f(example_file());
    // a title whose frames fill the 4096 bytes exactly: TIT2 in UTF-16 = 10 + 1 + 2 + 2n bytes, TPE1 "Old artist" = 21 bytes
    const uint64_t n = (kTag - 10 - 21 - 13) / 2;   // 4052 / 2 = 2026 characters
    const EditSet exact = title(std::string(n, 'a'));
    REQUIRE(id3v2_min_size(frames_of(f, exact)) == kTag);
    const WritePlan p = plan_of(f, exact);
    INFO(describe(p));
    CHECK(p.in_place_capable());
    CHECK(p.steps[0].bytes.size() == kTag);
    const EditSet over = title(std::string(n + 1, 'a'));
    const WritePlan q = plan_of(f, over);
    CHECK_FALSE(q.in_place_capable());
    CHECK(q.steps[0].bytes.size() == kTag + 2 + 4096);
}

// ---- the strategies

TEST_CASE("WriteStrategy: AlwaysRebuild forces the rebuild form, InPlaceOnly refuses what only a rebuild can do", "[writeplan]") {
    const Mp3 f(example_file());
    const EditSet e = title("New");
    const Id3v2Built built = frames_of(f, e);
    {
        const WritePlan p = plan_of(f, e, config_with({{AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}}));
        INFO(describe(p));
        REQUIRE(p.steps.size() == 3);
        CHECK(p.steps[0].bytes == finish_id3v2_tag(built, id3v2_min_size(built) + 4096));
        CHECK_FALSE(p.in_place_capable());
    }
    {
        const WritePlan p = plan_of(f, e, config_with({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}}));
        CHECK(p.in_place_capable());
        CHECK(p.steps[0].bytes.size() == kTag);
    }
    std::string message;
    CHECK(status_of([&] { plan_of(f, title(std::string(5000, 'x')), config_with({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}})); }, &message) == AG4_UNSUPPORTED);
    CHECK(message.find("in place") != std::string::npos);
    CHECK(message.find("the old one has 4096") != std::string::npos);   // the message names the sizes
    CHECK(status_of([&] {
              plan_of(f, e, config_with({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}, {AG4_OPT_PADDING_ID3V2, 0}, {AG4_OPT_MAX_PADDING, 100}}));
          }) == AG4_UNSUPPORTED);   // too much padding left
    CHECK(status_of([&] {
              plan_of(f, e, config_with({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}, {AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE}}));
          }) == AG4_UNSUPPORTED);   // removing the ID3v1 tag shortens the file
    const Mp3 untagged(audio_10000());
    CHECK(status_of([&] { plan_of(untagged, e, config_with({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}})); }, &message) == AG4_UNSUPPORTED);
    CHECK(message.find("new ID3v2 tag") != std::string::npos);
    CHECK_FALSE(plan_of(untagged, e, config_with({{AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}})).in_place_capable());
}

TEST_CASE("an empty EditSet: every step is a Copy, whatever the configuration", "[writeplan]") {
    const Mp3 f(mb::cat({id3v2_tag(kTag), audio_10000(), ape_tag("Title", "x"), id3v1_tag()}));
    for (const ConfigValues& c : {ConfigValues(), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE}}),
                                  config_with({{AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}}), config_with({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}})}) {
        const WritePlan p = plan_of(f, EditSet{}, c);
        INFO(describe(p));
        CHECK(all_copies(p));
        CHECK(p.changed_bytes() == 0);
        CHECK(p.in_place_capable());
        CHECK(p.new_size() == f.bytes().size());
        CHECK(accounts_for_every_byte(p));
        CHECK(apply_plan(p, f.bytes()) == f.bytes());
        REQUIRE(p.steps.size() == 4);
        CHECK(p.steps[0].range == RangeKind::Tag);
        CHECK(p.steps[1].range == RangeKind::Audio);
        CHECK(p.steps[2].range == RangeKind::Tag);
        CHECK(p.steps[3].range == RangeKind::Tag);
        CHECK(p.infos.empty());
        CHECK(p.mode == (c.get_int(AG4_OPT_WRITE) == AG4_WRITE_ALWAYS_REBUILD ? PlanMode::Rebuild : PlanMode::InPlace));
    }
}

// ---- what lies between the tags and the audio

TEST_CASE("junk between the tag and the audio is copied byte for byte", "[writeplan]") {
    const Bytes junk = mb::junk(300, 5);
    const Mp3 f(mb::cat({id3v2_tag(kTag), junk, audio_10000(), id3v1_tag()}));
    REQUIRE(f.model().audio_ranges.ranges.at(0).offset == kTag + 300);
    const WritePlan p = plan_of(f, title("New"));
    INFO(describe(p));
    REQUIRE(p.steps.size() == 4);
    check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
    check_step(p.steps[1], StepKind::Copy, kTag, 300, RangeKind::Opaque);
    check_step(p.steps[2], StepKind::Copy, kTag + 300, kAudio, RangeKind::Audio);
    check_step(p.steps[3], StepKind::Emit, kId3v1At + 300, 128, RangeKind::Tag);
    CHECK(p.in_place_capable());
    const Bytes out = apply_plan(p, f.bytes());
    CHECK(slice(out, kTag, 300 + kAudio) == slice(f.bytes(), kTag, 300 + kAudio));
    // a rebuild moves the junk with the audio
    const WritePlan q = plan_of(f, title(std::string(5000, 'x')));
    const Bytes moved = apply_plan(q, f.bytes());
    const uint64_t at = q.steps[0].bytes.size();
    CHECK(slice(moved, at, 300 + kAudio) == slice(f.bytes(), kTag, 300 + kAudio));
}

TEST_CASE("the header frame (Info) is copied as container metadata", "[writeplan]") {
    mb::FrameSpec s;
    s.sample_rate = 48000;
    mb::XingSpec x;
    x.info = true;
    x.frames = 26;
    x.bytes = static_cast<uint32_t>(kAudio + 384);
    const Bytes info = mb::xing_frame(s, x);
    REQUIRE(info.size() == 384);
    const Mp3 f(mb::cat({id3v2_tag(kTag), info, audio_10000()}));
    const WritePlan p = plan_of(f, title("New"));
    INFO(describe(p));
    REQUIRE(p.steps.size() == 3);
    check_step(p.steps[1], StepKind::Copy, kTag, 384, RangeKind::ContainerMeta);
    check_step(p.steps[2], StepKind::Copy, kTag + 384, kAudio, RangeKind::Audio);
    CHECK(audio_copied(p, f.model()));
}

TEST_CASE("an ID3v1 tag behind an APE tag is part of what the model calls audio: the plan does not touch it", "[writeplan]") {
    const Bytes ape = ape_tag("Title", "Ape title");
    const Mp3 f(mb::cat({id3v2_tag(kTag), audio_10000(), id3v1_tag(), ape}));
    REQUIRE(tag_of(f.model(), TagType::Id3v1) == nullptr);
    const WritePlan p = plan_of(f, title("New"));
    INFO(describe(p));
    CHECK(p.steps.at(0).kind == StepKind::Emit);
    for (size_t i = 1; i < p.steps.size(); ++i) CHECK(p.steps[i].kind == StepKind::Copy);
    CHECK(accounts_for_every_byte(p));
    CHECK(audio_copied(p, f.model()));
    CHECK(p.in_place_capable());
    const Bytes out = apply_plan(p, f.bytes());
    CHECK(slice(out, kTag, out.size() - kTag) == slice(f.bytes(), kTag, f.bytes().size() - kTag));
}

TEST_CASE("an ID3v2 tag behind the primary one is copied unchanged", "[writeplan]") {
    const Bytes second = id3v2_tag(200, "Second", "Second artist");
    const Mp3 f(mb::cat({id3v2_tag(kTag), second, audio_10000()}));
    REQUIRE(f.model().tags.size() == 2);
    const WritePlan p = plan_of(f, title("New"));
    INFO(describe(p));
    REQUIRE(p.steps.size() == 3);
    check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
    check_step(p.steps[1], StepKind::Copy, kTag, 200, RangeKind::Tag);
    check_step(p.steps[2], StepKind::Copy, kTag + 200, kAudio, RangeKind::Audio);
    CHECK(mentions(p.infos, "ID3v2"));
    const Mp3 n(apply_plan(p, f.bytes()));
    REQUIRE(n.model().tags.size() == 2);
    CHECK(field_values(n.model().tags[0], Field::Title) == std::vector<std::string>{"New"});
    CHECK(field_values(n.model().tags[1], Field::Title) == std::vector<std::string>{"Second"});
}

TEST_CASE("the warnings of the ID3v2 serializer reach the plan", "[writeplan]") {
    Bytes body = ib::frame("TIT2", mb::cat({ib::b({0}), mb::text("Old")}), 0, 3);
    ib::put(body, ib::frame("ZZZZ", ib::b({1, 2, 3}), 0x8000, 3));   // unknown, with "tag alter preservation": discarded with a warning
    const Mp3 f(mb::cat({ib::tag_bytes(3, 0, body, 200), audio_10000()}));
    const WritePlan p = plan_of(f, title("New"));
    INFO(describe(p));
    CHECK(mentions(p.warnings, "ZZZZ"));
}

// ---- the enhanced ID3v1 tag (TAG+)

TEST_CASE("TAG+: the 227 bytes are copied, a stale continuation is zeroed with an information", "[writeplan]") {
    const Bytes plus = tag_plus("Title continuation", "Artist continuation", "Album continuation");
    const Mp3 f(mb::cat({id3v2_tag(kTag), audio_10000(), plus, id3v1_tag("Old title padded to thirty byt", "Old artist", 3)}));
    const TagInstance* v1 = tag_of(f.model(), TagType::Id3v1);
    REQUIRE(v1 != nullptr);
    REQUIRE(v1->range.offset == kId3v1At);
    REQUIRE(v1->range.length == 355);
    const uint64_t o = kId3v1At;
    {   // a short title: the TAG+ bytes stay (the reader joins the continuation only to a title of 30 bytes)
        const EditSet e = title("New");
        const WritePlan p = plan_of(f, e);
        INFO(describe(p));
        REQUIRE(p.steps.size() == 4);
        check_step(p.steps[2], StepKind::Copy, o, 227, RangeKind::Tag);
        check_step(p.steps[3], StepKind::Emit, o + 227, 128, RangeKind::Tag);
        const std::array<std::byte, 128> expected = build_id3v1(*v1, slice(f.bytes(), o, 355), e, TextFallback::Windows1252).bytes;
        CHECK(p.steps[3].bytes == Bytes(expected.begin(), expected.end()));
        CHECK(p.in_place_capable());
        CHECK(p.infos.empty());
    }
    {   // a title of 30 bytes: its continuation (bytes 4 to 63 of TAG+) is zeroed
        const std::string t30(30, 't');
        const WritePlan p = plan_of(f, title(t30));
        INFO(describe(p));
        REQUIRE(p.steps.size() == 6);
        check_step(p.steps[2], StepKind::Copy, o, 4, RangeKind::Tag);
        check_step(p.steps[3], StepKind::Emit, o + 4, 60, RangeKind::Tag);
        CHECK(p.steps[3].bytes == mb::zeros(60));
        check_step(p.steps[4], StepKind::Copy, o + 64, 163, RangeKind::Tag);
        check_step(p.steps[5], StepKind::Emit, o + 227, 128, RangeKind::Tag);
        CHECK(p.in_place_capable());
        CHECK(mentions(p.infos, "TITLE"));
        const Mp3 n(apply_plan(p, f.bytes()));
        CHECK(values(n.model(), TagType::Id3v1, Field::Title) == std::vector<std::string>{t30});
        CHECK(values(n.model(), TagType::Id3v1, Field::Artist) == std::vector<std::string>{"Old artist"});   // not full: no continuation
    }
    {   // all three: three Emits side by side, the rest of TAG+ copied
        EditSet e;
        e.set(Field::Artist, std::string(30, 'a'));
        e.set(Field::Title, std::string(30, 't'));
        e.set(Field::Album, std::string(30, 'b'));
        const WritePlan p = plan_of(f, e);
        INFO(describe(p));
        REQUIRE(p.steps.size() == 8);
        check_step(p.steps[2], StepKind::Copy, o, 4, RangeKind::Tag);
        check_step(p.steps[3], StepKind::Emit, o + 4, 60, RangeKind::Tag);
        check_step(p.steps[4], StepKind::Emit, o + 64, 60, RangeKind::Tag);
        check_step(p.steps[5], StepKind::Emit, o + 124, 60, RangeKind::Tag);
        check_step(p.steps[6], StepKind::Copy, o + 184, 43, RangeKind::Tag);
        check_step(p.steps[7], StepKind::Emit, o + 227, 128, RangeKind::Tag);
        CHECK(mentions(p.infos, "TITLE"));
        CHECK(mentions(p.infos, "ARTIST"));
        CHECK(mentions(p.infos, "ALBUM"));
        CHECK(p.in_place_capable());
        CHECK(accounts_for_every_byte(p));
        const Bytes out = apply_plan(p, f.bytes());
        CHECK(slice(out, o + 184, 43) == slice(f.bytes(), o + 184, 43));
        CHECK(slice(out, o, 4) == mb::text("TAG+"));
    }
    {   // only the album: the copy before it reaches to byte 124
        EditSet e;
        e.set(Field::Album, std::string(30, 'b'));
        const WritePlan p = plan_of(f, e);
        INFO(describe(p));
        REQUIRE(p.steps.size() == 6);
        check_step(p.steps[2], StepKind::Copy, o, 124, RangeKind::Tag);
        check_step(p.steps[3], StepKind::Emit, o + 124, 60, RangeKind::Tag);
        check_step(p.steps[4], StepKind::Copy, o + 184, 43, RangeKind::Tag);
    }
    {   // only the artist
        EditSet e;
        e.set(Field::Artist, std::string(30, 'a'));
        const WritePlan p = plan_of(f, e);
        INFO(describe(p));
        REQUIRE(p.steps.size() == 6);
        check_step(p.steps[2], StepKind::Copy, o, 64, RangeKind::Tag);
        check_step(p.steps[3], StepKind::Emit, o + 64, 60, RangeKind::Tag);
        check_step(p.steps[4], StepKind::Copy, o + 124, 103, RangeKind::Tag);
    }
    {   // Remove takes the whole enhanced tag; an edit without an ID3v1 field copies it whole
        const WritePlan r = plan_of(f, title("New"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE}}));
        REQUIRE(r.steps.size() == 3);
        check_step(r.steps[2], StepKind::Removed, o, 355, RangeKind::Tag);
        EditSet e;
        e.set(Field::Composer, "c");
        const WritePlan c = plan_of(f, e);
        REQUIRE(c.steps.size() == 3);
        check_step(c.steps[2], StepKind::Copy, o, 355, RangeKind::Tag);
    }
}

// ---- refusals and determinism

TEST_CASE("a damaged primary tag is Unsupported, and no plan is made", "[writeplan]") {
    Bytes body = ib::frame("TIT2", mb::cat({ib::b({0}), mb::text("a")}), 0, 3);
    ib::put(body, ib::b({'T', 'I', 'T', '2', 0, 0, 1, 0, 0, 0, 0, 'a', 'b'}));   // a frame of 256 bytes in a tag that ends after two
    const Mp3 f(mb::cat({ib::tag_bytes(3, 0, body), audio_10000(), id3v1_tag()}));
    REQUIRE(f.model().tags.at(0).damaged);
    std::string message;
    CHECK(status_of([&] { plan_of(f, title("x")); }, &message) == AG4_UNSUPPORTED);
    CHECK(message.find("damaged") != std::string::npos);
    CHECK(status_of([&] { plan_of(f, title("x"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE}})); }) == AG4_UNSUPPORTED);
}

// The roundtrip over real files: frames followed by filler text where the padding belongs ("MP3ext V3.3.19(unicode) ").
TEST_CASE("a tag with filler text behind its frames gets a plan, with a warning; the filler is not copied", "[writeplan]") {
    Bytes body = ib::frame("TIT2", mb::cat({ib::b({0}), mb::text("a")}), 0, 3);
    ib::put(body, mb::text("MP3ext V3.3.19(unicode) MP3ext V3.3.19(unicode) "));
    const Mp3 f(mb::cat({ib::tag_bytes(3, 0, body), audio_10000(), id3v1_tag()}));
    REQUIRE(f.model().tags.at(0).damaged);
    const WritePlan plan = plan_of(f, title("x"));
    bool warned = false;
    for (const std::string& w : plan.warnings) warned = warned || w.find("were dropped") != std::string::npos;
    CHECK(warned);
    const Bytes now = apply_plan(plan, f.bytes());
    const Mp3 g(now);
    CHECK_FALSE(g.model().tags.at(0).damaged);
    CHECK(values(g.model(), TagType::Id3v2_3, Field::Title) == std::vector<std::string>{"x"});
    const Bytes filler = mb::text("MP3ext");
    CHECK(std::search(now.begin(), now.end(), filler.begin(), filler.end()) == now.end());
}

TEST_CASE("a model that does not describe the source is Internal", "[writeplan]") {
    const Mp3 f(example_file());
    const Bytes shorter = slice(f.bytes(), 0, f.bytes().size() - 1);
    const MemorySource src(shorter);
    std::string message;
    CHECK(status_of([&] { plan_mpeg_save(f.model(), src, title("x"), ConfigValues()); }, &message) == AG4_INTERNAL);
    CHECK(message.find("the source has 14223") != std::string::npos);
    FileModel gap = f.model();
    gap.layout.children.erase(gap.layout.children.begin() + 1);   // the audio leaf is missing
    const MemorySource full = f.source();
    CHECK(status_of([&] { plan_mpeg_save(gap, full, title("x"), ConfigValues()); }) == AG4_INTERNAL);
}

TEST_CASE("the plan is deterministic: the same input twice gives the same steps", "[writeplan]") {
    const Mp3 f(mb::cat({id3v2_tag(kTag), mb::junk(50, 3), audio_10000(), ape_tag("A", "b"), tag_plus("c", "", ""), id3v1_tag()}));
    EditSet e;
    e.set(Field::Title, std::string(30, 'q'));
    e.set(Field::Comment, "Comment");
    const WritePlan a = plan_of(f, e);
    const WritePlan b = plan_of(f, e);
    INFO(describe(a));
    CHECK(same_steps(a, b));
    CHECK(a.mode == b.mode);
    CHECK(accounts_for_every_byte(a));
    CHECK(audio_copied(a, f.model()));
}

// ---- the mode: the planner's decision (fix round 1)

TEST_CASE("mode: Auto with a fitting tag is InPlace, Auto with a removed ID3v1 tag is a Rebuild", "[writeplan]") {
    const Mp3 f(example_file());
    const WritePlan p = plan_of(f, title("New"));
    CHECK(p.in_place_capable());
    CHECK(p.mode == PlanMode::InPlace);
    // the ID3v2 tag keeps its size, but the Removed step shortens the file
    const WritePlan r = plan_of(f, title("New"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE}}));
    INFO(describe(r));
    CHECK(r.steps.at(0).bytes.size() == kTag);
    CHECK_FALSE(r.in_place_capable());
    CHECK(r.mode == PlanMode::Rebuild);
    CHECK(plan_of(f, title(std::string(5000, 'x'))).mode == PlanMode::Rebuild);   // a growing tag
    const Mp3 untagged(audio_10000());
    CHECK(plan_of(untagged, title("New")).mode == PlanMode::Rebuild);              // a new tag
}

TEST_CASE("mode: AlwaysRebuild stays a Rebuild when its new tag has the old size by chance", "[writeplan]") {
    const Mp3 f(example_file());
    const EditSet e = title("New");
    const uint64_t min = id3v2_min_size(frames_of(f, e));
    const int64_t coincident = static_cast<int64_t>(kTag - min);   // 10 + frames + PaddingId3v2 == 4096
    const WritePlan p = plan_of(f, e, config_with({{AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}, {AG4_OPT_PADDING_ID3V2, coincident}}));
    INFO(describe(p));
    REQUIRE(p.steps.size() == 3);
    CHECK(p.steps[0].bytes.size() == kTag);
    CHECK(p.in_place_capable());   // structurally the layout of the old file
    CHECK(p.mode == PlanMode::Rebuild);
    const WritePlan a = plan_of(f, e, config_with({{AG4_OPT_PADDING_ID3V2, coincident}}));   // the same with Auto: in place
    CHECK(a.mode == PlanMode::InPlace);
    CHECK(same_steps(a, p));
}

TEST_CASE("mode: InPlaceOnly gives InPlace or throws", "[writeplan]") {
    const Mp3 f(example_file());
    const ConfigValues only = config_with({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}});
    for (const char* t : {"New", "", "A somewhat longer title than before"}) {
        const WritePlan p = plan_of(f, title(t), only);
        CHECK(p.mode == PlanMode::InPlace);
        CHECK(p.in_place_capable());
    }
    CHECK(status_of([&] { plan_of(f, title(std::string(5000, 'x')), only); }) == AG4_UNSUPPORTED);
}

// ---- more layouts (fix round 1)

TEST_CASE("an empty file: the new tag is the whole new file", "[writeplan]") {
    FileModel m;
    m.format.container = Container::MpegAudio;
    m.layout.name = "file";
    const Bytes none;
    const MemorySource src(none);
    const WritePlan p = plan_mpeg_save(m, src, title("New"), ConfigValues());
    INFO(describe(p));
    REQUIRE(p.steps.size() == 1);
    check_step(p.steps[0], StepKind::Emit, 0, 0, RangeKind::Tag);
    CHECK(p.old_size == 0);
    CHECK(p.new_size() == p.steps[0].bytes.size());
    CHECK(p.steps[0].bytes.size() > 4096);
    CHECK(p.mode == PlanMode::Rebuild);
    CHECK(accounts_for_every_byte(p));
}

TEST_CASE("a file of only a tag: the tag is rewritten in place", "[writeplan]") {
    const Mp3 f(mb::cat({id3v2_tag(kTag), audio_10000()}));
    FileModel m = f.model();   // the same model without the audio
    m.layout.range.length = kTag;
    m.layout.children.resize(1);
    m.audio_ranges.ranges.clear();
    const Bytes tag_only = slice(f.bytes(), 0, kTag);
    const MemorySource src(tag_only);
    const WritePlan p = plan_mpeg_save(m, src, title("New"), ConfigValues());
    INFO(describe(p));
    REQUIRE(p.steps.size() == 1);
    check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
    CHECK(p.mode == PlanMode::InPlace);
}

TEST_CASE("removing the last fields leaves an empty tag in place", "[writeplan]") {
    const Mp3 f(example_file());
    EditSet e;
    e.remove(Field::Title);
    e.remove(Field::Artist);
    const WritePlan p = plan_of(f, e);
    INFO(describe(p));
    REQUIRE(p.steps.size() == 3);
    check_step(p.steps[0], StepKind::Emit, 0, kTag, RangeKind::Tag);
    CHECK(p.steps[0].bytes == finish_id3v2_tag(frames_of(f, e), kTag));
    CHECK(std::all_of(p.steps[0].bytes.begin() + 10, p.steps[0].bytes.end(), [](std::byte b) { return b == std::byte{0}; }));
    CHECK(p.mode == PlanMode::InPlace);
    const Mp3 n(apply_plan(p, f.bytes()));
    const TagInstance* t = tag_of(n.model(), TagType::Id3v2_3);
    REQUIRE(t != nullptr);
    CHECK(t->items.empty());
    CHECK(t->range.length == kTag);
}

TEST_CASE("a v2.4 tag with a footer is replaced in place without the footer", "[writeplan]") {
    Bytes body = ib::frame("TIT2", mb::cat({ib::b({3}), mb::text("Old")}), 0, 4);
    ib::put(body, ib::frame("TPE1", mb::cat({ib::b({3}), mb::text(std::string(400, 'a'))}), 0, 4));
    Bytes footer = mb::text("3DI");
    ib::put(footer, ib::b({4, 0, 0x10}));
    ib::put(footer, ib::synchsafe(static_cast<uint32_t>(body.size())));
    const Bytes tag = ib::tag_bytes(4, 0x10, body, 0, footer);
    const Mp3 f(mb::cat({tag, audio_10000()}));
    REQUIRE(tag_of(f.model(), TagType::Id3v2_4) != nullptr);
    REQUIRE(tag_of(f.model(), TagType::Id3v2_4)->range.length == tag.size());
    const EditSet e = title("New");
    const WritePlan p = plan_of(f, e);
    INFO(describe(p));
    REQUIRE(p.steps.size() == 2);
    check_step(p.steps[0], StepKind::Emit, 0, tag.size(), RangeKind::Tag);
    CHECK(p.steps[0].bytes == finish_id3v2_tag(frames_of(f, e), tag.size()));
    CHECK(p.steps[0].bytes[5] == std::byte{0});   // no footer flag
    CHECK(p.mode == PlanMode::InPlace);
    const Mp3 n(apply_plan(p, f.bytes()));
    CHECK(values(n.model(), TagType::Id3v2_4, Field::Title) == std::vector<std::string>{"New"});
    CHECK(tag_of(n.model(), TagType::Id3v2_4)->range.length == tag.size());
}

TEST_CASE("an APE tag at the start, then the ID3v2 tag: the APE tag is copied, the ID3v2 tag replaced where it lies", "[writeplan]") {
    Bytes items;
    put_le32(items, 3);
    put_le32(items, 0);
    mb::append(items, mb::text("Title"));
    items.push_back(std::byte{0});
    mb::append(items, mb::text("Ape"));
    auto fixed = [&](uint32_t flags) {
        Bytes b = mb::text("APETAGEX");
        put_le32(b, 2000);
        put_le32(b, static_cast<uint32_t>(items.size() + 32));
        put_le32(b, 1);
        put_le32(b, flags);
        b.resize(b.size() + 8, std::byte{0});
        return b;
    };
    const Bytes ape = mb::cat({fixed(0xA0000000u), items, fixed(0x80000000u)});
    const Mp3 f(mb::cat({ape, id3v2_tag(kTag), audio_10000()}));
    REQUIRE(f.model().tags.size() == 2);
    const WritePlan p = plan_of(f, title("New"));
    INFO(describe(p));
    REQUIRE(p.steps.size() == 3);
    check_step(p.steps[0], StepKind::Copy, 0, ape.size(), RangeKind::Tag);
    check_step(p.steps[1], StepKind::Emit, ape.size(), kTag, RangeKind::Tag);
    check_step(p.steps[2], StepKind::Copy, ape.size() + kTag, kAudio, RangeKind::Audio);
    CHECK(mentions(p.infos, "the APE tag was not changed"));
    CHECK(p.mode == PlanMode::InPlace);
    const Mp3 n(apply_plan(p, f.bytes()));
    CHECK(values(n.model(), TagType::Id3v2_3, Field::Title) == std::vector<std::string>{"New"});
}
