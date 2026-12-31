// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The header of one MPEG audio frame (ISO/IEC 11172-3 and 13818-3, MPEG 2.5 as an extension): the four bytes, the values derived from
// them, the length of the frame and the position of the Xing/Info header.  Pure functions; nothing here reads a file.

#include "core/enums.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ag4::mpeg {

enum class Version : uint8_t { Mpeg25 = 0, Mpeg2 = 2, Mpeg1 = 3 };  // the two version bits of the header (01 is reserved)
enum class Layer : uint8_t { I = 1, II = 2, III = 3 };              // the layer number (the header codes it as 11, 10, 01)

struct FrameHeader {
    Version version = Version::Mpeg1;
    Layer layer = Layer::III;
    bool protection_absent = true;  // the protection bit: 1 = no CRC after the header
    uint8_t bitrate_index = 0;
    uint8_t sample_rate_index = 0;
    bool padding = false;
    bool private_bit = false;
    ChannelMode mode = ChannelMode::Unknown;
    uint8_t mode_extension = 0;
    bool copyright = false;
    bool original = false;
    uint8_t emphasis = 0;
    uint32_t bitrate = 0;            // bit/s
    uint32_t sample_rate = 0;        // Hz
    uint32_t samples = 0;            // samples per frame
    uint32_t length = 0;             // bytes of the whole frame including the header
    uint8_t side_info_offset = 0;    // bytes from the start of the frame to a Xing/Info id: 36, 21 or 13 (without a CRC)
};

// A valid header, or nullopt.  Refused: missing sync bits, version 01, layer 00, bit rate index 0 (free format, not supported) or 15,
// sample rate index 3, emphasis 10.
std::optional<FrameHeader> parse_frame_header(std::span<const std::byte, 4> bytes) noexcept;

// Frames of one stream have the same version, layer and sample rate (bit rate, padding and mode may change).
constexpr bool same_stream(const FrameHeader& a, const FrameHeader& b) noexcept {
    return a.version == b.version && a.layer == b.layer && a.sample_rate_index == b.sample_rate_index;
}

// The longest frame of any valid header of the tables: Layer II at 160 kbit/s and 8 kHz (MPEG 2.5 has no Layer II in the standard, but the
// tables accept it) is 144 * 160000 / 8000 + 1 = 2881 bytes.  For MPEG 1 the longest frame is 1729 bytes (Layer II, 384 kbit/s at 32 kHz).
inline constexpr uint32_t kMaxFrameLength = 2881;

}  // namespace ag4::mpeg
