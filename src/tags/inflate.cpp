// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/inflate.hpp"

#include "abi/guard.hpp"

#include <limits>
#include <string>

extern "C" {
#include "puff.h"
}

namespace ag4 {

uint32_t adler32(std::span<const std::byte> data, uint32_t adler) noexcept {
    constexpr uint32_t kMod = 65521;
    uint32_t a = adler & 0xFFFF;
    uint32_t b = adler >> 16;
    for (std::byte x : data) {
        a = (a + static_cast<uint32_t>(x)) % kMod;
        b = (b + a) % kMod;
    }
    return (b << 16) | a;
}

std::vector<std::byte> inflate_zlib(std::span<const std::byte> stream, uint64_t limit, const std::function<void(uint64_t)>& before_allocation) {
    if (stream.size() < 2) throw Failure(AG4_INVALID_STRUCTURE, "the zlib stream has no header");
    const unsigned cmf = static_cast<unsigned>(stream[0]);
    const unsigned flg = static_cast<unsigned>(stream[1]);
    if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0 || (flg & 0x20) != 0)
        throw Failure(AG4_INVALID_STRUCTURE, "not a zlib stream (method, window, check bits or a preset dictionary)");
    // puff counts the output in unsigned long; DEFLATE expands at most 1032-fold, so a stream up to this size cannot overflow the count
    if (stream.size() > std::numeric_limits<unsigned long>::max() / 1032)
        throw Failure(AG4_LIMIT_EXCEEDED, "the zlib stream of " + std::to_string(stream.size()) + " bytes is too large to inflate");
    // the DEFLATE data and what follows them (puff stops after the last block and tells how many bytes it used)
    const std::span<const std::byte> deflate = stream.subspan(2);
    const auto* source = reinterpret_cast<const unsigned char*>(deflate.data());

    // the size of the output first (puff with no destination), then the output
    unsigned long out_length = 0;
    unsigned long in_length = static_cast<unsigned long>(deflate.size());
    if (puff(NIL, &out_length, source, &in_length) != 0) throw Failure(AG4_INVALID_STRUCTURE, "the DEFLATE data are damaged");
    if (out_length > limit)
        throw Failure(AG4_LIMIT_EXCEEDED, "the decompressed data of " + std::to_string(out_length) + " bytes exceed the limit of " + std::to_string(limit));
    if (before_allocation) before_allocation(out_length);
    std::vector<std::byte> out(out_length);
    unsigned long out_space = out_length;
    in_length = static_cast<unsigned long>(deflate.size());
    if (puff(reinterpret_cast<unsigned char*>(out.data()), &out_space, source, &in_length) != 0 || out_space != out_length)
        throw Failure(AG4_INVALID_STRUCTURE, "the DEFLATE data are damaged");

    // the Adler-32 follows the DEFLATE data
    const size_t trailer = 2 + in_length;
    if (trailer + 4 > stream.size()) throw Failure(AG4_INVALID_STRUCTURE, "the zlib stream has no Adler-32");
    const uint32_t stored = (static_cast<uint32_t>(stream[trailer]) << 24) | (static_cast<uint32_t>(stream[trailer + 1]) << 16) |
                            (static_cast<uint32_t>(stream[trailer + 2]) << 8) | static_cast<uint32_t>(stream[trailer + 3]);
    if (stored != adler32(out)) throw Failure(AG4_INVALID_STRUCTURE, "the Adler-32 of the decompressed data does not match");
    return out;
}

}  // namespace ag4
