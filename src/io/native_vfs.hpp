// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include "io/vfs.hpp"

#include <memory>

namespace ag4 {

// The Vfs of the platform: Win32 on Windows, POSIX on Linux and macOS.
std::unique_ptr<Vfs> make_native_vfs();

}  // namespace ag4
