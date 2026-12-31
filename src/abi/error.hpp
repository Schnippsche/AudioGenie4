// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <ag4/ag4.h>

#include <cstdint>
#include <string>
#include <vector>

// The definition behind the opaque `ag4_error` of the C API.
struct ag4_error {
    ag4_status status = AG4_OK;
    std::string message;
    int64_t file_position = -1;  // -1: no position
    std::string structure_path;
    std::vector<std::string> warnings;
};
