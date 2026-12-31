// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The header frame at the start of many MPEG audio files: the Xing header (variable bit rate), the Info header (the same layout, constant bit
// rate), the VBRI header of Fraunhofer, and the LAME tag behind a Xing/Info header (encoder, delay and padding, CRCs).  Pure functions over
// the bytes of one frame.

#include "formats/mpeg_frame.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ag4::mpeg {

enum class VbrKind : uint8_t { None = 0, Xing, Info, Vbri };

struct VbrHeader {
    VbrKind kind = VbrKind::None;
    bool has_frames = false;
    bool has_bytes = false;
    uint32_t frames = 0;   // the audio frames (encoders differ whether the header frame is counted)
    uint32_t bytes = 0;    // the bytes of the audio data including the header frame
    uint32_t quality = 0;
};

// The LAME tag (LAME's VbrTag.c; also written by FFmpeg as "Lavc"/"Lavf").  Raw values only: no float.
struct LameTag {
    bool found = false;
    char encoder[10] = {};        // nine characters and a NUL, trailing blanks removed
    uint8_t revision = 0;
    uint8_t vbr_method = 0;
    uint32_t lowpass_hz = 0;
    uint32_t peak_raw = 0;        // fixed point with 23 fractional bits
    uint16_t radio_gain_raw = 0;  // name, originator, sign and 9 bits of 0.1 dB
    uint16_t audiophile_gain_raw = 0;
    uint8_t bitrate_kbps = 0;
    uint32_t encoder_delay = 0;   // samples
    uint32_t encoder_padding = 0; // samples
    uint32_t music_length = 0;    // bytes from the header frame to the end of the audio
    uint16_t music_crc = 0;
    bool tag_crc_valid = false;   // the CRC-16 over the first 190 bytes of the frame (the CRC field counted as zero) matches
};

struct HeaderFrame {
    VbrHeader vbr;
    LameTag lame;
    size_t tag_offset = 0;        // the offset of the Xing/Info/VBRI id in the frame
};

// `frame`: the bytes of the first frame (at least `header.length` of them if the file has them; fewer are fine, nothing outside is read).
// nullopt if the frame holds none of the three headers.
std::optional<HeaderFrame> parse_header_frame(std::span<const std::byte> frame, const FrameHeader& header);

// CRC-16/ARC: polynomial 0x8005 reflected (0xA001), start value 0, least significant bit first.  The CRC of LAME (lesson L10 of AG3: the
// unreflected variant matched no real file).
uint16_t lame_crc16(uint16_t crc, std::span<const std::byte> data) noexcept;

// Does a Xing/Info/VBRI header still describe the file?  `audio_bytes`: the bytes from the start of the header frame to the end of the audio
// (in front of the trailing tags).  Bytes: at most 0.5 % off for Info, 25 % for Xing and VBRI.  Info with frames: frames * the length of
// a frame within 2 % of the audio bytes, with or without the header frame.  A header without bytes and frames is not plausible.
bool header_is_plausible(const VbrHeader& vbr, const FrameHeader& header, uint64_t audio_bytes);

}  // namespace ag4::mpeg
