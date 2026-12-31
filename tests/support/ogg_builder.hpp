// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic Ogg files for the tests.  Every byte layout here is written from the digest docs/formats/ogg-sources.md (RFC 3533, libogg's CRC,
// RFC 7845, the Vorbis I specification, the FLAC and Speex mappings), never from src/; the builder is checked against tools/check/ogg_reference.py
// (an independent reader), ffprobe and mutagen through tools/check/ogg_builder_selftest.py, so that "a valid file" is not defined by the library alone.
//
// The audio packets (and the Vorbis setup header, the Skeleton-like foreign streams) are deterministic filler bytes: AG4 never decodes.  All numbers
// are little endian unless the layout says otherwise (the FLAC blocks and the picture block are big endian).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace testsupport::oggb {

using Bytes = std::vector<std::byte>;

inline constexpr uint8_t kContinued = 0x01;
inline constexpr uint8_t kBos = 0x02;
inline constexpr uint8_t kEos = 0x04;
inline constexpr size_t kPageHeaderSize = 27;
inline constexpr size_t kMaxSegments = 255;

namespace detail {

inline void put_le(Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void put_be(Bytes& b, uint64_t v, int n) {
    for (int i = n - 1; i >= 0; --i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }
inline void append_text(Bytes& to, std::string_view text) {
    for (const char c : text) to.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
}
inline Bytes bytes_of_text(std::string_view text) {
    Bytes b;
    append_text(b, text);
    return b;
}

// Deterministic filler, different per seed.
inline Bytes filler(uint32_t seed, size_t size) {
    Bytes b(size);
    uint32_t x = 0x9E3779B9u ^ (seed * 2654435761u + 1u);
    for (size_t i = 0; i < size; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b[i] = static_cast<std::byte>(x & 0xFF);
    }
    return b;
}

}  // namespace detail

// ---- the CRC (digest, "The CRC"): register 0, bytes MSB first, no reflection, polynomial 0x04c11db7, no final XOR.  Bit by bit, as defined.

inline uint32_t crc(const Bytes& page_with_zero_checksum) {
    uint32_t reg = 0;
    for (const std::byte byte : page_with_zero_checksum) {
        reg ^= static_cast<uint32_t>(static_cast<uint8_t>(byte)) << 24;
        for (int bit = 0; bit < 8; ++bit) reg = (reg & 0x80000000u) ? ((reg << 1) ^ 0x04C11DB7u) : (reg << 1);
    }
    return reg;
}

// ---- one page

struct PageSpec {
    uint8_t flags = 0;
    int64_t granule = 0;
    uint32_t serial = 1;
    uint32_t sequence = 0;
    std::vector<uint8_t> lacing;     // one lacing value per segment (at most 255)
    Bytes body;                      // exactly the sum of the lacing values
    uint8_t version = 0;             // stream_structure_version
    std::optional<uint32_t> crc_override;   // a wrong checksum on purpose
};

inline Bytes build_page(const PageSpec& p) {
    if (p.lacing.size() > kMaxSegments) throw std::invalid_argument("more than 255 segments");
    size_t sum = 0;
    for (const uint8_t l : p.lacing) sum += l;
    if (sum != p.body.size()) throw std::invalid_argument("the body does not match the lacing values");
    Bytes b;
    detail::append_text(b, "OggS");
    b.push_back(static_cast<std::byte>(p.version));
    b.push_back(static_cast<std::byte>(p.flags));
    detail::put_le(b, static_cast<uint64_t>(p.granule), 8);
    detail::put_le(b, p.serial, 4);
    detail::put_le(b, p.sequence, 4);
    detail::put_le(b, 0, 4);   // the checksum field, zero while the CRC runs
    b.push_back(static_cast<std::byte>(p.lacing.size()));
    for (const uint8_t l : p.lacing) b.push_back(static_cast<std::byte>(l));
    detail::append(b, p.body);
    const uint32_t c = p.crc_override ? *p.crc_override : crc(b);
    for (int i = 0; i < 4; ++i) b[22 + static_cast<size_t>(i)] = static_cast<std::byte>((c >> (8 * i)) & 0xFF);
    return b;
}

// The lacing values of one packet of `n` bytes: 255 per full segment and the remainder (a multiple of 255, also 0, ends with a 0).
inline std::vector<uint8_t> lacing_of(size_t n) {
    std::vector<uint8_t> v(n / 255, 255);
    v.push_back(static_cast<uint8_t>(n % 255));
    return v;
}

// ---- packets into pages

struct Packet {
    Bytes data;
    int64_t granule = -1;      // the granule position of a page on which this packet is the last one finished
    bool ends_page = false;    // the page ends after this packet (the Vorbis setup header, the last header packet)
};

struct Piece {                 // the bytes of one packet in the body of one page
    size_t packet = 0;
    size_t offset = 0;         // within the body
    size_t size = 0;
};

struct PageInfo {
    size_t header_size = 0;
    size_t size = 0;
    uint8_t flags = 0;
    int64_t granule = 0;
    uint32_t serial = 0;
    uint32_t sequence = 0;
    std::vector<Piece> pieces;   // zero-length pieces are not listed
};

struct Paged {
    std::vector<Bytes> pages;
    std::vector<PageInfo> info;
};

struct PageOptions {
    uint32_t serial = 1;
    uint32_t first_sequence = 0;
    size_t max_segments = 255;         // per page
    bool bos = true;                   // the first page is a bos page, and the first packet has it alone
    bool eos = true;                   // the last page is an eos page
    std::optional<int64_t> last_granule;   // replaces the granule of the last page
};

// Lays the packets out as the digest describes: a packet is a run of 255-byte segments ended by a segment below 255; a page holds at most
// max_segments segments; a packet that does not fit continues on the next page (continued flag; the page before ends with a 255).  The granule of
// a page is that of the last packet finished on it, -1 if none finishes.
inline Paged paginate(const std::vector<Packet>& packets, const PageOptions& o) {
    if (o.max_segments == 0 || o.max_segments > kMaxSegments) throw std::invalid_argument("max_segments");
    Paged out;
    std::vector<uint8_t> lacing;
    Bytes body;
    std::vector<Piece> pieces;
    uint32_t sequence = o.first_sequence;
    bool continued = false;
    int64_t granule = -1;
    const auto flush = [&](bool last) {
        PageSpec s;
        s.flags = static_cast<uint8_t>((continued ? kContinued : 0) | (out.pages.empty() && o.bos ? kBos : 0) | (last && o.eos ? kEos : 0));
        s.granule = (last && o.last_granule) ? *o.last_granule : granule;
        s.serial = o.serial;
        s.sequence = sequence++;
        s.lacing = lacing;
        s.body = body;
        out.pages.push_back(build_page(s));
        PageInfo info;
        info.header_size = kPageHeaderSize + lacing.size();
        info.size = out.pages.back().size();
        info.flags = s.flags;
        info.granule = s.granule;
        info.serial = s.serial;
        info.sequence = s.sequence;
        info.pieces = pieces;
        out.info.push_back(info);
        continued = !lacing.empty() && lacing.back() == 255;
        lacing.clear();
        body.clear();
        pieces.clear();
        granule = -1;
    };
    for (size_t i = 0; i < packets.size(); ++i) {
        const Packet& pk = packets[i];
        const size_t n = pk.data.size();
        size_t at = 0;
        for (;;) {
            const size_t seg = std::min<size_t>(255, n - at);
            if (lacing.size() == o.max_segments) flush(false);
            lacing.push_back(static_cast<uint8_t>(seg));
            if (seg != 0) {
                if (pieces.empty() || pieces.back().packet != i) pieces.push_back(Piece{i, body.size(), 0});
                body.insert(body.end(), pk.data.begin() + static_cast<std::ptrdiff_t>(at), pk.data.begin() + static_cast<std::ptrdiff_t>(at + seg));
                pieces.back().size += seg;
            }
            at += seg;
            if (seg < 255) break;
        }
        granule = pk.granule;
        if (i + 1 != packets.size() && (pk.ends_page || (i == 0 && o.bos))) flush(false);
    }
    flush(true);
    return out;
}

// ---- text helpers

inline std::string base64(const Bytes& data) {
    static const char* const kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 3 <= data.size(); i += 3) {
        const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8) | static_cast<uint32_t>(data[i + 2]);
        for (int s = 18; s >= 0; s -= 6) out.push_back(kAlphabet[(v >> s) & 63]);
    }
    if (data.size() - i == 1) {
        const uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        out.push_back(kAlphabet[(v >> 18) & 63]);
        out.push_back(kAlphabet[(v >> 12) & 63]);
        out += "==";
    } else if (data.size() - i == 2) {
        const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8);
        out.push_back(kAlphabet[(v >> 18) & 63]);
        out.push_back(kAlphabet[(v >> 12) & 63]);
        out.push_back(kAlphabet[(v >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

// A FLAC PICTURE block body (RFC 9639, big endian): type, MIME length and text, description length and text, width, height, depth, colours, data.
struct Picture {
    uint32_t type = 3;
    std::string mime = "image/png";
    std::string description = "Front";
    uint32_t width = 2, height = 2, depth = 24, colors = 0;
    size_t data_size = 64;
    uint32_t seed = 7;
};

inline Bytes picture_block(const Picture& p) {
    Bytes b;
    detail::put_be(b, p.type, 4);
    detail::put_be(b, p.mime.size(), 4);
    detail::append_text(b, p.mime);
    detail::put_be(b, p.description.size(), 4);
    detail::append_text(b, p.description);
    detail::put_be(b, p.width, 4);
    detail::put_be(b, p.height, 4);
    detail::put_be(b, p.depth, 4);
    detail::put_be(b, p.colors, 4);
    detail::put_be(b, p.data_size, 4);
    detail::append(b, detail::filler(p.seed, p.data_size));
    return b;
}

// ---- the comment data (Vorbis comment layout): vendor length, vendor, count, per comment a length and NAME=value

using Field = std::pair<std::string, std::string>;

struct CommentSpec {
    std::string vendor = "AG4 oggb test";
    std::vector<Field> fields = {{"TITLE", "T\xC3\xA9st Title"}, {"ARTIST", "An Artist"}, {"ALBUM", "Album X"}, {"DATE", "2020"}};
    std::vector<Picture> pictures;    // each as a METADATA_BLOCK_PICTURE field (the base64 of the picture block), after the fields
    Bytes trailing;                   // after the last comment (OpusTags: optional data; Vorbis: after the framing bit)
    std::optional<uint32_t> declared_count;   // replaces the field count the data declares (a count beyond the packet); the fields stay as they are
};

// The fields as the packet holds them, pictures included.
inline std::vector<Field> all_fields(const CommentSpec& c) {
    std::vector<Field> f = c.fields;
    for (const Picture& p : c.pictures) f.emplace_back("METADATA_BLOCK_PICTURE", base64(picture_block(p)));
    return f;
}

inline Bytes comment_data(const CommentSpec& c) {
    Bytes b;
    detail::put_le(b, c.vendor.size(), 4);
    detail::append_text(b, c.vendor);
    const std::vector<Field> f = all_fields(c);
    detail::put_le(b, c.declared_count.value_or(static_cast<uint32_t>(f.size())), 4);
    for (const Field& kv : f) {
        detail::put_le(b, kv.first.size() + 1 + kv.second.size(), 4);
        detail::append_text(b, kv.first);
        b.push_back(static_cast<std::byte>('='));
        detail::append_text(b, kv.second);
    }
    return b;
}

// ---- Vorbis (digest, "Vorbis")

enum class Framing { Set, Clear, Missing };

struct VorbisId {
    uint32_t version = 0;
    uint8_t channels = 2;
    uint32_t sample_rate = 44100;
    int32_t bitrate_max = 0, bitrate_nominal = 128000, bitrate_min = 0;
    uint8_t blocksize_0 = 8, blocksize_1 = 11;   // exponents of 2
    bool framing_flag = true;
};

inline Bytes vorbis_identification(const VorbisId& v) {
    Bytes b;
    b.push_back(static_cast<std::byte>(1));
    detail::append_text(b, "vorbis");
    detail::put_le(b, v.version, 4);
    b.push_back(static_cast<std::byte>(v.channels));
    detail::put_le(b, v.sample_rate, 4);
    detail::put_le(b, static_cast<uint32_t>(v.bitrate_max), 4);
    detail::put_le(b, static_cast<uint32_t>(v.bitrate_nominal), 4);
    detail::put_le(b, static_cast<uint32_t>(v.bitrate_min), 4);
    b.push_back(static_cast<std::byte>((v.blocksize_1 << 4) | (v.blocksize_0 & 15)));
    b.push_back(static_cast<std::byte>(v.framing_flag ? 1 : 0));
    return b;
}

inline Bytes vorbis_comment_packet(const CommentSpec& c, Framing f = Framing::Set) {
    Bytes b;
    b.push_back(static_cast<std::byte>(3));
    detail::append_text(b, "vorbis");
    detail::append(b, comment_data(c));
    if (f != Framing::Missing) b.push_back(static_cast<std::byte>(f == Framing::Set ? 1 : 0));
    detail::append(b, c.trailing);
    return b;
}

// The setup header is opaque here: the type byte, "vorbis" and filler.
inline Bytes vorbis_setup_packet(size_t total_size, uint32_t seed = 5) {
    Bytes b;
    b.push_back(static_cast<std::byte>(5));
    detail::append_text(b, "vorbis");
    detail::append(b, detail::filler(seed, total_size > 7 ? total_size - 7 : 0));
    return b;
}

// ---- Opus (digest, "Opus")

struct OpusHead {
    uint8_t version = 1;
    uint8_t channels = 2;
    uint16_t pre_skip = 312;
    uint32_t input_rate = 48000;
    int16_t output_gain = 0;           // Q7.8 dB
    uint8_t family = 0;
    uint8_t stream_count = 1, coupled_count = 1;       // families other than 0
    std::vector<uint8_t> mapping;                      // C bytes; empty: a default
};

inline std::vector<uint8_t> default_mapping(const OpusHead& h) {
    if (h.family == 1 && h.channels == 6) return {0, 4, 1, 2, 3, 5};   // 5.1 in Vorbis order
    std::vector<uint8_t> m;
    for (uint8_t i = 0; i < h.channels; ++i) m.push_back(i);
    return m;
}

inline Bytes opus_head_packet(const OpusHead& h) {
    Bytes b;
    detail::append_text(b, "OpusHead");
    b.push_back(static_cast<std::byte>(h.version));
    b.push_back(static_cast<std::byte>(h.channels));
    detail::put_le(b, h.pre_skip, 2);
    detail::put_le(b, h.input_rate, 4);
    detail::put_le(b, static_cast<uint16_t>(h.output_gain), 2);
    b.push_back(static_cast<std::byte>(h.family));
    if (h.family != 0) {
        const std::vector<uint8_t> m = h.mapping.empty() ? default_mapping(h) : h.mapping;
        b.push_back(static_cast<std::byte>(h.stream_count));
        b.push_back(static_cast<std::byte>(h.coupled_count));
        for (const uint8_t x : m) b.push_back(static_cast<std::byte>(x));
    }
    return b;
}

inline Bytes opus_tags_packet(const CommentSpec& c) {   // no framing bit
    Bytes b;
    detail::append_text(b, "OpusTags");
    detail::append(b, comment_data(c));
    detail::append(b, c.trailing);
    return b;
}

// ---- FLAC in Ogg (digest, "FLAC in Ogg")

struct FlacId {
    uint8_t major = 1, minor = 0;
    uint16_t header_packets = 2;        // after the first packet; 0 = unknown
    uint16_t min_block = 4096, max_block = 4096;
    uint32_t min_frame = 0, max_frame = 0;       // 24 bits
    uint32_t sample_rate = 44100;                // 20 bits
    uint8_t channels = 2;                        // 1..8
    uint8_t bits_per_sample = 16;                // 4..32
    uint64_t total_samples = 0;                  // 36 bits, 0 = unknown
    bool last_metadata_block = false;            // the flag of the STREAMINFO block header
};

inline Bytes flac_first_packet(const FlacId& f) {
    Bytes b;
    b.push_back(static_cast<std::byte>(0x7F));
    detail::append_text(b, "FLAC");
    b.push_back(static_cast<std::byte>(f.major));
    b.push_back(static_cast<std::byte>(f.minor));
    detail::put_be(b, f.header_packets, 2);
    detail::append_text(b, "fLaC");
    b.push_back(static_cast<std::byte>(f.last_metadata_block ? 0x80 : 0x00));   // STREAMINFO is type 0
    detail::put_be(b, 34, 3);
    detail::put_be(b, f.min_block, 2);
    detail::put_be(b, f.max_block, 2);
    detail::put_be(b, f.min_frame, 3);
    detail::put_be(b, f.max_frame, 3);
    const uint64_t packed = (static_cast<uint64_t>(f.sample_rate) << 44) | (static_cast<uint64_t>(f.channels - 1) << 41) |
                            (static_cast<uint64_t>(f.bits_per_sample - 1) << 36) | (f.total_samples & ((uint64_t{1} << 36) - 1));
    detail::put_be(b, packed, 8);
    detail::append(b, detail::filler(99, 16));   // the MD5 of the audio, filler
    return b;
}

// A native metadata block as a header packet: the block header (last flag, type, 24-bit length) and the payload.
inline Bytes flac_block_packet(uint8_t type, bool last, const Bytes& payload) {
    Bytes b;
    b.push_back(static_cast<std::byte>((last ? 0x80 : 0) | (type & 0x7F)));
    detail::put_be(b, payload.size(), 3);
    detail::append(b, payload);
    return b;
}

// ---- Speex (digest, "Speex")

struct SpeexHeader {
    std::string version_string = "1.2.1";
    uint32_t speex_version_id = 1;
    uint32_t header_size = 80;
    uint32_t rate = 16000;
    uint32_t mode = 1;
    uint32_t mode_bitstream_version = 4;
    uint32_t channels = 1;
    int32_t bitrate = -1;
    uint32_t frame_size = 320;
    uint32_t vbr = 0;
    uint32_t frames_per_packet = 1;
    uint32_t extra_headers = 0;
};

inline Bytes speex_header_packet(const SpeexHeader& s) {
    Bytes b;
    detail::append_text(b, "Speex   ");
    Bytes v = detail::bytes_of_text(s.version_string);
    v.resize(20, std::byte{0});
    detail::append(b, v);
    detail::put_le(b, s.speex_version_id, 4);   // 28
    detail::put_le(b, s.header_size, 4);        // 32
    detail::put_le(b, s.rate, 4);               // 36
    detail::put_le(b, s.mode, 4);               // 40
    detail::put_le(b, s.mode_bitstream_version, 4);   // 44
    detail::put_le(b, s.channels, 4);           // 48
    detail::put_le(b, static_cast<uint32_t>(s.bitrate), 4);   // 52
    detail::put_le(b, s.frame_size, 4);         // 56
    detail::put_le(b, s.vbr, 4);                // 60
    detail::put_le(b, s.frames_per_packet, 4);  // 64
    detail::put_le(b, s.extra_headers, 4);      // 68
    detail::put_le(b, 0, 4);                    // 72 reserved
    detail::put_le(b, 0, 4);                    // 76 reserved
    return b;
}

// ---- a whole logical stream

enum class Codec { Vorbis, Opus, Flac, Speex, Foreign };

inline const char* codec_name(Codec c) {
    switch (c) {
        case Codec::Vorbis: return "vorbis";
        case Codec::Opus: return "opus";
        case Codec::Flac: return "flac";
        case Codec::Speex: return "speex";
        case Codec::Foreign: return "unknown";
    }
    return "unknown";
}

struct StreamSpec {
    Codec codec = Codec::Vorbis;
    uint32_t serial = 0x1001;
    uint32_t channels = 2;
    uint32_t sample_rate = 44100;       // Vorbis, FLAC, Speex (Opus: always 48000 in the granule)
    CommentSpec comment;
    // audio
    size_t audio_packets = 8;
    size_t packet_size = 120;
    std::vector<size_t> packet_sizes;   // when not empty: the sizes of the audio packets
    int64_t samples_per_packet = 1024;
    std::optional<int64_t> start_granule;   // the granule before the first audio packet (Opus: the pre-skip)
    std::optional<int64_t> last_granule;    // replaces the granule of the last page (-1 allowed)
    bool eos = true;
    size_t max_segments = 255;
    uint32_t sequence_start = 0;
    // Vorbis
    VorbisId vorbis;                    // channels and rate are taken from the fields above
    Framing framing = Framing::Set;
    size_t setup_size = 400;
    // Opus
    OpusHead opus;                      // channels is taken from the field above
    // FLAC
    FlacId flac;                        // channels, rate and the total are taken from above/derived
    std::optional<uint64_t> flac_total_samples;   // default: the last granule
    std::optional<uint16_t> flac_header_packets;  // the count in the first packet (default: the real one)
    std::vector<Picture> flac_native_pictures;    // PICTURE blocks as further header packets
    size_t flac_padding_blocks = 1;
    // Speex
    SpeexHeader speex;                  // rate and channels are taken from above
    // Foreign (Skeleton-like): the first packet's magic
    std::string foreign_magic = std::string("fishead\0", 8);
};

struct BuiltStream {
    StreamSpec spec;
    std::vector<Packet> packets;
    Paged paged;
    int comment_packet = -1;             // index of the comment packet, -1 none
    size_t metadata_packets = 0;         // FLAC: the header packets behind the first one
    bool audio = true;                   // one of the four codecs
    uint32_t channels = 0, sample_rate = 0;
    int64_t pre_skip = 0;
    int64_t last_granule = 0;
    std::optional<int64_t> duration_samples;
    std::optional<double> duration_seconds;
    std::string vendor;
    std::vector<Field> fields;           // the comments the packet holds
    std::vector<std::string> diagnostics;   // substrings the reference reports
};

inline BuiltStream build_stream(const StreamSpec& in) {
    BuiltStream r;
    r.spec = in;
    const StreamSpec& s = r.spec;
    r.audio = s.codec != Codec::Foreign;
    r.channels = s.channels;
    r.sample_rate = s.sample_rate;
    std::vector<Packet> pk;
    const auto header = [&](Bytes data, bool ends = false) { pk.push_back(Packet{std::move(data), 0, ends}); };
    int64_t start = s.start_granule.value_or(0);
    uint64_t flac_total = 0;
    switch (s.codec) {
        case Codec::Vorbis: {
            VorbisId v = s.vorbis;
            v.channels = static_cast<uint8_t>(s.channels);
            v.sample_rate = s.sample_rate;
            header(vorbis_identification(v));
            r.comment_packet = 1;
            header(vorbis_comment_packet(s.comment, s.framing));
            header(vorbis_setup_packet(s.setup_size), true);
            if (s.framing == Framing::Clear) r.diagnostics.emplace_back("framing bit not set");
            if (s.framing == Framing::Missing) r.diagnostics.emplace_back("no framing bit");
            break;
        }
        case Codec::Opus: {
            OpusHead h = s.opus;
            h.channels = static_cast<uint8_t>(s.channels);
            r.sample_rate = 48000;
            r.pre_skip = h.pre_skip;
            if (!s.start_granule) start = h.pre_skip;
            header(opus_head_packet(h));
            r.comment_packet = 1;
            header(opus_tags_packet(s.comment), true);
            break;
        }
        case Codec::Flac: {
            FlacId f = s.flac;
            f.channels = static_cast<uint8_t>(s.channels);
            f.sample_rate = s.sample_rate;
            const size_t n = s.packet_sizes.empty() ? s.audio_packets : s.packet_sizes.size();
            const uint64_t natural = static_cast<uint64_t>(start + static_cast<int64_t>(n) * s.samples_per_packet);
            f.total_samples = s.flac_total_samples.value_or(natural);
            flac_total = f.total_samples;
            f.header_packets = s.flac_header_packets.value_or(static_cast<uint16_t>(1 + s.flac_padding_blocks + s.flac_native_pictures.size()));
            header(flac_first_packet(f));
            r.comment_packet = 1;
            std::vector<Bytes> more;
            more.push_back(flac_block_packet(4, false, comment_data(s.comment)));
            r.metadata_packets = 1 + s.flac_padding_blocks + s.flac_native_pictures.size();
            for (const Picture& p : s.flac_native_pictures) more.push_back(flac_block_packet(6, false, picture_block(p)));
            for (size_t i = 0; i < s.flac_padding_blocks; ++i) more.push_back(flac_block_packet(1, false, Bytes(20, std::byte{0})));
            if (!more.empty()) {
                more.back()[0] = static_cast<std::byte>(static_cast<uint8_t>(more.back()[0]) | 0x80);   // the last metadata block
            }
            for (size_t i = 0; i < more.size(); ++i) header(more[i], i + 1 == more.size());
            break;
        }
        case Codec::Speex: {
            SpeexHeader h = s.speex;
            h.rate = s.sample_rate;
            h.channels = s.channels;
            header(speex_header_packet(h));
            r.comment_packet = 1;
            // the comment packet is the Vorbis comment data without magic and framing bit
            header(comment_data(s.comment), true);
            break;
        }
        case Codec::Foreign: {
            Bytes first = detail::bytes_of_text(s.foreign_magic);
            detail::append(first, detail::filler(s.serial, 56));
            header(std::move(first));
            r.channels = 0;
            r.sample_rate = 0;
            break;
        }
    }
    const size_t n = s.packet_sizes.empty() ? s.audio_packets : s.packet_sizes.size();
    for (size_t k = 0; k < n; ++k) {
        Packet p;
        const size_t size = s.packet_sizes.empty() ? s.packet_size : s.packet_sizes[k];
        p.data = detail::filler(s.serial * 31u + static_cast<uint32_t>(k), size);
        // a Vorbis audio packet has bit 0 of its first byte clear (header packets have it set); a FLAC audio packet is a frame and starts with the
        // sync code 0xFF 0xF8 (header packets have the block types 0x01-0x7E and 0x81-0xFE)
        if (s.codec == Codec::Vorbis && size > 0) p.data[0] = static_cast<std::byte>(static_cast<uint8_t>(p.data[0]) & 0xFE);
        if (s.codec == Codec::Flac && size > 1) {
            p.data[0] = std::byte{0xFF};
            p.data[1] = std::byte{0xF8};
        }
        p.granule = s.codec == Codec::Foreign ? 0 : start + static_cast<int64_t>(k + 1) * s.samples_per_packet;
        pk.push_back(std::move(p));
    }
    r.packets = pk;
    PageOptions o;
    o.serial = s.serial;
    o.first_sequence = s.sequence_start;
    o.max_segments = s.max_segments;
    o.eos = s.eos;
    o.last_granule = s.last_granule;
    r.paged = paginate(r.packets, o);
    r.last_granule = r.paged.info.back().granule;
    if (!s.eos) r.diagnostics.emplace_back("no eos page");
    if (s.codec == Codec::Flac && flac_total != 0 && r.last_granule >= 0 && flac_total != static_cast<uint64_t>(r.last_granule))
        r.diagnostics.emplace_back("STREAMINFO total samples");
    if (r.audio) {
        if (r.last_granule < 0) {
            r.diagnostics.emplace_back("the last page has granule -1");
        } else if (s.codec == Codec::Opus) {
            if (r.last_granule < r.pre_skip) {
                r.diagnostics.emplace_back("below the pre-skip");
            } else {
                r.duration_samples = r.last_granule - r.pre_skip;
            }
        } else {
            r.duration_samples = r.last_granule;
        }
        if (r.duration_samples && r.sample_rate) r.duration_seconds = static_cast<double>(*r.duration_samples) / static_cast<double>(r.sample_rate);
        r.vendor = s.comment.vendor;
        r.fields = all_fields(s.comment);
    }
    return r;
}

// ---- tags around the stream (ID3v2 at the start, ID3v1 and APEv2 at the end)

// ID3v2.3: header, one TIT2 text frame, zero padding.
inline Bytes id3v2_prefix(size_t padding = 20) {
    Bytes frame;
    detail::append_text(frame, "TIT2");
    const std::string title = "Prefix title";
    detail::put_be(frame, 1 + title.size(), 4);
    detail::put_be(frame, 0, 2);
    frame.push_back(std::byte{0});   // ISO-8859-1
    detail::append_text(frame, title);
    const size_t body = frame.size() + padding;
    Bytes b;
    detail::append_text(b, "ID3");
    b.push_back(std::byte{3});
    b.push_back(std::byte{0});
    b.push_back(std::byte{0});
    for (int shift = 21; shift >= 0; shift -= 7) b.push_back(static_cast<std::byte>((body >> shift) & 0x7F));
    detail::append(b, frame);
    b.insert(b.end(), padding, std::byte{0});
    return b;
}

inline Bytes id3v1_suffix() {
    Bytes b(128, std::byte{0});
    const std::string title = "TAGSuffix title";
    for (size_t i = 0; i < title.size(); ++i) b[i] = static_cast<std::byte>(title[i]);
    b[127] = std::byte{0xFF};
    return b;
}

// APEv2 with a footer only (no header): items, then the 32-byte footer.
inline Bytes ape_suffix() {
    Bytes items;
    const std::vector<Field> kv = {{"Title", "Ape title"}, {"Artist", "Ape artist"}};
    for (const Field& f : kv) {
        detail::put_le(items, f.second.size(), 4);
        detail::put_le(items, 0, 4);
        detail::append_text(items, f.first);
        items.push_back(std::byte{0});
        detail::append_text(items, f.second);
    }
    Bytes b = items;
    detail::append_text(b, "APETAGEX");
    detail::put_le(b, 2000, 4);
    detail::put_le(b, items.size() + 32, 4);
    detail::put_le(b, kv.size(), 4);
    detail::put_le(b, 0, 4);
    detail::put_le(b, 0, 8);
    return b;
}

// ---- a file: links (chained one after the other), each a group of logical streams (grouped, bos pages together)

struct FileSpec {
    std::vector<std::vector<StreamSpec>> links;
    bool id3v2_at_start = false;
    bool id3v1_at_end = false;
    bool ape_at_end = false;
};

struct Range {
    uint64_t begin = 0, end = 0;
    bool operator==(const Range& o) const { return begin == o.begin && end == o.end; }
};

struct PageAt {
    uint64_t offset = 0;
    size_t stream = 0;     // index into File::streams
    size_t page = 0;       // index within the stream
};

struct File {
    Bytes bytes;
    std::vector<BuiltStream> streams;     // in the order of their bos pages
    std::vector<size_t> link_of;          // per stream
    std::vector<PageAt> pages;            // in file order
    size_t links = 0;                     // links with at least one audio stream
    std::optional<double> duration_seconds;
    std::vector<Range> audio_ranges;      // file order; the comment packet's bytes (FLAC: of the metadata packets, and their count in the first one) and all page headers are outside
    uint64_t audio_bytes = 0;
    std::vector<std::string> diagnostics; // substrings the reference reports for the file as a whole
};

inline File build_file(const FileSpec& spec) {
    File f;
    if (spec.id3v2_at_start) {
        detail::append(f.bytes, id3v2_prefix());
        f.diagnostics.emplace_back("skipped before the page");
    }
    for (size_t li = 0; li < spec.links.size(); ++li) {
        const size_t first = f.streams.size();
        for (const StreamSpec& ss : spec.links[li]) {
            f.streams.push_back(build_stream(ss));
            f.link_of.push_back(li);
        }
        // the bos pages together, then the rest of the pages round robin
        for (size_t si = first; si < f.streams.size(); ++si) {
            f.pages.push_back(PageAt{f.bytes.size(), si, 0});
            detail::append(f.bytes, f.streams[si].paged.pages[0]);
        }
        for (size_t pg = 1;; ++pg) {
            bool any = false;
            for (size_t si = first; si < f.streams.size(); ++si) {
                if (pg >= f.streams[si].paged.pages.size()) continue;
                any = true;
                f.pages.push_back(PageAt{f.bytes.size(), si, pg});
                detail::append(f.bytes, f.streams[si].paged.pages[pg]);
            }
            if (!any) break;
        }
    }
    if (spec.id3v1_at_end) {
        detail::append(f.bytes, id3v1_suffix());
        f.diagnostics.emplace_back("trailing bytes without a page");
    }
    if (spec.ape_at_end) {
        detail::append(f.bytes, ape_suffix());
        if (!spec.id3v1_at_end) f.diagnostics.emplace_back("trailing bytes without a page");
    }
    // the audio ranges: the body pieces of the audio streams except the comment packet (FLAC: every metadata packet and their count), merged within a page
    for (const PageAt& p : f.pages) {
        const BuiltStream& st = f.streams[p.stream];
        if (!st.audio) continue;
        const PageInfo& info = st.paged.info[p.page];
        const uint64_t body = p.offset + info.header_size;
        std::optional<Range> cur;
        for (const Piece& pc : info.pieces) {
            if (st.comment_packet >= 0 && pc.packet == static_cast<size_t>(st.comment_packet)) {
                if (cur) f.audio_ranges.push_back(*cur);
                cur.reset();
                continue;
            }
            if (st.metadata_packets != 0 && pc.packet >= 1 && pc.packet <= st.metadata_packets) {
                if (cur) f.audio_ranges.push_back(*cur);
                cur.reset();
                continue;
            }
            uint64_t b = body + pc.offset;
            const uint64_t e = b + pc.size;
            if (st.metadata_packets != 0 && pc.packet == 0) {
                f.audio_ranges.push_back(Range{b, b + 7});
                b += 9;
            }
            if (cur && cur->end == b) {
                cur->end = e;
            } else {
                if (cur) f.audio_ranges.push_back(*cur);
                cur = Range{b, e};
            }
        }
        if (cur) f.audio_ranges.push_back(*cur);
    }
    for (const Range& r : f.audio_ranges) f.audio_bytes += r.end - r.begin;
    // the duration: per link the longest audio stream, summed over the links; unknown when one of them is
    double total = 0;
    bool known = true;
    for (size_t li = 0; li < spec.links.size(); ++li) {
        std::optional<double> longest;
        bool any_audio = false;
        for (size_t si = 0; si < f.streams.size(); ++si) {
            if (f.link_of[si] != li || !f.streams[si].audio) continue;
            any_audio = true;
            if (!f.streams[si].duration_seconds) {
                known = false;
            } else if (!longest || *f.streams[si].duration_seconds > *longest) {
                longest = f.streams[si].duration_seconds;
            }
        }
        if (any_audio) ++f.links;
        if (longest) total += *longest;
    }
    if (known && f.links > 0) f.duration_seconds = total;
    return f;
}

inline File build_single(const StreamSpec& s) {
    FileSpec fs;
    fs.links.push_back({s});
    return build_file(fs);
}

// ---- the examples shared by the tests and the export for tools/check/ogg_builder_selftest.py

inline StreamSpec vorbis_spec(uint32_t serial = 0x1001, uint32_t channels = 2, uint32_t rate = 44100) {
    StreamSpec s;
    s.codec = Codec::Vorbis;
    s.serial = serial;
    s.channels = channels;
    s.sample_rate = rate;
    return s;
}
inline StreamSpec opus_spec(uint32_t serial = 0x2001, uint32_t channels = 2) {
    StreamSpec s;
    s.codec = Codec::Opus;
    s.serial = serial;
    s.channels = channels;
    s.sample_rate = 48000;
    s.samples_per_packet = 960;
    return s;
}
inline StreamSpec flac_spec(uint32_t serial = 0x3001, uint32_t channels = 2, uint32_t rate = 44100, uint8_t bits = 16) {
    StreamSpec s;
    s.codec = Codec::Flac;
    s.serial = serial;
    s.channels = channels;
    s.sample_rate = rate;
    s.flac.bits_per_sample = bits;
    s.samples_per_packet = 4096;
    return s;
}
inline StreamSpec speex_spec(uint32_t serial = 0x4001, uint32_t channels = 1, uint32_t rate = 16000) {
    StreamSpec s;
    s.codec = Codec::Speex;
    s.serial = serial;
    s.channels = channels;
    s.sample_rate = rate;
    s.samples_per_packet = 320;
    return s;
}
inline StreamSpec foreign_spec(uint32_t serial = 0x5001) {
    StreamSpec s;
    s.codec = Codec::Foreign;
    s.serial = serial;
    s.audio_packets = 3;
    s.packet_size = 40;
    return s;
}

template <class F>
void for_each_example(F&& each) {
    const auto one = [&](const std::string& name, const StreamSpec& s) {
        FileSpec f;
        f.links.push_back({s});
        each(name, f);
    };
    const auto many = [&](const std::string& name, const std::vector<std::vector<StreamSpec>>& links) {
        FileSpec f;
        f.links = links;
        each(name, f);
    };
    const std::vector<Picture> pics = {Picture{}, Picture{3, "image/jpeg", "Back cover with a longer description", 100, 100, 24, 0, 70000, 11}};
    // Vorbis
    one("vorbis_stereo_44k", vorbis_spec());
    one("vorbis_mono_22k", vorbis_spec(0x1002, 1, 22050));
    {
        StreamSpec s = vorbis_spec();
        s.packet_sizes = {0, 1, 254, 255, 256, 509, 510, 511, 765, 1000, 70000, 3};
        one("vorbis_lacing_cases", s);
        for (const size_t m : {size_t{1}, size_t{2}, size_t{3}, size_t{7}}) {
            s.max_segments = m;
            one("vorbis_lacing_maxseg_" + std::to_string(m), s);
        }
    }
    {
        StreamSpec s = vorbis_spec();
        s.setup_size = 30000;
        one("vorbis_big_setup", s);
        s = vorbis_spec();
        s.comment.pictures = pics;
        one("vorbis_pictures", s);
        s = vorbis_spec();
        s.start_granule = 4410;
        one("vorbis_nonzero_start", s);
        s = vorbis_spec();
        s.eos = false;
        one("vorbis_no_eos", s);
        s = vorbis_spec();
        s.last_granule = -1;
        one("vorbis_last_granule_minus1", s);
        s = vorbis_spec();
        s.last_granule = 5000;
        one("vorbis_trimmed_last_granule", s);
        s = vorbis_spec();
        s.framing = Framing::Clear;
        one("vorbis_framing_clear", s);
        s.framing = Framing::Missing;
        one("vorbis_framing_missing", s);
        s = vorbis_spec();
        s.audio_packets = 0;
        one("vorbis_no_audio", s);
        s = vorbis_spec();
        s.comment.fields.clear();
        one("vorbis_no_fields", s);
    }
    // Opus
    one("opus_stereo", opus_spec());
    one("opus_mono", opus_spec(0x2002, 1));
    {
        StreamSpec s = opus_spec(0x2003, 6);
        s.opus.family = 1;
        s.opus.stream_count = 4;
        s.opus.coupled_count = 2;
        one("opus_family1_51", s);
        s = opus_spec(0x2004, 3);
        s.opus.family = 255;
        s.opus.stream_count = 3;
        s.opus.coupled_count = 0;
        one("opus_family255_3ch", s);
        s = opus_spec();
        s.opus.output_gain = -256;
        s.opus.input_rate = 44100;
        s.opus.pre_skip = 0;
        one("opus_gain_inrate_noskip", s);
        s = opus_spec();
        s.comment.trailing = detail::bytes_of_text("\x01trailing");
        one("opus_tags_trailing", s);
        s = opus_spec();
        s.comment.pictures = pics;
        s.max_segments = 20;
        one("opus_pictures", s);
        s = opus_spec();
        s.last_granule = 100;
        one("opus_granule_below_preskip", s);
        s = opus_spec();
        s.eos = false;
        one("opus_no_eos", s);
    }
    // FLAC
    one("flac_stereo_16", flac_spec());
    one("flac_mono_24_48k", flac_spec(0x3002, 1, 48000, 24));
    {
        StreamSpec s = flac_spec();
        s.flac_native_pictures = {Picture{}};
        s.flac_padding_blocks = 2;
        one("flac_native_picture", s);
        s = flac_spec();
        s.flac_header_packets = 0;
        one("flac_header_count_unknown", s);
        s = flac_spec();
        s.flac_total_samples = 5000;
        one("flac_total_mismatch", s);
        s = flac_spec();
        s.comment.pictures = {Picture{}};
        one("flac_picture_field", s);
    }
    // Speex
    one("speex_16k", speex_spec());
    one("speex_32k_stereo", speex_spec(0x4002, 2, 32000));
    one("speex_8k", speex_spec(0x4003, 1, 8000));
    {
        StreamSpec s = speex_spec();
        s.comment.pictures = {Picture{}};
        one("speex_picture_field", s);
    }
    // chains
    many("chain_vorbis_vorbis", {{vorbis_spec(0x6001, 2, 44100)}, {vorbis_spec(0x6002, 1, 22050)}});
    many("chain_vorbis_opus", {{vorbis_spec(0x6001)}, {opus_spec(0x6002)}});
    many("chain_opus_vorbis_opus", {{opus_spec(0x6001)}, {vorbis_spec(0x6002)}, {opus_spec(0x6003, 1)}});
    many("chain_four_codecs", {{flac_spec(0x6001)}, {speex_spec(0x6002)}, {vorbis_spec(0x6003)}, {opus_spec(0x6004)}});
    // grouped
    many("group_skeleton_vorbis", {{foreign_spec(0x7001), vorbis_spec(0x7002)}});
    many("group_vorbis_opus_foreign", {{vorbis_spec(0x7001), opus_spec(0x7002), foreign_spec(0x7003)}});
    {
        StreamSpec a = vorbis_spec(0x7001);
        StreamSpec b = opus_spec(0x7002);
        b.audio_packets = 20;
        a.max_segments = 2;
        many("group_unequal_lengths", {{a, b}});
    }
    many("group_then_chain", {{foreign_spec(0x7001), vorbis_spec(0x7002), flac_spec(0x7003)}, {opus_spec(0x7004)}});
    // tags around the stream
    {
        FileSpec f;
        f.links.push_back({vorbis_spec()});
        f.id3v2_at_start = true;
        each("tags_id3v2_vorbis", f);
        f.id3v2_at_start = false;
        f.links = {{opus_spec()}};
        f.id3v1_at_end = true;
        each("tags_id3v1_opus", f);
        f.id3v1_at_end = false;
        f.links = {{flac_spec()}};
        f.ape_at_end = true;
        each("tags_ape_flac", f);
        f.links = {{speex_spec()}};
        f.id3v2_at_start = true;
        f.id3v1_at_end = true;
        each("tags_id3v2_id3v1_ape_speex", f);
    }
}

}  // namespace testsupport::oggb
