// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "support/tempdir.hpp"
#include "testing/injecting_vfs.hpp"
#include "testing/simfs.hpp"
#include "testing/sweep.hpp"

#include <set>
#include <string>
#include <vector>

using namespace ag4;

namespace {

std::vector<std::byte> text(const std::string& s) {
    std::vector<std::byte> v(s.size());
    for (size_t i = 0; i < s.size(); ++i) v[i] = static_cast<std::byte>(s[i]);
    return v;
}

SimFs initial_fs() {
    SimFs fs;
    fs.mkdir("/d");
    return fs;
}

// create (1), write (2), write (3), sync (4)
void four_calls(Vfs& vfs) {
    auto f = vfs.create_exclusive("/d/x");
    f->write_at(0, text("01234567"));
    f->write_at(8, text("89abcdef"));
    f->sync();
}

}  // namespace

TEST_CASE("default_fault_specs") {
    const auto specs = default_fault_specs();
    REQUIRE(specs.size() == 5);
    CHECK(specs[0].kind == FaultKind::Error);
    CHECK(specs[0].status == AG4_IO_ERROR);
    CHECK(specs[1].kind == FaultKind::Error);
    CHECK(specs[1].status == AG4_DISK_FULL);
    CHECK(specs[2].kind == FaultKind::ShortWrite);
    CHECK(specs[3].kind == FaultKind::ShortRead);
    CHECK(specs[4].kind == FaultKind::ReplaceIncomplete);
}

TEST_CASE("sweep_faults: runs every call with every applicable fault and reports the labels to the check") {
    const SimFs initial = initial_fs();
    std::vector<std::string> labels;
    const SweepReport report = sweep_faults(initial, four_calls, [&](const SimFs&, const Outcome& outcome, const std::string& label) {
        labels.push_back(label);
        if (label != "no fault") CHECK(outcome.threw);  // every fault of this operation makes it throw
        return std::string();
    });
    CHECK(report.ok());
    CHECK(report.calls == 4);
    CHECK(report.cases == 4 * 2 + 2);  // Error with two statuses on 4 calls, ShortWrite on the 2 writes
    CHECK(labels.size() == report.cases + 1);  // plus the check of the fault-free run
    CHECK(labels.front() == "no fault");
    const std::set<std::string> seen(labels.begin(), labels.end());
    CHECK(seen.count("Error (IoError) at call 1 (create_exclusive)") == 1);
    CHECK(seen.count("Error (DiskFull) at call 4 (sync)") == 1);
    CHECK(seen.count("ShortWrite (DiskFull) at call 2 (write)") == 1);
    CHECK(seen.count("ShortWrite (DiskFull) at call 3 (write)") == 1);
    CHECK(seen.count("ShortWrite (DiskFull) at call 1 (create_exclusive)") == 0);  // not applicable
}

TEST_CASE("sweep_faults: the initial state is never modified, every case starts from a fresh copy") {
    const SimFs initial = initial_fs();
    (void)sweep_faults(initial, four_calls, [](const SimFs&, const Outcome&, const std::string&) { return std::string(); });
    SimFs probe(initial);
    CHECK_FALSE(probe.exists("/d/x"));
}

TEST_CASE("sweep_faults: the failures of the check are collected with their labels") {
    const SimFs initial = initial_fs();
    const SweepReport report = sweep_faults(initial, four_calls, [&](const SimFs&, const Outcome&, const std::string& label) {
        return label == "Error (IoError) at call 2 (write)" ? std::string("bad state") : std::string();
    });
    REQUIRE(report.failures.size() == 1);
    CHECK(report.failures[0] == "Error (IoError) at call 2 (write): bad state");
    CHECK_FALSE(report.ok());
}

TEST_CASE("sweep_faults: an operation that fails without any fault is reported") {
    const SimFs initial = initial_fs();
    const SweepReport report = sweep_faults(
        initial, [](Vfs& vfs) { (void)vfs.open_read("/d/missing"); },
        [](const SimFs&, const Outcome&, const std::string&) { return std::string(); });
    REQUIRE_FALSE(report.failures.empty());
    CHECK(report.failures[0].find("the operation fails without any fault") == 0);
}

TEST_CASE("sweep_faults: the check sees what the operation left behind") {
    const SimFs initial = initial_fs();
    bool saw_partial_write = false;
    (void)sweep_faults(initial, four_calls, [&](const SimFs& after, const Outcome&, const std::string& label) {
        // the second write has 8 bytes; the first half (4 bytes) was written before the error
        if (label == "ShortWrite (DiskFull) at call 3 (write)") saw_partial_write = after.contents("/d/x") == text("0123456789ab");
        return std::string();
    });
    CHECK(saw_partial_write);
}

TEST_CASE("sweep_crashes: a crash after every call with every variant of the journal") {
    const SimFs initial = initial_fs();
    std::vector<std::string> labels;
    const SweepReport report = sweep_crashes(initial, four_calls, [&](SimFs&, const std::string& label) {
        labels.push_back(label);
        return std::string();
    });
    CHECK(report.ok());
    CHECK(report.calls == 4);
    CHECK(report.cases == 15);  // Coarse variants after call 1..4: 2 + 5 + 6 + 2
    CHECK(labels.size() == 15);
    CHECK(labels.front() == "crash after call 1 (create_exclusive), prefix 0");
    CHECK(labels.back() == "crash after call 4 (sync), prefix 1");
    const std::set<std::string> seen(labels.begin(), labels.end());
    CHECK(seen.count("crash after call 3 (write), torn write 2") == 1);
    CHECK(seen.count("crash after call 3 (write), only write 2") == 1);
}

TEST_CASE("sweep_crashes: the check can repair the rebooted state and failures are reported with their label") {
    const SimFs initial = initial_fs();
    const SweepReport report = sweep_crashes(initial, four_calls, [&](SimFs& after, const std::string& label) {
        after.mkdir("/d/repair");  // a check may change the state, it is a copy
        return label.find("crash after call 3") == 0 ? std::string("not acceptable") : std::string();
    });
    CHECK(report.failures.size() == 6);  // the six variants after call 3
    CHECK(report.failures[0] == "crash after call 3 (write), prefix 0: not acceptable");
}

TEST_CASE("sweep_crashes: exhaustive coverage runs more variants than coarse") {
    const SimFs initial = initial_fs();
    const auto count = [&](CrashCoverage coverage) {
        return sweep_crashes(initial, four_calls, [](SimFs&, const std::string&) { return std::string(); }, coverage).cases;
    };
    CHECK(count(CrashCoverage::Exhaustive) > count(CrashCoverage::Coarse));
}

TEST_CASE("sweep_crashes: cleanup code of the operation cannot change the state after the crash") {
    const SimFs initial = initial_fs();
    // An operation that tries to remove its temp file when something throws.
    const Operation op = [](Vfs& vfs) {
        auto f = vfs.create_exclusive("/d/t");
        try {
            f->write_at(0, text("data"));
            f->sync();
        } catch (...) {
            try {
                vfs.remove("/d/t");
            } catch (...) {
            }
            throw;
        }
        vfs.sync_directory("/d");
    };
    std::vector<std::string> after_second_call;
    bool prefix2_has_temp_file = false;
    const SweepReport report = sweep_crashes(initial, op, [&](SimFs& after, const std::string& label) {
        if (label.find("crash after call 2") == 0) {
            after_second_call.push_back(label);
            if (label.find("prefix 2") != std::string::npos) prefix2_has_temp_file = after.exists("/d/t");
        }
        return std::string();
    });
    CHECK(report.ok());
    // Crash after the write (call 2): the journal holds exactly two operations (create, write). A cleanup that got through would have
    // journaled a third one (remove) and the variants would include "prefix 3".
    CHECK(prefix2_has_temp_file);
    for (const std::string& label : after_second_call) CHECK(label.find("prefix 3") == std::string::npos);
}
