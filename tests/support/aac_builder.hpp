// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic raw AAC files (ADTS streams and ADIF files) for the tests.  Every byte layout here is written from the digest
// docs/formats/aac-sources.md and the plan docs/formats/aac.md, never from src/ and not from the Python reference;
// the builder is checked against tools/check/aac_reference.py (an independent reader), ffprobe and mutagen through
// tools/check/aac_builder_selftest.py, so that "a valid file" is not defined by the library alone (lesson L10).
//
// The payload of the raw data blocks is deterministic opaque filler (AG4 never decodes AAC); it never contains the byte 0xFF, so no sync word
// appears by accident.  The CRCs of the ADTS frames are filler as well (the reader does not check them).  Bit order: big endian, most
// significant bit first.
//
// Two points the digest leaves open and the builder fixes (and the checks against mutagen and the reference test):
//  - The widths of the LFE tag select (4 bits), of the associated data tag select (4 bits) and of a coupling channel entry (1 + 4 bits) in
//    the program config element are the usual ones of the AAC syntax; the digest only names the lists.
//  - The byte alignment of the PCE is relative to the start of the ADIF header (ADIF) or to the start of the raw data block (ADTS).
//  - Frames with CRC and more than one raw data block: the digest gives the overhead (a position table and CRCs, 16 bits per block, doubled),
//    the builder writes (blocks - 1) 16-bit positions, one CRC, then every block followed by a CRC: 4 bytes per block in all.

#include "support/id3v2_builder.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace testsupport::aacb {

using Bytes = std::vector<std::byte>;

// The sampling frequency table (digest, "ADTS"): indices 0..12.
inline constexpr std::array<uint32_t, 13> kRates = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
inline constexpr size_t kMaxFrameLength = 8191;   // 13 bits
inline constexpr unsigned kVariableRate = 0x7FF;  // adts_buffer_fullness: variable bit rate

namespace detail {

inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }
inline void append_text(Bytes& to, const std::string& text) {
    for (const char c : text) to.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
}
inline void put_le(Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

// Deterministic filler without the byte 0xFF, different per seed.
inline Bytes filler(uint32_t seed, size_t size) {
    Bytes b(size);
    uint32_t x = 0x9E3779B9u ^ (seed * 2654435761u + 1u);
    for (size_t i = 0; i < size; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b[i] = static_cast<std::byte>((x >> 3) % 255u);   // 0..254
    }
    return b;
}

}  // namespace detail

// ---- a bit writer (most significant bit first)

class BitWriter {
public:
    void w(uint64_t value, unsigned n) {
        if (n < 64 && (value >> n) != 0) throw std::invalid_argument("aacb: value does not fit the field");
        for (unsigned i = 0; i < n; ++i) bits_.push_back(static_cast<uint8_t>((value >> (n - 1 - i)) & 1u));
    }
    void text(const std::string& s) {
        for (const char c : s) w(static_cast<unsigned char>(c), 8);
    }
    size_t bit_count() const { return bits_.size(); }
    // pad with zero bits to a byte boundary counted from `base` (a bit position)
    void align(size_t base = 0) {
        while ((bits_.size() - base) % 8 != 0) bits_.push_back(0);
    }
    Bytes bytes() const {   // the last byte padded with zero bits
        Bytes out((bits_.size() + 7) / 8, std::byte{0});
        for (size_t i = 0; i < bits_.size(); ++i)
            if (bits_[i]) out[i / 8] = static_cast<std::byte>(static_cast<unsigned>(out[i / 8]) | (0x80u >> (i % 8)));
        return out;
    }

private:
    std::vector<uint8_t> bits_;
};

// ---- the ADTS header (7 bytes)

struct Header {
    unsigned id = 0;                  // 1 = MPEG-2 AAC, 0 = MPEG-4
    unsigned layer = 0;               // must be 0
    unsigned protection_absent = 1;   // 0: a CRC follows
    unsigned profile = 1;             // the audio object type minus 1: 0 Main, 1 LC, 2 SSR, 3 LTP
    unsigned sfi = 4;                 // sampling frequency index
    unsigned private_bit = 0;
    unsigned channel_config = 2;
    unsigned original = 0;
    unsigned home = 0;
    unsigned copyright_id = 0;
    unsigned copyright_start = 0;
    unsigned frame_length = 7;
    unsigned fullness = 0x300;
    unsigned blocks_minus_one = 0;
};

inline Bytes encode_header(const Header& h) {
    BitWriter w;
    w.w(0xFFF, 12);
    w.w(h.id, 1);
    w.w(h.layer, 2);
    w.w(h.protection_absent, 1);
    w.w(h.profile, 2);
    w.w(h.sfi, 4);
    w.w(h.private_bit, 1);
    w.w(h.channel_config, 3);
    w.w(h.original, 1);
    w.w(h.home, 1);
    w.w(h.copyright_id, 1);
    w.w(h.copyright_start, 1);
    w.w(h.frame_length, 13);
    w.w(h.fullness, 11);
    w.w(h.blocks_minus_one, 2);
    return w.bytes();
}

// ---- the program config element

struct Pce {
    unsigned tag = 0;                  // element_instance_tag (4 bits)
    unsigned object_type = 1;          // 2 bits (the audio object type minus 1)
    unsigned sfi = 4;
    std::vector<bool> front, side, back;   // one entry per element: true = a channel pair
    unsigned lfe = 0;                  // 0..3
    unsigned assoc = 0;                // 0..7
    unsigned coupling = 0;             // 0..15
    std::optional<unsigned> mono_mixdown;     // 4 bits
    std::optional<unsigned> stereo_mixdown;   // 4 bits
    std::optional<unsigned> matrix_mixdown;   // 3 bits (2 bits index, 1 bit pseudo surround)
    std::string comment;               // at most 255 bytes

    // the channels: 1 per single element, 2 per pair, 1 per LFE (digest)
    unsigned channels() const {
        unsigned n = lfe;
        for (const auto* list : {&front, &side, &back})
            for (const bool pair : *list) n += pair ? 2u : 1u;
        return n;
    }
};

// `base` is the bit position that the byte alignment counts from.
inline void write_pce(BitWriter& w, const Pce& p, size_t base) {
    w.w(p.tag, 4);
    w.w(p.object_type, 2);
    w.w(p.sfi, 4);
    w.w(p.front.size(), 4);
    w.w(p.side.size(), 4);
    w.w(p.back.size(), 4);
    w.w(p.lfe, 2);
    w.w(p.assoc, 3);
    w.w(p.coupling, 4);
    w.w(p.mono_mixdown ? 1 : 0, 1);
    if (p.mono_mixdown) w.w(*p.mono_mixdown, 4);
    w.w(p.stereo_mixdown ? 1 : 0, 1);
    if (p.stereo_mixdown) w.w(*p.stereo_mixdown, 4);
    w.w(p.matrix_mixdown ? 1 : 0, 1);
    if (p.matrix_mixdown) w.w(*p.matrix_mixdown, 3);
    unsigned n = 0;
    for (const auto* list : {&p.front, &p.side, &p.back})
        for (const bool pair : *list) {
            w.w(pair ? 1 : 0, 1);
            w.w(n++ & 15u, 4);
        }
    for (unsigned i = 0; i < p.lfe; ++i) w.w(i, 4);
    for (unsigned i = 0; i < p.assoc; ++i) w.w(i, 4);
    for (unsigned i = 0; i < p.coupling; ++i) {
        w.w(i & 1u, 1);
        w.w(i, 4);
    }
    w.align(base);
    if (p.comment.size() > 255) throw std::invalid_argument("aacb: PCE comment too long");
    w.w(p.comment.size(), 8);
    w.text(p.comment);
}

inline Pce pce_mono(unsigned sfi = 4) {
    Pce p;
    p.sfi = sfi;
    p.front = {false};
    return p;
}
inline Pce pce_stereo(unsigned sfi = 4) {
    Pce p;
    p.sfi = sfi;
    p.front = {true};
    return p;
}
// 5.1: a centre element and a front pair, a back pair, one LFE
inline Pce pce_51(unsigned sfi = 4) {
    Pce p;
    p.sfi = sfi;
    p.front = {false, true};
    p.back = {true};
    p.lfe = 1;
    return p;
}

// ---- tags (built the way the M2.3 tests build them)

enum class TagKind { Id3v2, Ape, Id3v1, Lyrics3v2, Lyrics3v1 };

struct TagSpec {
    TagKind kind = TagKind::Id3v2;
    int version = 0;          // ID3v2: 2, 3, 4 (0: 4); APE: 1000 or 2000 (0: 2000)
    size_t padding = 0;       // ID3v2: zero bytes of padding inside the tag size
    bool footer = false;      // ID3v2.4: the footer (10 bytes more); APEv2: the header (a tag with a header and a footer)
    size_t payload = 0;       // Lyrics3: the bytes of text
    std::string title = "Synthetic";

    static TagSpec id3v2(int version = 4, size_t padding = 0, bool footer = false) {
        TagSpec t;
        t.kind = TagKind::Id3v2;
        t.version = version;
        t.padding = padding;
        t.footer = footer;
        return t;
    }
    static TagSpec ape(int version = 2000, bool header = true) {
        TagSpec t;
        t.kind = TagKind::Ape;
        t.version = version;
        t.footer = header;
        return t;
    }
    static TagSpec id3v1() {
        TagSpec t;
        t.kind = TagKind::Id3v1;
        return t;
    }
    static TagSpec lyrics3v2(size_t payload = 50) {
        TagSpec t;
        t.kind = TagKind::Lyrics3v2;
        t.payload = payload;
        return t;
    }
    static TagSpec lyrics3v1(size_t payload = 50) {
        TagSpec t;
        t.kind = TagKind::Lyrics3v1;
        t.payload = payload;
        return t;
    }
};

inline Bytes build_tag(const TagSpec& t) {
    using namespace id3v2_builder;
    Bytes out;
    switch (t.kind) {
        case TagKind::Id3v2: {
            const int v = t.version ? t.version : 4;
            Bytes data{std::byte{0}};   // ISO-8859-1
            detail::append_text(data, t.title);
            Bytes body = v == 2 ? frame22("TT2", data) : frame("TIT2", data, 0, v);
            const bool footer = t.footer && v == 4;
            Bytes foot;
            if (footer) {   // "3DI", the version, the flags, the same synchsafe size as the header
                detail::append_text(foot, "3DI");
                foot.push_back(std::byte{4});
                foot.push_back(std::byte{0});
                foot.push_back(std::byte{0x10});
                put(foot, synchsafe(static_cast<uint32_t>(body.size() + (footer ? 0 : t.padding))));
            }
            out = tag_bytes(v, footer ? 0x10 : 0, body, footer ? 0 : t.padding, foot);
            break;
        }
        case TagKind::Ape: {
            const uint32_t ver = t.version ? static_cast<uint32_t>(t.version) : 2000u;
            Bytes item;   // one item: Title
            detail::put_le(item, t.title.size(), 4);
            detail::put_le(item, 0, 4);
            detail::append_text(item, "Title");
            item.push_back(std::byte{0});
            detail::append_text(item, t.title);
            const bool header = ver >= 2000 && t.footer;
            const auto block = [&](uint32_t flags) {
                Bytes b;
                detail::append_text(b, "APETAGEX");
                detail::put_le(b, ver, 4);
                detail::put_le(b, item.size() + 32, 4);   // the items and the footer, not the header
                detail::put_le(b, 1, 4);
                detail::put_le(b, flags, 4);
                detail::put_le(b, 0, 8);
                return b;
            };
            if (header) detail::append(out, block(0xA0000000u));   // has header, has footer, this is the header
            detail::append(out, item);
            detail::append(out, block(ver >= 2000 && header ? 0x80000000u : 0u));
            break;
        }
        case TagKind::Id3v1: {
            out.assign(128, std::byte{0});
            out[0] = std::byte{'T'};
            out[1] = std::byte{'A'};
            out[2] = std::byte{'G'};
            for (size_t i = 0; i < t.title.size() && i < 30; ++i) out[3 + i] = static_cast<std::byte>(t.title[i]);
            out[127] = std::byte{0xFF};   // genre: none
            break;
        }
        case TagKind::Lyrics3v2: {
            // LYRICSBEGIN, the fields, six digits that count "LYRICSBEGIN" and the fields, LYRICS200
            Bytes fields;
            detail::append_text(fields, "ETT");
            const std::string tl = std::to_string(t.payload);
            detail::append_text(fields, std::string(5 - tl.size(), '0') + tl);
            for (size_t i = 0; i < t.payload; ++i) fields.push_back(static_cast<std::byte>('x'));
            const std::string size = std::to_string(11 + fields.size());
            detail::append_text(out, "LYRICSBEGIN");
            detail::append(out, fields);
            detail::append_text(out, std::string(6 - size.size(), '0') + size);
            detail::append_text(out, "LYRICS200");
            break;
        }
        case TagKind::Lyrics3v1: {
            detail::append_text(out, "LYRICSBEGIN");
            for (size_t i = 0; i < t.payload; ++i) out.push_back(static_cast<std::byte>('x'));
            detail::append_text(out, "LYRICSEND");
            break;
        }
    }
    return out;
}

inline const char* tag_kind_name(TagKind k) {
    switch (k) {
        case TagKind::Id3v2: return "id3v2";
        case TagKind::Ape: return "ape";
        case TagKind::Id3v1: return "id3v1";
        case TagKind::Lyrics3v2:
        case TagKind::Lyrics3v1: return "lyrics3";
    }
    return "";
}

inline int tag_version_of(const TagSpec& t) {
    switch (t.kind) {
        case TagKind::Id3v2: return t.version ? t.version : 4;
        case TagKind::Ape: return t.version ? t.version : 2000;
        case TagKind::Lyrics3v2: return 2;
        case TagKind::Lyrics3v1: return 1;
        case TagKind::Id3v1: return 0;
    }
    return 0;
}

// ---- an ADTS stream

struct Stream {
    unsigned id = 0;                   // the ID bit: 1 = MPEG-2, 0 = MPEG-4
    unsigned profile = 1;              // 0..3 as written (the audio object type minus 1)
    unsigned sfi = 4;                  // 0..12 (13..15 are no frame, but can be written for negative tests)
    unsigned channel_config = 2;       // 0..7; with `pce` it is forced to 0
    bool crc = false;                  // protection_absent 0: the CRC fields are written
    bool private_bit = false;
    bool original = false;
    bool home = false;
    bool copyright_id = false;
    bool copyright_start = false;
    unsigned frames = 8;
    std::vector<unsigned> blocks = {1};          // raw data blocks per frame (1..4), used in a cycle
    std::vector<size_t> block_bytes = {100};     // payload bytes per raw data block (no header, no CRC), used in a cycle over all blocks
    bool vbr = false;                  // buffer fullness 0x7FF in every frame
    std::optional<unsigned> vbr_only_frame;      // buffer fullness 0x7FF in this one frame only
    unsigned fullness = 0x300;         // buffer fullness of the other frames (not 0x7FF)
    std::optional<Pce> pce;            // channel_config 0: the first raw data block of the first frame begins with the PCE (that frame has one block)
    bool pce_fit = true;               // false: the first block is cut to block_bytes[0] even when the PCE does not fit
    uint32_t seed = 1;
    std::optional<TagSpec> tag_before; // concatenation: a tag between the previous stream and this one (not for the first stream)
    std::vector<std::pair<unsigned, TagSpec>> inside;   // tags after this many frames of the stream (1 = after the first frame)
};

struct FrameInfo {
    uint64_t offset = 0;   // in the stream bytes
    uint64_t length = 0;
    unsigned blocks = 1;
};

inline Bytes build_stream(const Stream& s, std::vector<FrameInfo>& frames_out) {
    Bytes out;
    uint32_t block_counter = 0;
    for (unsigned i = 0; i < s.frames; ++i) {
        const bool pce_frame = i == 0 && s.pce.has_value();
        unsigned blocks = s.blocks[i % s.blocks.size()];
        if (pce_frame) blocks = 1;
        if (blocks < 1 || blocks > 4) throw std::invalid_argument("aacb: 1 to 4 raw data blocks per frame");
        std::vector<Bytes> data;
        for (unsigned j = 0; j < blocks; ++j) {
            const size_t n = s.block_bytes[block_counter % s.block_bytes.size()];
            Bytes d = detail::filler(s.seed * 7919u + block_counter, n);
            if (i == 0 && j == 0 && (s.pce || s.channel_config == 0)) {
                if (s.pce) {
                    BitWriter w;
                    w.w(5, 3);   // id_syn_ele 5: the program config element
                    write_pce(w, *s.pce, 0);
                    Bytes p = w.bytes();
                    if (!s.pce_fit) p.resize(n);
                    else if (p.size() < n) p.insert(p.end(), d.begin() + static_cast<std::ptrdiff_t>(p.size()), d.end());
                    d = p;
                } else if (!d.empty()) {
                    d[0] = std::byte{0};   // id_syn_ele 0 (a single channel element), no PCE
                }
            }
            data.push_back(d);
            ++block_counter;
        }
        Bytes body;
        if (s.crc) {
            if (blocks > 1) {
                uint32_t position = 0;   // from the start of the first raw data block, the CRC behind each block counted
                for (unsigned j = 0; j + 1 < blocks; ++j) {
                    position += static_cast<uint32_t>(data[j].size() + 2);
                    body.push_back(static_cast<std::byte>(position >> 8));
                    body.push_back(static_cast<std::byte>(position & 0xFF));
                }
            }
            detail::append(body, detail::filler(i + 5000u, 2));   // crc_check
        }
        for (unsigned j = 0; j < blocks; ++j) {
            detail::append(body, data[j]);
            if (s.crc && blocks > 1) detail::append(body, detail::filler(i * 4u + j + 9000u, 2));
        }
        Header h;
        h.id = s.id;
        h.protection_absent = s.crc ? 0 : 1;
        h.profile = s.profile;
        h.sfi = s.sfi;
        h.private_bit = s.private_bit;
        h.channel_config = (s.pce || s.channel_config == 0) ? 0 : s.channel_config;
        h.original = s.original;
        h.home = s.home;
        h.copyright_id = s.copyright_id;
        h.copyright_start = s.copyright_start;
        h.frame_length = static_cast<unsigned>(7 + body.size());
        if (7 + body.size() > kMaxFrameLength) throw std::length_error("aacb: frame longer than 8191 bytes");
        h.fullness = (s.vbr || (s.vbr_only_frame && *s.vbr_only_frame == i)) ? kVariableRate : s.fullness;
        h.blocks_minus_one = blocks - 1;
        FrameInfo fi;
        fi.offset = out.size();
        fi.length = h.frame_length;
        fi.blocks = blocks;
        frames_out.push_back(fi);
        detail::append(out, encode_header(h));
        detail::append(out, body);
    }
    return out;
}

// ---- an ADIF file

struct Adif {
    bool copyright_id_present = false;   // 72 bits of copyright id follow the flag
    bool original = false;
    bool home = false;
    bool vbr = false;                    // bitstream_type 1; the 20-bit buffer fullness is written for bitstream_type 0 only
    uint32_t bit_rate = 128000;          // 23 bits; 0 = unknown
    std::vector<Pce> pces = {pce_stereo()};   // 1..16
    uint32_t buffer_fullness = 0x12345;  // 20 bits
    size_t body_bytes = 2000;            // the raw data blocks (filler)
    uint32_t seed = 3;
};

inline Bytes build_adif_header(const Adif& a) {
    if (a.pces.empty() || a.pces.size() > 16) throw std::invalid_argument("aacb: 1 to 16 program config elements");
    BitWriter w;
    w.text("ADIF");
    w.w(a.copyright_id_present ? 1 : 0, 1);
    if (a.copyright_id_present)
        for (unsigned i = 0; i < 9; ++i) w.w('A' + i, 8);   // 72 bits
    w.w(a.original ? 1 : 0, 1);
    w.w(a.home ? 1 : 0, 1);
    w.w(a.vbr ? 1 : 0, 1);
    w.w(a.bit_rate, 23);
    w.w(a.pces.size() - 1, 4);
    for (const Pce& p : a.pces) {
        if (!a.vbr) w.w(a.buffer_fullness, 20);
        write_pce(w, p, 0);
    }
    return w.bytes();
}

// ---- a file

struct Params {
    std::vector<TagSpec> front;          // tags in front (ID3v2, APE with a header)
    size_t gap_zeros = 0;                // zero bytes between the tags and the first frame ...
    size_t gap_junk = 0;                 // ... and then bytes of junk (never 0xFF)
    std::vector<Stream> streams = {Stream{}};   // ADTS: concatenated
    std::optional<Adif> adif;            // an ADIF file instead of the streams
    std::vector<TagSpec> back;           // tags behind the audio, in file order
    std::optional<size_t> keep_last_frame;   // cut the last frame of the last stream to this many bytes (below 7: inside the header)
};

struct TagInfo {
    std::string kind;
    uint64_t offset = 0;
    uint64_t size = 0;
    int version = 0;
};

struct Expected {
    std::string container;               // "adts" or "adif"
    uint64_t file_size = 0;
    uint64_t frames = 0;                 // the frames of the stream (ADTS)
    uint64_t samples = 0;                // frames x blocks x 1024; 0 for ADIF
    uint32_t sample_rate = 0;
    uint32_t channels = 0;
    unsigned channel_config = 0;         // ADTS
    unsigned profile = 0;                // the audio object type: profile bits + 1
    std::string mpeg_version;            // "MPEG-2" or "MPEG-4"
    bool vbr = false;
    bool crc = false;                    // the first frame has a CRC
    uint64_t first_frame = 0;            // the first frame, or the ADIF magic
    uint64_t audio_end = 0;              // the start of the tags at the end (the file size without them)
    std::vector<TagInfo> tags_front, tags_back, id3v2_inside;
    std::vector<std::string> diagnostics;   // categories: junk, fixed_header_change, damaged, cut_frame, id3v2_inside, pce_missing, pce_multi_block, pce_truncated, adif_bitrate_zero
    // ADIF
    bool copyright_id = false;
    unsigned bitstream_type = 0;
    uint32_t adif_bit_rate = 0;
    unsigned pce_count = 0;
    uint64_t adif_header_size = 0;
    uint64_t body_size = 0;
};

struct Built {
    Bytes bytes;
    Expected e;
    std::vector<uint64_t> frame_offsets;   // absolute, of the frames that belong to the stream
    std::vector<uint64_t> frame_lengths;
};

namespace detail {
inline bool has(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v)
        if (x == s) return true;
    return false;
}
inline void note(std::vector<std::string>& v, const std::string& s) {
    if (!has(v, s)) v.push_back(s);
}
}  // namespace detail

inline Built build(const Params& p) {
    Built r;
    Expected& e = r.e;
    Bytes out;
    for (const TagSpec& t : p.front) {
        if (t.kind != TagKind::Id3v2 && !(t.kind == TagKind::Ape && tag_version_of(t) >= 2000 && t.footer))
            throw std::invalid_argument("aacb: only ID3v2 and APEv2 with a header can be in front");
        const Bytes b = build_tag(t);
        e.tags_front.push_back({tag_kind_name(t.kind), out.size(), b.size(), tag_version_of(t)});
        detail::append(out, b);
    }
    if (p.gap_zeros + p.gap_junk > 0) detail::note(e.diagnostics, "junk");
    out.insert(out.end(), p.gap_zeros, std::byte{0});
    detail::append(out, detail::filler(77, p.gap_junk));
    e.first_frame = out.size();

    if (p.adif) {
        const Adif& a = *p.adif;
        e.container = "adif";
        const Bytes head = build_adif_header(a);
        detail::append(out, head);
        detail::append(out, detail::filler(a.seed, a.body_bytes));
        const Pce& p0 = a.pces[0];
        e.copyright_id = a.copyright_id_present;
        e.bitstream_type = a.vbr ? 1 : 0;
        e.adif_bit_rate = a.bit_rate;
        e.pce_count = static_cast<unsigned>(a.pces.size());
        e.adif_header_size = head.size();
        e.body_size = a.body_bytes;
        e.profile = p0.object_type + 1;
        e.sample_rate = p0.sfi < kRates.size() ? kRates[p0.sfi] : 0;
        e.channels = p0.channels();
        e.mpeg_version = "MPEG-2";   // ADIF has no ID bit; the standard it is defined in
        e.vbr = a.vbr;
        if (a.bit_rate == 0) detail::note(e.diagnostics, "adif_bitrate_zero");
    } else {
        e.container = "adts";
        const Stream& s0 = p.streams.at(0);
        const auto fixed_of = [](const Stream& s) { return std::array<unsigned, 4>{s.id, s.profile, s.sfi, (s.pce || s.channel_config == 0) ? 0u : s.channel_config}; };
        const auto fixed0 = fixed_of(s0);
        bool last_matches = false;
        uint64_t last_frame_offset = 0, last_frame_length = 0;
        unsigned last_frame_blocks = 0;
        for (size_t si = 0; si < p.streams.size(); ++si) {
            const Stream& s = p.streams[si];
            if (si > 0 && s.tag_before) {
                const Bytes b = build_tag(*s.tag_before);
                if (s.tag_before->kind != TagKind::Id3v2) throw std::invalid_argument("aacb: only an ID3v2 tag can lie between two streams");
                e.id3v2_inside.push_back({"id3v2", out.size(), b.size(), tag_version_of(*s.tag_before)});
                detail::note(e.diagnostics, "id3v2_inside");
                detail::append(out, b);
            }
            std::vector<FrameInfo> frames;
            const Bytes data = build_stream(s, frames);
            const bool matches = fixed_of(s) == fixed0;
            if (!matches) {
                detail::note(e.diagnostics, "fixed_header_change");
                detail::note(e.diagnostics, "damaged");
            }
            // the stream's bytes, with the tags that lie inside it
            std::vector<std::pair<unsigned, TagSpec>> inside = s.inside;
            for (unsigned fi = 0; fi < frames.size(); ++fi) {
                const FrameInfo& f = frames[fi];
                const uint64_t abs = out.size();
                out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(f.offset), data.begin() + static_cast<std::ptrdiff_t>(f.offset + f.length));
                if (matches) {
                    r.frame_offsets.push_back(abs);
                    r.frame_lengths.push_back(f.length);
                    ++e.frames;
                    e.samples += static_cast<uint64_t>(f.blocks) * 1024;
                }
                if (si == p.streams.size() - 1 && fi + 1 == frames.size()) {
                    last_frame_offset = abs;
                    last_frame_length = f.length;
                    last_frame_blocks = f.blocks;
                }
                for (const auto& [after, tag] : inside) {
                    if (after != fi + 1) continue;
                    if (tag.kind != TagKind::Id3v2) throw std::invalid_argument("aacb: only an ID3v2 tag can lie between two frames");
                    const Bytes b = build_tag(tag);
                    e.id3v2_inside.push_back({"id3v2", out.size(), b.size(), tag_version_of(tag)});
                    detail::note(e.diagnostics, "id3v2_inside");
                    detail::append(out, b);
                }
            }
            last_matches = matches;
        }
        if (p.keep_last_frame) {
            const uint64_t keep = *p.keep_last_frame;
            if (keep >= last_frame_length) throw std::invalid_argument("aacb: keep_last_frame must cut");
            if (!p.streams.back().inside.empty() && p.streams.back().inside.back().first == p.streams.back().frames)
                throw std::invalid_argument("aacb: no tag behind a cut frame");
            out.resize(static_cast<size_t>(last_frame_offset + keep));
            if (last_matches) {
                --e.frames;
                e.samples -= static_cast<uint64_t>(last_frame_blocks) * 1024;
                r.frame_offsets.pop_back();
                r.frame_lengths.pop_back();
                detail::note(e.diagnostics, keep >= 7 ? "cut_frame" : "damaged");
            }
        }
        e.profile = s0.profile + 1;
        e.sample_rate = s0.sfi < kRates.size() ? kRates[s0.sfi] : 0;
        e.channel_config = (s0.pce || s0.channel_config == 0) ? 0 : s0.channel_config;
        e.mpeg_version = s0.id ? "MPEG-2" : "MPEG-4";
        e.crc = s0.crc;
        for (const Stream& s : p.streams)   // any counted frame with the buffer fullness 0x7FF
            if (fixed_of(s) == fixed0 && (s.vbr || (s.vbr_only_frame && *s.vbr_only_frame < s.frames))) e.vbr = true;
        if (e.channel_config == 7) e.channels = 8;
        else e.channels = e.channel_config;
        if (e.channel_config == 0) {
            if (s0.pce && s0.pce_fit) {
                e.channels = s0.pce->channels();
            } else if (s0.pce) {
                e.channels = 0;
                detail::note(e.diagnostics, "pce_truncated");
            } else {
                e.channels = 0;
                if (s0.blocks[0] > 1) detail::note(e.diagnostics, "pce_multi_block");
                else detail::note(e.diagnostics, "pce_missing");
            }
        }
    }
    // An ID3v1 tag is a tag only as the very last bytes of the file; one in front of another tag at the end is no tag, its bytes are audio (
    // M2.6e, docs/formats/ape.md; owner's decision D3 of M2.6h, 2026-10-25).  Everything up to and including such a tag is audio.
    size_t first_tag = 0;
    for (size_t i = 0; i + 1 < p.back.size(); ++i)
        if (p.back[i].kind == TagKind::Id3v1) first_tag = i + 1;
    for (size_t i = 0; i < first_tag; ++i) {
        const Bytes b = build_tag(p.back[i]);
        detail::append(out, b);
        if (e.container == "adif") e.body_size += b.size();
    }
    if (first_tag > 0 && e.container == "adts") detail::note(e.diagnostics, "damaged");   // the walk finds these bytes to be no frame
    e.audio_end = out.size();
    for (size_t i = first_tag; i < p.back.size(); ++i) {
        const TagSpec& t = p.back[i];
        const Bytes b = build_tag(t);
        e.tags_back.push_back({tag_kind_name(t.kind), out.size(), b.size(), tag_version_of(t)});
        detail::append(out, b);
    }
    r.bytes = std::move(out);
    e.file_size = r.bytes.size();
    return r;
}

// The example files of the tests and the export: the files for the reference, ffprobe and mutagen self-check
// (tests/test_aac_builder.cpp, tools/check/aac_builder_selftest.py).
inline void for_each_example(const std::function<void(const std::string&, const Params&)>& put) {
    const auto name2 = [](unsigned v) { return (v < 10 ? "0" : "") + std::to_string(v); };
    put("lc_44k_stereo", Params{});
    for (unsigned sfi = 0; sfi < 13; ++sfi) {
        Params p;
        p.streams[0].sfi = sfi;
        put("rate_index_" + name2(sfi) + "_" + std::to_string(kRates[sfi]), p);
    }
    for (unsigned cfg = 1; cfg <= 7; ++cfg) {
        Params p;
        p.streams[0].channel_config = cfg;
        put("channel_config_" + std::to_string(cfg), p);
    }
    for (unsigned profile = 0; profile < 4; ++profile) {
        Params p;
        p.streams[0].profile = profile;
        put("profile_" + std::to_string(profile), p);
    }
    for (unsigned id = 0; id < 2; ++id) {
        Params p;
        p.streams[0].id = id;
        put(id ? "id_mpeg2" : "id_mpeg4", p);
    }
    {
        Params p;
        p.streams[0].private_bit = p.streams[0].original = p.streams[0].home = p.streams[0].copyright_id = p.streams[0].copyright_start = true;
        put("flag_bits_set", p);
    }
    {
        Params p;
        p.streams[0].crc = true;
        put("crc_one_block", p);
    }
    for (unsigned b = 1; b <= 4; ++b) {
        Params p;
        p.streams[0].blocks = {b};
        put("blocks_" + std::to_string(b), p);
        p.streams[0].crc = true;
        put("blocks_" + std::to_string(b) + "_crc", p);
    }
    {
        Params p;
        p.streams[0].blocks = {1, 2, 3, 4, 1};
        p.streams[0].frames = 10;
        put("blocks_mixed", p);
    }
    {
        Params p;
        p.streams[0].blocks = {1, 2, 1, 4};
        p.streams[0].crc = true;
        p.streams[0].frames = 10;
        put("blocks_mixed_crc", p);
    }
    {
        Params p;
        p.streams[0].vbr = true;
        put("vbr_all_frames", p);
    }
    {
        Params p;
        p.streams[0].vbr_only_frame = 4;
        put("vbr_one_frame", p);
    }
    {
        Params p;
        p.streams[0].block_bytes = {60, 100, 150, 31, 400};
        p.streams[0].frames = 12;
        put("frame_lengths_varying", p);
    }
    {
        Params p;
        p.streams[0].block_bytes = {0};
        p.streams[0].frames = 6;
        put("frame_length_min_7", p);
    }
    {
        Params p;
        p.streams[0].block_bytes = {kMaxFrameLength - 7};
        p.streams[0].frames = 4;
        put("frame_length_max_8191", p);
    }
    {
        Params p;
        p.streams[0].channel_config = 0;
        p.streams[0].pce = pce_stereo();
        put("pce_stereo", p);
    }
    {
        Params p;
        p.streams[0].channel_config = 0;
        p.streams[0].sfi = 3;
        p.streams[0].pce = pce_51(3);
        put("pce_51_48k", p);
    }
    {
        Params p;
        p.streams[0].channel_config = 0;
        Pce pc = pce_51();
        pc.mono_mixdown = 3;
        pc.stereo_mixdown = 5;
        pc.matrix_mixdown = 5;
        pc.comment = "synthetic comment";
        pc.assoc = 2;
        pc.coupling = 3;
        p.streams[0].pce = pc;
        put("pce_51_mixdowns_comment_coupling", p);
    }
    {
        Params p;
        p.streams[0].channel_config = 0;
        p.streams[0].crc = true;
        p.streams[0].pce = pce_stereo();
        put("pce_stereo_crc", p);
    }
    {
        Params p;
        p.streams[0].channel_config = 0;
        Pce pc;   // 10 channels: three front elements (one single, two pairs), a side pair, a back pair, an LFE
        pc.front = {false, true, true};
        pc.side = {true};
        pc.back = {true};
        pc.lfe = 1;
        p.streams[0].pce = pc;
        put("pce_10_channels", p);
    }
    {
        Params p;
        p.streams[0].channel_config = 0;
        put("channel_config_0_no_pce", p);
    }
    {
        Params p;
        p.streams[0].channel_config = 0;
        p.streams[0].blocks = {2};
        put("channel_config_0_two_blocks", p);
    }
    {
        Params p;
        p.streams[0].channel_config = 0;
        p.streams[0].pce = pce_51();
        p.streams[0].pce_fit = false;
        p.streams[0].block_bytes = {4};
        put("pce_cut_by_the_frame", p);
    }
    // ADIF
    {
        Params p;
        p.adif = Adif{};
        put("adif_cbr", p);
    }
    {
        Params p;
        Adif a;
        a.vbr = true;
        a.bit_rate = 192000;
        p.adif = a;
        put("adif_vbr", p);
    }
    {
        Params p;
        Adif a;
        a.copyright_id_present = true;
        a.original = a.home = true;
        p.adif = a;
        put("adif_copyright_id", p);
    }
    {
        Params p;
        Adif a;
        a.bit_rate = 0;
        p.adif = a;
        put("adif_bit_rate_0", p);
    }
    {
        Params p;
        Adif a;
        a.pces = {pce_51(3), pce_stereo()};
        p.adif = a;
        put("adif_two_pce_cbr", p);
    }
    {
        Params p;
        Adif a;
        a.vbr = true;
        a.copyright_id_present = true;
        Pce pc = pce_51(7);
        pc.comment = "adif comment";
        pc.matrix_mixdown = 2;
        a.pces = {pc, pce_stereo(), pce_mono()};
        p.adif = a;
        put("adif_three_pce_vbr_copyright_comment", p);
    }
    {
        Params p;
        Adif a;
        a.pces = {pce_mono(11)};
        p.adif = a;
        p.front = {TagSpec::id3v2(3, 100)};
        p.back = {TagSpec::id3v1()};
        put("adif_id3v2_front_id3v1_back", p);
    }
    // tags in front
    for (const int v : {2, 3, 4}) {
        Params p;
        p.front = {TagSpec::id3v2(v)};
        put("id3v2_" + std::to_string(v) + "_front", p);
    }
    {
        Params p;
        p.front = {TagSpec::id3v2(3, 2048)};
        put("id3v2_3_front_padding_2048", p);
    }
    {
        Params p;
        p.front = {TagSpec::id3v2(4, 0, true)};
        put("id3v2_4_front_footer", p);
    }
    {
        Params p;
        p.front = {TagSpec::ape(2000, true)};
        put("ape_header_front", p);
    }
    {
        Params p;
        p.front = {TagSpec::id3v2(3, 30), TagSpec::id3v2(4)};
        put("two_id3v2_front", p);
    }
    {
        Params p;
        p.front = {TagSpec::id3v2(3), TagSpec::ape(2000, true)};
        put("id3v2_then_ape_front", p);
    }
    // tags behind
    {
        Params p;
        p.back = {TagSpec::ape(2000, true)};
        put("apev2_header_back", p);
    }
    {
        Params p;
        p.back = {TagSpec::ape(2000, false)};
        put("apev2_footer_only_back", p);
    }
    {
        Params p;
        p.back = {TagSpec::ape(1000, false)};
        put("apev1_back", p);
    }
    {
        Params p;
        p.back = {TagSpec::id3v1()};
        put("id3v1_back", p);
    }
    {
        Params p;
        p.back = {TagSpec::ape(2000, true), TagSpec::id3v1()};
        put("ape_id3v1_back", p);
    }
    {
        Params p;
        p.back = {TagSpec::lyrics3v2(), TagSpec::id3v1()};
        put("lyrics3v2_id3v1_back", p);
    }
    {
        Params p;
        p.back = {TagSpec::lyrics3v1(), TagSpec::id3v1()};
        put("lyrics3v1_id3v1_back", p);
    }
    {
        Params p;
        p.back = {TagSpec::ape(2000, true), TagSpec::lyrics3v2(), TagSpec::id3v1()};
        put("ape_lyrics3v2_id3v1_back", p);
    }
    {
        Params p;
        p.back = {TagSpec::id3v1(), TagSpec::ape(2000, true)};
        put("id3v1_then_ape_back", p);
    }
    {
        Params p;
        p.front = {TagSpec::id3v2(4, 64)};
        p.back = {TagSpec::ape(2000, true), TagSpec::id3v1()};
        put("id3v2_front_ape_id3v1_back", p);
    }
    // tags inside the stream
    {
        Params p;
        p.streams[0].inside = {{4, TagSpec::id3v2(3, 20)}};
        put("id3v2_inside_one", p);
    }
    {
        Params p;
        p.streams[0].inside = {{4, TagSpec::id3v2(4)}, {6, TagSpec::id3v2(2)}};
        put("id3v2_inside_two", p);
    }
    {
        // a tag after the second frame: no chain of three frames starts the file (the reference wants the chain at the first position, see the selftest)
        Params p;
        p.streams[0].inside = {{2, TagSpec::id3v2(4)}};
        put("id3v2_inside_after_second_frame", p);
    }
    {
        Params p;
        p.front = {TagSpec::id3v2(4)};
        p.streams.resize(2);
        p.streams[1].tag_before = TagSpec::id3v2(4);
        p.streams[1].seed = 9;
        put("concat_two_tagged_files_same_parameters", p);
    }
    // concatenations
    {
        Params p;
        p.streams.resize(2);
        p.streams[1].seed = 9;
        put("concat_same_parameters", p);
    }
    {
        Params p;
        p.streams.resize(2);
        p.streams[1].sfi = 3;
        p.streams[1].seed = 9;
        put("concat_other_rate", p);
    }
    {
        Params p;
        p.streams.resize(2);
        p.streams[1].channel_config = 1;
        p.streams[1].seed = 9;
        put("concat_other_channels", p);
    }
    {
        Params p;
        p.streams.resize(2);
        p.streams[1].profile = 0;
        p.streams[1].seed = 9;
        put("concat_other_profile", p);
    }
    {
        Params p;
        p.streams.resize(2);
        p.streams[1].crc = true;
        p.streams[1].private_bit = true;
        p.streams[1].seed = 9;
        put("concat_other_crc_and_private_bit_same_stream", p);
    }
    {
        Params p;
        p.streams.resize(3);
        p.streams[1].sfi = 8;
        p.streams[1].channel_config = 1;
        p.streams[1].seed = 9;
        p.streams[2].seed = 11;
        p.streams[2].frames = 5;
        put("concat_a_b_a_resync", p);
    }
    // junk, padding, cut
    {
        Params p;
        p.front = {TagSpec::id3v2(3)};
        p.gap_zeros = 300;
        put("zeros_between_tag_and_first_frame", p);
    }
    {
        Params p;
        p.gap_junk = 120;
        put("junk_before_first_frame", p);
    }
    {
        Params p;
        p.front = {TagSpec::id3v2(4)};
        p.gap_zeros = 40;
        p.gap_junk = 77;
        put("zeros_and_junk_after_tag", p);
    }
    {
        Params p;
        p.keep_last_frame = 40;
        put("cut_last_frame", p);
    }
    {
        Params p;
        p.keep_last_frame = 7;
        put("cut_last_frame_header_only", p);
    }
    {
        Params p;
        p.keep_last_frame = 4;
        put("cut_inside_last_header", p);
    }
    {
        Params p;
        p.keep_last_frame = 40;
        p.back = {TagSpec::id3v1()};
        put("cut_last_frame_id3v1_behind", p);
    }
    {
        // the file of the ABI callers (Task 5): 20 frames of 1,024 samples, 44,100 Hz stereo LC, an ID3v2.4 tag in front
        Params p;
        p.front = {TagSpec::id3v2(4)};
        p.streams[0].frames = 20;
        put("abi_caller", p);
    }
}

}  // namespace testsupport::aacb
