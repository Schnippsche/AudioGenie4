// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic WavPack files for the tests.  Every byte layout here is written from the digest docs/formats/wavpack-sources.md (the author's
// block format description, wavpack.h, FFmpeg's wvdec.c and the channel info of the reference library), never from src/; the builder is checked
// against tools/check/wavpack_reference.py (an independent reader), ffprobe and mutagen through tools/check/wavpack_reference.py --builder-selftest,
// so that "a valid file" is not defined by the library alone (lesson L10).
//
// The bitstreams (sub-blocks 0x0a, 0x0b, 0x0c) are deterministic filler bytes: the container reader never decodes them, and the `crc` field and the
// block checksum (0x2f) are filler as well.  All integers are little endian.

#include "support/ape_builder.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace testsupport::wvb {

using Bytes = std::vector<std::byte>;

inline constexpr size_t kHeaderSize = 32;
inline constexpr uint32_t kUnknown32 = 0xFFFFFFFFu;

// The sub-block ids (digest, "The metadata sub-blocks").
inline constexpr uint8_t kIdDummy = 0x00;
inline constexpr uint8_t kIdBitstream = 0x0a;
inline constexpr uint8_t kIdCorrection = 0x0b;
inline constexpr uint8_t kIdExtended = 0x0c;
inline constexpr uint8_t kIdChannelInfo = 0x0d;
inline constexpr uint8_t kIdDsd = 0x0e;
inline constexpr uint8_t kIdRiffHeader = 0x21;
inline constexpr uint8_t kIdRiffTrailer = 0x22;
inline constexpr uint8_t kIdMd5 = 0x26;
inline constexpr uint8_t kIdSampleRate = 0x27;
inline constexpr uint8_t kIdChecksum = 0x2f;
inline constexpr uint8_t kIdUnknownOptional = 0x3e;   // an unlisted id with the optional bit (0x20): a decoder skips it

// The flag bits (digest, "The flags").
inline constexpr uint32_t kFlagMono = 1u << 2;
inline constexpr uint32_t kFlagHybrid = 1u << 3;
inline constexpr uint32_t kFlagJoint = 1u << 4;
inline constexpr uint32_t kFlagCross = 1u << 5;
inline constexpr uint32_t kFlagShaping = 1u << 6;
inline constexpr uint32_t kFlagFloat = 1u << 7;
inline constexpr uint32_t kFlagExtInt = 1u << 8;
inline constexpr uint32_t kFlagHybridBitrate = 1u << 9;
inline constexpr uint32_t kFlagBalanced = 1u << 10;
inline constexpr uint32_t kFlagInitial = 1u << 11;
inline constexpr uint32_t kFlagFinal = 1u << 12;
inline constexpr uint32_t kFlagReserved27 = 1u << 27;
inline constexpr uint32_t kFlagChecksum = 1u << 28;
inline constexpr uint32_t kFlagIir = 1u << 29;
inline constexpr uint32_t kFlagFalseStereo = 1u << 30;
inline constexpr uint32_t kFlagDsd = 1u << 31;

// The 15 standard sample rates (index 0-14); index 15 is "unknown/custom".
inline constexpr std::array<uint32_t, 15> kRates = {6000, 8000, 9600, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 192000};
inline constexpr unsigned kRateCustom = 15;

inline unsigned rate_index(uint32_t rate) {
    for (unsigned i = 0; i < kRates.size(); ++i)
        if (kRates[i] == rate) return i;
    return kRateCustom;
}

namespace detail {

inline void put_le(Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }
inline void append_text(Bytes& to, const std::string& text) {
    for (const char c : text) to.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
}

// Deterministic filler, different per seed.
inline Bytes filler(uint32_t seed, size_t size) {
    Bytes b(size);
    uint32_t x = 0x9E3779B9u ^ (seed * 2654435761u + 1u);
    for (size_t i = 0; i < size; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b[i] = static_cast<std::byte>(x & 0xFF);
    }
    return b;
}

}  // namespace detail

// ---- the flags of a block

struct BlockFlags {
    int bytes_per_sample = 2;      // 1-4, stored as 0-3 in bits 1-0
    bool mono = false;
    bool hybrid = false;
    bool joint = false;
    bool cross = false;
    bool shaping = false;
    bool is_float = false;
    bool ext_int = false;
    bool hybrid_bitrate = false;
    bool balanced = false;
    bool initial = true;
    bool final_block = true;
    unsigned shift = 0;            // bits 17-13
    unsigned magnitude = 15;       // bits 22-18: bits minus 1
    unsigned rate = 9;             // bits 26-23: the index into the table, 15 = custom
    bool reserved27 = false;
    bool checksum = false;         // bit 28: the block has a checksum in its last 2 or 4 bytes
    bool iir = false;
    bool false_stereo = false;
    bool dsd = false;
    uint32_t raw_or = 0;           // or-ed in as is

    uint32_t encode() const {
        uint32_t f = static_cast<uint32_t>(bytes_per_sample - 1) & 3u;
        const auto bit = [&](bool on, uint32_t mask) {
            if (on) f |= mask;
        };
        bit(mono, kFlagMono);
        bit(hybrid, kFlagHybrid);
        bit(joint, kFlagJoint);
        bit(cross, kFlagCross);
        bit(shaping, kFlagShaping);
        bit(is_float, kFlagFloat);
        bit(ext_int, kFlagExtInt);
        bit(hybrid_bitrate, kFlagHybridBitrate);
        bit(balanced, kFlagBalanced);
        bit(initial, kFlagInitial);
        bit(final_block, kFlagFinal);
        f |= (shift & 31u) << 13;
        f |= (magnitude & 31u) << 18;
        f |= (rate & 15u) << 23;
        bit(reserved27, kFlagReserved27);
        bit(checksum, kFlagChecksum);
        bit(iir, kFlagIir);
        bit(false_stereo, kFlagFalseStereo);
        bit(dsd, kFlagDsd);
        return f | raw_or;
    }
};

// ---- a metadata sub-block

struct SubBlock {
    uint8_t id = 0;                    // the 6 bits of id (0x20 is the optional bit); the odd and large bits are derived
    Bytes data;                        // the real data: an odd length gets the odd bit and one byte of padding
    bool large = false;                // the large form (3 bytes of size) even when the size fits the small one
    std::optional<uint32_t> words;     // the size field as written, instead of the derived one (negative tests)

    // a constructor, not an aggregate: SubBlock{id, data} would leave `words` without an initializer (GCC's -Wmissing-field-initializers)
    SubBlock() = default;
    SubBlock(uint8_t id_, Bytes data_, bool large_ = false, std::optional<uint32_t> words_ = std::nullopt)
        : id(id_), data(std::move(data_)), large(large_), words(words_) {}
};

// One sub-block as it is in the file: id byte, the size (1 or 3 bytes), the data padded to an even length.
inline Bytes encode_subblock(const SubBlock& s) {
    Bytes data = s.data;
    uint8_t id = s.id & 0x3F;
    if (data.size() & 1u) {
        id |= 0x40;
        data.push_back(std::byte{0});
    }
    const uint32_t derived = static_cast<uint32_t>(data.size() / 2);
    const uint32_t ws = s.words ? *s.words : derived;
    const bool large = s.large || ws > 255 || derived > 255;
    Bytes out;
    if (large) id |= 0x80;
    out.push_back(static_cast<std::byte>(id));
    if (large) detail::put_le(out, ws, 3);
    else out.push_back(static_cast<std::byte>(ws & 0xFF));
    detail::append(out, data);
    return out;
}

// The data of the channel info sub-block 0x0d (digest: read_channel_info of the reference library).  `size` is the data length after the odd bit,
// 1 to 7: sizes 1-5 store the count as is in byte 0 and the mask in the remaining size-1 bytes; sizes 6 and 7 store count-1 and streams-1 split over
// bytes 0-2 and the mask in bytes 3-5 (and 6).
struct ChannelInfo {
    uint32_t channels = 2;
    uint32_t streams = 1;      // new form only: the number of mono and stereo blocks of the sequence
    uint32_t mask = 3;
    int size = 3;
};

inline Bytes encode_channel_info(const ChannelInfo& c) {
    Bytes b;
    if (c.size <= 5) {
        b.push_back(static_cast<std::byte>(c.channels & 0xFF));
        for (int i = 0; i < c.size - 1; ++i) b.push_back(static_cast<std::byte>((c.mask >> (8 * i)) & 0xFF));
        return b;
    }
    const uint32_t cm = c.channels - 1u;
    const uint32_t sm = c.streams - 1u;
    b.push_back(static_cast<std::byte>(cm & 0xFF));
    b.push_back(static_cast<std::byte>(sm & 0xFF));
    b.push_back(static_cast<std::byte>(((cm >> 8) & 0x0F) | (((sm >> 8) & 0x0F) << 4)));
    for (int i = 0; i < 3; ++i) b.push_back(static_cast<std::byte>((c.mask >> (8 * i)) & 0xFF));
    if (c.size == 7) b.push_back(static_cast<std::byte>((c.mask >> 24) & 0xFF));
    return b;
}

// The mask a reader gets back: only the bytes that are stored.
inline uint32_t stored_mask(const ChannelInfo& c) {
    if (c.size <= 1) return 0;
    const int bytes = c.size <= 5 ? c.size - 1 : (c.size == 6 ? 3 : 4);
    return bytes >= 4 ? c.mask : (c.mask & ((1u << (8 * bytes)) - 1u));
}
inline uint32_t stored_channels(const ChannelInfo& c) { return c.size <= 5 ? (c.channels & 0xFF) : (((c.channels - 1u) & 0xFFF) + 1u); }

// ---- one block

struct BlockSpec {
    uint32_t version = 0x410;
    uint64_t block_index = 0;          // 40 bits: bits 32-39 at offset 10
    uint64_t total_samples = 0;        // 40 bits: bits 32-39 at offset 11
    uint32_t block_samples = 1000;
    BlockFlags flags;
    uint32_t crc = 0xC0DEC0DEu;        // filler
    std::vector<SubBlock> before;      // in front of the generated ones and the bitstream
    std::optional<ChannelInfo> channel_info;       // 0x0d
    std::optional<uint32_t> custom_rate;           // 0x27, a 24-bit value in 3 bytes
    std::optional<uint8_t> dsd_shift;              // 0x0e: the first byte (rate_multiplier = 1 << (byte & 31); the sample rate is the header rate x rate_multiplier), then filler
    size_t bitstream_bytes = 40;       // 0x0a; with 0 the block has no bitstream (a block without audio)
    size_t extended_bytes = 0;         // 0x0c behind 0x0a
    size_t correction_bytes = 0;       // 0x0b (the correction stream) behind 0x0a
    std::vector<SubBlock> after;       // behind the bitstream, in front of the checksum
    int checksum_bytes = 0;            // 0x2f of 2 or 4 bytes as the last sub-block (set the checksum flag separately)
    int ck_delta = 0;                  // added to the ckSize as written (negative tests)
};

inline Bytes build_block(const BlockSpec& b) {
    Bytes body;
    const uint32_t seed = static_cast<uint32_t>(b.block_index * 31u + b.block_samples + b.flags.encode());
    for (const SubBlock& s : b.before) detail::append(body, encode_subblock(s));
    if (b.channel_info) detail::append(body, encode_subblock({kIdChannelInfo, encode_channel_info(*b.channel_info)}));
    if (b.custom_rate) {
        Bytes r;
        detail::put_le(r, *b.custom_rate, 3);
        detail::append(body, encode_subblock({kIdSampleRate, r}));
    }
    if (b.dsd_shift) {
        Bytes d{static_cast<std::byte>(*b.dsd_shift)};
        detail::append(d, detail::filler(seed + 7, 15));
        detail::append(body, encode_subblock({kIdDsd, d}));
    }
    if (b.bitstream_bytes) detail::append(body, encode_subblock({kIdBitstream, detail::filler(seed, b.bitstream_bytes)}));
    if (b.extended_bytes) detail::append(body, encode_subblock({kIdExtended, detail::filler(seed + 1, b.extended_bytes)}));
    if (b.correction_bytes) detail::append(body, encode_subblock({kIdCorrection, detail::filler(seed + 2, b.correction_bytes)}));
    for (const SubBlock& s : b.after) detail::append(body, encode_subblock(s));
    if (b.checksum_bytes) detail::append(body, encode_subblock({kIdChecksum, detail::filler(seed + 3, static_cast<size_t>(b.checksum_bytes))}));

    Bytes out;
    detail::append_text(out, "wvpk");
    const int64_t ck = static_cast<int64_t>(kHeaderSize - 8 + body.size()) + b.ck_delta;
    detail::put_le(out, static_cast<uint64_t>(ck), 4);
    detail::put_le(out, b.version, 2);
    detail::put_le(out, (b.block_index >> 32) & 0xFF, 1);     // offset 10: bits 32-39 of the block index
    detail::put_le(out, (b.total_samples >> 32) & 0xFF, 1);   // offset 11: bits 32-39 of the total samples
    detail::put_le(out, b.total_samples & 0xFFFFFFFFu, 4);
    detail::put_le(out, b.block_index & 0xFFFFFFFFu, 4);
    detail::put_le(out, b.block_samples, 4);
    detail::put_le(out, b.flags.encode(), 4);
    detail::put_le(out, b.crc, 4);
    detail::append(out, body);
    return out;
}

// ---- a file

struct Expected {
    uint32_t version = 0;
    uint32_t sample_rate = 0;            // 0: not derivable; a DSD file: the header rate x rate_multiplier (0 above 32 bits)
    uint32_t rate_multiplier = 0;        // 0: not DSD; DSD: 1 << (shift & 31) of the sub-block 0x0e, 1 without it
    uint32_t channels = 0;
    uint32_t bits = 0;                   // 0: none (DSD)
    bool total_known = true;
    uint64_t total_samples = 0;
    uint64_t sum_of_block_samples = 0;   // over the blocks flagged INITIAL
    uint64_t block_count = 0;
    uint64_t audio_blocks = 0;
    uint64_t first_audio_block = 0;      // the position among the blocks
    uint64_t first_audio_block_index = 0;
    uint64_t audio_start = 0;            // the first block
    uint64_t audio_end = 0;              // the end of the last block (the end of the file when the last block claims more)
    bool has_mask = false;
    uint32_t channel_mask = 0;
    bool hybrid = false, is_float = false, dsd = false, mono = false;
};

struct Built {
    Bytes bytes;
    Expected e;
    std::vector<uint64_t> block_offsets;   // absolute
    std::vector<uint64_t> block_sizes;     // the real length of each block in the file
    uint64_t tag_start = 0;                // the start of the tags at the end (the file size when there are none)
    uint64_t ape_tag_offset = 0;           // 0 when there is none
    uint64_t ape_tag_size = 0;
    uint64_t id3v1_offset = 0;             // 0 when there is none
};

struct Tags {
    Bytes front;                       // in front of the first block (an ID3v2 tag, junk)
    bool ape_tag = false;
    uint32_t ape_version = 2000;
    bool ape_header = true;
    std::vector<std::pair<std::string, std::string>> ape_items = {{"Title", "Synthetic"}, {"Artist", "Builder"}};
    bool id3v1 = false;
};

// Blocks, one behind the other, with the tags around (no expected values: the caller knows what it wrote).
inline Built build_blocks(const std::vector<BlockSpec>& blocks, const Tags& t = {}) {
    Built r;
    Bytes out = t.front;
    r.e.audio_start = out.size();
    for (const BlockSpec& b : blocks) {
        r.block_offsets.push_back(out.size());
        const Bytes bb = build_block(b);
        r.block_sizes.push_back(bb.size());
        detail::append(out, bb);
    }
    r.e.audio_end = out.size();
    r.tag_start = out.size();
    if (t.ape_tag) {
        apeb::Spec a;
        a.ape_version = t.ape_version;
        a.ape_header = t.ape_header;
        a.ape_items = t.ape_items;
        uint64_t total = 0;
        const Bytes tag = apeb::detail::ape_tag_bytes(a, total);
        r.ape_tag_offset = out.size();
        r.ape_tag_size = total;
        detail::append(out, tag);
    }
    if (t.id3v1) {
        r.id3v1_offset = out.size();
        detail::append(out, apeb::detail::id3v1_bytes());
    }
    r.bytes = std::move(out);
    return r;
}

// A regular file: sequences of blocks (one mono or stereo block, or INITIAL ... FINAL of mono and stereo blocks), optionally with blocks without
// audio in front and behind.
struct Params {
    uint32_t version = 0x410;
    uint32_t sample_rate = 44100;       // a standard rate: its index; any other: index 15 and the sub-block 0x27
    uint32_t channels = 2;              // 1, 2: one block per sequence; more: stereo blocks and a last mono block when odd
    uint32_t bits = 16;                 // 8, 16, 24, 32 (the bytes per sample and the magnitude)
    bool is_float = false;              // 32 bits, the float flag
    std::optional<uint8_t> dsd_shift;   // DSD: the flag; with a value also the sub-block 0x0e (rate_multiplier = 1 << shift; the sample rate is the header rate x rate_multiplier)
    bool dsd = false;
    BlockFlags flags;                   // the other flags, copied into every block (mono/initial/final/bytes/magnitude/rate/float/dsd are set)
    uint32_t sequences = 3;
    uint32_t samples_per_block = 1000;
    uint64_t first_block_index = 0;
    std::optional<uint64_t> total_samples;   // default: the sum
    bool unknown_total = false;         // the low 32 bits all ones
    std::optional<ChannelInfo> channel_info;   // in the first block of every sequence (channels, streams of the caller's choosing)
    bool channel_info_auto = false;     // multichannel: derive the count, the streams and a plausible mask; `info_size` is the form
    int info_size = 4;                  // 1-7
    uint32_t channel_mask = 0;          // with channel_info_auto; 0: a mask of that many low bits
    size_t bitstream_bytes = 40;
    size_t extended_bytes = 0;
    size_t correction_bytes = 0;
    int checksum_bytes = 0;             // 2 or 4: the sub-block 0x2f in every block and the checksum flag
    bool md5 = false;                   // 0x26 in the first block of the first sequence
    std::vector<SubBlock> before;       // in the first block of every sequence, in front of the bitstream
    uint32_t leading_meta_blocks = 0;   // blocks without audio in front (a RIFF header 0x21) ...
    uint32_t trailing_meta_blocks = 0;  // ... and behind (a RIFF trailer 0x22)
    int ck_delta_last = 0;              // added to the ckSize of the last block
    Tags tags;
};

inline BlockSpec meta_block(const Params& p, uint64_t index, bool header) {
    BlockSpec b;
    b.version = p.version;
    b.block_index = index;
    b.block_samples = 0;
    b.flags = p.flags;
    b.flags.initial = true;
    b.flags.final_block = true;
    b.flags.rate = rate_index(p.sample_rate);
    b.bitstream_bytes = 0;
    Bytes riff;
    if (header) riff = apeb::wav_header(p.channels > 2 ? 2 : p.channels, p.sample_rate, p.bits, p.sequences * p.samples_per_block * 4);
    else riff = Bytes(9, std::byte{0x5A});
    b.before.push_back({header ? kIdRiffHeader : kIdRiffTrailer, riff});
    return b;
}

inline Built build(const Params& p) {
    std::vector<BlockSpec> blocks;
    Expected e;
    e.version = p.version;
    const uint64_t sum = static_cast<uint64_t>(p.sequences) * p.samples_per_block;
    uint64_t total = p.total_samples ? *p.total_samples : sum;
    if (p.unknown_total) total = kUnknown32;
    const uint64_t first = p.first_block_index;

    for (uint32_t i = 0; i < p.leading_meta_blocks; ++i) {
        BlockSpec m = meta_block(p, first, true);
        m.total_samples = total;
        blocks.push_back(m);
    }
    // the layout of one sequence: stereo blocks, then a mono block when the count is odd (a single channel is one mono block)
    const uint32_t stereo = p.channels / 2, mono = p.channels % 2;
    const uint32_t per_sequence = stereo + mono;
    for (uint32_t s = 0; s < p.sequences; ++s) {
        for (uint32_t k = 0; k < per_sequence; ++k) {
            BlockSpec b;
            b.version = p.version;
            b.block_index = first + static_cast<uint64_t>(s) * p.samples_per_block;
            b.total_samples = total;
            b.block_samples = p.samples_per_block;
            b.flags = p.flags;
            b.flags.mono = k >= stereo;
            b.flags.initial = k == 0;
            b.flags.final_block = k + 1 == per_sequence;
            b.flags.bytes_per_sample = p.is_float ? 4 : static_cast<int>((p.bits + 7) / 8);
            b.flags.magnitude = p.is_float ? 31 : p.bits - 1;
            b.flags.is_float = p.is_float;
            b.flags.dsd = p.dsd;
            b.flags.rate = rate_index(p.sample_rate);
            b.flags.checksum = p.checksum_bytes != 0;
            b.checksum_bytes = p.checksum_bytes;
            b.bitstream_bytes = p.bitstream_bytes;
            b.extended_bytes = p.extended_bytes;
            b.correction_bytes = p.correction_bytes;
            if (k == 0) {
                b.before = p.before;
                if (p.md5 && s == 0) b.before.push_back({kIdMd5, detail::filler(99, 16)});
                if (p.channel_info) b.channel_info = p.channel_info;
                if (p.channel_info_auto) {
                    ChannelInfo c;
                    c.channels = p.channels;
                    c.streams = per_sequence;
                    c.size = p.info_size;
                    c.mask = p.channel_mask ? p.channel_mask : (p.channels >= 32 ? 0xFFFFFFFFu : ((1u << p.channels) - 1u));
                    b.channel_info = c;
                }
                if (rate_index(p.sample_rate) == kRateCustom) b.custom_rate = p.sample_rate;
                if (p.dsd_shift) b.dsd_shift = p.dsd_shift;
            }
            blocks.push_back(b);
        }
    }
    for (uint32_t i = 0; i < p.trailing_meta_blocks; ++i) {
        BlockSpec m = meta_block(p, first + sum, false);
        m.total_samples = total;
        blocks.push_back(m);
    }
    if (!blocks.empty()) blocks.back().ck_delta = p.ck_delta_last;

    Built r = build_blocks(blocks, p.tags);
    e.block_count = blocks.size();
    e.audio_blocks = static_cast<uint64_t>(p.sequences) * per_sequence;
    e.first_audio_block = p.leading_meta_blocks;
    e.first_audio_block_index = first;
    e.sum_of_block_samples = sum;
    e.total_known = !p.unknown_total && first == 0;
    e.total_samples = total;
    e.audio_start = r.e.audio_start;
    // a last block that claims more than the file holds ends at the end of the file
    e.audio_end = r.e.audio_end;
    if (p.ck_delta_last > 0) e.audio_end = std::min<uint64_t>(r.e.audio_end + static_cast<uint64_t>(p.ck_delta_last), r.bytes.size());
    e.bits = p.dsd ? 0 : (p.is_float ? 32 : p.bits);
    e.channels = p.channels;
    e.is_float = p.is_float;
    e.dsd = p.dsd;
    e.hybrid = p.flags.hybrid;
    e.mono = p.channels == 1;
    const unsigned idx = rate_index(p.sample_rate);
    e.sample_rate = p.sample_rate;
    if (idx < kRateCustom) e.sample_rate = kRates[idx];   // the rate the header gives (a DSD file multiplies it below)
    e.rate_multiplier = p.dsd ? (1u << (p.dsd_shift ? (*p.dsd_shift & 31u) : 0u)) : 0u;
    if (p.dsd) {   // DSD: the header rate x 1 << shift, the "byte" rate in which total_samples counts (no factor 4); 0 when above 32 bits
        const uint64_t byte_rate = uint64_t{e.sample_rate} * e.rate_multiplier;
        e.sample_rate = byte_rate > 0xFFFFFFFFull ? 0 : static_cast<uint32_t>(byte_rate);
    }
    // the channel info decides only for a sequence of several blocks; the single block of one or two channels takes the flag
    std::optional<ChannelInfo> info = p.channel_info;
    if (p.channel_info_auto) {
        ChannelInfo c;
        c.channels = p.channels;
        c.streams = per_sequence;
        c.size = p.info_size;
        c.mask = p.channel_mask ? p.channel_mask : (p.channels >= 32 ? 0xFFFFFFFFu : ((1u << p.channels) - 1u));
        info = c;
    }
    if (info) {
        e.has_mask = true;
        e.channel_mask = stored_mask(*info);
        if (per_sequence > 1) e.channels = stored_channels(*info);
    }
    e.version = p.version;
    r.e = e;
    return r;
}

// The example files of the tests and the export: the files for the reference, ffprobe and mutagen self-check
// (tests/test_wavpack_builder.cpp, tools/check/wavpack_reference.py --builder-selftest).  `diag` lists the texts the reference's diagnostics must
// contain (empty: the file is clean).
inline void for_each_example(const std::function<void(const std::string&, const Params&, const std::vector<std::string>&)>& put) {
    const std::vector<std::string> clean;
    put("stereo16_44k", Params{}, clean);
    {
        Params p;
        p.channels = 1;
        p.flags.mono = true;
        put("mono16_44k", p, clean);
    }
    for (const uint32_t bits : {8u, 16u, 24u, 32u}) {
        Params p;
        p.bits = bits;
        put("stereo" + std::to_string(bits) + "bit", p, clean);
    }
    {
        Params p;
        p.is_float = true;
        p.bits = 32;
        p.flags.ext_int = false;
        put("stereo_float", p, clean);
    }
    for (unsigned i = 0; i < kRates.size(); ++i) {
        Params p;
        p.sample_rate = kRates[i];
        put("rate_index_" + std::to_string(i) + "_" + std::to_string(kRates[i]), p, clean);
    }
    for (const uint32_t rate : {44101u, 11000u, 384000u, 705600u, 1u, 16777215u}) {
        Params p;
        p.sample_rate = rate;
        put("rate_custom_" + std::to_string(rate), p, clean);
    }
    {
        Params p;
        p.flags.hybrid = true;
        p.flags.shaping = true;
        p.flags.hybrid_bitrate = true;
        p.flags.balanced = true;
        p.flags.iir = true;
        put("hybrid_flags", p, clean);
    }
    {
        Params p;
        p.flags.joint = true;
        p.flags.cross = true;
        p.flags.ext_int = true;
        p.flags.shift = 5;
        p.flags.reserved27 = true;
        put("joint_cross_shift_reserved", p, clean);
    }
    {
        Params p;
        p.channels = 1;
        p.flags.mono = true;
        p.flags.false_stereo = true;
        put("false_stereo_flag", p, clean);
    }
    {
        Params p;
        p.dsd = true;
        p.bits = 8;
        p.sample_rate = 44100;
        put("dsd_flag_only", p, clean);
    }
    {
        Params p;
        p.dsd = true;
        p.bits = 8;
        p.sample_rate = 44100;
        p.dsd_shift = 3;
        put("dsd_shift_subblock", p, clean);
    }
    {
        Params p;
        p.leading_meta_blocks = 1;
        p.trailing_meta_blocks = 1;
        put("meta_blocks_riff_header_trailer", p, clean);
    }
    {
        Params p;
        p.leading_meta_blocks = 2;
        put("two_leading_meta_blocks", p, clean);
    }
    {
        Params p;
        p.unknown_total = true;
        put("total_unknown", p, {"total samples unknown"});
    }
    {
        Params p;
        p.first_block_index = 5000;
        put("first_block_index_not_zero", p, {"block_index"});
    }
    {
        Params p;
        p.first_block_index = 0x100000007ull;
        put("first_block_index_40bit", p, {"block_index"});
    }
    {
        Params p;
        p.sequences = 5;
        p.samples_per_block = 0x40000000u;
        p.bitstream_bytes = 4;
        put("total_samples_40bit", p, clean);
    }
    {
        Params p;
        p.total_samples = 0x123456789ull;
        put("total_samples_40bit_mismatch", p, {"differs from the sum"});
    }
    for (const uint32_t ch : {3u, 4u, 5u, 6u, 8u}) {
        Params p;
        p.channels = ch;
        p.channel_info_auto = true;
        p.info_size = 4;
        put("ch" + std::to_string(ch) + "_info_size4", p, clean);
    }
    for (const int size : {1, 2, 3, 4, 5, 6, 7}) {
        Params p;
        p.channels = 6;
        p.channel_info_auto = true;
        p.info_size = size;
        p.channel_mask = 0x3F;
        put("ch6_mask3f_infosize" + std::to_string(size), p, clean);
    }
    {
        Params p;
        p.channels = 3;
        put("ch3_no_channel_info", p, clean);
    }
    {
        Params p;
        p.channels = 8;
        p.channel_info_auto = true;
        p.info_size = 7;
        p.channel_mask = 0x0000063F;
        p.bits = 24;
        p.sample_rate = 96000;
        put("ch8_info_size7_24bit_96k", p, clean);
    }
    {
        Params p;
        p.channels = 2;
        p.channel_info = ChannelInfo{2, 1, 3, 3};
        put("stereo_with_channel_info", p, clean);
    }
    {
        Params p;
        p.bitstream_bytes = 301;   // odd and large: the small form holds 255 words (510 bytes)
        put("bitstream_odd_301", p, clean);
    }
    {
        Params p;
        p.bitstream_bytes = 2000;
        put("bitstream_large_form_2000", p, clean);
    }
    {
        Params p;
        p.before = {SubBlock{kIdDummy, Bytes(7, std::byte{0}), true, std::nullopt}, SubBlock{kIdUnknownOptional, Bytes(5, std::byte{0x11}), false, std::nullopt},
                    SubBlock{kIdDummy, Bytes(), false, std::nullopt}};
        put("subblocks_odd_large_unknown_empty", p, clean);
    }
    {
        Params p;
        p.md5 = true;
        put("md5_subblock", p, clean);
    }
    for (const int n : {2, 4}) {
        Params p;
        p.checksum_bytes = n;
        put("block_checksum_" + std::to_string(n), p, clean);
    }
    {
        Params p;
        p.flags.hybrid = true;
        p.correction_bytes = 50;
        p.extended_bytes = 30;
        put("hybrid_extended_and_correction_subblocks", p, clean);
    }
    {
        Params p;
        p.tags.front = apeb::id3v2_tag(300);
        put("id3v2_front", p, clean);
    }
    {
        Params p;
        p.tags.ape_tag = true;
        p.tags.id3v1 = true;
        put("ape_id3v1_behind", p, clean);
    }
    {
        Params p;
        p.tags.ape_tag = true;
        p.tags.ape_header = false;
        put("apev2_footer_only", p, clean);
    }
    {
        Params p;
        p.tags.front = apeb::id3v2_tag(64);
        p.tags.ape_tag = true;
        p.tags.id3v1 = true;
        p.leading_meta_blocks = 1;
        p.trailing_meta_blocks = 1;
        p.channels = 6;
        p.channel_info_auto = true;
        p.md5 = true;
        p.checksum_bytes = 4;
        put("everything", p, clean);
    }
    {
        Params p;
        p.version = 0x402;
        put("version_0x402", p, clean);
    }
    {
        Params p;
        p.version = 0x407;
        put("version_0x407", p, clean);
    }
    {
        Params p;
        p.version = 0x401;
        put("version_0x401_out_of_range", p, {"version 0x401"});
    }
    {
        Params p;
        p.version = 0x411;
        put("version_0x411_out_of_range", p, {"version 0x411"});
    }
    {
        Params p;
        p.ck_delta_last = 100;
        put("cksize_past_end", p, {"reaches past the end"});
    }
    {
        // the file of the ABI callers: one stereo block of 4,000 samples at 44,100 Hz, 16 bits, an APEv2 tag with Title and Artist
        Params p;
        p.sequences = 1;
        p.samples_per_block = 4000;
        p.bitstream_bytes = 16;
        p.tags.ape_tag = true;
        p.tags.ape_items = {{"Title", "Title"}, {"Artist", "Artist"}};
        put("abi_caller", p, clean);
    }
    {
        // the DSD file of the ABI callers: one stereo block, header rate 44,100 Hz, sub-block 0x0e with the shift 3 (rate_multiplier 8), no tags
        Params p;
        p.dsd = true;
        p.bits = 8;
        p.sample_rate = 44100;
        p.dsd_shift = 3;
        p.sequences = 1;
        p.samples_per_block = 4000;
        p.bitstream_bytes = 16;
        put("abi_caller_dsd", p, clean);
    }
}

}  // namespace testsupport::wvb
