// SPDX-License-Identifier: LGPL-2.1-or-later
// Facts, not assertions on the facts: what the systems do when a file is replaced while another program has it open, what a new file can
// keep of the original, how long a name may be.  The results are printed as [finding] lines and go into docs/filesystems.md (plan M1.7b,
// Task 1).  The only checks are sanity checks of the tests themselves.
#include "catch2/catch_amalgamated.hpp"

#include "io/native_vfs.hpp"
#include "support/matrix.hpp"
#include "support/tempdir.hpp"

#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace testsupport;

#ifdef _WIN32
namespace {

struct Holder {
    const char* name;
    DWORD access;
    DWORD share;
    bool map;
};

const Holder kHolders[] = {
    {"read, share read", GENERIC_READ, FILE_SHARE_READ, false},
    {"read, share read+write", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, false},
    {"read, share read+write+delete", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, false},
    {"read+write, share read+write+delete", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, false},
    {"read, share all, memory mapped", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, true},
    {"read, share read+write, memory mapped", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, true},
};

bool replace_file(const std::wstring& original, const std::wstring& replacement, DWORD& error) {
    const BOOL ok = ReplaceFileW(original.c_str(), replacement.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr);
    error = ok ? 0 : GetLastError();
    return ok != FALSE;
}

bool posix_rename(const std::wstring& from, const std::wstring& to, DWORD& error) {
    HANDLE h = CreateFileW(from.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        return false;
    }
    std::vector<char> buffer(sizeof(FILE_RENAME_INFO) + to.size() * sizeof(wchar_t));
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
    info->RootDirectory = nullptr;
    info->FileNameLength = static_cast<DWORD>(to.size() * sizeof(wchar_t));
    std::memcpy(info->FileName, to.data(), to.size() * sizeof(wchar_t));
    const BOOL ok = SetFileInformationByHandle(h, FileRenameInfoEx, info, static_cast<DWORD>(buffer.size()));
    error = ok ? 0 : GetLastError();
    CloseHandle(h);
    return ok != FALSE;
}

bool move_replace(const std::wstring& from, const std::wstring& to, DWORD& error) {
    const BOOL ok = MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING);
    error = ok ? 0 : GetLastError();
    return ok != FALSE;
}

}  // namespace

TEST_CASE("facts: what replaces a file that another program has open (Windows)", "[fs][facts]") {
    const auto old_bytes = pattern(64, 1);
    const auto new_bytes = pattern(64, 2);
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            const std::wstring wbase = dir.path().wstring();
            int index = 0;
            for (const Holder& holder : kHolders) {
                std::string line = label_of(root) + ": original open as '" + holder.name + "': ";
                for (int operation = 0; operation < 3; ++operation) {
                    const std::wstring original = wbase + L"\\o" + std::to_wstring(index) + L".bin";
                    const std::wstring replacement = wbase + L"\\r" + std::to_wstring(index) + L".bin";
                    ++index;
                    write_file(original, old_bytes);
                    write_file(replacement, new_bytes);
                    HANDLE h = CreateFileW(original.c_str(), holder.access, holder.share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    REQUIRE(h != INVALID_HANDLE_VALUE);
                    HANDLE mapping = nullptr;
                    void* view = nullptr;
                    if (holder.map) {
                        mapping = CreateFileMappingW(h, nullptr, PAGE_READONLY, 0, 0, nullptr);
                        REQUIRE(mapping != nullptr);
                        view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
                        REQUIRE(view != nullptr);
                    }
                    DWORD error = 0;
                    bool ok = false;
                    const char* label = "";
                    if (operation == 0) {
                        ok = replace_file(original, replacement, error);
                        label = "ReplaceFileW";
                    } else if (operation == 1) {
                        ok = posix_rename(replacement, original, error);
                        label = "POSIX rename";
                    } else {
                        ok = move_replace(replacement, original, error);
                        label = "MoveFileEx";
                    }
                    if (view) UnmapViewOfFile(view);
                    if (mapping) CloseHandle(mapping);
                    CloseHandle(h);
                    const auto after = read_file(original);
                    std::string what = ok ? "ok" : "error " + std::to_string(error);
                    what += after == new_bytes ? " (new content)" : after == old_bytes ? " (unchanged)" : " (OTHER CONTENT)";
                    line += std::string(label) + ": " + what + "; ";
                    CHECK(after.size() == 64);  // the file is whole in every case
                }
                note_finding(line);
            }
        }
    }
}
#else
TEST_CASE("facts: what can be copied to a new file (POSIX)", "[fs][facts]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            const std::string a = utf8(dir.path()) + "/a.bin";
            const std::string b = utf8(dir.path()) + "/b.bin";
            write_file(a, pattern(16, 1));
            write_file(b, pattern(16, 2));
            std::string line = label_of(root) + ": ";
            line += ::chmod(a.c_str(), 0640) == 0 ? "chmod ok; " : "chmod refused; ";
            struct stat st {};
            REQUIRE(::stat(a.c_str(), &st) == 0);
            line += "mode reads back " + std::to_string(st.st_mode & 07777) + " (0640 = 416); ";
            const char value[] = "x";
            const int set = set_xattr(a.c_str(), "user.ag4test", value, 1);
            line += set == 0 ? "user xattr ok; " : std::string("user xattr refused (") + std::strerror(errno) + "); ";
            line += ::chown(b.c_str(), st.st_uid, st.st_gid) == 0 ? "chown to the same owner ok; " : "chown to the same owner refused; ";
            line += ::chown(b.c_str(), st.st_uid, static_cast<gid_t>(-1)) == 0 ? "chown(-1 group) ok; " : "chown(-1 group) refused; ";
            struct timespec times[2] = {{0, UTIME_OMIT}, {1700000001, 123000000}};
            const int timed = ::utimensat(AT_FDCWD, b.c_str(), times, 0);
            line += timed == 0 ? "mtime set; " : std::string("mtime refused (") + std::strerror(errno) + "); ";
            REQUIRE(::stat(b.c_str(), &st) == 0);
            const timespec read_back = mtime_spec(st);
            line += "mtime reads back sec=" + std::to_string(read_back.tv_sec) + " ns=" + std::to_string(read_back.tv_nsec) + "; ";
            note_finding(line);
        }
    }
}
#endif

TEST_CASE("facts: the longest file name that still has a temporary name", "[fs][facts]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string base = utf8(dir.path());
            size_t longest_original = 0;
            size_t longest_with_temp = 0;
            for (const size_t length : {200u, 230u, 240u, 249u, 250u, 255u}) {
                const std::string name(length, 'n');
                const std::string temp = "." + name + ".ag4-0123456789abcdef.tmp";
                try {
                    vfs->create_exclusive(base + "/" + name);
                    vfs->remove(base + "/" + name);
                    longest_original = length;
                } catch (const ag4::Failure&) {
                    continue;
                }
                try {
                    vfs->create_exclusive(base + "/" + temp);
                    vfs->remove(base + "/" + temp);
                    longest_with_temp = length;
                } catch (const ag4::Failure&) {
                }
            }
            note_finding(label_of(root) + ": longest tested file name that can be created: " + std::to_string(longest_original) +
                         ", that also has a temporary name (+26 characters): " + std::to_string(longest_with_temp));
            CHECK(longest_original >= 200);
            CHECK(vfs->list(base).empty());
        }
    }
}
