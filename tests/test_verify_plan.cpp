// SPDX-License-Identifier: LGPL-2.1-or-later
// M3 Task 5: the plan verifier.  Valid plans of the MPEG planner pass; every kind of wrong plan is made by hand from a valid one and must fail with its
// status and a key word of its message; a property test mutates valid plans at random and compares the verdict with an oracle written here
// independently (a per-byte table of who owns each byte of the original after the steps), not with the verifier's own walk.
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "core/enums.hpp"
#include "core/limits.hpp"
#include "session/edit_set.hpp"
#include "support/write_checks.hpp"
#include "write/mpeg_plan.hpp"
#include "write/plan.hpp"
#include "write/verify_plan.hpp"

#include <cstdint>
#include <iostream>
#include <random>
#include <string>
#include <vector>

using namespace ag4;
using namespace writecheck;

namespace {

constexpr uint64_t kTag = 4096;
constexpr uint64_t kAudio = 10000;

Bytes example_file() { return mb::cat({id3v2_tag(kTag), audio_10000(), id3v1_tag()}); }

EditSet title(const std::string& v) {
    EditSet e;
    e.set(Field::Title, v);
    return e;
}

ConfigValues remove_secondary() {
    ConfigValues c;
    c.assign_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    c.validate();
    return c;
}

AudioRanges exact_audio(const FileModel& m) {
    AudioRanges a = m.audio_ranges;
    a.exact = true;
    return a;
}

WritePlan plan_of(const Mp3& f, const EditSet& e, const ConfigValues& c = ConfigValues()) {
    const MemorySource src = f.source();
    return plan_mpeg_save(f.model(), src, e, c);
}

// What verify_plan said: AG4_OK, or the status of its Failure (and its message).
ag4_status verdict(const WritePlan& p, const AudioRanges& audio, std::string* message = nullptr, const Limits& limits = Limits()) {
    return status_of([&] { verify_plan(p, FileModel(), audio, limits); }, message);
}

void expect_rejected(const WritePlan& p, const AudioRanges& audio, ag4_status status, const std::string& word, const Limits& limits = Limits()) {
    INFO(describe(p));
    std::string message;
    CHECK(verdict(p, audio, &message, limits) == status);
    INFO("message: " << message);
    bool found = false;   // `word` may name alternatives separated by "|"
    for (size_t from = 0, bar = 0; !found && from <= word.size(); from = bar + 1) {
        bar = word.find('|', from);
        if (bar == std::string::npos) bar = word.size();
        found = message.find(word.substr(from, bar - from)) != std::string::npos;
    }
    CHECK(found);
}

// The example: [tag 4096][audio 10000][ID3v1 128], a new title in place: Emit, Copy(Audio), Emit.
struct Example {
    Mp3 f{example_file()};
    AudioRanges audio = exact_audio(f.model());
    WritePlan plan = plan_of(f, title("New"));
};

}  // namespace

// ---- valid plans

TEST_CASE("verify_plan: the plans of the MPEG planner pass", "[verifyplan]") {
    const Bytes junk = mb::junk(300, 5);
    const Bytes ape = ape_tag("Title", "Ape title");
    const std::string big(5000, 'x');
    struct Case {
        const char* name;
        Bytes file;
        EditSet edits;
        ConfigValues config;
    };
    std::vector<Case> cases;
    cases.push_back({"in place", example_file(), title("New"), ConfigValues()});
    cases.push_back({"growing tag", example_file(), title(big), ConfigValues()});
    cases.push_back({"removed ID3v1", example_file(), title("New"), remove_secondary()});
    cases.push_back({"no tag", mb::cat({audio_10000(), id3v1_tag()}), title("New"), ConfigValues()});
    cases.push_back({"junk", mb::cat({id3v2_tag(kTag), junk, audio_10000(), id3v1_tag()}), title("New"), ConfigValues()});
    cases.push_back({"ape and v1", mb::cat({id3v2_tag(kTag), audio_10000(), ape, id3v1_tag()}), title("New"), ConfigValues()});
    cases.push_back({"TAG+", mb::cat({id3v2_tag(kTag), audio_10000(), tag_plus("a", "b", "c"), id3v1_tag(std::string(30, 't'))}),
                     title(std::string(30, 't')), ConfigValues()});
    cases.push_back({"nothing to do", example_file(), EditSet{}, ConfigValues()});
    for (const Case& c : cases) {
        INFO(c.name);
        const Mp3 f(c.file);
        const WritePlan p = plan_of(f, c.edits, c.config);
        INFO(describe(p));
        std::string message;
        CHECK(verdict(p, exact_audio(f.model()), &message) == AG4_OK);
        CHECK(message.empty());
    }
}

TEST_CASE("verify_plan: an empty file and an empty plan", "[verifyplan]") {
    FileModel m;
    m.format.container = Container::MpegAudio;
    m.layout.name = "file";
    const Bytes none;
    const MemorySource src(none);
    const WritePlan p = plan_mpeg_save(m, src, title("New"), ConfigValues());
    AudioRanges audio;
    audio.exact = true;
    CHECK(verdict(p, audio) == AG4_OK);
    WritePlan empty;
    CHECK(verdict(empty, audio) == AG4_OK);
}

TEST_CASE("verify_plan: insertions at the border of the audio are fine, inside it are not", "[verifyplan]") {
    Example x;
    WritePlan at_start = x.plan;   // between the tag Emit and the audio Copy
    at_start.steps.insert(at_start.steps.begin() + 1, emit_step({kTag, 0}, RangeKind::Opaque, Bytes(7)));
    at_start.mode = PlanMode::Rebuild;
    CHECK(verdict(at_start, x.audio) == AG4_OK);
    WritePlan at_end = x.plan;   // between the audio Copy and the ID3v1 Emit
    at_end.steps.insert(at_end.steps.begin() + 2, emit_step({kTag + kAudio, 0}, RangeKind::Opaque, Bytes(7)));
    at_end.mode = PlanMode::Rebuild;
    CHECK(verdict(at_end, x.audio) == AG4_OK);

    WritePlan inside = x.plan;   // the audio Copy split at 100 bytes with an Emit between the halves
    inside.mode = PlanMode::Rebuild;
    inside.steps[1] = copy_step({kTag, 100}, RangeKind::Audio);
    inside.steps.insert(inside.steps.begin() + 2, emit_step({kTag + 100, 0}, RangeKind::Opaque, Bytes(7)));
    inside.steps.insert(inside.steps.begin() + 3, copy_step({kTag + 100, kAudio - 100}, RangeKind::Audio));
    expect_rejected(inside, x.audio, AG4_INTERNAL, "inside an audio range");
    for (const uint64_t at : {kTag + 1, kTag + kAudio - 1}) {   // one byte inside either border
        WritePlan q = x.plan;
        q.mode = PlanMode::Rebuild;
        q.steps[1] = copy_step({kTag, at - kTag}, RangeKind::Audio);
        q.steps.insert(q.steps.begin() + 2, emit_step({at, 0}, RangeKind::Opaque, Bytes(7)));
        q.steps.insert(q.steps.begin() + 3, copy_step({at, kTag + kAudio - at}, RangeKind::Audio));
        expect_rejected(q, x.audio, AG4_INTERNAL, "inside an audio range");
    }

    WritePlan split_only = x.plan;   // the same split without the insertion is the same bytes
    split_only.mode = PlanMode::Rebuild;
    split_only.steps[1] = copy_step({kTag, 100}, RangeKind::Audio);
    split_only.steps.insert(split_only.steps.begin() + 2, copy_step({kTag + 100, kAudio - 100}, RangeKind::Audio));
    CHECK(verdict(split_only, x.audio) == AG4_OK);
}

TEST_CASE("verify_plan: touching audio ranges are one stream: no insertion between them", "[verifyplan]") {
    AudioRanges audio;
    audio.exact = true;
    audio.ranges = {{100, 100}, {200, 100}};
    WritePlan p;
    p.old_size = 400;
    p.steps = {emit_step({0, 100}, RangeKind::Tag, Bytes(100)), copy_step({100, 100}, RangeKind::Audio), copy_step({200, 100}, RangeKind::Audio),
               emit_step({300, 100}, RangeKind::Tag, Bytes(100))};
    CHECK(verdict(p, audio) == AG4_OK);
    p.steps.insert(p.steps.begin() + 2, emit_step({200, 0}, RangeKind::Opaque, Bytes(3)));
    p.mode = PlanMode::Rebuild;
    expect_rejected(p, audio, AG4_INTERNAL, "inside an audio range");
    // one byte between the ranges: an insertion behind that byte is between two separate ranges
    audio.ranges = {{100, 100}, {201, 99}};
    p.steps = {emit_step({0, 100}, RangeKind::Tag, Bytes(100)), copy_step({100, 100}, RangeKind::Audio), copy_step({200, 1}, RangeKind::Opaque),
               emit_step({201, 0}, RangeKind::Opaque, Bytes(3)), copy_step({201, 99}, RangeKind::Audio), emit_step({300, 100}, RangeKind::Tag, Bytes(100))};
    CHECK(verdict(p, audio) == AG4_OK);
}

TEST_CASE("verify_plan: one Copy may span several audio ranges, what lies between them may change, the audio may move", "[verifyplan]") {
    // [Emit 0..100][audio 100..200][junk 200..300][audio 300..400][tail 400..500]
    AudioRanges audio;
    audio.exact = true;
    audio.ranges = {{100, 100}, {300, 100}};
    WritePlan p;
    p.old_size = 500;
    p.steps = {emit_step({0, 100}, RangeKind::Tag, Bytes(100)), copy_step({100, 300}, RangeKind::Audio), emit_step({400, 100}, RangeKind::Tag, Bytes(100))};
    CHECK(verdict(p, audio) == AG4_OK);
    // the junk between the ranges replaced by something shorter, the tag grown: the audio moves, the distance changes
    WritePlan q;
    q.old_size = 500;
    q.steps = {emit_step({0, 100}, RangeKind::Tag, Bytes(1000)),     copy_step({100, 100}, RangeKind::Audio),
               emit_step({200, 100}, RangeKind::Opaque, Bytes(3)),   copy_step({300, 100}, RangeKind::Audio),
               removed_step({400, 100}, RangeKind::Trailing, "tail dropped")};
    CHECK(verdict(q, audio) == AG4_OK);
    // the junk between the ranges removed
    q.steps[2] = removed_step({200, 100}, RangeKind::Opaque, "junk dropped");
    CHECK(verdict(q, audio) == AG4_OK);
    // the second range touched
    q.steps[3] = emit_step({300, 100}, RangeKind::Opaque, Bytes(100));
    expect_rejected(q, audio, AG4_INTERNAL, "audio range");
}

// ---- the audio argument

TEST_CASE("verify_plan: the audio ranges must be exact, sorted (or in sample order) and inside the file", "[verifyplan]") {
    Example x;
    AudioRanges estimated = x.audio;
    estimated.exact = false;
    expect_rejected(x.plan, estimated, AG4_INTERNAL, "exact audio ranges");
    AudioRanges mp4 = x.audio;
    mp4.in_sample_order = true;
    mp4.ranges = {{kTag + 5000, 5000}, {kTag, 4000}};   // MP4: the order of the samples, which need not ascend
    CHECK(verdict(x.plan, mp4) == AG4_OK);
    mp4.ranges = {{kTag + 5000, 5000}, {kTag - 1, 4000}};   // one byte of the tag, which the plan emits
    expect_rejected(x.plan, mp4, AG4_INTERNAL, "touches the audio");
    mp4.ranges = {{kTag + 5000, 5000}, {kTag, 5001}};
    expect_rejected(x.plan, mp4, AG4_INTERNAL, "not sorted and disjoint");
    AudioRanges outside = x.audio;
    outside.ranges.push_back({x.plan.old_size - 10, 20});
    expect_rejected(x.plan, outside, AG4_INTERNAL, "outside");
    outside.ranges = {{x.plan.old_size - 10, 11}};   // one byte past the end
    expect_rejected(x.plan, outside, AG4_INTERNAL, "outside");
    outside.ranges = {{x.plan.old_size - 10, 10}};   // up to the end of the file: inside the file, and the ID3v1 Emit touches it
    expect_rejected(x.plan, outside, AG4_INTERNAL, "touches the audio");
    AudioRanges unsorted = x.audio;
    unsorted.ranges = {{200, 10}, {100, 10}};
    expect_rejected(x.plan, unsorted, AG4_INTERNAL, "sorted");
    // an empty range is refused wherever it is (it would hide the ranges behind it from the containment check)
    for (const std::vector<ByteRange>& r : {std::vector<ByteRange>{{900, 0}, {kTag, 100}}, std::vector<ByteRange>{{kTag, 100}, {kTag + 500, 0}, {kTag + 600, 100}},
                                             std::vector<ByteRange>{{0, 0}, {kTag, 100}}, std::vector<ByteRange>{{kTag, 100}, {x.plan.old_size, 0}}}) {
        AudioRanges empty = x.audio;
        empty.ranges = r;
        expect_rejected(x.plan, empty, AG4_INTERNAL, "empty audio range");
    }
    {   // the case that mattered: the Emit over bytes 4096..4196 must not slip through behind a stray empty range
        WritePlan p = x.plan;
        p.steps[1] = copy_step({kTag + 100, kAudio - 100}, RangeKind::Audio);
        p.steps.insert(p.steps.begin() + 1, emit_step({kTag, 100}, RangeKind::Opaque, Bytes(100)));
        AudioRanges stray = x.audio;
        stray.ranges = {{900, 0}, {kTag, kAudio}};
        expect_rejected(p, stray, AG4_INTERNAL, "empty audio range");
        expect_rejected(p, x.audio, AG4_INTERNAL, "touches the audio");
    }
    AudioRanges overlapping = x.audio;
    overlapping.ranges = {{100, 100}, {150, 100}};
    expect_rejected(x.plan, overlapping, AG4_INTERNAL, "sorted");
}

// ---- coverage

TEST_CASE("verify_plan: a skipped byte is a gap, a doubly covered byte an overlap, a step out of order is backwards", "[verifyplan]") {
    Example x;
    CHECK(verdict(x.plan, x.audio) == AG4_OK);
    {   // the audio Copy shortened at its end: one byte nobody owns
        WritePlan p = x.plan;
        --p.steps[1].source.length;
        expect_rejected(p, x.audio, AG4_INTERNAL, "gap");
    }
    {   // the audio Copy shortened at its start
        WritePlan p = x.plan;
        ++p.steps[1].source.offset;
        --p.steps[1].source.length;
        expect_rejected(p, x.audio, AG4_INTERNAL, "gap");
    }
    {   // lengthened at its end: the ID3v1 Emit begins inside it
        WritePlan p = x.plan;
        ++p.steps[1].source.length;
        expect_rejected(p, x.audio, AG4_INTERNAL, "overlap");
    }
    {   // lengthened at its start: one byte twice
        WritePlan p = x.plan;
        --p.steps[1].source.offset;
        ++p.steps[1].source.length;
        expect_rejected(p, x.audio, AG4_INTERNAL, "overlap");
    }
    {   // a step twice
        WritePlan p = x.plan;
        p.steps.insert(p.steps.begin() + 1, p.steps[1]);
        expect_rejected(p, x.audio, AG4_INTERNAL, "overlap");
    }
    {   // the last two steps swapped
        WritePlan p = x.plan;
        std::swap(p.steps[1], p.steps[2]);
        expect_rejected(p, x.audio, AG4_INTERNAL, "gap");   // the first deviation is reported: the ID3v1 Emit begins too far ahead
        WritePlan q = x.plan;   // a step that begins behind the end of the previous one
        q.steps[1].source.offset -= 5;
        expect_rejected(q, x.audio, AG4_INTERNAL, "backwards");
    }
    {   // the last step missing: short
        WritePlan p = x.plan;
        p.steps.pop_back();
        expect_rejected(p, x.audio, AG4_INTERNAL, "short of old_size");
    }
    {   // the first step missing
        WritePlan p = x.plan;
        p.steps.erase(p.steps.begin());
        expect_rejected(p, x.audio, AG4_INTERNAL, "gap");
    }
    {   // old_size smaller than the steps
        WritePlan p = x.plan;
        --p.old_size;
        expect_rejected(p, x.audio, AG4_INTERNAL, "beyond old_size");
    }
    {   // an insertion at the wrong place
        WritePlan p = x.plan;
        p.steps.insert(p.steps.begin() + 1, emit_step({kTag + 5, 0}, RangeKind::Tag, Bytes(3)));
        expect_rejected(p, x.audio, AG4_INTERNAL, "gap");
    }
    {   // the sources overflow 64 bits
        WritePlan p;
        p.old_size = UINT64_MAX;
        p.steps = {copy_step({0, UINT64_MAX / 2 + 2}, RangeKind::Opaque), copy_step({UINT64_MAX / 2 + 2, UINT64_MAX / 2 + 2}, RangeKind::Opaque)};
        AudioRanges none;
        none.exact = true;
        expect_rejected(p, none, AG4_LIMIT_EXCEEDED, "64 bits");
    }
}

// ---- audio containment

TEST_CASE("verify_plan: the audio is only ever copied", "[verifyplan]") {
    Example x;
    {   // the tag Emit grown into the audio, the audio Copy shortened to fit: coverage holds, the Emit supersedes audio
        WritePlan p = x.plan;
        p.steps[0].source.length += 10;
        p.steps[1].source.offset += 10;
        p.steps[1].source.length -= 10;
        expect_rejected(p, x.audio, AG4_INTERNAL, "touches the audio");
    }
    {   // the audio replaced by an Emit of the same size
        WritePlan p = x.plan;
        p.steps[1] = emit_step({kTag, kAudio}, RangeKind::Opaque, Bytes(kAudio));
        expect_rejected(p, x.audio, AG4_INTERNAL, "touches the audio");
    }
    {   // the audio dropped into Removed
        WritePlan p = x.plan;
        p.steps[1] = removed_step({kTag, kAudio}, RangeKind::Opaque, "policy");
        expect_rejected(p, x.audio, AG4_INTERNAL, "Removed");
    }
    {   // only the last audio byte removed
        WritePlan p = x.plan;
        --p.steps[1].source.length;
        p.steps.insert(p.steps.begin() + 2, removed_step({kTag + kAudio - 1, 1}, RangeKind::Opaque, "policy"));
        expect_rejected(p, x.audio, AG4_INTERNAL, "touches the audio");
    }
    {   // the ID3v1 Emit grown backwards into the audio
        WritePlan p = x.plan;
        --p.steps[1].source.length;
        --p.steps[2].source.offset;
        ++p.steps[2].source.length;
        expect_rejected(p, x.audio, AG4_INTERNAL, "touches the audio");
    }
    {   // the audio is never emitted or removed under the name Audio
        WritePlan p = x.plan;
        p.steps[0].range = RangeKind::Audio;
        expect_rejected(p, x.audio, AG4_INTERNAL, "Audio");
        WritePlan q = x.plan;
        q.steps[2] = removed_step({kTag + kAudio, 128}, RangeKind::Audio, "x");
        expect_rejected(q, x.audio, AG4_INTERNAL, "Audio");
    }
    {   // audio and tag both in one Copy: fine, a Copy may hold anything
        WritePlan p;
        p.old_size = x.plan.old_size;
        p.steps = {copy_step({0, p.old_size}, RangeKind::Opaque)};
        CHECK(verdict(p, x.audio) == AG4_OK);
    }
}

// ---- the shape of a step

TEST_CASE("verify_plan: the shape of the steps", "[verifyplan]") {
    Example x;
    {
        WritePlan p = x.plan;
        p.steps[1].bytes.push_back(std::byte{1});
        expect_rejected(p, x.audio, AG4_INTERNAL, "carries bytes");
    }
    {
        WritePlan p = x.plan;
        p.steps.insert(p.steps.begin() + 1, copy_step({kTag, 0}, RangeKind::Opaque));
        expect_rejected(p, x.audio, AG4_INTERNAL, "length 0");
    }
    {
        WritePlan p = x.plan;
        p.steps.insert(p.steps.begin() + 1, emit_step({kTag, 0}, RangeKind::Opaque, {}));
        expect_rejected(p, x.audio, AG4_INTERNAL, "nothing at nothing");
    }
    {
        WritePlan p = x.plan;
        p.steps[2] = removed_step({kTag + kAudio, 128}, RangeKind::Tag, "");
        expect_rejected(p, x.audio, AG4_INTERNAL, "reason");
    }
    {
        WritePlan p = x.plan;
        p.steps[2] = removed_step({kTag + kAudio, 128}, RangeKind::Tag, "policy");
        p.steps[2].bytes.push_back(std::byte{1});
        expect_rejected(p, x.audio, AG4_INTERNAL, "carries bytes");
    }
    {   // a Removed step of the ID3v1 tag is fine
        WritePlan p = x.plan;
        p.steps[2] = removed_step({kTag + kAudio, 128}, RangeKind::Tag, "SecondaryTagPolicy::Remove");
        p.mode = PlanMode::Rebuild;
        CHECK(verdict(p, x.audio) == AG4_OK);
    }
}

// ---- arithmetic and limits

TEST_CASE("verify_plan: the sizes are summed with checked arithmetic", "[verifyplan]") {
    WritePlan p;
    p.old_size = UINT64_MAX;
    p.steps = {copy_step({0, UINT64_MAX - 5}, RangeKind::Opaque), emit_step({UINT64_MAX - 5, 5}, RangeKind::Opaque, Bytes(10))};
    AudioRanges none;
    none.exact = true;
    expect_rejected(p, none, AG4_LIMIT_EXCEEDED, "new size");
}

TEST_CASE("verify_plan: the ID3v2 tag", "[verifyplan]") {
    Example x;
    Limits small;
    small.max_tag_size = 1024 * 1024;
    {   // above max_tag_size
        const WritePlan p = broken_oversized_tag(x.plan, 2 * 1024 * 1024);
        expect_rejected(p, x.audio, AG4_LIMIT_EXCEEDED, "max_tag_size", small);
    }
    {   // exactly max_tag_size: fine
        WritePlan p = broken_oversized_tag(x.plan, small.max_tag_size);
        p.mode = PlanMode::Rebuild;
        INFO(describe(p));
        CHECK(verdict(p, x.audio, nullptr, small) == AG4_OK);
        WritePlan q = broken_oversized_tag(x.plan, small.max_tag_size + 1);
        expect_rejected(q, x.audio, AG4_LIMIT_EXCEEDED, "max_tag_size", small);
    }
    {   // any Emit above max_tag_size + 4096
        WritePlan p = x.plan;
        p.steps[2].bytes.assign(static_cast<size_t>(small.max_tag_size + 4097), std::byte{0});
        expect_rejected(p, x.audio, AG4_LIMIT_EXCEEDED, "max_tag_size + 4096", small);
        p.steps[2].bytes.assign(static_cast<size_t>(small.max_tag_size + 4096), std::byte{0});
        p.mode = PlanMode::Rebuild;
        CHECK(verdict(p, x.audio, nullptr, small) == AG4_OK);
    }
    {   // a wrong synchsafe size
        WritePlan p = x.plan;
        p.steps[0].bytes[9] = std::byte{static_cast<uint8_t>(static_cast<uint8_t>(p.steps[0].bytes[9]) ^ 1)};
        expect_rejected(p, x.audio, AG4_INTERNAL, "synchsafe size");
        WritePlan q = x.plan;
        q.steps[0].bytes[6] = std::byte{0x80};
        expect_rejected(q, x.audio, AG4_INTERNAL, "not synchsafe");
        WritePlan r = x.plan;
        r.steps[0].bytes.resize(5);
        expect_rejected(r, x.audio, AG4_INTERNAL, "header");
    }
    {   // the requirement keys on the bytes, not on the RangeKind: any Emit that begins with "ID3" is checked
        WritePlan p = x.plan;
        p.steps[0].range = RangeKind::Opaque;
        p.steps[0].bytes[9] = std::byte{0xFF};
        expect_rejected(p, x.audio, AG4_INTERNAL, "not synchsafe");
        p.steps[0].bytes[0] = std::byte{'X'};   // not an ID3v2 tag: the size field is not looked at
        CHECK(verdict(p, x.audio) == AG4_OK);
    }
}

TEST_CASE("verify_plan: the size rules of an ID3v2 tag, with numbers", "[verifyplan]") {
    const uint64_t most = (uint64_t{1} << 28) - 1 + 10;   // the largest tag the synchsafe size field can describe
    Limits wide;
    wide.max_tag_size = uint64_t{1} << 30;
    CHECK(status_of([&] { check_id3v2_emit_size(most, wide); }) == AG4_OK);
    CHECK(status_of([&] { check_id3v2_emit_size(10, wide); }) == AG4_OK);
    std::string message;
    CHECK(status_of([&] { check_id3v2_emit_size(most + 1, wide); }, &message) == AG4_LIMIT_EXCEEDED);
    CHECK(message.find("synchsafe limit") != std::string::npos);
    CHECK(status_of([&] { check_id3v2_emit_size(most + 1, Limits()); }, &message) == AG4_LIMIT_EXCEEDED);   // with the default limits too
    CHECK(message.find("synchsafe limit") != std::string::npos);
    Limits small;
    small.max_tag_size = 1000;
    CHECK(status_of([&] { check_id3v2_emit_size(1000, small); }) == AG4_OK);
    CHECK(status_of([&] { check_id3v2_emit_size(1001, small); }, &message) == AG4_LIMIT_EXCEEDED);
    CHECK(message.find("max_tag_size") != std::string::npos);
}

// ---- the mode

TEST_CASE("verify_plan: InPlace needs an in-place capable plan", "[verifyplan]") {
    Example x;
    REQUIRE(x.plan.mode == PlanMode::InPlace);
    CHECK(verdict(x.plan, x.audio) == AG4_OK);
    const Mp3 g(example_file());
    WritePlan grown = plan_of(g, title(std::string(5000, 'x')));
    REQUIRE(grown.mode == PlanMode::Rebuild);
    CHECK(verdict(grown, exact_audio(g.model())) == AG4_OK);
    grown.mode = PlanMode::InPlace;
    expect_rejected(grown, exact_audio(g.model()), AG4_INTERNAL, "InPlace");
}

// ---- the deliberately broken planners of the support header

TEST_CASE("verify_plan: the broken planners are rejected", "[verifyplan]") {
    for (const bool with_v1 : {true, false}) {
        INFO(with_v1);
        const Mp3 f(with_v1 ? example_file() : mb::cat({id3v2_tag(kTag), audio_10000()}));
        const AudioRanges audio = exact_audio(f.model());
        const WritePlan good = plan_of(f, title("New"));
        REQUIRE(verdict(good, audio) == AG4_OK);
        expect_rejected(broken_drop_byte(good), audio, AG4_INTERNAL, "gap|short of");
        expect_rejected(broken_move_audio(good, audio), audio, AG4_INTERNAL, "gap|backwards");
        expect_rejected(broken_forget_padding(good), audio, AG4_INTERNAL, "synchsafe size");
        Limits small;
        small.max_tag_size = 100000;
        expect_rejected(broken_oversized_tag(good, 100001), audio, AG4_LIMIT_EXCEEDED, "max_tag_size", small);
        // the planners change something, and only that
        CHECK(broken_drop_byte(good).steps.size() == good.steps.size());
        CHECK(broken_forget_padding(good).steps[0].bytes.size() < kTag);
    }
    // on a plan that starts with an insertion
    const Mp3 untagged(audio_10000());
    const WritePlan good = plan_of(untagged, title("New"));
    const AudioRanges audio = exact_audio(untagged.model());
    REQUIRE(verdict(good, audio) == AG4_OK);
    expect_rejected(broken_move_audio(good, audio), audio, AG4_INTERNAL, "gap|backwards");
    expect_rejected(broken_drop_byte(good), audio, AG4_INTERNAL, "gap|short of");
}

// ---- the property test: random mutations against an independent oracle

namespace {

struct Rng {
    std::mt19937_64 g;
    explicit Rng(uint64_t seed) : g(seed) {}
    size_t operator()(size_t n) { return static_cast<size_t>(g() % n); }
};

struct Base {
    std::string name;
    WritePlan plan;
    AudioRanges audio;
};

std::vector<Base> make_bases() {
    std::vector<Base> bases;
    auto add = [&](const char* name, const Bytes& file, const EditSet& e, const ConfigValues& c = ConfigValues()) {
        const Mp3 f(file);
        bases.push_back({name, plan_of(f, e, c), exact_audio(f.model())});
    };
    add("in place", example_file(), title("New"));
    add("rebuild", example_file(), title(std::string(5000, 'x')));
    add("removed", example_file(), title("New"), remove_secondary());
    add("insertion", mb::cat({audio_10000(), id3v1_tag()}), title("New"));
    add("junk, ape, TAG+", mb::cat({id3v2_tag(kTag), mb::junk(300, 5), audio_10000(), ape_tag("Title", "x"), tag_plus("a", "b", "c"), id3v1_tag()}),
        title(std::string(30, 't')));
    // two audio ranges with junk between them and a tail
    Base hand;
    hand.name = "hand";
    hand.audio.exact = true;
    hand.audio.ranges = {{100, 100}, {300, 100}};
    hand.plan.old_size = 500;
    hand.plan.steps = {emit_step({0, 100}, RangeKind::Tag, Bytes(100, std::byte{7})), copy_step({100, 100}, RangeKind::Audio),
                       copy_step({200, 100}, RangeKind::Opaque), copy_step({300, 100}, RangeKind::Audio),
                       removed_step({400, 100}, RangeKind::Trailing, "tail dropped")};
    bases.push_back(hand);
    // two touching audio ranges (one stream) and a range behind junk
    Base touching;
    touching.name = "touching";
    touching.audio.exact = true;
    touching.audio.ranges = {{100, 100}, {200, 100}, {350, 50}};
    touching.plan.old_size = 450;
    touching.plan.steps = {emit_step({0, 100}, RangeKind::Tag, Bytes(100, std::byte{7})), copy_step({100, 100}, RangeKind::Audio),
                           copy_step({200, 100}, RangeKind::Audio), copy_step({300, 50}, RangeKind::Opaque), copy_step({350, 50}, RangeKind::Audio),
                           emit_step({400, 50}, RangeKind::Tag, Bytes(50, std::byte{7}))};
    bases.push_back(touching);
    return bases;
}

// The oracle: who owns each byte of the original after the steps.  Valid exactly when
//  - the steps claim the bytes 0, 1, ..., old_size - 1 in this order, each once, and every insertion sits between the claims of the bytes around it;
//  - every audio byte is claimed by a Copy and no insertion lies between two bytes of one audio range;
//  - the steps have their shape (Copy: bytes of length > 0 and no payload; Removed: reason and no payload; Emit: something and not kind Audio);
//  - a whole ID3v2 tag Emit has a synchsafe size that matches its length;
//  - the mode InPlace means that the new file has the layout of the old one.
bool oracle_valid(const WritePlan& p, const AudioRanges& audio) {
    for (const Step& s : p.steps) {
        if (s.kind == StepKind::Copy && (s.source.length == 0 || !s.bytes.empty())) return false;
        if (s.kind == StepKind::Removed && (!s.bytes.empty() || s.reason.empty() || s.range == RangeKind::Audio)) return false;
        if (s.kind == StepKind::Emit && ((s.source.length == 0 && s.bytes.empty()) || s.range == RangeKind::Audio)) return false;
    }
    // the audio table: 0 = not audio, else the number of the range
    std::vector<uint32_t> audio_id(static_cast<size_t>(p.old_size + 1), 0);
    uint32_t id = 0;
    for (size_t r = 0; r < audio.ranges.size(); ++r) {
        if (audio.ranges[r].length == 0) return false;
        if (r == 0 || audio.ranges[r - 1].offset + audio.ranges[r - 1].length != audio.ranges[r].offset) ++id;   // touching ranges are one stream
        for (uint64_t b = audio.ranges[r].offset; b < audio.ranges[r].offset + audio.ranges[r].length; ++b) {
            if (b >= p.old_size) return false;
            audio_id[static_cast<size_t>(b)] = id;
        }
    }
    // who claims what
    std::vector<int> claimed_by_copy;   // per original byte in the order of the claims: 1 = Copy, 0 = other
    uint64_t next = 0;
    for (const Step& s : p.steps) {
        if (s.source.length == 0) {   // an insertion: all bytes before it are claimed, and no more
            if (next != s.source.offset) return false;
            if (next > 0 && next < p.old_size && audio_id[static_cast<size_t>(next - 1)] != 0 && audio_id[static_cast<size_t>(next - 1)] == audio_id[static_cast<size_t>(next)]) return false;
            continue;
        }
        for (uint64_t k = 0; k < s.source.length; ++k) {
            if (next != s.source.offset + k) return false;
            if (next >= p.old_size) return false;
            if (audio_id[static_cast<size_t>(next)] != 0 && s.kind != StepKind::Copy) return false;
            ++next;
        }
    }
    if (next != p.old_size) return false;
    // the tag
    for (const Step& s : p.steps) {
        if (s.kind == StepKind::Emit && s.bytes.size() >= 3 && s.bytes[0] == std::byte{0x49} && s.bytes[1] == std::byte{0x44} &&
            s.bytes[2] == std::byte{0x33}) {
            if (s.bytes.size() < 10) return false;
            uint64_t size = 0;
            for (int i = 0; i < 4; ++i) {
                const unsigned b = static_cast<unsigned>(s.bytes[6 + i]);
                if (b >= 0x80) return false;
                size = size * 128 + b;
            }
            if (size + 10 != s.bytes.size()) return false;
        }
    }
    // the mode
    if (p.mode == PlanMode::InPlace) {
        uint64_t new_pos = 0;
        for (const Step& s : p.steps) {
            if (s.source.offset != new_pos) return false;
            if (s.kind == StepKind::Copy) new_pos += s.source.length;
            else if (s.kind == StepKind::Emit) {
                if (s.bytes.size() != s.source.length) return false;
                new_pos += s.bytes.size();
            } else if (s.source.length != 0) {
                return false;
            }
        }
        if (new_pos != p.old_size) return false;
    }
    return true;
}

bool same_plan(const WritePlan& a, const WritePlan& b) {
    if (a.steps.size() != b.steps.size() || a.old_size != b.old_size || a.mode != b.mode) return false;
    for (size_t i = 0; i < a.steps.size(); ++i) {
        const Step& x = a.steps[i];
        const Step& y = b.steps[i];
        if (x.kind != y.kind || x.source.offset != y.source.offset || x.source.length != y.source.length || x.range != y.range || x.bytes != y.bytes || x.reason != y.reason) return false;
    }
    return true;
}

bool same_ranges(const AudioRanges& a, const AudioRanges& b) {
    if (a.ranges.size() != b.ranges.size()) return false;
    for (size_t i = 0; i < a.ranges.size(); ++i)
        if (a.ranges[i].offset != b.ranges[i].offset || a.ranges[i].length != b.ranges[i].length) return false;
    return true;
}

constexpr int kMutationKinds = 18;
constexpr uint64_t kRangeKinds = static_cast<uint64_t>(RangeKind::Trailing);   // the enum counts from 1 to its last value

// One random mutation; returns its kind.
int mutate(WritePlan& p, AudioRanges& audio, Rng& rng) {
    const int kind = static_cast<int>(rng(kMutationKinds));
    const size_t n = p.steps.size();
    auto pick_where = [&](auto pred) -> Step* {   // a random step satisfying pred, or null
        std::vector<Step*> all;
        for (Step& s : p.steps)
            if (pred(s)) all.push_back(&s);
        return all.empty() ? nullptr : all[rng(all.size())];
    };
    auto delta = [&](uint64_t v) {   // v changed by 1 to 3 in either direction
        const uint64_t d = 1 + rng(3);
        return (rng(2) == 0 && v >= d) ? v - d : v + d;
    };
    switch (kind) {
        case 0:   // delete a step
            if (n) p.steps.erase(p.steps.begin() + static_cast<std::ptrdiff_t>(rng(n)));
            break;
        case 1: {   // duplicate a step
            const size_t i = rng(n);
            p.steps.insert(p.steps.begin() + static_cast<std::ptrdiff_t>(i), p.steps[i]);
            break;
        }
        case 2:   // swap two steps
            std::swap(p.steps[rng(n)], p.steps[rng(n)]);
            break;
        case 3: {   // shift a source offset
            Step& s = p.steps[rng(n)];
            s.source.offset = delta(s.source.offset);
            break;
        }
        case 4: {   // lengthen or shorten a source
            Step& s = p.steps[rng(n)];
            s.source.length = delta(s.source.length);
            break;
        }
        case 5: {   // lengthen or shorten the bytes of an Emit
            Step* s = pick_where([](const Step& x) { return x.kind == StepKind::Emit; });
            if (!s) break;
            const size_t d = 1 + rng(3);
            if (rng(2) == 0 && s->bytes.size() >= d) s->bytes.resize(s->bytes.size() - d);
            else s->bytes.resize(s->bytes.size() + d, std::byte{9});
            break;
        }
        case 6:   // flip a RangeKind
            p.steps[rng(n)].range = static_cast<RangeKind>(1 + rng(kRangeKinds));
            break;
        case 7: {   // a Removed into a Copy, or without one a Copy into a Removed
            if (Step* s = pick_where([](const Step& x) { return x.kind == StepKind::Removed; })) s->kind = StepKind::Copy;
            else if (Step* c = pick_where([](const Step& x) { return x.kind == StepKind::Copy; })) {
                c->kind = StepKind::Removed;
                c->reason = "mutation";
            }
            break;
        }
        case 8: {   // an insertion, mostly at a position that fits between two steps, sometimes anywhere
            size_t index = rng(n + 1);
            uint64_t at = rng(static_cast<size_t>(p.old_size + 1));
            if (rng(4) != 0) {   // between step index - 1 and step index: where the previous steps end
                at = 0;
                for (size_t i = 0; i < index; ++i) at += p.steps[i].source.length;
            }
            p.steps.insert(p.steps.begin() + static_cast<std::ptrdiff_t>(index),
                           emit_step({at, 0}, RangeKind::Opaque, Bytes(1 + rng(4), std::byte{5})));
            break;
        }
        case 9:
        case 10: {   // split a Copy at a random cut, kind 10 with an insertion between the halves
            Step* c = pick_where([](const Step& x) { return x.kind == StepKind::Copy; });
            if (!c) break;
            const uint64_t cut = rng(static_cast<size_t>(c->source.length + 1));
            Step second = *c;
            second.source = {c->source.offset + cut, c->source.length - cut};
            c->source.length = cut;
            const size_t i = static_cast<size_t>(c - p.steps.data());
            std::vector<Step> mid;
            if (kind == 10) mid.push_back(emit_step({c->source.offset + cut, 0}, RangeKind::Tag, Bytes(1 + rng(4), std::byte{5})));
            mid.push_back(second);
            p.steps.insert(p.steps.begin() + static_cast<std::ptrdiff_t>(i + 1), mid.begin(), mid.end());
            break;
        }
        case 11: {   // a Copy turned into an Emit of the same size
            Step* c = pick_where([](const Step& x) { return x.kind == StepKind::Copy; });
            if (!c) break;
            c->kind = StepKind::Emit;
            c->bytes.assign(static_cast<size_t>(c->source.length), std::byte{0x55});
            break;
        }
        case 12:   // old_size off by one
            p.old_size = rng(2) ? p.old_size + 1 : p.old_size - 1;
            break;
        case 13:   // the mode flipped
            p.mode = p.mode == PlanMode::InPlace ? PlanMode::Rebuild : PlanMode::InPlace;
            break;
        case 14: {   // a Removed without a reason
            if (Step* s = pick_where([](const Step& x) { return x.kind == StepKind::Removed; })) s->reason.clear();
            break;
        }
        case 15: {   // an Emit into a Removed
            if (Step* s = pick_where([](const Step& x) { return x.kind == StepKind::Emit; })) {
                s->kind = StepKind::Removed;
                s->bytes.clear();
                s->reason = "mutation";
            }
            break;
        }
        case 16: {   // an Emit turned into a Copy of its source
            if (Step* s = pick_where([](const Step& x) { return x.kind == StepKind::Emit; })) {
                s->kind = StepKind::Copy;
                s->bytes.clear();
            }
            break;
        }
        case 17: {   // a stray empty audio range, anywhere in the argument
            audio.ranges.insert(audio.ranges.begin() + static_cast<std::ptrdiff_t>(rng(audio.ranges.size() + 1)), ByteRange{rng(static_cast<size_t>(p.old_size + 1)), 0});
            break;
        }
    }
    return kind;
}

}  // namespace

TEST_CASE("verify_plan property: the oracle accepts the bases", "[verifyplan]") {
    for (const Base& b : make_bases()) {
        INFO(b.name);
        CHECK(oracle_valid(b.plan, b.audio));
        CHECK(verdict(b.plan, b.audio) == AG4_OK);
    }
}

TEST_CASE("verify_plan property: 2000 random mutations are rejected exactly when the oracle says so", "[verifyplan][property]") {
    const std::vector<Base> bases = make_bases();
    for (const uint64_t seed : {uint64_t{20261026}, uint64_t{1}, uint64_t{2}}) {
        Rng rng(seed);
        int accepted = 0, rejected = 0, disagreements = 0;
        std::vector<int> rejected_by_kind(kMutationKinds, 0), accepted_by_kind(kMutationKinds, 0), applied(kMutationKinds, 0);
        for (int i = 0; i < 2000; ++i) {
            const Base& base = bases[static_cast<size_t>(rng(bases.size()))];
            WritePlan p = base.plan;
            AudioRanges audio = base.audio;
            const int kind = mutate(p, audio, rng);
            if (!same_plan(p, base.plan) || !same_ranges(audio, base.audio)) ++applied[static_cast<size_t>(kind)];
            const bool expected = oracle_valid(p, audio);
            std::string message;
            const ag4_status got = verdict(p, audio, &message);
            const bool ok = expected ? got == AG4_OK : got == AG4_INTERNAL;
            if (!ok) {
                ++disagreements;
                if (disagreements <= 3) {
                    INFO("seed " << seed << " case " << i << " base " << base.name << " mutation " << kind << " oracle " << (expected ? "valid" : "invalid")
                                 << " verifier status " << got << " message: " << message << "\n" << describe(p));
                    CHECK(ok);
                }
            }
            if (expected) {
                ++accepted;
                ++accepted_by_kind[static_cast<size_t>(kind)];
            } else {
                ++rejected;
                ++rejected_by_kind[static_cast<size_t>(kind)];
            }
        }
        CHECK(disagreements == 0);
        for (int k = 0; k < kMutationKinds; ++k) {   // a kind that silently became a no-op must fail the test
            INFO("mutation kind " << k << " seed " << seed);
            CHECK(applied[static_cast<size_t>(k)] > 0);
        }
        // the mutations are neither all harmless nor all harmful
        CHECK(accepted > 100);
        CHECK(rejected > 1000);
        std::string per_kind;
        for (int k = 0; k < kMutationKinds; ++k) per_kind += " " + std::to_string(k) + ":" + std::to_string(rejected_by_kind[static_cast<size_t>(k)]) + "/" + std::to_string(accepted_by_kind[static_cast<size_t>(k)]);
        std::cout << "[verify_plan property] seed " << seed << ": " << accepted << " accepted, " << rejected << " rejected, " << disagreements
                  << " disagreements; rejected/accepted per mutation kind:" << per_kind << std::endl;
    }
}
