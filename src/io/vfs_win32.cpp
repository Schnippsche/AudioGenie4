// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/native_vfs.hpp"

#include "abi/guard.hpp"
#include "core/utf8.hpp"
#include "io/errors.hpp"
#include "io/file_source.hpp"
#include "io/path_win32.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <aclapi.h>

#include <algorithm>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr DWORD kMaxIo = 1u << 30;
constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr uint64_t kMaxStreamBytes = 64ull << 20;  // a stream above this is reported, not copied

std::string wide_to_utf8(const std::wstring& wide) {
    return utf16_to_utf8_lossy(std::u16string_view(reinterpret_cast<const char16_t*>(wide.data()), wide.size()));
}

std::string windows_error(DWORD error) {
    return "Windows error " + std::to_string(error);
}

[[noreturn]] void file_exists(const Path& p) {
    throw Failure(AG4_IO_ERROR, "file exists: '" + p + "'");
}

bool is_exists_error(DWORD e) {
    return e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS;
}

bool is_not_found_error(DWORD e) {
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND || e == ERROR_INVALID_DRIVE || e == ERROR_BAD_NETPATH;
}

// For the classification after a failed replace: any doubt counts as "exists".
bool exists_or_unknown(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return true;
    return !is_not_found_error(GetLastError());
}

class HandleGuard {
public:
    explicit HandleGuard(HANDLE h) noexcept : h_(h) {}
    ~HandleGuard() {
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    }
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;
    HANDLE release() noexcept { return std::exchange(h_, INVALID_HANDLE_VALUE); }
    HANDLE get() const noexcept { return h_; }

private:
    HANDLE h_;
};

class Win32File final : public WritableFile {
public:
    Win32File(HANDLE h, Path path, bool locked, std::optional<FileStat> stat = std::nullopt) noexcept
        : h_(h), path_(std::move(path)), locked_(locked), stat_(stat) {}
    ~Win32File() override { CloseHandle(h_); }  // also releases the share mode, i.e. the lock
    Win32File(const Win32File&) = delete;
    Win32File& operator=(const Win32File&) = delete;

    uint64_t size() const override {
        LARGE_INTEGER s{};
        if (!GetFileSizeEx(h_, &s)) throw_win32("cannot read the size of '" + path_ + "'", GetLastError());
        return static_cast<uint64_t>(s.QuadPart);
    }

    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        size_t done = 0;
        while (done < dst.size()) {
            const uint64_t position = offset + done;
            OVERLAPPED where{};
            where.Offset = static_cast<DWORD>(position & 0xFFFFFFFFu);
            where.OffsetHigh = static_cast<DWORD>(position >> 32);
            DWORD got = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(dst.size() - done, kMaxIo));
            if (!ReadFile(h_, reinterpret_cast<char*>(dst.data()) + done, chunk, &got, &where)) {
                const DWORD error = GetLastError();
                if (error == ERROR_HANDLE_EOF) break;
                throw_win32("cannot read '" + path_ + "'", error, static_cast<int64_t>(position));
            }
            if (got == 0) break;
            done += got;
        }
        return done;
    }

    void write_at(uint64_t offset, std::span<const std::byte> data) override {
        size_t done = 0;
        while (done < data.size()) {
            const uint64_t position = offset + done;
            OVERLAPPED where{};
            where.Offset = static_cast<DWORD>(position & 0xFFFFFFFFu);
            where.OffsetHigh = static_cast<DWORD>(position >> 32);
            DWORD written = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(data.size() - done, kMaxIo));
            if (!WriteFile(h_, reinterpret_cast<const char*>(data.data()) + done, chunk, &written, &where))
                throw_win32("cannot write '" + path_ + "'", GetLastError(), static_cast<int64_t>(position));
            if (written == 0) throw Failure(AG4_WRITE_FAILED, "a write to '" + path_ + "' made no progress", static_cast<int64_t>(position));
            done += written;
        }
    }

    void truncate(uint64_t new_size) override {
        FILE_END_OF_FILE_INFO info{};
        info.EndOfFile.QuadPart = static_cast<LONGLONG>(new_size);
        if (!SetFileInformationByHandle(h_, FileEndOfFileInfo, &info, sizeof info)) throw_win32("cannot resize '" + path_ + "'", GetLastError());
    }

    void sync() override {
        if (!FlushFileBuffers(h_)) throw_win32("cannot sync '" + path_ + "'", GetLastError());
    }

    bool holds_lock() const noexcept override { return locked_; }
    const FileStat* opened_stat() const noexcept override { return stat_ ? &*stat_ : nullptr; }

private:
    HANDLE h_;
    Path path_;
    bool locked_;
    std::optional<FileStat> stat_;  // open_readwrite: the identity values at the open
};

// Windows reports a directory that is opened as a file as "access denied": say what it is.
[[noreturn]] void throw_open_error(const std::wstring& wide, const Path& path, DWORD error) {
    if (error == ERROR_ACCESS_DENIED) {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data) && (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            throw Failure(AG4_NOT_REGULAR_FILE, "'" + path + "' is a directory");
    }
    throw_win32("cannot open '" + path + "'", error);
}

class Win32Vfs final : public Vfs {
public:
    std::unique_ptr<WritableFile> create_exclusive(const Path& path) override {
        const std::wstring wide = extended_path(path);
        HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (is_exists_error(error)) file_exists(path);
            throw_win32("cannot create '" + path + "'", error);
        }
        return std::make_unique<Win32File>(h, path, false);
    }

    std::unique_ptr<WritableFile> open_readwrite(const Path& path) override {
        const std::wstring wide = extended_path(path);
        // No FILE_SHARE_WRITE: this is the write lock (concept 4.3).  FILE_SHARE_DELETE is needed for our own replacement.
        HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw_open_error(wide, path, GetLastError());
        HandleGuard guard(h);
        if (GetFileType(h) != FILE_TYPE_DISK) throw Failure(AG4_NOT_REGULAR_FILE, "'" + path + "' is not a disk file");
        const FileStat stat = native_file_stat(h);  // the identity of the file this lock holds (concept 4.3: checked after taking the lock)
        return std::make_unique<Win32File>(guard.release(), path, true, stat);
    }

    std::unique_ptr<ByteSource> open_read(const Path& path) override { return FileSource::open(path); }

    void replace(const Path& original, const Path& replacement, const Path& backup) override {
        const std::wstring o = extended_path(original);
        const std::wstring r = extended_path(replacement);
        const std::wstring b = backup.empty() ? std::wstring() : extended_path(backup);
        if (!backup.empty() && exists_or_unknown(b)) file_exists(backup);
        if (ReplaceFileW(o.c_str(), r.c_str(), backup.empty() ? nullptr : b.c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS,
                         nullptr, nullptr)) {
            if (!backup.empty()) DeleteFileW(b.c_str());  // a backup that cannot be removed is left for the recovery
            return;
        }
        const DWORD error = GetLastError();
        // Classify by the state that is left, not by the error code (plan M1.7a, decision 5).
        const bool original_there = exists_or_unknown(o);
        const bool replacement_there = exists_or_unknown(r);
        const bool backup_there = !backup.empty() && exists_or_unknown(b);
        const std::string code = " (Windows error " + std::to_string(error) + ")";
        if (!original_there && backup_there)
            throw Failure(AG4_REPLACE_INCOMPLETE, "the original is under the backup name '" + backup + "'" + code);
        // Nothing changed: both names are still there, or the original did not exist and the replacement was not touched.
        if (replacement_there && (original_there || !backup_there)) {
            ag4_status status = status_from_win32(error);
            if (status == AG4_IO_ERROR) status = AG4_REPLACE_FAILED;
            throw Failure(status, "ReplaceFileW failed, nothing was changed" + code);
        }
        // The replacement name is gone although the call failed: the data is under a name we do not know.
        throw Failure(AG4_REPLACE_INCOMPLETE, "the replacement name '" + replacement + "' is gone" + code);
    }

    void rename_new(const Path& from, const Path& to) override {
        const std::wstring f = extended_path(from);
        const std::wstring t = extended_path(to);
        if (!MoveFileExW(f.c_str(), t.c_str(), 0)) {
            const DWORD error = GetLastError();
            if (is_exists_error(error)) file_exists(to);
            throw_win32("cannot rename '" + from + "'", error);
        }
    }

    void remove(const Path& path) override {
        const std::wstring wide = extended_path(path);
        HANDLE h = CreateFileW(wide.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw_open_error(wide, path, GetLastError());
        HandleGuard guard(h);
        FILE_DISPOSITION_INFO_EX posix{};
        posix.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS;
        if (SetFileInformationByHandle(h, FileDispositionInfoEx, &posix, sizeof posix)) return;
        FILE_DISPOSITION_INFO legacy{};
        legacy.DeleteFile = TRUE;  // file systems that do not know the POSIX flag
        if (!SetFileInformationByHandle(h, FileDispositionInfo, &legacy, sizeof legacy)) throw_win32("cannot remove '" + path + "'", GetLastError());
    }

    void sync_directory(const Path& dir) override {
        const std::wstring wide = extended_path(dir);
        HANDLE h = CreateFileW(wide.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (is_not_found_error(error)) throw_win32("cannot open the directory '" + dir + "'", error);
            return;  // no right to flush a directory: nothing to do (decision 4)
        }
        HandleGuard guard(h);
        FlushFileBuffers(h);  // best effort: NTFS journals directory changes, other file systems may refuse
    }

    std::vector<std::string> list(const Path& dir) override {
        const std::wstring pattern = extended_path(dir + "/*");
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (find == INVALID_HANDLE_VALUE) throw_win32("cannot list '" + dir + "'", GetLastError());
        std::vector<std::string> names;
        do {
            const std::wstring name = data.cFileName;
            if (name == L"." || name == L"..") continue;
            names.push_back(utf16_to_utf8_lossy(std::u16string_view(reinterpret_cast<const char16_t*>(name.data()), name.size())));
        } while (FindNextFileW(find, &data));
        const DWORD error = GetLastError();
        FindClose(find);
        if (error != ERROR_NO_MORE_FILES) throw_win32("cannot list '" + dir + "'", error);
        std::sort(names.begin(), names.end());
        return names;
    }

    bool exists(const Path& path) override {
        const std::wstring wide = extended_path(path);
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data)) return true;
        const DWORD error = GetLastError();
        if (is_not_found_error(error)) return false;
        throw_win32("cannot look at '" + path + "'", error);
    }

    FileFacts facts(const Path& path) override {
        const std::wstring wide = extended_path(path);
        HANDLE h = CreateFileW(wide.c_str(), FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw_win32("cannot look at '" + path + "'", GetLastError());
        HandleGuard guard(h);
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(h, &info)) throw_win32("cannot look at '" + path + "'", GetLastError());
        FileFacts facts;
        facts.size = (static_cast<uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        facts.link_count = info.nNumberOfLinks;
        facts.is_directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        facts.read_only = !facts.is_directory && (info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
        if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            FILE_ATTRIBUTE_TAG_INFO tag{};
            if (GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof tag) && tag.ReparseTag == IO_REPARSE_TAG_SYMLINK)
                facts.is_symlink = true;
        }
        return facts;
    }

    Path resolve(const Path& path) override {
        const std::wstring wide = extended_path(path);
        HANDLE h = CreateFileW(wide.c_str(), FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw_win32("cannot resolve '" + path + "'", GetLastError());
        HandleGuard guard(h);
        std::wstring out(512, L'\0');
        DWORD n = GetFinalPathNameByHandleW(h, out.data(), static_cast<DWORD>(out.size()), VOLUME_NAME_DOS);
        if (n >= out.size()) {
            out.assign(static_cast<size_t>(n) + 1, L'\0');
            n = GetFinalPathNameByHandleW(h, out.data(), static_cast<DWORD>(out.size()), VOLUME_NAME_DOS);
        }
        if (n == 0 || n >= out.size()) throw_win32("cannot resolve '" + path + "'", GetLastError());
        out.resize(n);
        if (out.compare(0, 8, L"\\\\?\\UNC\\") == 0)
            out = L"\\\\" + out.substr(8);
        else if (out.compare(0, 4, L"\\\\?\\") == 0)
            out = out.substr(4);
        std::string result = wide_to_utf8(out);
        std::replace(result.begin(), result.end(), '\\', '/');
        return result;
    }

    // Call it when `to` is complete and closed: a handle that wrote to the file would set the modification time again when it is closed.
    void copy_metadata(const Path& from, const Path& to, const MetadataOptions& options) override {
        const std::wstring src_path = extended_path(from);
        const std::wstring dst_path = extended_path(to);
        HANDLE hs = CreateFileW(src_path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (hs == INVALID_HANDLE_VALUE) throw_win32("cannot open '" + from + "'", GetLastError());
        HandleGuard src(hs);
        bool can_set_dacl = true;
        HANDLE hd = CreateFileW(dst_path.c_str(), READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, kShareAll, nullptr,
                                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (hd == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED) {
            can_set_dacl = false;
            hd = CreateFileW(dst_path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        }
        if (hd == INVALID_HANDLE_VALUE) throw_win32("cannot open '" + to + "'", GetLastError());
        HandleGuard dst(hd);

        // Order: attributes, streams, times, and the security descriptor LAST: an ACL that gives this user no write access would stop everything
        // that follows.
        BY_HANDLE_FILE_INFORMATION si{};
        BY_HANDLE_FILE_INFORMATION di{};
        if (GetFileInformationByHandle(src.get(), &si) && GetFileInformationByHandle(dst.get(), &di)) {
            constexpr DWORD mask = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;
            const DWORD wanted = (di.dwFileAttributes & ~mask) | (si.dwFileAttributes & mask);
            if (wanted != di.dwFileAttributes) {
                FILE_BASIC_INFO basic{};  // times of 0 stay as they are
                basic.FileAttributes = wanted;
                if (!SetFileInformationByHandle(dst.get(), FileBasicInfo, &basic, sizeof basic))
                    note("the file attributes could not be kept (" + windows_error(GetLastError()) + ")");
            }
        }

        copy_streams(src_path, dst_path);  // writing a stream sets the write time of the file: the times come after it

        FILE_BASIC_INFO source_times{};
        if (GetFileInformationByHandleEx(src.get(), FileBasicInfo, &source_times, sizeof source_times)) {
            FILE_BASIC_INFO times{};  // FileAttributes 0: unchanged
            times.CreationTime = source_times.CreationTime;
            if (options.keep_modification_time) times.LastWriteTime = source_times.LastWriteTime;
            if (!SetFileInformationByHandle(dst.get(), FileBasicInfo, &times, sizeof times))
                note(std::string(options.keep_modification_time ? "the creation and modification time" : "the creation time") +
                     " could not be kept (" + windows_error(GetLastError()) + ")");
        }

        copy_security(src.get(), dst.get(), dst_path, can_set_dacl);
    }

    std::vector<std::string> take_diagnostics() override {
        std::lock_guard<std::mutex> lock(diagnostics_mutex_);
        return std::exchange(diagnostics_, {});
    }

private:
    void note(std::string text) {
        std::lock_guard<std::mutex> lock(diagnostics_mutex_);
        diagnostics_.push_back(std::move(text));
    }

    // The DACL with its protected flag (so that the inheritance stays as it was) and, where the process may, the owner.
    void copy_security(HANDLE src, HANDLE dst, const std::wstring& dst_path, bool can_set_dacl) {
        PSID owner = nullptr;
        PACL dacl = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        const DWORD rc = GetSecurityInfo(src, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION, &owner, nullptr, &dacl,
                                         nullptr, &descriptor);
        if (rc != ERROR_SUCCESS) {
            // file systems without security (FAT32, exFAT) have nothing to lose
            if (rc != ERROR_NOT_SUPPORTED && rc != ERROR_INVALID_FUNCTION) note("the access control list could not be read (" + windows_error(rc) + ")");
            return;
        }
        if (dacl && can_set_dacl) {
            SECURITY_DESCRIPTOR_CONTROL control = 0;
            DWORD revision = 0;
            GetSecurityDescriptorControl(descriptor, &control, &revision);
            const SECURITY_INFORMATION flags =
                DACL_SECURITY_INFORMATION | ((control & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
            const DWORD set = SetSecurityInfo(dst, SE_FILE_OBJECT, flags, nullptr, nullptr, dacl, nullptr);
            if (set != ERROR_SUCCESS && set != ERROR_NOT_SUPPORTED && set != ERROR_INVALID_FUNCTION)
                note("the access control list could not be kept (" + windows_error(set) + ")");
        } else if (dacl) {
            note("the access control list could not be kept (no right to change it)");
        }
        if (owner) {
            PSID current = nullptr;
            PSECURITY_DESCRIPTOR current_descriptor = nullptr;
            if (GetSecurityInfo(dst, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &current, nullptr, nullptr, nullptr, &current_descriptor) ==
                ERROR_SUCCESS) {
                if (current && !EqualSid(owner, current)) {
                    HANDLE ho = CreateFileW(dst_path.c_str(), WRITE_OWNER, kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                    bool kept = false;
                    if (ho != INVALID_HANDLE_VALUE) {
                        kept = SetSecurityInfo(ho, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, owner, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
                        CloseHandle(ho);
                    }
                    if (!kept) note("the owner could not be kept");
                }
                LocalFree(current_descriptor);
            }
        }
        LocalFree(descriptor);
    }

    // Every alternate data stream except the main one.  A file system without streams has nothing to lose.
    void copy_streams(const std::wstring& src_path, const std::wstring& dst_path) {
        WIN32_FIND_STREAM_DATA data{};
        HANDLE find = FindFirstStreamW(src_path.c_str(), FindStreamInfoStandard, &data, 0);
        if (find == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (error != ERROR_HANDLE_EOF && error != ERROR_INVALID_PARAMETER && error != ERROR_NOT_SUPPORTED && error != ERROR_INVALID_FUNCTION)
                note("the data streams could not be listed (" + windows_error(error) + ")");
            return;
        }
        do {
            std::wstring name = data.cStreamName;  // ":tag:$DATA"
            if (name == L"::$DATA") continue;
            const std::wstring suffix = L":$DATA";
            if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
                name.resize(name.size() - suffix.size());
            copy_stream(src_path + name, dst_path + name, name, static_cast<uint64_t>(data.StreamSize.QuadPart));
        } while (FindNextStreamW(find, &data));
        FindClose(find);
    }

    void copy_stream(const std::wstring& from, const std::wstring& to, const std::wstring& name, uint64_t size) {
        const std::string label = "the data stream '" + wide_to_utf8(name) + "'";
        if (size > kMaxStreamBytes) {
            note(label + " is larger than " + std::to_string(kMaxStreamBytes >> 20) + " MiB and was not copied");
            return;
        }
        HANDLE in = CreateFileW(from.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (in == INVALID_HANDLE_VALUE) {
            note(label + " could not be read (" + windows_error(GetLastError()) + ")");
            return;
        }
        HandleGuard in_guard(in);
        HANDLE out = CreateFileW(to.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) {
            note(label + " could not be created (" + windows_error(GetLastError()) + ")");
            return;
        }
        HandleGuard out_guard(out);
        std::vector<char> buffer(64 * 1024);
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(in, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
                note(label + " could not be read (" + windows_error(GetLastError()) + ")");
                return;
            }
            if (got == 0) return;
            DWORD written = 0;
            if (!WriteFile(out, buffer.data(), got, &written, nullptr) || written != got) {
                note(label + " could not be written (" + windows_error(GetLastError()) + ")");
                return;
            }
        }
    }

    std::mutex diagnostics_mutex_;
    std::vector<std::string> diagnostics_;
};

}  // namespace

std::unique_ptr<Vfs> make_native_vfs() {
    return std::make_unique<Win32Vfs>();
}

}  // namespace ag4
