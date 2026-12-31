// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "io/artifacts.hpp"
#include "io/native_vfs.hpp"
#include "io/targets.hpp"
#include "support/matrix.hpp"
#include "support/tempdir.hpp"
#include "testing/simfs.hpp"

#include <filesystem>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

using namespace ag4;

namespace {

template <class F>
ag4_status status_of(F&& f) {
    try {
        f();
    } catch (const Failure& x) {
        return x.status();
    }
    return AG4_OK;
}

}  // namespace

TEST_CASE("precheck_rebuild: a plain file") {
    SimFs fs;
    fs.mkdir("/m");
    fs.put_file("/m/a.mp3", testsupport::pattern(8, 1));
    const SaveTarget t = precheck_rebuild(fs, "/m/a.mp3");
    CHECK(t.path == "/m/a.mp3");
    CHECK(t.directory == "/m");
    CHECK(t.name == "a.mp3");
    CHECK_FALSE(t.followed_link);
    // a file in the root directory
    fs.put_file("/b.mp3", testsupport::pattern(8, 1));
    const SaveTarget root = precheck_rebuild(fs, "/b.mp3");
    CHECK(root.directory == "/");
    CHECK(root.name == "b.mp3");
}

TEST_CASE("precheck_rebuild: missing file, directory, read-only file") {
    SimFs fs;
    fs.mkdir("/m");
    fs.mkdir("/m/d");
    fs.put_file("/m/ro.mp3", testsupport::pattern(8, 1));
    SimFs::Meta ro;
    ro.read_only = true;
    fs.set_meta("/m/ro.mp3", ro);
    CHECK(status_of([&] { precheck_rebuild(fs, "/m/missing.mp3"); }) == AG4_NOT_FOUND);
    CHECK(status_of([&] { precheck_rebuild(fs, "/m/d"); }) == AG4_NOT_REGULAR_FILE);
    CHECK(status_of([&] { precheck_rebuild(fs, "/m/ro.mp3"); }) == AG4_READ_ONLY_FILE);
    CHECK(status_of([&] { precheck_inplace(fs, "/m/ro.mp3"); }) == AG4_READ_ONLY_FILE);
    CHECK(status_of([&] { precheck_inplace(fs, "/m/missing.mp3"); }) == AG4_NOT_FOUND);
    CHECK(status_of([&] { precheck_inplace(fs, "/m/d"); }) == AG4_NOT_REGULAR_FILE);
}

TEST_CASE("precheck: hard links refuse a rebuild unless allowed, an in place write is fine") {
    SimFs fs;
    fs.mkdir("/m");
    fs.put_file("/m/a.mp3", testsupport::pattern(8, 1));
    fs.link("/m/a.mp3", "/m/b.mp3");
    CHECK(status_of([&] { precheck_rebuild(fs, "/m/a.mp3"); }) == AG4_HARD_LINKED);
    CHECK(status_of([&] { precheck_rebuild(fs, "/m/a.mp3", {.allow_breaking_hard_links = true}); }) == AG4_OK);
    CHECK(status_of([&] { precheck_inplace(fs, "/m/a.mp3"); }) == AG4_OK);
    // one name left: fine again
    fs.remove("/m/b.mp3");
    CHECK(status_of([&] { precheck_rebuild(fs, "/m/a.mp3"); }) == AG4_OK);
}

TEST_CASE("precheck: a symbolic link leads to the target, whose directory is used") {
    SimFs fs;
    fs.mkdir("/m");
    fs.mkdir("/n");
    fs.put_file("/n/real.mp3", testsupport::pattern(8, 1));
    fs.symlink("/m/l.mp3", "/n/real.mp3");
    const SaveTarget t = precheck_rebuild(fs, "/m/l.mp3");
    CHECK(t.path == "/n/real.mp3");
    CHECK(t.directory == "/n");
    CHECK(t.name == "real.mp3");
    CHECK(t.followed_link);
    // a link to a link
    fs.symlink("/m/chain.mp3", "/m/l.mp3");
    CHECK(precheck_rebuild(fs, "/m/chain.mp3").path == "/n/real.mp3");
    // the rules apply to the final target: a hard linked target
    fs.link("/n/real.mp3", "/n/other.mp3");
    CHECK(status_of([&] { precheck_rebuild(fs, "/m/l.mp3"); }) == AG4_HARD_LINKED);
    CHECK(status_of([&] { precheck_inplace(fs, "/m/l.mp3"); }) == AG4_OK);
    // a link that leads nowhere
    fs.symlink("/m/dangling.mp3", "/n/missing.mp3");
    CHECK(status_of([&] { precheck_rebuild(fs, "/m/dangling.mp3"); }) == AG4_NOT_FOUND);
    // a link to a read-only file
    fs.symlink("/m/to-ro.mp3", "/n/real.mp3");
    SimFs::Meta ro;
    ro.read_only = true;
    fs.set_meta("/n/real.mp3", ro);
    CHECK(status_of([&] { precheck_inplace(fs, "/m/to-ro.mp3"); }) == AG4_READ_ONLY_FILE);
}

TEST_CASE("a rebuild through a symbolic link replaces the target, the link stays a link (SimFs)") {
    SimFs fs;
    fs.mkdir("/m");
    fs.mkdir("/n");
    fs.put_file("/n/real.mp3", testsupport::pattern(8, 1));
    fs.symlink("/m/l.mp3", "/n/real.mp3");
    const SaveTarget t = precheck_rebuild(fs, "/m/l.mp3");
    TempFile temp = create_temp(fs, t.directory, t.name);
    temp.file->write_at(0, testsupport::pattern(8, 2));
    temp.file->sync();
    temp.file.reset();
    fs.replace(t.path, temp.path, {});
    CHECK(fs.facts("/m/l.mp3").is_symlink);
    CHECK(fs.contents("/n/real.mp3") == testsupport::pattern(8, 2));
    CHECK(fs.list("/n") == std::vector<std::string>({"real.mp3"}));  // no temp file left
    CHECK(fs.list("/m") == std::vector<std::string>({"l.mp3"}));     // and none next to the link
}

TEST_CASE("the rules on the real file systems", "[fs]") {
    for (const testsupport::Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            testsupport::ScopedDir dir(root);
            auto vfs = make_native_vfs();
            const std::string base = testsupport::utf8(dir.path());
            testsupport::write_file(dir.path() / "a.bin", testsupport::pattern(16, 1));

            SECTION("a plain file: the name is not a link, whatever the spelling of the path") {
                const SaveTarget t = precheck_rebuild(*vfs, base + "/a.bin");
                CHECK(t.name == "a.bin");
                CHECK_FALSE(t.followed_link);
#ifdef _WIN32
                const SaveTarget backslashes = precheck_rebuild(*vfs, base + "\\a.bin");  // a separator on Windows only
                CHECK_FALSE(backslashes.followed_link);
                CHECK(backslashes.name == "a.bin");
#endif
            }
            SECTION("a hard link, where the file system has them") {
                std::error_code ec;
                std::filesystem::create_hard_link(dir.path() / "a.bin", dir.path() / "h.bin", ec);
                if (ec) {
                    testsupport::note_finding(testsupport::label_of(root) + ": precheck: no hard links to test (" + ec.message() + ")");
                } else {
                    CHECK(status_of([&] { precheck_rebuild(*vfs, base + "/a.bin"); }) == AG4_HARD_LINKED);
                    CHECK(status_of([&] { precheck_rebuild(*vfs, base + "/a.bin", {.allow_breaking_hard_links = true}); }) == AG4_OK);
                    CHECK(status_of([&] { precheck_inplace(*vfs, base + "/a.bin"); }) == AG4_OK);
                }
            }
            SECTION("a symbolic link, where the process may create one") {
                std::filesystem::create_directory(dir.path() / "sub");
                std::error_code ec;
                std::filesystem::create_symlink(dir.path() / "a.bin", dir.path() / "sub" / "l.bin", ec);
                if (ec) {
                    testsupport::note_finding(testsupport::label_of(root) + ": precheck: no symbolic links to test (" + ec.message() + ")");
                } else {
                    const SaveTarget t = precheck_rebuild(*vfs, base + "/sub/l.bin");
                    CHECK(t.followed_link);
                    CHECK(t.name == "a.bin");
                    // the whole rebuild through the link, with the real names and the real replace
                    TempFile temp = create_temp(*vfs, t.directory, t.name);
                    temp.file->write_at(0, testsupport::pattern(16, 2));
                    temp.file->sync();
                    temp.file.reset();
                    vfs->replace(t.path, temp.path, {});
                    CHECK(vfs->facts(base + "/sub/l.bin").is_symlink);
                    CHECK(testsupport::read_file(dir.path() / "a.bin") == testsupport::pattern(16, 2));
                    CHECK(vfs->list(base) == std::vector<std::string>({"a.bin", "sub"}));
                    CHECK(vfs->list(base + "/sub") == std::vector<std::string>({"l.bin"}));
                }
            }
            SECTION("a read-only file (the attribute, or the permissions)") {
                std::error_code ec;
                std::filesystem::permissions(dir.path() / "a.bin", std::filesystem::perms::owner_read, std::filesystem::perm_options::replace, ec);
                const bool effective = !ec && (std::filesystem::status(dir.path() / "a.bin").permissions() & std::filesystem::perms::owner_write) ==
                                                  std::filesystem::perms::none;
#ifndef _WIN32
                const bool is_root = ::geteuid() == 0;  // root may write anyway
#else
                const bool is_root = false;
#endif
                if (!effective || is_root) {
                    testsupport::note_finding(testsupport::label_of(root) + ": precheck: read-only files cannot be made here");
                } else {
                    CHECK(status_of([&] { precheck_rebuild(*vfs, base + "/a.bin"); }) == AG4_READ_ONLY_FILE);
                    CHECK(status_of([&] { precheck_inplace(*vfs, base + "/a.bin"); }) == AG4_READ_ONLY_FILE);
                }
                std::filesystem::permissions(dir.path() / "a.bin", std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);
            }
#ifndef _WIN32
            SECTION("a directory that cannot be written: no temporary file") {
                std::error_code ec;
                std::filesystem::permissions(dir.path(), std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
                                             std::filesystem::perm_options::replace, ec);
                const bool effective = !ec && ::access(base.c_str(), W_OK) != 0;
                if (!effective) {
                    testsupport::note_finding(testsupport::label_of(root) + ": precheck: a directory cannot be made unwritable here");
                } else {
                    CHECK(status_of([&] { (void)create_temp(*vfs, base, "a.bin"); }) == AG4_DIRECTORY_NOT_WRITABLE);
                }
                std::filesystem::permissions(dir.path(), std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);
            }
#endif
        }
    }
}
