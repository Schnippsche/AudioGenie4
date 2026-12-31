// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/limits.hpp"

#include <string>

namespace {
constexpr uint64_t MiB = 1024ull * 1024ull;
}

TEST_CASE("limits: defaults are those of concept chapter 5.3") {
    const ag4::Limits l = ag4::Limits::defaults();
    if constexpr (sizeof(void*) == 4) {
        CHECK(l.max_tag_size == 64 * MiB);
        CHECK(l.max_memory_per_handle == 128 * MiB);
    } else {
        CHECK(l.max_tag_size == 256 * MiB);
        CHECK(l.max_memory_per_handle == 512 * MiB);
    }
    CHECK(l.max_picture_size == 64 * MiB);
    CHECK(l.max_pictures_per_file == 256);
    CHECK(l.max_tags_per_file == 32);
    CHECK(l.max_items_per_tag == 65536);
    CHECK(l.max_decompressed_per_tag == 64 * MiB);
    CHECK(l.max_nesting_depth == 64);
    CHECK(l.max_chapter_nodes == 10000);
    CHECK(l.max_scan_without_structure == 1 * MiB);
    CHECK(l.max_scan_bytes_per_analysis == 16 * MiB);
    CHECK(l.max_mp4_sample_ranges == 10000000);
    CHECK(l.max_ogg_pages == 10000000);
}

TEST_CASE("limits: a default-constructed Limits equals defaults() and values can be compared") {
    ag4::Limits a;
    CHECK(a == ag4::Limits::defaults());
    a.max_nesting_depth = 3;
    CHECK_FALSE(a == ag4::Limits::defaults());
}

TEST_CASE("require_within: at the limit passes, above throws LimitExceeded with value and limit") {
    CHECK_NOTHROW(ag4::require_within(100, 100, "picture"));
    try {
        ag4::require_within(101, 100, "picture size");
        FAIL("no Failure was thrown");
    } catch (const ag4::Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
        CHECK(std::string(f.what()) == "picture size of 101 exceeds the limit of 100");
    }
}
