// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/native_vfs.hpp"

#include "abi/guard.hpp"
#include "io/errors.hpp"
#include "io/file_source.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <copyfile.h>
#include <sys/file.h>
#include <sys/xattr.h>
#else
#include <sys/xattr.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace ag4 {
namespace {

constexpr size_t kMaxIo = static_cast<size_t>(1) << 30;

void check_path(const Path& p) {
    if (p.empty()) throw Failure(AG4_INVALID_ARGUMENT, "the path is empty");
    if (p.find('\0') != Path::npos) throw Failure(AG4_INVALID_ARGUMENT, "the path contains a NUL character");
}

[[noreturn]] void file_exists(const Path& p) {
    throw Failure(AG4_IO_ERROR, "file exists: '" + p + "'");
}

// Tries to take the write lock of the platform.  true: held.  false: this file system cannot give one.  Failure(Locked): refused.
bool take_write_lock(int fd, const Path& path) {
#if defined(__APPLE__)
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0) return true;
    if (errno == EWOULDBLOCK) throw Failure(AG4_LOCKED, "'" + path + "' is locked by another writer");
    if (errno == ENOTSUP || errno == EOPNOTSUPP || errno == ENOLCK || errno == EINVAL) return false;
#else
    struct flock lock {};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    lock.l_start = 0;
    lock.l_len = 0;  // the whole file
    if (::fcntl(fd, F_OFD_SETLK, &lock) == 0) return true;  // an open file description lock: owned by the open file, not by the process
    if (errno == EAGAIN || errno == EACCES) throw Failure(AG4_LOCKED, "'" + path + "' is locked by another writer");
    if (errno == ENOTSUP || errno == EOPNOTSUPP || errno == ENOLCK || errno == EINVAL || errno == ENOSYS) return false;
#endif
    throw_errno("cannot lock '" + path + "'", errno);
}

int open_for_metadata(const Path& path) {
    int fd = -1;
    do {
        fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) throw_errno("cannot open '" + path + "'", errno);
    return fd;
}

struct Fd {  // closes a descriptor
    int fd;
    ~Fd() {
        if (fd >= 0) ::close(fd);
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    explicit Fd(int d) noexcept : fd(d) {}
};

#if defined(__APPLE__)
timespec modification_time_of(const struct stat& st) {
    return st.st_mtimespec;
}
#else
timespec modification_time_of(const struct stat& st) {
    return st.st_mtim;
}
#endif

class PosixFile final : public WritableFile {
public:
    PosixFile(int fd, Path path, bool locked, std::optional<FileStat> stat = std::nullopt) noexcept
        : fd_(fd), path_(std::move(path)), locked_(locked), stat_(stat) {}
    ~PosixFile() override { ::close(fd_); }  // also releases the lock
    PosixFile(const PosixFile&) = delete;
    PosixFile& operator=(const PosixFile&) = delete;

    uint64_t size() const override {
        struct stat st {};
        if (::fstat(fd_, &st) != 0) throw_errno("cannot read the size of '" + path_ + "'", errno);
        return static_cast<uint64_t>(st.st_size);
    }

    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        size_t done = 0;
        while (done < dst.size()) {
            const ssize_t n = ::pread(fd_, reinterpret_cast<char*>(dst.data()) + done, std::min(dst.size() - done, kMaxIo),
                                      static_cast<off_t>(offset + done));
            if (n < 0) {
                if (errno == EINTR) continue;
                throw_errno("cannot read '" + path_ + "'", errno, static_cast<int64_t>(offset + done));
            }
            if (n == 0) break;
            done += static_cast<size_t>(n);
        }
        return done;
    }

    void write_at(uint64_t offset, std::span<const std::byte> data) override {
        size_t done = 0;
        while (done < data.size()) {
            const ssize_t n = ::pwrite(fd_, reinterpret_cast<const char*>(data.data()) + done, std::min(data.size() - done, kMaxIo),
                                       static_cast<off_t>(offset + done));
            if (n < 0) {
                if (errno == EINTR) continue;
                throw_errno("cannot write '" + path_ + "'", errno, static_cast<int64_t>(offset + done));
            }
            if (n == 0) throw Failure(AG4_WRITE_FAILED, "a write to '" + path_ + "' made no progress", static_cast<int64_t>(offset + done));
            done += static_cast<size_t>(n);
        }
    }

    void truncate(uint64_t new_size) override {
        while (::ftruncate(fd_, static_cast<off_t>(new_size)) != 0) {
            if (errno != EINTR) throw_errno("cannot resize '" + path_ + "'", errno);
        }
    }

    void sync() override {
#if defined(__APPLE__)
        if (::fcntl(fd_, F_FULLFSYNC) == 0) return;  // the data really reached the drive
#endif
        while (::fsync(fd_) != 0) {
            if (errno != EINTR) throw_errno("cannot sync '" + path_ + "'", errno);
        }
    }

    bool holds_lock() const noexcept override { return locked_; }
    const FileStat* opened_stat() const noexcept override { return stat_ ? &*stat_ : nullptr; }

private:
    int fd_;
    Path path_;
    bool locked_;
    std::optional<FileStat> stat_;  // open_readwrite: the identity values at the open
};

class PosixVfs final : public Vfs {
public:
    std::unique_ptr<WritableFile> create_exclusive(const Path& path) override {
        check_path(path);
        int fd = -1;
        do {
            // exclusive, never through a symbolic link, readable by the owner only (the permissions of the original are applied later)
            fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            if (errno == EEXIST) file_exists(path);
            throw_errno("cannot create '" + path + "'", errno);
        }
        return std::make_unique<PosixFile>(fd, path, false);
    }

    std::unique_ptr<WritableFile> open_readwrite(const Path& path) override {
        check_path(path);
        int fd = -1;
        do {
            fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) throw_errno("cannot open '" + path + "'", errno);
        struct Closer {  // closes the descriptor if one of the checks throws
            int fd;
            ~Closer() {
                if (fd >= 0) ::close(fd);
            }
        } closer{fd};
        struct stat st {};
        if (::fstat(fd, &st) != 0) throw_errno("cannot read the identity of '" + path + "'", errno);
        if (!S_ISREG(st.st_mode)) throw Failure(AG4_NOT_REGULAR_FILE, "'" + path + "' is not a regular file");
        const bool locked = take_write_lock(fd, path);
        const FileStat stat = native_file_stat(fd);  // the identity of the file this lock holds (concept 4.3: checked after taking the lock)
        closer.fd = -1;  // the file object owns the descriptor now
        return std::make_unique<PosixFile>(fd, path, locked, stat);
    }

    std::unique_ptr<ByteSource> open_read(const Path& path) override {
        check_path(path);
        return FileSource::open(path);
    }

    void replace(const Path& original, const Path& replacement, const Path& backup) override {
        check_path(original);
        check_path(replacement);
        // rename() creates a missing target, ReplaceFile does not: look at both names first (a race with a deleter makes the rename fail)
        if (!exists(original)) throw Failure(AG4_NOT_FOUND, "'" + original + "' does not exist");
        if (!exists(replacement)) throw Failure(AG4_NOT_FOUND, "'" + replacement + "' does not exist");
        if (backup.empty()) {
            if (::rename(replacement.c_str(), original.c_str()) != 0) throw_errno("cannot replace '" + original + "'", errno);
            return;
        }
        check_path(backup);
        if (exists(backup)) file_exists(backup);
        if (::rename(original.c_str(), backup.c_str()) != 0) throw_errno("cannot move '" + original + "' to the backup name", errno);
        if (::rename(replacement.c_str(), original.c_str()) != 0) {
            const int error = errno;
            throw Failure(AG4_REPLACE_INCOMPLETE, "the original is under the backup name '" + backup + "' (errno " + std::to_string(error) + ")");
        }
        ::unlink(backup.c_str());  // a backup that cannot be removed is left for the recovery
    }

    void rename_new(const Path& from, const Path& to) override {
        check_path(from);
        check_path(to);
#if defined(__linux__) && defined(RENAME_NOREPLACE)
        if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return;
        if (errno == EEXIST) file_exists(to);
        if (errno != ENOSYS && errno != EINVAL && errno != ENOTSUP) throw_errno("cannot rename '" + from + "'", errno);
        // the file system does not know RENAME_NOREPLACE: check, then rename (a race with another creator is possible, the callers are single-threaded)
#endif
        if (exists(to)) file_exists(to);
        if (::rename(from.c_str(), to.c_str()) != 0) throw_errno("cannot rename '" + from + "'", errno);
    }

    void remove(const Path& path) override {
        check_path(path);
        if (::unlink(path.c_str()) != 0) throw_errno("cannot remove '" + path + "'", errno);
    }

    void sync_directory(const Path& dir) override {
        check_path(dir);
        int fd = -1;
        do {
            fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) throw_errno("cannot open the directory '" + dir + "'", errno);
        const int rc = ::fsync(fd);
        const int error = errno;
        ::close(fd);
        if (rc != 0 && error != EINVAL && error != ENOTSUP && error != EROFS) throw_errno("cannot sync the directory '" + dir + "'", error);
    }

    std::vector<std::string> list(const Path& dir) override {
        check_path(dir);
        DIR* d = ::opendir(dir.c_str());
        if (!d) throw_errno("cannot list '" + dir + "'", errno);
        std::vector<std::string> names;
        errno = 0;
        while (const dirent* entry = ::readdir(d)) {
            std::string name = entry->d_name;
            if (name != "." && name != "..") names.push_back(std::move(name));
        }
        const int error = errno;
        ::closedir(d);
        if (error != 0) throw_errno("cannot list '" + dir + "'", error);
        std::sort(names.begin(), names.end());
        return names;
    }

    bool exists(const Path& path) override {
        check_path(path);
        struct stat st {};
        if (::lstat(path.c_str(), &st) == 0) return true;  // a name, as the replacement and the exclusive creation see it
        if (errno == ENOENT || errno == ENOTDIR) return false;
        throw_errno("cannot look at '" + path + "'", errno);
    }

    FileFacts facts(const Path& path) override {
        check_path(path);
        struct stat st {};
        if (::lstat(path.c_str(), &st) != 0) throw_errno("cannot look at '" + path + "'", errno);
        FileFacts facts;
        facts.size = static_cast<uint64_t>(st.st_size);
        facts.link_count = static_cast<uint32_t>(st.st_nlink);
        facts.is_symlink = S_ISLNK(st.st_mode);
        facts.is_directory = S_ISDIR(st.st_mode);
        if (!facts.is_symlink && ::access(path.c_str(), W_OK) != 0 && (errno == EACCES || errno == EPERM || errno == EROFS))
            facts.read_only = true;  // EPERM is what access() says for the immutable flag
        return facts;
    }

    Path resolve(const Path& path) override {
        check_path(path);
        char* resolved = ::realpath(path.c_str(), nullptr);
        if (!resolved) throw_errno("cannot resolve '" + path + "'", errno);
        Path result = resolved;
        std::free(resolved);
        return result;
    }

    // Order as in cp -a: owner and group (a change of owner clears setuid and setgid), extended attributes (they carry POSIX ACLs and the
    // SELinux label, an ACL also sets permission bits), the permission bits last, then the modification time.
    void copy_metadata(const Path& from, const Path& to, const MetadataOptions& options) override {
        check_path(from);
        check_path(to);
        Fd src(open_for_metadata(from));
        Fd dst(open_for_metadata(to));
        struct stat s {};
        struct stat d {};
        if (::fstat(src.fd, &s) != 0) throw_errno("cannot look at '" + from + "'", errno);
        if (::fstat(dst.fd, &d) != 0) throw_errno("cannot look at '" + to + "'", errno);

        if (s.st_uid != d.st_uid || s.st_gid != d.st_gid) {
            if (::fchown(dst.fd, s.st_uid, s.st_gid) != 0) {
                const int error = errno;
                if (s.st_gid != d.st_gid) {  // the group alone is often allowed; a (void) cast does not silence warn_unused_result of gcc
                    const int group_only = ::fchown(dst.fd, static_cast<uid_t>(-1), s.st_gid);
                    (void)group_only;
                }
                note(std::string("the owner and group could not be kept (") + std::strerror(error) + ")");
            }
        }

        copy_extended_attributes(src.fd, dst.fd, from, to);

        const mode_t wanted = s.st_mode & 07777;
        if (::fstat(dst.fd, &d) == 0 && (d.st_mode & 07777) != wanted) {
            if (::fchmod(dst.fd, wanted) != 0) {
                note(std::string("the permissions could not be kept (") + std::strerror(errno) + ")");
            } else if (::fstat(dst.fd, &d) == 0 && (d.st_mode & 07777) != wanted) {
                note("the permissions could not be kept completely (setuid or setgid was dropped)");
            }
        }

        if (options.keep_modification_time) {
            const struct timespec times[2] = {{0, UTIME_OMIT}, modification_time_of(s)};
            if (::futimens(dst.fd, times) != 0) note(std::string("the modification time could not be kept (") + std::strerror(errno) + ")");
        }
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

    void copy_extended_attributes(int src, int dst, const Path& from, const Path& to) {
#if defined(__APPLE__)
        if (::fcopyfile(src, dst, nullptr, COPYFILE_XATTR | COPYFILE_ACL) != 0)
            note(std::string("extended attributes and ACL could not be kept (") + std::strerror(errno) + ")");
        (void)from;
        (void)to;
#else
        (void)from;
        (void)to;
        const ssize_t list_size = ::flistxattr(src, nullptr, 0);
        if (list_size < 0) {
            if (errno != ENOTSUP && errno != EOPNOTSUPP) note(std::string("extended attributes could not be read (") + std::strerror(errno) + ")");
            return;  // the file system has none: nothing to lose
        }
        if (list_size == 0) return;
        std::vector<char> names(static_cast<size_t>(list_size));
        const ssize_t got = ::flistxattr(src, names.data(), names.size());
        if (got < 0) {
            note(std::string("extended attributes could not be read (") + std::strerror(errno) + ")");
            return;
        }
        for (size_t pos = 0; pos < static_cast<size_t>(got);) {
            const char* name = names.data() + pos;
            pos += std::strlen(name) + 1;
            const ssize_t value_size = ::fgetxattr(src, name, nullptr, 0);
            if (value_size < 0) {
                note(std::string("extended attribute '") + name + "' could not be read (" + std::strerror(errno) + ")");
                continue;
            }
            std::vector<char> value(static_cast<size_t>(value_size));
            const ssize_t read = ::fgetxattr(src, name, value.data(), value.size());
            if (read < 0 || ::fsetxattr(dst, name, value.data(), static_cast<size_t>(read), 0) != 0)
                note(std::string("extended attribute '") + name + "' could not be kept (" + std::strerror(errno) + ")");
        }
#endif
    }

    std::mutex diagnostics_mutex_;
    std::vector<std::string> diagnostics_;
};

}  // namespace

std::unique_ptr<Vfs> make_native_vfs() {
    return std::make_unique<PosixVfs>();
}

}  // namespace ag4
