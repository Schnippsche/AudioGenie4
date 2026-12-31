// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The size, count and work limits of concept chapter 5.3 as a plain value that parsers receive (concept chapter 3: "parsers are
// pure functions of a ByteSource and a Limits value").  The configuration object (M1.3) produces it.  "MB" in the concept is MiB.

#include "abi/guard.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace ag4 {

struct Limits {
    static constexpr uint64_t kMiB = 1024ull * 1024ull;
    static constexpr bool k32Bit = sizeof(void*) == 4;

    // Size and count limits (exceeding one: LimitExceeded)
    uint64_t max_tag_size = (k32Bit ? 64 : 256) * kMiB;
    uint64_t max_picture_size = 64 * kMiB;
    uint32_t max_pictures_per_file = 256;
    uint32_t max_tags_per_file = 32;
    uint32_t max_items_per_tag = 65536;
    uint64_t max_decompressed_per_tag = 64 * kMiB;
    uint32_t max_nesting_depth = 64;
    uint32_t max_chapter_nodes = 10000;
    uint64_t max_memory_per_handle = (k32Bit ? 128 : 512) * kMiB;

    // Work budgets (exceeding one: WorkBudgetExceeded)
    uint64_t max_scan_without_structure = 1 * kMiB;
    uint64_t max_scan_bytes_per_analysis = 16 * kMiB;
    uint64_t max_mp4_sample_ranges = 10000000;
    uint64_t max_ogg_pages = 10000000;

    static constexpr Limits defaults() noexcept { return Limits{}; }

    friend constexpr bool operator==(const Limits&, const Limits&) = default;
};

// Throws Failure(LimitExceeded) if value > limit.  Use it before any allocation that is proportional to a size from the file.
inline void require_within(uint64_t value, uint64_t limit, std::string_view what) {
    if (value > limit) {
        throw Failure(AG4_LIMIT_EXCEEDED,
                      std::string(what) + " of " + std::to_string(value) + " exceeds the limit of " + std::to_string(limit));
    }
}

}  // namespace ag4
