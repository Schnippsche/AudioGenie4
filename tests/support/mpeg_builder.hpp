// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic MPEG audio files for the tests: frames with a valid header and a zero payload, constant and variable bit rate streams,
// junk, and tags around them.  The tables here are written independently of src/formats/mpeg_frame.cpp, and the builder is checked against
// FFmpeg (tools/check/mpeg_reference.py --selftest), so that "a valid frame" is not defined by the library alone (lesson L10).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace testsupport::mpegb {

using Bytes = std::vector<std::byte>;

struct FrameSpec {
    int version = 3;         // the header bits: 3 = MPEG 1, 2 = MPEG 2, 0 = MPEG 2.5
    int layer = 3;           // 1, 2 or 3
    int kbps = 128;
    unsigned sample_rate = 44100;
    bool padding = false;
    int mode = 0;            // the header bits: 0 stereo, 1 joint stereo, 2 dual channel, 3 mono
    bool crc = false;        // protection bit 0 and two CRC bytes behind the header
};

inline int bitrate_index(const FrameSpec& s) {
    static const int mpeg1[3][14] = {
        {32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
        {32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
        {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}};
    static const int mpeg2[3][14] = {
        {32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
        {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
        {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}};
    const int(*table)[14] = s.version == 3 ? mpeg1 : mpeg2;
    for (int i = 0; i < 14; ++i)
        if (table[s.layer - 1][i] == s.kbps) return i + 1;
    return -1;
}

inline int sample_rate_index(const FrameSpec& s) {
    static const unsigned rates[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};
    const int row = s.version == 3 ? 0 : (s.version == 2 ? 1 : 2);
    for (int i = 0; i < 3; ++i)
        if (rates[row][i] == s.sample_rate) return i;
    return -1;
}

// The bytes per frame without the padding slot, as the exact fraction num / sample_rate (num = 144000 * kbps for Layer II and for Layer III
// of MPEG 1, 72000 * kbps for Layer III of MPEG 2 and 2.5, 12000 * kbps for Layer I whose unit is a 4-byte slot).
inline uint64_t length_numerator(const FrameSpec& s) {
    if (s.layer == 1) return 12000ull * s.kbps;
    if (s.layer == 2 || s.version == 3) return 144000ull * s.kbps;
    return 72000ull * s.kbps;
}

inline unsigned frame_length(const FrameSpec& s) {
    const unsigned units = static_cast<unsigned>(length_numerator(s) / s.sample_rate) + (s.padding ? 1u : 0u);
    return s.layer == 1 ? units * 4 : units;
}

inline Bytes frame(const FrameSpec& s) {
    const int bi = bitrate_index(s);
    const int si = sample_rate_index(s);
    if (bi < 0 || si < 0) return {};
    const unsigned layer_bits = s.layer == 1 ? 3u : (s.layer == 2 ? 2u : 1u);
    Bytes f(frame_length(s), std::byte{0});
    f[0] = std::byte{0xFF};
    f[1] = static_cast<std::byte>(0xE0u | (static_cast<unsigned>(s.version) << 3) | (layer_bits << 1) | (s.crc ? 0u : 1u));
    f[2] = static_cast<std::byte>((static_cast<unsigned>(bi) << 4) | (static_cast<unsigned>(si) << 2) | (s.padding ? 2u : 0u));
    f[3] = static_cast<std::byte>(static_cast<unsigned>(s.mode) << 6);
    return f;
}

inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }

inline Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes all;
    for (const Bytes& p : parts) append(all, p);
    return all;
}

// `count` frames of a constant bit rate whose padding bits follow the exact fractional length, as an encoder with the right average does.
inline Bytes cbr(size_t count, FrameSpec s) {
    const uint64_t num = length_numerator(s);
    const uint64_t base = num / s.sample_rate;
    Bytes all;
    for (size_t i = 0; i < count; ++i) {
        const uint64_t before = (static_cast<uint64_t>(i) * num) / s.sample_rate;
        const uint64_t after = (static_cast<uint64_t>(i + 1) * num) / s.sample_rate;
        s.padding = (after - before - base) != 0;
        append(all, frame(s));
    }
    return all;
}

// One frame per entry, each with its own bit rate and no padding.
inline Bytes vbr(const std::vector<int>& kbps_list, FrameSpec s) {
    Bytes all;
    for (int k : kbps_list) {
        s.kbps = k;
        s.padding = false;
        append(all, frame(s));
    }
    return all;
}

inline Bytes text(std::string_view t) {
    Bytes b;
    for (char c : t) b.push_back(static_cast<std::byte>(c));
    return b;
}

inline Bytes zeros(size_t n) { return Bytes(n, std::byte{0}); }

// Pseudo-random bytes that never contain 0xFF (so there is no sync byte in them).
inline Bytes junk(size_t n, uint32_t seed = 1) {
    Bytes b(n);
    uint32_t x = seed * 2654435761u + 12345u;
    for (auto& v : b) {
        x = x * 1664525u + 1013904223u;
        v = static_cast<std::byte>((x >> 24) % 255);   // 0..254
    }
    return b;
}

// Bytes like the inside of a JPEG or of a damaged recording: many 0xFF bytes followed by values that look like frame headers, but no chain of
// frames at the calculated distances.
inline Bytes junk_with_syncs(size_t n, uint32_t seed = 1) {
    Bytes b = junk(n, seed);
    uint32_t x = seed * 40503u + 7u;
    for (size_t i = 0; i + 4 <= n; i += 37 + (x >> 28)) {
        x = x * 1664525u + 1013904223u;
        b[i] = std::byte{0xFF};
        b[i + 1] = static_cast<std::byte>(0xE0u | ((x >> 8) & 0x1Fu));   // all sync bits, random version/layer/protection
        b[i + 2] = static_cast<std::byte>((x >> 16) & 0xFFu);
        b[i + 3] = static_cast<std::byte>((x >> 24) & 0xFFu);
    }
    return b;
}

inline Bytes id3v2(size_t payload, bool with_syncs = true, uint8_t major = 3) {
    Bytes b;
    b.reserve(10 + payload);   // also keeps gcc 15 from a false -Warray-bounds on the growing vector
    append(b, text("ID3"));
    b.push_back(static_cast<std::byte>(major));
    b.push_back(std::byte{0});
    b.push_back(std::byte{0});
    b.push_back(static_cast<std::byte>((payload >> 21) & 0x7F));
    b.push_back(static_cast<std::byte>((payload >> 14) & 0x7F));
    b.push_back(static_cast<std::byte>((payload >> 7) & 0x7F));
    b.push_back(static_cast<std::byte>(payload & 0x7F));
    append(b, with_syncs ? junk_with_syncs(payload, 7) : zeros(payload));
    return b;
}

inline Bytes id3v1() {   // built in place: inserting into a growing vector made gcc 13 (-O3) report a false -Warray-bounds
    Bytes b(128, std::byte{0});
    b[0] = std::byte{'T'};
    b[1] = std::byte{'A'};
    b[2] = std::byte{'G'};
    return b;
}

// CRC-16/ARC (polynomial 0x8005, reflected, start 0), written bit by bit here; the check value of "123456789" is 0xBB3D.
inline uint16_t crc16_arc(const std::byte* data, size_t n, uint16_t crc = 0) {
    for (size_t i = 0; i < n; ++i) {
        crc = static_cast<uint16_t>(crc ^ static_cast<uint16_t>(data[i]));
        for (int bit = 0; bit < 8; ++bit) crc = static_cast<uint16_t>((crc & 1) ? ((crc >> 1) ^ 0xA001) : (crc >> 1));
    }
    return crc;
}

// Bytes from the start of a frame to the side information's end, where a Xing/Info header begins: the header (4), a CRC (2) if present, and
// the side information (32 or 17 bytes for MPEG 1 stereo or mono, 17 or 9 for MPEG 2 and 2.5).
inline size_t xing_offset(const FrameSpec& s) {
    const bool mono = s.mode == 3;
    const size_t side = s.version == 3 ? (mono ? 17 : 32) : (mono ? 9 : 17);
    return 4 + (s.crc ? 2 : 0) + side;
}

inline void put_be32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + static_cast<size_t>(i)] = static_cast<std::byte>((v >> (24 - 8 * i)) & 0xFF);
}

inline void put_be16(Bytes& b, size_t at, uint16_t v) {
    b[at] = static_cast<std::byte>(v >> 8);
    b[at + 1] = static_cast<std::byte>(v & 0xFF);
}

struct XingSpec {
    bool info = false;            // "Info" (constant bit rate) instead of "Xing"
    uint32_t flags = 0x0F;        // bit 0 frames, bit 1 bytes, bit 2 table of contents, bit 3 quality
    uint32_t frames = 0;
    uint32_t bytes = 0;
    uint32_t quality = 0;
    bool lame = false;            // a LAME tag behind the fields (only meaningful with flags 0x0F)
    std::string_view encoder = "LAME3.100";
    uint8_t revision = 0;
    uint8_t vbr_method = 0;
    uint16_t delay = 0;           // 12 bits
    uint16_t padding = 0;         // 12 bits
    uint32_t music_length = 0;
    uint16_t music_crc = 0;
    bool correct_tag_crc = true;
};

// A frame of `s` (128 kbit/s at 44.1 kHz by default) whose payload holds a Xing/Info header and, if asked, a LAME tag with its CRC.
inline Bytes xing_frame(FrameSpec s, const XingSpec& x) {
    Bytes f = frame(s);
    size_t p = xing_offset(s);
    const Bytes id = text(x.info ? "Info" : "Xing");
    std::copy(id.begin(), id.end(), f.begin() + static_cast<std::ptrdiff_t>(p));
    put_be32(f, p + 4, x.flags);
    size_t q = p + 8;
    if (x.flags & 1) { put_be32(f, q, x.frames); q += 4; }
    if (x.flags & 2) { put_be32(f, q, x.bytes); q += 4; }
    if (x.flags & 4) {   // a table of contents whose bytes differ from the other fields
        for (size_t i = 0; i < 100; ++i) f[q + i] = static_cast<std::byte>(0xA0 + (i % 50));
        q += 100;
    }
    if (x.flags & 8) { put_be32(f, q, x.quality); q += 4; }
    if (x.lame) {
        const size_t t = p + 120;   // the LAME tag follows the four fields of a header with flags 0x0F
        for (size_t i = 0; i < 9; ++i) f[t + i] = static_cast<std::byte>(i < x.encoder.size() ? x.encoder[i] : ' ');
        f[t + 9] = static_cast<std::byte>((x.revision << 4) | (x.vbr_method & 0x0F));
        f[t + 10] = std::byte{160};   // lowpass 16 kHz
        f[t + 21] = static_cast<std::byte>(x.delay >> 4);
        f[t + 22] = static_cast<std::byte>(((x.delay & 0x0F) << 4) | ((x.padding >> 8) & 0x0F));
        f[t + 23] = static_cast<std::byte>(x.padding & 0xFF);
        put_be32(f, t + 28, x.music_length);
        put_be16(f, t + 32, x.music_crc);
        // the specification: CRC-16 of the first 190 bytes of the frame, computed while the CRC field is still zero
        Bytes first190(190, std::byte{0});
        std::copy(f.begin(), f.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(190, f.size())), first190.begin());
        uint16_t crc = crc16_arc(first190.data(), first190.size());
        if (!x.correct_tag_crc) crc = static_cast<uint16_t>(crc ^ 0x0101);
        put_be16(f, t + 34, crc);
    }
    return f;
}

// A frame with a VBRI header of Fraunhofer, always 32 bytes behind the frame header.
inline Bytes vbri_frame(FrameSpec s, uint16_t version, uint16_t delay, uint16_t quality, uint32_t bytes, uint32_t frames) {
    Bytes f = frame(s);
    const size_t p = 36;
    const Bytes id = text("VBRI");
    std::copy(id.begin(), id.end(), f.begin() + static_cast<std::ptrdiff_t>(p));
    put_be16(f, p + 4, version);
    put_be16(f, p + 6, delay);
    put_be16(f, p + 8, quality);
    put_be32(f, p + 10, bytes);
    put_be32(f, p + 14, frames);
    return f;
}

}  // namespace testsupport::mpegb
