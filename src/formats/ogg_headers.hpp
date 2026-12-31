// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The codec headers of Ogg (M2.6g, digest docs/formats/ogg-sources.md): the recognition of the first packet of a logical stream (Vorbis, Opus,
// FLAC, Speex), the identification headers parsed into plain structs, and the frames of the comment packets (where the Vorbis comment starts and
// ends, whether a framing bit is required and there).  AG4 never decodes: nothing here goes beyond these headers.
//
// Pure functions of byte spans: no I/O, no reader.  Every offset and size from the file is checked against the span before it is used (L3).  The
// codecs state facts and do not decide: a value outside the rules is reported as text in `problems` and kept; a header that is too short or has the
// wrong magic gives nullopt.  The comment contents are not parsed here (src/tags/vorbis_comment.* does that).

#include "formats/flac_metadata.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

enum class OggCodec : uint8_t { Unknown, Vorbis, Opus, Flac, Speex };

const char* ogg_codec_name(OggCodec codec) noexcept;   // "Vorbis", "Opus", "Flac", "Speex", "Unknown"

// The codec named by the first bytes of the first packet of a logical stream: 0x01 "vorbis", "OpusHead", 0x7F "FLAC", "Speex   ".  Only the magic is
// looked at, so a prefix of the packet is enough.
OggCodec identify_ogg_codec(std::span<const std::byte> first_packet) noexcept;

// The same for a buffer that starts at a page: Unknown unless the header and its segment table are in `bytes`, the page is a bos page without the
// continued flag, and the bytes of its first packet that are in `bytes` (and in the first packet) carry a magic in full.
OggCodec identify_ogg_bos_page(std::span<const std::byte> bytes) noexcept;

// ---- Vorbis (identification header, 30 bytes)

struct VorbisIdentification {
    uint32_t version = 0;
    uint8_t channels = 0;
    uint32_t sample_rate = 0;
    int32_t bitrate_max = 0, bitrate_nominal = 0, bitrate_min = 0;   // hints, meaningful only if > 0
    uint8_t blocksize_0_exp = 0, blocksize_1_exp = 0;                // exponents of 2
    bool framing_flag = false;
};

// nullopt for fewer than 30 bytes or another magic.  `problems`: a version other than 0, 0 channels, a rate of 0, a blocksize exponent outside 6-13
// or blocksize_0 above blocksize_1, the framing flag not set.
std::optional<VorbisIdentification> parse_vorbis_identification(std::span<const std::byte> packet, std::vector<std::string>* problems = nullptr);

// ---- Opus (OpusHead, RFC 7845 section 5.1)

struct OpusHead {
    uint8_t version = 0;               // as stored
    bool version_supported = false;    // the major nibble (upper 4 bits) is 0: read; above 0: the reader refuses the file
    uint8_t channels = 0;
    uint16_t pre_skip = 0;             // samples at 48 kHz
    uint32_t input_rate = 0;           // informational, 0 = unspecified
    int16_t output_gain = 0;           // Q7.8 dB
    uint8_t mapping_family = 0;
    uint8_t stream_count = 0;          // family 0: 1; the other families: from the table (0 if the header is cut before it)
    uint8_t coupled_count = 0;         // family 0: 1 for two channels, else 0
    std::vector<uint8_t> mapping;      // the channel mapping table as far as the header holds it (at most `channels` bytes; empty for family 0)
};

// nullopt for fewer than 19 bytes or another magic.  `problems`: a major version above 0, 0 channels, family 0 with other than 1 or 2 channels or with
// a length other than 19, another family whose length is not 21 + channels, family 1 with more than 8 channels; for a family other than 0 whose header
// holds the counts (RFC 7845 5.1.1): a stream count N of 0, a coupled count M above N, M + N above 255.
std::optional<OpusHead> parse_opus_head(std::span<const std::byte> packet, std::vector<std::string>* problems = nullptr);

// ---- FLAC in Ogg (the first packet, 51 bytes)

struct OggFlacIdentification {
    uint8_t major = 0, minor = 0;
    uint16_t header_packets = 0;         // after the first packet; 0 = unknown
    bool streaminfo_last = false;        // the last-metadata-block flag of the STREAMINFO header
    FlacStreamInfo streaminfo;           // the layout of RFC 9639 (36-bit total)
};

// nullopt for fewer than 51 bytes, another magic, no "fLaC" at 9, or a first block that is not STREAMINFO of 34 bytes.  `problems`: a major version
// other than 1, and what parse_flac_streaminfo reports.
std::optional<OggFlacIdentification> parse_ogg_flac_identification(std::span<const std::byte> packet, std::vector<std::string>* problems = nullptr);

// ---- Speex (the 80-byte header)

struct SpeexHeader {
    std::string version_string;          // up to the first NUL of the 20 bytes
    uint32_t speex_version_id = 0;
    uint32_t header_size = 0;
    uint32_t rate = 0;
    uint32_t mode = 0;
    uint32_t mode_bitstream_version = 0;
    uint32_t channels = 0;
    int32_t bitrate = 0;                 // -1: unknown
    uint32_t frame_size = 0;
    uint32_t vbr = 0;
    uint32_t frames_per_packet = 0;
    uint32_t extra_headers = 0;
    std::array<uint32_t, 2> reserved{};
};

// nullopt for fewer than 80 bytes or another magic.  `problems`: header_size other than 80.
std::optional<SpeexHeader> parse_speex_header(std::span<const std::byte> packet, std::vector<std::string>* problems = nullptr);

// ---- the comment packets

// Where the Vorbis comment is in a comment packet.  All offsets are within the packet.
struct OggCommentPacket {
    bool recognised = false;           // the packet is the comment packet of the codec (magic or block type); else nothing below is set
    uint64_t payload_offset = 0;       // the vendor length: behind the magic (Vorbis 7, Opus 8), behind the block header (FLAC 4), 0 for Speex
    std::span<const std::byte> payload;   // for src/tags/vorbis_comment: the vendor, the count and the fields, nothing behind the last field.  If the
                                          // walk over the fields ran past the packet (fields_complete false): everything up to the end of the block/packet
    bool fields_complete = false;      // the vendor and every counted field are inside the packet (FLAC: inside the declared block)
    bool framing_required = false;     // Vorbis only
    bool framing_bit_missing = false;  // required and not there (the packet ends where it belongs, or the fields are incomplete)
    bool framing_bit_clear = false;    // there, with bit 0 clear
    uint64_t trailing_offset = 0;      // the bytes behind the fields (and behind the framing byte): OpusTags may keep data there
    uint64_t trailing_size = 0;
    // FLAC only
    bool last_block = false;           // the last-metadata-block flag of the block header
    uint32_t declared_length = 0;      // the 24-bit size of the block
    bool length_clamped = false;       // declared_length is larger than the rest of the packet
};

// `packet` is the whole assembled packet.  Vorbis: 0x03 "vorbis" + comment + framing bit; Opus: "OpusTags" + comment (+ trailing data), no framing bit;
// FLAC: a native metadata block header (type 4, last flag in bit 7) + comment; Speex: the comment alone.  For Vorbis, Opus and Speex the comment
// packet is the second packet of the stream; for FLAC the first header packet with block type 4.  Unknown and an unrecognised packet give recognised false.
OggCommentPacket frame_ogg_comment_packet(OggCodec codec, std::span<const std::byte> packet) noexcept;

}  // namespace ag4
