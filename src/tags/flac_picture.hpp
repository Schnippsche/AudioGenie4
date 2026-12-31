// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The picture of a FLAC PICTURE metadata block (RFC 9639 8.8; the same layout holds the base64 METADATA_BLOCK_PICTURE of Ogg Vorbis comments,
// which the Ogg reader will use): the type, the media type, the description, width, height, depth and colours, and the data, every length 32 bit
// big endian.

#include "core/budget.hpp"
#include "core/limits.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"
#include "session/tag_edits.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ag4 {

struct FlacPictureRead {
    Item item;                           // key "PICTURE", kind Picture
    PictureInfo info;                    // tag_index, item_index and the IDs are set by the caller
    std::vector<Diagnostic> diagnostics; // positions are absolute file offsets; the caller adds them to the model
};

// `bytes`: the payload of the block, `offset` its position in the file.  The item holds the block as raw, the data as payload, the media type,
// the description (UTF-8, invalid bytes replaced by U+FFFD and reported) and numbers = {type, width, height, depth, colours} as stored.  The
// PictureInfo takes the type 0-20 as it is (a reserved value above 20 becomes PictureType::Other, reported); width, height and depth of the
// picture API come from the image bytes when it opens them (RFC 8.8: the fields of the block are informational), nothing is opened here.
// The media type "-->" makes a linked picture: the data are a URI (item.texts), PictureInfo::data is empty.  A media type with bytes outside
// 0x20-0x7E is kept and reported.  Failure(InvalidStructure) if a length does not fit into the remaining bytes.  The size of the data is not
// compared with limits.max_picture_size: as for the other pictures, the limit applies when the data are read.
//
// The strings the codec makes (key, media type, description, URI) and their copies in the PictureInfo are charged to `budget.memory` before they
// are allocated (Failure(LimitExceeded)); tag_memory counts none of them again.
FlacPictureRead read_flac_picture(std::span<const std::byte> bytes, uint64_t offset, const Limits& limits, Budget& budget);

// The payload of a PICTURE block for an AddPicture change (step 5, P11; RFC 9639 8.8): the type, the media type, the description, width, height, depth and colour count
// of the spec, the data.  Failure(ValueTooLarge) when the payload would exceed the 24 bit length of a block header (0xFFFFFF).  Nothing here detects or
// checks the image: the call did; a block with a type above 20 or without data is Failure(Internal) (P18).
// `in_block`: false for a field of a comment, which has no limit of 24 bits.
std::vector<std::byte> build_flac_picture(const PictureSpec& spec, std::string_view description, std::span<const std::byte> data, bool in_block = true);

}  // namespace ag4
