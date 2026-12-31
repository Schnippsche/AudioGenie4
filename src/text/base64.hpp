// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Base64 (RFC 4648 section 4, the standard alphabet A-Z a-z 0-9 + /, the pad character "="), decoding only: the pictures that Vorbis comments
// carry as text (METADATA_BLOCK_PICTURE, the old COVERART; M2.6b deviation 4).  The decoder is strict, as RFC 4648 3.3 asks unless the referring
// specification says otherwise, and as the Xiph wiki says for METADATA_BLOCK_PICTURE ("line feeds are not allowed and padding characters ('=')
// are required"): every character outside the alphabet refuses the input (whitespace and line breaks included), the length must be a multiple
// of 4, "=" may stand only as the last one or two characters of the last quantum, and the pad bits in front of the padding must be zero
// (RFC 4648 3.5: the canonical encoding).  An empty input decodes to nothing.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

// The size of the decoded data, or nullopt if `text` is not strict base64 (the rules above).  Does not allocate.
std::optional<uint64_t> base64_decoded_size(std::span<const std::byte> text) noexcept;

// The decoded data, or nullopt if `text` is not strict base64.
std::optional<std::vector<std::byte>> base64_decode(std::span<const std::byte> text);

// The base64 text of the bytes (RFC 4648 4: the standard alphabet, with pad characters, no line breaks).
std::string base64_encode(std::span<const std::byte> bytes);

}  // namespace ag4
