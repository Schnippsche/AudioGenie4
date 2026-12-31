// SPDX-License-Identifier: LGPL-2.1-or-later
#include "testing/injecting_vfs.hpp"

#include "abi/guard.hpp"
#include "testing/simfs.hpp"

#include <optional>
#include <string>

namespace ag4 {

const char* op_name(Op op) noexcept {
    switch (op) {
        case Op::CreateExclusive: return "create_exclusive";
        case Op::OpenReadWrite: return "open_readwrite";
        case Op::OpenRead: return "open_read";
        case Op::Replace: return "replace";
        case Op::RenameNew: return "rename_new";
        case Op::Remove: return "remove";
        case Op::SyncDirectory: return "sync_directory";
        case Op::List: return "list";
        case Op::Exists: return "exists";
        case Op::Read: return "read";
        case Op::Write: return "write";
        case Op::Truncate: return "truncate";
        case Op::Sync: return "sync";
        case Op::Facts: return "facts";
        case Op::Resolve: return "resolve";
        case Op::CopyMetadata: return "copy_metadata";
    }
    return "?";
}

const char* fault_name(FaultKind kind) noexcept {
    switch (kind) {
        case FaultKind::Error: return "Error";
        case FaultKind::ShortWrite: return "ShortWrite";
        case FaultKind::ShortRead: return "ShortRead";
        case FaultKind::ReplaceIncomplete: return "ReplaceIncomplete";
        case FaultKind::Crash: return "Crash";
    }
    return "?";
}

bool applicable(FaultKind kind, Op op) noexcept {
    switch (kind) {
        case FaultKind::Error:
        case FaultKind::Crash: return true;
        case FaultKind::ShortWrite: return op == Op::Write;
        case FaultKind::ShortRead: return op == Op::Read;
        case FaultKind::ReplaceIncomplete: return op == Op::Replace;
    }
    return false;
}

struct InjectingVfs::State {
    Plan plan;
    uint64_t calls = 0;
    std::vector<Op> log;
    bool fired = false;
    bool crashed = false;

    // Counts the call.  Returns nullopt if it proceeds normally, or the kind that the caller has to carry out itself (ShortWrite,
    // ShortRead, ReplaceIncomplete); throws for Error and Crash.
    std::optional<FaultKind> begin(Op op) {
        if (crashed) throw SimulatedCrash();
        ++calls;
        log.push_back(op);
        if (plan.at == 0 || calls != plan.at) return std::nullopt;
        fired = true;
        if (plan.kind == FaultKind::Crash) {
            crashed = true;
            throw SimulatedCrash();
        }
        if (plan.kind == FaultKind::Error || !applicable(plan.kind, op))
            throw Failure(plan.status, "injected fault at call " + std::to_string(calls) + " (" + op_name(op) + ")");
        return plan.kind;
    }

    [[noreturn]] void fail_short(Op op) const {
        throw Failure(plan.status, "injected fault at call " + std::to_string(calls) + " (" + op_name(op) + ")");
    }
};

namespace {

class InjectingFile final : public WritableFile {
public:
    InjectingFile(std::unique_ptr<WritableFile> inner, std::shared_ptr<InjectingVfs::State> state)
        : inner_(std::move(inner)), state_(std::move(state)) {}

    uint64_t size() const override { return inner_->size(); }

    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        if (state_->begin(Op::Read)) dst = dst.first(dst.size() / 2);  // ShortRead
        return inner_->read_at(offset, dst);
    }

    void write_at(uint64_t offset, std::span<const std::byte> data) override {
        if (state_->begin(Op::Write)) {  // ShortWrite
            inner_->write_at(offset, data.first(data.size() / 2));
            state_->fail_short(Op::Write);
        }
        inner_->write_at(offset, data);
    }

    void truncate(uint64_t new_size) override {
        (void)state_->begin(Op::Truncate);
        inner_->truncate(new_size);
    }

    void sync() override {
        (void)state_->begin(Op::Sync);
        inner_->sync();
    }

    bool holds_lock() const noexcept override { return inner_->holds_lock(); }
    const FileStat* opened_stat() const noexcept override { return inner_->opened_stat(); }  // taken at the open: not a call

private:
    std::unique_ptr<WritableFile> inner_;
    std::shared_ptr<InjectingVfs::State> state_;
};

class InjectingSource final : public ByteSource {
public:
    InjectingSource(std::unique_ptr<ByteSource> inner, std::shared_ptr<InjectingVfs::State> state)
        : inner_(std::move(inner)), state_(std::move(state)) {}

    uint64_t size() const override { return inner_->size(); }

    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        if (state_->begin(Op::Read)) dst = dst.first(dst.size() / 2);  // ShortRead
        return inner_->read_at(offset, dst);
    }

    const FileStat* opened_stat() const noexcept override { return inner_->opened_stat(); }  // taken at the open: not a call

private:
    std::unique_ptr<ByteSource> inner_;
    std::shared_ptr<InjectingVfs::State> state_;
};

}  // namespace

InjectingVfs::InjectingVfs(Vfs& inner, Plan plan) : inner_(inner), state_(std::make_shared<State>()) {
    state_->plan = plan;
}

uint64_t InjectingVfs::calls() const noexcept {
    return state_->calls;
}
const std::vector<Op>& InjectingVfs::log() const noexcept {
    return state_->log;
}
bool InjectingVfs::fired() const noexcept {
    return state_->fired;
}

std::unique_ptr<WritableFile> InjectingVfs::create_exclusive(const Path& path) {
    (void)state_->begin(Op::CreateExclusive);
    return std::make_unique<InjectingFile>(inner_.create_exclusive(path), state_);
}

std::unique_ptr<WritableFile> InjectingVfs::open_readwrite(const Path& path) {
    (void)state_->begin(Op::OpenReadWrite);
    return std::make_unique<InjectingFile>(inner_.open_readwrite(path), state_);
}

std::unique_ptr<ByteSource> InjectingVfs::open_read(const Path& path) {
    (void)state_->begin(Op::OpenRead);
    return std::make_unique<InjectingSource>(inner_.open_read(path), state_);
}

void InjectingVfs::replace(const Path& original, const Path& replacement, const Path& backup) {
    if (state_->begin(Op::Replace)) {  // ReplaceIncomplete
        if (backup.empty()) throw Failure(AG4_REPLACE_FAILED, "injected failure of replace: nothing was done");
        inner_.rename_new(original, backup);  // the half-done state of ReplaceFileW
        throw Failure(AG4_REPLACE_INCOMPLETE, "injected failure of replace: the original is under the backup name");
    }
    inner_.replace(original, replacement, backup);
}

void InjectingVfs::rename_new(const Path& from, const Path& to) {
    (void)state_->begin(Op::RenameNew);
    inner_.rename_new(from, to);
}

void InjectingVfs::remove(const Path& path) {
    (void)state_->begin(Op::Remove);
    inner_.remove(path);
}

void InjectingVfs::sync_directory(const Path& dir) {
    (void)state_->begin(Op::SyncDirectory);
    inner_.sync_directory(dir);
}

std::vector<std::string> InjectingVfs::list(const Path& dir) {
    (void)state_->begin(Op::List);
    return inner_.list(dir);
}

bool InjectingVfs::exists(const Path& path) {
    (void)state_->begin(Op::Exists);
    return inner_.exists(path);
}

FileFacts InjectingVfs::facts(const Path& path) {
    (void)state_->begin(Op::Facts);
    return inner_.facts(path);
}

Path InjectingVfs::resolve(const Path& path) {
    (void)state_->begin(Op::Resolve);
    return inner_.resolve(path);
}

void InjectingVfs::copy_metadata(const Path& from, const Path& to, const MetadataOptions& options) {
    (void)state_->begin(Op::CopyMetadata);
    inner_.copy_metadata(from, to, options);
}

std::vector<std::string> InjectingVfs::take_diagnostics() {
    return inner_.take_diagnostics();  // not an I/O call: it does not count and cannot fail
}

}  // namespace ag4
