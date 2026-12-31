// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/tta.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "io/block_cache.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace ag4 {
namespace {

constexpr std::array<uint32_t, 256> make_crc_table() {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        t[i] = c;
    }
    return t;
}
constexpr std::array<uint32_t, 256> kCrcTable = make_crc_table();

uint16_t u16(std::span<const std::byte> b, size_t at) { return static_cast<uint16_t>(static_cast<uint32_t>(b[at]) | static_cast<uint32_t>(b[at + 1]) << 8); }
uint32_t u32(std::span<const std::byte> b, size_t at) { return static_cast<uint32_t>(u16(b, at)) | static_cast<uint32_t>(u16(b, at + 2)) << 16; }

}  // namespace

uint32_t crc32_of(std::span<const std::byte> data, uint32_t crc) noexcept {
    crc = ~crc;
    for (const std::byte b : data) crc = kCrcTable[(crc ^ static_cast<uint32_t>(b)) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

TtaHeader parse_tta_header(std::span<const std::byte> data) {
    if (data.size() >= 4 && std::memcmp(data.data(), "TTA2", 4) == 0) throw Failure(AG4_UNSUPPORTED_FORMAT, "a TTA2 file: only TTA1 is read, TTA2 is a draft", 0, "header");
    if (data.size() < 4 || std::memcmp(data.data(), "TTA1", 4) != 0) throw Failure(AG4_UNSUPPORTED_FORMAT, "no \"TTA1\" behind the tags at the start", 0, "header");
    if (data.size() < kTtaHeaderSize)
        throw Failure(AG4_TRUNCATED, "the TTA header has 22 bytes, the file only " + std::to_string(data.size()), 0, "header");
    TtaHeader h;
    h.format = u16(data, 4);
    h.channels = u16(data, 6);
    h.bits = u16(data, 8);
    h.rate = u32(data, 10);
    h.samples = u32(data, 14);
    h.crc_ok = u32(data, 18) == crc32_of(data.first(18));
    return h;
}

uint64_t tta_frame_count(uint32_t rate, uint32_t samples) noexcept {
    if (rate == 0 || samples == 0) return 0;
    const uint64_t length = uint64_t{256} * rate / 245;   // at least 1
    return (samples + length - 1) / length;
}

TtaTable read_tta_table(const ByteSource& src, uint64_t start, const TtaHeader& header, Budget& budget) {
    TtaTable t;
    t.begin = t.end = start + kTtaHeaderSize;   // the header is in the file
    const uint64_t bytes = tta_frame_count(header.rate, header.samples) * 4;   // below 2^34
    if (bytes == 0) return t;
    if (!checked_add(t.begin, bytes + 4, t.end) || t.end > src.size()) {
        t.state = TtaTableState::Cut;
        return t;
    }
    if (bytes > kTtaMaxTable) {
        t.state = TtaTableState::TooLarge;
        return t;
    }
    uint64_t end = t.end;
    bool fits = true;
    uint32_t crc = 0;
    constexpr uint64_t kPiece = uint64_t{64} * 1024;
    for (uint64_t at = 0; at < bytes;) {
        const Chunk c = read_chunk(src, t.begin + at, static_cast<size_t>(std::min(kPiece, bytes - at)));
        budget.scan_bytes.add(c.data.size());
        const size_t whole = c.data.size() / 4 * 4;
        if (whole == 0) {   // the source gives fewer bytes than its size
            t.state = TtaTableState::Cut;
            return t;
        }
        const std::span<const std::byte> part(c.data.data(), whole);
        crc = crc32_of(part, crc);
        for (size_t i = 0; i < whole; i += 4) fits = fits && checked_add(end, uint64_t{u32(part, i)}, end);
        at += whole;
    }
    const Chunk stored = read_chunk(src, t.begin + bytes, 4);
    if (stored.data.size() < 4 || u32(stored.data, 0) != crc) {
        t.state = TtaTableState::WrongCrc;
        return t;
    }
    t.state = TtaTableState::Ok;
    if (fits) t.frames_end = end;
    return t;
}

}  // namespace ag4
