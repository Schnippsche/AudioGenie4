// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "support/tempdir.hpp"
#include "testing/simfs.hpp"
#include "vfs_conformance.hpp"

#include <string>
#include <vector>

using ag4::SimFs;
using conformance::status_of;

namespace {

std::vector<std::byte> text(const std::string& s) {
    std::vector<std::byte> v(s.size());
    for (size_t i = 0; i < s.size(); ++i) v[i] = static_cast<std::byte>(s[i]);
    return v;
}

}  // namespace

TEST_CASE("SimFs: passes the Vfs conformance suite") {
    SimFs fs;
    fs.mkdir("/work");
    conformance::run_vfs_conformance(fs, "/work");
}

TEST_CASE("SimFs: passes the Vfs metadata conformance suite") {
    SimFs fs;
    fs.mkdir("/work");
    conformance::run_vfs_metadata_conformance(fs, "/work");
}

TEST_CASE("SimFs: hard links share one file, link_count counts the names") {
    SimFs fs;
    fs.mkdir("/m");
    fs.put_file("/m/a", testsupport::pattern(8, 1));
    CHECK(fs.facts("/m/a").link_count == 1);
    fs.link("/m/a", "/m/b");
    CHECK(fs.facts("/m/a").link_count == 2);
    CHECK(fs.facts("/m/b").link_count == 2);
    {
        auto f = fs.open_readwrite("/m/a");
        f->write_at(0, testsupport::pattern(8, 2));
    }
    CHECK(fs.contents("/m/b") == testsupport::pattern(8, 2));  // an in place write changes all names
    fs.remove("/m/a");
    CHECK(fs.facts("/m/b").link_count == 1);
    CHECK(status_of([&] { fs.link("/m/missing", "/m/c"); }) == AG4_NOT_FOUND);
    CHECK(status_of([&] { fs.link("/m/b", "/m/b"); }) == AG4_IO_ERROR);  // the new name exists
}

TEST_CASE("SimFs: resolve follows symbolic links, facts does not") {
    SimFs fs;
    fs.mkdir("/m");
    fs.mkdir("/n");
    fs.put_file("/n/real", testsupport::pattern(8, 1));
    fs.symlink("/m/l", "/n/real");
    fs.symlink("/m/dangling", "/n/missing");
    fs.symlink("/m/chain", "/m/l");
    CHECK(fs.facts("/m/l").is_symlink);
    CHECK(fs.resolve("/m/l") == "/n/real");
    CHECK(fs.resolve("/m/chain") == "/n/real");
    CHECK_FALSE(fs.facts("/n/real").is_symlink);
    CHECK(fs.resolve("/n/real") == "/n/real");
    CHECK(status_of([&] { (void)fs.resolve("/m/dangling"); }) == AG4_NOT_FOUND);
    fs.symlink("/m/loop1", "/m/loop2");
    fs.symlink("/m/loop2", "/m/loop1");
    CHECK(status_of([&] { (void)fs.resolve("/m/loop1"); }) == AG4_IO_ERROR);  // too many links
    // a link is a name: it is listed, it exists, and it can be removed without touching the target
    CHECK(fs.exists("/m/l"));
    CHECK(fs.list("/m") == std::vector<std::string>({"chain", "dangling", "l", "loop1", "loop2"}));
    fs.remove("/m/l");
    CHECK_FALSE(fs.exists("/m/l"));
    CHECK(fs.exists("/n/real"));
}

TEST_CASE("SimFs: opening a symbolic link reaches the target, creating over a link name fails") {
    SimFs fs;
    fs.mkdir("/m");
    fs.put_file("/m/real", testsupport::pattern(8, 1));
    fs.symlink("/m/l", "/m/real");
    {
        auto f = fs.open_readwrite("/m/l");
        f->write_at(0, testsupport::pattern(8, 2));
    }
    CHECK(fs.contents("/m/real") == testsupport::pattern(8, 2));
    CHECK(fs.open_read("/m/l")->size() == 8);
    CHECK(status_of([&] { (void)fs.create_exclusive("/m/l"); }) == AG4_IO_ERROR);
}

TEST_CASE("SimFs: copy_metadata copies mode and attributes and, on request, the modification time") {
    SimFs fs;
    fs.mkdir("/m");
    fs.put_file("/m/a", testsupport::pattern(8, 1));
    fs.put_file("/m/b", testsupport::pattern(8, 2));
    SimFs::Meta m;
    m.mode = 0640;
    m.xattrs = {{"user.rating", "5"}};
    m.mtime = 1700000000;
    fs.set_meta("/m/a", m);
    fs.copy_metadata("/m/a", "/m/b", {});
    CHECK(fs.meta("/m/b").mode == 0640);
    CHECK(fs.meta("/m/b").xattrs == m.xattrs);
    CHECK(fs.meta("/m/b").mtime != 1700000000);
    fs.copy_metadata("/m/a", "/m/b", {.keep_modification_time = true});
    CHECK(fs.meta("/m/b").mtime == 1700000000);
    // the replacement brings its own metadata: that is why the copy is needed
    fs.put_file("/m/c", testsupport::pattern(8, 3));
    fs.replace("/m/a", "/m/c", {});
    CHECK(fs.meta("/m/a").mode == 0644);
    CHECK(fs.facts("/m/a").read_only == false);
}

TEST_CASE("SimFs: read_only comes from the metadata") {
    SimFs fs;
    fs.mkdir("/m");
    fs.put_file("/m/a", testsupport::pattern(8, 1));
    SimFs::Meta m;
    m.read_only = true;
    fs.set_meta("/m/a", m);
    CHECK(fs.facts("/m/a").read_only);
}

TEST_CASE("SimFs: directories and setup helpers") {
    SimFs fs;
    CHECK(fs.exists("/"));
    fs.mkdir("/music");
    fs.mkdir("/music");  // again: no error
    fs.mkdir("/music/rock");
    CHECK(status_of([&] { fs.mkdir("/a/b"); }) == AG4_NOT_FOUND);  // the parent is missing
    fs.put_file("/music/a.mp3", text("hello"));
    CHECK(fs.contents("/music/a.mp3") == text("hello"));
    CHECK(fs.list("/music") == std::vector<std::string>({"a.mp3", "rock"}));
    CHECK(fs.list("/") == std::vector<std::string>({"music"}));
    CHECK(status_of([&] { (void)fs.contents("/music/none"); }) == AG4_NOT_FOUND);
}

TEST_CASE("SimFs: invalid paths and cross-directory renames are refused") {
    SimFs fs;
    fs.mkdir("/d");
    fs.mkdir("/e");
    CHECK(status_of([&] { (void)fs.create_exclusive(""); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { (void)fs.create_exclusive("relative"); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { (void)fs.create_exclusive("/d/"); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { (void)fs.create_exclusive("//x"); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { (void)fs.create_exclusive("/"); }) == AG4_INVALID_ARGUMENT);
    fs.put_file("/d/a", text("x"));
    fs.put_file("/e/b", text("y"));
    CHECK(status_of([&] { fs.rename_new("/d/a", "/e/c"); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { fs.replace("/d/a", "/e/b", ""); }) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("SimFs: a file cannot grow beyond 64 MiB (the simulated disk is full)") {
    SimFs fs;
    fs.mkdir("/d");
    auto f = fs.create_exclusive("/d/big");
    const std::vector<std::byte> block(1 << 20);
    CHECK_NOTHROW(f->write_at(63ull << 20, block));  // ends exactly at 64 MiB
    CHECK(status_of([&] { f->write_at(63ull << 20, std::vector<std::byte>((1 << 20) + 1)); }) == AG4_DISK_FULL);
    CHECK(status_of([&] { f->truncate((64ull << 20) + 1); }) == AG4_DISK_FULL);
}

TEST_CASE("SimFs: a copy is independent of the original") {
    SimFs a;
    a.mkdir("/d");
    a.put_file("/d/x", text("one"));
    SimFs b(a);
    {
        auto f = b.open_readwrite("/d/x");
        f->write_at(0, text("TWO"));
    }
    b.remove("/d/x");
    CHECK(a.contents("/d/x") == text("one"));
    CHECK_FALSE(b.exists("/d/x"));
}

TEST_CASE("SimFs: the journal counts unsynced operations, a file sync removes only the data operations of that file") {
    SimFs fs;
    fs.mkdir("/d");
    auto f1 = fs.create_exclusive("/d/one");   // 1 directory operation
    auto f2 = fs.create_exclusive("/d/two");   // 1 directory operation
    CHECK(fs.pending_count() == 2);
    f1->write_at(0, text("aaaa"));
    f2->write_at(0, text("bbbb"));
    f1->write_at(4, text("cccc"));
    CHECK(fs.pending_count() == 5);
    f1->sync();
    CHECK(fs.pending_count() == 3);  // both writes of one are durable, the directory operations and the write to two are not
    fs.sync_directory("/d");
    CHECK(fs.pending_count() == 1);  // only the write to two is left
    f2->sync();
    CHECK(fs.pending_count() == 0);
}

using ag4::CrashCoverage;
using ag4::CrashVariant;
using Kind = ag4::CrashVariant::Kind;

TEST_CASE("crash: an unsynced write is lost, a synced write is kept") {
    SimFs fs;
    fs.mkdir("/d");
    fs.put_file("/d/a", text("old-old-old-"));
    {
        auto f = fs.open_readwrite("/d/a");
        f->write_at(0, text("NEW-"));
    }
    CHECK(fs.contents("/d/a") == text("NEW-old-old-"));
    SimFs lost(fs);
    lost.crash({Kind::Prefix, 0});
    CHECK(lost.contents("/d/a") == text("old-old-old-"));

    {
        auto f = fs.open_readwrite("/d/a");
        f->sync();
    }
    SimFs kept(fs);
    kept.crash({Kind::Prefix, 0});
    CHECK(kept.contents("/d/a") == text("NEW-old-old-"));
}

TEST_CASE("crash: a new file exists after a crash only if its directory entry was synced") {
    SimFs fs;
    fs.mkdir("/d");
    {
        auto f = fs.create_exclusive("/d/new");
        f->write_at(0, text("data"));
        f->sync();  // the data is durable, the name is not
    }
    SimFs without_dir_sync(fs);
    without_dir_sync.crash({Kind::Prefix, 0});
    CHECK_FALSE(without_dir_sync.exists("/d/new"));

    fs.sync_directory("/d");
    SimFs with_dir_sync(fs);
    with_dir_sync.crash({Kind::Prefix, 0});
    CHECK(with_dir_sync.contents("/d/new") == text("data"));
}

TEST_CASE("crash: renaming an unsynced file over the original leaves an empty file (the hazard of concept 6.3, step 4)") {
    const auto build = [](bool sync_temp) {
        SimFs fs;
        fs.mkdir("/d");
        fs.put_file("/d/a", text("old"));
        {
            auto tmp = fs.create_exclusive("/d/t");
            tmp->write_at(0, text("new"));
            if (sync_temp) tmp->sync();
        }
        fs.replace("/d/a", "/d/t", "");
        fs.sync_directory("/d");  // the rename is durable ...
        fs.crash({Kind::Prefix, 0});
        return fs;
    };
    SimFs hazard = build(false);
    CHECK(hazard.contents("/d/a").empty());  // ... but the data was not: the name now holds nothing
    SimFs safe = build(true);
    CHECK(safe.contents("/d/a") == text("new"));
}

TEST_CASE("crash: the variants Prefix, OnlyData and Torn") {
    SimFs base;
    base.mkdir("/d");
    base.put_file("/d/f", text("____________"));  // 12 bytes, durable
    {
        auto f = base.open_readwrite("/d/f");
        f->write_at(0, text("AAAA"));
        f->write_at(4, text("BBBB"));
        f->write_at(8, text("CCCC"));
    }
    REQUIRE(base.pending_count() == 3);
    const auto after = [&](CrashVariant v) {
        SimFs fs(base);
        fs.crash(v);
        return fs.contents("/d/f");
    };
    CHECK(after({Kind::Prefix, 0}) == text("____________"));
    CHECK(after({Kind::Prefix, 1}) == text("AAAA________"));
    CHECK(after({Kind::Prefix, 2}) == text("AAAABBBB____"));
    CHECK(after({Kind::Prefix, 3}) == text("AAAABBBBCCCC"));
    CHECK(after({Kind::Prefix, 99}) == text("AAAABBBBCCCC"));  // more than there is: everything
    CHECK(after({Kind::OnlyData, 1}) == text("____BBBB____"));  // a later write overtook the earlier one
    CHECK(after({Kind::OnlyData, 7}) == text("____________"));  // no such operation
    CHECK(after({Kind::Torn, 1}) == text("AAAABB______"));      // the first write complete, the second one half
    CHECK(after({Kind::Torn, 0}) == text("AA__________"));
}

TEST_CASE("crash: a torn write that extends the file") {
    SimFs fs;
    fs.mkdir("/d");
    fs.put_file("/d/f", text("ab"));
    {
        auto f = fs.open_readwrite("/d/f");
        f->write_at(2, text("cdef"));
    }
    fs.crash({Kind::Torn, 0});
    CHECK(fs.contents("/d/f") == text("abcd"));  // "cd" of "cdef"
}

TEST_CASE("crash: truncate is part of the journal") {
    SimFs fs;
    fs.mkdir("/d");
    fs.put_file("/d/f", text("0123456789"));
    {
        auto f = fs.open_readwrite("/d/f");
        f->truncate(4);
    }
    SimFs a(fs);
    a.crash({Kind::Prefix, 0});
    CHECK(a.contents("/d/f") == text("0123456789"));
    SimFs b(fs);
    b.crash({Kind::Prefix, 1});
    CHECK(b.contents("/d/f") == text("0123"));
}

TEST_CASE("crash: the states in the middle of a replace with a backup") {
    SimFs base;
    base.mkdir("/d");
    base.put_file("/d/a", text("old"));
    {
        auto tmp = base.create_exclusive("/d/t");
        tmp->write_at(0, text("new"));
        tmp->sync();
    }
    base.sync_directory("/d");  // the temp file is durable, the replace is not
    base.replace("/d/a", "/d/t", "/d/b");
    REQUIRE(base.pending_count() == 3);  // original -> backup, replacement -> original, remove backup
    const auto state = [&](size_t k) {
        SimFs fs(base);
        fs.crash({Kind::Prefix, k});
        return fs;
    };
    SimFs s0 = state(0);
    CHECK(s0.contents("/d/a") == text("old"));
    CHECK(s0.exists("/d/t"));
    SimFs s1 = state(1);  // the half-done ReplaceFileW: the original name is gone, the data is under the backup name
    CHECK_FALSE(s1.exists("/d/a"));
    CHECK(s1.contents("/d/b") == text("old"));
    CHECK(s1.contents("/d/t") == text("new"));
    SimFs s2 = state(2);
    CHECK(s2.contents("/d/a") == text("new"));
    CHECK(s2.contents("/d/b") == text("old"));
    SimFs s3 = state(3);
    CHECK(s3.contents("/d/a") == text("new"));
    CHECK_FALSE(s3.exists("/d/b"));
}

TEST_CASE("crash_variants: coverage") {
    SimFs fs;
    fs.mkdir("/d");
    fs.put_file("/d/f", text("________"));
    CHECK(fs.crash_variants(CrashCoverage::Coarse) == std::vector<CrashVariant>({{Kind::Prefix, 0}}));  // nothing pending

    {
        auto f = fs.open_readwrite("/d/f");
        for (int i = 0; i < 4; ++i) f->write_at(static_cast<uint64_t>(i) * 2, text("xx"));
    }
    REQUIRE(fs.pending_count() == 4);
    const std::vector<CrashVariant> coarse = {{Kind::Prefix, 0}, {Kind::Prefix, 4}, {Kind::Prefix, 2},
                                              {Kind::OnlyData, 3}, {Kind::Torn, 3}, {Kind::Torn, 0}};
    CHECK(fs.crash_variants(CrashCoverage::Coarse) == coarse);
    const auto all = fs.crash_variants(CrashCoverage::Exhaustive);
    CHECK(all.size() == 5 + 4 + 4);  // Prefix 0..4, OnlyData 0..3, Torn 0..3
    CHECK(all.front() == CrashVariant{Kind::Prefix, 0});
}

TEST_CASE("CrashVariant: description") {
    CHECK(CrashVariant{Kind::Prefix, 3}.describe() == "prefix 3");
    CHECK(CrashVariant{Kind::OnlyData, 2}.describe() == "only write 2");
    CHECK(CrashVariant{Kind::Torn, 4}.describe() == "torn write 4");
}

TEST_CASE("SimulatedCrash is an exception with a fixed text") {
    try {
        throw ag4::SimulatedCrash();
    } catch (const std::exception& e) {
        CHECK(std::string(e.what()) == "simulated crash");
    }
}
