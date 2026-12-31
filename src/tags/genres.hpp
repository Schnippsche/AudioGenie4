// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The genres of ID3v1 (and of the "(n)" notation of ID3v2.3 and the numbers of ID3v2.4): the 192 names of the Winamp 5.6 list.

#include <string_view>

namespace ag4 {

inline constexpr unsigned kGenreCount = 192;

// The name of a genre index, empty for an index outside the list (255 is "none" in ID3v1).
std::string_view genre_name(unsigned index) noexcept;

}  // namespace ag4
