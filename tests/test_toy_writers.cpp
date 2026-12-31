// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "support/tempdir.hpp"
#include "support/toy_writers.hpp"
#include "testing/simfs.hpp"
#include "testing/sweep.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace ag4;
using testsupport::InPlaceOptions;
using testsupport::RebuildOptions;
using testsupport::toy_inplace;
using testsupport::toy_rebuild;
using testsupport::toy_recover;

namespace {

const std::vector<std::byte> kOld = testsupport::pattern(64, 1);
const std::vector<std::byte> kNew = testsupport::pattern(64, 2);
const Path kFile = "/music/a.mp3";

SimFs rebuild_fs() {
    SimFs fs;
    fs.mkdir("/music");
    fs.put_file(kFile, kOld);
    return fs;
}

std::string joined(const std::vector<std::string>& names) {
    std::string s;
    for (const std::string& n : names) s += (s.empty() ? "" : ",") + n;
    return s;
}

// ---- checks for a rebuild: the original or the complete new file, no stray file -----------------------------------------------------

std::string rebuild_fault_check(const SimFs& after, const Outcome& outcome, const std::string&) {
    SimFs fs(after);
    const std::vector<std::byte> content = fs.contents(kFile);
    if (!outcome.threw && content != kNew) return "the save succeeded but the file is not the new one";
    if (content != kOld && content != kNew) return "the file is neither the original nor the new content";
    const std::string names = joined(fs.list("/music"));
    if (names != "a.mp3") return "stray files: " + names;
    return {};
}

std::string rebuild_crash_check(SimFs& after, const std::string&) {
    toy_recover(after, "/music");  // the recovery of the next start
    const std::vector<std::byte> content = after.contents(kFile);
    if (content != kOld && content != kNew) return "after recovery the file is neither the original nor the new content (" +
                                                   std::to_string(content.size()) + " bytes)";
    const std::string names = joined(after.list("/music"));
    if (names != "a.mp3") return "stray files after recovery: " + names;
    return {};
}

Operation rebuild_op(RebuildOptions options) {
    return [options](Vfs& vfs) { toy_rebuild(vfs, kFile, kNew, options); };
}

// ---- checks for an in-place write: the bytes outside the region never change -------------------------------------------------------

constexpr uint64_t kBegin = 20;
constexpr size_t kLen = 20;
constexpr std::ptrdiff_t kBeginD = 20;
constexpr std::ptrdiff_t kLenD = 20;
const std::vector<std::byte> kInplaceOld = testsupport::pattern(100, 3);
const std::vector<std::byte> kRegionNew = testsupport::pattern(kLen, 9);

SimFs inplace_fs() {
    SimFs fs;
    fs.mkdir("/music");
    fs.put_file(kFile, kInplaceOld);
    return fs;
}

std::string outside_intact(const std::vector<std::byte>& content) {
    if (content.size() != kInplaceOld.size()) return "the file size changed";
    for (size_t i = 0; i < content.size(); ++i) {
        if (i >= kBegin && i < kBegin + kLen) continue;
        if (content[i] != kInplaceOld[i]) return "audio byte " + std::to_string(i) + " outside the tag region changed";
    }
    return {};
}

std::string inplace_fault_check(const SimFs& after, const Outcome& outcome, const std::string&) {
    SimFs fs(after);
    const std::vector<std::byte> content = fs.contents(kFile);
    if (const std::string problem = outside_intact(content); !problem.empty()) return problem;
    const std::vector<std::byte> region(content.begin() + kBeginD, content.begin() + kBeginD + kLenD);
    const std::vector<std::byte> old_region(kInplaceOld.begin() + kBeginD, kInplaceOld.begin() + kBeginD + kLenD);
    if (!outcome.threw && region != kRegionNew) return "the write succeeded but the region is not the new one";
    if (region != old_region && region != kRegionNew) return "the region is partly old and partly new after a failed save";
    return {};
}

// After a crash the region may be torn (concept 6.4), but the bytes outside of it must be intact.
std::string inplace_crash_check(SimFs& after, const std::string&) {
    return outside_intact(after.contents(kFile));
}

Operation inplace_op(InPlaceOptions options) {
    return [options](Vfs& vfs) { toy_inplace(vfs, kFile, kBegin, kRegionNew, options); };
}

bool any_failure_contains(const SweepReport& report, const std::string& text) {
    return std::any_of(report.failures.begin(), report.failures.end(),
                       [&](const std::string& f) { return f.find(text) != std::string::npos; });
}

std::string first_failure(const SweepReport& report) {
    return report.failures.empty() ? std::string() : report.failures[0];
}

}  // namespace

TEST_CASE("toy rebuild (correct): original or complete new file after every fault, no stray file") {
    const SweepReport report = sweep_faults(rebuild_fs(), rebuild_op({}), rebuild_fault_check);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.calls >= 7);
    CHECK(report.cases >= 15);
}

TEST_CASE("toy rebuild with a backup name (correct): repairs a half-done replace after every fault") {
    const SweepReport report = sweep_faults(rebuild_fs(), rebuild_op({.use_backup = true}), rebuild_fault_check);
    INFO(first_failure(report));
    CHECK(report.ok());
}

TEST_CASE("toy rebuild (correct): after a crash at every call and every journal variant, recovery leaves the original or the new file") {
    const SweepReport report = sweep_crashes(rebuild_fs(), rebuild_op({}), rebuild_crash_check, CrashCoverage::Exhaustive);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.cases > 20);  // 2 + 5 + 8 + 2 + 2 + 3 + 1 = 23 with the exhaustive variants
}

TEST_CASE("toy rebuild with a backup name (correct): recovery handles the half-done replace after a crash") {
    const SweepReport report = sweep_crashes(rebuild_fs(), rebuild_op({.use_backup = true}), rebuild_crash_check, CrashCoverage::Exhaustive);
    INFO(first_failure(report));
    CHECK(report.ok());
}

TEST_CASE("toy rebuild without sync of the new file: the crash sweep finds the empty file (the bug of concept 6.3, step 4)") {
    const SweepReport report = sweep_crashes(rebuild_fs(), rebuild_op({.sync_temp = false}), rebuild_crash_check, CrashCoverage::Exhaustive);
    CHECK_FALSE(report.ok());
    CHECK(any_failure_contains(report, "neither the original nor the new content"));
}

TEST_CASE("toy rebuild without cleanup: the fault sweep finds the stray temp file") {
    const SweepReport report = sweep_faults(rebuild_fs(), rebuild_op({.cleanup_on_failure = false}), rebuild_fault_check);
    CHECK_FALSE(report.ok());
    CHECK(any_failure_contains(report, "stray files: .a.mp3.ag4-0000000000000001.tmp,a.mp3"));
}

TEST_CASE("toy in-place write (correct): the audio bytes never change, the region is old or new after every fault") {
    const SweepReport report = sweep_faults(inplace_fs(), inplace_op({}), inplace_fault_check);
    INFO(first_failure(report));
    CHECK(report.ok());
    CHECK(report.cases >= 10);
}

TEST_CASE("toy in-place write (correct): the audio bytes survive every crash variant, the region may be torn") {
    const SweepReport report = sweep_crashes(inplace_fs(), inplace_op({}), inplace_crash_check, CrashCoverage::Exhaustive);
    INFO(first_failure(report));
    CHECK(report.ok());
}

TEST_CASE("toy in-place write that does not restore: the fault sweep finds the half-written region") {
    const SweepReport report = sweep_faults(inplace_fs(), inplace_op({.restore_on_failure = false}), inplace_fault_check);
    CHECK_FALSE(report.ok());
    CHECK(any_failure_contains(report, "partly old and partly new"));
}

TEST_CASE("toy in-place write that overruns its region: both sweeps find the damaged audio bytes") {
    const SweepReport faults = sweep_faults(inplace_fs(), inplace_op({.overrun = 1}), inplace_fault_check);
    CHECK_FALSE(faults.ok());
    CHECK(any_failure_contains(faults, "outside the tag region changed"));

    const SweepReport crashes = sweep_crashes(inplace_fs(), inplace_op({.overrun = 1}), inplace_crash_check, CrashCoverage::Exhaustive);
    CHECK_FALSE(crashes.ok());
    CHECK(any_failure_contains(crashes, "outside the tag region changed"));
}

TEST_CASE("toy_recover: removes temp files, restores a backup whose original is missing, drops a backup next to an intact original") {
    SimFs fs;
    fs.mkdir("/m");
    fs.put_file("/m/a.mp3", kOld);
    fs.put_file("/m/.a.mp3.ag4-1.tmp", kNew);
    fs.put_file("/m/.a.mp3.ag4-1.bak", kOld);   // an intact original exists: the backup goes
    fs.put_file("/m/.b.mp3.ag4-1.bak", kNew);   // no b.mp3: the backup is renamed back
    toy_recover(fs, "/m");
    CHECK(fs.list("/m") == std::vector<std::string>({"a.mp3", "b.mp3"}));
    CHECK(fs.contents("/m/b.mp3") == kNew);
}
