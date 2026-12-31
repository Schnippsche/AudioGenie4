// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// A reader of big-endian bit fields (most significant bit first) over a span, shared by the parsers of the AAC family: the AudioSpecificConfig of
// the MP4 reader (mp4_codec.cpp) and the ADIF header and the program config element (aac.cpp).  Moved out of mp4_codec.cpp unchanged (M2.6h).

#include <cstddef>
#include <cstdint>
#include <span>

namespace ag4 {

// MSB-first bits; reading past the end sets `failed` and returns 0 (and leaves nothing more to read).
class BitReader {
public:
    explicit BitReader(std::span<const std::byte> d) noexcept : d_(d) {}
    size_t left() const noexcept { return d_.size() * 8 - pos_; }
    size_t position() const noexcept { return pos_; }
    bool failed() const noexcept { return failed_; }
    uint32_t read(unsigned n) noexcept {
        if (n > left()) {
            failed_ = true;
            pos_ = d_.size() * 8;
            return 0;
        }
        uint32_t v = 0;
        for (unsigned i = 0; i < n; ++i, ++pos_) v = (v << 1) | ((static_cast<unsigned>(d_[pos_ >> 3]) >> (7 - (pos_ & 7))) & 1u);
        return v;
    }
    void align() noexcept {
        const size_t rest = pos_ & 7;
        if (rest != 0) read(static_cast<unsigned>(8 - rest));
    }

private:
    std::span<const std::byte> d_;
    size_t pos_ = 0;
    bool failed_ = false;
};

}  // namespace ag4
