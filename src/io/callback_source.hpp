// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Adapts the application's callbacks (ag4_io) to a ByteSource.  Callbacks are untrusted: results are checked before they are used.

#include "io/source.hpp"

#include <ag4/ag4.h>

#include <string>
#include <string_view>

namespace ag4 {

class CallbackSource final : public ByteSource {
public:
    explicit CallbackSource(const ag4_io& io);

    uint64_t size() const override { return size_; }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override;
    std::string_view extension_hint() const noexcept { return hint_; }

private:
    void* user_;
    ag4_status (AG4_CALL* size_fn_)(void*, int64_t*);
    int32_t (AG4_CALL* read_fn_)(void*, int64_t, uint8_t*, int32_t);
    uint64_t size_ = 0;
    std::string hint_;
};

}  // namespace ag4
