// SPDX-License-Identifier: LGPL-2.1-or-later
// M3 Task 6: the executor of a save (concept 6.3 to 6.6).  First on SimFs (no disk): the in-place write of a fitting tag, the rebuild of a growing
// one, a plan that writes nothing, and each failure with what it must leave behind; the order of the calls is read from a recording Vfs (TapVfs).
// Then the core cases on the native Vfs in a temporary directory.  The expected new file is the plan applied to the original bytes by the test
// (apply_plan), the audio is compared byte by byte, independent of the executor's own hashes.  The full fault and crash sweeps are Task 7.
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "io/artifacts.hpp"
#include "io/file_source.hpp"
#include "io/identity.hpp"
#include "io/native_vfs.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/edit_set.hpp"
#include "session/tag_edits.hpp"
#include "session/write_registry.hpp"
#include "support/executor_fixture.hpp"
#include "support/tempdir.hpp"
#include "support/write_checks.hpp"
#include "tags/fields.hpp"
#include "testing/injecting_vfs.hpp"
#include "testing/simfs.hpp"
#include "write/executor.hpp"
#include "write/mpeg_plan.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/plan.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace ag4;
using namespace writecheck;

namespace {

using namespace execfix;

struct Result {
    ag4_status status = AG4_OK;
    std::string message;
    SaveReport report;
    FileModel model;
    Identity identity;
};

Result save(Vfs& vfs, const Path& path, const Identity& recorded, const Original& o, const WritePlan& plan, const ConfigValues& config = ConfigValues(),
            const ag4_call_options* call = nullptr, const ExecutorOptions& options = fixed()) {
    Result r;
    CallContext context(call);
    r.status = status_of(
        [&] { r.report = execute_save(vfs, path, recorded, o.mp3.model(), o.exact, plan, config, context, r.model, r.identity, options); }, &r.message);
    return r;
}

Result save(Vfs& vfs, const Identity& recorded, const Original& o, const ConfigValues& config = ConfigValues(), const ag4_call_options* call = nullptr) {
    return save(vfs, kFile, recorded, o, o.plan, config, call);
}

bool claimed(const Identity& id) { return process_write_registry().is_claimed(file_id_of(id.stat)); }

// Progress callbacks for the cancellation tests.
struct Watch {
    SimFs* fs = nullptr;
    Bytes original;
    int calls = 0;
    int cancel_at = -1;              // cancel at this call (0 = the first)
    bool cancel_at_end = false;      // cancel at the call that reports done == total
    bool original_was_touched = false;
};

int32_t AG4_CALL watch_progress(void* user, int64_t done, int64_t total) {
    Watch& w = *static_cast<Watch*>(user);
    if (w.fs && w.fs->contents(kFile) != w.original) w.original_was_touched = true;   // a call after the replacement
    const int call = w.calls++;
    if (call == w.cancel_at) return 1;
    if (w.cancel_at_end && done == total) return 1;
    return 0;
}

ag4_call_options with_progress(Watch& w) {
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.progress = &watch_progress;
    o.user = &w;
    return o;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------------
// SimFs

TEST_CASE("executor: a fitting tag is written in place, payload first, the ID3v2 header last, nothing outside the tag regions", "[executor]") {
    const Original o(example_file(), title("New"));
    REQUIRE(o.plan.mode == PlanMode::InPlace);
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    TapVfs tap(sim.fs);
    const Result r = save(tap, recorded, o);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::InPlace);
    CHECK(r.report.strategy == WriteStrategy::InPlaceOnly);
    CHECK(r.report.bytes_written == kTag + 128);

    const Bytes now = sim.fs.contents(kFile);
    CHECK(now == o.expected());
    CHECK(now.size() == kSize);
    CHECK(slice(now, kTag, kAudio) == slice(o.bytes, kTag, kAudio));   // the audio bytes are untouched
    CHECK(slice(now, 0, kTag) == o.plan.steps[0].bytes);              // the tag region is the new tag
    CHECK(sim.names() == std::vector<std::string>{"song.mp3"});        // no temporary file
    CHECK(sim.fs.pending_count() == 0);                                // synced (SyncToDisk)

    // The writes: the ID3v2 frames and padding behind the header, the ID3v1 tag, the 10-byte header last; then the sync.  Nothing else.
    CHECK(tap.lines("write") == std::vector<std::string>{"write /d/song.mp3 10 4086", "write /d/song.mp3 14096 128", "write /d/song.mp3 0 10"});
    CHECK(tap.lines("create_exclusive").empty());
    CHECK(tap.lines("replace").empty());
    CHECK(tap.last("write") < tap.first("sync /d/song.mp3"));
    // the identity first, then the precheck, then the lock
    CHECK(tap.first("open_read") < tap.first("facts"));
    CHECK(tap.first("facts") < tap.first("open_readwrite"));

    CHECK(values(r.model, Field::Title) == std::vector<std::string>{"New"});
    CHECK(v1_values(r.model, Field::Title) == std::vector<std::string>{"New"});
    CHECK(r.identity == identity_in(sim.fs, kFile));
    CHECK(r.identity != recorded);
    CHECK_FALSE(claimed(recorded));
}

TEST_CASE("executor: a growing tag is a rebuild through a synced temporary file that replaces the original", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    REQUIRE(o.plan.mode == PlanMode::Rebuild);
    Sim sim(o.bytes);
    sim.fs.set_meta(kFile, SimFs::Meta{0640, {{"user.a", "1"}}, 777, false});
    const Identity recorded = identity_in(sim.fs, kFile);
    TapVfs tap(sim.fs);
    const ConfigValues config = config_with({{AG4_OPT_COPY_BLOCK_SIZE, 4096}});
    const Result r = save(tap, recorded, o, config);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::Rebuild);
    CHECK(r.report.strategy == WriteStrategy::AlwaysRebuild);
    CHECK(r.report.bytes_written == o.plan.new_size());

    const Bytes now = sim.fs.contents(kFile);
    CHECK(now == o.expected());
    CHECK(now.size() == o.plan.new_size());
    CHECK(now.size() > kSize);
    // the audio: the exact ranges of the new file hold the same bytes as those of the original
    const MemorySource src(now);
    const AudioRanges new_exact = compute_exact_audio_ranges(src, r.model, ConfigValues().limits());
    CHECK(bytes_of(now, new_exact.ranges) == bytes_of(o.bytes, o.exact.ranges));
    CHECK_FALSE(bytes_of(now, new_exact.ranges).empty());
    CHECK(sim.names() == std::vector<std::string>{"song.mp3"});   // no temporary name, no backup
    CHECK(sim.fs.pending_count() == 0);                           // the file synced, the directory synced (SyncToDisk)
    CHECK(sim.fs.meta(kFile).mode == 0640);                       // copy_metadata
    CHECK(sim.fs.meta(kFile).xattrs == std::map<std::string, std::string>{{"user.a", "1"}});
    CHECK(sim.fs.meta(kFile).mtime == 0);                         // KeepModificationTime is off

    const std::string temp = "/d/.song.mp3.ag4-0000000000000001.tmp";
    CHECK(tap.first("create_exclusive " + temp) >= 0);
    CHECK(tap.first("open_readwrite /d/song.mp3") < tap.first("create_exclusive"));   // the lock is taken before
    CHECK(tap.lines("write /d/song.mp3").empty());                                    // the original is never written
    // the copy in CopyBlockSize blocks
    for (const std::string& w : tap.lines("write " + temp)) CHECK(std::stoull(w.substr(w.rfind(' ') + 1)) <= std::max<uint64_t>(4096, o.plan.steps[0].bytes.size()));
    CHECK(tap.lines("write " + temp).size() >= 1 + (kAudio + 128 + 4095) / 4096);
    // write, sync, metadata, replace, directory sync - in this order
    CHECK(tap.last("write " + temp) < tap.first("sync " + temp));
    CHECK(tap.first("sync " + temp) < tap.first("copy_metadata /d/song.mp3 " + temp));
    CHECK(tap.first("copy_metadata") < tap.first("replace /d/song.mp3 " + temp + " "));
    CHECK(tap.first("replace") < tap.first("sync_directory /d"));
    CHECK(tap.lines("remove").empty());

    CHECK(values(r.model, Field::Title) == std::vector<std::string>{std::string(5000, 'x')});
    CHECK(r.identity == identity_in(sim.fs, kFile));
    CHECK_FALSE(claimed(recorded));
}

// M4 Task 4: the executor is format-blind; a native FLAC file goes through the same two strategies and the verification after the write (which reads
// the new file with read_model by its extension).
namespace {

Result save_flac(Vfs& vfs, const Identity& recorded, const FlacOriginal& o) {
    Result r;
    CallContext context(nullptr);
    r.status = status_of(
        [&] { r.report = execute_save(vfs, kFlacFile, recorded, o.flac.model(), o.exact, o.plan, ConfigValues(), context, r.model, r.identity, fixed()); },
        &r.message);
    return r;
}

std::vector<std::string> vorbis_values(const FileModel& m, Field f) {
    for (const TagInstance& t : m.tags)
        if (t.type == TagType::VorbisComment) return field_values(t, f);
    return {};
}

Bytes flac_original_bytes() {
    return flacwrite::flac_stream({flacwrite::fb::vorbis_comment("ref", {"TITLE=Old"}), flacwrite::fb::padding(300)});
}

}  // namespace

TEST_CASE("executor: a FLAC comment that fits its padding is written in place, the audio untouched", "[executor]") {
    const FlacOriginal o(flac_original_bytes(), title("New"));
    REQUIRE(o.plan.mode == PlanMode::InPlace);
    Sim sim(kFlacFile, o.bytes);
    const Identity recorded = identity_in(sim.fs, kFlacFile);
    const Result r = save_flac(sim.fs, recorded, o);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::InPlace);
    CHECK(r.report.strategy == WriteStrategy::InPlaceOnly);

    const Bytes now = sim.fs.contents(kFlacFile);
    CHECK(now == o.expected());
    CHECK(now.size() == o.bytes.size());
    CHECK(bytes_of(now, o.exact.ranges) == bytes_of(o.bytes, o.exact.ranges));   // the audio digest is unchanged
    CHECK_FALSE(bytes_of(now, o.exact.ranges).empty());
    CHECK(sim.fs.list(kDir) == std::vector<std::string>{"song.flac"});
    CHECK(vorbis_values(r.model, Field::Title) == std::vector<std::string>{"New"});
    CHECK(r.identity == identity_in(sim.fs, kFlacFile));
}

TEST_CASE("executor: a FLAC comment that outgrows its padding is a rebuild that keeps the audio, and no temporary name", "[executor]") {
    const FlacOriginal o(flac_original_bytes(), [] {
        EditSet e;
        e.set(Field::Lyrics, std::string(5000, 'x'));
        return e;
    }());
    REQUIRE(o.plan.mode == PlanMode::Rebuild);
    Sim sim(kFlacFile, o.bytes);
    const Identity recorded = identity_in(sim.fs, kFlacFile);
    const Result r = save_flac(sim.fs, recorded, o);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::Rebuild);
    CHECK(r.report.strategy == WriteStrategy::AlwaysRebuild);

    const Bytes now = sim.fs.contents(kFlacFile);
    CHECK(now == o.expected());
    CHECK(now.size() > o.bytes.size());
    const flacwrite::Flac written{Bytes(now)};
    const MemorySource src = written.source();
    const AudioRanges new_exact = compute_exact_audio_ranges(src, written.model(), ConfigValues().limits());
    CHECK(bytes_of(now, new_exact.ranges) == bytes_of(o.bytes, o.exact.ranges));
    CHECK_FALSE(bytes_of(now, new_exact.ranges).empty());
    CHECK(sim.fs.list(kDir) == std::vector<std::string>{"song.flac"});
    CHECK(vorbis_values(r.model, Field::Lyrics) == std::vector<std::string>{std::string(5000, 'x')});
    CHECK(r.identity == identity_in(sim.fs, kFlacFile));
}

// M4 WAV Task 7: a WAV file goes through the same two strategies; the rebuild carries a PatchField (the form size), which the executor applies after
// the verification of the plan.
namespace {

Result save_wav(Vfs& vfs, const Identity& recorded, const WavOriginal& o) {
    Result r;
    CallContext context(nullptr);
    r.status = status_of(
        [&] { r.report = execute_save(vfs, kWavFile, recorded, o.wav.model(), o.exact, o.plan, ConfigValues(), context, r.model, r.identity, fixed()); },
        &r.message);
    return r;
}

std::vector<std::string> info_values(const FileModel& m, Field f) {
    for (const TagInstance& t : m.tags)
        if (t.type == TagType::RiffInfo) return field_values(t, f);
    return {};
}

Bytes wav_original_bytes() {
    namespace rb = testsupport::riffb;
    Bytes old_title;
    for (char c : std::string("Old")) old_title.push_back(static_cast<std::byte>(c));
    old_title.push_back(std::byte{0});
    return rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {rb::Chunk{"INAM", old_title, {}}}), rb::Chunk{"JUNK", Bytes(100), {}},
                                     rb::data(rb::pcm_payload(500, 2, 16))});
}

}  // namespace

TEST_CASE("executor: a WAV INFO list that fits its room is written in place, the data untouched", "[executor]") {
    const WavOriginal o(wav_original_bytes(), title("A longer title"));
    REQUIRE(o.plan.mode == PlanMode::InPlace);
    Sim sim(kWavFile, o.bytes);
    const Identity recorded = identity_in(sim.fs, kWavFile);
    const Result r = save_wav(sim.fs, recorded, o);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::InPlace);
    CHECK(r.report.strategy == WriteStrategy::InPlaceOnly);

    const Bytes now = sim.fs.contents(kWavFile);
    CHECK(now == o.expected());
    CHECK(now.size() == o.bytes.size());
    CHECK(bytes_of(now, o.exact.ranges) == bytes_of(o.bytes, o.exact.ranges));   // the audio digest is unchanged
    CHECK_FALSE(bytes_of(now, o.exact.ranges).empty());
    CHECK(sim.fs.list(kDir) == std::vector<std::string>{"song.wav"});
    CHECK(info_values(r.model, Field::Title) == std::vector<std::string>{"A longer title"});
    CHECK(r.identity == identity_in(sim.fs, kWavFile));
}

TEST_CASE("executor: a WAV INFO list that outgrows its room is a rebuild with the form size patched, the data kept, and no temporary name", "[executor]") {
    const WavOriginal o(wav_original_bytes(), [] {
        EditSet e;
        e.set(Field::Comment, std::string(3000, 'c'));
        return e;
    }());
    REQUIRE(o.plan.mode == PlanMode::Rebuild);
    REQUIRE_FALSE(o.plan.patches.empty());
    Sim sim(kWavFile, o.bytes);
    const Identity recorded = identity_in(sim.fs, kWavFile);
    const Result r = save_wav(sim.fs, recorded, o);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::Rebuild);
    CHECK(r.report.strategy == WriteStrategy::AlwaysRebuild);

    const Bytes now = sim.fs.contents(kWavFile);
    CHECK(now == o.expected());
    CHECK(now.size() > o.bytes.size());
    CHECK(wavwrite::parse_form(now).size == now.size() - 8);
    const wavwrite::Wav written{Bytes(now)};
    const AudioRanges new_exact = WavOriginal::exact_of(written);
    CHECK(bytes_of(now, new_exact.ranges) == bytes_of(o.bytes, o.exact.ranges));
    CHECK_FALSE(bytes_of(now, new_exact.ranges).empty());
    CHECK(sim.fs.list(kDir) == std::vector<std::string>{"song.wav"});
    CHECK(info_values(r.model, Field::Comment) == std::vector<std::string>{std::string(3000, 'c')});
    CHECK(r.identity == identity_in(sim.fs, kWavFile));
}

// M4 AIFF Task 5: an AIFF file goes through the same two strategies; the rebuild carries a PatchField (the FORM size, big endian).
namespace {

Result save_aiff(Vfs& vfs, const Identity& recorded, const AiffOriginal& o) {
    Result r;
    CallContext context(nullptr);
    r.status = status_of(
        [&] { r.report = execute_save(vfs, kAiffFile, recorded, o.aiff.model(), o.exact, o.plan, ConfigValues(), context, r.model, r.identity, fixed()); },
        &r.message);
    return r;
}

std::vector<std::string> aiff_text_values(const FileModel& m, Field f) {
    for (const TagInstance& t : m.tags)
        if (t.type == TagType::AiffText) return field_values(t, f);
    return {};
}

Bytes aiff_original_bytes() {
    namespace rb = testsupport::riffb;
    return rb::file(rb::Form::Aiff, {rb::comm(2, 500, 16, 44100), rb::text("NAME", "Old"), rb::Chunk{"JUNK", Bytes(100), {}},
                                     rb::ssnd(rb::pcm_payload(500, 2, 16, true, true))});
}

Bytes ssnd_payload_of(const Bytes& file) {
    const aiffwrite::Form form = aiffwrite::parse_form(file);
    const aiffwrite::ParsedChunk* c = aiffwrite::find(form, "SSND");
    REQUIRE(c != nullptr);
    return aiffwrite::payload(file, *c);
}

}  // namespace

TEST_CASE("executor: an AIFF title in place", "[executor]") {
    const AiffOriginal o(aiff_original_bytes(), title("A longer title"));
    REQUIRE(o.plan.mode == PlanMode::InPlace);
    Sim sim(kAiffFile, o.bytes);
    const Identity recorded = identity_in(sim.fs, kAiffFile);
    const Result r = save_aiff(sim.fs, recorded, o);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::InPlace);
    CHECK(r.report.strategy == WriteStrategy::InPlaceOnly);

    const Bytes now = sim.fs.contents(kAiffFile);
    CHECK(now == o.expected());
    CHECK(now.size() == o.bytes.size());
    CHECK(ssnd_payload_of(now) == ssnd_payload_of(o.bytes));
    CHECK(bytes_of(now, o.exact.ranges) == bytes_of(o.bytes, o.exact.ranges));   // the audio digest is unchanged
    CHECK_FALSE(bytes_of(now, o.exact.ranges).empty());
    CHECK(sim.fs.list(kDir) == std::vector<std::string>{"song.aiff"});
    CHECK(aiff_text_values(r.model, Field::Title) == std::vector<std::string>{"A longer title"});
    CHECK(r.identity == identity_in(sim.fs, kAiffFile));
}

TEST_CASE("executor: an AIFF rebuild with its FORM size", "[executor]") {
    const AiffOriginal o(aiff_original_bytes(), [] {
        EditSet e;
        e.set(Field::Comment, std::string(3000, 'c'));
        return e;
    }());
    REQUIRE(o.plan.mode == PlanMode::Rebuild);
    REQUIRE_FALSE(o.plan.patches.empty());
    Sim sim(kAiffFile, o.bytes);
    const Identity recorded = identity_in(sim.fs, kAiffFile);
    const Result r = save_aiff(sim.fs, recorded, o);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::Rebuild);
    CHECK(r.report.strategy == WriteStrategy::AlwaysRebuild);

    const Bytes now = sim.fs.contents(kAiffFile);
    CHECK(now == o.expected());
    CHECK(now.size() > o.bytes.size());
    CHECK(aiffwrite::parse_form(now).size == now.size() - 8);
    CHECK(ssnd_payload_of(now) == ssnd_payload_of(o.bytes));
    const aiffwrite::Aiff written{Bytes(now)};
    const AudioRanges new_exact = AiffOriginal::exact_of(written);
    CHECK(bytes_of(now, new_exact.ranges) == bytes_of(o.bytes, o.exact.ranges));
    CHECK_FALSE(bytes_of(now, new_exact.ranges).empty());
    CHECK(sim.fs.list(kDir) == std::vector<std::string>{"song.aiff"});
    CHECK(aiff_text_values(r.model, Field::Comment) == std::vector<std::string>{std::string(3000, 'c')});
    CHECK(r.identity == identity_in(sim.fs, kAiffFile));
}

// Found by fuzz_write on a FLAC file: with the 32 tags that the reader accepts (31 Lyrics3 v1 tags and an ID3v1 tag behind the frames) and no Vorbis comment,
// the new comment block is the 33rd tag, which the reader refuses once the file is written.  That is a failed verification with the original in place, not a
// bare LimitExceeded (which the in-place path used to report as WriteFailed).  The window is empty (a comment is inserted), so the plan is always a rebuild.
TEST_CASE("executor: a written FLAC file that exceeds the tag limit is a failed verification and the original stays", "[executor]") {
    namespace mb = testsupport::mpegb;
    Bytes bytes = flacwrite::flac_stream({flacwrite::fb::padding(40)});
    for (int i = 0; i < 31; ++i) bytes = mb::cat({bytes, mb::text("LYRICSBEGIN"), mb::text("lyrics"), mb::text("LYRICSEND")});
    bytes = mb::cat({bytes, mb::id3v1()});
    for (const WriteStrategy strategy : {WriteStrategy::Auto, WriteStrategy::AlwaysRebuild}) {
        INFO(static_cast<int>(strategy));
        ConfigValues planner;
        planner.assign_int(AG4_OPT_WRITE, static_cast<int64_t>(strategy));
        const FlacOriginal o(bytes, title("New"), planner);
        REQUIRE(o.flac.model().tags.size() == 32);   // the reader's limit
        REQUIRE(o.flac.vorbis_tag() == nullptr);
        REQUIRE(o.plan.mode == PlanMode::Rebuild);
        Sim sim(kFlacFile, o.bytes);
        const Identity recorded = identity_in(sim.fs, kFlacFile);
        const Result r = save_flac(sim.fs, recorded, o);
        INFO(r.message);
        CHECK(r.status == AG4_VERIFICATION_FAILED);
        CHECK(sim.fs.contents(kFlacFile) == o.bytes);
        CHECK(sim.fs.list(kDir) == std::vector<std::string>{"song.flac"});
    }
    // an in-place save is not reachable: a missing comment block is an insertion
    ConfigValues in_place_only;
    in_place_only.assign_int(AG4_OPT_WRITE, static_cast<int64_t>(WriteStrategy::InPlaceOnly));
    CHECK_THROWS_AS(FlacOriginal(bytes, title("New"), in_place_only), Failure);
}

// Found by fuzz_write: the planner copies the audio in the pieces of the reader's ranges (a Xing frame, a run after a gap), while the exact ranges are
// merged where they touch, so one exact range can lie across two Copy steps that follow each other in the original.
TEST_CASE("executor: an audio range across two adjacent Copy steps is moved with them, in place and rebuild", "[executor]") {
    for (const bool grow : {false, true}) {
        const std::string which = grow ? "rebuild" : "in place";   // INFO(a ? b : c) does not parse in Catch2
        INFO(which);
        const Original o(example_file(), title(grow ? std::string(5000, 'x') : std::string("New")));
        REQUIRE(o.plan.mode == (grow ? PlanMode::Rebuild : PlanMode::InPlace));
        WritePlan split = o.plan;
        size_t at = split.steps.size();
        for (size_t i = 0; i < split.steps.size(); ++i)
            if (split.steps[i].kind == StepKind::Copy && split.steps[i].source.offset == kTag && split.steps[i].source.length == kAudio) at = i;
        REQUIRE(at < split.steps.size());
        Step second = split.steps[at];
        split.steps[at].source.length = 4000;
        second.source.offset += 4000;
        second.source.length -= 4000;
        split.steps.insert(split.steps.begin() + static_cast<std::ptrdiff_t>(at) + 1, second);
        REQUIRE(o.exact.ranges.size() == 1);   // one exact range over both pieces

        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        const Result r = save(sim.fs, kFile, recorded, o, split);
        INFO(r.message);
        REQUIRE(r.status == AG4_OK);
        CHECK(sim.fs.contents(kFile) == o.expected());
        CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
    }
}

// Found by fuzz_write (a file with a stray frame header and no chain of frames): no exact audio range, nothing to protect.
TEST_CASE("executor: a file without exact audio ranges is not written, whatever the plan", "[executor]") {
    for (const bool grow : {false, true}) {
        const std::string which = grow ? "rebuild" : "in place";
        INFO(which);
        const Original o(example_file(), title(grow ? std::string(5000, 'x') : std::string("New")));
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        CallContext context(nullptr);
        FileModel model;
        Identity identity;
        std::string message;
        const ag4_status status = status_of(
            [&] { (void)execute_save(sim.fs, kFile, recorded, o.mp3.model(), AudioRanges{}, o.plan, ConfigValues(), context, model, identity, fixed()); },
            &message);
        INFO(message);
        CHECK(status == AG4_UNSUPPORTED);
        CHECK(sim.fs.contents(kFile) == o.bytes);
        CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
    }
}

// The edits and the configuration that fuzz_write derived from the control bytes 6b 20 73 69 70 6f 97 00 of its two stored inputs below.
EditSet fuzz_edits() {
    EditSet edits;
    edits.set(Field::Artist, "a");
    edits.remove(Field::Album);
    edits.remove(Field::Title);
    edits.set(Field::Lyrics, "l");
    return edits;
}

ConfigValues fuzz_config(int64_t secondary_tags = AG4_SECONDARY_REMOVE) {
    return config_with({{AG4_OPT_ID3V2_VERSION, 4}, {AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF16}, {AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD},
                        {AG4_OPT_SECONDARY_TAGS, secondary_tags}, {AG4_OPT_VERIFY, AG4_VERIFY_FULL}, {AG4_OPT_SYNC_TO_DISK, 1},
                        {AG4_OPT_PADDING_ID3V2, 1792}, {AG4_OPT_MAX_PADDING, 65536}});
}

Bytes fuzz_file(const char* name) {
    const Bytes input = testsupport::read_file(std::filesystem::path(AG4_TEST_DATA_DIR) / "fuzz" / "fuzz_write" / name);
    return Bytes(input.begin() + 8, input.end());   // eight control bytes of the fuzz target, then the file
}

// The status and the message of plan_mpeg_save for `edits` on the original (AG4_OK and "" when it makes a plan).
std::pair<ag4_status, std::string> planner_refusal(const Original& o, const EditSet& edits, const ConfigValues& config) {
    const MemorySource src = o.mp3.source();
    try {
        (void)plan_mpeg_save(o.mp3.model(), src, edits, config);
    } catch (const Failure& f) {
        return {f.status(), f.what()};
    }
    return {AG4_OK, ""};
}

// The plan plan_mpeg_save would make with SecondaryTags Remove, built by hand: its plan with SecondaryTags Leave (the same steps but one), and the Copy
// of the ID3v1 tag at the end made the Removed step that Remove gives (OutsideRegions::step).  Check B refuses that plan in the planner; the executor
// must refuse it on its own as well.
WritePlan with_id3v1_removed(const Original& o, const EditSet& edits, const ConfigValues& leave) {
    const MemorySource src = o.mp3.source();
    WritePlan plan = plan_mpeg_save(o.mp3.model(), src, edits, leave);
    ByteRange v1{};
    for (const TagInstance& t : o.mp3.model().tags)
        if (t.type == TagType::Id3v1) v1 = t.range;
    REQUIRE(v1.length > 0);
    bool replaced = false;
    for (Step& s : plan.steps)
        if (s.kind == StepKind::Copy && s.source.offset == v1.offset && s.source.length == v1.length) {
            s = removed_step(v1, RangeKind::Tag, "SecondaryTagPolicy::Remove");
            replaced = true;
        }
    REQUIRE(replaced);
    plan.mode = PlanMode::Rebuild;
    return plan;
}

const std::string kNotReadBack = "the tags at the end of the file would not read back as written";

// Found by fuzz_write: a file of a few frames behind a tag that grows is, once written, a file whose frames lie past the first half of the data, where the
// reader looks for a run of frames.  The save must find that out before it replaces anything and say VerificationFailed, not hand over the reader's error.
// Since check B (the owner's decision of 2026-11-06) the planner refuses this save first: without the ID3v1 tag (SecondaryTags Remove) a "TAG" in the
// data behind the audio stands 128 bytes before the end, so the tags at the end would not read back as written.  The plan built by hand with the same
// steps keeps the refusal of the executor tested.
TEST_CASE("executor: a new file that the reader does not take for MPEG audio is a failed verification, the original stays", "[executor]") {
    const Original o(fuzz_file("new_file_not_recognised_few_frames.bin"), EditSet{});
    Sim sim(o.bytes);
    const auto [status, message] = planner_refusal(o, fuzz_edits(), fuzz_config());
    CHECK(status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(message == kNotReadBack);
    CHECK(sim.fs.contents(kFile) == o.bytes);

    const Identity recorded = identity_in(sim.fs, kFile);
    const Result r = save(sim.fs, kFile, recorded, o, with_id3v1_removed(o, fuzz_edits(), fuzz_config(AG4_SECONDARY_LEAVE)), fuzz_config());
    INFO(r.message);
    CHECK(r.status == AG4_VERIFICATION_FAILED);
    CHECK(r.message.find("no MPEG audio frames") != std::string::npos);
    CHECK(sim.fs.contents(kFile) == o.bytes);
    CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
}

// Found by fuzz_write: junk among the frames and a tag that grows.  The reader finds 22 frames in the original and 3 in the new file (the audio lies behind
// the first half of the data now), so the new file does not prove to hold the same audio.  The save says VerificationFailed and the original stays.
// Since check B (the owner's decision of 2026-11-06) the planner refuses this save first: without the ID3v1 tag the junk at the end reads as a Lyrics3
// v1 and an ID3v1 tag.  The plan built by hand with the same steps keeps the refusal of the executor tested.
TEST_CASE("executor: a file whose frames the reader finds elsewhere once the tag has grown is a failed verification, the original stays", "[executor]") {
    const Original o(fuzz_file("estimated_samples_junk_between_frames.bin"), EditSet{});
    REQUIRE_FALSE(o.mp3.model().audio.samples_exact);
    Sim sim(o.bytes);
    const auto [status, message] = planner_refusal(o, fuzz_edits(), fuzz_config());
    CHECK(status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(message == kNotReadBack);
    CHECK(sim.fs.contents(kFile) == o.bytes);

    const Identity recorded = identity_in(sim.fs, kFile);
    const Result r = save(sim.fs, kFile, recorded, o, with_id3v1_removed(o, fuzz_edits(), fuzz_config(AG4_SECONDARY_LEAVE)), fuzz_config());
    INFO(r.message);
    CHECK(r.status == AG4_VERIFICATION_FAILED);
    CHECK(sim.fs.contents(kFile) == o.bytes);
    CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
}

TEST_CASE("executor: KeepModificationTime keeps the time of the original, SyncToDisk off still syncs the new file", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    Sim sim(o.bytes);
    sim.fs.set_meta(kFile, SimFs::Meta{0644, {}, 4242, false});
    const Identity recorded = identity_in(sim.fs, kFile);
    TapVfs tap(sim.fs);
    const Result r = save(tap, recorded, o, config_with({{AG4_OPT_KEEP_MODIFICATION_TIME, 1}, {AG4_OPT_SYNC_TO_DISK, 0}}));
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(sim.fs.meta(kFile).mtime == 4242);
    const std::string temp = "/d/.song.mp3.ag4-0000000000000001.tmp";
    CHECK(tap.first("sync " + temp) >= 0);
    CHECK(tap.first("sync " + temp) < tap.first("replace"));
    CHECK(tap.lines("sync_directory").empty());
}

TEST_CASE("executor: Verify Structure parses and checks the tag regions without the second pass over the audio", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    const Result r = save(sim.fs, recorded, o, config_with({{AG4_OPT_VERIFY, AG4_VERIFY_STRUCTURE}}));
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(sim.fs.contents(kFile) == o.expected());
}

// An ID3v2 tag, a Xing frame that gives the number of samples (so the model of the new file does not show a lost frame), and the frames of audio_10000().
Bytes tag_and_xing_audio() {
    mb::FrameSpec s;
    s.sample_rate = 48000;
    mb::XingSpec x;
    x.frames = 26;
    x.bytes = 10000;
    return mb::cat({id3v2_tag(kTag), mb::xing_frame(s, x), audio_10000()});
}

// The bytes "TAG+" 227 bytes in front of `id3v1_at`, inside the last frame: nothing as long as no "TAG" stands at `id3v1_at`, an enhanced tag that
// swallows the end of the audio as soon as one does (found by fuzz_write).
Bytes with_tag_plus_in_the_last_frame(Bytes b, size_t id3v1_at) {
    const std::string marker = "TAG+";
    for (size_t i = 0; i < marker.size(); ++i) b[id3v1_at - 227 + i] = static_cast<std::byte>(marker[i]);
    return b;
}

TagEdits adding_id3v1() {
    TagEdits e;
    const uint64_t id = uint64_t{1} << 41;
    e.add_new(id, TagType::Id3v1);
    e.of(id).changes.emplace_back(FieldEdit{Field::Title, std::string("New")});
    return e;
}

// Since check B (the owner's decision of 2026-11-06) the planner refuses the new ID3v1 tag first: the reader would take it together with the "TAG+" in the
// last frame for an enhanced tag of 355 bytes, not the 128 bytes the plan places.  The executor gets the plan of the same file without those four bytes
// (the same steps: the layout of both files is the same, the four bytes lie inside the audio), so its refusal stays tested.
TEST_CASE("executor: a rebuild after which the reader takes the end of the audio for a tag is refused at every Verify level", "[executor]") {
    const Bytes clean = tag_and_xing_audio();
    const auto plan_of = [](const Original& o) {
        const MemorySource src = o.mp3.source();
        return plan_mpeg_tags(o.mp3.model(), src, adding_id3v1(), ConfigValues());
    };
    const auto verify = GENERATE(int64_t{AG4_VERIFY_STRUCTURE}, int64_t{AG4_VERIFY_FULL});
    INFO("Verify " << verify);

    const Original o(with_tag_plus_in_the_last_frame(clean, clean.size()), EditSet{});
    REQUIRE_FALSE(o.exact.ranges.empty());
    REQUIRE(o.exact.ranges.back().end() == clean.size());
    Sim sim(o.bytes);
    try {
        (void)plan_of(o);
        FAIL("expected the planner to refuse");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(std::string(f.what()) == kNotReadBack);
    }
    CHECK(sim.fs.contents(kFile) == o.bytes);

    const Original plain(clean, EditSet{});
    const WritePlan plan_plain = plan_of(plain);
    REQUIRE(plain.mp3.model().layout.children.size() == o.mp3.model().layout.children.size());
    const Identity recorded = identity_in(sim.fs, kFile);
    const Result r = save(sim.fs, kFile, recorded, o, plan_plain, config_with({{AG4_OPT_VERIFY, verify}}));
    INFO(r.message);
    CHECK(r.status == AG4_VERIFICATION_FAILED);
    CHECK(sim.fs.contents(kFile) == o.bytes);
    CHECK(sim.fs.list(kDir).size() == 1);

    // the same file without those four bytes: the same tag is written, nothing is refused because of the check
    Sim sim_plain(plain.bytes);
    const Identity recorded_plain = identity_in(sim_plain.fs, kFile);
    const Result ok = save(sim_plain.fs, kFile, recorded_plain, plain, plan_plain, config_with({{AG4_OPT_VERIFY, verify}}));
    INFO(ok.message);
    CHECK(ok.status == AG4_OK);
    CHECK(sim_plain.fs.contents(kFile) == apply_plan(plan_plain, plain.bytes));
}

TEST_CASE("executor: Verify Structure refuses to remove an ID3v1 tag when the last frame ends in the bytes of another one", "[executor]") {
    // the shape of a file of the corpus: without the real tag the reader takes the stale one for the tag, and it cuts the frame
    Bytes audio = tag_and_xing_audio();
    const Bytes stale = id3v1_tag("Stale");
    // Since check B (the owner's decision of 2026-11-06) the planner refuses this first: the stale tag would read as the ID3v1 tag at the end.  The plan
    // built by hand with the same steps keeps the refusal of the executor tested.
    std::copy(stale.begin(), stale.end(), audio.end() - 128);
    const Original o(mb::cat({audio, id3v1_tag("Real")}), EditSet{});
    REQUIRE(o.exact.ranges.back().end() == audio.size());
    Sim sim(o.bytes);
    const auto [status, message] = planner_refusal(o, title("New"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE}}));
    CHECK(status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(message == kNotReadBack);
    CHECK(sim.fs.contents(kFile) == o.bytes);

    const Identity recorded = identity_in(sim.fs, kFile);
    const WritePlan plan = with_id3v1_removed(o, title("New"), config_with({{AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE}}));
    const Result r = save(sim.fs, kFile, recorded, o, plan, config_with({{AG4_OPT_VERIFY, AG4_VERIFY_STRUCTURE}}));
    INFO(r.message);
    CHECK(r.status == AG4_VERIFICATION_FAILED);
    CHECK(sim.fs.contents(kFile) == o.bytes);
}

TEST_CASE("executor: Verify Structure refuses an in-place write after which the reader takes the end of the audio for a tag, and writes the bytes back", "[executor]") {
    const Bytes audio = tag_and_xing_audio();
    const Bytes clean = mb::cat({audio, Bytes(128, std::byte{0})});
    const Original o(with_tag_plus_in_the_last_frame(clean, audio.size()), EditSet{});
    REQUIRE(o.exact.ranges.back().end() == audio.size());
    WritePlan plan;
    plan.old_size = o.bytes.size();
    plan.mode = PlanMode::InPlace;
    plan.steps.push_back(copy_step(ByteRange{0, audio.size()}, RangeKind::Audio));
    plan.steps.push_back(emit_step(ByteRange{audio.size(), 128}, RangeKind::Opaque, id3v1_tag()));
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    const Result r = save(sim.fs, kFile, recorded, o, plan, config_with({{AG4_OPT_VERIFY, AG4_VERIFY_STRUCTURE}}));
    INFO(r.message);
    CHECK(r.status == AG4_VERIFICATION_FAILED);
    CHECK(sim.fs.contents(kFile) == o.bytes);
}

TEST_CASE("executor: a plan of Copy steps only writes nothing and makes no call of the Vfs", "[executor]") {
    const Original o(example_file(), EditSet{});
    REQUIRE(all_copies(o.plan));
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    InjectingVfs counting(sim.fs);
    const Result r = save(counting, recorded, o);
    REQUIRE(r.status == AG4_OK);
    CHECK(counting.calls() == 0);
    CHECK(r.report.kind == SaveKind::None);
    CHECK(r.report.strategy == WriteStrategy::Auto);
    CHECK(r.report.bytes_written == 0);
    CHECK(r.identity == recorded);
    CHECK(values(r.model, Field::Title) == std::vector<std::string>{"Old title"});
    CHECK(sim.fs.contents(kFile) == o.bytes);
    CHECK(sim.fs.pending_count() == 0);
}

TEST_CASE("executor: a plan that only removes bytes is written although changed_bytes() is 0", "[executor]") {
    const Original o(example_file(), EditSet{});
    WritePlan plan = o.plan;
    REQUIRE(plan.steps.back().source.offset == kId3v1At);
    plan.steps.back() = removed_step(ByteRange{kId3v1At, 128}, RangeKind::Tag, "SecondaryTagPolicy::Remove");
    plan.mode = PlanMode::Rebuild;
    REQUIRE(plan.changed_bytes() == 0);
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    const Result r = save(sim.fs, kFile, recorded, o, plan);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(r.report.kind == SaveKind::Rebuild);
    CHECK(sim.fs.contents(kFile) == slice(o.bytes, 0, kId3v1At));
    CHECK(v1_values(r.model, Field::Title).empty());
}

TEST_CASE("executor: the plan is verified before anything happens", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    InjectingVfs counting(sim.fs);
    for (const WritePlan& broken : {broken_drop_byte(o.plan), broken_move_audio(o.plan, o.exact)}) {
        const Result r = save(counting, kFile, recorded, o, broken);
        CHECK(r.status == AG4_INTERNAL);
    }
    WritePlan claims_in_place = o.plan;   // not in-place capable
    claims_in_place.mode = PlanMode::InPlace;
    CHECK(save(counting, kFile, recorded, o, claims_in_place).status == AG4_INTERNAL);
    CHECK(counting.calls() == 0);
    CHECK(sim.fs.contents(kFile) == o.bytes);
}

TEST_CASE("executor: a plan made for another size than the recorded identity is an internal error, not a file change", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    Sim sim(o.bytes);
    Identity recorded = identity_in(sim.fs, kFile);
    recorded.stat.size += 1;
    const Result r = save(sim.fs, kFile, recorded, o, o.plan);
    CHECK(r.status == AG4_INTERNAL);
    CHECK(sim.fs.contents(kFile) == o.bytes);
    CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
}

TEST_CASE("executor: plan.mode alone decides, not the configuration", "[executor]") {
    SECTION("an in-place capable plan whose mode is Rebuild is rebuilt") {
        const Original o(example_file(), title("New"));
        WritePlan plan = o.plan;
        REQUIRE(plan.in_place_capable());
        plan.mode = PlanMode::Rebuild;   // what the planner decides for AlwaysRebuild
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        TapVfs tap(sim.fs);
        const Result r = save(tap, kFile, recorded, o, plan);   // the executor's configuration says Auto
        REQUIRE(r.status == AG4_OK);
        CHECK(r.report.kind == SaveKind::Rebuild);
        CHECK(tap.first("create_exclusive") >= 0);
        CHECK(sim.fs.contents(kFile) == o.expected());
    }
    SECTION("an InPlace plan is written in place although the configuration says AlwaysRebuild") {
        const Original o(example_file(), title("New"));
        REQUIRE(o.plan.mode == PlanMode::InPlace);
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        TapVfs tap(sim.fs);
        const Result r = save(tap, recorded, o, config_with({{AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}}));
        REQUIRE(r.status == AG4_OK);
        CHECK(r.report.kind == SaveKind::InPlace);
        CHECK(tap.first("create_exclusive") < 0);
    }
}

TEST_CASE("executor: FileChanged when the file changed since the analysis, before or after the lock", "[executor]") {
    for (const bool in_place : {true, false}) {
        DYNAMIC_SECTION((in_place ? "in place" : "rebuild")) {
            const Original o(example_file(), title(in_place ? std::string("New") : std::string(5000, 'x')));
            REQUIRE((o.plan.mode == PlanMode::InPlace) == in_place);
            Sim sim(o.bytes);
            const Identity recorded = identity_in(sim.fs, kFile);
            const Bytes changed_byte{std::byte{0x77}};

            SECTION("changed before the save (one byte in the middle of the audio, same size)") {
                sim.fs.open_readwrite(kFile)->write_at(kTag + kAudio / 2, changed_byte);
                const Bytes before = sim.fs.contents(kFile);
                TapVfs tap(sim.fs);
                const Result r = save(tap, recorded, o);
                CHECK(r.status == AG4_FILE_CHANGED);
                CHECK(tap.lines("open_readwrite").empty());   // found by the first check
                CHECK(sim.fs.contents(kFile) == before);
            }
            SECTION("changed between the first check and the lock (concept 4.3)") {
                TapVfs tap(sim.fs);
                bool done = false;
                tap.before = [&](const std::string& op, const Path&) {
                    if (op == "open_readwrite" && !done) {
                        done = true;
                        sim.fs.open_readwrite(kFile)->write_at(kTag + kAudio / 2, changed_byte);
                    }
                };
                const Bytes expected_after = [&] {
                    Bytes b = o.bytes;
                    b[kTag + kAudio / 2] = std::byte{0x77};
                    return b;
                }();
                const Result r = save(tap, recorded, o);
                CHECK(r.status == AG4_FILE_CHANGED);
                CHECK(done);
                CHECK(tap.lines("write").empty());
                CHECK(sim.fs.contents(kFile) == expected_after);
            }
            SECTION("gone") {
                sim.fs.remove(kFile);
                CHECK(save(sim.fs, recorded, o).status == AG4_FILE_CHANGED);
            }
            CHECK(sim.names().size() <= 1);
            CHECK_FALSE(claimed(recorded));
        }
    }
}

TEST_CASE("executor: Locked when another save of the same file holds the registry claim", "[executor]") {
    for (const bool in_place : {true, false}) {
        DYNAMIC_SECTION((in_place ? "in place" : "rebuild")) {
            const Original o(example_file(), title(in_place ? std::string("New") : std::string(5000, 'x')));
            Sim sim(o.bytes);
            sim.fs.link(kFile, "/d/second-name.mp3");   // the other save goes through another name: the registry key is the file
            const Identity recorded = identity_in(sim.fs, kFile);
            {
                const WriteRegistry::Claim other = process_write_registry().claim(file_id_of(recorded.stat), 0);
                TapVfs tap(sim.fs);
                const Result r = save(tap, recorded, o, config_with({{AG4_OPT_ALLOW_BREAKING_HARD_LINKS, 1}}));
                CHECK(r.status == AG4_LOCKED);
                CHECK(tap.lines("open_readwrite").empty());
                CHECK(sim.fs.contents(kFile) == o.bytes);
                CHECK(sim.names().size() == 2);
            }
            CHECK_FALSE(claimed(recorded));
            // and the claim of the failed save did not stay behind: the next save works
            CHECK(save(sim.fs, recorded, o, config_with({{AG4_OPT_ALLOW_BREAKING_HARD_LINKS, 1}})).status == AG4_OK);
            CHECK_FALSE(claimed(recorded));
        }
    }
}

TEST_CASE("executor: the registry claim ends with every save, successful or not", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    TapVfs tap(sim.fs);
    bool seen_claimed = false;
    tap.before = [&](const std::string& op, const Path&) {
        if (op == "open_readwrite") seen_claimed = claimed(recorded);
    };
    tap.flip_write = 1;
    CHECK(save(tap, recorded, o).status == AG4_VERIFICATION_FAILED);
    CHECK(seen_claimed);   // held while the file is open for writing
    CHECK_FALSE(claimed(recorded));
}

TEST_CASE("executor: HardLinked for a rebuild of a file with two names, unless AllowBreakingHardLinks; in place is fine", "[executor]") {
    SECTION("rebuild refused") {
        const Original o(example_file(), title(std::string(5000, 'x')));
        Sim sim(o.bytes);
        sim.fs.link(kFile, "/d/other.mp3");
        const Identity recorded = identity_in(sim.fs, kFile);
        TapVfs tap(sim.fs);
        const Result r = save(tap, recorded, o);
        CHECK(r.status == AG4_HARD_LINKED);
        CHECK(tap.lines("open_readwrite").empty());
        CHECK(sim.fs.contents(kFile) == o.bytes);
        CHECK(sim.names() == std::vector<std::string>{"other.mp3", "song.mp3"});
        CHECK_FALSE(claimed(recorded));
    }
    SECTION("rebuild allowed: this name gets the new file, the other keeps the old one") {
        const Original o(example_file(), title(std::string(5000, 'x')));
        Sim sim(o.bytes);
        sim.fs.link(kFile, "/d/other.mp3");
        const Identity recorded = identity_in(sim.fs, kFile);
        const Result r = save(sim.fs, recorded, o, config_with({{AG4_OPT_ALLOW_BREAKING_HARD_LINKS, 1}}));
        INFO(r.message);
        REQUIRE(r.status == AG4_OK);
        CHECK(sim.fs.contents(kFile) == o.expected());
        CHECK(sim.fs.contents("/d/other.mp3") == o.bytes);
    }
    SECTION("in place changes both names") {
        const Original o(example_file(), title("New"));
        Sim sim(o.bytes);
        sim.fs.link(kFile, "/d/other.mp3");
        const Identity recorded = identity_in(sim.fs, kFile);
        const Result r = save(sim.fs, recorded, o);
        REQUIRE(r.status == AG4_OK);
        CHECK(sim.fs.contents("/d/other.mp3") == o.expected());
    }
}

TEST_CASE("executor: ReadOnlyFile for a read-only file, in place and rebuild", "[executor]") {
    for (const bool in_place : {true, false}) {
        DYNAMIC_SECTION((in_place ? "in place" : "rebuild")) {
            const Original o(example_file(), title(in_place ? std::string("New") : std::string(5000, 'x')));
            Sim sim(o.bytes);
            sim.fs.set_meta(kFile, SimFs::Meta{0444, {}, 0, true});
            const Identity recorded = identity_in(sim.fs, kFile);
            TapVfs tap(sim.fs);
            CHECK(save(tap, recorded, o).status == AG4_READ_ONLY_FILE);
            CHECK(tap.lines("open_readwrite").empty());
            CHECK(sim.fs.contents(kFile) == o.bytes);
            CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
        }
    }
}

TEST_CASE("executor: a symbolic link stays a link, the save works on its target", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    Sim sim(o.bytes);
    sim.fs.symlink("/d/link.mp3", kFile);
    const Identity recorded = identity_in(sim.fs, "/d/link.mp3");
    const Result r = save(sim.fs, "/d/link.mp3", recorded, o, o.plan);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    CHECK(sim.fs.facts("/d/link.mp3").is_symlink);
    CHECK(sim.fs.contents(kFile) == o.expected());
    CHECK(sim.names() == std::vector<std::string>{"link.mp3", "song.mp3"});
    CHECK(std::any_of(r.report.infos.begin(), r.report.infos.end(), [](const std::string& s) { return s.find("symbolic link") != std::string::npos; }));
}

TEST_CASE("executor: VerificationFailed when the disk took a write wrong; the original stays or is restored", "[executor]") {
    SECTION("rebuild, a byte of the audio copy spoiled: the original untouched, the temporary file removed") {
        const Original o(example_file(), title(std::string(5000, 'x')));
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        TapVfs tap(sim.fs);
        tap.flip_write = 1;   // write 0 is the new tag, write 1 the first block of the audio
        const Result r = save(tap, recorded, o, config_with({{AG4_OPT_COPY_BLOCK_SIZE, 4096}}));
        INFO(r.message);
        CHECK(r.status == AG4_VERIFICATION_FAILED);
        CHECK(sim.fs.contents(kFile) == o.bytes);
        CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
        CHECK(tap.first("remove /d/.song.mp3.ag4-0000000000000001.tmp") >= 0);
        CHECK(tap.lines("replace").empty());
        CHECK_FALSE(claimed(recorded));
    }
    SECTION("rebuild, a byte of the new tag spoiled, Verify Full and Structure") {
        for (const int64_t verify : {int64_t{AG4_VERIFY_FULL}, int64_t{AG4_VERIFY_STRUCTURE}}) {
            const Original o(example_file(), title(std::string(5000, 'x')));
            Sim sim(o.bytes);
            const Identity recorded = identity_in(sim.fs, kFile);
            TapVfs tap(sim.fs);
            tap.flip_write = 0;
            const Result r = save(tap, recorded, o, config_with({{AG4_OPT_VERIFY, verify}}));
            INFO(r.message);
            CHECK(r.status == AG4_VERIFICATION_FAILED);
            CHECK(sim.fs.contents(kFile) == o.bytes);
            CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
        }
    }
    SECTION("rebuild, the last byte of the ID3v1 tag spoiled (outside the audio and the ID3v2 tag)") {
        const Original o(example_file(), title(std::string(5000, 'x')));
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        SimFs copy = sim.fs;   // a dry run counts the writes
        TapVfs counting(copy);
        REQUIRE(save(counting, recorded, o).status == AG4_OK);
        const int64_t writes = static_cast<int64_t>(counting.lines("write").size());
        TapVfs tap(sim.fs);
        tap.flip_write = writes - 1;   // the block that holds the ID3v1 tag
        const Result r = save(tap, recorded, o);
        CHECK(r.status == AG4_VERIFICATION_FAILED);
        CHECK(sim.fs.contents(kFile) == o.bytes);
    }
    SECTION("in place: the frames spoiled; the original bytes are written back and synced") {
        const Original o(example_file(), title("New"));
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        TapVfs tap(sim.fs);
        tap.flip_write = 0;
        const Result r = save(tap, recorded, o);
        INFO(r.message);
        CHECK(r.status == AG4_VERIFICATION_FAILED);
        CHECK(r.message.find("written back") != std::string::npos);
        CHECK(sim.fs.contents(kFile) == o.bytes);
        CHECK(sim.fs.pending_count() == 0);
        // the restore: payload first, the header last, then the sync
        const std::vector<std::string> writes = tap.lines("write");
        REQUIRE(writes.size() == 6);
        CHECK(std::vector<std::string>(writes.begin() + 3, writes.end()) ==
              std::vector<std::string>{"write /d/song.mp3 10 4086", "write /d/song.mp3 14096 128", "write /d/song.mp3 0 10"});
        CHECK(tap.last("write") < tap.last("sync"));
        CHECK_FALSE(claimed(recorded));
    }
}

TEST_CASE("executor: WriteFailed on an I/O fault in the middle of an in-place write, the original restored", "[executor]") {
    const Original o(example_file(), title("New"));
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    // a dry run finds the calls; then a fault at each write and at the sync
    SimFs dry = sim.fs;
    InjectingVfs probe(dry);
    REQUIRE(save(probe, recorded, o).status == AG4_OK);
    std::vector<uint64_t> points;
    for (size_t i = 0; i < probe.log().size(); ++i)
        if (probe.log()[i] == Op::Write || probe.log()[i] == Op::Sync) points.push_back(i + 1);
    REQUIRE(points.size() == 4);   // three writes, one sync
    for (const uint64_t at : points) {
        for (const FaultKind kind : {FaultKind::Error, FaultKind::ShortWrite}) {
            if (!applicable(kind, probe.log()[static_cast<size_t>(at - 1)])) continue;
            DYNAMIC_SECTION("fault " << fault_name(kind) << " at call " << at << " (" << op_name(probe.log()[static_cast<size_t>(at - 1)]) << ")") {
                SimFs fs = sim.fs;
                InjectingVfs faulty(fs, Plan{at, kind, AG4_DISK_FULL});
                const Result r = save(faulty, recorded, o);
                INFO(r.message);
                CHECK(faulty.fired());
                CHECK(r.status == AG4_WRITE_FAILED);
                CHECK(r.message.find(ag4_status_name(AG4_DISK_FULL)) != std::string::npos);
                CHECK(fs.contents(kFile) == o.bytes);
                CHECK(fs.pending_count() == 0);
                CHECK_FALSE(claimed(recorded));
            }
        }
    }
}

TEST_CASE("executor: a fault in a rebuild leaves the original byte-identical and no temporary file", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    SimFs dry = sim.fs;
    InjectingVfs probe(dry);
    REQUIRE(save(probe, recorded, o, config_with({{AG4_OPT_COPY_BLOCK_SIZE, 4096}})).status == AG4_OK);
    // every call up to and including the replacement
    uint64_t replace_at = 0;
    for (size_t i = 0; i < probe.log().size(); ++i)
        if (probe.log()[i] == Op::Replace) replace_at = i + 1;
    REQUIRE(replace_at > 0);
    for (uint64_t at = 1; at <= replace_at; ++at) {
        DYNAMIC_SECTION("fault at call " << at << " (" << op_name(probe.log()[static_cast<size_t>(at - 1)]) << ")") {
            SimFs fs = sim.fs;
            InjectingVfs faulty(fs, Plan{at, FaultKind::Error, AG4_IO_ERROR});
            const Result r = save(faulty, recorded, o, config_with({{AG4_OPT_COPY_BLOCK_SIZE, 4096}}));
            INFO(r.message);
            CHECK(r.status != AG4_OK);
            CHECK(fs.contents(kFile) == o.bytes);
            CHECK(fs.list(kDir) == std::vector<std::string>{"song.mp3"});
            CHECK_FALSE(claimed(recorded));
        }
    }
}

TEST_CASE("executor: after the replacement nothing fails the save; a file that is not the one written gets no identity", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    SECTION("the directory sync fails: a warning, the new file is in place") {
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        SimFs dry = sim.fs;
        InjectingVfs probe(dry);
        REQUIRE(save(probe, recorded, o).status == AG4_OK);
        uint64_t at = 0;
        for (size_t i = 0; i < probe.log().size(); ++i)
            if (probe.log()[i] == Op::SyncDirectory) at = i + 1;
        REQUIRE(at > 0);
        InjectingVfs faulty(sim.fs, Plan{at, FaultKind::Error, AG4_IO_ERROR});
        const Result r = save(faulty, recorded, o);
        INFO(r.message);
        CHECK(faulty.fired());
        REQUIRE(r.status == AG4_OK);
        CHECK(std::any_of(r.report.warnings.begin(), r.report.warnings.end(), [](const std::string& s) { return s.find("directory") != std::string::npos; }));
        CHECK(sim.fs.contents(kFile) == o.expected());
        CHECK(r.identity == identity_in(sim.fs, kFile));
    }
    SECTION("another program changes the new file before its identity is taken: an empty identity, the next reopen sees FileChanged") {
        for (const bool in_place : {true, false}) {
            const Original p(example_file(), title(in_place ? std::string("New") : std::string(5000, 'x')));
            Sim sim(p.bytes);
            const Identity recorded = identity_in(sim.fs, kFile);
            TapVfs tap(sim.fs);
            int reads = 0;
            tap.before = [&](const std::string& op, const Path&) {
                if (op == "open_read" && ++reads == 2) {   // the first is the identity check, the second the identity of the written file
                    auto f = sim.fs.open_readwrite(kFile);
                    const Bytes b = sim.fs.contents(kFile);
                    f->write_at(b.size() - 1, Bytes{static_cast<std::byte>(static_cast<uint8_t>(b.back()) ^ 0xFF)});
                }
            };
            const Result r = save(tap, recorded, p);
            INFO(r.message);
            REQUIRE(r.status == AG4_OK);
            CHECK(reads == 2);
            CHECK(r.identity == Identity{});
            CHECK(std::any_of(r.report.warnings.begin(), r.report.warnings.end(), [](const std::string& s) { return s.find("FileChanged") != std::string::npos; }));
        }
    }
}

TEST_CASE("executor: an incomplete replacement with a backup name is repaired at once", "[executor]") {
    const Original o(example_file(), title(std::string(5000, 'x')));
    Sim sim(o.bytes);
    const Identity recorded = identity_in(sim.fs, kFile);
    ExecutorOptions options = fixed();
    options.use_backup = true;
    SECTION("success with a backup name: nothing left") {
        CallContext context(nullptr);
        FileModel model;
        Identity identity;
        TapVfs tap(sim.fs);
        const SaveReport report = execute_save(tap, kFile, recorded, o.mp3.model(), o.exact, o.plan, ConfigValues(), context, model, identity, options);
        CHECK(report.kind == SaveKind::Rebuild);
        CHECK(tap.first("replace /d/song.mp3 /d/.song.mp3.ag4-0000000000000001.tmp /d/.song.mp3.ag4-0000000000000001.bak") >= 0);
        CHECK(sim.fs.contents(kFile) == o.expected());
        CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
    }
    SECTION("ReplaceIncomplete: the backup is renamed back, the temporary file removed") {
        SimFs dry = sim.fs;
        InjectingVfs probe(dry);
        {
            CallContext context(nullptr);
            FileModel model;
            Identity identity;
            (void)execute_save(probe, kFile, recorded, o.mp3.model(), o.exact, o.plan, ConfigValues(), context, model, identity, options);
        }
        uint64_t replace_at = 0;
        for (size_t i = 0; i < probe.log().size(); ++i)
            if (probe.log()[i] == Op::Replace) replace_at = i + 1;
        InjectingVfs faulty(sim.fs, Plan{replace_at, FaultKind::ReplaceIncomplete, AG4_REPLACE_INCOMPLETE});
        CallContext context(nullptr);
        FileModel model;
        Identity identity;
        const ag4_status status =
            status_of([&] { (void)execute_save(faulty, kFile, recorded, o.mp3.model(), o.exact, o.plan, ConfigValues(), context, model, identity, options); });
        CHECK(faulty.fired());
        CHECK(status == AG4_REPLACE_INCOMPLETE);
        CHECK(sim.fs.contents(kFile) == o.bytes);
        CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
    }
}

TEST_CASE("executor: Cancelled before the replacement leaves the original byte-identical and no temporary file", "[executor]") {
    SECTION("rebuild: the last cancel point, the first one and one between the blocks of the copy") {
        for (const int which : {0, 1, 2, 3}) {
            const Original o(example_file(), title(std::string(5000, 'x')));
            Sim sim(o.bytes);
            const Identity recorded = identity_in(sim.fs, kFile);
            int calls = 0;   // a dry run counts the progress calls
            {
                SimFs dry = sim.fs;
                Watch d;
                const ag4_call_options call = with_progress(d);
                REQUIRE(save(dry, kFile, recorded, o, o.plan, config_with({{AG4_OPT_COPY_BLOCK_SIZE, 4096}}), &call).status == AG4_OK);
                calls = d.calls;
            }
            Watch w;
            w.fs = &sim.fs;
            w.original = o.bytes;
            if (which == 0) w.cancel_at = calls - 1;
            if (which == 3) w.cancel_at_end = true;   // the first call with done == total: the end of the verification
            if (which == 1) w.cancel_at = 0;
            if (which == 2) w.cancel_at = 2;
            const ag4_call_options call = with_progress(w);
            TapVfs tap(sim.fs);
            const Result r = save(tap, recorded, o, config_with({{AG4_OPT_COPY_BLOCK_SIZE, 4096}}), &call);
            INFO("cancel point " << which << ": " << r.message);
            CHECK(r.status == AG4_CANCELLED);
            CHECK(sim.fs.contents(kFile) == o.bytes);
            CHECK(sim.names() == std::vector<std::string>{"song.mp3"});
            CHECK(tap.lines("replace").empty());
            CHECK_FALSE(w.original_was_touched);
            CHECK_FALSE(claimed(recorded));
            if (which == 0) CHECK(tap.first("copy_metadata") >= 0);   // the very last moment
            if (which == 1) CHECK(tap.lines("create_exclusive").empty());
            if (which == 2) CHECK(tap.lines("sync").empty());   // stopped between the blocks of the copy, long before the sync
        }
    }
    SECTION("rebuild: no progress call after the replacement") {
        const Original o(example_file(), title(std::string(5000, 'x')));
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        Watch w;
        w.fs = &sim.fs;
        w.original = o.bytes;
        const ag4_call_options call = with_progress(w);
        const Result r = save(sim.fs, recorded, o, ConfigValues(), &call);
        REQUIRE(r.status == AG4_OK);
        CHECK(w.calls > 3);
        CHECK_FALSE(w.original_was_touched);
    }
    SECTION("in place: cancelled before the first write") {
        const Original o(example_file(), title("New"));
        Sim sim(o.bytes);
        const Identity recorded = identity_in(sim.fs, kFile);
        Watch w;
        w.cancel_at = 0;
        const ag4_call_options call = with_progress(w);
        TapVfs tap(sim.fs);
        const Result r = save(tap, recorded, o, ConfigValues(), &call);
        CHECK(r.status == AG4_CANCELLED);
        CHECK(tap.lines("write").empty());
        CHECK(sim.fs.contents(kFile) == o.bytes);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// The native Vfs in a temporary directory

namespace {

struct Native {
    testsupport::TempDir dir;
    std::unique_ptr<Vfs> vfs = make_native_vfs();
    std::string file;
    explicit Native(const Bytes& bytes) : file(testsupport::utf8(dir.path() / "song.mp3")) { testsupport::write_file(dir.path() / "song.mp3", bytes); }
    Identity identity() const { return record_identity(*FileSource::open(file)); }
    Bytes contents() const { return testsupport::read_file(dir.path() / "song.mp3"); }
    std::vector<std::string> names() const {
        std::vector<std::string> out;
        for (const auto& e : std::filesystem::directory_iterator(dir.path())) out.push_back(testsupport::utf8(e.path().filename()));
        std::sort(out.begin(), out.end());
        return out;
    }
};

}  // namespace

TEST_CASE("executor (native): in place, rebuild and nothing to write", "[executor][fs]") {
    SECTION("in place") {
        const Original o(example_file(), title("New"));
        Native n(o.bytes);
        const Identity recorded = n.identity();
        const Result r = save(*n.vfs, n.file, recorded, o, o.plan);
        INFO(r.message);
        REQUIRE(r.status == AG4_OK);
        CHECK(r.report.kind == SaveKind::InPlace);
        CHECK(n.contents() == o.expected());
        CHECK(n.names() == std::vector<std::string>{"song.mp3"});
        CHECK(r.identity == n.identity());
        CHECK(values(r.model, Field::Title) == std::vector<std::string>{"New"});
        CHECK_FALSE(claimed(recorded));
    }
    SECTION("rebuild, with the lock held on the original through the replacement") {
        const Original o(example_file(), title(std::string(5000, 'x')));
        Native n(o.bytes);
        const Identity recorded = n.identity();
        TapVfs tap(*n.vfs);
        int lock_probes = 0;
        ag4_status second_writer = AG4_OK;   // another writer, just before the replacement: refused while the executor holds the lock
        tap.before = [&](const std::string& op, const Path&) {
            if (op != "replace") return;
            ++lock_probes;
            second_writer = status_of([&] { (void)n.vfs->open_readwrite(n.file); });
        };
        const Result r = save(tap, n.file, recorded, o, o.plan, config_with({{AG4_OPT_COPY_BLOCK_SIZE, 4096}}));
        INFO(r.message);
        REQUIRE(r.status == AG4_OK);
        CHECK(r.report.kind == SaveKind::Rebuild);
        CHECK(lock_probes == 1);
        if (n.vfs->open_readwrite(n.file)->holds_lock()) CHECK((second_writer == AG4_LOCKED || second_writer == AG4_SHARING_VIOLATION));
        const Bytes now = n.contents();
        CHECK(now == o.expected());
        const MemorySource src(now);
        CHECK(bytes_of(now, compute_exact_audio_ranges(src, r.model, ConfigValues().limits()).ranges) == bytes_of(o.bytes, o.exact.ranges));
        CHECK(n.names() == std::vector<std::string>{"song.mp3"});
        CHECK(r.identity == n.identity());
        CHECK(r.identity.stat.size == o.plan.new_size());
    }
    SECTION("nothing to write") {
        const Original o(example_file(), EditSet{});
        Native n(o.bytes);
        const Identity recorded = n.identity();
        const Result r = save(*n.vfs, n.file, recorded, o, o.plan);
        REQUIRE(r.status == AG4_OK);
        CHECK(r.report.kind == SaveKind::None);
        CHECK(n.identity() == recorded);
        CHECK(n.contents() == o.bytes);
    }
}

TEST_CASE("executor (native): FileChanged, Locked, HardLinked, ReadOnlyFile", "[executor][fs]") {
    const Original rebuild(example_file(), title(std::string(5000, 'x')));
    const Original in_place(example_file(), title("New"));
    SECTION("FileChanged") {
        Native n(rebuild.bytes);
        const Identity recorded = n.identity();
        const Bytes changed{std::byte{0x77}};
        REQUIRE(testsupport::write_at(n.dir.path() / "song.mp3", kTag + kAudio / 2, changed));
        const Bytes before = n.contents();
        CHECK(save(*n.vfs, n.file, recorded, rebuild, rebuild.plan).status == AG4_FILE_CHANGED);
        CHECK(n.contents() == before);
        CHECK(n.names() == std::vector<std::string>{"song.mp3"});
    }
    SECTION("Locked: a second writer holds the file, and a second claim in this process") {
        for (const Original* o : {&rebuild, &in_place}) {
            Native n(o->bytes);
            const Identity recorded = n.identity();
            {
                const auto holder = n.vfs->open_readwrite(n.file);
                if (holder->holds_lock()) {
                    const ag4_status status = save(*n.vfs, n.file, recorded, *o, o->plan).status;
                    CHECK((status == AG4_LOCKED || status == AG4_SHARING_VIOLATION));
                }
            }
            {
                const WriteRegistry::Claim other = process_write_registry().claim(file_id_of(recorded.stat), 0);
                CHECK(save(*n.vfs, n.file, recorded, *o, o->plan).status == AG4_LOCKED);
            }
            CHECK(n.contents() == o->bytes);
            CHECK(n.names() == std::vector<std::string>{"song.mp3"});
            CHECK_FALSE(claimed(recorded));
        }
    }
    SECTION("HardLinked") {
        Native n(rebuild.bytes);
        std::error_code ec;
        std::filesystem::create_hard_link(n.dir.path() / "song.mp3", n.dir.path() / "other.mp3", ec);
        if (!ec) {
            const Identity recorded = n.identity();
            CHECK(save(*n.vfs, n.file, recorded, rebuild, rebuild.plan).status == AG4_HARD_LINKED);
            CHECK(n.contents() == rebuild.bytes);
            const Result r = save(*n.vfs, n.file, recorded, rebuild, rebuild.plan, config_with({{AG4_OPT_ALLOW_BREAKING_HARD_LINKS, 1}}));
            INFO(r.message);
            CHECK(r.status == AG4_OK);
            CHECK(n.contents() == rebuild.expected());
            CHECK(testsupport::read_file(n.dir.path() / "other.mp3") == rebuild.bytes);
        }
    }
    SECTION("ReadOnlyFile") {
        for (const Original* o : {&rebuild, &in_place}) {
            Native n(o->bytes);
            const auto p = n.dir.path() / "song.mp3";
            std::filesystem::permissions(p, std::filesystem::perms::owner_write | std::filesystem::perms::group_write | std::filesystem::perms::others_write,
                                         std::filesystem::perm_options::remove);
            const Identity recorded = n.identity();
            const ag4_status status = save(*n.vfs, n.file, recorded, *o, o->plan).status;
            std::filesystem::permissions(p, std::filesystem::perms::owner_write, std::filesystem::perm_options::add);
            CHECK(status == AG4_READ_ONLY_FILE);   // root on POSIX may write anyway: the tests do not run as root
            CHECK(n.contents() == o->bytes);
        }
    }
}

TEST_CASE("executor (native): VerificationFailed, Cancelled and WriteFailed leave the original and no temporary file", "[executor][fs]") {
    SECTION("VerificationFailed, rebuild and in place") {
        for (const bool in_place : {false, true}) {
            const Original o(example_file(), title(in_place ? std::string("New") : std::string(5000, 'x')));
            Native n(o.bytes);
            const Identity recorded = n.identity();
            TapVfs tap(*n.vfs);
            tap.flip_write = in_place ? 0 : 1;
            const Result r = save(tap, n.file, recorded, o, o.plan, config_with({{AG4_OPT_COPY_BLOCK_SIZE, 4096}}));
            INFO(r.message);
            CHECK(r.status == AG4_VERIFICATION_FAILED);
            CHECK(n.contents() == o.bytes);
            CHECK(n.names() == std::vector<std::string>{"song.mp3"});
        }
    }
    SECTION("Cancelled before the replacement") {
        const Original o(example_file(), title(std::string(5000, 'x')));
        Native n(o.bytes);
        const Identity recorded = n.identity();
        Watch w;
        w.cancel_at_end = true;
        const ag4_call_options call = with_progress(w);
        CHECK(save(*n.vfs, n.file, recorded, o, o.plan, ConfigValues(), &call).status == AG4_CANCELLED);
        CHECK(n.contents() == o.bytes);
        CHECK(n.names() == std::vector<std::string>{"song.mp3"});
        CHECK(n.identity() == recorded);
    }
    SECTION("WriteFailed in place: the header write fails, the frames are written back") {
        const Original o(example_file(), title("New"));
        Native n(o.bytes);
        const Identity recorded = n.identity();
        uint64_t header_write = 0;
        {
            Native dry(o.bytes);
            InjectingVfs probe(*dry.vfs);
            REQUIRE(save(probe, dry.file, dry.identity(), o, o.plan).status == AG4_OK);
            int writes = 0;
            for (size_t i = 0; i < probe.log().size(); ++i)
                if (probe.log()[i] == Op::Write && ++writes == 3) header_write = i + 1;
        }
        REQUIRE(header_write > 0);
        InjectingVfs faulty(*n.vfs, Plan{header_write, FaultKind::Error, AG4_IO_ERROR});
        const Result r = save(faulty, n.file, recorded, o, o.plan);
        INFO(r.message);
        CHECK(faulty.fired());
        CHECK(r.status == AG4_WRITE_FAILED);
        CHECK(n.contents() == o.bytes);
        CHECK(n.names() == std::vector<std::string>{"song.mp3"});
    }
}
