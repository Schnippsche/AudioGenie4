// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The audio digest (concept 8): the hash of the exact audio ranges of a handle, read again from the file in blocks.

#include "core/enums.hpp"
#include "model/model.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

struct ag4_file;

namespace ag4 {

class ByteSource;
class CallContext;

inline constexpr int32_t kDigestScheme = 1;

// The hash of `ranges` of `src`, read in blocks of `block_size` with context.progress(done, total) after every block (Failure(Cancelled)).
std::vector<std::byte> hash_ranges(const ByteSource& src, const std::vector<ByteRange>& ranges, DigestAlgorithm algorithm, uint64_t block_size,
                                   CallContext& context);

// The digest of a handle: the exact audio ranges (computed once if the analysis did not walk the frames), the file reopened and its identity
// checked before and after reading (Failure(FileChanged)).
std::vector<std::byte> audio_digest(const ag4_file& file, DigestAlgorithm algorithm, CallContext& context);

}  // namespace ag4
