// SPDX-License-Identifier: LGPL-2.1-or-later
// facts, resolve and copy_metadata of the native backends on every file system of the matrix (plan M1.7b, Task 3).  What a file system
// cannot keep is a diagnostic; the tests check that and never demand more than the file system gives (docs/filesystems.md, findings 5 and 12).
#include "catch2/catch_amalgamated.hpp"

#include "io/file_source.hpp"
#include "io/native_vfs.hpp"
#include "support/matrix.hpp"
#include "support/tempdir.hpp"
#include "vfs_conformance.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <aclapi.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace testsupport;
using conformance::status_of;

namespace {

int64_t mtime_of(const std::string& path) {
    return ag4::FileSource::open(path)->stat().modification_time;
}

bool any_contains(const std::vector<std::string>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

}  // namespace

TEST_CASE("native Vfs: passes the metadata conformance suite on every file system of the matrix", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            conformance::run_vfs_metadata_conformance(*vfs, utf8(dir.path()));
        }
    }
}

TEST_CASE("native Vfs: facts of files, directories and read-only files", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string a = utf8(dir.path()) + "/a.bin";
            write_file(a, pattern(100));
            CHECK(vfs->facts(a).size == 100);
            CHECK(vfs->facts(utf8(dir.path())).is_directory);
            CHECK_FALSE(vfs->facts(a).read_only);

            std::error_code ec;  // 9p refuses chmod: no effect, not an error of the test
            std::filesystem::permissions(a, std::filesystem::perms::owner_read, std::filesystem::perm_options::replace, ec);
            const auto after = std::filesystem::status(a).permissions();
            const bool changed = !ec && (after & std::filesystem::perms::owner_write) == std::filesystem::perms::none;
#ifndef _WIN32
            const bool is_root = ::geteuid() == 0;
#else
            const bool is_root = false;
#endif
            if (!changed || is_root) {
                note_finding(label_of(root) + ": read-only files: the permission change has no effect here (" + (is_root ? "root" : "file system") + ")");
            } else {
                CHECK(vfs->facts(a).read_only);
            }
            std::filesystem::permissions(a, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);  // for the cleanup
            CHECK_FALSE(vfs->facts(a).read_only);
        }
    }
}

TEST_CASE("native Vfs: hard links and symbolic links where the file system has them", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string base = utf8(dir.path());
            write_file(base + "/a.bin", pattern(16, 1));

            std::error_code ec;
            std::filesystem::create_hard_link(dir.path() / "a.bin", dir.path() / "h.bin", ec);
            if (ec) {
                note_finding(label_of(root) + ": hard links: not supported (" + ec.message() + ")");
            } else {
                note_finding(label_of(root) + ": hard links: supported");
                CHECK(vfs->facts(base + "/a.bin").link_count == 2);
                CHECK(vfs->facts(base + "/h.bin").link_count == 2);
                vfs->remove(base + "/h.bin");
                CHECK(vfs->facts(base + "/a.bin").link_count == 1);
            }

            std::filesystem::create_directory(dir.path() / "sub");
            std::filesystem::create_symlink(dir.path() / "a.bin", dir.path() / "sub" / "l.bin", ec);
            if (ec) {
                note_finding(label_of(root) + ": symbolic links: not available (" + ec.message() + ")");
            } else {
                note_finding(label_of(root) + ": symbolic links: available");
                const std::string link = base + "/sub/l.bin";
                CHECK(vfs->facts(link).is_symlink);
                CHECK_FALSE(vfs->facts(base + "/a.bin").is_symlink);
                CHECK(conformance::same_path(vfs->resolve(link), vfs->resolve(base + "/a.bin")));  // both canonical: the spelling of base is not the question
                CHECK(vfs->exists(link));
                // opening the link for writing reaches the target
                {
                    auto f = vfs->open_readwrite(link);
                    f->write_at(0, pattern(16, 2));
                }
                CHECK(read_file(dir.path() / "a.bin") == pattern(16, 2));
                // a dangling link: a name, but it leads nowhere
                std::filesystem::create_symlink(dir.path() / "nowhere.bin", dir.path() / "sub" / "dangling.bin", ec);
                if (!ec) {
                    CHECK(vfs->exists(base + "/sub/dangling.bin"));
                    CHECK(status_of([&] { (void)vfs->resolve(base + "/sub/dangling.bin"); }) == AG4_NOT_FOUND);
                }
                // removing the link leaves the target
                vfs->remove(link);
                CHECK_FALSE(vfs->exists(link));
                CHECK(vfs->exists(base + "/a.bin"));
            }
        }
    }
}

#ifndef _WIN32
TEST_CASE("native Vfs (POSIX): copy_metadata keeps what the file system keeps and says what it does not", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string base = utf8(dir.path());
            const std::string a = base + "/a.bin";
            const std::string b = base + "/b.bin";
            write_file(a, pattern(16, 1));
            { auto f = vfs->create_exclusive(b); }

            (void)::chmod(a.c_str(), 0640);
            struct stat st {};
            REQUIRE(::stat(a.c_str(), &st) == 0);
            const mode_t a_mode = st.st_mode & 07777;
            const bool has_xattr = set_xattr(a.c_str(), "user.ag4test", "x", 1) == 0;

            vfs->copy_metadata(a, b, {});
            REQUIRE(::stat(b.c_str(), &st) == 0);
            CHECK((st.st_mode & 07777) == a_mode);  // 0640 where chmod works; whatever the file system shows on 9p (0777 for both)
            if (has_xattr) {
                char value[8] = {};
                CHECK(get_xattr(b.c_str(), "user.ag4test", value, sizeof value) == 1);
                CHECK(value[0] == 'x');
            }
            const auto without_time = vfs->take_diagnostics();

            // the modification time, only on request
            struct timespec times[2] = {{0, UTIME_OMIT}, {1700000001, 123000000}};
            const bool time_settable = ::utimensat(AT_FDCWD, a.c_str(), times, 0) == 0;
            const int64_t a_time = mtime_of(a);
            vfs->copy_metadata(a, b, {});
            if (time_settable) CHECK(mtime_of(b) != a_time);  // not asked for: b keeps its own
            (void)vfs->take_diagnostics();
            vfs->copy_metadata(a, b, {.keep_modification_time = true});
            const auto with_time = vfs->take_diagnostics();
            if (time_settable) {
                CHECK(mtime_of(b) == a_time);
                CHECK_FALSE(any_contains(with_time, "modification time"));
            } else {
                CHECK(any_contains(with_time, "the modification time could not be kept"));
                note_finding(label_of(root) + ": copy_metadata: the modification time cannot be kept (diagnostic given)");
            }
            if (!without_time.empty()) {
                std::string all;
                for (const std::string& line : without_time) all += line + " | ";
                note_finding(label_of(root) + ": copy_metadata diagnostics: " + all);
            }
        }
    }
}
#else
namespace {

uint32_t ace_count(const std::wstring& path) {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &descriptor) != ERROR_SUCCESS)
        return 0;
    uint32_t count = 0;
    if (dacl) {
        ACL_SIZE_INFORMATION info{};
        if (GetAclInformation(dacl, &info, sizeof info, AclSizeInformation)) count = info.AceCount;
    }
    LocalFree(descriptor);
    return count;
}

FILETIME filetime_of(int year, int month, int day, int hour, int minute, int second) {
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(year);
    st.wMonth = static_cast<WORD>(month);
    st.wDay = static_cast<WORD>(day);
    st.wHour = static_cast<WORD>(hour);
    st.wMinute = static_cast<WORD>(minute);
    st.wSecond = static_cast<WORD>(second);
    FILETIME ft{};
    SystemTimeToFileTime(&st, &ft);
    return ft;
}

int64_t ticks(const FILETIME& ft) {
    return static_cast<int64_t>((static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime);
}

bool read_times(const std::wstring& path, FILETIME* creation, FILETIME* write) {
    HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = GetFileTime(h, creation, nullptr, write) != FALSE;
    CloseHandle(h);
    return ok;
}

// An ACL that is not the inherited one: protected, one entry that lets the Users group read.  Win32 calls and no external program: the
// tests must not depend on the PATH of whatever starts them.  false on a file system without ACLs.
bool protect_with_users_read(const std::wstring& path) {
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID users = nullptr;
    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &users)) return false;
    EXPLICIT_ACCESSW entry{};
    entry.grfAccessPermissions = GENERIC_READ;
    entry.grfAccessMode = SET_ACCESS;
    entry.grfInheritance = NO_INHERITANCE;
    entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    entry.Trustee.TrusteeType = TRUSTEE_IS_ALIAS;
    entry.Trustee.ptstrName = reinterpret_cast<LPWSTR>(users);
    PACL acl = nullptr;
    bool ok = SetEntriesInAclW(1, &entry, nullptr, &acl) == ERROR_SUCCESS;
    if (ok)
        ok = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                   nullptr, nullptr, acl, nullptr) == ERROR_SUCCESS;
    if (acl) LocalFree(acl);
    FreeSid(users);
    return ok;
}

// Back to the inheritance of the directory: an empty explicit ACL that is not protected leaves only the inherited entries.
void reset_acl(const std::wstring& path) {
    alignas(8) char buffer[64];
    PACL empty = reinterpret_cast<PACL>(buffer);
    if (!InitializeAcl(empty, sizeof buffer, ACL_REVISION)) return;
    (void)SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                                nullptr, nullptr, empty, nullptr);
}

// The test makes a.bin readable by "Users" only; on a volume where the owner has no delete right on the directory (Modify without
// delete-child) such a file could not be deleted any more.  Runs also when a check fails.
struct AclReset {
    std::vector<std::filesystem::path> files;
    ~AclReset() {
        for (const auto& file : files) reset_acl(file.wstring());
    }
};

bool set_times(const std::wstring& path, const FILETIME* creation, const FILETIME* write) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = SetFileTime(h, creation, nullptr, write) != FALSE;
    CloseHandle(h);
    return ok;
}

}  // namespace

TEST_CASE("native Vfs (Windows): copy_metadata keeps ACL, attributes, streams and times where the file system has them", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            auto vfs = ag4::make_native_vfs();
            const std::string base = utf8(dir.path());
            const std::string a = base + "/a.bin";
            const std::string b = base + "/b.bin";
            const std::wstring wa = (dir.path() / "a.bin").wstring();
            const std::wstring wb = (dir.path() / "b.bin").wstring();
            AclReset acl_reset{{dir.path() / "a.bin", dir.path() / "b.bin", dir.path() / "c.bin"}};
            write_file(a, pattern(16, 1));
            { auto f = vfs->create_exclusive(b); }

            // an alternate data stream (NTFS only); first, because writing a stream sets the write time of the file, and before the ACL below,
            // which takes the write right away
            bool stream_set = false;
            {
                std::ofstream stream(std::filesystem::path(wa + L":tag"), std::ios::binary);
                if (stream) {
                    stream << "hello";
                    stream_set = true;
                }
            }

            // creation time and modification time
            const FILETIME created = filetime_of(2020, 1, 1, 0, 0, 0);
            const FILETIME written = filetime_of(2021, 6, 7, 8, 9, 11);  // an odd second: FAT rounds it
            REQUIRE(set_times(wa, &created, &written));

            // hidden attribute
            SetFileAttributesW(wa.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE);

            // an ACL that is not the inherited one: protected, one entry for the Users group (NTFS only)
            const bool protect_ok = protect_with_users_read(wa);
            const uint32_t a_aces = ace_count(wa);
            const bool acl_set = protect_ok && a_aces > 0;  // FAT accepts the call and keeps nothing

            // what a reads back now is what the copy is compared with, never what was set
            FILETIME a_creation{}, a_write{}, b_creation{}, b_write{};
            REQUIRE(read_times(wa, &a_creation, &a_write));

            vfs->copy_metadata(a, b, {});
            const auto diagnostics = vfs->take_diagnostics();
            REQUIRE(read_times(wb, &b_creation, &b_write));
            CHECK(std::abs(ticks(b_creation) - ticks(a_creation)) <= 200000);  // 20 ms: FAT keeps the creation time to 10 ms
            CHECK(ticks(b_write) != ticks(a_write));                            // not asked for: b keeps its own
            CHECK((GetFileAttributesW(wb.c_str()) & FILE_ATTRIBUTE_HIDDEN) != 0);
            if (acl_set) {
                CHECK(a_aces == 1);
                CHECK(ace_count(wb) == a_aces);
            } else {
                note_finding(label_of(root) + ": copy_metadata: no ACL to copy (this file system has no ACLs)");
            }
            if (stream_set) {
                std::ifstream in(std::filesystem::path(wb + L":tag"), std::ios::binary);
                std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                CHECK(content == "hello");
            } else {
                note_finding(label_of(root) + ": copy_metadata: no data streams on this file system");
            }
            if (!diagnostics.empty()) {
                std::string all;
                for (const std::string& line : diagnostics) all += line + " | ";
                note_finding(label_of(root) + ": copy_metadata diagnostics: " + all);
            }

            // the modification time on request (a new target: b has the restrictive ACL of a now)
            const std::string c = base + "/c.bin";
            const std::wstring wc = (dir.path() / "c.bin").wstring();
            { auto f = vfs->create_exclusive(c); }
            vfs->copy_metadata(a, c, {.keep_modification_time = true});
            const auto keep_diagnostics = vfs->take_diagnostics();
            for (const std::string& line : keep_diagnostics) UNSCOPED_INFO("diagnostic: " << line);
            REQUIRE(read_times(wc, &b_creation, &b_write));
            CHECK(ticks(b_write) == ticks(a_write));  // compared with what a reads back, never with what was set
        }
    }
}
#endif
