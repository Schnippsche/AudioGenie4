// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mpeg_vbr.hpp"

#include "core/checked.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace ag4::mpeg {
namespace {

bool id_at(std::span<const std::byte> f, size_t at, std::string_view id) {
    if (at + id.size() > f.size()) return false;
    return std::memcmp(f.data() + at, id.data(), id.size()) == 0;
}

uint32_t be32(std::span<const std::byte> f, size_t at) {
    return (static_cast<uint32_t>(f[at]) << 24) | (static_cast<uint32_t>(f[at + 1]) << 16) | (static_cast<uint32_t>(f[at + 2]) << 8) |
           static_cast<uint32_t>(f[at + 3]);
}

uint16_t be16(std::span<const std::byte> f, size_t at) {
    return static_cast<uint16_t>((static_cast<unsigned>(f[at]) << 8) | static_cast<unsigned>(f[at + 1]));
}

unsigned u8(std::span<const std::byte> f, size_t at) { return static_cast<unsigned>(f[at]); }

// The fields of a Xing/Info header at `at` (the id); nullopt if the frame ends inside them.
std::optional<VbrHeader> xing_fields(std::span<const std::byte> f, size_t at, bool info) {
    if (at + 8 > f.size()) return std::nullopt;
    VbrHeader v;
    v.kind = info ? VbrKind::Info : VbrKind::Xing;
    const uint32_t flags = be32(f, at + 4);
    size_t q = at + 8;
    if (flags & 1) {
        if (q + 4 > f.size()) return std::nullopt;
        v.has_frames = true;
        v.frames = be32(f, q);
        q += 4;
    }
    if (flags & 2) {
        if (q + 4 > f.size()) return std::nullopt;
        v.has_bytes = true;
        v.bytes = be32(f, q);
        q += 4;
    }
    if (flags & 4) q += 100;   // the table of contents
    if (flags & 8) {
        if (q + 4 > f.size()) return std::nullopt;
        v.quality = be32(f, q);
    }
    return v;
}

LameTag lame_tag(std::span<const std::byte> f, size_t xing_at) {
    LameTag t;
    if (xing_at + 8 > f.size() || (be32(f, xing_at + 4) & 0x0F) != 0x0F) return t;   // the tag follows a header with all four fields
    const size_t p = xing_at + 120;
    if (p + 36 > f.size()) return t;
    if (!id_at(f, p, "LAME") && !id_at(f, p, "Lavf") && !id_at(f, p, "Lavc") && !id_at(f, p, "GOGO") && !id_at(f, p, "L3.9")) return t;
    if ((u8(f, p + 9) >> 4) > 1) return t;   // an unknown revision of the tag
    t.found = true;
    for (size_t i = 0; i < 9; ++i) {
        const unsigned c = u8(f, p + i);
        t.encoder[i] = (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : ' ';
    }
    for (int i = 8; i >= 0 && t.encoder[i] == ' '; --i) t.encoder[i] = 0;
    t.revision = static_cast<uint8_t>(u8(f, p + 9) >> 4);
    t.vbr_method = static_cast<uint8_t>(u8(f, p + 9) & 0x0F);
    t.lowpass_hz = u8(f, p + 10) * 100;
    t.peak_raw = be32(f, p + 11);
    t.radio_gain_raw = be16(f, p + 15);
    t.audiophile_gain_raw = be16(f, p + 17);
    t.bitrate_kbps = static_cast<uint8_t>(u8(f, p + 20));
    t.encoder_delay = (u8(f, p + 21) << 4) | (u8(f, p + 22) >> 4);
    t.encoder_padding = ((u8(f, p + 22) & 0x0F) << 8) | u8(f, p + 23);
    t.music_length = be32(f, p + 28);
    t.music_crc = be16(f, p + 32);
    // The specification of the tag: "CRC-16 of the first 190 bytes of the Info Tag frame", computed when every other field is written, so the
    // two bytes of the CRC field count as zero where they lie inside the 190 bytes (mono and MPEG 2: at byte 167 or less; MPEG 1 stereo: at
    // byte 190, behind them).  AG3 summed up to the field, which is the same only for MPEG 1 stereo.  A frame shorter than 190 bytes is
    // filled with zeros.
    constexpr size_t kCrcBytes = 190;
    std::byte buffer[kCrcBytes] = {};
    const size_t available = std::min(f.size(), kCrcBytes);
    std::memcpy(buffer, f.data(), available);
    for (size_t i = p + 34; i < p + 36 && i < kCrcBytes; ++i) buffer[i] = std::byte{0};
    t.tag_crc_valid = lame_crc16(0, std::span<const std::byte>(buffer, kCrcBytes)) == be16(f, p + 34);
    return t;
}

}  // namespace

uint16_t lame_crc16(uint16_t crc, std::span<const std::byte> data) noexcept {
    for (std::byte b : data) {
        crc = static_cast<uint16_t>(crc ^ static_cast<uint16_t>(b));
        for (int bit = 0; bit < 8; ++bit) crc = static_cast<uint16_t>((crc & 1) ? ((crc >> 1) ^ 0xA001) : (crc >> 1));
    }
    return crc;
}

std::optional<HeaderFrame> parse_header_frame(std::span<const std::byte> frame, const FrameHeader& header) {
    if (frame.size() > header.length) frame = frame.first(header.length);
    HeaderFrame h;
    // A CRC (2 bytes) lies between the header and the side information when the protection bit is 0; some encoders clear the bit without
    // writing a CRC, so both positions are tried (as AG3 does).
    std::optional<size_t> at;
    const size_t plain = header.side_info_offset;
    if (!header.protection_absent && (id_at(frame, plain + 2, "Xing") || id_at(frame, plain + 2, "Info"))) at = plain + 2;
    else if (id_at(frame, plain, "Xing") || id_at(frame, plain, "Info")) at = plain;
    if (at) {
        const auto v = xing_fields(frame, *at, id_at(frame, *at, "Info"));
        if (!v) return std::nullopt;
        h.vbr = *v;
        h.tag_offset = *at;
        h.lame = lame_tag(frame, *at);
        return h;
    }
    constexpr size_t kVbri = 36;   // always 32 bytes behind the 4-byte frame header
    if (id_at(frame, kVbri, "VBRI") && kVbri + 18 <= frame.size()) {
        h.vbr.kind = VbrKind::Vbri;
        h.vbr.quality = be16(frame, kVbri + 8);
        h.vbr.has_bytes = true;
        h.vbr.bytes = be32(frame, kVbri + 10);
        h.vbr.has_frames = true;
        h.vbr.frames = be32(frame, kVbri + 14);
        h.tag_offset = kVbri;
        return h;
    }
    return std::nullopt;
}

bool header_is_plausible(const VbrHeader& vbr, const FrameHeader& header, uint64_t audio_bytes) {
    if (vbr.kind == VbrKind::None || audio_bytes == 0) return false;
    if (!vbr.has_frames && !vbr.has_bytes) return false;
    const bool info = vbr.kind == VbrKind::Info;
    if (vbr.has_bytes && vbr.bytes > 0) {
        const uint64_t bytes = vbr.bytes;
        const uint64_t difference = bytes > audio_bytes ? bytes - audio_bytes : audio_bytes - bytes;
        uint64_t scaled = 0;   // difference * 200 > audio_bytes (0.5 %), or * 4 (25 %)
        if (!checked_mul(difference, static_cast<uint64_t>(info ? 200 : 4), scaled) || scaled > audio_bytes) return false;
    }
    if (info && vbr.has_frames && vbr.frames > 0 && header.sample_rate > 0) {
        // the length of a frame without padding as the exact fraction (coefficient * bitrate / sample rate); Layer I: 48 = 12 * 4
        const uint64_t coefficient = header.layer == Layer::I ? 48 : ((header.layer == Layer::II || header.version == Version::Mpeg1) ? 144 : 72);
        uint64_t expected_times_rate = 0;  // frames * coefficient * bitrate, compared with audio_bytes * sample_rate
        if (!checked_mul(static_cast<uint64_t>(vbr.frames), coefficient * header.bitrate, expected_times_rate)) return false;
        auto within_2_percent = [&](uint64_t bytes) {
            uint64_t low = 0, high = 0, value = 0;
            if (!checked_mul(bytes, static_cast<uint64_t>(header.sample_rate) * 98, low)) return false;
            if (!checked_mul(bytes, static_cast<uint64_t>(header.sample_rate) * 102, high)) return false;
            if (!checked_mul(expected_times_rate, static_cast<uint64_t>(100), value)) return false;
            return value >= low && value <= high;
        };
        const uint64_t without_header = audio_bytes > header.length ? audio_bytes - header.length : 0;
        if (!within_2_percent(audio_bytes) && !within_2_percent(without_header)) return false;
    }
    return true;
}

}  // namespace ag4::mpeg
