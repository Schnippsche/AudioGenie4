// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The ID3v2 tag (id3.org: ID3v2.2, ID3v2.3.0, ID3v2.4.0 structure): the header, the extended header, the unsynchronisation of the whole tag
// (v2.2/v2.3), the footer (v2.4) and the walk over the frame headers.  parse_id3v2 splits a tag into its frames; the frames are decoded into
// items by the frame decoders (id3v2_frames).

#include "core/budget.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

// Whether the frame holds an encoding and text values: the T frames, the list of involved people of ID3v2.3 (IPLS, 4.4), and the frames iTunes writes in
// the same form: GRP1 (grouping), MVNM (movement name), MVIN (movement number).  `id` may be the three letters of an ID3v2.2 frame.
inline bool id3v2_is_text_frame(std::string_view id) {
    if (!id.empty() && id[0] == 'T') return true;
    for (const std::string_view k : {"IPLS", "IPL", "GRP1", "GP1", "MVNM", "MVN", "MVIN", "MVI"})
        if (id == k) return true;
    return false;
}

// Unsynchronisation undone (FF 00 -> FF).  removed_after holds, in increasing order, the positions k in `bytes` behind which a zero byte
// was dropped; position k of `bytes` is at k + (the number of entries below k) in the input.
struct Resynchronised {
    std::vector<std::byte> bytes;
    std::vector<uint64_t> removed_after;
};
Resynchronised resynchronise(std::span<const std::byte> unsynchronised);
// The memory resynchronise(unsynchronised) takes: the bytes (reserved at the size of the input) and 8 bytes per dropped zero.
uint64_t resynchronised_cost(std::span<const std::byte> unsynchronised);
uint64_t unsynchronised_position(const std::vector<uint64_t>& removed_after, uint64_t k);

struct Id3v2Frame {
    std::string id;                    // 4 characters (3 for v2.2, and for v2.2 IDs padded with a zero byte in a v2.3 tag)
    ByteRange raw;                     // the frame in the file: header, additional header fields, data
    uint16_t flags = 0;                // the two flag bytes of v2.3/v2.4 (0 for v2.2)
    ByteRange data;                    // the data in the file, behind the additional header fields
    std::vector<std::byte> bytes;      // the data with the unsynchronisation of the whole tag (v2.2/v2.3) undone, when they were read
    std::vector<uint64_t> removed_after;  // whole-tag unsynchronisation: the positions in `bytes` behind which a zero byte was dropped
    MemoryHold bytes_hold;             // the memory of `bytes` and `removed_after` on the budget, for as long as the frame lives (the Budget must outlive the frame)
    bool bytes_read = false;           // false: a payload larger than the read limit, only `data` is known
    uint8_t transform = kTransformNone;  // what the bytes of `data` in the file need: kTransformUnsync (the whole tag, or a v2.4 frame),
                                         // kTransformZlib (compressed).  For `bytes` the unsynchronisation of the whole tag is done already.
    uint32_t decompressed_size = 0;    // v2.3 compression or the data length indicator of v2.4 (0 if not given)
    bool encrypted = false;
    uint8_t group = 0;                 // the group identifier, if the frame has one
};

struct Id3v2Tag {
    TagInstance tag;                   // type, position, range, version; items are added by the frame decoders
    std::vector<Id3v2Frame> frames;
    bool whole_tag_unsynchronised = false;
};

inline constexpr size_t kId3v2ReadLimit = 64 * 1024;   // frame data larger than this are not read at the analysis (plan M2.3, decision 3)

// `offset`, `length`: the tag as tag_extents found it.  A v2.2 tag with the compression flag is not read (no frames, a diagnostic).  A frame
// header that is not valid, a frame that runs past the tag or an extended header that does not fit ends the walk and marks the tag
// damaged; padding (a zero byte where a frame ID would begin) ends it normally.  v2.4 frame sizes written as plain numbers (old iTunes) are
// detected by the frame header that follows.  Failure(LimitExceeded) for more than limits.max_items_per_tag frames and, for a tag with
// whole-tag unsynchronisation (read completely), a size above limits.max_tag_size, and every buffer that holds more than budget.memory allows:
// the tag read completely, its resynchronised copy and the data of each frame read into Id3v2Frame::bytes are held on budget.memory (the hold
// of the raw tag ends when parse_id3v2 returns, the hold of a frame with the frame).  `read_limit`: the data of a frame up to this size are read
// into Id3v2Frame::bytes (the frames of a tag with whole-tag unsynchronisation always: the tag is in memory); read_id3v2 passes 0 and reads
// what each frame needs itself.
Id3v2Tag parse_id3v2(const ByteSource& src, uint64_t offset, uint64_t length, const Limits& limits, Budget& budget, Diagnostics& diagnostics,
                     uint64_t read_limit = kId3v2ReadLimit);

}  // namespace ag4
