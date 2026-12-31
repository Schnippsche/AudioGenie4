// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic native FLAC streams for the tests.  Every byte layout here is written from RFC 9639 (Free Lossless Audio Codec, IETF, December
// 2024: sections 6, 8 and 9 and the examples of appendix D), RFC 1321 (MD5) and the Xiph Vorbis comment specification, never from src/, and the
// builder is checked against FFmpeg's ffprobe and the reference decoder `flac` (libFLAC) through tools/check/flac_reference.py --selftest, so
// that "a valid file" is not defined by the library alone (lesson L10).
//
// The frames use CONSTANT, VERBATIM, FIXED and LPC subframes; the residual of the predictors is the exact difference to the prediction, Rice
// coded (with escaped partitions on request).  The frames are complete and decodable, and the samples are known exactly, so that the decoder
// can prove them through the STREAMINFO MD5.  Channel samples given to frame() are always the left/right (decoded) samples; for the stereo
// decorrelation codes 8-10 the builder derives the side (and mid) channel itself (RFC 9639 4.2).

#include "io/source.hpp"
#include "support/riff_builder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace testsupport::flacb {

using Bytes = std::vector<std::byte>;
using testsupport::riffb::SparseSource;

namespace detail {

inline void put_be(Bytes& b, uint64_t v, int n) {
    for (int i = n - 1; i >= 0; --i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void put_le(Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void put_text(Bytes& b, std::string_view s) {
    for (char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
}
inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }

}  // namespace detail

// ---- bits

// MSB first, as FLAC (RFC 9639 2).
class BitWriter {
public:
    void put(uint64_t value, unsigned bits) {
        for (unsigned i = bits; i-- > 0;) put_bit(static_cast<unsigned>((value >> i) & 1u));
    }
    // A signed two's complement number of `bits` bits.
    void put_signed(int64_t value, unsigned bits) { put(static_cast<uint64_t>(value) & (bits >= 64 ? ~0ull : ((1ull << bits) - 1)), bits); }
    // `count` zero bits, then a one bit (unary, RFC 9639 9.2.2).
    void put_unary(unsigned count) {
        for (unsigned i = 0; i < count; ++i) put_bit(0);
        put_bit(1);
    }
    void align() {
        while (used_ != 0) put_bit(0);
    }
    size_t bit_count() const { return out_.size() * 8 + used_; }
    // The bytes written so far (the partial byte, if any, is padded with zero bits).
    Bytes bytes() const {
        Bytes r = out_;
        if (used_ != 0) r.push_back(static_cast<std::byte>(cur_ << (8 - used_)));
        return r;
    }

private:
    void put_bit(unsigned bit) {
        cur_ = (cur_ << 1) | (bit & 1u);
        if (++used_ == 8) {
            out_.push_back(static_cast<std::byte>(cur_));
            cur_ = 0;
            used_ = 0;
        }
    }
    Bytes out_;
    unsigned cur_ = 0;
    unsigned used_ = 0;
};

// ---- checksums, bitwise from the polynomials (no tables)

// CRC-8: x^8 + x^2 + x + 1 (0x07), initial 0 (RFC 9639 9.1.8).
inline uint8_t crc8(const Bytes& data, size_t from = 0, size_t to = size_t(-1)) {
    to = std::min(to, data.size());
    unsigned crc = 0;
    for (size_t i = from; i < to; ++i) {
        crc ^= std::to_integer<unsigned>(data[i]);
        for (int k = 0; k < 8; ++k) crc = (crc & 0x80u) ? (((crc << 1) ^ 0x07u) & 0xFFu) : ((crc << 1) & 0xFFu);
    }
    return static_cast<uint8_t>(crc);
}

// CRC-16: x^16 + x^15 + x^2 + 1 (0x8005), initial 0 (RFC 9639 9.3).
inline uint16_t crc16(const Bytes& data, size_t from = 0, size_t to = size_t(-1)) {
    to = std::min(to, data.size());
    unsigned crc = 0;
    for (size_t i = from; i < to; ++i) {
        crc ^= std::to_integer<unsigned>(data[i]) << 8;
        for (int k = 0; k < 8; ++k) crc = (crc & 0x8000u) ? (((crc << 1) ^ 0x8005u) & 0xFFFFu) : ((crc << 1) & 0xFFFFu);
    }
    return static_cast<uint16_t>(crc);
}

// MD5 (RFC 1321), 16 bytes.
inline std::array<uint8_t, 16> md5(const Bytes& message) {
    static const unsigned shifts[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t k[64];
    for (int i = 0; i < 64; ++i) k[i] = static_cast<uint32_t>(std::fabs(std::sin(static_cast<double>(i + 1))) * 4294967296.0);   // RFC 1321 3.4
    uint32_t a0 = 0x67452301u, b0 = 0xefcdab89u, c0 = 0x98badcfeu, d0 = 0x10325476u;
    Bytes m = message;
    const uint64_t bit_length = static_cast<uint64_t>(message.size()) * 8;
    m.push_back(std::byte{0x80});
    while (m.size() % 64 != 56) m.push_back(std::byte{0});
    detail::put_le(m, bit_length, 8);
    for (size_t chunk = 0; chunk < m.size(); chunk += 64) {
        uint32_t w[16];
        for (int i = 0; i < 16; ++i) {
            w[i] = 0;
            for (int j = 3; j >= 0; --j) w[i] = (w[i] << 8) | std::to_integer<uint32_t>(m[chunk + static_cast<size_t>(i * 4 + j)]);
        }
        uint32_t a = a0, b = b0, c = c0, d = d0;
        for (unsigned i = 0; i < 64; ++i) {
            uint32_t f;
            unsigned g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) % 16;
            }
            f = f + a + k[i] + w[g];
            a = d;
            d = c;
            c = b;
            b = b + ((f << shifts[i]) | (f >> (32 - shifts[i])));
        }
        a0 += a;
        b0 += b;
        c0 += c;
        d0 += d;
    }
    std::array<uint8_t, 16> out{};
    const uint32_t words[4] = {a0, b0, c0, d0};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[static_cast<size_t>(i * 4 + j)] = static_cast<uint8_t>((words[i] >> (8 * j)) & 0xFF);
    return out;
}

// The MD5 of RFC 9639 8.2: all samples of all channels interleaved, signed little endian, each sample sign-extended to whole bytes.
// `samples` is per channel.
inline std::array<uint8_t, 16> md5_of_samples(const std::vector<std::vector<int32_t>>& samples, unsigned bits) {
    Bytes message;
    const unsigned bytes_per_sample = (bits + 7) / 8;
    const size_t n = samples.empty() ? 0 : samples[0].size();
    for (size_t i = 0; i < n; ++i)
        for (const auto& channel : samples) detail::put_le(message, static_cast<uint64_t>(static_cast<int64_t>(channel[i])), static_cast<int>(bytes_per_sample));
    return md5(message);
}

// ---- the coded number (RFC 9639 9.1.5, table 18): UTF-8 like, extended to 7 bytes (36 bits)

inline Bytes encode_number(uint64_t v) {
    int n;
    if (v <= 0x7F)
        n = 1;
    else if (v <= 0x7FF)
        n = 2;
    else if (v <= 0xFFFF)
        n = 3;
    else if (v <= 0x1FFFFF)
        n = 4;
    else if (v <= 0x3FFFFFF)
        n = 5;
    else if (v <= 0x7FFFFFFF)
        n = 6;
    else if (v <= 0xFFFFFFFFFull)
        n = 7;
    else
        throw std::invalid_argument("coded number above 36 bits");
    Bytes out;
    if (n == 1) {
        out.push_back(static_cast<std::byte>(v));
        return out;
    }
    const unsigned lead_ones = static_cast<unsigned>(n);                 // n one bits, a zero bit, then 7-n payload bits
    const unsigned prefix = (0xFFu << (8 - lead_ones)) & 0xFFu;
    const unsigned first_payload_bits = 7u - lead_ones;
    out.push_back(static_cast<std::byte>(prefix | (static_cast<unsigned>(v >> (6u * (lead_ones - 1))) & ((1u << first_payload_bits) - 1u))));
    for (int i = n - 2; i >= 0; --i) out.push_back(static_cast<std::byte>(0x80u | static_cast<unsigned>((v >> (6 * i)) & 0x3F)));
    return out;
}

// ---- the metadata blocks

struct Block {
    uint8_t type = 0;
    Bytes payload;
    std::optional<uint32_t> declared_size;   // a size field that differs from the payload on purpose
    std::optional<bool> last;                // the last-block flag; unset: stream() sets it on the final block only
};

inline Block block(uint8_t type, Bytes payload, std::optional<bool> last = {}, std::optional<uint32_t> declared_size = {}) {
    return Block{type, std::move(payload), declared_size, last};
}

inline Bytes block_bytes(const Block& b, bool last) {
    Bytes out;
    out.push_back(static_cast<std::byte>((last ? 0x80u : 0u) | (b.type & 0x7Fu)));
    detail::put_be(out, b.declared_size ? *b.declared_size : static_cast<uint32_t>(b.payload.size()), 3);
    detail::append(out, b.payload);
    return out;
}

// "fLaC", the blocks (the last-flag set on the final one unless a block says otherwise), then the frames.
inline Bytes stream(const std::vector<Block>& blocks, const Bytes& frames = {}) {
    Bytes out;
    detail::put_text(out, "fLaC");
    for (size_t i = 0; i < blocks.size(); ++i) detail::append(out, block_bytes(blocks[i], blocks[i].last ? *blocks[i].last : i + 1 == blocks.size()));
    detail::append(out, frames);
    return out;
}

struct StreamInfo {
    uint32_t min_block = 4096, max_block = 4096;   // 16 bit each
    uint32_t min_frame = 0, max_frame = 0;         // 24 bit each, 0 = unknown
    uint32_t rate = 44100;                         // 20 bit
    unsigned channels = 2;                         // 1-8, stored minus 1 in 3 bits
    unsigned bits = 16;                            // 4-32, stored minus 1 in 5 bits
    uint64_t total_samples = 0;                    // 36 bit, 0 = unknown
    std::array<uint8_t, 16> md5{};                 // 0 = unknown
};

// The 34 bytes of RFC 9639 8.2, bit packed.
inline Bytes streaminfo(const StreamInfo& si) {
    BitWriter w;
    w.put(si.min_block, 16);
    w.put(si.max_block, 16);
    w.put(si.min_frame, 24);
    w.put(si.max_frame, 24);
    w.put(si.rate, 20);
    w.put(si.channels - 1, 3);
    w.put(si.bits - 1, 5);
    w.put(si.total_samples, 36);
    Bytes out = w.bytes();
    for (uint8_t b : si.md5) out.push_back(static_cast<std::byte>(b));
    return out;
}
inline Block streaminfo_block(const StreamInfo& si) { return block(0, streaminfo(si)); }

inline Block padding(size_t n) { return block(1, Bytes(n, std::byte{0})); }

// APPLICATION: a 4-character ID and data.
inline Block application(std::string_view id, const Bytes& data) {
    Bytes p;
    detail::put_text(p, id.substr(0, 4));
    for (size_t i = id.size(); i < 4; ++i) p.push_back(std::byte{' '});
    detail::append(p, data);
    return block(2, std::move(p));
}

struct SeekPoint {
    uint64_t sample = 0;      // 0xFFFFFFFFFFFFFFFF: a placeholder
    uint64_t offset = 0;      // from the first byte of the first frame header
    uint16_t samples = 0;     // in the target frame
};
inline SeekPoint placeholder_seek_point() { return SeekPoint{~0ull, 0, 0}; }

// SEEKTABLE: 18 bytes per point (RFC 9639 8.5.1).
inline Block seektable(const std::vector<SeekPoint>& points) {
    Bytes p;
    for (const SeekPoint& s : points) {
        detail::put_be(p, s.sample, 8);
        detail::put_be(p, s.offset, 8);
        detail::put_be(p, s.samples, 2);
    }
    return block(3, std::move(p));
}

// VORBIS_COMMENT (RFC 9639 8.6): vendor length and string, field count, fields each with a length; all lengths 32 bit little endian.  The fields
// are the raw strings ("NAME=value"), so that broken ones can be built; `declared_count` overrides the field count.
inline Block vorbis_comment(std::string_view vendor, const std::vector<std::string>& fields, std::optional<uint32_t> declared_count = {}) {
    Bytes p;
    detail::put_le(p, vendor.size(), 4);
    detail::put_text(p, vendor);
    detail::put_le(p, declared_count ? *declared_count : static_cast<uint32_t>(fields.size()), 4);
    for (const std::string& f : fields) {
        detail::put_le(p, f.size(), 4);
        detail::put_text(p, f);
    }
    return block(4, std::move(p));
}

struct CueIndex {
    uint64_t offset = 0;   // in samples, relative to the track offset
    uint8_t number = 1;
};
struct CueTrack {
    uint64_t offset = 0;                 // of the first index point, relative to the start of the audio
    uint8_t number = 1;                  // 1-99 audio, 170 lead-out of a CD-DA, 255 lead-out otherwise
    std::string isrc;                    // 12 characters, or empty (12 NULs)
    bool non_audio = false;
    bool pre_emphasis = false;
    std::vector<CueIndex> indexes;       // none for the lead-out
};

// CUESHEET (RFC 9639 8.7): 128-byte catalog number, lead-in (64 bit), the CD-DA flag with 258 reserved bytes after it, the track count, the tracks.
inline Block cuesheet(std::string_view catalog, uint64_t lead_in, bool cd_da, const std::vector<CueTrack>& tracks) {
    Bytes p;
    for (size_t i = 0; i < 128; ++i) p.push_back(i < catalog.size() ? static_cast<std::byte>(static_cast<unsigned char>(catalog[i])) : std::byte{0});
    detail::put_be(p, lead_in, 8);
    p.push_back(static_cast<std::byte>(cd_da ? 0x80u : 0u));
    p.insert(p.end(), 258, std::byte{0});
    p.push_back(static_cast<std::byte>(tracks.size()));
    for (const CueTrack& t : tracks) {
        detail::put_be(p, t.offset, 8);
        p.push_back(static_cast<std::byte>(t.number));
        for (size_t i = 0; i < 12; ++i) p.push_back(i < t.isrc.size() ? static_cast<std::byte>(static_cast<unsigned char>(t.isrc[i])) : std::byte{0});
        p.push_back(static_cast<std::byte>((t.non_audio ? 0x80u : 0u) | (t.pre_emphasis ? 0x40u : 0u)));
        p.insert(p.end(), 13, std::byte{0});
        p.push_back(static_cast<std::byte>(t.indexes.size()));
        for (const CueIndex& x : t.indexes) {
            detail::put_be(p, x.offset, 8);
            p.push_back(static_cast<std::byte>(x.number));
            p.insert(p.end(), 3, std::byte{0});
        }
    }
    return block(5, std::move(p));
}

// PICTURE (RFC 9639 8.8): type, media type, description, width, height, depth, colours, data; every length 32 bit big endian.
inline Block picture(uint32_t type, std::string_view mime, std::string_view description, uint32_t width, uint32_t height, uint32_t depth, uint32_t colors,
                     const Bytes& data) {
    Bytes p;
    detail::put_be(p, type, 4);
    detail::put_be(p, mime.size(), 4);
    detail::put_text(p, mime);
    detail::put_be(p, description.size(), 4);
    detail::put_text(p, description);
    detail::put_be(p, width, 4);
    detail::put_be(p, height, 4);
    detail::put_be(p, depth, 4);
    detail::put_be(p, colors, 4);
    detail::put_be(p, data.size(), 4);
    detail::append(p, data);
    return block(6, std::move(p));
}

// ---- base64 (RFC 4648 section 4: table 1, 24-bit groups, "=" padding), for the pictures of Vorbis comment fields (METADATA_BLOCK_PICTURE, COVERART)

inline std::string base64(const Bytes& in) {
    static constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        const size_t n = std::min<size_t>(3, in.size() - i);
        uint32_t g = 0;
        for (size_t k = 0; k < 3; ++k) g = (g << 8) | (k < n ? std::to_integer<uint32_t>(in[i + k]) : 0u);
        for (size_t k = 0; k < 4; ++k) out += k <= n ? kAlphabet[(g >> (18 - 6 * k)) & 63] : '=';
    }
    return out;
}

// ---- samples

// Deterministic samples of `count` interchannel samples within the bit depth, from sample number `start` on; every channel differs.  Per channel.
inline std::vector<std::vector<int32_t>> pcm_samples(unsigned channels, size_t count, unsigned bits, size_t start = 0) {
    const uint64_t range = 1ull << bits;
    const int64_t half = static_cast<int64_t>(range / 2);
    std::vector<std::vector<int32_t>> out(channels);
    for (unsigned ch = 0; ch < channels; ++ch) {
        const uint64_t step = range / 997 + ch * 13 + 1;
        for (size_t i = 0; i < count; ++i) {
            const uint64_t v = ((start + i + 1) * step + ch * 1000003ull) % range;
            out[ch].push_back(static_cast<int32_t>(static_cast<int64_t>(v) - half));
        }
    }
    return out;
}

// ---- the frame (RFC 9639 9.1-9.3)

// A partition of the residual stored with the escape code (RFC 9639 9.2.7.1): raw signed samples of the fewest bits that hold them.
inline constexpr int kRiceEscape = -1;

struct FrameSpec {
    enum Kind { Constant, Verbatim, Fixed, Lpc };
    bool variable = false;            // variable block size stream: the coded number is the sample number, else the frame number
    uint64_t number = 0;              // the coded number
    uint32_t block_size = 0;          // 0: from the samples
    uint32_t rate = 44100;
    unsigned channels_code = 1;       // table 16: 0-7 independent (channels - 1), 8 left-side, 9 side-right, 10 mid-side
    unsigned bits = 16;
    std::vector<std::vector<int32_t>> samples;   // left/right (decoded) samples per channel
    Kind kind = Verbatim;
    std::vector<unsigned> wasted;     // wasted bits per coded subframe (0 or missing: none); the low bits of the coded samples must be zero
    std::optional<unsigned> block_code, rate_code, bits_code;   // table codes overriding the chosen ones (the uncommon fields follow the code)
    bool bad_crc8 = false, bad_crc16 = false;
    // FIXED (9.2.5) and LPC (9.2.6) subframes: the predictor order, for LPC the quantized coefficients (the first one multiplies the most recent
    // sample), their precision in bits and the right shift; the residual (9.2.7) is the exact difference to the prediction, Rice coded in
    // 2^partition_order partitions with 4-bit (method 0b00) or 5-bit (rice5, method 0b01) parameters.
    unsigned order = 0;                        // FIXED: 0-4; LPC: 1-32
    unsigned lpc_precision = 15;               // 1-15 (16 writes the forbidden code 0b1111, for the tests of the reader)
    int lpc_shift = 0;                         // 0-15 (a negative one is forbidden; written for the tests of the reader)
    std::vector<int32_t> lpc_coefficients;     // `order` values within lpc_precision bits (signed)
    unsigned partition_order = 0;              // 0-15
    bool rice5 = false;
    std::vector<int> rice;                     // per partition (used cyclically): the parameter or kRiceEscape; empty: the cheapest parameter
    bool forbidden_partitions = false;         // write a partition order that does not divide the block size (for the tests of the reader)
};

// The residual of a FIXED or LPC subframe (RFC 9639 9.2.5, 9.2.6): the samples minus the prediction from the `order` samples before them.
inline std::vector<int64_t> residual_of(const std::vector<int64_t>& s, const FrameSpec& spec) {
    std::vector<int64_t> r;
    for (size_t i = spec.order; i < s.size(); ++i) {
        int64_t prediction = 0;
        if (spec.kind == FrameSpec::Fixed) {
            switch (spec.order) {
                case 0: prediction = 0; break;
                case 1: prediction = s[i - 1]; break;
                case 2: prediction = 2 * s[i - 1] - s[i - 2]; break;
                case 3: prediction = 3 * s[i - 1] - 3 * s[i - 2] + s[i - 3]; break;
                default: prediction = 4 * s[i - 1] - 6 * s[i - 2] + 4 * s[i - 3] - s[i - 4]; break;
            }
        } else {
            int64_t sum = 0;
            for (size_t j = 0; j < spec.order; ++j) sum += static_cast<int64_t>(spec.lpc_coefficients[j]) * s[i - 1 - j];
            prediction = spec.lpc_shift >= 0 ? sum >> spec.lpc_shift : sum * (int64_t{1} << -spec.lpc_shift);   // an arithmetic shift, as the decoder does
        }
        r.push_back(s[i] - prediction);
    }
    return r;
}

// The fewest bits of a two's complement number that hold every value of `v` (0 when all are 0).
inline unsigned signed_width(const std::vector<int64_t>& v, size_t from, size_t to) {
    unsigned w = 0;
    for (size_t i = from; i < to; ++i) {
        if (v[i] == 0) continue;
        uint64_t magnitude = v[i] < 0 ? ~static_cast<uint64_t>(v[i]) : static_cast<uint64_t>(v[i]);   // the bits beside the sign bit
        unsigned need = 1;
        for (; magnitude != 0; magnitude >>= 1) ++need;
        w = std::max(w, need);
    }
    return w;
}

// The coded residual (RFC 9639 9.2.7): the coding method, the partition order, then per partition the Rice parameter and the Rice codes (the
// zig-zag folded value: quotient unary, remainder in `parameter` bits), or the escape code, a 5-bit width and the raw samples.
inline void put_residual(BitWriter& w, const std::vector<int64_t>& r, uint32_t block_size, const FrameSpec& spec) {
    const unsigned p = spec.partition_order;
    if (!spec.forbidden_partitions && ((block_size >> p) << p != block_size || (block_size >> p) <= spec.order))   // RFC 9639 9.2.7
        throw std::invalid_argument("residual: the partition order does not fit");
    const unsigned param_bits = spec.rice5 ? 5 : 4;
    const unsigned escape = (1u << param_bits) - 1;
    w.put(spec.rice5 ? 1 : 0, 2);
    w.put(p, 4);
    size_t at = 0;
    for (size_t part = 0; part < (size_t{1} << p); ++part) {
        const size_t count = (block_size >> p) - (part == 0 ? spec.order : 0);
        const auto fold = [](int64_t v) { return v >= 0 ? static_cast<uint64_t>(v) << 1 : (static_cast<uint64_t>(-(v + 1)) << 1) | 1u; };
        int parameter = spec.rice.empty() ? -2 : spec.rice[part % spec.rice.size()];
        if (parameter == -2) {   // the cheapest parameter of this partition
            uint64_t best = ~0ull;
            for (unsigned k = 0; k < escape; ++k) {
                uint64_t bits = 0;
                for (size_t i = at; i < at + count; ++i) bits += 1 + k + (fold(r[i]) >> k);
                if (bits < best) {
                    best = bits;
                    parameter = static_cast<int>(k);
                }
            }
        }
        if (parameter == kRiceEscape) {
            const unsigned width = std::max(1u, signed_width(r, at, at + count));
            if (width > 31) throw std::invalid_argument("residual: an escaped partition needs more than 31 bits");
            w.put(escape, param_bits);
            w.put(width, 5);
            for (size_t i = at; i < at + count; ++i) w.put_signed(r[i], width);
        } else {
            if (static_cast<unsigned>(parameter) >= escape) throw std::invalid_argument("residual: the Rice parameter is the escape code");
            w.put(static_cast<unsigned>(parameter), param_bits);
            for (size_t i = at; i < at + count; ++i) {
                const uint64_t u = fold(r[i]);
                w.put_unary(static_cast<unsigned>(u >> parameter));
                w.put(u & ((uint64_t{1} << parameter) - 1), static_cast<unsigned>(parameter));
            }
        }
        at += count;
    }
}

inline unsigned frame_channels(unsigned channels_code) { return channels_code <= 7 ? channels_code + 1 : 2; }

// Table 14: the block size code, the common values by table, otherwise the 8-bit or 16-bit uncommon form.
inline unsigned block_size_code(uint32_t n) {
    switch (n) {
        case 192: return 1;
        case 576: return 2;
        case 1152: return 3;
        case 2304: return 4;
        case 4608: return 5;
        case 256: return 8;
        case 512: return 9;
        case 1024: return 10;
        case 2048: return 11;
        case 4096: return 12;
        case 8192: return 13;
        case 16384: return 14;
        case 32768: return 15;
        default: return n - 1 <= 255 ? 6 : 7;
    }
}

// Table 15: the sample rate code; otherwise the kHz form (8 bit), the Hz form (16 bit) or the Hz/10 form (16 bit); else 0 (only in STREAMINFO).
inline unsigned sample_rate_code(uint32_t hz) {
    switch (hz) {
        case 88200: return 1;
        case 176400: return 2;
        case 192000: return 3;
        case 8000: return 4;
        case 16000: return 5;
        case 22050: return 6;
        case 24000: return 7;
        case 32000: return 8;
        case 44100: return 9;
        case 48000: return 10;
        case 96000: return 11;
        default: break;
    }
    if (hz % 1000 == 0 && hz / 1000 <= 255) return 12;
    if (hz <= 65535) return 13;
    if (hz % 10 == 0 && hz / 10 <= 65535) return 14;
    return 0;
}

// Table 17: the bit depth code; 0 (only in STREAMINFO) for the depths the table has no code for.
inline unsigned bit_depth_code(unsigned bits) {
    switch (bits) {
        case 8: return 1;
        case 12: return 2;
        case 16: return 4;
        case 20: return 5;
        case 24: return 6;
        case 32: return 7;
        default: return 0;
    }
}

inline Bytes frame(const FrameSpec& spec) {
    const unsigned channels = frame_channels(spec.channels_code);
    if (spec.samples.size() != channels) throw std::invalid_argument("frame: the number of sample vectors differs from the channels code");
    const uint32_t block_size = spec.block_size ? spec.block_size : static_cast<uint32_t>(spec.samples[0].size());
    for (const auto& c : spec.samples)
        if (c.size() != block_size) throw std::invalid_argument("frame: a channel has a different number of samples than the block size");
    const unsigned bs_code = spec.block_code ? *spec.block_code : block_size_code(block_size);
    const unsigned sr_code = spec.rate_code ? *spec.rate_code : sample_rate_code(spec.rate);
    const unsigned depth_code = spec.bits_code ? *spec.bits_code : bit_depth_code(spec.bits);

    // ---- header
    Bytes out;
    out.push_back(std::byte{0xFF});
    out.push_back(static_cast<std::byte>(0xF8u | (spec.variable ? 1u : 0u)));
    out.push_back(static_cast<std::byte>((bs_code << 4) | sr_code));
    out.push_back(static_cast<std::byte>((spec.channels_code << 4) | (depth_code << 1)));   // the last bit is the reserved zero
    detail::append(out, encode_number(spec.number));
    if (bs_code == 6) detail::put_be(out, block_size - 1, 1);
    if (bs_code == 7) detail::put_be(out, block_size - 1, 2);
    if (sr_code == 12) detail::put_be(out, spec.rate / 1000, 1);
    if (sr_code == 13) detail::put_be(out, spec.rate, 2);
    if (sr_code == 14) detail::put_be(out, spec.rate / 10, 2);
    out.push_back(static_cast<std::byte>(crc8(out) ^ (spec.bad_crc8 ? 0xFFu : 0u)));

    // ---- the coded channels (RFC 9639 4.2): side = left - right, mid = (left + right) >> 1
    std::vector<std::vector<int64_t>> coded(channels);
    std::vector<bool> is_side(channels, false);
    auto widen = [&](size_t ch) { return std::vector<int64_t>(spec.samples[ch].begin(), spec.samples[ch].end()); };
    if (spec.channels_code <= 7) {
        for (unsigned ch = 0; ch < channels; ++ch) coded[ch] = widen(ch);
    } else {
        std::vector<int64_t> l = widen(0), r = widen(1), side(block_size), mid(block_size);
        for (uint32_t i = 0; i < block_size; ++i) {
            side[i] = l[i] - r[i];
            mid[i] = (l[i] + r[i]) >> 1;
        }
        if (spec.channels_code == 8) {
            coded = {l, side};
            is_side[1] = true;
        } else if (spec.channels_code == 9) {
            coded = {side, r};
            is_side[0] = true;
        } else {
            coded = {mid, side};
            is_side[1] = true;
        }
    }

    // ---- the subframes
    BitWriter w;
    for (unsigned ch = 0; ch < channels; ++ch) {
        const unsigned k = ch < spec.wasted.size() ? spec.wasted[ch] : 0;
        const unsigned bps = spec.bits - k + (is_side[ch] ? 1u : 0u);   // 9.2.3: minus the wasted bits, plus one for a side channel
        // table 19: 0 constant, 1 verbatim, 8 + order fixed, 32 + order - 1 linear predictor
        unsigned type = 0;
        switch (spec.kind) {
            case FrameSpec::Constant: type = 0; break;
            case FrameSpec::Verbatim: type = 1; break;
            case FrameSpec::Fixed:
                if (spec.order > 4) throw std::invalid_argument("frame: a FIXED order above 4");
                type = 8 + spec.order;
                break;
            case FrameSpec::Lpc:
                if (spec.order < 1 || spec.order > 32 || spec.lpc_coefficients.size() != spec.order) throw std::invalid_argument("frame: an LPC order");
                type = 32 + spec.order - 1;
                break;
        }
        w.put(0, 1);   // the mandatory zero bit
        w.put(type, 6);
        if (k == 0) {
            w.put(0, 1);
        } else {
            w.put(1, 1);
            w.put_unary(k - 1);
        }
        std::vector<int64_t> s;   // the samples as coded: without the wasted bits
        for (int64_t v : coded[ch]) s.push_back(v >> k);
        if (spec.kind == FrameSpec::Constant) {
            for (int64_t v : coded[ch])
                if (v != coded[ch][0]) throw std::invalid_argument("frame: a CONSTANT subframe needs equal samples");
            w.put_signed(s[0], bps);
        } else if (spec.kind == FrameSpec::Verbatim) {
            for (int64_t v : s) w.put_signed(v, bps);
        } else {
            if (s.size() < spec.order) throw std::invalid_argument("frame: fewer samples than the predictor order");
            for (size_t i = 0; i < spec.order; ++i) w.put_signed(s[i], bps);   // the warm-up samples
            if (spec.kind == FrameSpec::Lpc) {
                if (spec.lpc_precision < 1 || spec.lpc_precision > 16 || spec.lpc_shift > 15 || spec.lpc_shift < -16) throw std::invalid_argument("frame: LPC precision or shift");
                w.put(spec.lpc_precision - 1, 4);
                w.put_signed(spec.lpc_shift, 5);
                for (int32_t c : spec.lpc_coefficients) w.put_signed(c, spec.lpc_precision);
            }
            put_residual(w, residual_of(s, spec), block_size, spec);
        }
    }
    w.align();
    detail::append(out, w.bytes());
    detail::put_be(out, static_cast<uint16_t>(crc16(out) ^ (spec.bad_crc16 ? 0xFFFFu : 0u)), 2);
    return out;
}

// ---- a whole stream from a few parameters

struct StreamSpec {
    uint32_t rate = 44100;
    unsigned channels = 2;
    unsigned bits = 16;
    uint32_t block_size = 4096;
    uint64_t total_samples = 8192;
    std::vector<uint32_t> block_sizes;        // non-empty: these block sizes in order (a variable block size stream), the total is their sum
    bool variable = false;
    unsigned stereo_code = 1;                 // for 2 channels: 1 independent, 8 left-side, 9 side-right, 10 mid-side
    FrameSpec::Kind kind = FrameSpec::Verbatim;
    bool set_md5 = true;
    bool streaminfo_total = true;             // false: total samples 0 (unknown) in STREAMINFO
    std::vector<unsigned> wasted;             // per channel, only with independent channels: the low bits of those samples are cleared
    std::optional<unsigned> rate_code, bits_code, block_code;   // table codes overriding the chosen ones, in every frame
    // FIXED and LPC subframes in every frame (FrameSpec); a frame whose block size does not allow the partition order gets the largest one below
    unsigned order = 0;
    unsigned lpc_precision = 15;
    int lpc_shift = 0;
    std::vector<int32_t> lpc_coefficients;
    unsigned partition_order = 0;
    bool rice5 = false;
    std::vector<int> rice;
};

struct Audio {
    Bytes frames;
    StreamInfo info;
    std::vector<std::vector<int32_t>> samples;   // all samples per channel
    std::vector<size_t> frame_offsets;           // from the start of `frames`
};

inline Audio audio(const StreamSpec& s) {
    Audio a;
    std::vector<uint32_t> sizes = s.block_sizes;
    if (sizes.empty()) {
        for (uint64_t done = 0; done < s.total_samples;) {
            const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(s.block_size, s.total_samples - done));
            sizes.push_back(n);
            done += n;
        }
    }
    uint64_t total = 0;
    for (uint32_t n : sizes) total += n;
    a.samples.assign(s.channels, {});
    uint32_t min_frame = 0, max_frame = 0;
    uint64_t position = 0;
    for (size_t index = 0; index < sizes.size(); ++index) {
        const uint32_t n = sizes[index];
        FrameSpec f;
        f.variable = s.variable || !s.block_sizes.empty();
        f.number = f.variable ? position : index;
        f.block_size = n;
        f.rate = s.rate;
        f.channels_code = s.channels == 2 ? s.stereo_code : s.channels - 1;
        f.bits = s.bits;
        f.kind = s.kind;
        f.wasted = s.wasted;
        f.rate_code = s.rate_code;
        f.bits_code = s.bits_code;
        f.block_code = s.block_code;
        f.order = s.order;
        f.lpc_precision = s.lpc_precision;
        f.lpc_shift = s.lpc_shift;
        f.lpc_coefficients = s.lpc_coefficients;
        f.rice5 = s.rice5;
        f.rice = s.rice;
        f.partition_order = s.partition_order;
        while (f.partition_order > 0 && ((n >> f.partition_order) << f.partition_order != n || (n >> f.partition_order) <= f.order)) --f.partition_order;
        f.samples = pcm_samples(s.channels, s.kind == FrameSpec::Constant ? 1 : n, s.bits, static_cast<size_t>(position));
        if (!s.wasted.empty()) {
            if (f.channels_code > 7) throw std::invalid_argument("audio: wasted bits only with independent channels");
            for (size_t ch = 0; ch < f.samples.size() && ch < s.wasted.size(); ++ch)
                for (int32_t& v : f.samples[ch]) v = static_cast<int32_t>(static_cast<int64_t>(v) >> s.wasted[ch] << s.wasted[ch]);
        }
        if (s.kind == FrameSpec::Constant)
            for (auto& c : f.samples) {
                const int32_t first = c[0];
                c.assign(n, first);
            }
        a.frame_offsets.push_back(a.frames.size());
        const Bytes fb = frame(f);
        detail::append(a.frames, fb);
        const uint32_t size = static_cast<uint32_t>(fb.size());
        min_frame = min_frame == 0 ? size : std::min(min_frame, size);
        max_frame = std::max(max_frame, size);
        for (unsigned ch = 0; ch < s.channels; ++ch) a.samples[ch].insert(a.samples[ch].end(), f.samples[ch].begin(), f.samples[ch].end());
        position += n;
    }
    StreamInfo& si = a.info;
    // the minimum block size excludes the last block (RFC 9639 8.2); a single block is its own minimum
    uint32_t mn = sizes.empty() ? 16 : sizes[0], mx = mn;
    for (size_t i = 0; i < sizes.size(); ++i) {
        mx = std::max(mx, sizes[i]);
        if (i + 1 < sizes.size()) mn = std::min(mn, sizes[i]);
    }
    // STREAMINFO block sizes are 16-65535 (RFC 9639 8.2) even when the only block is shorter (the last block is not bound by the minimum)
    si.min_block = std::max<uint32_t>(mn, 16);
    si.max_block = std::max<uint32_t>(mx, 16);
    si.min_frame = min_frame;
    si.max_frame = max_frame;
    si.rate = s.rate;
    si.channels = s.channels;
    si.bits = s.bits;
    si.total_samples = s.streaminfo_total ? total : 0;
    if (s.set_md5) si.md5 = md5_of_samples(a.samples, s.bits);
    return a;
}

// STREAMINFO + extra blocks + frames.
inline Bytes stream_of(const Audio& a, const std::vector<Block>& extra_blocks = {}) {
    std::vector<Block> blocks{streaminfo_block(a.info)};
    blocks.insert(blocks.end(), extra_blocks.begin(), extra_blocks.end());
    return stream(blocks, a.frames);
}

}  // namespace testsupport::flacb
