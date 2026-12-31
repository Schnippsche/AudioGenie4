// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <ag4/ag4.h>

#include <cstdint>
#include <cstring>
#include <string_view>

namespace ag4 {

// The size-query protocol for output strings (concept 10.1).  `needed` (if not null) receives the size including the terminating NUL.
// buf == nullptr is a pure size query and succeeds.  A buffer that is too small is refused and left untouched.
inline ag4_status copy_out(std::string_view text, char* buf, int32_t buf_size, int32_t* needed) noexcept {
    if (text.size() >= static_cast<size_t>(INT32_MAX)) return AG4_VALUE_TOO_LARGE;
    const int32_t need = static_cast<int32_t>(text.size()) + 1;
    if (needed) *needed = need;
    if (!buf) return AG4_OK;
    if (buf_size < need) return AG4_BUFFER_TOO_SMALL;
    std::memcpy(buf, text.data(), text.size());
    buf[text.size()] = '\0';
    return AG4_OK;
}

}  // namespace ag4
