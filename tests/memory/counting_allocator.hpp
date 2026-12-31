// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The counting global allocator of ag4_memory_tests: counting_allocator.cpp replaces every global operator new and delete with versions that
// keep the size of each block in a header in front of it, so that the live heap and its peak can be read at any time.  The library is linked
// statically, so the counts include every C++ allocation it makes.  Only this executable has the replacement (ag4_tests must not).

#include <cstdint>

namespace ag4test {

// Sets the peak to the bytes allocated now.
void reset_peak();
// The bytes allocated now (the sizes asked for, not the headers).
uint64_t current_bytes();
// The largest value current_bytes() had since the last reset_peak().
uint64_t peak_bytes();

}  // namespace ag4test
