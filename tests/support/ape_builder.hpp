// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic Monkey's Audio files for the tests.  Every byte layout here is written from the digest docs/formats/monkeys-audio-sources.md
// (MACLib.h / APEHeader.h of Monkey's Audio and FFmpeg's ape.c), never from src/; the builder is checked against tools/check/ape_audio_reference.py
// (an independent reader), ffprobe and mutagen through tools/check/ape_audio_reference.py --selftest, so that "a valid file" is not defined by the
// library alone (lesson L10).
//
// The frames are pseudo-random bytes (the builder writes no real Monkey's Audio bitstream; the container reader never decodes a frame).  The size of
// every frame is rounded up to a multiple of 4, so that the offsets of the seek table are 4-byte aligned relative to the first frame, as FFmpeg's
// demuxer expects.  All integers are little endian.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace testsupport::apeb {

using Bytes = std::vector<std::byte>;
using Md5Digest = std::array<uint8_t, 16>;

// The format flags (MACLib.h; all obsolete in the new format, where the bits per sample are in APE_HEADER).
inline constexpr uint32_t kFlag8Bit = 1;
inline constexpr uint32_t kFlagCrc = 2;
inline constexpr uint32_t kFlagHasPeakLevel = 4;
inline constexpr uint32_t kFlag24Bit = 8;
inline constexpr uint32_t kFlagHasSeekElements = 16;
inline constexpr uint32_t kFlagCreateWavHeader = 32;

// The first version with the descriptor ("new format"), version x 1000.
inline constexpr uint32_t kNewFormatVersion = 3980;

namespace detail {

inline void put_le(Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }
inline void append_text(Bytes& to, const std::string& text) {
    for (const char c : text) to.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
}
inline uint32_t round_up4(uint32_t v) { return (v + 3u) & ~3u; }

}  // namespace detail

// ---- MD5 (RFC 1321), for the cFileMD5 field of the descriptor

class Md5 {
public:
    void update(const Bytes& b) {
        for (const std::byte x : b) {
            block_[fill_++] = static_cast<uint8_t>(x);
            if (fill_ == 64) {
                transform();
                fill_ = 0;
            }
            ++length_;
        }
    }
    Md5Digest finish() {
        const uint64_t bits = length_ * 8;
        const auto pad = [&](uint8_t v) {
            block_[fill_++] = v;
            if (fill_ == 64) {
                transform();
                fill_ = 0;
            }
        };
        pad(0x80);
        while (fill_ != 56) pad(0);
        for (int i = 0; i < 8; ++i) pad(static_cast<uint8_t>((bits >> (8 * i)) & 0xFF));
        Md5Digest d{};
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k) d[static_cast<size_t>(4 * i + k)] = static_cast<uint8_t>((state_[static_cast<size_t>(i)] >> (8 * k)) & 0xFF);
        return d;
    }

private:
    static uint32_t rotl(uint32_t v, int s) { return (v << s) | (v >> (32 - s)); }
    void transform() {
        static const int kShift[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
        uint32_t m[16];
        for (size_t i = 0; i < 16; ++i)
            m[i] = static_cast<uint32_t>(block_[4 * i]) | (static_cast<uint32_t>(block_[4 * i + 1]) << 8) | (static_cast<uint32_t>(block_[4 * i + 2]) << 16) |
                   (static_cast<uint32_t>(block_[4 * i + 3]) << 24);
        uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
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
            const uint32_t k = static_cast<uint32_t>(std::floor(std::fabs(std::sin(static_cast<double>(i + 1))) * 4294967296.0));
            const uint32_t tmp = d;
            d = c;
            c = b;
            b = b + rotl(a + f + k + m[g], kShift[i / 16][i % 4]);
            a = tmp;
        }
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
    }
    uint32_t state_[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    uint8_t block_[64] = {};
    size_t fill_ = 0;
    uint64_t length_ = 0;
};

inline Md5Digest md5(const Bytes& b) {
    Md5 m;
    m.update(b);
    return m.finish();
}

// ---- the specification of a file

struct Spec {
    uint32_t version = 3990;           // version x 1000; 3980 and later: the new format with the descriptor, below: the old format
    uint32_t level = 2000;             // nCompressionLevel: 1000 fast .. 5000 insane
    uint32_t format_flags = 0;         // new format: written as is; old format: or-ed with the flags derived from the other options
    uint32_t sample_rate = 44100;
    uint32_t channels = 2;
    uint32_t bits = 16;                // new format: nBitsPerSample as is; old format: 8, 16 or 24 (flags 1 and 8)
    uint32_t blocks_per_frame = 73728; // new format only (the old format derives it from the version and the level)
    uint32_t final_frame_blocks = 1000;
    uint32_t frames = 3;               // the number of frames, unless frame_sizes is given
    uint32_t frame_bytes = 1000;       // the size of every frame (rounded up to a multiple of 4)
    std::vector<uint32_t> frame_sizes; // when not empty: one entry per frame (rounded up to a multiple of 4), overrides frames and frame_bytes

    Bytes header_data;                 // the WAV header of the original file (new format: header data; old format: after the header, unless create_wav_header)
    Bytes terminating;                 // the data behind the audio of the original file
    bool seek_table = true;            // false: no seek table (new format: nSeekTableBytes 0; old format needs seek_elements then, with a count of 0)

    // new format
    uint32_t descriptor_extra = 0;     // nDescriptorBytes = 52 + descriptor_extra (the extra bytes are 0xDD)
    uint32_t header_extra = 0;         // nHeaderBytes = 24 + header_extra (the extra bytes are 0xEE)
    std::optional<Md5Digest> md5;      // the cFileMD5 field; empty: computed as the digest says
    uint32_t frame_bytes_high_field = 0;   // nAPEFrameDataBytesHigh as written (a file of more than 4 GiB cannot be built, so this makes the layout inconsistent)

    // old format
    bool peak_level = false;           // flag 4 and a peak level (0x1234ABCD) behind the header
    bool seek_elements = false;        // flag 16 and a count of the seek elements behind the header
    bool create_wav_header = false;    // flag 32: the WAV header is not stored (the header field says 44)

    // around the file
    Bytes front;                       // bytes in front of "MAC " (an ID3v2 tag, junk)
    bool ape_tag = false;              // an APE tag behind the terminating data
    uint32_t ape_version = 2000;       // 1000: APEv1 (no header), 2000: APEv2
    bool ape_header = true;            // APEv2: with the header (the footer is always written)
    std::vector<std::pair<std::string, std::string>> ape_items = {{"Title", "Synthetic"}, {"Artist", "Builder"}};
    bool id3v1 = false;                // a 128-byte ID3v1 tag at the very end
};

struct Built {
    Bytes bytes;
    bool new_format = true;
    uint64_t junk_length = 0;          // bytes in front of "MAC "
    uint64_t descriptor_offset = 0;    // the offset of "MAC " (new format: of the descriptor, old format: of the header)
    uint64_t header_offset = 0;        // APE_HEADER (new format) / APE_HEADER_OLD (old format, the same as descriptor_offset)
    uint64_t seek_table_offset = 0;
    uint64_t seek_table_bytes = 0;
    uint64_t bit_table_offset = 0;     // old format below 3810 only, else 0
    uint64_t header_data_offset = 0;
    uint64_t first_frame_offset = 0;
    uint64_t frames_end = 0;           // the end of the frame data = the start of the terminating data
    uint64_t terminating_end = 0;      // the end of the terminating data
    uint64_t tag_start = 0;            // the start of the tags at the end (the file size when there are none)
    uint64_t ape_tag_offset = 0;       // 0 when there is none
    uint64_t ape_tag_size = 0;         // header, items and footer
    uint64_t id3v1_offset = 0;         // 0 when there is none
    uint64_t total_blocks = 0;
    uint32_t blocks_per_frame = 0;     // as stored (new format) or derived (old format)
    std::vector<uint64_t> frame_offsets;   // absolute offsets in the file (the seek table holds them without the junk)
    std::vector<uint32_t> frame_sizes;     // the sizes as written (rounded up to a multiple of 4)
    Md5Digest md5{};                   // the field as written (new format; zeros for the old format)
};

// The blocks per frame of the old format, which does not store them (digest, "The old format").
inline uint32_t old_blocks_per_frame(uint32_t version, uint32_t level) {
    if (version >= 3950) return 73728u * 4u;
    if (version >= 3900 || (version >= 3800 && level >= 4000)) return 73728u;
    return 9216u;
}

// A canonical 44-byte WAV header (RIFF, "fmt " PCM, "data") for the header data of the original file.
inline Bytes wav_header(uint32_t channels, uint32_t rate, uint32_t bits, uint32_t data_bytes) {
    Bytes b;
    detail::append_text(b, "RIFF");
    detail::put_le(b, 36u + data_bytes, 4);
    detail::append_text(b, "WAVEfmt ");
    detail::put_le(b, 16, 4);
    detail::put_le(b, 1, 2);
    detail::put_le(b, channels, 2);
    detail::put_le(b, rate, 4);
    detail::put_le(b, static_cast<uint64_t>(rate) * channels * (bits / 8), 4);
    detail::put_le(b, static_cast<uint64_t>(channels) * (bits / 8), 2);
    detail::put_le(b, bits, 2);
    detail::append_text(b, "data");
    detail::put_le(b, data_bytes, 4);
    return b;
}

// An ID3v2.3 tag header with a zero body of `body_bytes` (the size is synchsafe).
inline Bytes id3v2_tag(uint32_t body_bytes) {
    Bytes b;
    detail::append_text(b, "ID3");
    b.push_back(std::byte{3});
    b.push_back(std::byte{0});
    b.push_back(std::byte{0});
    for (int shift = 21; shift >= 0; shift -= 7) b.push_back(static_cast<std::byte>((body_bytes >> shift) & 0x7F));
    b.insert(b.end(), body_bytes, std::byte{0});
    return b;
}

namespace detail {

inline Bytes frame_bytes_of(uint32_t index, uint32_t size) {
    Bytes b(size);
    uint32_t x = 0x9E3779B9u ^ (index * 2654435761u + 1u);
    for (uint32_t i = 0; i < size; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b[i] = static_cast<std::byte>(x & 0xFF);
    }
    return b;
}

inline Bytes ape_tag_bytes(const Spec& s, uint64_t& total_size) {
    Bytes items;
    for (const auto& [key, value] : s.ape_items) {
        put_le(items, value.size(), 4);
        put_le(items, 0, 4);
        append_text(items, key);
        items.push_back(std::byte{0});
        append_text(items, value);
    }
    const bool v2 = s.ape_version >= 2000;
    const bool header = v2 && s.ape_header;
    const auto fixed = [&](uint32_t flags) {
        Bytes b;
        append_text(b, "APETAGEX");
        put_le(b, s.ape_version, 4);
        put_le(b, items.size() + 32, 4);   // the items and the footer, not the header
        put_le(b, s.ape_items.size(), 4);
        put_le(b, flags, 4);
        put_le(b, 0, 8);
        return b;
    };
    Bytes out;
    if (header) append(out, fixed(0xA0000000u));              // contains a header, contains a footer, this is the header
    append(out, items);
    append(out, fixed(v2 ? (header ? 0x80000000u : 0u) : 0u));   // the footer; bit 31: the tag has a header
    total_size = out.size();
    return out;
}

inline Bytes id3v1_bytes() {
    Bytes b(128, std::byte{0});
    const std::string text = "TAG";
    for (size_t i = 0; i < text.size(); ++i) b[i] = static_cast<std::byte>(text[i]);
    const std::string title = "Synthetic ID3v1";
    for (size_t i = 0; i < title.size(); ++i) b[3 + i] = static_cast<std::byte>(title[i]);
    b[127] = std::byte{0xFF};   // genre: none
    return b;
}

}  // namespace detail

inline Built build(const Spec& s) {
    Built r;
    r.new_format = s.version >= kNewFormatVersion;
    std::vector<uint32_t> sizes;
    if (s.frame_sizes.empty()) {
        sizes.assign(s.frames, detail::round_up4(s.frame_bytes));
    } else {
        for (const uint32_t v : s.frame_sizes) sizes.push_back(detail::round_up4(v));
    }
    const uint32_t nframes = static_cast<uint32_t>(sizes.size());
    uint64_t frame_total = 0;
    for (const uint32_t v : sizes) frame_total += v;
    r.frame_sizes = sizes;
    r.blocks_per_frame = r.new_format ? s.blocks_per_frame : old_blocks_per_frame(s.version, s.level);
    r.total_blocks = nframes ? static_cast<uint64_t>(nframes - 1) * r.blocks_per_frame + s.final_frame_blocks : 0;

    Bytes frames;
    for (uint32_t i = 0; i < nframes; ++i) detail::append(frames, detail::frame_bytes_of(i, sizes[i]));

    Bytes out = s.front;
    r.junk_length = out.size();
    r.descriptor_offset = out.size();

    const auto seek_bytes_of = [&](uint64_t first_frame_rel) {
        Bytes t;
        uint64_t at = first_frame_rel;
        for (const uint32_t v : sizes) {
            detail::put_le(t, at, 4);
            at += v;
        }
        return t;
    };

    if (r.new_format) {
        const uint64_t desc_bytes = 52u + s.descriptor_extra;
        const uint64_t hdr_bytes = 24u + s.header_extra;
        const uint64_t seek_bytes = s.seek_table ? 4ull * nframes : 0;
        const uint64_t first_rel = desc_bytes + hdr_bytes + seek_bytes + s.header_data.size();

        Bytes header;
        detail::put_le(header, s.level, 2);
        detail::put_le(header, s.format_flags, 2);
        detail::put_le(header, s.blocks_per_frame, 4);
        detail::put_le(header, s.final_frame_blocks, 4);
        detail::put_le(header, nframes, 4);
        detail::put_le(header, s.bits, 2);
        detail::put_le(header, s.channels, 2);
        detail::put_le(header, s.sample_rate, 4);
        header.insert(header.end(), s.header_extra, std::byte{0xEE});
        const Bytes seek = s.seek_table ? seek_bytes_of(first_rel) : Bytes{};

        // cFileMD5, out of order: from the end of the seek table to the end of the terminating data, then from the end of the descriptor to the end
        // of the seek table (the header and the seek table)
        Md5 m;
        m.update(s.header_data);
        m.update(frames);
        m.update(s.terminating);
        m.update(header);
        m.update(seek);
        r.md5 = s.md5 ? *s.md5 : m.finish();

        detail::append_text(out, "MAC ");
        detail::put_le(out, s.version, 2);
        detail::put_le(out, 0, 2);   // padding
        detail::put_le(out, desc_bytes, 4);
        detail::put_le(out, hdr_bytes, 4);
        detail::put_le(out, seek_bytes, 4);
        detail::put_le(out, s.header_data.size(), 4);
        detail::put_le(out, frame_total & 0xFFFFFFFFu, 4);
        detail::put_le(out, s.frame_bytes_high_field, 4);
        detail::put_le(out, s.terminating.size(), 4);
        for (const uint8_t v : r.md5) out.push_back(static_cast<std::byte>(v));
        out.insert(out.end(), s.descriptor_extra, std::byte{0xDD});

        r.header_offset = out.size();
        detail::append(out, header);
        r.seek_table_offset = out.size();
        r.seek_table_bytes = seek_bytes;
        detail::append(out, seek);
        r.header_data_offset = out.size();
        detail::append(out, s.header_data);
    } else {
        if (s.bits != 8 && s.bits != 16 && s.bits != 24) throw std::invalid_argument("the old format knows 8, 16 and 24 bits only");
        if (!s.seek_table && !s.seek_elements) throw std::invalid_argument("the old format without a seek table needs the seek elements flag");
        uint32_t flags = s.format_flags;
        if (s.bits == 8) flags |= kFlag8Bit;
        if (s.bits == 24) flags |= kFlag24Bit;
        if (s.peak_level) flags |= kFlagHasPeakLevel;
        if (s.seek_elements) flags |= kFlagHasSeekElements;
        if (s.create_wav_header) flags |= kFlagCreateWavHeader;
        const Bytes wav = s.create_wav_header ? Bytes{} : s.header_data;
        const uint64_t header_field = s.create_wav_header ? 44 : s.header_data.size();
        const uint64_t seek_entries = s.seek_table ? nframes : 0;
        const bool bit_table = s.version < 3810;

        r.header_offset = out.size();
        detail::append_text(out, "MAC ");
        detail::put_le(out, s.version, 2);
        detail::put_le(out, s.level, 2);
        detail::put_le(out, flags, 2);
        detail::put_le(out, s.channels, 2);
        detail::put_le(out, s.sample_rate, 4);
        detail::put_le(out, header_field, 4);
        detail::put_le(out, s.terminating.size(), 4);
        detail::put_le(out, nframes, 4);
        detail::put_le(out, s.final_frame_blocks, 4);
        if (s.peak_level) detail::put_le(out, 0x1234ABCDu, 4);
        if (s.seek_elements) detail::put_le(out, seek_entries, 4);
        r.header_data_offset = out.size();
        detail::append(out, wav);
        r.seek_table_offset = out.size();
        r.seek_table_bytes = 4 * seek_entries;
        const uint64_t first_rel = (out.size() - r.junk_length) + 4 * seek_entries + (bit_table ? nframes : 0);
        if (s.seek_table) detail::append(out, seek_bytes_of(first_rel));
        if (bit_table) {
            r.bit_table_offset = out.size();
            out.insert(out.end(), nframes, std::byte{0});
        }
    }

    r.first_frame_offset = out.size();
    uint64_t at = out.size();
    for (const uint32_t v : sizes) {
        r.frame_offsets.push_back(at);
        at += v;
    }
    detail::append(out, frames);
    r.frames_end = out.size();
    detail::append(out, s.terminating);
    r.terminating_end = out.size();
    r.tag_start = out.size();

    if (s.ape_tag) {
        uint64_t total = 0;
        const Bytes tag = detail::ape_tag_bytes(s, total);
        r.ape_tag_offset = out.size();
        r.ape_tag_size = total;
        detail::append(out, tag);
    }
    if (s.id3v1) {
        r.id3v1_offset = out.size();
        detail::append(out, detail::id3v1_bytes());
    }
    r.bytes = std::move(out);
    return r;
}

// The example files of the tests and the seeds: the files exported for the reference, ffprobe and mutagen self-check
// (tests/test_ape_builder.cpp, tools/check/ape_audio_reference.py) and the seeds of the fuzz target (fuzz/make_seeds.cpp).
inline void for_each_example(const std::function<void(const std::string&, const Spec&)>& put) {
    // ---- the new format
    put("new_3990", Spec{});
    {
        Spec s;
        s.version = 3980;
        put("new_3980", s);
    }
    for (const uint32_t level : {1000u, 2000u, 3000u, 4000u, 5000u}) {
        Spec s;
        s.level = level;
        put("new_level_" + std::to_string(level), s);
    }
    {
        Spec s;
        s.descriptor_extra = 16;
        s.header_extra = 8;
        put("new_extra_bytes", s);
    }
    {
        Spec s;
        s.header_data = wav_header(2, 44100, 16, 3000);
        put("new_header_data", s);
    }
    {
        Spec s;
        s.terminating = Bytes(37, std::byte{0x5A});
        put("new_terminating", s);
    }
    {
        Spec s;
        s.header_data = wav_header(2, 44100, 16, 3000);
        s.terminating = Bytes(10, std::byte{0x11});
        s.descriptor_extra = 4;
        put("new_header_data_terminating_extra", s);
    }
    {
        Spec s;
        s.front = id3v2_tag(500);
        put("new_id3v2_front", s);
    }
    {
        Spec s;
        s.ape_tag = true;
        s.id3v1 = true;
        put("new_ape_id3v1_behind", s);
    }
    {
        Spec s;
        s.ape_tag = true;
        s.ape_header = false;
        put("new_apev2_footer_only", s);
    }
    {
        Spec s;
        s.front = id3v2_tag(64);
        s.header_data = wav_header(2, 44100, 16, 3000);
        s.terminating = Bytes(6, std::byte{0x22});
        s.ape_tag = true;
        s.id3v1 = true;
        put("new_everything", s);
    }
    {
        Spec s;
        s.channels = 1;
        put("new_mono", s);
    }
    {
        Spec s;
        s.bits = 8;
        put("new_8bit", s);
    }
    {
        Spec s;
        s.bits = 24;
        s.sample_rate = 96000;
        put("new_24bit_96k", s);
    }
    {
        Spec s;
        s.sample_rate = 8000;
        s.blocks_per_frame = 9216;
        s.final_frame_blocks = 9216;
        s.frames = 1;
        put("new_one_frame_8k", s);
    }
    {
        Spec s;
        s.frames = 40;
        s.frame_bytes = 513;
        s.blocks_per_frame = 9216;
        s.final_frame_blocks = 17;
        put("new_many_frames", s);
    }

    // ---- the old format
    for (const uint32_t version : {3970u, 3950u, 3900u, 3890u, 3820u, 3810u, 3800u}) {
        Spec s;
        s.version = version;
        put("old_" + std::to_string(version), s);
        s.peak_level = true;
        put("old_" + std::to_string(version) + "_peak", s);
        s.peak_level = false;
        s.seek_elements = true;
        put("old_" + std::to_string(version) + "_seek_elements", s);
        s.peak_level = true;
        s.header_data = wav_header(2, 44100, 16, 3000);
        put("old_" + std::to_string(version) + "_peak_seek_wav", s);
    }
    for (const uint32_t level : {1000u, 3000u, 4000u, 5000u}) {
        Spec s;
        s.version = 3890;
        s.level = level;
        put("old_3890_level_" + std::to_string(level), s);
    }
    {
        Spec s;
        s.version = 3970;
        s.create_wav_header = true;
        put("old_3970_create_wav_header", s);
    }
    {
        Spec s;
        s.version = 3970;
        s.bits = 8;
        put("old_3970_8bit", s);
        s.bits = 24;
        put("old_3970_24bit", s);
    }
    {
        Spec s;
        s.version = 3970;
        s.channels = 1;
        s.terminating = Bytes(9, std::byte{0x33});
        put("old_3970_mono_terminating", s);
    }
    {
        Spec s;
        s.version = 3900;
        s.front = id3v2_tag(200);
        s.ape_tag = true;
        s.id3v1 = true;
        put("old_3900_id3v2_front_tags_behind", s);
    }
    {
        Spec s;
        s.version = 3800;
        s.ape_tag = true;
        s.ape_version = 1000;
        put("old_3800_apev1", s);
    }
    {
        // the file of the ABI callers (tests/abi): one frame of 16 bytes, 4,000 samples at 8,000 Hz, 1 channel, 16 bits, an APEv2 tag with Title and Artist
        Spec s;
        s.sample_rate = 8000;
        s.channels = 1;
        s.frames = 1;
        s.frame_bytes = 16;
        s.final_frame_blocks = 4000;
        s.ape_tag = true;
        s.ape_items = {{"Title", "Title"}, {"Artist", "Artist"}};
        put("abi_caller", s);
    }
}

}  // namespace testsupport::apeb
