// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The block codec of WavPack (M2.6f, digest docs/formats/wavpack-sources.md): the 32-byte block header with its flags, the walk over the metadata
// sub-blocks of one block, and the decoders of the sub-blocks a reader needs (channel info 0x0d, custom sample rate 0x27, DSD 0x0e, MD5 0x26).
//
// Pure functions of byte spans: no I/O, no reader.  Every size from the file is combined in 64-bit checked arithmetic (L3).  The codec states facts
// and does not decide: a version outside 0x402..0x410, the reserved flag bit and an unknown total are reported as fields; a DSD sample rate is not
// computed (the sub-block gives the shift as a raw fact).

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>

namespace ag4 {

inline constexpr size_t kWavpackHeaderSize = 32;
inline constexpr uint16_t kWavpackMinVersion = 0x402;
inline constexpr uint16_t kWavpackMaxVersion = 0x410;
inline constexpr uint32_t kWavpackRateCustom = 15;   // the rate index "unknown/custom"

// The ids of the sub-blocks (the low 6 bits of the id byte).
inline constexpr uint8_t kWavpackIdChannelInfo = 0x0d;
inline constexpr uint8_t kWavpackIdDsd = 0x0e;
inline constexpr uint8_t kWavpackIdMd5 = 0x26;
inline constexpr uint8_t kWavpackIdSampleRate = 0x27;

struct WavpackBlockHeader {
    uint32_t ck_size = 0;
    uint64_t block_length = 0;       // ck_size + 8: the block in the file
    uint16_t version = 0;
    bool version_supported = false;  // 0x402..0x410
    uint64_t block_index = 0;        // 40 bits: byte 10 as bits 32-39
    uint64_t total_samples = 0;      // 40 bits: byte 11 as bits 32-39; meaningful with block_index 0 only
    bool total_samples_unknown = false;   // the low 32 bits are all ones, whatever the upper byte says
    uint32_t block_samples = 0;      // 0: a block without audio
    uint32_t crc = 0;
    uint32_t flags = 0;              // as stored

    // the flags, decoded
    uint32_t bytes_per_sample = 0;   // 1-4
    bool mono = false;
    bool hybrid = false;
    bool joint_stereo = false;
    bool cross_decorrelation = false;
    bool hybrid_shaping = false;
    bool float_data = false;
    bool extended_ints = false;
    bool hybrid_bitrate = false;
    bool hybrid_balance = false;
    bool initial_block = false;
    bool final_block = false;
    uint32_t shift = 0;              // 0-31
    uint32_t magnitude = 0;          // 0-31: bits minus 1
    uint32_t rate_index = 0;         // 0-15; 15 = custom/unknown
    bool reserved_bit_27 = false;    // set: ignored by decoders
    bool has_checksum = false;       // bit 28
    bool iir_shaping = false;        // bit 29
    bool false_stereo = false;       // bit 30
    bool dsd = false;                // bit 31
};

// The standard sample rate of an index 0..14; 0 for 15 (and above).
uint32_t wavpack_standard_sample_rate(uint32_t index) noexcept;

// Parses the 32 bytes at the start of `bytes` (more are ignored).  Throws Failure:
//   Truncated          fewer than 32 bytes;
//   UnsupportedFormat  the magic is not "wvpk";
//   InvalidStructure   ckSize < 24 (the block would end inside its header).
WavpackBlockHeader parse_wavpack_block_header(std::span<const std::byte> bytes);

// One sub-block: the id (low 6 bits), the optional bit (0x20: a decoder skips what it does not know) and the data (the odd bit already applied).
struct WavpackSubBlock {
    uint8_t id = 0;
    bool optional = false;
    std::span<const std::byte> data;
    uint64_t offset = 0;             // the offset of the sub-block in the payload
};

// Walks the sub-blocks of the payload of one block (the bytes behind the 32-byte header, ckSize + 8 - 32 of them), calling `visit` for each in order.
// Returns the payload size.  Each step advances by at least 2 bytes: the walk is linear and not recursive.  Throws Failure (the sub-blocks before the
// broken one have been visited; Failure::position() is the payload offset of the broken sub-block, that is, how far the walk got):
//   Truncated          the payload ends inside a sub-block header or inside its data;
//   InvalidStructure   the odd bit with a size of 0 words.
uint64_t walk_wavpack_subblocks(std::span<const std::byte> payload, const std::function<void(const WavpackSubBlock&)>& visit);

// 0x0d.  `streams` is 0 in the old form (data of 1..5 bytes); the new form (6 or 7 bytes) states it.  `mask` holds only the bytes that are stored.
struct WavpackChannelInfo {
    uint32_t channels = 0;
    uint32_t mask = 0;
    uint32_t streams = 0;
};
// Throws InvalidStructure for a length of 0 or more than 7.
WavpackChannelInfo decode_wavpack_channel_info(std::span<const std::byte> data);

// 0x27: three bytes little endian; a fourth byte (as the reference library accepts) is bits 24-31.  Throws InvalidStructure for another length.
uint32_t decode_wavpack_custom_rate(std::span<const std::byte> data);

// 0x0e: the first byte is the rate shift of the DSD data (0..31), a raw fact: the sample rate is not computed here.  Throws InvalidStructure for no
// data or a shift above 31.
uint32_t decode_wavpack_dsd_shift(std::span<const std::byte> data);

// 0x26: 16 bytes.  Throws InvalidStructure for another length.
std::array<uint8_t, 16> decode_wavpack_md5(std::span<const std::byte> data);

}  // namespace ag4
