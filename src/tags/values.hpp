// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The bytes of a value that the model keeps as a range (concept 5.2): read from the file, the unsynchronisation of ID3v2 undone, a zlib
// stream decompressed or a base64 text decoded, and the value cut out of the decoded data (model/tags.hpp: Item::payload, transform,
// value_offset, value_size).

#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/tags.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ag4 {

struct StoredValue {
    ByteRange payload;
    uint8_t transform = kTransformNone;
    uint64_t value_offset = 0;   // with kTransformZlib or kTransformBase64: where the value begins in the decoded data
    uint64_t value_size = 0;     // the size of the value (0: as long as the data are)
};

// Failure(LimitExceeded) if the stored bytes exceed limits.max_tag_size, the decompressed data limits.max_decompressed_per_tag or the
// value `max_value`; Failure(InvalidStructure) for a damaged zlib stream, a text that is not strict base64 (kTransformBase64) or a value
// outside the decoded data; Failure(Truncated) if the range is not in the source.
std::vector<std::byte> read_value(const ByteSource& src, const StoredValue& v, const Limits& limits, uint64_t max_value);

}  // namespace ag4
