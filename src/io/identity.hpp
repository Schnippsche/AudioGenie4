// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The identity of a file (concept 4.4): recorded at the analysis, checked before every reopen.

#include "io/source.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace ag4 {

// Values of the open file, taken from the handle (not from the path).  Times are in the unit of the platform and only compared for
// equality: Windows FILETIME ticks (100 ns since 1601), POSIX nanoseconds since 1970.
struct FileStat {
    uint64_t volume = 0;  // Windows: volume serial number; POSIX: st_dev
    uint64_t id_low = 0;  // Windows: low half of the 128-bit file id; POSIX: st_ino
    uint64_t id_high = 0; // Windows: high half; POSIX: 0
    uint64_t size = 0;
    int64_t change_time = 0;        // cannot be set by applications
    int64_t modification_time = 0;
    uint32_t link_count = 0;        // not part of the comparison; the hard link rule of concept 6.6 uses it
    friend bool operator==(const FileStat&, const FileStat&) = default;
};

struct Identity {
    FileStat stat;
    uint64_t sample = 0;  // content sample, see content_sample()
    friend bool operator==(const Identity&, const Identity&) = default;
};

inline constexpr uint64_t kSampleBytes = 16384;

// The bytes that the content sample covers: the first and the last kSampleBytes (the whole file if it is up to twice that).
struct SampleRanges {
    uint64_t head_length;
    uint64_t tail_offset;
    uint64_t tail_length;
};
SampleRanges sample_ranges(uint64_t size) noexcept;

// The sample is XXH3 (64 bit, xxHash 0.8.3) of those bytes, the head followed by the tail: a fast hash for change detection, not for security (FNV-1a, which
// the first version used, is serial and took a quarter of the time of ag4_open for the 32 KiB).
// The sample from bytes the analysis already holds (no extra read) ...
uint64_t content_sample(std::span<const std::byte> head, std::span<const std::byte> tail) noexcept;
// ... or read from the source (at most two reads).
uint64_t read_content_sample(const ByteSource& src);

// "" if both are equal, otherwise the first differing part: "file identity", "size", "change time", "modification time", "content".
std::string identity_difference(const Identity& recorded, const Identity& current);

class FileSource;

// The identity of an open file: its stat values plus the content sample (two reads at most).
Identity record_identity(const FileSource& src);
// The same for any source and the stat values of its open handle (ByteSource::opened_stat; the files of a Vfs).
Identity record_identity(const ByteSource& src, const FileStat& stat);

// Compares a reopened file against the recorded identity; Failure(FileChanged, "the file changed since it was analyzed: <part>").
// The content sample is read only when all stat parts are equal.
void verify_identity(const FileSource& reopened, const Identity& recorded);
// The same for any source and the stat values of its open handle (ByteSource::opened_stat; the files of a Vfs).
void verify_identity(const ByteSource& reopened, const FileStat& stat, const Identity& recorded);

}  // namespace ag4
