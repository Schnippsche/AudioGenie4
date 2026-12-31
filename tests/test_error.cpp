// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/error.hpp"
#include "abi/strings.hpp"

#include <ag4/ag4.h>

#include <cstring>
#include <string>

TEST_CASE("copy_out: size query, exact buffer, too small buffer") {
    int32_t needed = -1;
    CHECK(ag4::copy_out("abc", nullptr, 0, &needed) == AG4_OK);
    CHECK(needed == 4);

    char exact[4];
    std::memset(exact, 'x', sizeof exact);
    CHECK(ag4::copy_out("abc", exact, 4, &needed) == AG4_OK);
    CHECK(std::string(exact) == "abc");

    char small[3];
    std::memset(small, 'x', sizeof small);
    CHECK(ag4::copy_out("abc", small, 3, &needed) == AG4_BUFFER_TOO_SMALL);
    CHECK(needed == 4);
    CHECK(small[0] == 'x');  // untouched
    CHECK(small[2] == 'x');

    CHECK(ag4::copy_out("abc", exact, -1, nullptr) == AG4_BUFFER_TOO_SMALL);
}

TEST_CASE("copy_out: empty string needs one byte; embedded UTF-8 is copied unchanged") {
    int32_t needed = 0;
    CHECK(ag4::copy_out("", nullptr, 0, &needed) == AG4_OK);
    CHECK(needed == 1);

    const std::string utf8 = "K\xC3\xBCnstler";  // Kuenstler with u-umlaut
    char buf[16];
    CHECK(ag4::copy_out(utf8, buf, 16, &needed) == AG4_OK);
    CHECK(needed == 10);  // 9 bytes plus NUL
    CHECK(std::string(buf) == utf8);
}

TEST_CASE("error object: info, message, structure path, warnings") {
    auto* e = new ag4_error;
    e->status = AG4_INVALID_STRUCTURE;
    e->message = "bad box size";
    e->file_position = 1234567890123LL;
    e->structure_path = "moov/trak/mdia";
    e->warnings = {"first", "second"};

    ag4_error_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_error_get(e, &info) == AG4_OK);
    CHECK(info.status == AG4_INVALID_STRUCTURE);
    CHECK(info.file_position == 1234567890123LL);
    CHECK(info.warning_count == 2);

    int32_t needed = 0;
    char buf[64];
    REQUIRE(ag4_error_message(e, buf, 64, &needed) == AG4_OK);
    CHECK(std::string(buf) == "bad box size");
    CHECK(needed == 13);

    REQUIRE(ag4_error_structure_path(e, buf, 64, &needed) == AG4_OK);
    CHECK(std::string(buf) == "moov/trak/mdia");

    REQUIRE(ag4_error_warning(e, 1, buf, 64, &needed) == AG4_OK);
    CHECK(std::string(buf) == "second");
    CHECK(ag4_error_warning(e, 2, buf, 64, &needed) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_error_warning(e, -1, buf, 64, &needed) == AG4_INVALID_ARGUMENT);

    ag4_error_free(e);
}

TEST_CASE("error object: invalid arguments are refused") {
    ag4_error e;
    ag4_error_info info{};
    info.struct_size = sizeof info;
    CHECK(ag4_error_get(nullptr, &info) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_error_get(&e, nullptr) == AG4_INVALID_ARGUMENT);
    info.struct_size = 8;  // too small for this version
    CHECK(ag4_error_get(&e, &info) == AG4_INVALID_ARGUMENT);
    int32_t needed = 0;
    CHECK(ag4_error_message(nullptr, nullptr, 0, &needed) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("error object: freeing NULL is allowed") {
    ag4_error_free(nullptr);
}
