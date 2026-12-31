// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/ogg_headers.hpp"

#include "formats/ogg_page.hpp"

#include <algorithm>
#include <cstring>

namespace ag4 {
namespace {

// `at` is a position inside the span: the callers read exactly the bytes they index
uint64_t le(std::span<const std::byte> b, size_t at, size_t n) noexcept {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | static_cast<unsigned>(b[at + i]);
    return v;
}

uint64_t be(std::span<const std::byte> b, size_t at, size_t n) noexcept {
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v = (v << 8) | static_cast<unsigned>(b[at + i]);
    return v;
}

bool starts_with(std::span<const std::byte> b, const char* magic, size_t n) noexcept { return b.size() >= n && std::memcmp(b.data(), magic, n) == 0; }

void problem(std::vector<std::string>* problems, std::string text) {
    if (problems) problems->push_back(std::move(text));
}

constexpr char kVorbisMagic[7] = {1, 'v', 'o', 'r', 'b', 'i', 's'};
constexpr char kVorbisCommentMagic[7] = {3, 'v', 'o', 'r', 'b', 'i', 's'};
constexpr char kFlacMagic[5] = {0x7F, 'F', 'L', 'A', 'C'};

// The walk over the vendor and the counted fields: the offset behind the last field, or nullopt if one length runs past the span.  Each step
// consumes at least 4 bytes, so the walk is linear in the packet; no count from the file is trusted before the bytes are there.
std::optional<size_t> walk_comment_fields(std::span<const std::byte> p) noexcept {
    const size_t n = p.size();
    if (n < 4) return std::nullopt;
    size_t pos = 4;
    if (le(p, 0, 4) > n - pos) return std::nullopt;
    pos += static_cast<size_t>(le(p, 0, 4));
    if (n - pos < 4) return std::nullopt;
    const uint64_t count = le(p, pos, 4);
    pos += 4;
    for (uint64_t i = 0; i < count; ++i) {
        if (n - pos < 4) return std::nullopt;
        const uint64_t len = le(p, pos, 4);
        pos += 4;
        if (len > n - pos) return std::nullopt;
        pos += static_cast<size_t>(len);
    }
    return pos;
}

}  // namespace

const char* ogg_codec_name(OggCodec codec) noexcept {
    switch (codec) {
        case OggCodec::Vorbis: return "Vorbis";
        case OggCodec::Opus: return "Opus";
        case OggCodec::Flac: return "Flac";
        case OggCodec::Speex: return "Speex";
        case OggCodec::Unknown: break;
    }
    return "Unknown";
}

OggCodec identify_ogg_codec(std::span<const std::byte> p) noexcept {
    if (starts_with(p, kVorbisMagic, 7)) return OggCodec::Vorbis;
    if (starts_with(p, "OpusHead", 8)) return OggCodec::Opus;
    if (starts_with(p, kFlacMagic, 5)) return OggCodec::Flac;
    if (starts_with(p, "Speex   ", 8)) return OggCodec::Speex;
    return OggCodec::Unknown;
}

OggCodec identify_ogg_bos_page(std::span<const std::byte> bytes) noexcept {
    OggPage page;
    if (parse_ogg_page_header(bytes, 0, page) != OggPageFault::None || !page.bos || page.continued) return OggCodec::Unknown;
    uint64_t first = 0;   // the length of the first packet inside this page
    for (uint32_t i = 0; i < page.segment_count; ++i) {
        first += page.lacing[i];
        if (page.lacing[i] < 255) break;
    }
    const uint64_t have = bytes.size() - page.header_size;   // the parse succeeded: the header is inside `bytes`
    return identify_ogg_codec(bytes.subspan(page.header_size, static_cast<size_t>(std::min(first, have))));
}

std::optional<VorbisIdentification> parse_vorbis_identification(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < 30 || !starts_with(p, kVorbisMagic, 7)) return std::nullopt;
    VorbisIdentification v;
    v.version = static_cast<uint32_t>(le(p, 7, 4));
    v.channels = static_cast<uint8_t>(le(p, 11, 1));
    v.sample_rate = static_cast<uint32_t>(le(p, 12, 4));
    v.bitrate_max = static_cast<int32_t>(static_cast<uint32_t>(le(p, 16, 4)));
    v.bitrate_nominal = static_cast<int32_t>(static_cast<uint32_t>(le(p, 20, 4)));
    v.bitrate_min = static_cast<int32_t>(static_cast<uint32_t>(le(p, 24, 4)));
    const unsigned sizes = static_cast<unsigned>(le(p, 28, 1));
    v.blocksize_0_exp = static_cast<uint8_t>(sizes & 15u);
    v.blocksize_1_exp = static_cast<uint8_t>(sizes >> 4);
    v.framing_flag = (le(p, 29, 1) & 1u) != 0;
    if (v.version != 0) problem(problems, "Vorbis: vorbis_version " + std::to_string(v.version) + " (0 is the only defined value)");
    if (v.channels == 0) problem(problems, "Vorbis: 0 channels");
    if (v.sample_rate == 0) problem(problems, "Vorbis: sample rate 0");
    if (v.blocksize_0_exp < 6 || v.blocksize_0_exp > 13 || v.blocksize_1_exp < 6 || v.blocksize_1_exp > 13 || v.blocksize_0_exp > v.blocksize_1_exp)
        problem(problems, "Vorbis: blocksizes 2^" + std::to_string(v.blocksize_0_exp) + " and 2^" + std::to_string(v.blocksize_1_exp) + " (6 to 13, the first not above the second)");
    if (!v.framing_flag) problem(problems, "Vorbis: the framing flag of the identification header is not set");
    return v;
}

std::optional<OpusHead> parse_opus_head(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < 19 || !starts_with(p, "OpusHead", 8)) return std::nullopt;
    OpusHead h;
    h.version = static_cast<uint8_t>(le(p, 8, 1));
    h.version_supported = (h.version >> 4) == 0;
    h.channels = static_cast<uint8_t>(le(p, 9, 1));
    h.pre_skip = static_cast<uint16_t>(le(p, 10, 2));
    h.input_rate = static_cast<uint32_t>(le(p, 12, 4));
    h.output_gain = static_cast<int16_t>(static_cast<uint16_t>(le(p, 16, 2)));
    h.mapping_family = static_cast<uint8_t>(le(p, 18, 1));
    if (!h.version_supported) problem(problems, "Opus: OpusHead major version " + std::to_string(h.version >> 4));
    if (h.channels == 0) problem(problems, "Opus: OpusHead with 0 channels");
    if (h.mapping_family == 0) {
        h.stream_count = 1;
        h.coupled_count = h.channels == 2 ? 1 : 0;
        if (h.channels != 1 && h.channels != 2) problem(problems, "Opus: family 0 with " + std::to_string(h.channels) + " channels");
        if (p.size() != 19) problem(problems, "Opus: family 0 header of " + std::to_string(p.size()) + " bytes (19 expected)");
    } else {
        const size_t want = 21 + static_cast<size_t>(h.channels);   // the header with its mapping table
        if (p.size() >= 21) {
            h.stream_count = static_cast<uint8_t>(le(p, 19, 1));
            h.coupled_count = static_cast<uint8_t>(le(p, 20, 1));
            const size_t table = std::min<size_t>(p.size() - 21, h.channels);
            for (size_t i = 0; i < table; ++i) h.mapping.push_back(static_cast<uint8_t>(p[21 + i]));
            // RFC 7845 5.1.1: the stream count N MUST be larger than zero, the coupled count M MUST NOT be larger than N, and M + N MUST NOT be larger
            // than 255 (the mapping values index N + M decoded channels)
            if (h.stream_count == 0) problem(problems, "Opus: family " + std::to_string(h.mapping_family) + " with a stream count of 0");
            if (h.coupled_count > h.stream_count)
                problem(problems, "Opus: family " + std::to_string(h.mapping_family) + " with " + std::to_string(h.coupled_count) + " coupled streams of " +
                                      std::to_string(h.stream_count) + " (at most the stream count)");
            if (unsigned{h.stream_count} + h.coupled_count > 255)
                problem(problems, "Opus: family " + std::to_string(h.mapping_family) + " with " + std::to_string(h.stream_count) + " streams and " +
                                      std::to_string(h.coupled_count) + " coupled streams (together at most 255)");
        }
        if (p.size() < want) problem(problems, "Opus: family " + std::to_string(h.mapping_family) + " header of " + std::to_string(p.size()) + " bytes, the table needs " + std::to_string(want));
        else if (p.size() > want) problem(problems, "Opus: family " + std::to_string(h.mapping_family) + " header of " + std::to_string(p.size()) + " bytes, " + std::to_string(want) + " expected");
        if (h.mapping_family == 1 && h.channels > 8) problem(problems, "Opus: family 1 with " + std::to_string(h.channels) + " channels");
    }
    return h;
}

std::optional<OggFlacIdentification> parse_ogg_flac_identification(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < 51 || !starts_with(p, kFlacMagic, 5) || !starts_with(p.subspan(9), "fLaC", 4)) return std::nullopt;
    if ((le(p, 13, 1) & 0x7Fu) != 0 || be(p, 14, 3) != 34) return std::nullopt;   // STREAMINFO is block type 0 with 34 bytes
    OggFlacIdentification f;
    f.major = static_cast<uint8_t>(le(p, 5, 1));
    f.minor = static_cast<uint8_t>(le(p, 6, 1));
    f.header_packets = static_cast<uint16_t>(be(p, 7, 2));
    f.streaminfo_last = (le(p, 13, 1) & 0x80u) != 0;
    const std::optional<FlacStreamInfo> si = parse_flac_streaminfo(p.subspan(17, 34), problems);
    if (!si) return std::nullopt;   // cannot happen with 34 bytes
    f.streaminfo = *si;
    if (f.major != 1) problem(problems, "FLAC in Ogg: mapping major version " + std::to_string(f.major));
    return f;
}

std::optional<SpeexHeader> parse_speex_header(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < 80 || !starts_with(p, "Speex   ", 8)) return std::nullopt;
    SpeexHeader h;
    for (size_t i = 8; i < 28 && p[i] != std::byte{0}; ++i) h.version_string.push_back(static_cast<char>(p[i]));
    const auto u32 = [&](size_t at) { return static_cast<uint32_t>(le(p, at, 4)); };
    h.speex_version_id = u32(28);
    h.header_size = u32(32);
    h.rate = u32(36);
    h.mode = u32(40);
    h.mode_bitstream_version = u32(44);
    h.channels = u32(48);
    h.bitrate = static_cast<int32_t>(u32(52));
    h.frame_size = u32(56);
    h.vbr = u32(60);
    h.frames_per_packet = u32(64);
    h.extra_headers = u32(68);
    h.reserved = {u32(72), u32(76)};
    if (h.header_size != 80) problem(problems, "Speex: header_size " + std::to_string(h.header_size) + " (80 expected)");
    return h;
}

OggCommentPacket frame_ogg_comment_packet(OggCodec codec, std::span<const std::byte> p) noexcept {
    OggCommentPacket c;
    size_t start = 0;
    size_t block_end = p.size();   // where the comment may reach
    switch (codec) {
        case OggCodec::Vorbis:
            if (!starts_with(p, kVorbisCommentMagic, 7)) return c;
            start = 7;
            c.framing_required = true;
            break;
        case OggCodec::Opus:
            if (!starts_with(p, "OpusTags", 8)) return c;
            start = 8;
            break;
        case OggCodec::Flac: {
            if (p.size() < 4 || (le(p, 0, 1) & 0x7Fu) != 4) return c;
            start = 4;
            c.last_block = (le(p, 0, 1) & 0x80u) != 0;
            c.declared_length = static_cast<uint32_t>(be(p, 1, 3));
            c.length_clamped = c.declared_length > p.size() - 4;
            block_end = c.length_clamped ? p.size() : 4 + static_cast<size_t>(c.declared_length);
            break;
        }
        case OggCodec::Speex:
            break;
        case OggCodec::Unknown:
            return c;
    }
    c.recognised = true;
    c.payload_offset = start;
    const std::span<const std::byte> body = p.subspan(start, block_end - start);
    const std::optional<size_t> fields = walk_comment_fields(body);
    c.fields_complete = fields.has_value();
    size_t end = start + (fields ? *fields : body.size());   // the end of the payload in the packet
    c.payload = p.subspan(start, end - start);
    if (c.framing_required) {
        if (fields && end < p.size()) {
            c.framing_bit_clear = (le(p, end, 1) & 1u) == 0;
            ++end;   // the framing byte is not payload and not trailing
        } else {
            c.framing_bit_missing = true;
        }
    }
    c.trailing_offset = end;
    c.trailing_size = p.size() - end;
    return c;
}

}  // namespace ag4
