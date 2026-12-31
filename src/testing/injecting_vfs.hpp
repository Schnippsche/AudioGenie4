// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Fails or crashes at the n-th call of a Vfs (concept 6.7).  Test backend.

#include "io/vfs.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace ag4 {

enum class Op : uint8_t {
    CreateExclusive, OpenReadWrite, OpenRead, Replace, RenameNew, Remove, SyncDirectory, List, Exists, Read, Write, Truncate, Sync,
    Facts, Resolve, CopyMetadata
};
const char* op_name(Op op) noexcept;

enum class FaultKind : uint8_t { Error, ShortWrite, ShortRead, ReplaceIncomplete, Crash };
const char* fault_name(FaultKind kind) noexcept;
bool applicable(FaultKind kind, Op op) noexcept;

struct FaultSpec {
    FaultKind kind;
    ag4_status status;
};

struct Plan {
    uint64_t at = 0;  // the call to act on, counted from 1; 0 = never
    FaultKind kind = FaultKind::Error;
    ag4_status status = AG4_IO_ERROR;
};

class InjectingVfs final : public Vfs {
public:
    explicit InjectingVfs(Vfs& inner, Plan plan = {});

    uint64_t calls() const noexcept;
    const std::vector<Op>& log() const noexcept;  // log()[i] is the op of call i + 1
    bool fired() const noexcept;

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
    std::vector<std::string> take_diagnostics() override;

    struct State;  // shared with the handles this object returns

private:
    Vfs& inner_;
    std::shared_ptr<State> state_;
};

}  // namespace ag4
