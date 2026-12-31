// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "io/file_source.hpp"
#include "io/identity.hpp"
#include "io/source.hpp"
#include "support/tempdir.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

using namespace testsupport;

namespace {

template <class F>
ag4::Failure failure_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x;
    }
    FAIL("no Failure was thrown");
    throw std::logic_error("unreachable");
}

void settle() {  // timestamps of file systems have a granularity; let it pass before changing a file
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
}

}  // namespace

TEST_CASE("FileSource: size, stat and reads inside, at the end and behind the end") {
    TempDir dir;
    const auto data = pattern(100000);
    const fs::path file = dir.path() / "a.bin";
    write_file(file, data);

    const auto src = ag4::FileSource::open(utf8(file));
    CHECK(src->size() == 100000);
    CHECK(src->stat().size == 100000);
    CHECK(src->stat().link_count >= 1);

    std::vector<std::byte> buf(1000);
    CHECK(src->read_at(500, buf) == 1000);
    CHECK(std::equal(buf.begin(), buf.end(), data.begin() + 500));
    CHECK(src->read_at(99500, buf) == 500);  // short at the end
    CHECK(std::equal(buf.begin(), buf.begin() + 500, data.begin() + 99500));
    CHECK(src->read_at(100000, buf) == 0);
    CHECK(src->read_at(200000, buf) == 0);
    CHECK(src->read_at(0, std::span<std::byte>()) == 0);

    std::vector<std::byte> all(100000);
    CHECK(src->read_at(0, all) == 100000);
    CHECK(all == data);
}

TEST_CASE("FileSource: an empty file") {
    TempDir dir;
    const fs::path file = dir.path() / "empty.bin";
    write_file(file, {});
    const auto src = ag4::FileSource::open(utf8(file));
    CHECK(src->size() == 0);
    std::vector<std::byte> buf(10);
    CHECK(src->read_at(0, buf) == 0);
}

TEST_CASE("FileSource: many threads read different ranges of one source at once") {
    TempDir dir;
    const auto data = pattern(4 << 20);
    const fs::path file = dir.path() / "big.bin";
    write_file(file, data);
    const auto src = ag4::FileSource::open(utf8(file));

    std::atomic<int> mismatches{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            std::mt19937 rng(1234 + t);
            std::vector<std::byte> buf(65536);
            for (int i = 0; i < 2000; ++i) {
                const uint64_t offset = rng() % data.size();
                const size_t length = 1 + rng() % buf.size();
                const size_t got = src->read_at(offset, std::span<std::byte>(buf.data(), length));
                const size_t expected = static_cast<size_t>(std::min<uint64_t>(length, data.size() - offset));
                if (got != expected || !std::equal(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(got), data.begin() + static_cast<std::ptrdiff_t>(offset))) ++mismatches;
            }
        });
    }
    for (std::thread& th : threads) th.join();
    CHECK(mismatches == 0);
}

TEST_CASE("FileSource: offsets above 4 GiB work (sparse file)") {
    TempDir dir;
    const fs::path file = dir.path() / "sparse.bin";
    const uint64_t size = 5ull << 30;
    if (!make_sparse_file(file, size)) {
        WARN("sparse files are not available here, the 64-bit offset test is skipped");
        return;
    }
    const std::vector<std::byte> marker = pattern(16, 99);
    REQUIRE(write_at(file, size - 16, marker));
    REQUIRE(write_at(file, (4ull << 30) + 10, marker));

    const auto src = ag4::FileSource::open(utf8(file));
    CHECK(src->size() == size);
    std::vector<std::byte> buf(16);
    CHECK(src->read_at(size - 16, buf) == 16);
    CHECK(buf == marker);
    CHECK(src->read_at((4ull << 30) + 10, buf) == 16);
    CHECK(buf == marker);
    CHECK(src->read_at((4ull << 30) - 8, buf) == 16);  // across the 4 GiB border: zeros, then zeros
    CHECK(src->read_at(size, buf) == 0);
}

TEST_CASE("FileSource: a path with non-ASCII characters (valid UTF-8)") {
    TempDir dir;
    const fs::path file = dir.path() / fs::path(u8"K\u00FCnstler - \u00DCn\u00EFcode \U0001F3B5.bin");
    write_file(file, pattern(10));
    const auto src = ag4::FileSource::open(utf8(file));
    CHECK(src->size() == 10);
}

TEST_CASE("FileSource: reads count as read calls (CountingSource over a real file)") {
    TempDir dir;
    const fs::path file = dir.path() / "c.bin";
    write_file(file, pattern(200000));
    const auto src = ag4::FileSource::open(utf8(file));
    ag4::CountingSource counted(*src);
    (void)ag4::read_content_sample(counted);
    CHECK(counted.calls() == 2);
}

TEST_CASE("FileSource::open: errors") {
    TempDir dir;
    CHECK(failure_of([&] { (void)ag4::FileSource::open(utf8(dir.path() / "missing.bin")); }).status() == AG4_NOT_FOUND);
    CHECK(failure_of([&] { (void)ag4::FileSource::open(utf8(dir.path() / "no" / "such" / "dir" / "x.bin")); }).status() == AG4_NOT_FOUND);
    CHECK(failure_of([&] { (void)ag4::FileSource::open(utf8(dir.path())); }).status() == AG4_NOT_REGULAR_FILE);  // a directory
    CHECK(failure_of([&] { (void)ag4::FileSource::open(""); }).status() == AG4_INVALID_ARGUMENT);
    CHECK(failure_of([&] { (void)ag4::FileSource::open(std::string("a\0b", 3)); }).status() == AG4_INVALID_ARGUMENT);
}

TEST_CASE("record_identity and verify_identity: an unchanged file passes, a change is reported with its part") {
    TempDir dir;
    const fs::path file = dir.path() / "id.bin";
    write_file(file, pattern(50000));

    ag4::Identity recorded;
    {
        const auto src = ag4::FileSource::open(utf8(file));
        recorded = ag4::record_identity(*src);
    }
    {
        const auto again = ag4::FileSource::open(utf8(file));
        CHECK_NOTHROW(ag4::verify_identity(*again, recorded));
    }

    settle();
    append_file(file, pattern(1));  // size changes
    {
        const auto src = ag4::FileSource::open(utf8(file));
        const ag4::Failure f = failure_of([&] { ag4::verify_identity(*src, recorded); });
        CHECK(f.status() == AG4_FILE_CHANGED);
        CHECK(std::string(f.what()) == "the file changed since it was analyzed: size");
    }
}

TEST_CASE("verify_identity: same size, other bytes, restored modification time: the change time still gives it away") {
    TempDir dir;
    const fs::path file = dir.path() / "same.bin";
    write_file(file, pattern(50000));
    const auto original_time = fs::last_write_time(file);

    ag4::Identity recorded;
    {
        const auto src = ag4::FileSource::open(utf8(file));
        recorded = ag4::record_identity(*src);
    }
    settle();
    write_file(file, pattern(50000, 2));  // same size, other content
    fs::last_write_time(file, original_time);
    {
        const auto src = ag4::FileSource::open(utf8(file));
        const ag4::Failure f = failure_of([&] { ag4::verify_identity(*src, recorded); });
        CHECK(f.status() == AG4_FILE_CHANGED);
        CHECK(std::string(f.what()) == "the file changed since it was analyzed: change time");
    }
}

TEST_CASE("verify_identity: a file replaced by another one with the same content is a different file") {
    TempDir dir;
    const fs::path file = dir.path() / "orig.bin";
    const fs::path other = dir.path() / "other.bin";
    write_file(file, pattern(50000));

    ag4::Identity recorded;
    {
        const auto src = ag4::FileSource::open(utf8(file));
        recorded = ag4::record_identity(*src);
    }
    settle();
    write_file(other, pattern(50000));
    fs::rename(other, file);  // replaces the original, as a tagger that rebuilds does
    {
        const auto src = ag4::FileSource::open(utf8(file));
        const ag4::Failure f = failure_of([&] { ag4::verify_identity(*src, recorded); });
        CHECK(f.status() == AG4_FILE_CHANGED);
        CHECK(std::string(f.what()) == "the file changed since it was analyzed: file identity");
    }
}

TEST_CASE("verify_identity: a wrong stat part is named before the content, a wrong sample is named when the stat is equal") {
    TempDir dir;
    const fs::path file = dir.path() / "parts.bin";
    write_file(file, pattern(100000));
    const auto src = ag4::FileSource::open(utf8(file));

    ag4::Identity recorded = ag4::record_identity(*src);
    recorded.stat.size += 1;
    recorded.sample ^= 1;  // both differ: the stat part comes first
    CHECK(std::string(failure_of([&] { ag4::verify_identity(*src, recorded); }).what()) ==
          "the file changed since it was analyzed: size");

    recorded = ag4::record_identity(*src);
    recorded.sample ^= 1;  // stat equal, only the content sample differs
    CHECK(std::string(failure_of([&] { ag4::verify_identity(*src, recorded); }).what()) ==
          "the file changed since it was analyzed: content");
}

#ifdef _WIN32
TEST_CASE("FileSource (Windows): a path longer than 260 characters opens without a prefix from the caller") {
    TempDir dir;
    fs::path deep = dir.path();
    for (int i = 0; i < 12; ++i) deep /= std::string(30, static_cast<char>('a' + i));
    const std::wstring prefixed = L"\\\\?\\" + deep.wstring();
    fs::create_directories(fs::path(prefixed));
    const fs::path file = deep / "long.bin";
    REQUIRE(file.native().size() > 260);
    write_file(fs::path(L"\\\\?\\" + file.wstring()), pattern(1000));

    const auto src = ag4::FileSource::open(utf8(file));
    CHECK(src->size() == 1000);
}

TEST_CASE("FileSource (Windows): a file another program holds without sharing gives SharingViolation") {
    TempDir dir;
    const fs::path file = dir.path() / "locked.bin";
    write_file(file, pattern(100));
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    const ag4::Failure f = failure_of([&] { (void)ag4::FileSource::open(utf8(file)); });
    CloseHandle(h);
    CHECK(f.status() == AG4_SHARING_VIOLATION);
}

TEST_CASE("FileSource (Windows): reading does not block other programs (all share modes are allowed)") {
    TempDir dir;
    const fs::path file = dir.path() / "shared.bin";
    write_file(file, pattern(100));
    const auto src = ag4::FileSource::open(utf8(file));
    // another program may still write, and rename or delete the file
    HANDLE w = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(w != INVALID_HANDLE_VALUE);
    if (w != INVALID_HANDLE_VALUE) CloseHandle(w);
    const fs::path renamed = dir.path() / "shared2.bin";
    std::error_code ec;
    fs::rename(file, renamed, ec);
    CHECK_FALSE(ec);
    std::vector<std::byte> buf(100);
    CHECK(src->read_at(0, buf) == 100);  // the open source still reads the same file
    CHECK(buf == pattern(100));
}

TEST_CASE("FileSource (Windows): device names are not opened") {
    CHECK(failure_of([] { (void)ag4::FileSource::open("con"); }).status() == AG4_NOT_REGULAR_FILE);
    CHECK(failure_of([] { (void)ag4::FileSource::open("\\\\.\\NUL"); }).status() == AG4_NOT_REGULAR_FILE);
}

TEST_CASE("FileSource (Windows): invalid UTF-8 in a path is refused") {
    CHECK(failure_of([] { (void)ag4::FileSource::open("C:\\x\xC3\x28.bin"); }).status() == AG4_INVALID_ARGUMENT);
}
#endif

#ifndef _WIN32
TEST_CASE("FileSource (POSIX): a FIFO and a device are not opened and do not block") {
    TempDir dir;
    const fs::path fifo = dir.path() / "pipe";
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    CHECK(failure_of([&] { (void)ag4::FileSource::open(utf8(fifo)); }).status() == AG4_NOT_REGULAR_FILE);
    CHECK(failure_of([] { (void)ag4::FileSource::open("/dev/null"); }).status() == AG4_NOT_REGULAR_FILE);
}

TEST_CASE("FileSource (POSIX): a symbolic link is followed, a name that is not valid UTF-8 works") {
    TempDir dir;
    const fs::path target = dir.path() / "target.bin";
    write_file(target, pattern(64));
    const fs::path link = dir.path() / "link.bin";
    fs::create_symlink(target, link);
    CHECK(ag4::FileSource::open(utf8(link))->size() == 64);

    std::string raw = utf8(dir.path()) + "/raw-\xE9\xFF.bin";  // Latin-1 and an invalid byte
    bool created = false;
    {
        std::ofstream out(raw, std::ios::binary);
        created = out.is_open();
        if (created) out << "hello";
    }
#ifdef __APPLE__
    if (!created) {  // APFS and HFS+ refuse a name that is not valid UTF-8 (EILSEQ): there is no such file to open
        WARN("this file system refuses names that are not valid UTF-8: that part of the test is skipped");
        return;
    }
#endif
    REQUIRE(created);
    CHECK(ag4::FileSource::open(raw)->size() == 5);
}

TEST_CASE("FileSource (POSIX): an unreadable file gives AccessDenied (not as root)") {
    if (::geteuid() == 0) {
        WARN("running as root: permissions are not enforced, the test is skipped");
        return;
    }
    TempDir dir;
    const fs::path file = dir.path() / "secret.bin";
    write_file(file, pattern(10));
    ::chmod(file.c_str(), 0);
    CHECK(failure_of([&] { (void)ag4::FileSource::open(utf8(file)); }).status() == AG4_ACCESS_DENIED);
    ::chmod(file.c_str(), 0600);
}
#endif
