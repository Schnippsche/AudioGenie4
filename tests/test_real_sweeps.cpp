// SPDX-License-Identifier: LGPL-2.1-or-later
// The fault sweeps of the toy writers, run on the native backend on every file system of the matrix (plan M1.7b, Task 6).  A fault at every
// I/O call; afterwards the original or the complete new file must be there and no file may be left behind.  No crashes: a real file
// system cannot be stopped between two calls from here.
#include "catch2/catch_amalgamated.hpp"

#include "io/artifacts.hpp"
#include "io/native_vfs.hpp"
#include "support/matrix.hpp"
#include "support/tempdir.hpp"
#include "support/toy_writers.hpp"
#include "testing/simfs.hpp"
#include "testing/sweep.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace ag4;
using testsupport::Root;

namespace {

const std::vector<std::byte> kOld = testsupport::pattern(64, 1);
const std::vector<std::byte> kNew = testsupport::pattern(64, 2);

std::string joined(const std::vector<std::string>& names) {
    std::string s;
    for (const std::string& n : names) s += (s.empty() ? "" : ",") + n;
    return s;
}

std::string first_failure(const SweepReport& report) {
    return report.failures.empty() ? std::string() : report.failures.front();  // INFO(a ? "" : b) does not parse in Catch2
}

// The sweep of a rebuild with the given options on one root.
SweepReport rebuild_sweep(const Root& root, testsupport::RebuildOptions options) {
    testsupport::ScopedDir dir(root);
    auto real = make_native_vfs();
    const std::string base = testsupport::utf8(dir.path());
    const Path file = base + "/a.mp3";
    const RealReset reset = [&] {
        for (const std::string& n : real->list(base)) real->remove(base + "/" + n);  // also the leftovers of the previous case
        testsupport::write_file(file, kOld);
    };
    const Operation op = [&](Vfs& vfs) { testsupport::toy_rebuild(vfs, file, kNew, options); };
    const RealFaultCheck check = [&](const Outcome& outcome, const std::string&) -> std::string {
        const auto content = testsupport::read_file(file);
        if (!outcome.threw && content != kNew) return "the save succeeded but the file is not the new one";
        if (content != kOld && content != kNew) return "the file is neither the original nor the new content";
        const std::string names = joined(real->list(base));
        if (names != "a.mp3") return "stray files: " + names;
        return {};
    };
    return sweep_faults_real(*real, reset, op, check);
}

}  // namespace

TEST_CASE("sweep_faults_real: resets before every run, counts calls and cases, passes the outcome to the check") {
    SimFs fs;  // any Vfs will do: the sweep does not care what is behind it
    fs.mkdir("/d");
    int resets = 0;
    int checks = 0;
    int threw = 0;
    const RealReset reset = [&] {
        ++resets;
        for (const std::string& n : fs.list("/d")) fs.remove("/d/" + n);
        fs.put_file("/d/a", kOld);
    };
    const Operation op = [&](Vfs& vfs) {
        auto f = vfs.open_readwrite("/d/a");  // call 1
        f->write_at(0, kNew);                  // call 2 (Write)
        f->sync();                             // call 3
    };
    const RealFaultCheck check = [&](const Outcome& outcome, const std::string& label) -> std::string {
        ++checks;
        if (outcome.threw) ++threw;
        if (label.empty()) return "the label is empty";
        return {};
    };
    const SweepReport report = sweep_faults_real(fs, reset, op, check);
    CHECK(report.ok());
    CHECK(report.calls == 3);
    // Error x2 on every call (6), ShortWrite on the write (1); no read and no replace in this operation: 7 cases
    CHECK(report.cases == 7);
    CHECK(checks == 1 + 7);   // the fault-free run and every case
    CHECK(resets == 1 + 7);   // before the fault-free run and before every case
    CHECK(threw == 7);        // every fault made the operation fail

    // a Crash spec is never run on a real file system: no case, and the operation is not stopped
    const SweepReport crash_only = sweep_faults_real(fs, reset, op, check, {{FaultKind::Crash, AG4_IO_ERROR}});
    CHECK(crash_only.ok());
    CHECK(crash_only.cases == 0);
}

TEST_CASE("a rebuild survives a fault at every call on every file system", "[fs]") {
    for (const Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            const SweepReport report = rebuild_sweep(root, {});
            INFO(first_failure(report));
            CHECK(report.ok());
            CHECK(report.calls > 5);
            CHECK(report.cases > report.calls);  // more than one kind of fault per call
            testsupport::note_finding(testsupport::label_of(root) + ": rebuild sweep: " + std::to_string(report.calls) + " calls, " +
                                      std::to_string(report.cases) + " cases");
        }
    }
}

TEST_CASE("a rebuild with a backup name survives a fault at every call on every file system", "[fs]") {
    for (const Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            testsupport::RebuildOptions options;
            options.use_backup = true;
            const SweepReport report = rebuild_sweep(root, options);
            INFO(first_failure(report));
            CHECK(report.ok());
            CHECK(report.cases > report.calls);
        }
    }
}

TEST_CASE("an in place write survives a fault at every call on every file system", "[fs]") {
    for (const Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            testsupport::ScopedDir dir(root);
            auto real = make_native_vfs();
            const std::string base = testsupport::utf8(dir.path());
            const Path file = base + "/a.mp3";
            const auto region = testsupport::pattern(32, 3);  // replaces the bytes [16, 48) of the 64 byte file
            const RealReset reset = [&] { testsupport::write_file(file, kOld); };
            const Operation op = [&](Vfs& vfs) { testsupport::toy_inplace(vfs, file, 16, region); };
            const RealFaultCheck check = [&](const Outcome& outcome, const std::string&) -> std::string {
                const auto content = testsupport::read_file(file);
                if (content.size() != 64) return "the file size changed to " + std::to_string(content.size());
                if (!std::equal(content.begin(), content.begin() + 16, kOld.begin())) return "bytes before the region changed";
                if (!std::equal(content.begin() + 48, content.end(), kOld.begin() + 48)) return "bytes behind the region changed";
                const bool old_region = std::equal(content.begin() + 16, content.begin() + 48, kOld.begin() + 16);
                const bool new_region = std::equal(content.begin() + 16, content.begin() + 48, region.begin());
                if (outcome.threw && !old_region) return "the save failed but the region was not restored";
                if (!outcome.threw && !new_region) return "the save succeeded but the region is not the new one";
                if (joined(real->list(base)) != "a.mp3") return "stray files: " + joined(real->list(base));
                return {};
            };
            const SweepReport report = sweep_faults_real(*real, reset, op, check);
            INFO(first_failure(report));
            CHECK(report.ok());
            CHECK(report.calls > 4);
        }
    }
}

TEST_CASE("the sweep finds a rebuild that does not clean up, on a real file system", "[fs]") {
    for (const Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            testsupport::RebuildOptions options;
            options.cleanup_on_failure = false;
            const SweepReport report = rebuild_sweep(root, options);
            CHECK_FALSE(report.ok());  // a temp file is left behind after a failed write
        }
    }
}

TEST_CASE("the sweep finds an in place write that does not restore, on a real file system", "[fs]") {
    for (const Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            testsupport::ScopedDir dir(root);
            auto real = make_native_vfs();
            const Path file = testsupport::utf8(dir.path()) + "/a.mp3";
            const auto region = testsupport::pattern(32, 3);
            const RealReset reset = [&] { testsupport::write_file(file, kOld); };
            testsupport::InPlaceOptions options;
            options.restore_on_failure = false;
            const Operation op = [&](Vfs& vfs) { testsupport::toy_inplace(vfs, file, 16, region, options); };
            const RealFaultCheck check = [&](const Outcome& outcome, const std::string&) -> std::string {
                const auto content = testsupport::read_file(file);
                const bool old_region = std::equal(content.begin() + 16, content.begin() + 48, kOld.begin() + 16);
                if (outcome.threw && !old_region) return "the save failed but the region was not restored";
                return {};
            };
            CHECK_FALSE(sweep_faults_real(*real, reset, op, check).ok());
        }
    }
}
