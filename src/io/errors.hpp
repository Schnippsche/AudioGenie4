// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Mapping of operating system errors to AG4 status codes.

#include "abi/guard.hpp"

#include <cstdint>
#include <string>

namespace ag4 {

ag4_status status_from_errno(int err) noexcept;
[[noreturn]] void throw_errno(const std::string& what, int err, int64_t position = -1);

#if defined(_WIN32)
ag4_status status_from_win32(unsigned long error) noexcept;
[[noreturn]] void throw_win32(const std::string& what, unsigned long error, int64_t position = -1);
#endif

}  // namespace ag4
