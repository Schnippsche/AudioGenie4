// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The `fmt ` chunk of RIFF/WAVE (M2.6a): WAVEFORMAT (RIFF 1991), WAVEFORMATEX with cbSize (1994), WAVEFORMATEXTENSIBLE (mmreg.h) and the
// MPEG1WAVEFORMAT head layer.  A pure function of the chunk payload; every size from the chunk is checked against the payload.

#include "core/enums.hpp"
#include "formats/riff.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ag4 {

struct WavFormat {
    uint16_t format_tag = 0;         // as stored; 0xFFFE: the sub-format decides
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint32_t avg_bytes_per_second = 0;
    uint16_t block_align = 0;
    uint16_t bits_per_sample = 0;    // 0 if the chunk has only the 14 common bytes
    uint16_t valid_bits = 0;         // WAVE_FORMAT_EXTENSIBLE; else = bits_per_sample
    uint32_t channel_mask = 0;       // WAVE_FORMAT_EXTENSIBLE; 0 = not given
    uint16_t effective_tag = 0;      // format_tag, or the tag inside a KSDATAFORMAT GUID (0 for a GUID of another family)
    uint16_t mpeg_head_layer = 0;    // MPEG1WAVEFORMAT.fwHeadLayer (0x0050 only)
    Codec codec = Codec::Unknown;
};

// nullopt if the payload is shorter than the 14 common bytes, or has 0 channels or a sample rate of 0.  Unknown bytes at the end are
// ignored (RIFF 1.0); a cbSize that runs past the payload ignores the extension and keeps the common fields.
// The GUID of WAVE_FORMAT_EXTENSIBLE is a byte structure whose first three members are integers: in RIFX they are read big endian (an
// assumption: RIFX/WAVE is not a registered form, so no document defines it).
std::optional<WavFormat> parse_wav_format(std::span<const std::byte> payload, ChunkOrder order);

// The codec of a format tag: 1 Pcm, 3 PcmFloat, 6 ALaw, 7 MuLaw, 2/0x11 Adpcm, 0x50 Mp1/Mp2/Mp3/Other (from the head layer), 0x55 Mp3,
// 0x2000 Ac3, 0x0161 Wma, 0x0162 WmaPro, 0x0163 WmaLossless, else Other.
Codec codec_of(uint16_t effective_tag, uint16_t mpeg_head_layer) noexcept;

// PCM, float, A-law, mu-law: the duration is data bytes / block align (RIFF 1.0); the others need fact.
bool is_uncompressed(Codec codec) noexcept;

}  // namespace ag4
