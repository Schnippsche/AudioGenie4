// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include "config/values.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

// Applies `key = value` lines to `values`.  All or nothing: on any error `values` is unchanged and Failure(InvalidArgument) is thrown.
// Returns one warning per unknown key.  The format is described in the plan M1.3 (decision 4) and in concept chapter 5.3.
std::vector<std::string> load_text(ConfigValues& values, std::string_view text);

// Header comment plus one `Key = Value` line per option, in table order, LF line ends.
std::string save_text(const ConfigValues& values);

}  // namespace ag4
