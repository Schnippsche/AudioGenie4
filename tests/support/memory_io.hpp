// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Custom I/O (ag4_io) over a memory buffer for the tests: the bytes can be changed between calls, the read calls are counted.

#include <ag4/ag4.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace testsupport {

struct MemoryStream {
    std::vector<std::byte> data;
    std::atomic<int> reads{0};
};

inline ag4_status AG4_CALL memory_size(void* user, int64_t* out) {
    *out = static_cast<int64_t>(static_cast<MemoryStream*>(user)->data.size());
    return AG4_OK;
}

inline int32_t AG4_CALL memory_read(void* user, int64_t offset, uint8_t* buf, int32_t length) {
    auto* s = static_cast<MemoryStream*>(user);
    ++s->reads;
    if (offset < 0 || offset >= static_cast<int64_t>(s->data.size())) return 0;
    const int64_t n = std::min<int64_t>(length, static_cast<int64_t>(s->data.size()) - offset);
    std::memcpy(buf, s->data.data() + offset, static_cast<size_t>(n));
    return static_cast<int32_t>(n);
}

inline ag4_io memory_io(MemoryStream& s, const char* hint = nullptr) {
    ag4_io io{};
    io.struct_size = sizeof io;
    io.user = &s;
    io.size = &memory_size;
    io.read_at = &memory_read;
    io.extension_hint = hint;
    return io;
}

}  // namespace testsupport
