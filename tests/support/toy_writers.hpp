// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Small writers on the Vfs interface, with switches that make them wrong.  They prove that the fault and crash sweeps find the bugs
// they are meant to find, and they are the template for the checks of the real executor (M3).

#include "abi/guard.hpp"
#include "io/artifacts.hpp"
#include "io/source.hpp"
#include "io/vfs.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace testsupport {

struct RebuildOptions {
    bool sync_temp = true;            // sync the new file before it replaces the original (concept 6.3, step 4)
    bool cleanup_on_failure = true;   // remove the temp file if something fails
    bool use_backup = false;          // replace with a backup name, like ReplaceFileW
};

inline void toy_rebuild(ag4::Vfs& vfs, const ag4::Path& path, std::span<const std::byte> bytes, RebuildOptions o = {}) {
    const size_t slash = path.rfind('/');
    const ag4::Path dir = slash == 0 ? ag4::Path("/") : path.substr(0, slash);
    const std::string name = path.substr(slash + 1);
    // The real names (concept 6.5) with a fixed token: the sweeps stay deterministic.
    const std::string token = "0000000000000001";
    const std::string base = dir == "/" ? "/" : dir + "/";
    const ag4::Path tmp = base + ag4::artifact_name(name, ag4::ArtifactKind::Temp, token);
    const ag4::Path bak = o.use_backup ? base + ag4::artifact_name(name, ag4::ArtifactKind::Backup, token) : ag4::Path();

    std::unique_ptr<ag4::WritableFile> f = vfs.create_exclusive(tmp);
    try {
        const size_t half = bytes.size() / 2;
        f->write_at(0, bytes.first(half));
        f->write_at(half, bytes.subspan(half));
        if (o.sync_temp) f->sync();
        std::vector<std::byte> back(bytes.size());
        if (f->read_at(0, back) != back.size() || !std::equal(back.begin(), back.end(), bytes.begin()))
            throw ag4::Failure(AG4_VERIFICATION_FAILED, "the new file does not match");
    } catch (...) {
        if (o.cleanup_on_failure) {
            try {
                f.reset();
                vfs.remove(tmp);
            } catch (...) {
            }
        }
        throw;
    }
    f.reset();
    try {
        vfs.replace(path, tmp, bak);
    } catch (const ag4::Failure& failure) {
        if (failure.status() == AG4_REPLACE_INCOMPLETE && o.use_backup) vfs.rename_new(bak, path);  // the original name must not stay empty
        if (o.cleanup_on_failure) {
            try {
                vfs.remove(tmp);
            } catch (...) {
            }
        }
        throw;
    }
    vfs.sync_directory(dir);
}

struct InPlaceOptions {
    bool restore_on_failure = true;
    size_t overrun = 0;  // a bug: write this many bytes behind the region
};

inline void toy_inplace(ag4::Vfs& vfs, const ag4::Path& path, uint64_t begin, std::span<const std::byte> bytes, InPlaceOptions o = {}) {
    auto f = vfs.open_readwrite(path);
    std::vector<std::byte> saved(bytes.size());
    ag4::read_exact(*f, begin, saved);
    try {
        std::vector<std::byte> payload(bytes.begin(), bytes.end());
        payload.resize(payload.size() + o.overrun, std::byte{0xEE});
        const size_t half = bytes.size() / 2;
        const std::span<const std::byte> all(payload);
        f->write_at(begin + half, all.subspan(half));  // the second part first, the first part (with the "header") last
        f->write_at(begin, all.first(half));
        f->sync();
        std::vector<std::byte> back(bytes.size());
        ag4::read_exact(*f, begin, back);
        if (!std::equal(back.begin(), back.end(), bytes.begin())) throw ag4::Failure(AG4_VERIFICATION_FAILED, "read-back mismatch");
    } catch (...) {
        if (o.restore_on_failure) {
            try {
                f->write_at(begin, saved);
                f->sync();
            } catch (...) {
            }
        }
        throw;
    }
}

// The recovery of the next start: the real one (concept 6.5).
inline void toy_recover(ag4::Vfs& vfs, const ag4::Path& dir) {
    ag4::recover_directory(vfs, dir);
}

}  // namespace testsupport
