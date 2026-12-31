// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <string>
#include <string_view>

namespace ag4 {

// Strict UTF-8 decoding into UTF-16 (no overlong forms, no surrogates, nothing above U+10FFFF, no truncated sequences).
// Throws Failure(InvalidArgument, "invalid UTF-8 at byte N", position N).
std::u16string utf8_to_utf16(std::string_view utf8);

// UTF-16 to UTF-8.  A lone surrogate (valid in Windows file names, not in UTF-8) becomes U+FFFD, so the result is always valid UTF-8.
std::string utf16_to_utf8_lossy(std::u16string_view utf16);

}  // namespace ag4
