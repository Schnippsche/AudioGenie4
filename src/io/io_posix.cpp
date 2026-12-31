// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/file_source.hpp"

#include "io/errors.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <string>

namespace ag4 {

struct FileSource::Impl {
    int fd = -1;
    ~Impl() {
        if (fd >= 0) ::close(fd);
    }
};

namespace {

int64_t nanoseconds(const timespec& t) {
    return static_cast<int64_t>(t.tv_sec) * 1000000000 + static_cast<int64_t>(t.tv_nsec);
}

FileStat stat_of(int fd) {
    struct stat st {};
    if (::fstat(fd, &st) != 0) throw_errno("cannot read the file identity", errno);
    if (!S_ISREG(st.st_mode)) throw Failure(AG4_NOT_REGULAR_FILE, "the path does not name a regular file");
    FileStat s;
    s.volume = static_cast<uint64_t>(st.st_dev);
    s.id_low = static_cast<uint64_t>(st.st_ino);
    s.id_high = 0;
    s.size = static_cast<uint64_t>(st.st_size);
#if defined(__APPLE__)
    s.change_time = nanoseconds(st.st_ctimespec);
    s.modification_time = nanoseconds(st.st_mtimespec);
#else
    s.change_time = nanoseconds(st.st_ctim);
    s.modification_time = nanoseconds(st.st_mtim);
#endif
    s.link_count = static_cast<uint32_t>(st.st_nlink);
    return s;
}

}  // namespace

FileStat native_file_stat(int fd) {
    return stat_of(fd);
}

FileSource::FileSource(std::unique_ptr<Impl> impl, const FileStat& stat) : impl_(std::move(impl)), stat_(stat) {}
FileSource::~FileSource() = default;

std::unique_ptr<FileSource> FileSource::open(std::string_view path_utf8) {
    if (path_utf8.empty()) throw Failure(AG4_INVALID_ARGUMENT, "the path is empty");
    if (path_utf8.find('\0') != std::string_view::npos) throw Failure(AG4_INVALID_ARGUMENT, "the path contains a NUL character");
    const std::string path(path_utf8);  // a path passes through as bytes (concept 7.3)
    auto impl = std::make_unique<Impl>();
    // O_NONBLOCK: opening a FIFO must not wait for a writer; the fstat below then refuses it.
    impl->fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (impl->fd < 0) throw_errno("cannot open the file", errno);
    const FileStat stat = stat_of(impl->fd);
    return std::unique_ptr<FileSource>(new FileSource(std::move(impl), stat));
}

FileStat FileSource::current_stat() const {
    return stat_of(impl_->fd);
}

size_t FileSource::read_at(uint64_t offset, std::span<std::byte> dst) const {
    if (offset >= stat_.size || dst.empty()) return 0;
    const size_t want = static_cast<size_t>(std::min<uint64_t>(dst.size(), stat_.size - offset));
    size_t done = 0;
    while (done < want) {
        const size_t chunk = std::min<size_t>(want - done, static_cast<size_t>(1) << 30);
        const uint64_t position = offset + done;
        const ssize_t n = ::pread(impl_->fd, reinterpret_cast<char*>(dst.data()) + done, chunk, static_cast<off_t>(position));
        if (n < 0) {
            if (errno == EINTR) continue;
            throw_errno("cannot read the file", errno, static_cast<int64_t>(position));
        }
        if (n == 0) break;
        done += static_cast<size_t>(n);
    }
    return done;
}

}  // namespace ag4
