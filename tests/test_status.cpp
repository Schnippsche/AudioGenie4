// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include <ag4/ag4.h>

#include <iterator>
#include <set>
#include <string>

namespace {

struct Entry {
    ag4_status value;
    int32_t literal;
    const char* name;
};

// Every status of concept chapter 5.1 with its fixed value and its name.
constexpr Entry kTable[] = {
    {AG4_OK, 0, "Ok"},
    {AG4_OK_WITH_WARNINGS, 1, "OkWithWarnings"},
    // input
    {AG4_NOT_FOUND, -100, "NotFound"},
    {AG4_ACCESS_DENIED, -101, "AccessDenied"},
    {AG4_SHARING_VIOLATION, -102, "SharingViolation"},
    {AG4_LOCKED, -103, "Locked"},
    {AG4_FILE_CHANGED, -104, "FileChanged"},
    {AG4_NOT_REGULAR_FILE, -105, "NotRegularFile"},
    {AG4_UNSUPPORTED_FORMAT, -106, "UnsupportedFormat"},
    {AG4_INVALID_STRUCTURE, -107, "InvalidStructure"},
    {AG4_TRUNCATED, -108, "Truncated"},
    {AG4_UNSUPPORTED, -109, "Unsupported"},
    {AG4_ENCRYPTED, -110, "Encrypted"},
    {AG4_LIMIT_EXCEEDED, -111, "LimitExceeded"},
    {AG4_WORK_BUDGET_EXCEEDED, -112, "WorkBudgetExceeded"},
    {AG4_LINK_REFUSED, -113, "LinkRefused"},
    {AG4_IO_ERROR, -114, "IoError"},
    // writing
    {AG4_DISK_FULL, -200, "DiskFull"},
    {AG4_QUOTA_EXCEEDED, -201, "QuotaExceeded"},
    {AG4_WRITE_FAILED, -202, "WriteFailed"},
    {AG4_DIRECTORY_NOT_WRITABLE, -203, "DirectoryNotWritable"},
    {AG4_READ_ONLY_FILE, -204, "ReadOnlyFile"},
    {AG4_HARD_LINKED, -205, "HardLinked"},
    {AG4_REPLACE_FAILED, -206, "ReplaceFailed"},
    {AG4_REPLACE_INCOMPLETE, -207, "ReplaceIncomplete"},
    {AG4_NEEDS_REBUILD, -208, "NeedsRebuild"},
    {AG4_VERIFICATION_FAILED, -209, "VerificationFailed"},
    {AG4_VALUE_TOO_LARGE, -210, "ValueTooLarge"},
    {AG4_VALUE_NOT_REPRESENTABLE, -211, "ValueNotRepresentable"},
    // usage
    {AG4_INVALID_ARGUMENT, -300, "InvalidArgument"},
    {AG4_BUFFER_TOO_SMALL, -301, "BufferTooSmall"},
    {AG4_WRONG_STATE, -302, "WrongState"},
    {AG4_BUSY, -303, "Busy"},
    {AG4_CANCELLED, -304, "Cancelled"},
    {AG4_TIMEOUT, -305, "Timeout"},
    {AG4_OUT_OF_MEMORY, -306, "OutOfMemory"},
    {AG4_NOT_AVAILABLE, -307, "NotAvailable"},
    {AG4_ALREADY_EXISTS, -308, "AlreadyExists"},
    // internal
    {AG4_INTERNAL, -900, "Internal"},
};

}  // namespace

TEST_CASE("status: values are fixed (they are the ABI)") {
    for (const Entry& e : kTable) {
        INFO(e.name);
        CHECK(e.value == e.literal);
    }
}

TEST_CASE("status: values are unique") {
    std::set<ag4_status> seen;
    for (const Entry& e : kTable) seen.insert(e.value);
    CHECK(seen.size() == std::size(kTable));
}

TEST_CASE("status: success is zero, warnings are positive, every error is negative") {
    CHECK(AG4_OK == 0);
    CHECK(AG4_OK_WITH_WARNINGS > 0);
    CHECK(AG4_SUCCEEDED(AG4_OK));
    CHECK(AG4_SUCCEEDED(AG4_OK_WITH_WARNINGS));
    CHECK_FALSE(AG4_FAILED(AG4_OK));
    CHECK_FALSE(AG4_FAILED(AG4_OK_WITH_WARNINGS));
    for (const Entry& e : kTable) {
        if (e.value <= 0 && e.value != AG4_OK) {
            INFO(e.name);
            CHECK(AG4_FAILED(e.value));
        }
    }
}

TEST_CASE("status: groups are -1xx input, -2xx writing, -3xx usage") {
    CHECK(AG4_IO_ERROR >= -199);
    CHECK(AG4_VALUE_NOT_REPRESENTABLE >= -299);
    CHECK(AG4_NOT_AVAILABLE >= -399);
    CHECK(AG4_ALREADY_EXISTS >= -399);
}

TEST_CASE("status: names") {
    for (const Entry& e : kTable) {
        INFO(e.name);
        CHECK(std::string(ag4_status_name(e.value)) == e.name);
    }
    CHECK(std::string(ag4_status_name(-12345)) == "Unknown");
    CHECK(std::string(ag4_status_name(77)) == "Unknown");
}
