// SPDX-License-Identifier: LGPL-2.1-or-later
#include <ag4/ag4.h>

extern "C" const char* AG4_CALL ag4_status_name(ag4_status status) {
    switch (status) {
        case AG4_OK: return "Ok";
        case AG4_OK_WITH_WARNINGS: return "OkWithWarnings";
        case AG4_NOT_FOUND: return "NotFound";
        case AG4_ACCESS_DENIED: return "AccessDenied";
        case AG4_SHARING_VIOLATION: return "SharingViolation";
        case AG4_LOCKED: return "Locked";
        case AG4_FILE_CHANGED: return "FileChanged";
        case AG4_NOT_REGULAR_FILE: return "NotRegularFile";
        case AG4_UNSUPPORTED_FORMAT: return "UnsupportedFormat";
        case AG4_INVALID_STRUCTURE: return "InvalidStructure";
        case AG4_TRUNCATED: return "Truncated";
        case AG4_UNSUPPORTED: return "Unsupported";
        case AG4_ENCRYPTED: return "Encrypted";
        case AG4_LIMIT_EXCEEDED: return "LimitExceeded";
        case AG4_WORK_BUDGET_EXCEEDED: return "WorkBudgetExceeded";
        case AG4_LINK_REFUSED: return "LinkRefused";
        case AG4_IO_ERROR: return "IoError";
        case AG4_DISK_FULL: return "DiskFull";
        case AG4_QUOTA_EXCEEDED: return "QuotaExceeded";
        case AG4_WRITE_FAILED: return "WriteFailed";
        case AG4_DIRECTORY_NOT_WRITABLE: return "DirectoryNotWritable";
        case AG4_READ_ONLY_FILE: return "ReadOnlyFile";
        case AG4_HARD_LINKED: return "HardLinked";
        case AG4_REPLACE_FAILED: return "ReplaceFailed";
        case AG4_REPLACE_INCOMPLETE: return "ReplaceIncomplete";
        case AG4_NEEDS_REBUILD: return "NeedsRebuild";
        case AG4_VERIFICATION_FAILED: return "VerificationFailed";
        case AG4_VALUE_TOO_LARGE: return "ValueTooLarge";
        case AG4_VALUE_NOT_REPRESENTABLE: return "ValueNotRepresentable";
        case AG4_INVALID_ARGUMENT: return "InvalidArgument";
        case AG4_BUFFER_TOO_SMALL: return "BufferTooSmall";
        case AG4_WRONG_STATE: return "WrongState";
        case AG4_BUSY: return "Busy";
        case AG4_CANCELLED: return "Cancelled";
        case AG4_TIMEOUT: return "Timeout";
        case AG4_OUT_OF_MEMORY: return "OutOfMemory";
        case AG4_NOT_AVAILABLE: return "NotAvailable";
        case AG4_ALREADY_EXISTS: return "AlreadyExists";
        case AG4_INTERNAL: return "Internal";
        default: return "Unknown";
    }
}
