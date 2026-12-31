// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"

#include <ag4/ag4.h>

#include <new>
#include <stdexcept>
#include <string>

namespace {

std::string message_of(const ag4_error* e) {
    int32_t needed = 0;
    ag4_error_message(e, nullptr, 0, &needed);
    std::string text(static_cast<size_t>(needed), '\0');
    ag4_error_message(e, text.data(), needed, &needed);
    text.pop_back();
    return text;
}

}  // namespace

TEST_CASE("guard: success passes the status through and leaves no error object") {
    ag4_error* err = reinterpret_cast<ag4_error*>(0x1);  // must be reset
    CHECK(ag4::guard(&err, [] { return AG4_OK_WITH_WARNINGS; }) == AG4_OK_WITH_WARNINGS);
    CHECK(err == nullptr);
}

TEST_CASE("guard: Failure becomes its status, message, position and structure path") {
    ag4_error* err = nullptr;
    const ag4_status s = ag4::guard(&err, []() -> ag4_status {
        throw ag4::Failure(AG4_TRUNCATED, "file ends inside the box", 99, "moov/trak");
    });
    CHECK(s == AG4_TRUNCATED);
    REQUIRE(err != nullptr);
    ag4_error_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_error_get(err, &info) == AG4_OK);
    CHECK(info.status == AG4_TRUNCATED);
    CHECK(info.file_position == 99);
    CHECK(message_of(err) == "file ends inside the box");
    ag4_error_free(err);
}

TEST_CASE("guard: std::bad_alloc becomes OutOfMemory") {
    ag4_error* err = nullptr;
    CHECK(ag4::guard(&err, []() -> ag4_status { throw std::bad_alloc(); }) == AG4_OUT_OF_MEMORY);
    REQUIRE(err != nullptr);
    ag4_error_free(err);
}

TEST_CASE("guard: any other exception becomes Internal") {
    ag4_error* err = nullptr;
    CHECK(ag4::guard(&err, []() -> ag4_status { throw std::runtime_error("boom"); }) == AG4_INTERNAL);
    REQUIRE(err != nullptr);
    CHECK(message_of(err) == "boom");
    ag4_error_free(err);

    CHECK(ag4::guard(&err, []() -> ag4_status { throw 42; }) == AG4_INTERNAL);
    REQUIRE(err != nullptr);
    CHECK(message_of(err) == "unknown exception");
    ag4_error_free(err);
}

TEST_CASE("guard: a caller that passes no error pointer still gets the status") {
    CHECK(ag4::guard(nullptr, []() -> ag4_status { throw ag4::Failure(AG4_BUSY, "in use"); }) == AG4_BUSY);
}

TEST_CASE("report_warnings: status OkWithWarnings and the warnings in the error object") {
    ag4_error* err = nullptr;
    CHECK(ag4::report_warnings(&err, {"first", "second"}) == AG4_OK_WITH_WARNINGS);
    REQUIRE(err != nullptr);
    ag4_error_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_error_get(err, &info) == AG4_OK);
    CHECK(info.status == AG4_OK_WITH_WARNINGS);
    CHECK(info.warning_count == 2);
    char buf[16];
    int32_t needed = 0;
    REQUIRE(ag4_error_warning(err, 1, buf, 16, &needed) == AG4_OK);
    CHECK(std::string(buf) == "second");
    ag4_error_free(err);
    CHECK(ag4::report_warnings(nullptr, {"x"}) == AG4_OK_WITH_WARNINGS);  // no error pointer: still the status
}
