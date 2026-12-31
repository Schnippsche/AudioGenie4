// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/callback_source.hpp"

#include "abi/layout_checks.hpp"

#include <algorithm>
#include <cstddef>
#include <string>

namespace ag4 {
namespace {

// A negative value that is an assigned status is passed on, anything else is an I/O error of the application's stream.
ag4_status callback_status(int32_t negative) {
    return std::string_view(ag4_status_name(negative)) == "Unknown" ? AG4_IO_ERROR : negative;
}

constexpr size_t kMaxCallbackRead = static_cast<size_t>(1) << 30;

}  // namespace

CallbackSource::CallbackSource(const ag4_io& io) : user_(io.user), size_fn_(io.size), read_fn_(io.read_at) {
    constexpr size_t kVersion1 = offsetof(ag4_io, extension_hint) + sizeof(io.extension_hint);
    if (io.struct_size < 0 || static_cast<size_t>(io.struct_size) < kVersion1)
        throw Failure(AG4_INVALID_ARGUMENT, "ag4_io.struct_size is too small");
    if (!size_fn_ || !read_fn_) throw Failure(AG4_INVALID_ARGUMENT, "ag4_io needs the size and read_at callbacks");
    if (io.extension_hint) hint_ = io.extension_hint;

    int64_t size = 0;
    const ag4_status status = size_fn_(user_, &size);
    if (status < 0) throw Failure(callback_status(status), "size callback failed");
    if (size < 0) throw Failure(AG4_IO_ERROR, "size callback returned a negative size");
    size_ = static_cast<uint64_t>(size);
}

size_t CallbackSource::read_at(uint64_t offset, std::span<std::byte> dst) const {
    if (offset >= size_ || dst.empty()) return 0;
    const size_t want = static_cast<size_t>(std::min<uint64_t>(dst.size(), size_ - offset));
    size_t done = 0;
    while (done < want) {
        const int32_t length = static_cast<int32_t>(std::min(want - done, kMaxCallbackRead));
        const int64_t position = static_cast<int64_t>(offset + done);  // offset < size_ <= INT64_MAX
        const int32_t got = read_fn_(user_, position, reinterpret_cast<uint8_t*>(dst.data()) + done, length);
        if (got < 0) throw Failure(callback_status(got), "read callback failed", position);
        if (got > length) throw Failure(AG4_IO_ERROR, "read callback returned more bytes than requested", position);
        if (got == 0) break;  // the stream ended early
        done += static_cast<size_t>(got);
    }
    return done;
}

}  // namespace ag4
