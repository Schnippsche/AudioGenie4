// SPDX-License-Identifier: LGPL-2.1-or-later
// M3 Task 7: the fault and crash sweeps of the executor (concept 6.7) on SimFs and on the native Vfs, and the negative tests: executors that are
// deliberately broken (without the sync before the replacement, without the cleanup of the temporary file, without the restore after a failed in-place
// write, with a write into the audio) must make the matching sweep report failures - a check that cannot fail is a bug.  The broken executors are the
// real one behind a TapVfs that drops one duty (tests/support/write_checks.hpp).
#include "catch2/catch_amalgamated.hpp"

#include "io/artifacts.hpp"
#include "io/file_source.hpp"
#include "io/native_vfs.hpp"
#include "session/call_context.hpp"
#include "support/executor_fixture.hpp"
#include "support/matrix.hpp"
#include "support/tempdir.hpp"
#include "support/write_checks.hpp"
#include "testing/sweep.hpp"
#include "write/executor.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

using namespace ag4;
using namespace writecheck;
using namespace execfix;

namespace {

// What a sweep runs: the save of `o.plan` on the file at `path`, whose recorded identity `identity()` gives (taken on the file system the sweep
// starts from, not through the injecting Vfs: the sweep counts only the calls of the executor).
// Format-neutral: the original of an MPEG file (/d/song.mp3) or of a native FLAC file (/d/song.flac), copied out of the fixtures.
struct Scenario {
    struct Fixture {
        Bytes bytes;
        FileModel model;
        AudioRanges exact;
        WritePlan plan;
    } o;
    Bytes expected;
    bool flac = false;
    bool wav = false;
    bool aiff = false;
    Path file = kFile;
    std::string name = "song.mp3";
    Scenario(Bytes bytes, const EditSet& edits) {
        const Original original(std::move(bytes), edits);
        o = Fixture{original.bytes, original.mp3.model(), original.exact, original.plan};
        expected = original.expected();
    }
    Scenario(Bytes bytes, const EditSet& edits, std::nullptr_t) : flac(true), file(kFlacFile), name("song.flac") {
        const FlacOriginal original(std::move(bytes), edits);
        o = Fixture{original.bytes, original.flac.model(), original.exact, original.plan};
        expected = original.expected();
    }
    Scenario(Bytes bytes, const EditSet& edits, int) : wav(true), file(kWavFile), name("song.wav") {
        const WavOriginal original(std::move(bytes), edits);
        o = Fixture{original.bytes, original.wav.model(), original.exact, original.plan};
        expected = original.expected();
    }
    Scenario(Bytes bytes, const EditSet& edits, const char*) : aiff(true), file(kAiffFile), name("song.aiff") {
        const AiffOriginal original(std::move(bytes), edits);
        o = Fixture{original.bytes, original.aiff.model(), original.exact, original.plan};
        expected = original.expected();
    }
};

Scenario rebuild_scenario() { return Scenario(example_file(), title(std::string(5000, 'x'))); }   // the tag grows: a rebuild
Scenario inplace_scenario() { return Scenario(example_file(), title("New title")); }              // the tag fits: in place

Bytes flac_file() { return flacwrite::flac_stream({flacwrite::fb::vorbis_comment("ref", {"TITLE=Old"}), flacwrite::fb::padding(300)}); }
Scenario flac_rebuild_scenario() {
    EditSet e;
    e.set(Field::Lyrics, std::string(5000, 'x'));   // the comment outgrows the padding: a rebuild
    return Scenario(flac_file(), e, nullptr);
}
Scenario flac_inplace_scenario() { return Scenario(flac_file(), title("New title"), nullptr); }   // the comment fits the padding: in place

Bytes wav_file() {
    namespace rb = testsupport::riffb;
    Bytes old_title;
    for (char c : std::string("Old")) old_title.push_back(static_cast<std::byte>(c));
    old_title.push_back(std::byte{0});
    return rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {rb::Chunk{"INAM", old_title, {}}}), rb::Chunk{"JUNK", Bytes(100), {}},
                                     rb::data(rb::pcm_payload(500, 2, 16))});
}
Scenario wav_rebuild_scenario() {
    EditSet e;
    e.set(Field::Comment, std::string(3000, 'c'));   // the INFO list outgrows its room: a rebuild whose plan patches the form size
    Scenario s(wav_file(), e, 0);
    REQUIRE_FALSE(s.o.plan.patches.empty());
    return s;
}
Scenario wav_inplace_scenario() { return Scenario(wav_file(), title("A longer title"), 0); }   // the list grows into the JUNK: in place

// A WAV file with an ID3v2 tag in front of the form and an ID3v1 tag behind it (K1, K1d).
Bytes wav_front_file(size_t front_length) {
    Bytes out = writecheck::id3v2_tag(front_length, "Old", "Old artist");
    const Bytes form = wav_file();
    out.insert(out.end(), form.begin(), form.end());
    const Bytes v1 = writecheck::id3v1_tag();
    out.insert(out.end(), v1.begin(), v1.end());
    return out;
}
Scenario wav_front_inplace_scenario() { return Scenario(wav_front_file(300), title("A longer title"), 0); }   // the front tag, the list and the ID3v1 tag fit
Scenario wav_front_rebuild_scenario() {
    EditSet e;
    e.set(Field::Comment, std::string(3000, 'c'));   // the front tag and the list grow: a rebuild that moves the form and patches its size
    Scenario s(wav_front_file(60), e, 0);
    REQUIRE_FALSE(s.o.plan.patches.empty());
    return s;
}

// The same four scenarios with an AIFF file (M4 AIFF Task 5): the plan of a rebuild carries a big-endian PatchField for the FORM size.
Bytes aiff_file() {
    namespace rb = testsupport::riffb;
    return rb::file(rb::Form::Aiff, {rb::comm(2, 500, 16, 44100), rb::text("NAME", "Old"), rb::text("AUTH", "Old artist"), rb::Chunk{"JUNK", Bytes(200), {}},
                                     rb::ssnd(rb::pcm_payload(500, 2, 16, true, true))});
}
Scenario aiff_rebuild_scenario() {
    EditSet e;
    e.set(Field::Comment, std::string(3000, 'c'));   // the text outgrows its room: a rebuild whose plan patches the FORM size
    Scenario s(aiff_file(), e, "aiff");
    REQUIRE_FALSE(s.o.plan.patches.empty());
    return s;
}
Scenario aiff_inplace_scenario() { return Scenario(aiff_file(), title("A longer title"), "aiff"); }   // the run grows into the JUNK: in place

// An AIFF file with an ID3v2 tag in front of the form and an ID3v1 tag behind it (K1, K1d).
Bytes aiff_front_file(size_t front_length) {
    Bytes out = writecheck::id3v2_tag(front_length, "Old", "Old artist");
    const Bytes form = aiff_file();
    out.insert(out.end(), form.begin(), form.end());
    const Bytes v1 = writecheck::id3v1_tag();
    out.insert(out.end(), v1.begin(), v1.end());
    return out;
}
Scenario aiff_front_inplace_scenario() { return Scenario(aiff_front_file(300), title("A longer title"), "aiff"); }
Scenario aiff_front_rebuild_scenario() {
    EditSet e;
    e.set(Field::Comment, std::string(3000, 'c'));
    Scenario s(aiff_front_file(60), e, "aiff");
    REQUIRE_FALSE(s.o.plan.patches.empty());
    return s;
}

std::string joined(const std::vector<std::string>& names) {
    std::string s;
    for (const std::string& n : names) s += (s.empty() ? "" : ",") + n;
    return s;
}

std::string first_failure(const SweepReport& report) {
    return report.failures.empty() ? std::string() : report.failures.front();   // INFO(a ? "" : b) does not parse in Catch2
}

bool any_failure_contains(const SweepReport& report, const std::string& text) {
    return std::any_of(report.failures.begin(), report.failures.end(), [&](const std::string& f) { return f.find(text) != std::string::npos; });
}

// The broken variants of the executor.
struct Defects {
    bool drop_sync = false;
    bool drop_remove = false;
    bool drop_writes_after_error = false;
    int64_t scribble_at = -1;
};

Operation save_op(const Scenario& s, const Path& path, const std::function<Identity()>& identity, Defects defects = {}) {
    return [&s, path, identity, defects](Vfs& vfs) {
        const Identity recorded = identity();
        TapVfs tap(vfs);
        tap.drop_sync = defects.drop_sync;
        tap.drop_remove = defects.drop_remove;
        tap.drop_writes_after_error = defects.drop_writes_after_error;
        tap.scribble_at = defects.scribble_at;
        CallContext context(nullptr);
        FileModel model;
        Identity identity_out;
        (void)execute_save(tap, path, recorded, s.o.model, s.o.exact, s.o.plan, ConfigValues(), context, model, identity_out, fixed());
    };
}

// The new file must parse and carry the audio of the original byte for byte (the audio bytes as a demuxer would see them), whichever tag it has.
std::string intact(const Bytes& content, const Scenario& s) {
    try {
        const AudioRanges ranges = s.flac  ? FlacOriginal::exact_of(flacwrite::Flac{Bytes(content)})
                                   : s.wav ? WavOriginal::exact_of(wavwrite::Wav{Bytes(content)})
                                   : s.aiff ? AiffOriginal::exact_of(aiffwrite::Aiff{Bytes(content)})
                                           : Original::exact_of(Mp3{Bytes(content)});
        if (bytes_of(content, ranges.ranges) != bytes_of(s.o.bytes, s.o.exact.ranges)) return "the audio differs from the original's";
    } catch (const Failure& e) {
        return std::string("the file does not parse: ") + e.what();
    } catch (const std::exception& e) {
        return std::string("the file does not parse: ") + e.what();
    }
    return {};
}

std::string fault_check(const Bytes& content, const std::vector<std::string>& names, const Outcome& outcome, const Scenario& s) {
    if (joined(names) != s.name) return "stray files: " + joined(names);
    if (outcome.threw) {
        if (content != s.o.bytes) return "the save failed but the file is not byte-identical to the original (" + std::to_string(content.size()) + " bytes)";
    } else if (content != s.expected) {
        return "the save succeeded but the file is not the new one";
    }
    return {};
}

// After a crash and the recovery of the next start: the original or the complete new file (rebuild); in place: nothing outside the Emit regions
// changed, so the audio is intact, whatever the tag looks like (concept 6.4).
std::string rebuild_crash_check(SimFs& after, const Scenario& s) {
    recover_directory(after, kDir);
    const Bytes content = after.contents(s.file);
    if (content != s.o.bytes && content != s.expected)
        return "after recovery the file is neither the original nor the new one (" + std::to_string(content.size()) + " bytes)";
    if (const std::string problem = intact(content, s); !problem.empty()) return problem;
    if (joined(after.list(kDir)) != s.name) return "stray files after recovery: " + joined(after.list(kDir));
    return {};
}

std::string inplace_crash_check(SimFs& after, const Scenario& s) {
    recover_directory(after, kDir);
    const Bytes content = after.contents(s.file);
    if (content.size() != s.o.bytes.size()) return "the size changed to " + std::to_string(content.size());
    uint64_t at = 0;
    for (const Step& step : s.o.plan.steps) {
        const uint64_t length = step.kind == StepKind::Emit ? step.source.length : step.kind == StepKind::Copy ? step.source.length : 0;
        if (step.kind == StepKind::Copy && !std::equal(content.begin() + static_cast<std::ptrdiff_t>(at), content.begin() + static_cast<std::ptrdiff_t>(at + length),
                                                        s.o.bytes.begin() + static_cast<std::ptrdiff_t>(step.source.offset)))
            return "bytes outside the tag regions changed at " + std::to_string(at);
        at += length;
    }
    if (bytes_of(content, s.o.exact.ranges) != bytes_of(s.o.bytes, s.o.exact.ranges)) return "the audio changed";
    if (joined(after.list(kDir)) != s.name) return "stray files after recovery: " + joined(after.list(kDir));
    return {};
}

SimFs fs_of(const Scenario& s) {
    Sim sim(s.file, s.o.bytes);
    return sim.fs;
}

std::function<Identity()> identity_of(const SimFs& initial, const Path& file) {
    SimFs copy = initial;
    const Identity id = identity_in(copy, file);
    return [id] { return id; };
}

SweepReport fault_sweep(const Scenario& s, Defects defects = {}) {
    const SimFs initial = fs_of(s);
    return sweep_faults(initial, save_op(s, s.file, identity_of(initial, s.file), defects), [&](const SimFs& after, const Outcome& outcome, const std::string&) {
        SimFs fs(after);
        return fault_check(fs.contents(s.file), fs.list(kDir), outcome, s);
    });
}

SweepReport crash_sweep(const Scenario& s, bool in_place, CrashCoverage coverage, Defects defects = {}) {
    const SimFs initial = fs_of(s);
    return sweep_crashes(
        initial, save_op(s, s.file, identity_of(initial, s.file), defects),
        [&](SimFs& after, const std::string&) { return in_place ? inplace_crash_check(after, s) : rebuild_crash_check(after, s); }, coverage);
}

void report_counts(const char* what, const SweepReport& report) {
    INFO(what << ": " << report.calls << " calls, " << report.cases << " cases");
    testsupport::note_finding(std::string("executor ") + what + ": " + std::to_string(report.calls) + " calls, " + std::to_string(report.cases) + " cases");
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------------
// SimFs: the executor as it is
// ---------------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("sweep: a rebuild leaves the original or the new file, and no temporary name, after a fault at every call", "[executor][sweep]") {
    const Scenario s = rebuild_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::Rebuild);
    const SweepReport report = fault_sweep(s);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls > 20);
    CHECK(report.cases > report.calls);
    report_counts("rebuild fault sweep", report);
}

TEST_CASE("sweep: an in-place save is repaired after a fault at every call, and leaves no name behind", "[executor][sweep]") {
    const Scenario s = inplace_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::InPlace);
    const SweepReport report = fault_sweep(s);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls > 10);
    CHECK(report.cases > report.calls);
    report_counts("in-place fault sweep", report);
}

TEST_CASE("sweep: after a crash at every call and every journal variant the rebuild is the old or the new file, intact", "[executor][sweep]") {
    const Scenario s = rebuild_scenario();
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport report = crash_sweep(s, false, coverage);
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.cases > report.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "rebuild crash sweep (coarse)" : "rebuild crash sweep (exhaustive)", report);
    }
}

TEST_CASE("sweep: after a crash at every call and every journal variant an in-place save leaves the audio and the rest of the file intact", "[executor][sweep]") {
    const Scenario s = inplace_scenario();
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport report = crash_sweep(s, true, coverage);
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.cases > report.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "in-place crash sweep (coarse)" : "in-place crash sweep (exhaustive)", report);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// SimFs: the same sweeps with a native FLAC file (M4 Task 4; the executor is format-blind, the verification after the write is not)
// ---------------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("sweep (FLAC): a rebuild leaves the original or the new file, and no temporary name, after a fault at every call", "[executor][sweep]") {
    const Scenario s = flac_rebuild_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::Rebuild);
    const SweepReport report = fault_sweep(s);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls > 20);
    CHECK(report.cases > report.calls);
    report_counts("FLAC rebuild fault sweep", report);
}

TEST_CASE("sweep (FLAC): an in-place save is repaired after a fault at every call, and leaves no name behind", "[executor][sweep]") {
    const Scenario s = flac_inplace_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::InPlace);
    const SweepReport report = fault_sweep(s);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls > 5);
    CHECK(report.cases > report.calls);
    report_counts("FLAC in-place fault sweep", report);
}

TEST_CASE("sweep (FLAC): after a crash at every call and every journal variant the rebuild is the old or the new file, intact", "[executor][sweep]") {
    const Scenario s = flac_rebuild_scenario();
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport report = crash_sweep(s, false, coverage);
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.cases > report.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "FLAC rebuild crash sweep (coarse)" : "FLAC rebuild crash sweep (exhaustive)", report);
    }
}

TEST_CASE("sweep (FLAC): after a crash at every call and every journal variant an in-place save leaves the audio and the rest of the file intact",
          "[executor][sweep]") {
    const Scenario s = flac_inplace_scenario();
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport report = crash_sweep(s, true, coverage);
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.cases > report.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "FLAC in-place crash sweep (coarse)" : "FLAC in-place crash sweep (exhaustive)", report);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// SimFs: the same sweeps with a WAV file (M4 WAV Task 7; the rebuild plan carries a PatchField for the form size)
// ---------------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("sweep (WAV): a rebuild with a patched form size leaves the original or the new file, and no temporary name, after a fault at every call",
          "[executor][sweep]") {
    const Scenario s = wav_rebuild_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::Rebuild);
    const SweepReport report = fault_sweep(s);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls > 20);
    CHECK(report.cases > report.calls);
    report_counts("WAV rebuild fault sweep", report);
}

TEST_CASE("sweep (WAV): an in-place save is repaired after a fault at every call, and leaves no name behind", "[executor][sweep]") {
    const Scenario s = wav_inplace_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::InPlace);
    const SweepReport report = fault_sweep(s);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls > 5);
    CHECK(report.cases > report.calls);
    report_counts("WAV in-place fault sweep", report);
}

TEST_CASE("sweep (WAV): after a crash at every call and every journal variant the rebuild is the old or the new file, intact", "[executor][sweep]") {
    const Scenario s = wav_rebuild_scenario();
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport report = crash_sweep(s, false, coverage);
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.cases > report.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "WAV rebuild crash sweep (coarse)" : "WAV rebuild crash sweep (exhaustive)", report);
    }
}

TEST_CASE("sweep (WAV): after a crash at every call and every journal variant an in-place save leaves the audio and the rest of the file intact",
          "[executor][sweep]") {
    const Scenario s = wav_inplace_scenario();
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport report = crash_sweep(s, true, coverage);
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.cases > report.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "WAV in-place crash sweep (coarse)" : "WAV in-place crash sweep (exhaustive)", report);
    }
}

TEST_CASE("sweep (WAV, front tag and ID3v1): a rebuild is the old or the new file after a fault or a crash at every call", "[executor][sweep]") {
    const Scenario s = wav_front_rebuild_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::Rebuild);
    const SweepReport faults = fault_sweep(s);
    INFO(first_failure(faults));
    CHECK(faults.ok());
    CHECK(faults.cases > faults.calls);
    report_counts("WAV front rebuild fault sweep", faults);
    const SweepReport crashes = crash_sweep(s, false, CrashCoverage::Coarse);
    INFO(first_failure(crashes));
    CHECK(crashes.ok());
    CHECK(crashes.cases > crashes.calls);
    report_counts("WAV front rebuild crash sweep (coarse)", crashes);
}

TEST_CASE("sweep (WAV, front tag and ID3v1): an in-place save is repaired after a fault or a crash at every call", "[executor][sweep]") {
    const Scenario s = wav_front_inplace_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::InPlace);
    const SweepReport faults = fault_sweep(s);
    INFO(first_failure(faults));
    CHECK(faults.ok());
    CHECK(faults.cases > faults.calls);
    report_counts("WAV front in-place fault sweep", faults);
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport crashes = crash_sweep(s, true, coverage);
        INFO(first_failure(crashes));
        CHECK(crashes.ok());
        CHECK(crashes.cases > crashes.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "WAV front in-place crash sweep (coarse)" : "WAV front in-place crash sweep (exhaustive)", crashes);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// SimFs: the same sweeps with an AIFF file (M4 AIFF Task 5; the rebuild plan carries a PatchField for the FORM size)
// ---------------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("sweep (AIFF): a rebuild with a patched form size leaves the original or the new file, and no temporary name, after a fault at every call",
          "[executor][sweep]") {
    const Scenario s = aiff_rebuild_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::Rebuild);
    const SweepReport report = fault_sweep(s);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls > 20);
    CHECK(report.cases > report.calls);
    report_counts("AIFF rebuild fault sweep", report);
}

TEST_CASE("sweep (AIFF): an in-place save is repaired after a fault at every call, and leaves no name behind", "[executor][sweep]") {
    const Scenario s = aiff_inplace_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::InPlace);
    const SweepReport report = fault_sweep(s);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls > 5);
    CHECK(report.cases > report.calls);
    report_counts("AIFF in-place fault sweep", report);
}

TEST_CASE("sweep (AIFF): after a crash at every call and every journal variant the rebuild is the old or the new file, intact", "[executor][sweep]") {
    const Scenario s = aiff_rebuild_scenario();
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport report = crash_sweep(s, false, coverage);
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.cases > report.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "AIFF rebuild crash sweep (coarse)" : "AIFF rebuild crash sweep (exhaustive)", report);
    }
}

TEST_CASE("sweep (AIFF): after a crash at every call and every journal variant an in-place save leaves the audio and the rest of the file intact",
          "[executor][sweep]") {
    const Scenario s = aiff_inplace_scenario();
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport report = crash_sweep(s, true, coverage);
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.cases > report.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "AIFF in-place crash sweep (coarse)" : "AIFF in-place crash sweep (exhaustive)", report);
    }
}

TEST_CASE("sweep (AIFF, front tag and ID3v1): a rebuild is the old or the new file after a fault or a crash at every call", "[executor][sweep]") {
    const Scenario s = aiff_front_rebuild_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::Rebuild);
    const SweepReport faults = fault_sweep(s);
    INFO(first_failure(faults));
    CHECK(faults.ok());
    CHECK(faults.cases > faults.calls);
    report_counts("AIFF front rebuild fault sweep", faults);
    const SweepReport crashes = crash_sweep(s, false, CrashCoverage::Coarse);
    INFO(first_failure(crashes));
    CHECK(crashes.ok());
    CHECK(crashes.cases > crashes.calls);
    report_counts("AIFF front rebuild crash sweep (coarse)", crashes);
}

TEST_CASE("sweep (AIFF, front tag and ID3v1): an in-place save is repaired after a fault or a crash at every call", "[executor][sweep]") {
    const Scenario s = aiff_front_inplace_scenario();
    REQUIRE(s.o.plan.mode == PlanMode::InPlace);
    const SweepReport faults = fault_sweep(s);
    INFO(first_failure(faults));
    CHECK(faults.ok());
    CHECK(faults.cases > faults.calls);
    report_counts("AIFF front in-place fault sweep", faults);
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport crashes = crash_sweep(s, true, coverage);
        INFO(first_failure(crashes));
        CHECK(crashes.ok());
        CHECK(crashes.cases > crashes.calls);
        report_counts(coverage == CrashCoverage::Coarse ? "AIFF front in-place crash sweep (coarse)" : "AIFF front in-place crash sweep (exhaustive)", crashes);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// the negative tests: each broken executor must be found by the matching sweep
// ---------------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("sweep (negative): a rebuild without the sync before the replacement is found by the crash sweep", "[executor][sweep]") {
    const Scenario s = rebuild_scenario();
    const SweepReport report = crash_sweep(s, false, CrashCoverage::Exhaustive, Defects{.drop_sync = true});
    CHECK_FALSE(report.ok());
    CHECK(report.cases > 0);
}

TEST_CASE("sweep (negative): a rebuild without the cleanup of the temporary file is found by the fault sweep", "[executor][sweep]") {
    const Scenario s = rebuild_scenario();
    const SweepReport report = fault_sweep(s, Defects{.drop_remove = true});
    CHECK_FALSE(report.ok());
    CHECK(any_failure_contains(report, "stray files"));
}

TEST_CASE("sweep (negative): an in-place save without the restore is found by the fault sweep", "[executor][sweep]") {
    const Scenario s = inplace_scenario();
    const SweepReport report = fault_sweep(s, Defects{.drop_writes_after_error = true});
    CHECK_FALSE(report.ok());
    CHECK(any_failure_contains(report, "not byte-identical"));
}

TEST_CASE("sweep (negative): a write into the audio is found by the fault sweep and by the crash sweep", "[executor][sweep]") {
    SECTION("in place") {
        const Scenario s = inplace_scenario();
        const Defects defects{.scribble_at = static_cast<int64_t>(kTag + 100)};
        CHECK_FALSE(fault_sweep(s, defects).ok());
        CHECK_FALSE(crash_sweep(s, true, CrashCoverage::Coarse, defects).ok());
    }
    SECTION("rebuild (the audio of the new file)") {
        const Scenario s = rebuild_scenario();
        const Defects defects{.scribble_at = static_cast<int64_t>(kTag + 100)};
        CHECK_FALSE(crash_sweep(s, false, CrashCoverage::Coarse, defects).ok());
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// the native Vfs in a temporary directory
// ---------------------------------------------------------------------------------------------------------------------------------------------

namespace {

SweepReport real_sweep(const Scenario& s, Defects defects = {}) {
    testsupport::TempDir dir;
    auto real = make_native_vfs();
    const std::filesystem::path local = dir.path() / "song.mp3";
    const std::string base = testsupport::utf8(dir.path());
    const Path file = testsupport::utf8(local);
    const RealReset reset = [&] {
        for (const std::string& n : real->list(base)) real->remove(base + "/" + n);   // also what the previous case left behind
        testsupport::write_file(local, s.o.bytes);
    };
    const std::function<Identity()> identity = [&] { return record_identity(*FileSource::open(file)); };
    const RealFaultCheck check = [&](const Outcome& outcome, const std::string&) -> std::string {
        return fault_check(testsupport::read_file(local), real->list(base), outcome, s);
    };
    return sweep_faults_real(*real, reset, save_op(s, file, identity, defects), check);
}

}  // namespace

TEST_CASE("sweep (native): a rebuild and an in-place save survive a fault at every call", "[executor][sweep][fs]") {
    SECTION("rebuild") {
        const SweepReport report = real_sweep(rebuild_scenario());
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.calls > 20);
        CHECK(report.cases > report.calls);
        report_counts("native rebuild fault sweep", report);
    }
    SECTION("in place") {
        const SweepReport report = real_sweep(inplace_scenario());
        INFO(first_failure(report));
        CHECK(report.ok());
        CHECK(report.calls > 10);
        CHECK(report.cases > report.calls);
        report_counts("native in-place fault sweep", report);
    }
}

TEST_CASE("sweep (native, negative): the broken executors are found on a real file system too", "[executor][sweep][fs]") {
    CHECK_FALSE(real_sweep(rebuild_scenario(), Defects{.drop_remove = true}).ok());
    CHECK_FALSE(real_sweep(inplace_scenario(), Defects{.drop_writes_after_error = true}).ok());
    CHECK_FALSE(real_sweep(inplace_scenario(), Defects{.scribble_at = static_cast<int64_t>(kTag + 100)}).ok());
}
