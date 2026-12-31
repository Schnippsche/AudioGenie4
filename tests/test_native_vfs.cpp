// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "io/file_source.hpp"
#include "io/native_vfs.hpp"
#include "support/matrix.hpp"
#include "vfs_conformance.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

using namespace testsupport;
using conformance::status_of;

namespace {

bool is_lock_conflict(ag4_status s) {
    return s == AG4_LOCKED || s == AG4_SHARING_VIOLATION;
}

std::vector<std::byte> text(const std::string& s) {
    std::vector<std::byte> v(s.size());
    for (size_t i = 0; i < s.size(); ++i) v[i] = static_cast<std::byte>(s[i]);
    return v;
}

}  // namespace

TEST_CASE("native Vfs: passes the Vfs conformance suite on every file system of the matrix", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            conformance::run_vfs_conformance(*vfs, utf8(dir.path()));
        }
    }
}

TEST_CASE("native Vfs: names with non-ASCII characters are listed, found and removed", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string base = utf8(dir.path());
            const std::string name = "K\xC3\xBCnstler - \xC3\x9Cn\xC3\xAF" "code \xF0\x9F\x8E\xB5.bin";
            {
                auto f = vfs->create_exclusive(base + "/" + name);
                f->write_at(0, text("x"));
            }
            CHECK(vfs->exists(base + "/" + name));
            // HFS+ and the exFAT driver of macOS store the name decomposed (NFD: u + U+0308 for the u umlaut); APFS and every other file system keep
            // the bytes.  Finding and removing work with either spelling (the checks around this one).
            const std::string decomposed = "Ku\xCC\x88nstler - U\xCC\x88ni\xCC\x88" "code \xF0\x9F\x8E\xB5.bin";
            const std::vector<std::string> listed = vfs->list(base);
            REQUIRE(listed.size() == 1);
#ifdef __APPLE__
            CHECK((listed[0] == name || listed[0] == decomposed));
            if (listed[0] == decomposed) note_finding(label_of(root) + ": names are stored decomposed (NFD); list() returns them as stored");
#else
            CHECK(listed[0] == name);
#endif
            vfs->remove(base + "/" + name);
            CHECK_FALSE(vfs->exists(base + "/" + name));
        }
    }
}

TEST_CASE("native Vfs: errors of the file system have the documented statuses", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string base = utf8(dir.path());
            CHECK(status_of([&] { (void)vfs->open_readwrite(base + "/missing"); }) == AG4_NOT_FOUND);
            CHECK(status_of([&] { (void)vfs->open_readwrite(base); }) == AG4_NOT_REGULAR_FILE);  // a directory
            CHECK(status_of([&] { (void)vfs->create_exclusive(base + "/no/such/dir/x"); }) == AG4_NOT_FOUND);
            CHECK(status_of([&] { (void)vfs->list(base + "/missing"); }) == AG4_NOT_FOUND);
            CHECK(status_of([&] { (void)vfs->create_exclusive(""); }) == AG4_INVALID_ARGUMENT);
            CHECK(status_of([&] { vfs->remove(base + "/missing"); }) == AG4_NOT_FOUND);
            CHECK(status_of([&] { vfs->remove(base); }) != AG4_OK);  // a directory is not removed by remove()
            CHECK(vfs->exists(base));
        }
    }
}

TEST_CASE("native Vfs: open_readwrite takes the write lock, a second writer is refused, readers are not", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string file = utf8(dir.path()) + "/locked.bin";
            {
                auto f = vfs->create_exclusive(file);
                f->write_at(0, text("0123456789"));
                CHECK_FALSE(f->holds_lock());  // a new private file takes no lock
            }
            auto first = vfs->open_readwrite(file);
            note_finding(label_of(root) + ": write lock " + (first->holds_lock() ? "held" : "NOT available"));
            if (!first->holds_lock()) continue;
            CHECK(is_lock_conflict(status_of([&] { (void)vfs->open_readwrite(file); })));
            CHECK_NOTHROW((void)vfs->open_read(file));  // reading is not excluded
            std::vector<std::byte> buf(10);
            CHECK(first->read_at(0, buf) == 10);          // and the lock holder reads and writes
            first->write_at(0, text("AB"));
            first.reset();                                // closing releases the lock
            auto second = vfs->open_readwrite(file);
            CHECK(second->holds_lock());
        }
    }
}

TEST_CASE("native Vfs: the lock holds against another process", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string file = utf8(dir.path()) + "/probe.bin";
            {
                auto f = vfs->create_exclusive(file);
                f->write_at(0, text("x"));
            }
            auto holder = vfs->open_readwrite(file);
            if (!holder->holds_lock()) continue;  // reported by the test above
            CHECK(run_process(AG4_LOCKPROBE_PATH, {file}) == 3);  // refused
            holder.reset();
            CHECK(run_process(AG4_LOCKPROBE_PATH, {file}) == 0);  // free again
        }
    }
}

#ifdef _WIN32
TEST_CASE("native Vfs (Windows): a long path, a path with forward slashes and a removed file that is still open elsewhere", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            fs::path deep = dir.path();
            for (int i = 0; i < 10; ++i) deep /= std::string(30, static_cast<char>('a' + i));
            deep.make_preferred();  // a \\?\ path is not normalized: one kind of separator only
            fs::create_directories(fs::path(L"\\\\?\\" + deep.wstring()));
            const std::string long_file = utf8(deep) + "/long.bin";
            REQUIRE(long_file.size() > 260);
            {
                auto f = vfs->create_exclusive(long_file);  // the library adds the prefix
                f->write_at(0, text("long"));
            }
            CHECK(vfs->exists(long_file));

            // forward slashes and backslashes mixed
            std::string mixed = utf8(dir.path());
            std::replace(mixed.begin(), mixed.end(), '\\', '/');
            {
                auto f = vfs->create_exclusive(mixed + "/slash.bin");
                f->write_at(0, text("s"));
            }
            CHECK(vfs->exists(utf8(dir.path()) + "\\slash.bin"));

            // POSIX delete semantics: the name is free at once although another handle (with share delete) is open
            const std::string open_file = utf8(dir.path()) + "/open.bin";
            {
                auto f = vfs->create_exclusive(open_file);
                f->write_at(0, text("o"));
            }
            auto reader = vfs->open_read(open_file);  // FileSource: opened with all share modes
            vfs->remove(open_file);
            if (fs_name(root.path) == "NTFS") {
                CHECK_FALSE(vfs->exists(open_file));  // POSIX delete semantics: the name is gone at once
                CHECK_NOTHROW((void)vfs->create_exclusive(open_file));
            } else {
                // FAT defers the deletion until the last handle is closed and the name stays reserved (access denied): a finding, not a bug
                const ag4_status now = status_of([&] { (void)vfs->create_exclusive(open_file); });
                note_finding(label_of(root) + ": a removed file that is still open: the name can be used again at once: " +
                             (now == AG4_OK ? "yes" : std::string("no (") + ag4_status_name(now) + ")"));
            }
            reader.reset();
            if (!vfs->exists(open_file)) CHECK_NOTHROW((void)vfs->create_exclusive(open_file));  // free once the last handle is closed
        }
    }
}
#endif

TEST_CASE("native Vfs: names are case-insensitive on FAT and NTFS", "[fs]") {
    for (const Root& root : matrix_roots()) {
        const std::string name = fs_name(root.path);
        if (name != "FAT32" && name != "exFAT" && name != "NTFS") continue;
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string base = utf8(dir.path());
            { auto f = vfs->create_exclusive(base + "/Case.bin"); }
            CHECK(status_of([&] { (void)vfs->create_exclusive(base + "/case.bin"); }) == AG4_IO_ERROR);  // the same name
            CHECK(vfs->exists(base + "/CASE.BIN"));
            CHECK(vfs->list(base) == std::vector<std::string>({"Case.bin"}));  // the case of the creation is kept
        }
    }
}

TEST_CASE("native Vfs: FAT32 cannot hold a file of 4 GiB", "[fs]") {
    for (const Root& root : matrix_roots()) {
        if (fs_name(root.path) != "FAT32" && fs_name(root.path) != "vfat") continue;
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            auto f = vfs->create_exclusive(utf8(dir.path()) + "/big.bin");
            const ag4_status status = status_of([&] { f->truncate(4ull << 30); });
            INFO("status: " << ag4_status_name(status));
            CHECK((status == AG4_VALUE_TOO_LARGE || status == AG4_DISK_FULL));
            CHECK(f->size() < (4ull << 30));
        }
    }
}

TEST_CASE("native Vfs: facts about the file system (reported to stderr, not asserted)", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string base = utf8(dir.path());
            const std::string label = label_of(root);

            // time stamps: the granularity and whether the file system has a change time of its own
#ifdef _WIN32
            constexpr int64_t per_second = 10000000;
#else
            constexpr int64_t per_second = 1000000000;
#endif
            bool two_s = true;
            bool one_s = true;
            bool hundred_ms = true;
            bool change_equals_write = true;
            for (int i = 0; i < 5; ++i) {
                const std::string file = base + "/t" + std::to_string(i) + ".bin";
                {
                    auto f = vfs->create_exclusive(file);
                    f->write_at(0, text("x"));
                }
                const auto src = ag4::FileSource::open(file);
                const int64_t m = src->stat().modification_time;
                two_s = two_s && m % (2 * per_second) == 0;
                one_s = one_s && m % per_second == 0;
                hundred_ms = hundred_ms && m % (per_second / 10) == 0;
                change_equals_write = change_equals_write && src->stat().change_time == m;
                std::this_thread::sleep_for(std::chrono::milliseconds(37));
            }
            note_finding(label + ": modification time granularity: " +
                         (two_s ? "2 s or coarser" : one_s ? "1 s" : hundred_ms ? "100 ms" : "finer than 100 ms"));
            note_finding(label + ": change time equals modification time: " + (change_equals_write ? "yes" : "no"));

            // names
            {
                auto f = vfs->create_exclusive(base + "/Fact.bin");
            }
            note_finding(label + ": names are case-" + (vfs->exists(base + "/fact.bin") ? "insensitive" : "sensitive"));

            // the largest file (not on exFAT: SetLength is instant there, but closing the handle writes the zeros of the new range, about 6 minutes
            // for 4 GiB on a USB stick, see docs/filesystems.md)
            if (fs_name(root.path) == "exFAT" || fs_name(root.path) == "exfat") {
                note_finding(label + ": resizing a file to 4 GiB: not tried (exFAT allocates the clusters, minutes on a USB stick)");
            } else {
                auto f = vfs->create_exclusive(base + "/big.bin");
                const auto start = std::chrono::steady_clock::now();
                const ag4_status s = status_of([&] { f->truncate(4ull << 30); });
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
                note_finding(label + ": resizing a file to 4 GiB: " + ag4_status_name(s) + " (" + std::to_string(ms) + " ms)");
            }

            // directory sync
            const ag4_status ds = status_of([&] { vfs->sync_directory(base); });
            note_finding(label + ": directory sync: " + ag4_status_name(ds));
        }
    }
}
