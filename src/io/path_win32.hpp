// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Windows path handling (concept 7.3): UTF-8 in, absolute, normalized, prefixed with \\?\ out; devices and volumes refused.

#include <string>
#include <string_view>

namespace ag4 {

std::wstring utf8_to_wide(std::string_view utf8);
bool is_device_path(const std::wstring& absolute) noexcept;
std::wstring add_extended_prefix(const std::wstring& absolute);
std::wstring extended_path(std::string_view utf8);

}  // namespace ag4
