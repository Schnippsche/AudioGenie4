// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// A ByteSource over a regular file, with positional reads (no shared file position) and the identity values of the open file.

#include "io/identity.hpp"
#include "io/source.hpp"

#include <memory>
#include <string_view>

namespace ag4 {

class FileSource final : public ByteSource {
public:
    // Opens a regular file for reading.  Throws Failure: NotFound, AccessDenied, SharingViolation, NotRegularFile, InvalidArgument, IoError.
    static std::unique_ptr<FileSource> open(std::string_view path_utf8);

    ~FileSource() override;
    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;

    uint64_t size() const override { return stat_.size; }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override;
    const FileStat* opened_stat() const noexcept override { return &stat_; }

    // The values of the file as they were when it was opened (from the handle, not from the path).
    const FileStat& stat() const noexcept { return stat_; }
    // The values of the file now (from the handle).
    FileStat current_stat() const;

private:
    struct Impl;
    FileSource(std::unique_ptr<Impl> impl, const FileStat& stat);

    std::unique_ptr<Impl> impl_;
    FileStat stat_;
};

// The identity values of an open native file (for the Vfs backends): a Windows HANDLE, a POSIX descriptor.  NotRegularFile for a directory.
#if defined(_WIN32)
FileStat native_file_stat(void* handle);
#else
FileStat native_file_stat(int fd);
#endif

}  // namespace ag4
