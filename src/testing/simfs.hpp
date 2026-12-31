// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// A simulated file system with a durability model (concept 6.7).  Test backend: single-threaded.

#include "io/identity.hpp"
#include "io/vfs.hpp"

#include <cstdint>
#include <exception>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace ag4 {

class SimulatedCrash : public std::exception {
public:
    const char* what() const noexcept override { return "simulated crash"; }
};

// What of the unsynced operations reached the disk before a crash (concept 6.7; see the plan M1.5, decision 3).
struct CrashVariant {
    enum class Kind : uint8_t { Prefix, OnlyData, Torn };
    Kind kind = Kind::Prefix;
    size_t index = 0;
    std::string describe() const;
    friend bool operator==(const CrashVariant&, const CrashVariant&) = default;
    friend auto operator<=>(const CrashVariant&, const CrashVariant&) = default;
};

enum class CrashCoverage : uint8_t { Coarse, Exhaustive };

class SimFile;

class SimFs final : public Vfs {
public:
    SimFs();
    SimFs(const SimFs&) = default;  // a deep copy of every state; open handles are not part of a copy
    SimFs& operator=(const SimFs&) = delete;

    // What the simulation knows of a file besides its data.  Metadata is not part of the durability model: it is applied at once and a
    // crash keeps it.
    struct Meta {
        uint32_t mode = 0644;
        std::map<std::string, std::string> xattrs;
        int64_t mtime = 0;
        bool read_only = false;
    };

    // Setup and inspection (not part of Vfs).
    void mkdir(const Path& dir);                                          // durable; the parent must exist
    void link(const Path& existing, const Path& new_name);                // a durable hard link: one file, two names
    void symlink(const Path& link_path, const Path& target);              // a durable symbolic link; the target is an absolute path
    void set_meta(const Path& path, const Meta& meta);
    Meta meta(const Path& path) const;
    void put_file(const Path& path, std::span<const std::byte> data);     // a durable file
    std::vector<std::byte> contents(const Path& path) const;              // the current view; Failure(NotFound) if absent
    size_t pending_count() const noexcept { return pending_.size(); }     // operations that are not durable yet

    // Crash simulation.  The variants that make sense for the current journal; crash() replaces the state by the durable state plus
    // the chosen part of the journal.  Handles from before the crash must not be used afterwards.
    std::vector<CrashVariant> crash_variants(CrashCoverage coverage) const;
    void crash(const CrashVariant& variant);

    // Vfs
    std::unique_ptr<WritableFile> create_exclusive(const Path& path) override;
    std::unique_ptr<WritableFile> open_readwrite(const Path& path) override;
    std::unique_ptr<ByteSource> open_read(const Path& path) override;
    void replace(const Path& original, const Path& replacement, const Path& backup) override;
    void rename_new(const Path& from, const Path& to) override;
    void remove(const Path& path) override;
    void sync_directory(const Path& dir) override;
    std::vector<std::string> list(const Path& dir) override;
    bool exists(const Path& path) override;
    FileFacts facts(const Path& path) override;
    Path resolve(const Path& path) override;
    void copy_metadata(const Path& from, const Path& to, const MetadataOptions& options) override;

private:
    friend class SimFile;

    struct Node {
        std::vector<std::byte> data;     // the current content
        std::vector<std::byte> durable;  // what a crash keeps
        Meta meta;
        int64_t changes = 0;             // counts every change of the data or the metadata: the change time of the identity (concept 4.4)
    };
    struct Pending {
        enum class Type : uint8_t { Write, Truncate, Create, Remove, Rename };
        Type type = Type::Write;
        uint32_t node = 0;
        Path a;                        // Create, Remove: the path; Rename: from
        Path b;                        // Rename: to
        uint64_t number = 0;           // Write: offset; Truncate: the new size
        std::vector<std::byte> bytes;  // Write
    };

    uint32_t lookup(const Path& path) const;  // the node of a file; NotFound
    FileStat stat_of(uint32_t node) const;    // the identity values of a node: volume 1, the node number, size, `changes`, meta.mtime, the names
    void journal_dir_op(Pending op);          // applies a directory operation to the current view and journals it
    void write(uint32_t node, uint64_t offset, std::span<const std::byte> bytes);
    void truncate_node(uint32_t node, uint64_t size);
    void sync_node(uint32_t node);

    std::map<uint32_t, Node> nodes_;
    std::map<Path, uint32_t> entries_;          // the current directory entries
    std::map<Path, uint32_t> durable_entries_;  // the entries a crash keeps
    std::set<Path> dirs_;
    std::map<Path, Path> symlinks_;             // link name -> target; setup only, never journaled
    uint32_t next_node_ = 1;
    std::vector<Pending> pending_;              // unsynced operations in the order they happened
};

}  // namespace ag4
