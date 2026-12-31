// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include "config/values.hpp"

#include <mutex>

// The definition behind the opaque `ag4_config`: the values and the mutex that makes one object shareable by threads.
struct ag4_config {
    mutable std::mutex mutex;
    ag4::ConfigValues values;
};

namespace ag4 {

// A consistent copy of the values (what ag4_open stores in the handle).
inline ConfigValues snapshot(const ag4_config& config) {
    std::lock_guard<std::mutex> lock(config.mutex);
    return config.values;
}

}  // namespace ag4
