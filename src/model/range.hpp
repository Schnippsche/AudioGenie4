// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <cstdint>

namespace ag4 {

struct ByteRange {
    uint64_t offset = 0;
    uint64_t length = 0;
    uint64_t end() const noexcept { return offset + length; }  // callers check the sum where a file value is involved
};

}  // namespace ag4
