// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include <ag4/ag4.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

void* load_library() {
#if defined(_WIN32)
    return static_cast<void*>(LoadLibraryA(AG4_SHARED_PATH));
#else
    return dlopen(AG4_SHARED_PATH, RTLD_NOW);
#endif
}

void* find_symbol(void* lib, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

}  // namespace

TEST_CASE("exports: the shared library exports plain names and they can be called") {
    void* lib = load_library();
    REQUIRE(lib != nullptr);

    using VersionFn = int32_t(AG4_CALL*)(void);
    auto version = reinterpret_cast<VersionFn>(find_symbol(lib, "ag4_version"));
    REQUIRE(version != nullptr);
    CHECK(version() == AG4_EXPECTED_VERSION);

    auto abi = reinterpret_cast<VersionFn>(find_symbol(lib, "ag4_abi_version"));
    REQUIRE(abi != nullptr);
    CHECK(abi() == 1);

    CHECK(find_symbol(lib, "ag4_status_name") != nullptr);
    CHECK(find_symbol(lib, "ag4_error_free") != nullptr);
    CHECK(find_symbol(lib, "ag4_capabilities") != nullptr);
    CHECK(find_symbol(lib, "ag4_config_create") != nullptr);
    CHECK(find_symbol(lib, "ag4_config_save") != nullptr);
    CHECK(find_symbol(lib, "ag4_close") != nullptr);
    CHECK(find_symbol(lib, "ag4_get_state") != nullptr);
    CHECK(find_symbol(lib, "ag4_get_config") != nullptr);
    CHECK(find_symbol(lib, "ag4_recover") != nullptr);
    CHECK(find_symbol(lib, "ag4_add_picture_as") != nullptr);   // A5 of the caller decides
    CHECK(find_symbol(lib, "ag4_add_picture") != nullptr);      // step 5 of the writing per tag
    CHECK(find_symbol(lib, "ag4_remove_picture") != nullptr);
    // Decorated names must not be exported.
    CHECK(find_symbol(lib, "_ag4_version@0") == nullptr);
}
