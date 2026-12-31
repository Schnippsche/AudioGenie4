// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/flac_frame.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <vector>

namespace ag4 {

namespace {

constexpr std::array<uint8_t, 256> make_crc8_table() {
    std::array<uint8_t, 256> t{};
    for (unsigned i = 0; i < 256; ++i) {
        unsigned crc = i;
        for (int k = 0; k < 8; ++k) crc = (crc & 0x80u) ? (((crc << 1) ^ 0x07u) & 0xFFu) : ((crc << 1) & 0xFFu);
        t[i] = static_cast<uint8_t>(crc);
    }
    return t;
}

constexpr std::array<uint16_t, 256> make_crc16_table() {
    std::array<uint16_t, 256> t{};
    for (unsigned i = 0; i < 256; ++i) {
        unsigned crc = i << 8;
        for (int k = 0; k < 8; ++k) crc = (crc & 0x8000u) ? (((crc << 1) ^ 0x8005u) & 0xFFFFu) : ((crc << 1) & 0xFFFFu);
        t[i] = static_cast<uint16_t>(crc);
    }
    return t;
}

constexpr auto kCrc8Table = make_crc8_table();
constexpr auto kCrc16Table = make_crc16_table();

// Table 14: block size codes 0b0001-0b0101 and 0b1000-0b1111 (0b0110 and 0b0111 are the uncommon forms, 0b0000 is reserved).
constexpr uint32_t block_size_of_code(unsigned code) noexcept {
    if (code == 1) return 192;
    if (code >= 2 && code <= 5) return 576u << (code - 2);
    return 256u << (code & 7u);   // 8-15
}

// Table 15: sample rate codes 0b0001-0b1011.
constexpr std::array<uint32_t, 12> kSampleRates = {0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000};

// Table 17: bit depth codes 0b001-0b111 (0b000 refers to STREAMINFO, 0b011 is reserved).
constexpr std::array<uint8_t, 8> kBitDepths = {0, 8, 12, 0, 16, 20, 24, 32};

constexpr size_t kBlock = 64 * 1024;

unsigned at(std::span<const std::byte> b, size_t i) noexcept { return std::to_integer<unsigned>(b[i]); }

}  // namespace

uint8_t flac_crc8(std::span<const std::byte> bytes) noexcept {
    uint8_t crc = 0;
    for (std::byte b : bytes) crc = kCrc8Table[crc ^ std::to_integer<unsigned>(b)];
    return crc;
}

uint16_t flac_crc16_update(uint16_t crc, std::span<const std::byte> bytes) noexcept {
    for (std::byte b : bytes) crc = static_cast<uint16_t>((crc << 8) ^ kCrc16Table[(crc >> 8) ^ std::to_integer<unsigned>(b)]);
    return crc;
}

uint16_t flac_crc16(std::span<const std::byte> bytes) noexcept { return flac_crc16_update(0, bytes); }

std::optional<FlacFrameHeader> parse_flac_frame_header(std::span<const std::byte> b, const FlacStreamValues& stream) noexcept {
    if (b.size() < 6) return std::nullopt;   // 4 bytes, a coded number of at least one byte, the CRC-8
    if (at(b, 0) != 0xFF || (at(b, 1) & 0xFEu) != 0xF8u) return std::nullopt;
    FlacFrameHeader h;
    h.variable = (at(b, 1) & 1u) != 0;
    const unsigned block_code = at(b, 2) >> 4, rate_code = at(b, 2) & 15u;
    const unsigned channel_code = at(b, 3) >> 4, depth_code = (at(b, 3) >> 1) & 7u;
    if ((at(b, 3) & 1u) != 0) return std::nullopt;   // the reserved bit
    if (block_code == 0 || rate_code == 15 || channel_code > 10 || depth_code == 3) return std::nullopt;

    // the coded number (9.1.5): UTF-8 like, 1 to 7 bytes
    size_t pos = 4;
    const unsigned lead = at(b, pos);
    unsigned n = 1;
    uint64_t number = lead;
    if (lead >= 0x80) {
        if (lead < 0xC0 || lead == 0xFF) return std::nullopt;   // a continuation byte, or 0xFF
        n = static_cast<unsigned>(std::countl_one(static_cast<uint8_t>(lead)));   // 2-7
        number = lead & ((1u << (7 - n)) - 1u);
        if (b.size() < pos + n + 1) return std::nullopt;
        for (unsigned i = 1; i < n; ++i) {
            const unsigned c = at(b, pos + i);
            if ((c & 0xC0u) != 0x80u) return std::nullopt;
            number = (number << 6) | (c & 0x3Fu);
        }
        // RFC 9639 9.1.5 decodes as RFC 3629 section 3 does, which refuses overlong forms: each length starts where the shorter one ends
        static constexpr uint64_t kSmallest[8] = {0, 0, 0x80, 0x800, 0x10000, 0x200000, 0x4000000, 0x80000000};
        if (number < kSmallest[n]) return std::nullopt;
    }
    if (!h.variable && number >= (uint64_t{1} << 31)) return std::nullopt;   // a frame number has 31 bits
    pos += n;                                                                // a sample number has at most 36 bits by the 7-byte form
    h.number = number;

    // the block size
    if (block_code == 6 || block_code == 7) {
        const size_t width = block_code == 6 ? 1 : 2;
        if (b.size() < pos + width + 1) return std::nullopt;
        uint32_t v = 0;
        for (size_t i = 0; i < width; ++i) v = (v << 8) | at(b, pos + i);
        pos += width;
        h.block_size = v + 1;
        if (h.block_size == 65536) return std::nullopt;   // forbidden (9.1.6)
    } else {
        h.block_size = block_size_of_code(block_code);
    }

    // the sample rate
    if (rate_code >= 1 && rate_code <= 11) {
        h.sample_rate = kSampleRates[rate_code];
    } else if (rate_code == 0) {
        if (stream.sample_rate == 0) return std::nullopt;
        h.sample_rate = stream.sample_rate;
    } else {   // 12: kHz in 8 bits, 13: Hz in 16 bits, 14: Hz / 10 in 16 bits
        const size_t width = rate_code == 12 ? 1 : 2;
        if (b.size() < pos + width + 1) return std::nullopt;
        uint32_t v = 0;
        for (size_t i = 0; i < width; ++i) v = (v << 8) | at(b, pos + i);
        pos += width;
        h.sample_rate = rate_code == 12 ? v * 1000u : rate_code == 13 ? v : v * 10u;
    }

    // the channel assignment (table 16)
    h.channel_code = static_cast<uint8_t>(channel_code);
    h.channels = static_cast<uint8_t>(channel_code <= 7 ? channel_code + 1 : 2);

    // the bit depth (table 17)
    if (depth_code == 0) {
        if (stream.bits == 0) return std::nullopt;
        h.bits = stream.bits;
    } else {
        h.bits = kBitDepths[depth_code];
    }

    if (b.size() < pos + 1) return std::nullopt;
    if (flac_crc8(b.first(pos)) != at(b, pos)) return std::nullopt;
    h.length = static_cast<uint32_t>(pos + 1);

    if (h.variable) {
        h.first_sample = h.number;
    } else {
        const uint32_t fixed = (stream.min_block != 0 && stream.min_block == stream.max_block) ? stream.min_block : h.block_size;
        h.first_sample = h.number * fixed;   // number < 2^31 and fixed < 2^17: no overflow
    }
    return h;
}

std::optional<FlacFramePosition> find_last_flac_frame(const ByteSource& src, uint64_t begin, uint64_t end, const FlacFrameHeader& first,
                                                      const FlacStreamValues& stream, uint64_t max_scan, Budget& budget) {
    end = std::min(end, src.size());
    if (begin >= end) return std::nullopt;
    const uint64_t low = (end - begin > max_scan) ? end - max_scan : begin;   // the lowest position to examine
    std::vector<std::byte> buf;
    uint64_t hi = end;   // the positions in [lo, hi) are examined next
    while (hi > low) {
        const uint64_t lo = (hi - low > kBlock) ? hi - kBlock : low;
        budget.scanned(hi - lo);
        const uint64_t read_end = std::min<uint64_t>(end, hi + kFlacMaxHeaderLength - 1);   // a header that starts below hi may reach past it
        buf.resize(static_cast<size_t>(read_end - lo));
        const size_t got = src.read_at(lo, buf);
        for (uint64_t p = hi; p-- > lo;) {
            const size_t i = static_cast<size_t>(p - lo);
            if (i + 1 >= got) continue;
            if (buf[i] != std::byte{0xFF} || (std::to_integer<unsigned>(buf[i + 1]) & 0xFEu) != 0xF8u) continue;
            const size_t avail = std::min<size_t>(got - i, kFlacMaxHeaderLength);
            const auto h = parse_flac_frame_header(std::span<const std::byte>(buf).subspan(i, avail), stream);
            // only the blocking strategy is constant in a stream (RFC 9639 9.1: "MUST NOT change"); sample rate, channels and bit depth may
            // change from frame to frame (9: "a decoder MAY choose to stop decoding on such a change"; M2.6b deviation 9, owner 2026-10-11)
            if (!h || h->variable != first.variable) continue;
            budget.structure_found();
            return FlacFramePosition{p, *h};
        }
        hi = lo;
    }
    return std::nullopt;
}

bool flac_frame_ends_at(const ByteSource& src, uint64_t frame_start, uint64_t frame_end, Budget& budget) {
    if (frame_end > src.size() || frame_end < frame_start || frame_end - frame_start < 6) return false;
    const uint64_t body_end = frame_end - 2;   // the CRC-16 covers everything before the last two bytes
    std::vector<std::byte> buf(static_cast<size_t>(std::min<uint64_t>(kBlock, frame_end - frame_start)));
    uint16_t crc = 0;
    for (uint64_t p = frame_start; p < body_end;) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(buf.size(), body_end - p));
        budget.scanned(n);
        if (src.read_at(p, std::span<std::byte>(buf).first(n)) != n) return false;
        if (p == frame_start && (buf[0] != std::byte{0xFF} || (std::to_integer<unsigned>(buf[1]) & 0xFEu) != 0xF8u)) return false;
        crc = flac_crc16_update(crc, std::span<const std::byte>(buf).first(n));
        p += n;
    }
    std::byte tail[2];
    if (src.read_at(body_end, tail) != 2) return false;
    return ((std::to_integer<unsigned>(tail[0]) << 8) | std::to_integer<unsigned>(tail[1])) == crc;
}

namespace {

// The bits of [begin, limit) of a source, most significant bit first (RFC 9639 2), read in blocks of 64 KiB on demand.  Every call fails (false)
// instead of reading past the limit.
class FrameBits {
public:
    FrameBits(const ByteSource& src, uint64_t begin_byte, uint64_t limit, Budget& budget) noexcept
        : src_(src), limit_(limit), budget_(budget), bit_(begin_byte * 8) {}

    uint64_t position() const noexcept { return bit_; }   // in bits

    bool read(unsigned n, uint64_t& value) {   // n <= 64
        value = 0;
        while (n > 0) {
            if (!load(bit_ >> 3)) return false;
            const unsigned byte = std::to_integer<unsigned>(buf_[static_cast<size_t>((bit_ >> 3) - base_)]);
            const unsigned avail = 8 - static_cast<unsigned>(bit_ & 7);
            const unsigned take = std::min(avail, n);
            value = (value << take) | ((byte >> (avail - take)) & ((1u << take) - 1));
            bit_ += take;
            n -= take;
        }
        return true;
    }

    bool skip(uint64_t n) noexcept {
        if (n > limit_ * 8 - bit_) return false;
        bit_ += n;
        return true;
    }

    // Zero bits up to a one bit (consumed): their count.  Ends at the limit at the latest.
    bool unary(uint64_t& count) {
        count = 0;
        for (;;) {
            if (!load(bit_ >> 3)) return false;
            const unsigned off = static_cast<unsigned>(bit_ & 7);
            const unsigned rest = std::to_integer<unsigned>(buf_[static_cast<size_t>((bit_ >> 3) - base_)]) & (0xFFu >> off);
            if (rest == 0) {
                count += 8 - off;
                bit_ += 8 - off;
                continue;
            }
            const unsigned zeros = (7 - off) - (static_cast<unsigned>(std::bit_width(rest)) - 1);
            count += zeros;
            bit_ += zeros + 1;
            return true;
        }
    }

private:
    bool load(uint64_t byte) {
        if (byte >= limit_) return false;
        if (byte >= base_ && byte - base_ < have_) return true;
        base_ = byte;
        buf_.resize(static_cast<size_t>(std::min<uint64_t>(kBlock, limit_ - byte)));
        budget_.scan_bytes.add(buf_.size());
        have_ = src_.read_at(base_, buf_);
        return have_ > 0;
    }

    const ByteSource& src_;
    uint64_t limit_;
    Budget& budget_;
    std::vector<std::byte> buf_;
    uint64_t base_ = 0;
    size_t have_ = 0;
    uint64_t bit_;
};

// The residual of a FIXED or LPC subframe (9.2.7): the coding method, the partition order, the partitions with their Rice parameter or escape
// code.  Only the lengths are followed.
bool skip_residual(FrameBits& r, uint32_t block_size, unsigned order) {
    uint64_t method = 0, partition_order = 0;
    if (!r.read(2, method) || method > 1) return false;   // 0b10 and 0b11 are reserved
    const unsigned parameter_bits = method == 0 ? 4 : 5;
    const uint64_t escape = (1u << parameter_bits) - 1;
    if (!r.read(4, partition_order)) return false;
    const uint32_t per_partition = block_size >> partition_order;
    // RFC 9639 9.2.7: the block size MUST be evenly divisible by the number of partitions, and (block size >> partition order) MUST be larger
    // than the predictor order
    if ((per_partition << partition_order) != block_size || per_partition <= order) return false;
    for (uint64_t part = 0; part < (uint64_t{1} << partition_order); ++part) {
        const uint64_t count = per_partition - (part == 0 ? order : 0);
        uint64_t parameter = 0;
        if (!r.read(parameter_bits, parameter)) return false;
        if (parameter == escape) {
            uint64_t width = 0;
            if (!r.read(5, width) || !r.skip(width * count)) return false;
            continue;
        }
        for (uint64_t i = 0; i < count; ++i) {
            uint64_t quotient = 0;
            if (!r.unary(quotient) || !r.skip(parameter)) return false;
        }
    }
    return true;
}

}  // namespace

std::optional<uint64_t> flac_frame_end(const ByteSource& src, uint64_t offset, const FlacFrameHeader& h, uint64_t limit, Budget& budget) {
    limit = std::min(limit, src.size());
    if (offset > limit || h.length > limit - offset) return std::nullopt;
    FrameBits r(src, offset + h.length, limit, budget);
    const uint32_t n = h.block_size;
    for (unsigned ch = 0; ch < h.channels; ++ch) {
        // the side channel of the stereo decorrelation codes has one bit more (9.2.3): left-side and mid-side the second, side-right the first
        unsigned bps = h.bits;
        if (((h.channel_code == 8 || h.channel_code == 10) && ch == 1) || (h.channel_code == 9 && ch == 0)) ++bps;
        uint64_t zero = 0, type = 0, wasted_flag = 0;
        if (!r.read(1, zero) || zero != 0 || !r.read(6, type) || !r.read(1, wasted_flag)) return std::nullopt;
        if (wasted_flag) {
            uint64_t k = 0;   // the wasted bits minus one
            if (!r.unary(k) || k + 1 >= bps) return std::nullopt;
            bps -= static_cast<unsigned>(k + 1);
        }
        if (type == 0) {   // CONSTANT: one sample
            if (!r.skip(bps)) return std::nullopt;
        } else if (type == 1) {   // VERBATIM: every sample
            if (!r.skip(uint64_t{bps} * n)) return std::nullopt;
        } else if ((type >= 8 && type <= 12) || type >= 32) {   // FIXED order 0-4, LPC order 1-32
            const unsigned order = type <= 12 ? static_cast<unsigned>(type - 8) : static_cast<unsigned>(type - 31);
            if (!r.skip(uint64_t{order} * bps)) return std::nullopt;   // the warm-up samples
            if (type >= 32) {
                uint64_t precision = 0, shift = 0;
                if (!r.read(4, precision) || precision == 15) return std::nullopt;   // 0b1111 is forbidden
                if (!r.read(5, shift) || (shift & 0x10) != 0) return std::nullopt;     // a negative shift is forbidden
                if (!r.skip(uint64_t{order} * (precision + 1))) return std::nullopt;  // the coefficients
            }
            if (!skip_residual(r, n, order)) return std::nullopt;
        } else {
            return std::nullopt;   // reserved
        }
    }
    // the zero bits up to the byte boundary (9.3), then the footer
    const unsigned pad = static_cast<unsigned>((8 - (r.position() & 7)) & 7);
    uint64_t bits = 0;
    if (!r.read(pad, bits) || bits != 0) return std::nullopt;
    const uint64_t body_end = r.position() / 8;
    if (limit - body_end < 2) return std::nullopt;
    // the CRC-16 over everything in front of the footer
    std::vector<std::byte> buf(static_cast<size_t>(std::min<uint64_t>(kBlock, body_end + 2 - offset)));
    uint16_t crc = 0;
    for (uint64_t p = offset; p < body_end;) {
        const size_t len = static_cast<size_t>(std::min<uint64_t>(buf.size(), body_end - p));
        budget.scan_bytes.add(len);
        if (src.read_at(p, std::span<std::byte>(buf).first(len)) != len) return std::nullopt;
        crc = flac_crc16_update(crc, std::span<const std::byte>(buf).first(len));
        p += len;
    }
    std::byte tail[2];
    if (src.read_at(body_end, tail) != 2) return std::nullopt;
    if (((std::to_integer<unsigned>(tail[0]) << 8) | std::to_integer<unsigned>(tail[1])) != crc) return std::nullopt;
    return body_end + 2;
}

}  // namespace ag4
