// SPDX-License-Identifier: LGPL-2.1-or-later
// One libFuzzer target: AG4_FUZZ_ENTRY names the entry function of fuzz_common.hpp (fuzz/CMakeLists.txt builds one target per function).
#include "fuzz_common.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    ag4fuzz::AG4_FUZZ_ENTRY(ag4fuzz::bytes_of(data, size));
    return 0;
}
