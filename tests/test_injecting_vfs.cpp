// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "support/tempdir.hpp"
#include "testing/injecting_vfs.hpp"
#include "testing/simfs.hpp"
#include "vfs_conformance.hpp"

#include <string>
#include <vector>

using ag4::FaultKind;
using ag4::InjectingVfs;
using ag4::Op;
using ag4::Plan;
using ag4::SimFs;
using conformance::status_of;

namespace {

std::vector<std::byte> text(const std::string& s) {
    std::vector<std::byte> v(s.size());
    for (size_t i = 0; i < s.size(); ++i) v[i] = static_cast<std::byte>(s[i]);
    return v;
}

SimFs fresh() {
    SimFs fs;
    fs.mkdir("/d");
    fs.put_file("/d/a", text("old-content"));
    return fs;
}

}  // namespace

TEST_CASE("InjectingVfs without a plan is transparent (the conformance suite passes through it)") {
    SimFs fs;
    fs.mkdir("/work");
    InjectingVfs vfs(fs);
    conformance::run_vfs_conformance(vfs, "/work");
    conformance::run_vfs_metadata_conformance(vfs, "/work");
    CHECK_FALSE(vfs.fired());
    CHECK(vfs.calls() > 20);
}

TEST_CASE("InjectingVfs: counts every call and records its kind; size() is not a call") {
    SimFs fs = fresh();
    InjectingVfs vfs(fs);
    auto f = vfs.create_exclusive("/d/t");              // 1
    f->write_at(0, text("0123456789"));                 // 2
    (void)f->size();                                     // not a call
    std::vector<std::byte> buf(4);
    (void)f->read_at(0, buf);                            // 3
    f->truncate(8);                                      // 4
    f->sync();                                           // 5
    (void)vfs.exists("/d/t");                            // 6
    (void)vfs.list("/d");                                // 7
    vfs.replace("/d/a", "/d/t", "");                     // 8
    vfs.sync_directory("/d");                            // 9
    auto r = vfs.open_read("/d/a");                      // 10
    (void)r->read_at(0, buf);                            // 11
    auto rw = vfs.open_readwrite("/d/a");                // 12
    vfs.rename_new("/d/a", "/d/b");                      // 13
    vfs.remove("/d/b");                                  // 14
    const std::vector<Op> expected = {Op::CreateExclusive, Op::Write, Op::Read, Op::Truncate, Op::Sync, Op::Exists, Op::List,
                                      Op::Replace, Op::SyncDirectory, Op::OpenRead, Op::Read, Op::OpenReadWrite, Op::RenameNew,
                                      Op::Remove};
    CHECK(vfs.log() == expected);
    CHECK(vfs.calls() == 14);
}

TEST_CASE("InjectingVfs: Error fails the planned call without performing it") {
    SimFs fs = fresh();
    InjectingVfs vfs(fs, Plan{2, FaultKind::Error, AG4_DISK_FULL});
    auto f = vfs.create_exclusive("/d/t");  // call 1 passes
    try {
        f->write_at(0, text("data"));  // call 2 fails
        FAIL("no Failure was thrown");
    } catch (const ag4::Failure& e) {
        CHECK(e.status() == AG4_DISK_FULL);
        CHECK(std::string(e.what()) == "injected fault at call 2 (write)");
    }
    CHECK(vfs.fired());
    CHECK(fs.contents("/d/t").empty());       // the write was not performed
    CHECK_NOTHROW(f->write_at(0, text("ok")));  // single shot: the next call works
    CHECK(fs.contents("/d/t") == text("ok"));
}

TEST_CASE("InjectingVfs: a kind that does not fit the call acts as an error") {
    SimFs fs = fresh();
    InjectingVfs vfs(fs, Plan{1, FaultKind::ShortWrite, AG4_WRITE_FAILED});
    CHECK(status_of([&] { (void)vfs.open_readwrite("/d/a"); }) == AG4_WRITE_FAILED);  // call 1 is no write
}

TEST_CASE("InjectingVfs: ShortWrite performs the first half, then fails") {
    SimFs fs = fresh();
    InjectingVfs vfs(fs, Plan{2, FaultKind::ShortWrite, AG4_DISK_FULL});
    auto f = vfs.open_readwrite("/d/a");  // call 1
    CHECK(status_of([&] { f->write_at(0, text("ABCDEFGH")); }) == AG4_DISK_FULL);  // call 2
    CHECK(fs.contents("/d/a") == text("ABCDcontent"));  // "ABCD" replaced the first four bytes ("old-") of "old-content"
}

TEST_CASE("InjectingVfs: ShortRead returns half of the bytes without an error, on files and on open_read sources") {
    SimFs fs = fresh();
    InjectingVfs vfs(fs, Plan{2, FaultKind::ShortRead});
    auto f = vfs.open_readwrite("/d/a");
    std::vector<std::byte> buf(8);
    CHECK(f->read_at(0, buf) == 4);  // call 2: half of 8
    CHECK(f->read_at(0, buf) == 8);  // single shot

    InjectingVfs vfs2(fs, Plan{2, FaultKind::ShortRead});
    auto r = vfs2.open_read("/d/a");
    CHECK(r->read_at(0, buf) == 4);
}

TEST_CASE("InjectingVfs: ReplaceIncomplete with a backup leaves the half-done state, without a backup it fails and does nothing") {
    {
        SimFs fs = fresh();
        {
            auto t = fs.create_exclusive("/d/t");
            t->write_at(0, text("new"));
        }
        InjectingVfs vfs(fs, Plan{1, FaultKind::ReplaceIncomplete, AG4_REPLACE_INCOMPLETE});
        CHECK(status_of([&] { vfs.replace("/d/a", "/d/t", "/d/b"); }) == AG4_REPLACE_INCOMPLETE);
        CHECK_FALSE(fs.exists("/d/a"));                    // the original name is gone ...
        CHECK(fs.contents("/d/b") == text("old-content"));  // ... its data is under the backup name
        CHECK(fs.contents("/d/t") == text("new"));         // the replacement was not moved
    }
    {
        SimFs fs = fresh();
        {
            auto t = fs.create_exclusive("/d/t");
            t->write_at(0, text("new"));
        }
        InjectingVfs vfs(fs, Plan{1, FaultKind::ReplaceIncomplete, AG4_REPLACE_INCOMPLETE});
        CHECK(status_of([&] { vfs.replace("/d/a", "/d/t", ""); }) == AG4_REPLACE_FAILED);
        CHECK(fs.contents("/d/a") == text("old-content"));  // nothing was done
        CHECK(fs.exists("/d/t"));
    }
}

TEST_CASE("InjectingVfs: after a Crash every later call throws SimulatedCrash and nothing changes") {
    SimFs fs = fresh();
    InjectingVfs vfs(fs, Plan{3, FaultKind::Crash});
    auto f = vfs.open_readwrite("/d/a");      // 1
    f->write_at(0, text("AAAA"));             // 2
    CHECK_THROWS_AS(f->write_at(4, text("BBBB")), ag4::SimulatedCrash);  // 3: the crash
    CHECK(vfs.fired());
    CHECK(fs.contents("/d/a") == text("AAAAcontent"));  // "AAAA" replaced "old-"; the call that crashed was not performed
    CHECK_THROWS_AS(f->sync(), ag4::SimulatedCrash);                     // the handle is dead
    CHECK_THROWS_AS((void)vfs.exists("/d/a"), ag4::SimulatedCrash);      // so is the whole file system
    CHECK_THROWS_AS(vfs.remove("/d/a"), ag4::SimulatedCrash);
    CHECK(fs.exists("/d/a"));
    CHECK(vfs.calls() == 3);  // calls after the crash are not counted
}

TEST_CASE("InjectingVfs: Plan.at == 0 never fires; applicable() table") {
    SimFs fs = fresh();
    InjectingVfs vfs(fs, Plan{0, FaultKind::Error});
    (void)vfs.exists("/d/a");
    CHECK_FALSE(vfs.fired());

    CHECK(ag4::applicable(FaultKind::Error, Op::Exists));
    CHECK(ag4::applicable(FaultKind::Crash, Op::Sync));
    CHECK(ag4::applicable(FaultKind::ShortWrite, Op::Write));
    CHECK_FALSE(ag4::applicable(FaultKind::ShortWrite, Op::Read));
    CHECK(ag4::applicable(FaultKind::ShortRead, Op::Read));
    CHECK_FALSE(ag4::applicable(FaultKind::ShortRead, Op::Write));
    CHECK(ag4::applicable(FaultKind::ReplaceIncomplete, Op::Replace));
    CHECK_FALSE(ag4::applicable(FaultKind::ReplaceIncomplete, Op::RenameNew));
}

TEST_CASE("InjectingVfs: facts, resolve and copy_metadata are calls that can fail") {
    SimFs fs = fresh();
    {
        InjectingVfs vfs(fs);
        (void)vfs.facts("/d/a");
        (void)vfs.resolve("/d/a");
        vfs.copy_metadata("/d/a", "/d/a", {});
        REQUIRE(vfs.calls() == 3);
        CHECK(vfs.log() == std::vector<Op>({Op::Facts, Op::Resolve, Op::CopyMetadata}));
    }
    for (uint64_t n = 1; n <= 3; ++n) {
        InjectingVfs vfs(fs, Plan{n, FaultKind::Error, AG4_IO_ERROR});
        const auto status = status_of([&] {
            (void)vfs.facts("/d/a");
            (void)vfs.resolve("/d/a");
            vfs.copy_metadata("/d/a", "/d/a", {});
        });
        CHECK(status == AG4_IO_ERROR);
        CHECK(vfs.fired());
        CHECK(vfs.calls() == n);  // the failed call is the last one
    }
    CHECK(ag4::applicable(FaultKind::Error, Op::Facts));
    CHECK_FALSE(ag4::applicable(FaultKind::ShortRead, Op::Facts));
    CHECK_FALSE(ag4::applicable(FaultKind::ReplaceIncomplete, Op::CopyMetadata));
}

TEST_CASE("op_name and fault_name") {
    CHECK(std::string(ag4::op_name(Op::Facts)) == "facts");
    CHECK(std::string(ag4::op_name(Op::Resolve)) == "resolve");
    CHECK(std::string(ag4::op_name(Op::CopyMetadata)) == "copy_metadata");
    CHECK(std::string(ag4::op_name(Op::SyncDirectory)) == "sync_directory");
    CHECK(std::string(ag4::op_name(Op::CreateExclusive)) == "create_exclusive");
    CHECK(std::string(ag4::fault_name(FaultKind::ReplaceIncomplete)) == "ReplaceIncomplete");
}
