// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The format and the size of an image from its first bytes (concept 9: pictures are listed with their ImageFormat, width, height and
// depth, detected from the bytes; M2.3 decision 4: when the picture information is asked for, not at the analysis).

#include "core/enums.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace ag4 {

struct ImageInfo {
    ImageFormat format = ImageFormat::Unknown;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 0;      // bits per pixel: JPEG precision x components, PNG bit depth x channels, GIF the bits of the global colour
                             // table, BMP and TIFF bits per pixel, WebP 24 or 32 (alpha), AVIF/HEIF the sum of the pixi channels (0 without)
    uint64_t needed = 0;     // more than the head: the size of the head that would hold the dimensions (JPEG with a long segment in front
                             // of the frame header, TIFF with its IFD further on); 0 if the head was enough or nothing more would help
    bool hevc = false;       // HEIF with one of the brands heic, heix, heim, heis (HEVC coded): the media type image/heic, else image/heif (mif1)
};

// Never reads outside `head`.  The format is known from the signature even where the size is not (then width and height are 0).
ImageInfo image_info(std::span<const std::byte> head);

// The media type and the file extension of a format that can be written as a picture (IANA media type registry, fetched 2026-11-13): image/jpeg jpg, image/png png,
// image/gif gif, image/bmp bmp, image/tiff tif, image/webp webp, image/avif avif, image/heif heif; HEIF of the HEVC brands (`hevc`, ImageInfo::hevc, owner decision
// of 2026-11-13) image/heic heic.  Empty for Unknown and Link.
std::string_view image_mime(ImageFormat format, bool hevc = false);
std::string_view image_extension(ImageFormat format, bool hevc = false);

}  // namespace ag4
