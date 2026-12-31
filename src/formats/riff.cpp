// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/riff.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <algorithm>
#include <string>

namespace ag4 {
namespace {

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }

bool is_alnum(unsigned c) noexcept { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

uint32_t read32(const std::byte* p, ChunkOrder order) noexcept {
    const uint32_t a = u8(p[0]), b = u8(p[1]), c = u8(p[2]), d = u8(p[3]);
    return order == ChunkOrder::Little ? (a | (b << 8) | (c << 16) | (d << 24)) : ((a << 24) | (b << 16) | (c << 8) | d);
}

}  // namespace

bool valid_chunk_id(std::span<const std::byte, 4> id, ChunkAlphabet alphabet) noexcept {
    // ChunkAlphabet::Riff documents RIFF 1.0 (1991) and is tested, but no reader uses it any more (deviation 8: the RIFF forms use Iff).
    // Both alphabets: the first character is not a blank, and once a blank has appeared only blanks follow.
    if (alphabet == ChunkAlphabet::Aiff) {
        bool all_blank = true;
        for (size_t i = 0; i < 4; ++i) all_blank = all_blank && u8(id[i]) == ' ';
        if (all_blank) return true;
    }
    bool blank_seen = false;
    for (size_t i = 0; i < 4; ++i) {
        const unsigned c = u8(id[i]);
        if (c == ' ') {
            if (i == 0) return false;
            blank_seen = true;
            continue;
        }
        if (blank_seen) return false;
        if (alphabet == ChunkAlphabet::Riff ? !is_alnum(c) : (c < 0x20 || c > 0x7E)) return false;
    }
    return true;
}

std::optional<uint64_t> id3v1_of_cut_form(const ByteSource& src, uint64_t start, const ChunkWalk& walk) {
    constexpr uint64_t kTagSize = 128;
    if (src.size() < start || src.size() - start < 12 + kTagSize) return std::nullopt;
    const uint64_t tag = src.size() - kTagSize;
    const Chunk c = read_chunk(src, tag, 3);
    if (c.data.size() != 3 || u8(c.data[0]) != 'T' || u8(c.data[1]) != 'A' || u8(c.data[2]) != 'G') return std::nullopt;
    for (const RiffChunk& r : walk.chunks)
        if (!r.clamped && r.payload.end() > tag) return std::nullopt;
    return tag;
}

ChunkWalk walk_chunks(const ByteSource& src, uint64_t begin, uint64_t end, ChunkOrder order, ChunkAlphabet alphabet, uint32_t max_chunks,
                      Budget& budget, const std::function<uint64_t(const std::array<char, 4>&, uint32_t)>& size_of) {
    ChunkWalk walk;
    end = std::min(end, src.size());
    uint64_t pos = begin;
    for (;;) {
        if (pos >= end) {   // also a pad byte at or beyond `end`: the last chunk simply lacks it
            walk.end = end;
            break;
        }
        if (end - pos < 8) {
            walk.end = pos;
            walk.stopped_early = true;
            break;
        }
        budget.scan_bytes.add(8);
        const Chunk h = read_chunk(src, pos, 8);
        if (h.data.size() < 8 || !valid_chunk_id(std::span<const std::byte, 4>(h.data.data(), 4), alphabet)) {
            walk.end = pos;
            walk.stopped_early = true;
            break;
        }
        if (walk.chunks.size() >= max_chunks) throw Failure(AG4_LIMIT_EXCEEDED, "more than " + std::to_string(max_chunks) + " chunks", static_cast<int64_t>(pos));
        budget.memory.add(memory_bytes<RiffChunk>());   // every chunk of the walk is kept, the clamped last one included

        RiffChunk c;
        for (size_t i = 0; i < 4; ++i) c.id[i] = static_cast<char>(u8(h.data[i]));
        const uint32_t size32 = read32(h.data.data() + 4, order);
        c.declared = size_of ? size_of(c.id, size32) : size32;
        c.header = {pos, 8};
        const uint64_t payload_at = pos + 8;   // pos + 8 <= end <= size of the source
        const uint64_t room = end - payload_at;
        if (c.declared > room) {
            c.clamped = true;
            c.payload = {payload_at, room};
            walk.chunks.push_back(c);
            walk.end = end;
            break;
        }
        c.payload = {payload_at, c.declared};
        walk.chunks.push_back(c);
        // The next chunk: behind the payload and, for an odd size, one pad byte (counted from the chunk, see the header).
        uint64_t next = 0;
        if (!checked_add(payload_at, c.declared, next) || !checked_add(next, c.declared & 1, next)) {
            walk.end = end;
            break;
        }
        pos = next;
    }
    return walk;
}

std::optional<uint32_t> ext80_sample_rate(std::span<const std::byte, 10> b) {
    const unsigned sign_exp = (u8(b[0]) << 8) | u8(b[1]);
    uint64_t mantissa = 0;
    for (int i = 2; i < 10; ++i) mantissa = (mantissa << 8) | u8(b[static_cast<size_t>(i)]);
    if (sign_exp & 0x8000) return std::nullopt;                                                     // negative
    if ((sign_exp & 0x7FFF) == 0x7FFF || mantissa == 0 || !(mantissa >> 63)) return std::nullopt;  // NaN, infinity, zero, denormal, unnormal
    const int exp = static_cast<int>(sign_exp & 0x7FFF) - 16383;
    if (exp < 0 || exp > 31) return std::nullopt;                                                   // below 1 Hz or 2^32 and above
    const int shift = 63 - exp;
    const uint64_t whole = mantissa >> shift;
    const uint64_t rest = mantissa & ((1ull << shift) - 1);
    const uint64_t rate = whole + (rest >= (1ull << (shift - 1)) ? 1 : 0);
    return rate > UINT32_MAX ? std::nullopt : std::optional<uint32_t>(static_cast<uint32_t>(rate));
}

}  // namespace ag4
