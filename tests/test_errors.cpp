// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "io/errors.hpp"

#include <cerrno>
#include <string>

TEST_CASE("status_from_errno maps the common codes") {
    CHECK(ag4::status_from_errno(ENOENT) == AG4_NOT_FOUND);
    CHECK(ag4::status_from_errno(ENOTDIR) == AG4_NOT_FOUND);
    CHECK(ag4::status_from_errno(EACCES) == AG4_ACCESS_DENIED);
    CHECK(ag4::status_from_errno(EPERM) == AG4_ACCESS_DENIED);
    CHECK(ag4::status_from_errno(EISDIR) == AG4_NOT_REGULAR_FILE);
    CHECK(ag4::status_from_errno(ENOSPC) == AG4_DISK_FULL);
    CHECK(ag4::status_from_errno(EROFS) == AG4_READ_ONLY_FILE);
    CHECK(ag4::status_from_errno(ENOMEM) == AG4_OUT_OF_MEMORY);
    CHECK(ag4::status_from_errno(ENAMETOOLONG) == AG4_INVALID_ARGUMENT);
    CHECK(ag4::status_from_errno(EBUSY) == AG4_SHARING_VIOLATION);
    CHECK(ag4::status_from_errno(EIO) == AG4_IO_ERROR);
    CHECK(ag4::status_from_errno(99999) == AG4_IO_ERROR);
#ifdef EDQUOT
    CHECK(ag4::status_from_errno(EDQUOT) == AG4_QUOTA_EXCEEDED);
#endif
#ifdef ETXTBSY
    CHECK(ag4::status_from_errno(ETXTBSY) == AG4_SHARING_VIOLATION);
#endif
}

TEST_CASE("throw_errno carries status, text and position") {
    try {
        ag4::throw_errno("cannot open", ENOENT, 12);  // [[noreturn]]: always throws
    } catch (const ag4::Failure& f) {
        CHECK(f.status() == AG4_NOT_FOUND);
        CHECK(std::string(f.what()) == "cannot open (errno 2)");
        CHECK(f.position() == 12);
    }
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

TEST_CASE("status_from_win32 maps the codes of the Win32 documentation (numbers written out)") {
    // The numbers are those of winerror.h / "System Error Codes".
    CHECK(ag4::status_from_win32(2) == AG4_NOT_FOUND);     // ERROR_FILE_NOT_FOUND
    CHECK(ag4::status_from_win32(3) == AG4_NOT_FOUND);     // ERROR_PATH_NOT_FOUND
    CHECK(ag4::status_from_win32(15) == AG4_NOT_FOUND);    // ERROR_INVALID_DRIVE
    CHECK(ag4::status_from_win32(53) == AG4_NOT_FOUND);    // ERROR_BAD_NETPATH
    CHECK(ag4::status_from_win32(67) == AG4_NOT_FOUND);    // ERROR_BAD_NET_NAME
    CHECK(ag4::status_from_win32(5) == AG4_ACCESS_DENIED);  // ERROR_ACCESS_DENIED
    CHECK(ag4::status_from_win32(65) == AG4_ACCESS_DENIED); // ERROR_NETWORK_ACCESS_DENIED
    CHECK(ag4::status_from_win32(32) == AG4_SHARING_VIOLATION);    // ERROR_SHARING_VIOLATION
    CHECK(ag4::status_from_win32(33) == AG4_SHARING_VIOLATION);    // ERROR_LOCK_VIOLATION
    CHECK(ag4::status_from_win32(1224) == AG4_SHARING_VIOLATION);  // ERROR_USER_MAPPED_FILE
    CHECK(ag4::status_from_win32(39) == AG4_DISK_FULL);    // ERROR_HANDLE_DISK_FULL
    CHECK(ag4::status_from_win32(112) == AG4_DISK_FULL);   // ERROR_DISK_FULL
    CHECK(ag4::status_from_win32(1295) == AG4_QUOTA_EXCEEDED);  // ERROR_DISK_QUOTA_EXCEEDED
    CHECK(ag4::status_from_win32(19) == AG4_READ_ONLY_FILE);    // ERROR_WRITE_PROTECT
    CHECK(ag4::status_from_win32(8) == AG4_OUT_OF_MEMORY);      // ERROR_NOT_ENOUGH_MEMORY
    CHECK(ag4::status_from_win32(14) == AG4_OUT_OF_MEMORY);     // ERROR_OUTOFMEMORY
    CHECK(ag4::status_from_win32(123) == AG4_INVALID_ARGUMENT);  // ERROR_INVALID_NAME
    CHECK(ag4::status_from_win32(161) == AG4_INVALID_ARGUMENT);  // ERROR_BAD_PATHNAME
    CHECK(ag4::status_from_win32(206) == AG4_INVALID_ARGUMENT);  // ERROR_FILENAME_EXCED_RANGE
    CHECK(ag4::status_from_win32(267) == AG4_NOT_REGULAR_FILE);  // ERROR_DIRECTORY
    CHECK(ag4::status_from_win32(1117) == AG4_IO_ERROR);         // ERROR_IO_DEVICE
    CHECK(ag4::status_from_win32(ERROR_ACCESS_DENIED) == ag4::status_from_win32(5));
}

TEST_CASE("throw_win32 carries status, text and position") {
    try {
        ag4::throw_win32("cannot read", 32, 99);  // [[noreturn]]: always throws
    } catch (const ag4::Failure& f) {
        CHECK(f.status() == AG4_SHARING_VIOLATION);
        CHECK(std::string(f.what()) == "cannot read (Windows error 32)");
        CHECK(f.position() == 99);
    }
}

TEST_CASE("status_from_win32: ERROR_FILE_TOO_LARGE (the 4 GiB limit of FAT32)") {
    CHECK(ag4::status_from_win32(223) == AG4_VALUE_TOO_LARGE);  // ERROR_FILE_TOO_LARGE
}
#endif

TEST_CASE("the size limit of a file system is ValueTooLarge") {
    CHECK(ag4::status_from_errno(EFBIG) == AG4_VALUE_TOO_LARGE);
}
