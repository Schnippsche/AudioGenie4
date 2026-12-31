// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/identity.hpp"

#include "abi/guard.hpp"
#include "io/file_source.hpp"

#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <vector>

namespace ag4 {

SampleRanges sample_ranges(uint64_t size) noexcept {
    SampleRanges r{};
    r.head_length = std::min(size, kSampleBytes);
    r.tail_length = std::min(size - r.head_length, kSampleBytes);
    r.tail_offset = size - r.tail_length;
    return r;
}

uint64_t content_sample(std::span<const std::byte> head, std::span<const std::byte> tail) noexcept {
    XXH3_state_t state;
    XXH3_64bits_reset(&state);
    XXH3_64bits_update(&state, head.data(), head.size());
    XXH3_64bits_update(&state, tail.data(), tail.size());
    return XXH3_64bits_digest(&state);
}

uint64_t read_content_sample(const ByteSource& src) {
    const SampleRanges r = sample_ranges(src.size());
    // One buffer for the head and then the tail, neither zero-filled nor on the heap: this runs once per ag4_open.
    alignas(64) std::byte buffer[kSampleBytes];
    XXH3_state_t state;
    XXH3_64bits_reset(&state);
    read_exact(src, 0, std::span<std::byte>(buffer, static_cast<size_t>(r.head_length)));
    XXH3_64bits_update(&state, buffer, static_cast<size_t>(r.head_length));
    read_exact(src, r.tail_offset, std::span<std::byte>(buffer, static_cast<size_t>(r.tail_length)));
    XXH3_64bits_update(&state, buffer, static_cast<size_t>(r.tail_length));
    return XXH3_64bits_digest(&state);
}

std::string identity_difference(const Identity& recorded, const Identity& current) {
    const FileStat& a = recorded.stat;
    const FileStat& b = current.stat;
    if (a.volume != b.volume || a.id_low != b.id_low || a.id_high != b.id_high) return "file identity";
    if (a.size != b.size) return "size";
    if (a.change_time != b.change_time) return "change time";
    if (a.modification_time != b.modification_time) return "modification time";
    if (recorded.sample != current.sample) return "content";
    return {};
}

Identity record_identity(const FileSource& src) {
    return record_identity(src, src.stat());
}

Identity record_identity(const ByteSource& src, const FileStat& stat) {
    Identity id;
    id.stat = stat;
    id.sample = read_content_sample(src);
    return id;
}

void verify_identity(const FileSource& reopened, const Identity& recorded) {
    verify_identity(reopened, reopened.stat(), recorded);
}

void verify_identity(const ByteSource& reopened, const FileStat& stat, const Identity& recorded) {
    Identity current;
    current.stat = stat;
    current.sample = recorded.sample;  // not read yet: only the stat parts are compared first
    std::string part = identity_difference(recorded, current);
    if (part.empty()) {
        current.sample = read_content_sample(reopened);
        part = identity_difference(recorded, current);
    }
    if (!part.empty()) throw Failure(AG4_FILE_CHANGED, "the file changed since it was analyzed: " + part);
}

}  // namespace ag4
