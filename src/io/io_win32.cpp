// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/file_source.hpp"

#include "io/errors.hpp"
#include "io/path_win32.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstring>

namespace ag4 {

struct FileSource::Impl {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~Impl() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
};

namespace {

FileStat stat_of(HANDLE h) {
    FileStat s;
    FILE_ID_INFO id{};
    if (GetFileInformationByHandleEx(h, FileIdInfo, &id, sizeof id)) {
        s.volume = id.VolumeSerialNumber;
        std::memcpy(&s.id_low, id.FileId.Identifier, 8);
        std::memcpy(&s.id_high, id.FileId.Identifier + 8, 8);
    } else {
        // Some file systems (SMB shares, FAT) do not support the 128-bit id: use the 64-bit index.
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(h, &info)) throw_win32("cannot read the file identity", GetLastError());
        s.volume = info.dwVolumeSerialNumber;
        s.id_low = (static_cast<uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
    }
    FILE_BASIC_INFO basic{};
    if (!GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof basic)) throw_win32("cannot read the file times", GetLastError());
    FILE_STANDARD_INFO standard{};
    if (!GetFileInformationByHandleEx(h, FileStandardInfo, &standard, sizeof standard)) throw_win32("cannot read the file size", GetLastError());
    if (basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) throw Failure(AG4_NOT_REGULAR_FILE, "the path names a directory");
    s.size = static_cast<uint64_t>(standard.EndOfFile.QuadPart);
    s.change_time = basic.ChangeTime.QuadPart;
    s.modification_time = basic.LastWriteTime.QuadPart;
    s.link_count = standard.NumberOfLinks;
    return s;
}

}  // namespace

FileStat native_file_stat(void* handle) {
    return stat_of(static_cast<HANDLE>(handle));
}

FileSource::FileSource(std::unique_ptr<Impl> impl, const FileStat& stat) : impl_(std::move(impl)), stat_(stat) {}
FileSource::~FileSource() = default;

std::unique_ptr<FileSource> FileSource::open(std::string_view path_utf8) {
    const std::wstring path = extended_path(path_utf8);
    auto impl = std::make_unique<Impl>();
    // Reading blocks nobody: every share mode is allowed (concept 4.3).
    impl->handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (impl->handle == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_ACCESS_DENIED) {
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            // Windows reports a directory opened as a file as "access denied"; tell the caller what it really is.
            if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes) && (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                throw Failure(AG4_NOT_REGULAR_FILE, "the path names a directory");
        }
        throw_win32("cannot open the file", error);
    }
    if (GetFileType(impl->handle) != FILE_TYPE_DISK) throw Failure(AG4_NOT_REGULAR_FILE, "the path does not name a disk file");
    const FileStat stat = stat_of(impl->handle);
    return std::unique_ptr<FileSource>(new FileSource(std::move(impl), stat));
}

FileStat FileSource::current_stat() const {
    return stat_of(impl_->handle);
}

size_t FileSource::read_at(uint64_t offset, std::span<std::byte> dst) const {
    if (offset >= stat_.size || dst.empty()) return 0;
    const size_t want = static_cast<size_t>(std::min<uint64_t>(dst.size(), stat_.size - offset));
    size_t done = 0;
    while (done < want) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(want - done, 1u << 30));
        const uint64_t position = offset + done;
        OVERLAPPED where{};  // the offset of a synchronous read; no shared file position is used
        where.Offset = static_cast<DWORD>(position & 0xFFFFFFFFu);
        where.OffsetHigh = static_cast<DWORD>(position >> 32);
        DWORD got = 0;
        if (!ReadFile(impl_->handle, reinterpret_cast<char*>(dst.data()) + done, chunk, &got, &where)) {
            const DWORD error = GetLastError();
            if (error == ERROR_HANDLE_EOF) break;
            throw_win32("cannot read the file", error, static_cast<int64_t>(position));
        }
        if (got == 0) break;
        done += got;
    }
    return done;
}

}  // namespace ag4
