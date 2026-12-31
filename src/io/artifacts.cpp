// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/artifacts.hpp"

#include "abi/guard.hpp"

#include <algorithm>
#include <atomic>
#include <map>
#include <random>

namespace ag4 {
namespace {

constexpr std::string_view kMarker = ".ag4-";
constexpr size_t kMaxTokenLength = 32;
constexpr int kTempAttempts = 16;

bool is_hex_token(std::string_view token) {
    return !token.empty() && token.size() <= kMaxTokenLength && token.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::string join(const Path& directory, const std::string& name) {
    return directory == "/" ? "/" + name : directory + "/" + name;
}

bool ends_with(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

}  // namespace

std::string artifact_name(const std::string& original, ArtifactKind kind, std::string_view token) {
    std::string name = ".";
    name += original;
    name += kMarker;
    name += token;
    name += kind == ArtifactKind::Temp ? ".tmp" : ".bak";
    return name;
}

std::optional<Artifact> parse_artifact(std::string_view file_name) {
    if (file_name.size() < 2 || file_name[0] != '.') return std::nullopt;
    ArtifactKind kind;
    if (ends_with(file_name, ".tmp"))
        kind = ArtifactKind::Temp;
    else if (ends_with(file_name, ".bak"))
        kind = ArtifactKind::Backup;
    else
        return std::nullopt;
    const std::string_view body = file_name.substr(0, file_name.size() - 4);
    const size_t marker = body.rfind(kMarker);
    if (marker == std::string_view::npos || marker < 2) return std::nullopt;  // the original between the leading '.' and the marker is not empty
    const std::string_view token = body.substr(marker + kMarker.size());
    if (!is_hex_token(token)) return std::nullopt;
    return Artifact{std::string(body.substr(1, marker - 1)), kind, std::string(token)};
}

TokenGenerator random_tokens() {
    // One generator per source, seeded from the system; the counter makes two sources created at the same moment differ.
    static std::atomic<uint64_t> counter{0};
    auto engine = std::make_shared<std::mt19937_64>(std::random_device{}() ^ (static_cast<uint64_t>(std::random_device{}()) << 32) ^ counter++);
    return [engine] {
        static constexpr char kDigits[] = "0123456789abcdef";
        const uint64_t value = (*engine)();
        std::string token(16, '0');
        for (int i = 0; i < 16; ++i) token[static_cast<size_t>(i)] = kDigits[(value >> (4 * i)) & 0xF];
        return token;
    };
}

TempFile create_temp(Vfs& vfs, const Path& directory, const std::string& original_name, const TokenGenerator& tokens) {
    for (int attempt = 0; attempt < kTempAttempts; ++attempt) {
        const Path path = join(directory, artifact_name(original_name, ArtifactKind::Temp, tokens()));
        try {
            return TempFile{path, vfs.create_exclusive(path)};
        } catch (const Failure& failure) {
            switch (failure.status()) {
                case AG4_ACCESS_DENIED:
                case AG4_READ_ONLY_FILE:
                    throw Failure(AG4_DIRECTORY_NOT_WRITABLE, "cannot create a temporary file in '" + directory + "': " + failure.what());
                case AG4_IO_ERROR:
                    if (vfs.exists(path)) continue;  // a collision: try another token
                    throw;
                default: throw;
            }
        }
    }
    throw Failure(AG4_IO_ERROR, "no free temporary name for '" + original_name + "' in '" + directory + "'");
}

bool default_intact(Vfs& vfs, const Path& path) {
    try {
        return vfs.open_read(path)->size() > 0;
    } catch (const Failure&) {
        return false;
    }
}

RecoverReport recover_directory(Vfs& vfs, const Path& directory, const IntactCheck& intact) {
    RecoverReport report;
    struct Group {
        std::vector<std::string> temps;    // file names
        std::vector<std::string> backups;
    };
    std::map<std::string, Group> groups;  // by original name, sorted: the result is deterministic
    for (const std::string& name : vfs.list(directory)) {
        const std::optional<Artifact> artifact = parse_artifact(name);
        if (!artifact) continue;
        Group& group = groups[artifact->original];
        (artifact->kind == ArtifactKind::Temp ? group.temps : group.backups).push_back(name);
    }

    const auto keep = [&](const std::string& name, const std::string& reason) { report.kept.push_back(name + ": " + reason); };
    const auto remove_all = [&](const std::vector<std::string>& files) {
        for (const std::string& file : files) {
            try {
                vfs.remove(join(directory, file));
                report.removed.push_back(file);
            } catch (const Failure& failure) {
                keep(file, std::string("cannot be removed: ") + failure.what());
            }
        }
    };
    const auto keep_all = [&](const std::vector<std::string>& files, const std::string& reason) {
        for (const std::string& file : files) keep(file, reason);
    };

    for (auto& [original, group] : groups) {
        try {
            const Path original_path = join(directory, original);
            bool original_there = vfs.exists(original_path);

            // 1. The original is missing: a single intact backup is the original.
            if (!original_there && !group.backups.empty()) {
                if (group.backups.size() > 1) {
                    keep_all(group.backups, "several backups of '" + original + "', which one is the original is not known");
                    group.backups.clear();
                } else if (!intact(vfs, join(directory, group.backups[0]))) {
                    keep(group.backups[0], "the backup is not intact");
                    group.backups.clear();
                } else {
                    vfs.rename_new(join(directory, group.backups[0]), original_path);
                    report.restored.push_back(group.backups[0] + " -> " + original);
                    group.backups.clear();
                    original_there = true;
                }
            }

            // 2. and 3. The original is there: its leftovers go only if it is intact.
            if (original_there) {
                if (intact(vfs, original_path)) {
                    remove_all(group.temps);
                    remove_all(group.backups);
                } else {
                    const std::string reason = "the original '" + original + "' is not intact, this file may hold the only good copy";
                    keep_all(group.temps, reason);
                    keep_all(group.backups, reason);
                }
                continue;
            }

            // 4. No original and nothing to restore it from.
            keep_all(group.temps, "there is no original '" + original + "', this file may be the only copy");
            keep_all(group.backups, "there is no original '" + original + "'");
        } catch (const Failure& failure) {
            // A failure of the file system for this group: keep what is left of it, go on with the next group.
            const std::string reason = std::string("not handled: ") + failure.what();
            for (const std::string& file : group.temps) keep(file, reason);
            for (const std::string& file : group.backups) keep(file, reason);
        }
    }
    return report;
}

}  // namespace ag4
