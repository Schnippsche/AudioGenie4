// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What every reader of a container receives besides the ByteSource (concept 3: readers are pure functions of a ByteSource and these values).

#include "core/enums.hpp"
#include "core/limits.hpp"

#include <cstdint>
#include <string_view>

namespace ag4 {

struct ReaderOptions {
    Limits limits;
    bool exact_frame_scan = false;   // count every frame even where the head and the tail of the file say enough
    std::string_view extension_hint; // "mp3", ".MP3", ... (raises the confidence of a frame-sync result)
    uint32_t block_size = 32 * 1024; // the blocks of the read cache of one analysis (internal; chosen by measurement: docs/formats/mpeg-audio.md)
    bool source_is_cached = false;   // the source is a BlockCache of the caller already (the analysis shares it with the identity)
    TextFallback text_fallback = TextFallback::Windows1252;   // the texts of tags that declare no encoding (concept 9)
};

}  // namespace ag4
