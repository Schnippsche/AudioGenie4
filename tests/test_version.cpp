// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include <ag4/ag4.h>

// AG4_EXPECTED_VERSION is computed in tests/CMakeLists.txt from the project version.
TEST_CASE("version: encoded as major*10000 + minor*100 + patch") {
    CHECK(ag4_version() == AG4_EXPECTED_VERSION);
}

TEST_CASE("version: the ABI version starts at 1") {
    CHECK(ag4_abi_version() == 1);
}
