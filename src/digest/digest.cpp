// SPDX-License-Identifier: LGPL-2.1-or-later
#include "digest/digest.hpp"

#include "abi/guard.hpp"
#include "digest/hashes.hpp"
#include "io/source.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/file.hpp"

#include <algorithm>

namespace ag4 {

std::vector<std::byte> hash_ranges(const ByteSource& src, const std::vector<ByteRange>& ranges, DigestAlgorithm algorithm, uint64_t block_size,
                                   CallContext& context) {
    const std::unique_ptr<Hasher> hasher = make_hasher(algorithm);
    uint64_t total = 0;
    for (const ByteRange& r : ranges) total += r.length;
    std::vector<std::byte> block(static_cast<size_t>(std::max<uint64_t>(block_size, 1)));
    uint64_t done = 0;
    context.progress(0, static_cast<int64_t>(total));
    for (const ByteRange& r : ranges) {
        for (uint64_t at = 0; at < r.length;) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(block.size(), r.length - at));
            read_exact(src, r.offset + at, std::span<std::byte>(block.data(), n));
            hasher->update(std::span<const std::byte>(block.data(), n));
            at += n;
            done += n;
            context.progress(static_cast<int64_t>(done), static_cast<int64_t>(total));
        }
    }
    return hasher->finish();
}

std::vector<std::byte> audio_digest(const ag4_file& file, DigestAlgorithm algorithm, CallContext& context) {
    const AudioRanges& ranges = exact_audio_ranges(file);
    const std::unique_ptr<ByteSource> src = reopen(file);   // the identity before reading
    const uint64_t block = static_cast<uint64_t>(file.config.get_int(AG4_OPT_COPY_BLOCK_SIZE));
    std::vector<std::byte> digest = hash_ranges(*src, ranges.ranges, algorithm, block, context);
    (void)reopen(file);   // and after: a file that changed while it was read gives FileChanged, not a wrong digest
    return digest;
}

}  // namespace ag4
