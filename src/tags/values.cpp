// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/values.hpp"

#include "abi/guard.hpp"
#include "formats/ogg_page.hpp"
#include "tags/id3v2.hpp"
#include "tags/inflate.hpp"
#include "text/base64.hpp"

#include <algorithm>
#include <optional>
#include <string>

namespace ag4 {

static_assert(static_cast<int>(kTransformUnsync) == AG4_TRANSFORM_UNSYNC && static_cast<int>(kTransformZlib) == AG4_TRANSFORM_ZLIB &&
              static_cast<int>(kTransformBase64) == AG4_TRANSFORM_BASE64 && static_cast<int>(kTransformOggPages) == AG4_TRANSFORM_OGG_PAGES);

std::vector<std::byte> read_value(const ByteSource& src, const StoredValue& v, const Limits& limits, uint64_t max_value) {
    const bool decoded = (v.transform & (kTransformZlib | kTransformBase64)) != 0;   // the value is cut out of the decoded data
    const bool paged = (v.transform & kTransformOggPages) != 0;   // the range holds page headers: the value is smaller than the range
    if (!decoded && !paged) require_within(v.value_size ? v.value_size : v.payload.length, max_value, "the value");
    else if (v.value_size) require_within(v.value_size, max_value, "the value");
    // read_bounded, not read_held: this is the getter of a value after the open, no analysis, so there is no analysis budget to hold it on; its
    // limit is the caller's max_value (checked above) and, for the raw bytes, limits.max_tag_size (plan 2026-10-23-memory-peak, Task 4 step 2).
    std::vector<std::byte> bytes;
    if (paged) {
        // M2.6g: the hull of the value's bytes over several Ogg pages; the page headers (and other streams' pages) between them are taken out
        require_within(v.payload.length, limits.max_tag_size, "the value");
        bytes = read_ogg_stream_bytes(src, v.payload.offset, v.payload.end(), limits.max_scan_without_structure);
        if (!decoded) require_within(v.value_size ? v.value_size : bytes.size(), max_value, "the value");
    } else {
        bytes = read_bounded(src, v.payload.offset, v.payload.length, "the value", limits.max_tag_size).data;
    }
    if (v.transform & kTransformUnsync) bytes = resynchronise(bytes).bytes;
    if (!decoded) return bytes;
    std::vector<std::byte> plain;
    if (v.transform & kTransformZlib) {
        plain = inflate_zlib(bytes, limits.max_decompressed_per_tag);
    } else {
        // base64 (a picture in a Vorbis comment field): the analysis checked it, the file may have changed since (AG4_FILE_CHANGED is the
        // caller's), so a text that is no longer strict base64 is a structure error
        std::optional<std::vector<std::byte>> d = base64_decode(bytes);
        if (!d) throw Failure(AG4_INVALID_STRUCTURE, "the value is not base64 (RFC 4648 section 4)");
        plain = std::move(*d);
    }
    const uint64_t size = v.value_size ? v.value_size : plain.size() - std::min<uint64_t>(v.value_offset, plain.size());
    if (v.value_offset > plain.size() || size > plain.size() - v.value_offset)
        throw Failure(AG4_INVALID_STRUCTURE, "the value lies outside the decoded data");
    require_within(size, max_value, "the value");
    return std::vector<std::byte>(plain.begin() + static_cast<std::ptrdiff_t>(v.value_offset),
                                  plain.begin() + static_cast<std::ptrdiff_t>(v.value_offset + size));
}

}  // namespace ag4
