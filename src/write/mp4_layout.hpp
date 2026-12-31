// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The layout of an MP4 file whose metadata change (rules S6 to S12 of the plan 2026-12-25-mp4-write-8a.md, S17 to S19 of 2026-12-25-mp4-write-8b.md): the chain of
// boxes down to the changed ones, the rooms, the rebuild and the tables of positions.  It knows nothing of tags and items: it gets the finished boxes, an `ilst`
// or any other run of adjacent boxes, which stands for the `ilst` in the rules below.
// Two runs of user data of one kind never come to touch (S18), and new things at the end of one box are one insertion (S19).
//
// In place, first way (S8): the new `ilst` and one `free` fill the old `ilst` and the `free`/`skip` boxes behind it, else also a `free` directly in front of it.
// In place, second way (S9): the `ilst` with its room ends `meta`, `udta` and `moov`, and `free`, `skip` or `wide` boxes follow `moov`: they go into `moov`.  A new
// `meta` or `udta` at the end of `moov` goes there too.
// A `free`, `skip` or `wide` box in which a chunk of a track or an item of a `meta` begins is no room, and a save in place that would write over such a place is refused.
// Of a `free` box with a payload above 1 MiB only the header is written (and zeros over the old `ilst`).
// Rebuild (S10): the `ilst` and a `free` with a payload of PaddingMp4 bytes; every position in `stco`, `co64`, `saio` and `iloc` in a `moov` or a top-level `meta` or `meco`
// is mapped through the steps (S11); an `stco` that gets too narrow becomes a `co64`.
// In a fragmented file the positions of the fragments and of their indexes follow too (mp4_fragment_positions.hpp).
// In place only (S12): files with several `moov`.
// The rest of a room is 0 or at least 8 bytes, and the payload of its `free` at most MaxPadding, which does not bind the files that can only be written in place.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/range.hpp"
#include "write/plan.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ag4 {

enum class Mp4New : uint8_t {
    None,
    MovieIlst,       // moov/udta/meta/ilst (S7)
    MovieUserData,   // at the end of moov/udta (S23, S27)
    MovieMeta,       // the content of a `meta` in moov (S32, S34)
};
struct Mp4Place {
    ByteRange boxes;            // adjacent whole children of one box, or of the file; not used for a new one
    Mp4New create = Mp4New::None;
    uint32_t handler = 0;       // MovieMeta: `mdta` (the box is `keys` and `ilst`) or `ID32`
};
struct Mp4Rewrite {
    Mp4Place place;
    std::vector<std::byte> box;   // the whole new boxes; empty: the old ones go (S6)
    bool removed = false;         // the caller removes the tag, and no new one takes its place: a `meta` that holds nothing else may be replaced
};
// The tags around the boxes: the steps in front of and behind the range `boxes` of the original, which they do not touch.
struct Mp4Around {
    ByteRange boxes;              // length 0: the whole file
    std::vector<Step> front, back;
};

// The steps of the whole file and the mode.  Failure(Unsupported) with the reason, and the box, when the change cannot be written; Failure(NotFound) for an
// range that is no run of whole boxes.
void lay_out_mp4(WritePlan& plan, const ByteSource& src, std::vector<Mp4Rewrite> rewrites, Mp4Around around, const ConfigValues& config);

// What a call can tell before the save.  Failure(Unsupported) when the places take no new boxes together, whatever their size (S7, S32, S34).
// `removed`: the boxes of the tags the save removes.
void check_new_mp4_boxes(const ByteSource& src, ByteRange boxes, const std::vector<Mp4Place>& places, std::vector<ByteRange> removed, const ConfigValues& config);
// Whether a `meta` of the handler `mdta` in moov holds `keys` and an `ilst` without an item, which a new tag takes (S31).
bool mp4_movie_meta_awaits_mdta(const ByteSource& src, ByteRange boxes, const ConfigValues& config);
// Why the file is written in place only (S12), or "".
std::string mp4_in_place_reason(const ByteSource& src, ByteRange boxes, const ConfigValues& config);

}  // namespace ag4
