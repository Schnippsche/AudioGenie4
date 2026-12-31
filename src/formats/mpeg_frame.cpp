// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mpeg_frame.hpp"

#include <array>

namespace ag4::mpeg {
namespace {

// Bit rates in kbit/s for the bit rate indexes 1 to 14 (ISO/IEC 11172-3 table, ISO/IEC 13818-3 for MPEG 2 and 2.5).
constexpr std::array<uint16_t, 14> kMpeg1LayerI = {32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448};
constexpr std::array<uint16_t, 14> kMpeg1LayerII = {32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384};
constexpr std::array<uint16_t, 14> kMpeg1LayerIII = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
constexpr std::array<uint16_t, 14> kMpeg2LayerI = {32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256};
constexpr std::array<uint16_t, 14> kMpeg2LayerIIandIII = {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};

constexpr std::array<uint32_t, 3> kRatesMpeg1 = {44100, 48000, 32000};
constexpr std::array<uint32_t, 3> kRatesMpeg2 = {22050, 24000, 16000};
constexpr std::array<uint32_t, 3> kRatesMpeg25 = {11025, 12000, 8000};

uint32_t bitrate_kbps(Version version, Layer layer, unsigned index) noexcept {
    if (version == Version::Mpeg1) {
        switch (layer) {
            case Layer::I: return kMpeg1LayerI[index - 1];
            case Layer::II: return kMpeg1LayerII[index - 1];
            case Layer::III: return kMpeg1LayerIII[index - 1];
        }
    }
    return layer == Layer::I ? kMpeg2LayerI[index - 1] : kMpeg2LayerIIandIII[index - 1];
}

uint32_t sample_rate_of(Version version, unsigned index) noexcept {
    switch (version) {
        case Version::Mpeg1: return kRatesMpeg1[index];
        case Version::Mpeg2: return kRatesMpeg2[index];
        case Version::Mpeg25: return kRatesMpeg25[index];
    }
    return 0;
}

uint32_t samples_per_frame(Version version, Layer layer) noexcept {
    if (layer == Layer::I) return 384;
    if (layer == Layer::II || version == Version::Mpeg1) return 1152;
    return 576;
}

// The formulas of the standard; `bitrate` in bit/s, integer divisions.  Layer I counts in slots of 4 bytes.
uint32_t length_of(Version version, Layer layer, uint32_t bitrate, uint32_t sample_rate, bool padding) noexcept {
    const uint32_t pad = padding ? 1 : 0;
    if (layer == Layer::I) return (12 * bitrate / sample_rate + pad) * 4;
    if (layer == Layer::II || version == Version::Mpeg1) return 144 * bitrate / sample_rate + pad;
    return 72 * bitrate / sample_rate + pad;
}

}  // namespace

std::optional<FrameHeader> parse_frame_header(std::span<const std::byte, 4> bytes) noexcept {
    const unsigned b0 = static_cast<unsigned>(bytes[0]);
    const unsigned b1 = static_cast<unsigned>(bytes[1]);
    const unsigned b2 = static_cast<unsigned>(bytes[2]);
    const unsigned b3 = static_cast<unsigned>(bytes[3]);

    if (b0 != 0xFF || (b1 & 0xE0) != 0xE0) return std::nullopt;   // eleven bits of sync
    const unsigned version_bits = (b1 >> 3) & 3;
    const unsigned layer_bits = (b1 >> 1) & 3;
    const unsigned bitrate_index = b2 >> 4;
    const unsigned rate_index = (b2 >> 2) & 3;
    const unsigned emphasis = b3 & 3;
    if (version_bits == 1) return std::nullopt;                   // reserved
    if (layer_bits == 0) return std::nullopt;                     // reserved
    if (bitrate_index == 0 || bitrate_index == 15) return std::nullopt;   // free format (not supported) and forbidden
    if (rate_index == 3) return std::nullopt;                     // reserved
    if (emphasis == 2) return std::nullopt;                       // reserved

    FrameHeader h;
    h.version = static_cast<Version>(version_bits);
    h.layer = static_cast<Layer>(4 - layer_bits);                 // 11 = Layer I, 10 = Layer II, 01 = Layer III
    h.protection_absent = (b1 & 1) != 0;
    h.bitrate_index = static_cast<uint8_t>(bitrate_index);
    h.sample_rate_index = static_cast<uint8_t>(rate_index);
    h.padding = (b2 & 2) != 0;
    h.private_bit = (b2 & 1) != 0;
    switch ((b3 >> 6) & 3) {
        case 0: h.mode = ChannelMode::Stereo; break;
        case 1: h.mode = ChannelMode::JointStereo; break;
        case 2: h.mode = ChannelMode::DualChannel; break;
        default: h.mode = ChannelMode::Mono; break;
    }
    h.mode_extension = static_cast<uint8_t>((b3 >> 4) & 3);
    h.copyright = (b3 & 8) != 0;
    h.original = (b3 & 4) != 0;
    h.emphasis = static_cast<uint8_t>(emphasis);

    h.bitrate = bitrate_kbps(h.version, h.layer, bitrate_index) * 1000u;
    h.sample_rate = sample_rate_of(h.version, rate_index);
    h.samples = samples_per_frame(h.version, h.layer);
    h.length = length_of(h.version, h.layer, h.bitrate, h.sample_rate, h.padding);
    const bool mono = h.mode == ChannelMode::Mono;
    if (h.version == Version::Mpeg1) h.side_info_offset = mono ? 21 : 36;
    else h.side_info_offset = mono ? 13 : 21;
    return h;
}

}  // namespace ag4::mpeg
