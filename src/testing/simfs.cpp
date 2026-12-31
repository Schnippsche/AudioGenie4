// SPDX-License-Identifier: LGPL-2.1-or-later
#include "testing/simfs.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>

namespace ag4 {
namespace {

constexpr uint64_t kMaxSimFile = 64ull << 20;

void check_path(const Path& p) {
    if (p.empty() || p[0] != '/' || p.find("//") != Path::npos || (p.size() > 1 && p.back() == '/'))
        throw Failure(AG4_INVALID_ARGUMENT, "invalid simulated path '" + p + "'");
}

void check_file_path(const Path& p) {
    check_path(p);
    if (p == "/") throw Failure(AG4_INVALID_ARGUMENT, "'/' is a directory");
}

Path parent_of(const Path& p) {
    const size_t pos = p.rfind('/');
    return pos == 0 ? Path("/") : p.substr(0, pos);
}

std::string name_of(const Path& p) {
    return p.substr(p.rfind('/') + 1);
}

}  // namespace

class SimFile final : public WritableFile {
public:
    SimFile(SimFs& fs, uint32_t node, std::optional<FileStat> stat = std::nullopt) : fs_(fs), node_(node), stat_(stat) {}

    uint64_t size() const override { return fs_.nodes_.at(node_).data.size(); }

    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        const std::vector<std::byte>& data = fs_.nodes_.at(node_).data;
        if (offset >= data.size() || dst.empty()) return 0;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size(), data.size() - offset));
        std::memcpy(dst.data(), data.data() + offset, n);
        return n;
    }

    void write_at(uint64_t offset, std::span<const std::byte> data) override { fs_.write(node_, offset, data); }
    void truncate(uint64_t new_size) override { fs_.truncate_node(node_, new_size); }
    void sync() override { fs_.sync_node(node_); }
    const FileStat* opened_stat() const noexcept override { return stat_ ? &*stat_ : nullptr; }

private:
    SimFs& fs_;
    uint32_t node_;
    std::optional<FileStat> stat_;  // open_readwrite: the identity values at the open
};

namespace {

// A snapshot of a file's data, with the identity values of the file when it was opened.
class OwnedSource final : public ByteSource {
public:
    OwnedSource(std::vector<std::byte> data, const FileStat& stat) : data_(std::move(data)), stat_(stat) {}
    uint64_t size() const override { return data_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        return MemorySource(data_).read_at(offset, dst);
    }
    const FileStat* opened_stat() const noexcept override { return &stat_; }

private:
    std::vector<std::byte> data_;
    FileStat stat_;
};

}  // namespace

SimFs::SimFs() {
    dirs_.insert("/");
}

namespace {

constexpr int kMaxLinkDepth = 40;

}  // namespace

uint32_t SimFs::lookup(const Path& path) const {
    check_file_path(path);
    Path current = path;
    for (int depth = 0; depth <= kMaxLinkDepth; ++depth) {
        const auto link = symlinks_.find(current);
        if (link == symlinks_.end()) {
            const auto it = entries_.find(current);
            if (it == entries_.end()) throw Failure(AG4_NOT_FOUND, "'" + path + "' does not exist");
            return it->second;
        }
        current = link->second;
    }
    throw Failure(AG4_IO_ERROR, "too many levels of symbolic links: '" + path + "'");
}

FileStat SimFs::stat_of(uint32_t node) const {
    const Node& n = nodes_.at(node);
    FileStat s;
    s.volume = 1;
    s.id_low = node;
    s.size = n.data.size();
    s.change_time = n.changes;
    s.modification_time = n.meta.mtime;
    s.link_count = static_cast<uint32_t>(std::count_if(entries_.begin(), entries_.end(), [&](const auto& e) { return e.second == node; }));
    return s;
}

void SimFs::mkdir(const Path& dir) {
    check_path(dir);
    if (dirs_.count(dir)) return;
    if (!dirs_.count(parent_of(dir))) throw Failure(AG4_NOT_FOUND, "the parent of '" + dir + "' does not exist");
    dirs_.insert(dir);
}

void SimFs::put_file(const Path& path, std::span<const std::byte> data) {
    check_file_path(path);
    if (!dirs_.count(parent_of(path))) throw Failure(AG4_NOT_FOUND, "the directory of '" + path + "' does not exist");
    if (entries_.count(path)) throw Failure(AG4_IO_ERROR, "'" + path + "' already exists");
    const uint32_t id = next_node_++;
    Node& node = nodes_[id];
    node.data.assign(data.begin(), data.end());
    node.durable = node.data;
    entries_[path] = id;
    durable_entries_[path] = id;
}

void SimFs::link(const Path& existing, const Path& new_name) {
    const uint32_t node = lookup(existing);
    check_file_path(new_name);
    if (!dirs_.count(parent_of(new_name))) throw Failure(AG4_NOT_FOUND, "the directory of '" + new_name + "' does not exist");
    if (entries_.count(new_name) || symlinks_.count(new_name)) throw Failure(AG4_IO_ERROR, "file exists: '" + new_name + "'");
    entries_[new_name] = node;
    durable_entries_[new_name] = node;
}

void SimFs::symlink(const Path& link_path, const Path& target) {
    check_file_path(link_path);
    check_file_path(target);
    if (!dirs_.count(parent_of(link_path))) throw Failure(AG4_NOT_FOUND, "the directory of '" + link_path + "' does not exist");
    if (entries_.count(link_path) || symlinks_.count(link_path)) throw Failure(AG4_IO_ERROR, "file exists: '" + link_path + "'");
    symlinks_[link_path] = target;
}

void SimFs::set_meta(const Path& path, const Meta& meta) {
    Node& n = nodes_.at(lookup(path));
    n.meta = meta;
    ++n.changes;
}

SimFs::Meta SimFs::meta(const Path& path) const {
    return nodes_.at(lookup(path)).meta;
}

std::vector<std::byte> SimFs::contents(const Path& path) const {
    return nodes_.at(lookup(path)).data;
}

namespace {

void apply_dir_op(std::map<Path, uint32_t>& entries, const Path& a, const Path& b, uint32_t node, bool is_create, bool is_remove) {
    if (is_create) {
        entries[a] = node;
    } else if (is_remove) {
        entries.erase(a);
    } else {  // rename a -> b, replacing b
        const auto it = entries.find(a);
        if (it != entries.end()) {
            const uint32_t moved = it->second;
            entries.erase(it);
            entries[b] = moved;
        }
    }
}

}  // namespace

void SimFs::journal_dir_op(Pending op) {
    apply_dir_op(entries_, op.a, op.b, op.node, op.type == Pending::Type::Create, op.type == Pending::Type::Remove);
    pending_.push_back(std::move(op));
}

std::unique_ptr<WritableFile> SimFs::create_exclusive(const Path& path) {
    check_file_path(path);
    if (!dirs_.count(parent_of(path))) throw Failure(AG4_NOT_FOUND, "the directory of '" + path + "' does not exist");
    if (entries_.count(path) || symlinks_.count(path)) throw Failure(AG4_IO_ERROR, "file exists: '" + path + "'");
    const uint32_t id = next_node_++;
    nodes_[id] = Node{};
    Pending op;
    op.type = Pending::Type::Create;
    op.node = id;
    op.a = path;
    journal_dir_op(std::move(op));
    return std::make_unique<SimFile>(*this, id);
}

std::unique_ptr<WritableFile> SimFs::open_readwrite(const Path& path) {
    const uint32_t node = lookup(path);
    return std::make_unique<SimFile>(*this, node, stat_of(node));
}

std::unique_ptr<ByteSource> SimFs::open_read(const Path& path) {
    const uint32_t node = lookup(path);
    return std::make_unique<OwnedSource>(nodes_.at(node).data, stat_of(node));
}

void SimFs::replace(const Path& original, const Path& replacement, const Path& backup) {
    const uint32_t original_node = lookup(original);
    const uint32_t replacement_node = lookup(replacement);
    const Path dir = parent_of(original);
    if (parent_of(replacement) != dir) throw Failure(AG4_INVALID_ARGUMENT, "replace needs all names in one directory");
    if (!backup.empty()) {
        check_file_path(backup);
        if (parent_of(backup) != dir) throw Failure(AG4_INVALID_ARGUMENT, "replace needs all names in one directory");
        if (entries_.count(backup)) throw Failure(AG4_IO_ERROR, "file exists: '" + backup + "'");
    }
    if (!backup.empty()) {
        Pending to_backup;  // like ReplaceFileW: the original is first renamed to the backup name ...
        to_backup.type = Pending::Type::Rename;
        to_backup.node = original_node;
        to_backup.a = original;
        to_backup.b = backup;
        journal_dir_op(std::move(to_backup));
    }
    Pending into_place;  // ... then the replacement takes its place ...
    into_place.type = Pending::Type::Rename;
    into_place.node = replacement_node;
    into_place.a = replacement;
    into_place.b = original;
    journal_dir_op(std::move(into_place));
    if (!backup.empty()) {
        Pending drop_backup;  // ... and the backup is deleted
        drop_backup.type = Pending::Type::Remove;
        drop_backup.a = backup;
        journal_dir_op(std::move(drop_backup));
    }
}

void SimFs::rename_new(const Path& from, const Path& to) {
    const uint32_t node = lookup(from);
    check_file_path(to);
    if (parent_of(from) != parent_of(to)) throw Failure(AG4_INVALID_ARGUMENT, "rename_new needs both names in one directory");
    if (entries_.count(to)) throw Failure(AG4_IO_ERROR, "file exists: '" + to + "'");
    Pending op;
    op.type = Pending::Type::Rename;
    op.node = node;
    op.a = from;
    op.b = to;
    journal_dir_op(std::move(op));
}

void SimFs::remove(const Path& path) {
    check_file_path(path);
    if (symlinks_.erase(path) != 0) return;  // the link itself; the target is untouched
    const uint32_t node = lookup(path);
    Pending op;
    op.type = Pending::Type::Remove;
    op.node = node;
    op.a = path;
    journal_dir_op(std::move(op));
}

void SimFs::sync_directory(const Path& dir) {
    check_path(dir);
    if (!dirs_.count(dir)) throw Failure(AG4_NOT_FOUND, "the directory '" + dir + "' does not exist");
    for (size_t i = 0; i < pending_.size();) {
        const Pending& op = pending_[i];
        const bool dir_op = op.type == Pending::Type::Create || op.type == Pending::Type::Remove || op.type == Pending::Type::Rename;
        if (dir_op && parent_of(op.a) == dir) {
            apply_dir_op(durable_entries_, op.a, op.b, op.node, op.type == Pending::Type::Create, op.type == Pending::Type::Remove);
            pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

std::vector<std::string> SimFs::list(const Path& dir) {
    check_path(dir);
    if (!dirs_.count(dir)) throw Failure(AG4_NOT_FOUND, "the directory '" + dir + "' does not exist");
    std::vector<std::string> names;
    for (const auto& entry : entries_)
        if (parent_of(entry.first) == dir) names.push_back(name_of(entry.first));
    for (const auto& link : symlinks_)
        if (parent_of(link.first) == dir) names.push_back(name_of(link.first));
    for (const Path& d : dirs_)
        if (d != "/" && parent_of(d) == dir) names.push_back(name_of(d));
    std::sort(names.begin(), names.end());
    return names;
}

bool SimFs::exists(const Path& path) {
    check_path(path);
    return entries_.count(path) != 0 || dirs_.count(path) != 0 || symlinks_.count(path) != 0;  // a name, as lstat sees it
}

FileFacts SimFs::facts(const Path& path) {
    check_path(path);
    FileFacts facts;
    if (dirs_.count(path)) {
        facts.is_directory = true;
        return facts;
    }
    const auto link = symlinks_.find(path);
    if (link != symlinks_.end()) {
        facts.is_symlink = true;
        facts.size = link->second.size();
        return facts;
    }
    const auto it = entries_.find(path);
    if (it == entries_.end()) throw Failure(AG4_NOT_FOUND, "'" + path + "' does not exist");
    const Node& node = nodes_.at(it->second);
    facts.size = node.data.size();
    facts.read_only = node.meta.read_only;
    facts.link_count =
        static_cast<uint32_t>(std::count_if(entries_.begin(), entries_.end(), [&](const auto& e) { return e.second == it->second; }));
    return facts;
}

Path SimFs::resolve(const Path& path) {
    check_path(path);
    Path current = path;
    for (int depth = 0; depth <= kMaxLinkDepth; ++depth) {
        const auto link = symlinks_.find(current);
        if (link == symlinks_.end()) {
            if (!entries_.count(current) && !dirs_.count(current)) throw Failure(AG4_NOT_FOUND, "'" + path + "' leads to nothing");
            return current;
        }
        current = link->second;
    }
    throw Failure(AG4_IO_ERROR, "too many levels of symbolic links: '" + path + "'");
}

void SimFs::copy_metadata(const Path& from, const Path& to, const MetadataOptions& options) {
    const Meta source = nodes_.at(lookup(from)).meta;
    Node& to_node = nodes_.at(lookup(to));
    Meta& target = to_node.meta;
    target.mode = source.mode;
    target.xattrs = source.xattrs;
    if (options.keep_modification_time) target.mtime = source.mtime;
    ++to_node.changes;
}

void SimFs::write(uint32_t node, uint64_t offset, std::span<const std::byte> bytes) {
    if (bytes.empty()) return;
    const uint64_t end = range_end(offset, bytes.size()).value("simulated write");
    if (end > kMaxSimFile) throw Failure(AG4_DISK_FULL, "the simulated disk is full");
    Node& n = nodes_.at(node);
    if (n.data.size() < end) n.data.resize(static_cast<size_t>(end));
    std::memcpy(n.data.data() + offset, bytes.data(), bytes.size());
    ++n.changes;
    Pending op;
    op.type = Pending::Type::Write;
    op.node = node;
    op.number = offset;
    op.bytes.assign(bytes.begin(), bytes.end());
    pending_.push_back(std::move(op));
}

void SimFs::truncate_node(uint32_t node, uint64_t size) {
    if (size > kMaxSimFile) throw Failure(AG4_DISK_FULL, "the simulated disk is full");
    nodes_.at(node).data.resize(static_cast<size_t>(size));
    ++nodes_.at(node).changes;
    Pending op;
    op.type = Pending::Type::Truncate;
    op.node = node;
    op.number = size;
    pending_.push_back(std::move(op));
}

void SimFs::sync_node(uint32_t node) {
    Node& n = nodes_.at(node);
    n.durable = n.data;  // every change of the data is journaled, so the data is exactly the durable data plus the pending operations
    std::erase_if(pending_, [node](const Pending& op) {
        return op.node == node && (op.type == Pending::Type::Write || op.type == Pending::Type::Truncate);
    });
}

std::string CrashVariant::describe() const {
    switch (kind) {
        case Kind::Prefix: return "prefix " + std::to_string(index);
        case Kind::OnlyData: return "only write " + std::to_string(index);
        case Kind::Torn: return "torn write " + std::to_string(index);
    }
    return {};
}

std::vector<CrashVariant> SimFs::crash_variants(CrashCoverage coverage) const {
    using K = CrashVariant::Kind;
    const size_t u = pending_.size();
    std::vector<size_t> writes;
    for (size_t i = 0; i < u; ++i)
        if (pending_[i].type == Pending::Type::Write) writes.push_back(i);

    std::vector<CrashVariant> out;
    std::set<CrashVariant> seen;
    const auto add = [&](K kind, size_t index) {
        if (seen.insert(CrashVariant{kind, index}).second) out.push_back(CrashVariant{kind, index});
    };
    if (coverage == CrashCoverage::Exhaustive) {
        for (size_t k = 0; k <= u; ++k) add(K::Prefix, k);
        for (const size_t j : writes) {
            add(K::OnlyData, j);
            add(K::Torn, j);
        }
    } else {
        add(K::Prefix, 0);
        if (u > 0) add(K::Prefix, u);
        if (u >= 2) add(K::Prefix, u / 2);
        if (!writes.empty()) {
            add(K::OnlyData, writes.back());
            add(K::Torn, writes.back());
            add(K::Torn, writes.front());
        }
    }
    return out;
}

void SimFs::crash(const CrashVariant& variant) {
    using K = CrashVariant::Kind;
    std::map<Path, uint32_t> entries = durable_entries_;
    std::map<uint32_t, std::vector<std::byte>> data;
    for (const auto& [id, node] : nodes_) data[id] = node.durable;

    const auto apply = [&](const Pending& op, bool torn) {
        if (op.type == Pending::Type::Write) {
            std::vector<std::byte>& d = data[op.node];
            const size_t length = torn ? op.bytes.size() / 2 : op.bytes.size();
            const size_t end = static_cast<size_t>(op.number) + length;
            if (d.size() < end) d.resize(end);
            if (length > 0) std::memcpy(d.data() + op.number, op.bytes.data(), length);
        } else if (op.type == Pending::Type::Truncate) {
            data[op.node].resize(static_cast<size_t>(op.number));
        } else {
            apply_dir_op(entries, op.a, op.b, op.node, op.type == Pending::Type::Create, op.type == Pending::Type::Remove);
        }
    };

    const size_t n = pending_.size();
    switch (variant.kind) {
        case K::Prefix:
            for (size_t i = 0; i < std::min(variant.index, n); ++i) apply(pending_[i], false);
            break;
        case K::OnlyData:
            if (variant.index < n && pending_[variant.index].type == Pending::Type::Write) apply(pending_[variant.index], false);
            break;
        case K::Torn:
            for (size_t i = 0; i < std::min(variant.index, n); ++i) apply(pending_[i], false);
            if (variant.index < n && pending_[variant.index].type == Pending::Type::Write) apply(pending_[variant.index], true);
            break;
    }
    for (auto& [id, node] : nodes_) {
        node.data = data[id];
        node.durable = node.data;
        ++node.changes;  // the files after the reboot are not the files before it
    }
    entries_ = entries;
    durable_entries_ = entries;
    pending_.clear();
}

}  // namespace ag4
