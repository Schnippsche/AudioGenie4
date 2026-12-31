// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The behavior that every Vfs must have.  Run on SimFs here and on the real backends in M1.7.  `dir` is an existing, empty directory.

#include "abi/guard.hpp"
#include "catch2/catch_amalgamated.hpp"
#include "io/vfs.hpp"
#include "support/tempdir.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

namespace conformance {

template <class F>
ag4_status status_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x.status();
    }
    return AG4_OK;
}

// Two spellings of one path: separators and, on Windows, the case of letters do not matter.
inline bool same_path(std::string a, std::string b) {
    for (std::string* s : {&a, &b}) {
        std::replace(s->begin(), s->end(), '\\', '/');
#ifdef _WIN32
        std::transform(s->begin(), s->end(), s->begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
    }
    return a == b;
}

inline bool all_zero(const std::vector<std::byte>& v) {
    return std::all_of(v.begin(), v.end(), [](std::byte b) { return b == std::byte{0}; });
}

inline void run_vfs_conformance(ag4::Vfs& vfs, const ag4::Path& dir) {
    using ag4::Path;
    const Path a = dir + "/a.bin";
    const Path b = dir + "/b.bin";
    const Path c = dir + "/c.bin";
    const Path missing = dir + "/missing.bin";
    const auto data = testsupport::pattern(100);

    // create, write, read, size, gaps, truncate, sync
    {
        auto f = vfs.create_exclusive(a);
        CHECK(f->size() == 0);
        f->write_at(0, data);
        CHECK(f->size() == 100);
        std::vector<std::byte> back(100);
        CHECK(f->read_at(0, back) == 100);
        CHECK(back == data);
        f->write_at(150, std::span<const std::byte>(data).first(10));  // leaves a gap of 50 bytes
        CHECK(f->size() == 160);
        std::vector<std::byte> gap(50);
        CHECK(f->read_at(100, gap) == 50);
        CHECK(all_zero(gap));
        f->truncate(20);
        CHECK(f->size() == 20);
        f->truncate(30);  // extends with zeros
        CHECK(f->size() == 30);
        std::vector<std::byte> tail(10);
        CHECK(f->read_at(20, tail) == 10);
        CHECK(all_zero(tail));
        CHECK(f->read_at(30, tail) == 0);
        f->sync();
        CHECK(f->size() == 30);
    }
    CHECK(vfs.exists(a));
    CHECK_FALSE(vfs.exists(missing));

    // exclusive creation, missing things
    CHECK(status_of([&] { (void)vfs.create_exclusive(a); }) == AG4_IO_ERROR);
    CHECK(status_of([&] { (void)vfs.open_readwrite(missing); }) == AG4_NOT_FOUND);
    CHECK(status_of([&] { (void)vfs.open_read(missing); }) == AG4_NOT_FOUND);
    CHECK(status_of([&] { vfs.remove(missing); }) == AG4_NOT_FOUND);
    CHECK(status_of([&] { (void)vfs.list(dir + "/no-such-dir"); }) == AG4_NOT_FOUND);
    CHECK(status_of([&] { (void)vfs.create_exclusive(dir + "/no-such-dir/x.bin"); }) == AG4_NOT_FOUND);

    // open_read: the size is fixed when the source is opened
    {
        auto reader = vfs.open_read(a);
        CHECK(reader->size() == 30);
        auto writer = vfs.open_readwrite(a);
        const std::vector<std::byte> other(4, std::byte{0xFF});
        writer->write_at(0, other);
        writer->write_at(100, other);  // extends the file
        CHECK(reader->size() == 30);
        writer->truncate(30);
    }

    // rename_new
    vfs.rename_new(a, b);
    CHECK_FALSE(vfs.exists(a));
    CHECK(vfs.exists(b));
    {
        auto f = vfs.create_exclusive(a);
        f->write_at(0, std::span<const std::byte>(data).first(5));
    }
    CHECK(status_of([&] { vfs.rename_new(a, b); }) == AG4_IO_ERROR);  // the target exists
    CHECK(vfs.exists(a));
    CHECK(status_of([&] { vfs.rename_new(missing, c); }) == AG4_NOT_FOUND);

    // replace without a backup: a atomically takes the place of b
    vfs.replace(b, a, Path());
    CHECK_FALSE(vfs.exists(a));
    {
        auto f = vfs.open_read(b);
        CHECK(f->size() == 5);
    }
    CHECK(status_of([&] { vfs.replace(missing, b, Path()); }) == AG4_NOT_FOUND);

    // replace with a backup: the backup name is gone afterwards
    {
        auto f = vfs.create_exclusive(a);
        f->write_at(0, std::span<const std::byte>(data).first(7));
    }
    vfs.replace(b, a, c);
    CHECK_FALSE(vfs.exists(a));
    CHECK_FALSE(vfs.exists(c));
    {
        auto f = vfs.open_read(b);
        CHECK(f->size() == 7);
    }

    // list: sorted names of the direct children
    {
        auto f = vfs.create_exclusive(dir + "/a-second.bin");
    }
    CHECK(vfs.list(dir) == std::vector<std::string>({"a-second.bin", "b.bin"}));

    // remove, sync_directory
    vfs.remove(dir + "/a-second.bin");
    vfs.sync_directory(dir);
    CHECK(vfs.list(dir) == std::vector<std::string>({"b.bin"}));
    vfs.remove(b);
    CHECK(vfs.list(dir).empty());
}

// The behavior of facts, resolve, copy_metadata and take_diagnostics that every Vfs must have.  Nothing here depends on owner or ACL.
inline void run_vfs_metadata_conformance(ag4::Vfs& vfs, const ag4::Path& dir) {
    using ag4::Path;
    const Path a = dir + "/m_a.bin";
    const Path b = dir + "/m_b.bin";
    const Path missing = dir + "/m_missing.bin";
    {
        auto f = vfs.create_exclusive(a);
        f->write_at(0, testsupport::pattern(100));
    }
    {
        auto f = vfs.create_exclusive(b);
        f->write_at(0, testsupport::pattern(10, 2));
    }

    const ag4::FileFacts facts = vfs.facts(a);
    CHECK(facts.size == 100);
    CHECK(facts.link_count == 1);
    CHECK_FALSE(facts.is_symlink);
    CHECK_FALSE(facts.is_directory);
    CHECK_FALSE(facts.read_only);
    CHECK(vfs.facts(dir).is_directory);
    CHECK(status_of([&] { (void)vfs.facts(missing); }) == AG4_NOT_FOUND);

    // A plain file resolves to its canonical path: absolute, the same file name, and resolving that again changes nothing.  Not "equal to the
    // path that was given": the canonical path of a Windows path with a short 8.3 name is the long one (the CI runner's %TEMP% is C:\Users\RUNNER~1).
    const ag4::Path resolved = vfs.resolve(a);
    CHECK(same_path(vfs.resolve(resolved), resolved));
    CHECK(same_path(resolved.substr(resolved.rfind('/') + 1), "m_a.bin"));
    CHECK(status_of([&] { (void)vfs.resolve(missing); }) == AG4_NOT_FOUND);

    CHECK(status_of([&] { vfs.copy_metadata(a, b, {}); }) == AG4_OK);
    CHECK(status_of([&] { vfs.copy_metadata(missing, b, {}); }) == AG4_NOT_FOUND);
    CHECK(status_of([&] { vfs.copy_metadata(a, missing, {}); }) == AG4_NOT_FOUND);
    (void)vfs.take_diagnostics();  // callable, and it empties the list
    CHECK(vfs.take_diagnostics().empty());

    vfs.remove(a);
    vfs.remove(b);
}

}  // namespace conformance
