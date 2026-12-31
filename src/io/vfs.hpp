// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The write-side file system interface.  Everything a writer does to the disk goes through it, so that the executor can be tested with
// injected faults and simulated crashes (concept 6.7).  The real backends (Win32, POSIX) come with M1.7.

#include "io/source.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

// UTF-8, absolute, '/' separated in the simulation; the real backends translate.
using Path = std::string;

// An open file for reading and writing at explicit offsets.  size() and read_at() reflect the writes made through the handle.
class WritableFile : public ByteSource {
public:
    virtual void write_at(uint64_t offset, std::span<const std::byte> data) = 0;  // extends the file; a gap reads as zeros
    virtual void truncate(uint64_t new_size) = 0;                                  // extending reads as zeros
    virtual void sync() = 0;                                                       // data and size to stable storage

    // True if this handle holds the write lock of the platform (concept 4.3) - taken by Vfs::open_readwrite, released when the handle is
    // destroyed.  False for new files (create_exclusive) and on file systems that cannot give a lock.
    virtual bool holds_lock() const noexcept { return false; }
};

// What a rebuild needs to know about a name before it writes (concept 6.2 step 5, 6.6).
struct FileFacts {
    uint64_t size = 0;
    uint32_t link_count = 1;  // names of the file (hard links), 1 for a file without links
    bool is_symlink = false;  // the NAME is a symbolic link (not followed)
    bool is_directory = false;
    bool read_only = false;   // read-only attribute (Windows); no write permission for this process or the immutable flag (POSIX)
};

// What copy_metadata is asked to do besides the permissions, owner, ACL and attributes that a rebuild always keeps.
struct MetadataOptions {
    bool keep_modification_time = false;  // the KeepModificationTime option
};

class Vfs {
public:
    virtual ~Vfs() = default;

    virtual std::unique_ptr<WritableFile> create_exclusive(const Path& path) = 0;  // an existing name is an IoError ("file exists")
    // Opens an existing regular file for reading and writing and takes the write lock (WritableFile::holds_lock); Locked or
    // SharingViolation if another writer holds the file.
    virtual std::unique_ptr<WritableFile> open_readwrite(const Path& path) = 0;
    // A view of the file with a size that is fixed when it is opened.  Whether bytes that another handle writes later are visible is
    // unspecified (SimFs gives a strict snapshot, a real file system does not).
    virtual std::unique_ptr<ByteSource> open_read(const Path& path) = 0;

    // replace(original, replacement, backup): if `backup` is not empty (ReplaceFileW): original -> backup, replacement -> original,
    // backup removed; if it is empty: one atomic rename of `replacement` over `original`.  `original` and `replacement` must exist and
    // all names are in one directory.  A caller that is told AG4_REPLACE_INCOMPLETE finds the original under the backup name and repairs
    // it with rename_new(backup, original).
    virtual void replace(const Path& original, const Path& replacement, const Path& backup) = 0;

    virtual void rename_new(const Path& from, const Path& to) = 0;  // refuses an existing target
    virtual void remove(const Path& path) = 0;
    virtual void sync_directory(const Path& dir) = 0;
    virtual std::vector<std::string> list(const Path& dir) = 0;  // names, sorted, direct children only
    virtual bool exists(const Path& path) = 0;

    // `path` itself, links not followed.  NotFound if there is no such name.
    virtual FileFacts facts(const Path& path) = 0;
    // The absolute path of what `path` leads to, all links followed.  NotFound if the target does not exist.
    virtual Path resolve(const Path& path) = 0;
    // Gives `to` what a rebuild must keep of `from` (concept 6.3 step 6): permissions, owner and group, ACL, extended attributes or
    // streams, attributes, creation time, and the modification time on request.  Never fails because something cannot be kept: that is a
    // diagnostic (take_diagnostics).  NotFound if either name does not exist.
    virtual void copy_metadata(const Path& from, const Path& to, const MetadataOptions& options) = 0;
    // What the backend could not keep since the last call; empties the list.
    virtual std::vector<std::string> take_diagnostics() { return {}; }
};

}  // namespace ag4
