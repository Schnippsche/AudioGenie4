// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "io/path_win32.hpp"

#include <filesystem>
#include <string>

namespace {

template <class F>
ag4_status status_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x.status();
    }
    return AG4_OK;
}

}  // namespace

TEST_CASE("utf8_to_wide: text, supplementary characters, empty and NUL") {
    CHECK(ag4::utf8_to_wide("K\xC3\xBCnstler") == L"K\u00FCnstler");
    CHECK(ag4::utf8_to_wide("\xF0\x9F\x8E\xB5").size() == 2);  // a surrogate pair
    CHECK(status_of([] { (void)ag4::utf8_to_wide(""); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([] { (void)ag4::utf8_to_wide(std::string("a\0b", 3)); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([] { (void)ag4::utf8_to_wide("a\xC3\x28"); }) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("add_extended_prefix: drive paths, UNC paths and paths that already have a prefix") {
    CHECK(ag4::add_extended_prefix(L"C:\\a\\b.mp3") == L"\\\\?\\C:\\a\\b.mp3");
    CHECK(ag4::add_extended_prefix(L"\\\\srv\\share\\f.mp3") == L"\\\\?\\UNC\\srv\\share\\f.mp3");
    CHECK(ag4::add_extended_prefix(L"\\\\?\\C:\\a") == L"\\\\?\\C:\\a");
    CHECK(ag4::add_extended_prefix(L"\\\\?\\UNC\\s\\x") == L"\\\\?\\UNC\\s\\x");
}

TEST_CASE("is_device_path: devices, volumes and the global root are devices, files are not") {
    CHECK(ag4::is_device_path(L"\\\\.\\COM1"));
    CHECK(ag4::is_device_path(L"\\\\.\\pipe\\x"));
    CHECK(ag4::is_device_path(L"\\\\.\\nul"));
    CHECK(ag4::is_device_path(L"\\??\\C:\\x"));
    CHECK(ag4::is_device_path(L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1"));
    CHECK(ag4::is_device_path(L"\\\\?\\globalroot\\Device\\x"));  // case-insensitive
    CHECK(ag4::is_device_path(L"\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\"));
    CHECK(ag4::is_device_path(L"\\\\?\\C:"));  // the volume itself
    CHECK_FALSE(ag4::is_device_path(L"\\\\?\\C:\\"));
    CHECK_FALSE(ag4::is_device_path(L"\\\\?\\C:\\x.mp3"));
    CHECK_FALSE(ag4::is_device_path(L"C:\\x.mp3"));
    CHECK_FALSE(ag4::is_device_path(L"\\\\srv\\share\\x.mp3"));
}

TEST_CASE("extended_path: absolute, normalized and prefixed") {
    CHECK(ag4::extended_path("C:\\Users\\x\\a.mp3") == L"\\\\?\\C:\\Users\\x\\a.mp3");
    CHECK(ag4::extended_path("C:\\Users\\x\\..\\y\\.\\a.mp3") == L"\\\\?\\C:\\Users\\y\\a.mp3");
    CHECK(ag4::extended_path("C:/Users/x/a.mp3") == L"\\\\?\\C:\\Users\\x\\a.mp3");  // slashes become backslashes
    CHECK(ag4::extended_path("\\\\srv\\share\\dir\\a.mp3") == L"\\\\?\\UNC\\srv\\share\\dir\\a.mp3");

    const std::wstring relative = ag4::extended_path("rel\\a.mp3");
    const std::wstring expected = L"\\\\?\\" + std::filesystem::absolute(L"rel\\a.mp3").wstring();
    CHECK(relative == expected);
}

TEST_CASE("extended_path: device names and device paths are refused as not regular files") {
    CHECK(status_of([] { (void)ag4::extended_path("con"); }) == AG4_NOT_REGULAR_FILE);
    CHECK(status_of([] { (void)ag4::extended_path("NUL"); }) == AG4_NOT_REGULAR_FILE);
    CHECK(status_of([] { (void)ag4::extended_path("\\\\.\\COM1"); }) == AG4_NOT_REGULAR_FILE);
    CHECK(status_of([] { (void)ag4::extended_path("\\\\.\\pipe\\anything"); }) == AG4_NOT_REGULAR_FILE);
    CHECK(status_of([] { (void)ag4::extended_path("\\\\?\\GLOBALROOT\\Device\\x"); }) == AG4_NOT_REGULAR_FILE);
    CHECK(status_of([] { (void)ag4::extended_path("\\\\?\\C:"); }) == AG4_NOT_REGULAR_FILE);
}
