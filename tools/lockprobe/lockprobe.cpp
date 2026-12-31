// SPDX-License-Identifier: LGPL-2.1-or-later
// Test helper: tries to open a file for writing (which takes the write lock) and reports the result as the exit code.
//   0 the lock was taken, 3 it was refused (Locked or SharingViolation), 4 another error, 5 opened without a lock, 2 usage.

#include "abi/guard.hpp"
#include "io/native_vfs.hpp"

#include <cstdio>
#include <exception>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fputs("usage: ag4_lockprobe <file>\n", stderr);
        return 2;
    }
    try {
        const auto vfs = ag4::make_native_vfs();
        const auto file = vfs->open_readwrite(argv[1]);
        return file->holds_lock() ? 0 : 5;
    } catch (const ag4::Failure& f) {
        if (f.status() == AG4_LOCKED || f.status() == AG4_SHARING_VIOLATION) return 3;
        std::fprintf(stderr, "%s\n", f.what());
        return 4;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 4;
    }
}
