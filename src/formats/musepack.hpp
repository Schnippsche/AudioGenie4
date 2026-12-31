// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The headers of Musepack files (step 12), written from docs/formats/musepack-sources.md: the fixed header and the frame lengths of stream version 7, the packets of
// stream version 8, and the texts of the gain both hold.  Nothing here decodes audio.

#include "io/source.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ag4 {

// The gain and the peak of the title and of the album as the stream holds them; 0 is "not computed".
struct MpcGain {
    uint16_t title_gain = 0, title_peak = 0, album_gain = 0, album_peak = 0;   // SV7: the gains are signed
    bool empty() const noexcept { return title_gain == 0 && title_peak == 0 && album_gain == 0 && album_peak == 0; }
};

// The gain as ReplayGain fields hold it: "-6.45 dB", and the peak against full scale, "0.987654".  SV8 stores the loudness in 1/256 dB, the gain is 64.82 dB less
// that, and the peak in 1/256 dB of a 16-bit sample value; SV7 stores hundredths of a dB and the sample value.
std::string sv8_gain_text(uint16_t value);
std::string sv8_peak_text(uint16_t value);
std::string sv7_gain_text(int16_t value);
std::string sv7_peak_text(uint16_t value);

// ---- stream version 7

inline constexpr size_t kSv7HeaderSize = 28;   // the 24 bytes of the fields, 3 bytes of the first frames and the encoder version: the frames are read in words of 32 bits
inline constexpr uint32_t kMpcFrameSamples = 1152;

struct Sv7Header {
    uint32_t frames = 0;
    uint32_t rate = 0;
    uint8_t profile = 0;          // the number of the header; 10 is "Standard"
    bool gapless = false;         // the length of the last frame is known
    uint16_t last_samples = 0;    // 11 bits; 0 is a full frame
    MpcGain gain;
    uint64_t samples() const noexcept;
};

// The header from "MP+" on.  Failure(UnsupportedFormat) for another stream version, Failure(Truncated) for less than 28 bytes.
Sv7Header parse_sv7_header(std::span<const std::byte> data);

// Whether the frames, whose header stands at `start`, end exactly at `end`, by a walk over their lengths; false for more than 2^24 frames (five days of sound).
bool sv7_frames_end_at(const ByteSource& src, uint64_t start, uint32_t frames, uint64_t end);

// ---- stream version 8

// A number of 7 bits per byte, the most significant first, at most 9 bytes: its value and its length; nothing when it does not end.
std::optional<std::pair<uint64_t, size_t>> sv8_number(std::span<const std::byte> data) noexcept;

struct Sv8Packet {
    std::array<char, 2> key{};
    uint64_t at = 0;        // its first byte
    uint64_t payload = 0;   // behind the key and the size
    uint64_t end = 0;
    bool is(std::string_view k) const noexcept { return std::string_view(key.data(), key.size()) == k; }
};

enum class Sv8Step : uint8_t { Packet, Cut, Bad };   // a packet; the end of the file inside it; bytes that are none
Sv8Step read_sv8_packet(const ByteSource& src, uint64_t at, Sv8Packet& out);

struct Sv8Header {
    bool crc_ok = false;
    uint64_t samples = 0;     // with the silence; 0 is unknown
    uint64_t silence = 0;     // at the start, to be left out
    uint8_t rate_code = 0;
    uint32_t rate = 0;        // 0 for a reserved code
    uint8_t channels = 0;
};

// The payload of the packet SH.  Failure(UnsupportedFormat) for another stream version, Failure(InvalidStructure) for one that is too short.
Sv8Header parse_sv8_header(std::span<const std::byte> payload);

}  // namespace ag4
