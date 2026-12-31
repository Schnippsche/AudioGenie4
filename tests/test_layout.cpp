// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include <ag4/ag4.h>

#include <cstddef>

TEST_CASE("layout: ag4_error_info has no padding") {
    CHECK(sizeof(ag4_error_info) == 24);
    CHECK(offsetof(ag4_error_info, struct_size) == 0);
    CHECK(offsetof(ag4_error_info, status) == 4);
    CHECK(offsetof(ag4_error_info, file_position) == 8);
    CHECK(offsetof(ag4_error_info, warning_count) == 16);
    CHECK(offsetof(ag4_error_info, reserved) == 20);
}

TEST_CASE("layout: ag4_capabilities_info has no padding") {
    CHECK(sizeof(ag4_capabilities_info) == 16);
    CHECK(offsetof(ag4_capabilities_info, struct_size) == 0);
    CHECK(offsetof(ag4_capabilities_info, flags) == 4);
    CHECK(offsetof(ag4_capabilities_info, formats) == 8);
    CHECK(offsetof(ag4_capabilities_info, reserved) == 12);
}

TEST_CASE("layout: status is a 32-bit signed integer") {
    CHECK(sizeof(ag4_status) == 4);
    CHECK(static_cast<ag4_status>(-1) < 0);
}

TEST_CASE("layout: ag4_io has no padding (64-bit and 32-bit layouts)") {
    CHECK(offsetof(ag4_io, struct_size) == 0);
    CHECK(offsetof(ag4_io, reserved) == 4);
    CHECK(offsetof(ag4_io, user) == 8);
    if constexpr (sizeof(void*) == 8) {
        CHECK(sizeof(ag4_io) == 40);
        CHECK(offsetof(ag4_io, size) == 16);
        CHECK(offsetof(ag4_io, read_at) == 24);
        CHECK(offsetof(ag4_io, extension_hint) == 32);
    } else {
        CHECK(sizeof(ag4_io) == 24);
        CHECK(offsetof(ag4_io, size) == 12);
        CHECK(offsetof(ag4_io, read_at) == 16);
        CHECK(offsetof(ag4_io, extension_hint) == 20);
    }
}

TEST_CASE("layout: ag4_call_options has no padding (64-bit and 32-bit layouts)") {
    CHECK(offsetof(ag4_call_options, struct_size) == 0);
    CHECK(offsetof(ag4_call_options, reserved) == 4);
    CHECK(offsetof(ag4_call_options, config) == 8);
    if constexpr (sizeof(void*) == 8) {
        CHECK(sizeof(ag4_call_options) == 40);
        CHECK(offsetof(ag4_call_options, io) == 16);
        CHECK(offsetof(ag4_call_options, progress) == 24);
        CHECK(offsetof(ag4_call_options, user) == 32);
    } else {
        CHECK(sizeof(ag4_call_options) == 24);
        CHECK(offsetof(ag4_call_options, io) == 12);
        CHECK(offsetof(ag4_call_options, progress) == 16);
        CHECK(offsetof(ag4_call_options, user) == 20);
    }
}
