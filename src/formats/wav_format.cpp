// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/wav_format.hpp"

namespace ag4 {
namespace {

constexpr uint16_t kExtensible = 0xFFFE;
constexpr uint16_t kMpeg = 0x0050;
constexpr size_t kExtensibleExtension = 22;   // wValidBitsPerSample 2 + dwChannelMask 4 + SubFormat 16

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }

uint16_t read16(const std::byte* p, ChunkOrder order) noexcept {
    const unsigned a = u8(p[0]), b = u8(p[1]);
    return static_cast<uint16_t>(order == ChunkOrder::Little ? (a | (b << 8)) : ((a << 8) | b));
}

uint32_t read32(const std::byte* p, ChunkOrder order) noexcept {
    const uint32_t a = u8(p[0]), b = u8(p[1]), c = u8(p[2]), d = u8(p[3]);
    return order == ChunkOrder::Little ? (a | (b << 8) | (c << 16) | (d << 24)) : ((a << 24) | (b << 16) | (c << 8) | d);
}

// The sub-format GUID {Data1 DWORD, Data2 WORD, Data3 WORD, Data4 8 bytes}: the three integers follow the byte order of the file.  The
// KSDATAFORMAT family is {xxxxxxxx-0000-0010-8000-00AA00389B71} with the format tag in the low word of Data1 (mmreg.h
// DEFINE_WAVEFORMATEX_GUID, ksmedia.h); any other GUID gives 0.
uint16_t tag_of_guid(const std::byte* g, ChunkOrder order) noexcept {
    static constexpr unsigned kData4[8] = {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
    const uint32_t data1 = read32(g, order);
    if ((data1 >> 16) != 0 || read16(g + 4, order) != 0x0000 || read16(g + 6, order) != 0x0010) return 0;
    for (size_t i = 0; i < 8; ++i)
        if (u8(g[8 + i]) != kData4[i]) return 0;
    return static_cast<uint16_t>(data1 & 0xFFFF);
}

}  // namespace

std::optional<WavFormat> parse_wav_format(std::span<const std::byte> payload, ChunkOrder order) {
    if (payload.size() < 14) return std::nullopt;
    const std::byte* p = payload.data();
    WavFormat f;
    f.format_tag = read16(p, order);
    f.channels = read16(p + 2, order);
    f.sample_rate = read32(p + 4, order);
    f.avg_bytes_per_second = read32(p + 8, order);
    f.block_align = read16(p + 12, order);
    if (f.channels == 0 || f.sample_rate == 0) return std::nullopt;
    if (payload.size() >= 16) f.bits_per_sample = read16(p + 14, order);
    f.valid_bits = f.bits_per_sample;
    f.effective_tag = f.format_tag;

    // The extension: cbSize at byte 16, cbSize bytes at byte 18.  One that runs past the payload is ignored (sizes in 64 bit: no overflow).
    const std::byte* ext = nullptr;
    size_t cb = 0;
    if (payload.size() >= 18) {
        const size_t declared = read16(p + 16, order);
        if (18 + declared <= payload.size()) {
            ext = p + 18;
            cb = declared;
        }
    }

    if (f.format_tag == kExtensible) {
        f.effective_tag = 0;
        if (ext != nullptr && cb >= kExtensibleExtension) {
            f.valid_bits = read16(ext, order);
            f.channel_mask = read32(ext + 2, order);
            f.effective_tag = tag_of_guid(ext + 6, order);
        }
    } else if (f.format_tag == kMpeg && ext != nullptr && cb >= 2) {
        f.mpeg_head_layer = read16(ext, order);
    }
    f.codec = codec_of(f.effective_tag, f.mpeg_head_layer);
    return f;
}

// The registered numbers: WAVE_FORMAT_PCM 1, ADPCM 2 (MS), IEEE_FLOAT 3, ALAW 6, MULAW 7, IMA_ADPCM 0x11 (DVI), MPEG 0x50, MPEGLAYER3 0x55
// are in mmreg.h as listed in RIFFNEW.txt (1994).  0x0161 (WMA v2), 0x0162 (WMA Pro), 0x0163 (WMA Lossless) and 0x2000 (Dolby AC-3) are from
// mmreg.h of later Windows SDKs, not from the 1994 document.  fwHeadLayer: ACM_MPEG_LAYER1 1, LAYER2 2, LAYER3 4 (RIFFNEW.txt, MPEG1WAVEFORMAT).
Codec codec_of(uint16_t effective_tag, uint16_t mpeg_head_layer) noexcept {
    switch (effective_tag) {
        case 0x0001: return Codec::Pcm;
        case 0x0003: return Codec::PcmFloat;
        case 0x0006: return Codec::ALaw;
        case 0x0007: return Codec::MuLaw;
        case 0x0002:
        case 0x0011: return Codec::Adpcm;
        case 0x0050:
            switch (mpeg_head_layer) {
                case 1: return Codec::Mp1;
                case 2: return Codec::Mp2;
                case 4: return Codec::Mp3;
                default: return Codec::Other;
            }
        case 0x0055: return Codec::Mp3;
        case 0x2000: return Codec::Ac3;
        case 0x0161: return Codec::Wma;
        case 0x0162: return Codec::WmaPro;
        case 0x0163: return Codec::WmaLossless;
        default: return Codec::Other;
    }
}

bool is_uncompressed(Codec codec) noexcept {
    return codec == Codec::Pcm || codec == Codec::PcmFloat || codec == Codec::ALaw || codec == Codec::MuLaw;
}

}  // namespace ag4
