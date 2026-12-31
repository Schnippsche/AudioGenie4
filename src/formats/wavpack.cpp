// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/wavpack.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <cstring>
#include <string>

namespace ag4 {
namespace {

// `at` is a position inside the span: the callers read exactly the bytes they index
uint64_t le(std::span<const std::byte> b, size_t at, size_t n) noexcept {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | static_cast<unsigned>(b[at + i]);
    return v;
}

constexpr uint32_t kRates[15] = {6000, 8000, 9600, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 192000};

}  // namespace

uint32_t wavpack_standard_sample_rate(uint32_t index) noexcept { return index < 15 ? kRates[index] : 0u; }

WavpackBlockHeader parse_wavpack_block_header(std::span<const std::byte> b) {
    if (b.size() < kWavpackHeaderSize) throw Failure(AG4_TRUNCATED, "WavPack: the block header is cut after " + std::to_string(b.size()) + " of 32 bytes", static_cast<int64_t>(b.size()));
    if (std::memcmp(b.data(), "wvpk", 4) != 0) throw Failure(AG4_UNSUPPORTED_FORMAT, "WavPack: the block magic \"wvpk\" is missing", 0);

    WavpackBlockHeader h;
    h.ck_size = static_cast<uint32_t>(le(b, 4, 4));
    if (h.ck_size < kWavpackHeaderSize - 8) throw Failure(AG4_INVALID_STRUCTURE, "WavPack: block size " + std::to_string(h.ck_size) + " is below 24", 4);
    h.block_length = (checked<uint64_t>(h.ck_size) + 8u).value("WavPack: block length");
    h.version = static_cast<uint16_t>(le(b, 8, 2));
    h.version_supported = h.version >= kWavpackMinVersion && h.version <= kWavpackMaxVersion;
    const uint64_t total_low = le(b, 12, 4);
    h.block_index = le(b, 16, 4) | (le(b, 10, 1) << 32);
    h.total_samples = total_low | (le(b, 11, 1) << 32);
    h.total_samples_unknown = total_low == 0xFFFFFFFFu;
    h.block_samples = static_cast<uint32_t>(le(b, 20, 4));
    h.flags = static_cast<uint32_t>(le(b, 24, 4));
    h.crc = static_cast<uint32_t>(le(b, 28, 4));

    const uint32_t f = h.flags;
    const auto bit = [f](unsigned n) { return ((f >> n) & 1u) != 0; };
    h.bytes_per_sample = (f & 3u) + 1u;
    h.mono = bit(2);
    h.hybrid = bit(3);
    h.joint_stereo = bit(4);
    h.cross_decorrelation = bit(5);
    h.hybrid_shaping = bit(6);
    h.float_data = bit(7);
    h.extended_ints = bit(8);
    h.hybrid_bitrate = bit(9);
    h.hybrid_balance = bit(10);
    h.initial_block = bit(11);
    h.final_block = bit(12);
    h.shift = (f >> 13) & 31u;
    h.magnitude = (f >> 18) & 31u;
    h.rate_index = (f >> 23) & 15u;
    h.reserved_bit_27 = bit(27);
    h.has_checksum = bit(28);
    h.iir_shaping = bit(29);
    h.false_stereo = bit(30);
    h.dsd = bit(31);
    return h;
}

uint64_t walk_wavpack_subblocks(std::span<const std::byte> payload, const std::function<void(const WavpackSubBlock&)>& visit) {
    const uint64_t size = payload.size();
    uint64_t pos = 0;
    while (pos < size) {
        const uint64_t remaining = size - pos;
        const unsigned id = static_cast<unsigned>(payload[static_cast<size_t>(pos)]);
        const bool large = (id & 0x80u) != 0;
        const bool odd = (id & 0x40u) != 0;
        const uint64_t head = large ? 4 : 2;
        if (remaining < head) throw Failure(AG4_TRUNCATED, "WavPack: the payload ends inside a sub-block header", static_cast<int64_t>(pos));
        const uint64_t words = large ? le(payload, static_cast<size_t>(pos) + 1, 3) : le(payload, static_cast<size_t>(pos) + 1, 1);
        if (odd && words == 0) throw Failure(AG4_INVALID_STRUCTURE, "WavPack: a sub-block has the odd bit and no data", static_cast<int64_t>(pos));
        const uint64_t padded = (checked<uint64_t>(words) * 2u).value("WavPack: sub-block size");
        const uint64_t total = (checked<uint64_t>(head) + padded).value("WavPack: sub-block size");
        if (total > remaining) throw Failure(AG4_TRUNCATED, "WavPack: a sub-block of " + std::to_string(total) + " bytes runs past the end of the block", static_cast<int64_t>(pos));
        WavpackSubBlock s;
        s.id = static_cast<uint8_t>(id & 0x3Fu);   // the optional bit 0x20 is part of the id (0x26 is the MD5)
        s.optional = (id & 0x20u) != 0;
        s.data = payload.subspan(static_cast<size_t>(pos + head), static_cast<size_t>(padded - (odd ? 1u : 0u)));
        s.offset = pos;
        visit(s);
        pos += total;   // checked above: total <= remaining
    }
    return size;
}

WavpackChannelInfo decode_wavpack_channel_info(std::span<const std::byte> d) {
    const size_t n = d.size();
    if (n == 0 || n > 7) throw Failure(AG4_INVALID_STRUCTURE, "WavPack: channel info of " + std::to_string(n) + " bytes (1 to 7 are valid)");
    WavpackChannelInfo c;
    if (n <= 5) {   // the old form: the count as is, the mask in the remaining bytes
        c.channels = static_cast<uint32_t>(le(d, 0, 1));
        c.mask = static_cast<uint32_t>(le(d, 1, n - 1));
        return c;
    }
    const uint32_t b2 = static_cast<uint32_t>(le(d, 2, 1));
    c.channels = (static_cast<uint32_t>(le(d, 0, 1)) | ((b2 & 0x0Fu) << 8)) + 1u;
    c.streams = (static_cast<uint32_t>(le(d, 1, 1)) | ((b2 & 0xF0u) << 4)) + 1u;
    c.mask = static_cast<uint32_t>(le(d, 3, n - 3));   // bytes 3-5, byte 6 as bits 24-31
    return c;
}

uint32_t decode_wavpack_custom_rate(std::span<const std::byte> d) {
    if (d.size() != 3 && d.size() != 4) throw Failure(AG4_INVALID_STRUCTURE, "WavPack: sample rate sub-block of " + std::to_string(d.size()) + " bytes (3 or 4 are valid)");
    return static_cast<uint32_t>(le(d, 0, d.size()));
}

uint32_t decode_wavpack_dsd_shift(std::span<const std::byte> d) {
    if (d.empty()) throw Failure(AG4_INVALID_STRUCTURE, "WavPack: the DSD sub-block has no data");
    const uint32_t shift = static_cast<uint32_t>(le(d, 0, 1));
    if (shift > 31) throw Failure(AG4_INVALID_STRUCTURE, "WavPack: DSD rate shift " + std::to_string(shift) + " is above 31");
    return shift;
}

std::array<uint8_t, 16> decode_wavpack_md5(std::span<const std::byte> d) {
    if (d.size() != 16) throw Failure(AG4_INVALID_STRUCTURE, "WavPack: MD5 sub-block of " + std::to_string(d.size()) + " bytes (16 are valid)");
    std::array<uint8_t, 16> r{};
    for (size_t i = 0; i < 16; ++i) r[i] = static_cast<uint8_t>(d[i]);
    return r;
}

}  // namespace ag4
