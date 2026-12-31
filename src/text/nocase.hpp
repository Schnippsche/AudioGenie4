// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The comparison of names without regard to the case of the ASCII letters; every other byte counts as it is.
#include <algorithm>
#include <string_view>

namespace ag4 {

inline bool equal_nocase(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return lower(x) == lower(y); });
}

}  // namespace ag4
