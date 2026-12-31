// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/errors.hpp"

#include <cerrno>

namespace ag4 {

ag4_status status_from_errno(int err) noexcept {
    switch (err) {
        case ENOENT:
        case ENOTDIR: return AG4_NOT_FOUND;
        case EACCES:
        case EPERM: return AG4_ACCESS_DENIED;
        case EISDIR: return AG4_NOT_REGULAR_FILE;
        case ENOSPC: return AG4_DISK_FULL;
        case EFBIG: return AG4_VALUE_TOO_LARGE;
#ifdef EDQUOT
        case EDQUOT: return AG4_QUOTA_EXCEEDED;
#endif
        case EROFS: return AG4_READ_ONLY_FILE;
        case ENOMEM: return AG4_OUT_OF_MEMORY;
        case ENAMETOOLONG: return AG4_INVALID_ARGUMENT;
        case EBUSY:
#ifdef ETXTBSY
        case ETXTBSY:
#endif
            return AG4_SHARING_VIOLATION;
        default: return AG4_IO_ERROR;
    }
}

void throw_errno(const std::string& what, int err, int64_t position) {
    throw Failure(status_from_errno(err), what + " (errno " + std::to_string(err) + ")", position);
}

#if defined(_WIN32)
ag4_status status_from_win32(unsigned long error) noexcept {
    switch (error) {
        case 2:   // ERROR_FILE_NOT_FOUND
        case 3:   // ERROR_PATH_NOT_FOUND
        case 15:  // ERROR_INVALID_DRIVE
        case 53:  // ERROR_BAD_NETPATH
        case 67:  // ERROR_BAD_NET_NAME
            return AG4_NOT_FOUND;
        case 5:   // ERROR_ACCESS_DENIED
        case 65:  // ERROR_NETWORK_ACCESS_DENIED
            return AG4_ACCESS_DENIED;
        case 32:    // ERROR_SHARING_VIOLATION
        case 33:    // ERROR_LOCK_VIOLATION
        case 1224:  // ERROR_USER_MAPPED_FILE
            return AG4_SHARING_VIOLATION;
        case 39:   // ERROR_HANDLE_DISK_FULL
        case 112:  // ERROR_DISK_FULL
            return AG4_DISK_FULL;
        case 1295: return AG4_QUOTA_EXCEEDED;  // ERROR_DISK_QUOTA_EXCEEDED
        case 223: return AG4_VALUE_TOO_LARGE;  // ERROR_FILE_TOO_LARGE (the 4 GiB limit of FAT32)
        case 19: return AG4_READ_ONLY_FILE;    // ERROR_WRITE_PROTECT
        case 8:    // ERROR_NOT_ENOUGH_MEMORY
        case 14:   // ERROR_OUTOFMEMORY
            return AG4_OUT_OF_MEMORY;
        case 123:  // ERROR_INVALID_NAME
        case 161:  // ERROR_BAD_PATHNAME
        case 206:  // ERROR_FILENAME_EXCED_RANGE
            return AG4_INVALID_ARGUMENT;
        case 267: return AG4_NOT_REGULAR_FILE;  // ERROR_DIRECTORY
        default: return AG4_IO_ERROR;
    }
}

void throw_win32(const std::string& what, unsigned long error, int64_t position) {
    throw Failure(status_from_win32(error), what + " (Windows error " + std::to_string(error) + ")", position);
}
#endif

}  // namespace ag4
