// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// zlib streams (RFC 1950: a two-byte header, DEFLATE data of RFC 1951, the Adler-32 of the output) as the compressed frames of ID3v2 use them.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace ag4 {

// The Adler-32 checksum of RFC 1950 (start value 1).
uint32_t adler32(std::span<const std::byte> data, uint32_t adler = 1) noexcept;

// The decompressed bytes.  Failure(InvalidStructure) for a header that is not zlib's (compression method 8, window up to 32 KiB, the check
// bits, no preset dictionary), a damaged DEFLATE stream or a wrong Adler-32; Failure(LimitExceeded) if the output would be larger than
// `limit` (the output size is computed first, nothing larger is allocated).  `before_allocation`, if given, is called with the output size
// after it is known to be within `limit` and before the output is allocated: the caller charges the memory there (what it throws goes out).
std::vector<std::byte> inflate_zlib(std::span<const std::byte> stream, uint64_t limit,
                                    const std::function<void(uint64_t)>& before_allocation = {});

}  // namespace ag4
