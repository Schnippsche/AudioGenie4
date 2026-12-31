// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "io/file_source.hpp"
#include "io/identity.hpp"
#include "support/matrix.hpp"

#include <chrono>
#include <string>
#include <thread>

using namespace testsupport;

namespace {

std::string change_of(const ag4::FileSource& src, const ag4::Identity& recorded) {
    try {
        ag4::verify_identity(src, recorded);
    } catch (const ag4::Failure& f) {
        REQUIRE(f.status() == AG4_FILE_CHANGED);
        const std::string text = f.what();
        return text.substr(text.rfind(": ") + 2);
    }
    return {};
}

// File systems have time resolutions from 100 ns (NTFS) to 2 s (FAT); the content sample is the net below that.
void settle(const Root& root) {
    const std::string name = fs_name(root.path);
    const bool coarse = name == "FAT32" || name == "exFAT" || name == "vfat" || name == "exfat";
    std::this_thread::sleep_for(std::chrono::milliseconds(coarse ? 2100 : 60));
}

}  // namespace

TEST_CASE("change detection on every file system of the matrix", "[fs]") {
    for (const Root& root : matrix_roots()) {
        DYNAMIC_SECTION(label_of(root)) {
            ScopedDir dir(root);
            const fs::path file = dir.path() / "id.bin";
            write_file(file, pattern(50000));
            ag4::Identity recorded;
            {
                const auto src = ag4::FileSource::open(utf8(file));
                recorded = ag4::record_identity(*src);
            }
            {
                const auto again = ag4::FileSource::open(utf8(file));
                CHECK(change_of(*again, recorded).empty());  // unchanged
            }

            settle(root);
            append_file(file, pattern(1));
            {
                const auto src = ag4::FileSource::open(utf8(file));
                CHECK(change_of(*src, recorded) == "size");
            }

            // same size, other bytes, modification time restored: the change time (where the file system has one) or the content sample finds it
            write_file(file, pattern(50000));
            ag4::Identity second;
            {
                const auto src = ag4::FileSource::open(utf8(file));
                second = ag4::record_identity(*src);
            }
            const auto original_time = fs::last_write_time(file);
            settle(root);
            write_file(file, pattern(50000, 2));
            try {
                fs::last_write_time(file, original_time);
            } catch (const fs::filesystem_error& e) {
                note_finding(label_of(root) + ": the modification time cannot be set (" + e.code().message() + ")");
            }
            {
                const auto src = ag4::FileSource::open(utf8(file));
                const std::string part = change_of(*src, second);
                INFO("detected as: " << part);
                // FAT on macOS ("msdos") derives the file id from the first cluster, and rewriting a file allocates new clusters: the change shows
                // as a different file id, which is a detection too (and an earlier one).  Everywhere else the id stays and the times or the sample find it.
                const bool id_follows_clusters = fs_name(root.path) == "msdos";
                CHECK((part == "change time" || part == "content" || part == "modification time" || (id_follows_clusters && part == "file identity")));
                if (part == "file identity") note_finding(label_of(root) + ": rewriting a file changes its file id (it follows the first cluster)");
                CHECK_FALSE(part.empty());  // never undetected
            }

            // a replaced file is a different file
            const fs::path other = dir.path() / "other.bin";
            write_file(other, pattern(50000, 2));
            ag4::Identity third;
            {
                const auto src = ag4::FileSource::open(utf8(file));
                third = ag4::record_identity(*src);
            }
            settle(root);
            write_file(other, pattern(50000, 2));
            fs::rename(other, file);
            {
                const auto src = ag4::FileSource::open(utf8(file));
                const std::string part = change_of(*src, third);
                INFO("detected as: " << part);
                CHECK_FALSE(part.empty());  // a different file id, or at least a different time
            }
        }
    }
}
