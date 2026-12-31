// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic MP4-family files (ISO base media, QuickTime, 3GP) for the tests.  Every layout here is written from the digest of the free
// sources, docs/formats/mp4-sources.md (QTFF, MP4RA, 3GPP TS 26.244/26.245, ETSI TS 102 366 Annex F, the Opus and FLAC encapsulation documents,
// the ALAC cookie description; where only ISO states a layout, the de facto layout of the digest), never from src/.  The builder is checked
// against FFmpeg's ffprobe/ffmpeg and mutagen through tools/check/mp4_reference.py --selftest, so that "a valid file" is not defined by the
// library alone (lesson L10).
//
// Layers: byte primitives and boxes; the movie structure (headers, handler, data information, sample tables, edits, sample groups); sample entries
// and codec configurations (ISO and QuickTime v0/v1/v2, esds with an AudioSpecificConfig writer, dac3/dec3, dOps, dfLa, the ALAC cookie); metadata
// (iTunes ilst, QuickTime mdta, user data, 3GPP asset boxes, ID32, chpl, chapter tracks); fragments (mvex, moof/traf/tfhd/tfdt/trun, sidx, mfra);
// and file_of(), which lays a MovieSpec out and returns the bytes AND a manifest of what the file contains (properties, sample ranges in sample
// order, tags, pictures, chapters) that the tests and the selftest compare against.

#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/mpeg_builder.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace testsupport::mp4b {

using Bytes = std::vector<std::byte>;

// ---------------------------------------------------------------------------------------------------------------------------------------
// Byte primitives
// ---------------------------------------------------------------------------------------------------------------------------------------

inline void be(Bytes& b, uint64_t v, int n) {
    for (int i = n - 1; i >= 0; --i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline Bytes u8(uint64_t v) {
    Bytes b;
    be(b, v, 1);
    return b;
}
inline Bytes u16(uint64_t v) {
    Bytes b;
    be(b, v, 2);
    return b;
}
inline Bytes u24(uint64_t v) {
    Bytes b;
    be(b, v, 3);
    return b;
}
inline Bytes u32(uint64_t v) {
    Bytes b;
    be(b, v, 4);
    return b;
}
inline Bytes u64(uint64_t v) {
    Bytes b;
    be(b, v, 8);
    return b;
}
inline Bytes text(std::string_view s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}
inline Bytes cstr(std::string_view s) {   // NUL terminated
    Bytes b = text(s);
    b.push_back(std::byte{0});
    return b;
}
inline Bytes zeros(size_t n) { return Bytes(n, std::byte{0}); }
inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }
inline Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes all;
    for (const Bytes& p : parts) append(all, p);
    return all;
}
inline Bytes cat(const std::vector<Bytes>& parts) {
    Bytes all;
    for (const Bytes& p : parts) append(all, p);
    return all;
}
inline Bytes bytes_of(std::initializer_list<int> v) {
    Bytes r;
    for (int x : v) r.push_back(static_cast<std::byte>(x));
    return r;
}
inline std::string hex_of(const Bytes& b) {
    std::string s;
    char buf[4];
    for (std::byte x : b) {
        std::snprintf(buf, sizeof buf, "%02X", std::to_integer<unsigned>(x));
        s += buf;
    }
    return s;
}
inline std::string md5_hex(const Bytes& b) {
    const auto d = testsupport::flacb::md5(b);
    std::string s;
    char buf[4];
    for (uint8_t x : d) {
        std::snprintf(buf, sizeof buf, "%02x", x);
        s += buf;
    }
    return s;
}
// A text that starts with the byte 0xA9 (the (c) of the QuickTime user data and iTunes item names): cc("nam") = "(c)nam".
inline std::string cc(std::string_view three) { return std::string("\xA9") + std::string(three); }

// ---------------------------------------------------------------------------------------------------------------------------------------
// Boxes (digest 1)
// ---------------------------------------------------------------------------------------------------------------------------------------

inline uint32_t fourcc(std::string_view t) {
    if (t.size() != 4) throw std::invalid_argument("a box type has four bytes");
    uint32_t v = 0;
    for (char c : t) v = (v << 8) | static_cast<unsigned char>(c);
    return v;
}
// size u32 (header + payload), type, payload.
inline Bytes box(std::string_view type, const Bytes& payload = {}) {
    if (type.size() != 4) throw std::invalid_argument("a box type has four bytes");
    // the whole size at once: a vector that grows here gets a false -Warray-bounds from gcc 13 on ARM64 and gcc 15 on x64
    Bytes b(8 + payload.size());
    const Bytes size = u32(b.size()), name = text(type);
    std::copy(size.begin(), size.end(), b.begin());
    std::copy(name.begin(), name.end(), b.begin() + 4);
    std::copy(payload.begin(), payload.end(), b.begin() + 8);
    return b;
}
// A box whose type is a number (the index of an mdta item, the terminator atom of type 0).
inline Bytes box_n(uint32_t type, const Bytes& payload = {}) {
    Bytes b = u32(8 + payload.size());
    append(b, u32(type));
    append(b, payload);
    return b;
}
// version u8 + flags u24 first.
inline Bytes full_box(std::string_view type, unsigned version, uint32_t flags, const Bytes& payload = {}) {
    Bytes p = u8(version);
    append(p, u24(flags));
    append(p, payload);
    return box(type, p);
}
// size 1, the type, then the u64 size of the whole box (16 header bytes).
inline Bytes large_box(std::string_view type, const Bytes& payload) {
    Bytes b = u32(1);
    append(b, text(type));
    append(b, u64(16 + payload.size()));
    append(b, payload);
    return b;
}
// size 0: the box extends to the end of the file (only legal at the top level).
inline Bytes box_to_end(std::string_view type, const Bytes& payload) {
    Bytes b = u32(0);
    append(b, text(type));
    append(b, payload);
    return b;
}
// The terminator atom of the sound sample description extensions: size 8, type 0.
inline Bytes terminator_atom() { return box_n(0); }

// The packed ISO 639-2/T language of mdhd and the 3GPP boxes: three 5-bit letters (letter - 0x60), MSB first ('jpn' = 0x2A0E).
inline uint16_t pack_language(std::string_view code) {
    if (code.size() != 3) throw std::invalid_argument("a language code has three letters");
    return static_cast<uint16_t>(((code[0] - 0x60) << 10) | ((code[1] - 0x60) << 5) | (code[2] - 0x60));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Parts: bytes together with what they promise a reader to find (so the manifest follows the bytes through every container)
// ---------------------------------------------------------------------------------------------------------------------------------------

struct Tag {
    std::string kind;    // "ilst", "mdta", "udta", "3gpp", "id32"
    std::string key;     // ilst: the 4CC (UTF-8, "(c)" as U+00A9) or ----:mean:name; mdta: the key; udta/3gpp: the box type; id32: the frame ID
    std::string value;   // canonical text (numbers in decimal, trkn/disk as n/total, binary as hex:)
    std::string lang;    // udta/3gpp/id32: "eng", "mac:5" (Macintosh language code) or "" when the item has none
    bool ffprobe = true;   // false: ffprobe is known not to show this item (a documented convention or limit of the tool, see the call site)
    bool mutagen = true;   // false: the same for mutagen
};
struct Pic {
    std::string kind, key;   // "ilst"/"covr", "mdta"/"com.apple.quicktime.artwork", "3gpp"/"thmb"
    int type = 0;            // the data type (13 JPEG, 14 PNG, 27 BMP, 0 implicit); 3gpp thmb: -1
    size_t size = 0;
    std::string md5;
};
struct Chap {
    uint64_t start_ms = 0;
    std::string title;
};
struct Part {
    Bytes bytes;
    std::vector<Tag> tags;
    std::vector<Pic> pics;
    std::vector<Chap> chapters;
    std::string chapter_source;   // "chpl" or "track"
};
inline Part raw(const Bytes& b) { return Part{b, {}, {}, {}, {}}; }
inline Part join(std::initializer_list<Part> parts) {
    Part r;
    for (const Part& p : parts) {
        append(r.bytes, p.bytes);
        r.tags.insert(r.tags.end(), p.tags.begin(), p.tags.end());
        r.pics.insert(r.pics.end(), p.pics.begin(), p.pics.end());
        r.chapters.insert(r.chapters.end(), p.chapters.begin(), p.chapters.end());
        if (!p.chapter_source.empty()) r.chapter_source = p.chapter_source;
    }
    return r;
}
inline Part join(const std::vector<Part>& parts) {
    Part r;
    for (const Part& p : parts) r = join({r, p});
    return r;
}
// Marks every tag of the part as one that ffprobe and/or mutagen do not show (the reason belongs at the call site).
inline Part& for_tools(Part& p, bool ffprobe, bool mutagen) {
    for (Tag& t : p.tags) {
        t.ffprobe = ffprobe;
        t.mutagen = mutagen;
    }
    return p;
}
// The bytes of `inner` inside a box; what it promises stays.
inline Part in_box(std::string_view type, const Part& inner) {
    Part r = inner;
    r.bytes = box(type, inner.bytes);
    return r;
}
inline Part in_full_box(std::string_view type, unsigned version, uint32_t flags, const Part& inner) {
    Part r = inner;
    r.bytes = full_box(type, version, flags, inner.bytes);
    return r;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The movie structure (digest 3)
// ---------------------------------------------------------------------------------------------------------------------------------------

inline Bytes ftyp(std::string_view major, uint32_t minor, const std::vector<std::string>& compatible) {
    Bytes p = text(major);
    append(p, u32(minor));
    for (const std::string& c : compatible) append(p, text(c));
    return box("ftyp", p);
}
inline Bytes styp(std::string_view major, uint32_t minor, const std::vector<std::string>& compatible) {
    Bytes b = ftyp(major, minor, compatible);
    b[4] = std::byte{'s'};
    b[5] = std::byte{'t'};
    b[6] = std::byte{'y'};
    b[7] = std::byte{'p'};
    return b;
}

inline Bytes matrix_identity() {   // a b u / c d v / x y w: 16.16 except u v w (2.30)
    return cat({u32(0x00010000), u32(0), u32(0), u32(0), u32(0x00010000), u32(0), u32(0), u32(0), u32(0x40000000)});
}

// v0: u32 times and duration; v1: u64 (digest 3.1).
inline Bytes mvhd(unsigned version, uint32_t timescale, uint64_t duration, uint32_t next_track_id) {
    Bytes p;
    if (version == 0) {
        append(p, u32(0));
        append(p, u32(0));
        append(p, u32(timescale));
        append(p, u32(duration));
    } else {
        append(p, u64(0));
        append(p, u64(0));
        append(p, u32(timescale));
        append(p, u64(duration));
    }
    append(p, u32(0x00010000));   // preferred rate 1.0
    append(p, u16(0x0100));       // preferred volume 1.0
    append(p, zeros(10));
    append(p, matrix_identity());
    append(p, zeros(24));   // preview time/duration, poster time, selection time/duration, current time
    append(p, u32(next_track_id));
    return full_box("mvhd", version, 0, p);
}

inline Bytes tkhd(unsigned version, uint32_t flags, uint32_t track_id, uint64_t duration, unsigned volume_8_8 = 0x0100, uint32_t width_16_16 = 0,
                  uint32_t height_16_16 = 0) {
    Bytes p;
    if (version == 0) {
        append(p, u32(0));
        append(p, u32(0));
        append(p, u32(track_id));
        append(p, u32(0));
        append(p, u32(duration));
    } else {
        append(p, u64(0));
        append(p, u64(0));
        append(p, u32(track_id));
        append(p, u32(0));
        append(p, u64(duration));
    }
    append(p, zeros(8));
    append(p, u16(0));   // layer
    append(p, u16(0));   // alternate group
    append(p, u16(volume_8_8));
    append(p, u16(0));
    append(p, matrix_identity());
    append(p, u32(width_16_16));
    append(p, u32(height_16_16));
    return full_box("tkhd", version, flags, p);
}

inline Bytes mdhd(unsigned version, uint32_t timescale, uint64_t duration, uint16_t language) {
    Bytes p;
    if (version == 0) {
        append(p, u32(0));
        append(p, u32(0));
        append(p, u32(timescale));
        append(p, u32(duration));
    } else {
        append(p, u64(0));
        append(p, u64(0));
        append(p, u32(timescale));
        append(p, u64(duration));
    }
    append(p, u16(language));
    append(p, u16(0));   // quality / pre_defined
    return full_box("mdhd", version, 0, p);
}

// The ISO handler: pre_defined u32, handler_type, three reserved u32, a NUL terminated UTF-8 name.
inline Bytes hdlr_iso(std::string_view handler, std::string_view name = "") {
    Bytes p = u32(0);
    append(p, text(handler));
    append(p, zeros(12));
    append(p, cstr(name));
    return full_box("hdlr", 0, 0, p);
}
// The QuickTime handler: component type ('mhlr' or 'dhlr'), subtype, manufacturer, flags, flags mask, a counted (Pascal) name.
inline Bytes hdlr_qt(std::string_view handler, std::string_view name = "", std::string_view component_type = "mhlr") {
    Bytes p = text(component_type);
    append(p, text(handler));
    append(p, zeros(12));
    append(p, u8(name.size()));
    append(p, text(name));
    return full_box("hdlr", 0, 0, p);
}
// The handler of a `meta` box (the ISO shape in practice, digest 6.2): mdir (iTunes, manufacturer 'appl'), mdta, ID32.
inline Bytes hdlr_meta(std::string_view handler, bool apple = false) {
    Bytes p = u32(0);
    append(p, text(handler));
    append(p, apple ? text("appl") : zeros(4));
    append(p, zeros(8));
    append(p, cstr(""));
    return full_box("hdlr", 0, 0, p);
}

inline Bytes smhd() { return full_box("smhd", 0, 0, cat({u16(0), u16(0)})); }
inline Bytes vmhd() { return full_box("vmhd", 0, 1, cat({u16(0), zeros(6)})); }
inline Bytes nmhd() { return full_box("nmhd", 0, 0); }

// dinf/dref with one entry: a self reference (flag 1, no payload) or an external URL (flag 0).
inline Bytes dinf(bool self = true, std::string_view url = "") {
    Bytes entry = self ? full_box("url ", 0, 1) : full_box("url ", 0, 0, cstr(url));
    return box("dinf", full_box("dref", 0, 0, cat({u32(1), entry})));
}

// ---- sample tables (digest 3.6)

inline Bytes stsd(const std::vector<Bytes>& entries) {
    Bytes p = u32(entries.size());
    for (const Bytes& e : entries) append(p, e);
    return full_box("stsd", 0, 0, p);
}
inline Bytes stts(const std::vector<std::pair<uint32_t, uint32_t>>& runs) {   // {sample_count, sample_delta}
    Bytes p = u32(runs.size());
    for (auto [n, d] : runs) {
        append(p, u32(n));
        append(p, u32(d));
    }
    return full_box("stts", 0, 0, p);
}
struct StscEntry {
    uint32_t first_chunk = 1, samples_per_chunk = 1, description = 1;
};
inline Bytes stsc(const std::vector<StscEntry>& entries) {
    Bytes p = u32(entries.size());
    for (const StscEntry& e : entries) {
        append(p, u32(e.first_chunk));
        append(p, u32(e.samples_per_chunk));
        append(p, u32(e.description));
    }
    return full_box("stsc", 0, 0, p);
}
inline Bytes stsz_table(const std::vector<uint32_t>& sizes) {
    Bytes p = cat({u32(0), u32(sizes.size())});
    for (uint32_t s : sizes) append(p, u32(s));
    return full_box("stsz", 0, 0, p);
}
inline Bytes stsz_constant(uint32_t size, uint32_t count) { return full_box("stsz", 0, 0, cat({u32(size), u32(count)})); }
// reserved u24, field_size u8 (4, 8 or 16), sample_count u32, the sizes packed MSB first (4 bit: two per byte, the high nibble first, padded).
inline Bytes stz2(unsigned field_size, const std::vector<uint32_t>& sizes) {
    if (field_size != 4 && field_size != 8 && field_size != 16) throw std::invalid_argument("stz2 field size");
    Bytes p = cat({u24(0), u8(field_size), u32(sizes.size())});
    if (field_size == 4) {
        for (size_t i = 0; i < sizes.size(); i += 2) {
            const unsigned hi = sizes[i] & 0xF, lo = i + 1 < sizes.size() ? (sizes[i + 1] & 0xF) : 0;
            p.push_back(static_cast<std::byte>((hi << 4) | lo));
        }
    } else {
        for (uint32_t s : sizes) be(p, s, field_size / 8);
    }
    return full_box("stz2", 0, 0, p);
}
inline Bytes stco(const std::vector<uint64_t>& offsets) {
    Bytes p = u32(offsets.size());
    for (uint64_t o : offsets) append(p, u32(o));
    return full_box("stco", 0, 0, p);
}
inline Bytes co64(const std::vector<uint64_t>& offsets) {
    Bytes p = u32(offsets.size());
    for (uint64_t o : offsets) append(p, u64(o));
    return full_box("co64", 0, 0, p);
}

// ---- edit lists and encoder delay (digest 3.7, 5)

struct Edit {
    uint64_t segment_duration = 0;   // movie timescale
    int64_t media_time = 0;          // media timescale; -1 = empty edit
    int32_t rate = 0x00010000;       // 16.16
};
inline Bytes elst(unsigned version, const std::vector<Edit>& edits) {
    Bytes p = u32(edits.size());
    for (const Edit& e : edits) {
        if (version == 0) {
            append(p, u32(e.segment_duration));
            append(p, u32(static_cast<uint32_t>(e.media_time)));
        } else {
            append(p, u64(e.segment_duration));
            append(p, u64(static_cast<uint64_t>(e.media_time)));
        }
        append(p, u32(static_cast<uint32_t>(e.rate)));
    }
    return full_box("elst", version, 0, p);
}
// QTFF Appendix G: version 1, grouping type 'roll', default length 2, one entry with the roll distance (s16, -1 typical for AAC).  26 bytes.
inline Bytes sgpd_roll(int16_t roll_distance = -1) {
    return full_box("sgpd", 1, 0, cat({text("roll"), u32(2), u32(1), u16(static_cast<uint16_t>(roll_distance))}));
}
// Version 0, 'roll', one entry {sample_count, group_description_index}.  QTFF's example gives the size 22; its own field list (and the ISO box)
// give 28: the builder writes the 28 bytes of the field list, see the digest questions.
inline Bytes sbgp_roll(uint32_t sample_count, uint32_t group_description_index = 1) {
    return full_box("sbgp", 0, 0, cat({text("roll"), u32(1), u32(sample_count), u32(group_description_index)}));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Sample entries and codec configurations (digest 4)
// ---------------------------------------------------------------------------------------------------------------------------------------

// The 16.16 sample rate of an entry: the rate shifted, saturated at 65535 (the integer part has 16 bits).
inline uint32_t rate_16_16(uint32_t hz) { return std::min<uint32_t>(hz, 65535) << 16; }

// ISO AudioSampleEntry / QuickTime sound description version 0: 36 bytes, then the child boxes.
inline Bytes audio_entry(std::string_view format, unsigned channels, unsigned bits, uint32_t rate_field, const Bytes& children = {}, unsigned data_ref = 1) {
    Bytes p = cat({zeros(6), u16(data_ref), u16(0), u16(0), u32(0), u16(channels), u16(bits), u16(0), u16(0), u32(rate_field)});
    append(p, children);
    return box(format, p);
}
// QuickTime sound description version 1 (digest 4.1): 16 more bytes; compression ID -2 = one compressed frame per sample.
inline Bytes qt_audio_entry_v1(std::string_view format, unsigned channels, unsigned bits, int compression_id, uint32_t rate_field, uint32_t samples_per_packet,
                               uint32_t bytes_per_packet, uint32_t bytes_per_frame, uint32_t bytes_per_sample, const Bytes& children = {}) {
    Bytes p = cat({zeros(6), u16(1), u16(1), u16(0), u32(0), u16(channels), u16(bits), u16(static_cast<uint16_t>(compression_id)), u16(0), u32(rate_field),
                   u32(samples_per_packet), u32(bytes_per_packet), u32(bytes_per_frame), u32(bytes_per_sample)});
    append(p, children);
    return box(format, p);
}
// QuickTime sound description version 2 (digest 4.1; 72 bytes unextended): a float64 rate, the channel count and the lpcm flags.
inline Bytes qt_audio_entry_v2(std::string_view format, double rate, unsigned channels, unsigned bits_per_channel, uint32_t format_flags,
                               uint32_t bytes_per_packet, uint32_t frames_per_packet, const Bytes& children = {}) {
    uint64_t rate_bits;
    std::memcpy(&rate_bits, &rate, 8);
    Bytes p = cat({zeros(6), u16(1), u16(2), u16(0), u32(0), u16(3), u16(16), u16(0xFFFE), u16(0), u32(0x00010000), u32(72), u64(rate_bits), u32(channels),
                   u32(0x7F000000), u32(bits_per_channel), u32(format_flags), u32(bytes_per_packet), u32(frames_per_packet)});
    append(p, children);
    return box(format, p);
}
// The QuickTime extension atoms.
inline Bytes frma(std::string_view format) { return box("frma", text(format)); }
inline Bytes wave(const std::vector<Bytes>& children, bool with_terminator = true) {
    Bytes p = cat(children);
    if (with_terminator) append(p, terminator_atom());
    return box("wave", p);
}
// The audio channel layout atom: a full atom, then Core Audio's AudioChannelLayout (tag, bitmap, number of descriptions); no descriptions here.
inline Bytes chan(uint32_t layout_tag, uint32_t bitmap = 0) { return full_box("chan", 0, 0, cat({u32(layout_tag), u32(bitmap), u32(0)})); }

// ---- the expandable length and the esds descriptors (digest 4.2)

// 7 bits per byte, the most significant first, bit 7 set on every byte but the last; `at_least` pads with 0x80 bytes (the 4-byte form 80 80 80 nn).
inline Bytes expandable_length(uint32_t value, unsigned at_least = 1) {
    if (value > 0x0FFFFFFF) throw std::invalid_argument("expandable length above 28 bits");
    unsigned n = 1;
    while (n < 4 && (value >> (7 * n)) != 0) ++n;
    n = std::max(n, at_least);
    Bytes b;
    for (unsigned i = n; i-- > 0;) b.push_back(static_cast<std::byte>(((value >> (7 * i)) & 0x7F) | (i != 0 ? 0x80 : 0)));
    return b;
}
inline Bytes descriptor(uint8_t tag, const Bytes& body, unsigned length_bytes = 1) {
    Bytes b = u8(tag);
    append(b, expandable_length(static_cast<uint32_t>(body.size()), length_bytes));
    append(b, body);
    return b;
}

struct EsdsSpec {
    unsigned es_id = 0;
    unsigned oti = 0x40;
    unsigned stream_type = 5;
    uint32_t buffer_size = 0;
    uint32_t max_bitrate = 0, avg_bitrate = 0;
    std::optional<Bytes> decoder_specific_info;   // the AudioSpecificConfig
    unsigned length_bytes = 1;                    // 4: the form 80 80 80 nn that FFmpeg writes
    std::optional<unsigned> depends_on_es_id, ocr_es_id;
    std::optional<std::string> url;
    bool sl_config = true;
    unsigned priority = 0;
};
inline Bytes esds(const EsdsSpec& s) {
    Bytes dcd = cat({u8(s.oti), u8((s.stream_type << 2) | 1), u24(s.buffer_size), u32(s.max_bitrate), u32(s.avg_bitrate)});
    if (s.decoder_specific_info) append(dcd, descriptor(0x05, *s.decoder_specific_info, s.length_bytes));
    Bytes es = cat({u16(s.es_id), u8((s.depends_on_es_id ? 0x80 : 0) | (s.url ? 0x40 : 0) | (s.ocr_es_id ? 0x20 : 0) | (s.priority & 0x1F))});
    if (s.depends_on_es_id) append(es, u16(*s.depends_on_es_id));
    if (s.url) {
        append(es, u8(s.url->size()));
        append(es, text(*s.url));
    }
    if (s.ocr_es_id) append(es, u16(*s.ocr_es_id));
    append(es, descriptor(0x04, dcd, s.length_bytes));
    if (s.sl_config) append(es, descriptor(0x06, u8(2), s.length_bytes));
    return full_box("esds", 0, 0, descriptor(0x03, es, s.length_bytes));
}

// ---- the AudioSpecificConfig (digest 4.2; MSB first)

class Bits {
public:
    void put(uint64_t value, unsigned n) {
        for (unsigned i = n; i-- > 0;) put_bit(static_cast<unsigned>((value >> i) & 1u));
    }
    size_t bit_count() const { return out_.size() * 8 + used_; }
    Bytes bytes() const {   // the last byte padded with zero bits
        Bytes r = out_;
        if (used_ != 0) r.push_back(static_cast<std::byte>(cur_ << (8 - used_)));
        return r;
    }
    void align() {
        while (used_ != 0) put_bit(0);
    }

private:
    void put_bit(unsigned bit) {
        cur_ = (cur_ << 1) | (bit & 1u);
        if (++used_ == 8) {
            out_.push_back(static_cast<std::byte>(cur_));
            cur_ = 0;
            used_ = 0;
        }
    }
    Bytes out_;
    unsigned cur_ = 0, used_ = 0;
};

inline const std::array<uint32_t, 13>& asc_rates() {
    static const std::array<uint32_t, 13> r = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    return r;
}
// The index of a rate in the table, or 15 (explicit) when it is not there.
inline unsigned asc_rate_index(uint32_t hz) {
    const auto& r = asc_rates();
    for (unsigned i = 0; i < r.size(); ++i)
        if (r[i] == hz) return i;
    return 15;
}

// program_config_element() of ISO 14496-3 (the layout is that of mutagen.aac.ProgramConfigElement, which the selftest reads it with).
struct Pce {
    unsigned instance_tag = 0, object_type = 1;   // object type = AOT - 1
    unsigned rate_index = 4;
    std::vector<std::pair<bool, unsigned>> front, side, back;   // {is_cpe, tag}
    std::vector<unsigned> lfe, assoc;
    std::vector<std::pair<bool, unsigned>> coupling;            // {is_independently_switched, tag}
    std::optional<unsigned> mono_mixdown, stereo_mixdown;
    std::optional<std::pair<unsigned, bool>> matrix_mixdown;    // {idx, pseudo surround}
    std::string comment;
    unsigned channels() const {
        unsigned n = 0;
        for (auto [cpe, t] : front) n += cpe ? 2 : 1;
        for (auto [cpe, t] : side) n += cpe ? 2 : 1;
        for (auto [cpe, t] : back) n += cpe ? 2 : 1;
        return n + static_cast<unsigned>(lfe.size());
    }
};
inline void put_pce(Bits& w, const Pce& p) {
    w.put(p.instance_tag, 4);
    w.put(p.object_type, 2);
    w.put(p.rate_index, 4);
    w.put(p.front.size(), 4);
    w.put(p.side.size(), 4);
    w.put(p.back.size(), 4);
    w.put(p.lfe.size(), 2);
    w.put(p.assoc.size(), 3);
    w.put(p.coupling.size(), 4);
    w.put(p.mono_mixdown ? 1 : 0, 1);
    if (p.mono_mixdown) w.put(*p.mono_mixdown, 4);
    w.put(p.stereo_mixdown ? 1 : 0, 1);
    if (p.stereo_mixdown) w.put(*p.stereo_mixdown, 4);
    w.put(p.matrix_mixdown ? 1 : 0, 1);
    if (p.matrix_mixdown) {
        w.put(p.matrix_mixdown->first, 2);
        w.put(p.matrix_mixdown->second ? 1 : 0, 1);
    }
    for (auto [cpe, t] : p.front) {
        w.put(cpe ? 1 : 0, 1);
        w.put(t, 4);
    }
    for (auto [cpe, t] : p.side) {
        w.put(cpe ? 1 : 0, 1);
        w.put(t, 4);
    }
    for (auto [cpe, t] : p.back) {
        w.put(cpe ? 1 : 0, 1);
        w.put(t, 4);
    }
    for (unsigned t : p.lfe) w.put(t, 4);
    for (unsigned t : p.assoc) w.put(t, 4);
    for (auto [sw, t] : p.coupling) {
        w.put(sw ? 1 : 0, 1);
        w.put(t, 4);
    }
    w.align();   // byte_alignment(): relative to the start of the AudioSpecificConfig, which is byte aligned
    w.put(p.comment.size(), 8);
    for (char c : p.comment) w.put(static_cast<unsigned char>(c), 8);
}

enum class AscSignalling {
    None,           // no SBR/PS signalling
    Hierarchical,   // explicit: the outer object type is 5 (SBR) or 29 (PS), the core object type follows the extension rate
    Backward,       // implicit, backward compatible: sync extension 0x2B7 after the core configuration
};
struct Asc {
    unsigned aot = 2;                   // the core codec's audioObjectType (the final one in the hierarchical form)
    uint32_t rate = 44100;              // the core sampling frequency
    unsigned channel_config = 2;
    bool force_explicit_rate = false;   // write index 15 + 24 bits even if the rate is in the table
    bool force_aot_escape = false;      // write 31 + (aot - 32) even for aot < 32 is not possible; escapes are used when aot >= 32 only
    AscSignalling signalling = AscSignalling::None;
    bool sbr = false, ps = false;
    uint32_t ext_rate = 0;              // the SBR (output) rate
    bool ext_rate_explicit = false;
    bool frame_length_flag = false;     // 960 (or 480/ 512 for LD) samples per frame
    bool depends_on_core = false;
    unsigned core_coder_delay = 0;
    bool extension_flag = false;
    unsigned ep_config = 0;             // for the error resilient object types
    std::optional<Pce> pce = std::nullopt;   // used with channel_config 0
    unsigned layer_nr = 0;              // aot 6 and 20
    unsigned ext_aot_backward = 5;      // the extension audio object type of the backward form (5, or 22)
    unsigned ext_channel_config = 0;    // extensionChannelConfiguration when the hierarchical core is aot 22, or the backward ext aot is 22
};
inline void put_aot(Bits& w, unsigned aot) {
    if (aot < 31) {
        w.put(aot, 5);
    } else {
        w.put(31, 5);
        w.put(aot - 32, 6);
    }
}
inline void put_rate(Bits& w, uint32_t hz, bool force_explicit = false) {
    const unsigned idx = force_explicit ? 15 : asc_rate_index(hz);
    w.put(idx, 4);
    if (idx == 15) w.put(hz, 24);
}
inline bool aot_has_ga(unsigned aot) {
    switch (aot) {
        case 1: case 2: case 3: case 4: case 6: case 7: case 17: case 19: case 20: case 21: case 22: case 23: return true;
        default: return false;
    }
}
inline bool aot_has_ep_config(unsigned aot) {
    switch (aot) {
        case 17: case 19: case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 27: case 39: return true;
        default: return false;
    }
}
inline Bytes asc(const Asc& a) {
    Bits w;
    const bool hier = a.signalling == AscSignalling::Hierarchical;
    if (hier) {
        put_aot(w, a.ps ? 29 : 5);
    } else {
        put_aot(w, a.aot);
    }
    put_rate(w, a.rate, a.force_explicit_rate);
    w.put(a.channel_config, 4);
    if (hier) {
        put_rate(w, a.ext_rate, a.ext_rate_explicit);
        put_aot(w, a.aot);
        if (a.aot == 22) w.put(a.ext_channel_config, 4);
    }
    if (aot_has_ga(a.aot)) {   // GASpecificConfig
        w.put(a.frame_length_flag ? 1 : 0, 1);
        w.put(a.depends_on_core ? 1 : 0, 1);
        if (a.depends_on_core) w.put(a.core_coder_delay, 14);
        w.put(a.extension_flag ? 1 : 0, 1);
        if (a.channel_config == 0) {
            if (!a.pce) throw std::invalid_argument("channel configuration 0 needs a program config element");
            put_pce(w, *a.pce);
        }
        if (a.aot == 6 || a.aot == 20) w.put(a.layer_nr, 3);
        if (a.extension_flag) {
            if (a.aot == 22) {
                w.put(0, 5);    // numOfSubFrame
                w.put(0, 11);   // layer_length
            }
            if (a.aot == 17 || a.aot == 19 || a.aot == 20 || a.aot == 23) w.put(0, 3);   // the three resilience flags
            w.put(0, 1);   // extensionFlag3
        }
    }
    if (aot_has_ep_config(a.aot)) w.put(a.ep_config, 2);
    if (a.signalling == AscSignalling::Backward) {
        w.put(0x2B7, 11);
        put_aot(w, a.ext_aot_backward);
        if (a.ext_aot_backward == 5) {
            w.put(a.sbr ? 1 : 0, 1);
            if (a.sbr) {
                put_rate(w, a.ext_rate, a.ext_rate_explicit);
                if (a.ps) {
                    w.put(0x548, 11);
                    w.put(1, 1);
                }
            }
        } else if (a.ext_aot_backward == 22) {
            w.put(a.sbr ? 1 : 0, 1);
            if (a.sbr) {
                put_rate(w, a.ext_rate, a.ext_rate_explicit);
                w.put(a.ext_channel_config, 4);
            }
        }
    }
    return w.bytes();
}

// ---- AC-3, E-AC-3, Opus, FLAC, ALAC configurations

// dac3: a plain box, 24 bits: fscod(2) bsid(5) bsmod(3) acmod(3) lfeon(1) bit_rate_code(5) reserved(5) (ETSI TS 102 366 F.4).
struct Dac3 {
    unsigned fscod = 0, bsid = 8, bsmod = 0, acmod = 7, lfeon = 1, bit_rate_code = 14;
};
inline Bytes dac3(const Dac3& d) {
    Bits w;
    w.put(d.fscod, 2);
    w.put(d.bsid, 5);
    w.put(d.bsmod, 3);
    w.put(d.acmod, 3);
    w.put(d.lfeon, 1);
    w.put(d.bit_rate_code, 5);
    w.put(0, 5);
    return box("dac3", w.bytes());
}
// dec3: data_rate(13) num_ind_sub(3, the count minus one), then per independent substream fscod(2) bsid(5) reserved(1) asvc(1) bsmod(3) acmod(3)
// lfeon(1) reserved(3) num_dep_sub(4) and chan_loc(9) when num_dep_sub > 0 else reserved(1).
struct Dec3Sub {
    unsigned fscod = 0, bsid = 16, asvc = 0, bsmod = 0, acmod = 7, lfeon = 1, num_dep_sub = 0, chan_loc = 0;
};
inline Bytes dec3(unsigned data_rate_kbps, const std::vector<Dec3Sub>& subs) {
    Bits w;
    w.put(data_rate_kbps, 13);
    w.put(subs.size() - 1, 3);
    for (const Dec3Sub& s : subs) {
        w.put(s.fscod, 2);
        w.put(s.bsid, 5);
        w.put(0, 1);
        w.put(s.asvc, 1);
        w.put(s.bsmod, 3);
        w.put(s.acmod, 3);
        w.put(s.lfeon, 1);
        w.put(0, 3);
        w.put(s.num_dep_sub, 4);
        if (s.num_dep_sub > 0)
            w.put(s.chan_loc, 9);
        else
            w.put(0, 1);
    }
    return box("dec3", w.bytes());
}
// The start of an AC-3 syncframe (ETSI TS 102 366 4.3, 4.4): syncword 0x0B77, crc1, fscod, frmsizecod, bsid, bsmod, acmod, the optional mix levels,
// lfeon; the rest of the `size` bytes is zero (the audio blocks do not decode, the header does), so that a reader of the frame and the dac3 agree.
inline Bytes ac3_syncframe(const Dac3& d, size_t size = 96);
// The start of an E-AC-3 syncframe (Annex E): syncword, strmtyp 0, substreamid 0, frmsiz (16-bit words - 1), fscod, numblkscod 3 (six blocks), acmod,
// lfeon, bsid; the rest zero.
inline Bytes eac3_syncframe(unsigned fscod, unsigned acmod, unsigned lfeon, unsigned bsid, size_t size = 96);

// dOps: a plain box, ALL BIG ENDIAN: Version(0) OutputChannelCount PreSkip(u16) InputSampleRate(u32) OutputGain(s16, Q7.8) ChannelMappingFamily, and for
// family != 0 StreamCount CoupledCount ChannelMapping[OutputChannelCount] (Opus encapsulation 4.3.2).
struct Dops {
    unsigned version = 0, channels = 2, pre_skip = 312;
    uint32_t input_rate = 48000;
    int16_t gain = 0;
    unsigned family = 0, stream_count = 0, coupled_count = 0;
    std::vector<unsigned> mapping;
};
inline Bytes dops(const Dops& d) {
    Bytes p = cat({u8(d.version), u8(d.channels), u16(d.pre_skip), u32(d.input_rate), u16(static_cast<uint16_t>(d.gain)), u8(d.family)});
    if (d.family != 0) {
        append(p, u8(d.stream_count));
        append(p, u8(d.coupled_count));
        for (unsigned m : d.mapping) append(p, u8(m));
    }
    return box("dOps", p);
}
// dfLa: a FULL box (version 0), the FLAC metadata blocks to the end; the first block is STREAMINFO (FLAC encapsulation 3.3).
inline Bytes dfla(const std::vector<testsupport::flacb::Block>& blocks) {
    Bytes p;
    for (size_t i = 0; i < blocks.size(); ++i) append(p, testsupport::flacb::block_bytes(blocks[i], i + 1 == blocks.size()));
    return full_box("dfLa", 0, 0, p);
}
inline Bytes ac3_syncframe(const Dac3& d, size_t size) {
    Bits w;
    w.put(0x0B77, 16);
    w.put(0, 16);   // crc1
    w.put(d.fscod, 2);
    w.put(d.bit_rate_code * 2, 6);   // frmsizecod: 2n and 2n+1 share the bit rate
    w.put(d.bsid, 5);
    w.put(d.bsmod, 3);
    w.put(d.acmod, 3);
    if ((d.acmod & 1) && d.acmod != 1) w.put(0, 2);   // cmixlev
    if (d.acmod & 4) w.put(0, 2);                     // surmixlev
    if (d.acmod == 2) w.put(0, 2);                    // dsurmod
    w.put(d.lfeon, 1);
    Bytes b = w.bytes();
    if (b.size() < size) b.resize(size, std::byte{0});
    return b;
}
inline Bytes eac3_syncframe(unsigned fscod, unsigned acmod, unsigned lfeon, unsigned bsid, size_t size) {
    Bits w;
    w.put(0x0B77, 16);
    w.put(0, 2);                  // strmtyp: independent
    w.put(0, 3);                  // substreamid
    w.put(size / 2 - 1, 11);      // frmsiz
    w.put(fscod, 2);
    w.put(3, 2);                  // numblkscod: six blocks
    w.put(acmod, 3);
    w.put(lfeon, 1);
    w.put(bsid, 5);
    Bytes b = w.bytes();
    if (b.size() < size) b.resize(size, std::byte{0});
    return b;
}
// The ALAC magic cookie (ALACSpecificConfig, 24 bytes, big endian).
struct AlacCookie {
    uint32_t frame_length = 4096;
    unsigned compatible_version = 0, bit_depth = 16, pb = 40, mb = 10, kb = 14, channels = 2, max_run = 255;
    uint32_t max_frame_bytes = 0, avg_bit_rate = 0, sample_rate = 44100;
};
inline Bytes alac_cookie(const AlacCookie& c) {
    return cat({u32(c.frame_length), u8(c.compatible_version), u8(c.bit_depth), u8(c.pb), u8(c.mb), u8(c.kb), u8(c.channels), u16(c.max_run),
                u32(c.max_frame_bytes), u32(c.avg_bit_rate), u32(c.sample_rate)});
}
// The `alac` box: a full box holding the cookie (36 bytes), plus the 24-byte channel layout info (60 bytes) when a layout tag is given.
inline Bytes alac_box(const AlacCookie& c, std::optional<uint32_t> layout_tag = {}) {
    Bytes p = alac_cookie(c);
    if (layout_tag) append(p, cat({u32(24), text("chan"), u32(0), u32(*layout_tag), u32(0), u32(0)}));
    return full_box("alac", 0, 0, p);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Codec frames
// ---------------------------------------------------------------------------------------------------------------------------------------

// Silent AAC-LC frames, made ONCE by FFmpeg 8.1 (libavcodec's native aac encoder) and stored as constants (the first packet of each stream carries
// the encoder's DSE with the version string and is left out; the steady-state packets are these):
//   ffmpeg -f lavfi -i anullsrc=r=44100:cl=stereo -t 0.1 -c:a aac -f adts st.aac   ->  6 bytes per frame (ADTS headers stripped)
//   ffmpeg -f lavfi -i anullsrc=r=44100:cl=mono   -t 0.1 -c:a aac -f adts mono.aac ->  4 bytes per frame (ADTS headers stripped)
// The frames do not depend on the sampling rate.
inline Bytes aac_silent_stereo() { return bytes_of({0x21, 0x10, 0x04, 0x60, 0x8C, 0x1C}); }
inline Bytes aac_silent_mono() { return bytes_of({0x01, 0x18, 0x20, 0x07}); }

// One ALAC frame of uncompressed (escape) form: tag(3) element instance(4) unused(12) partial-frame(1) bytes-shifted(2) escape(1) [sample count(32)]
// the samples (bit depth bits each, interleaved), the end tag 7 (3 bits), byte aligned.  Mono = SCE (tag 0), stereo = CPE (tag 1).  The frame
// description is that of the open-source ALAC decoder (Apple, Apache licence); the cookie document of the digest describes only the cookie.
inline Bytes alac_escape_frame(const std::vector<std::vector<int32_t>>& channels, size_t from, size_t count, unsigned bit_depth, uint32_t frame_length) {
    if (channels.size() != 1 && channels.size() != 2) throw std::invalid_argument("escape frames: mono or stereo");
    Bits w;
    w.put(channels.size() == 1 ? 0 : 1, 3);
    w.put(0, 4);
    w.put(0, 12);
    const bool partial = count != frame_length;
    w.put(partial ? 1 : 0, 1);
    w.put(0, 2);
    w.put(1, 1);   // escape: uncompressed
    if (partial) w.put(count, 32);
    for (size_t i = 0; i < count; ++i)
        for (const auto& ch : channels) w.put(static_cast<uint64_t>(static_cast<int64_t>(ch[from + i])) & ((1ull << bit_depth) - 1), bit_depth);
    w.put(7, 3);
    return w.bytes();
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Metadata (digest 6)
// ---------------------------------------------------------------------------------------------------------------------------------------

// "(c)nam" as the UTF-8 text the manifest uses: U+00A9 is C2 A9.
inline std::string key_text(const std::string& fourcc_with_a9) {
    std::string out;
    for (char c : fourcc_with_a9) {
        if (static_cast<unsigned char>(c) == 0xA9) out += "\xC2\xA9";
        else out += c;
    }
    return out;
}

// ---- iTunes ilst (digest 6.4, 6.5)

// size, 'data', version 0 + flags = the type code, the locale (u32), the value.
inline Bytes data_atom(uint32_t type, const Bytes& value, uint32_t locale = 0) { return box("data", cat({u32(type & 0xFFFFFF), u32(locale), value})); }

// An item of `ilst` with several data atoms, and the tags it promises (one per value).
inline Part ilst_item(std::string_view type4, const std::vector<Bytes>& datas, const std::vector<Tag>& tags = {}, const std::vector<Pic>& pics = {}) {
    Part p;
    p.bytes = box(type4, cat(datas));
    p.tags = tags;
    p.pics = pics;
    return p;
}
inline Tag ilst_tag(const std::string& fourcc_text, const std::string& value) { return Tag{"ilst", key_text(fourcc_text), value, ""}; }

// The data types other than 1 (UTF-8) are read by neither ffprobe nor mutagen as text.
inline Part text_item(const std::string& type4, const std::string& utf8, uint32_t data_type = 1) {
    Part p = ilst_item(type4, {data_atom(data_type, text(utf8))}, {ilst_tag(type4, utf8)});
    if (data_type != 1) for_tools(p, false, false);
    return p;
}
inline Part text_item_multi(const std::string& type4, const std::vector<std::string>& values) {
    std::vector<Bytes> datas;
    std::vector<Tag> tags;
    for (const std::string& v : values) {
        datas.push_back(data_atom(1, text(v)));
        tags.push_back(ilst_tag(type4, v));
    }
    return ilst_item(type4, datas, tags);
}
inline Part text_item_utf16(const std::string& type4, const std::u16string& s, const std::string& utf8_expected, uint32_t data_type = 2) {
    Bytes v;
    for (char16_t c : s) append(v, u16(c));
    Part p = ilst_item(type4, {data_atom(data_type, v)}, {ilst_tag(type4, utf8_expected)});
    return for_tools(p, false, false);   // neither FFmpeg nor mutagen decodes UTF-16 items
}
// Type 0 (implicit): the item's own definition fixes the type; text keys are then UTF-8.
inline Part text_item_untyped(const std::string& type4, const std::string& utf8) { return ilst_item(type4, {data_atom(0, text(utf8))}, {ilst_tag(type4, utf8)}); }
// trkn: type 0 (implicit), 8 bytes: u16 0, u16 track, u16 total, u16 0.
inline Part trkn(unsigned track, unsigned total) {
    return ilst_item("trkn", {data_atom(0, cat({u16(0), u16(track), u16(total), u16(0)}))}, {ilst_tag("trkn", std::to_string(track) + "/" + std::to_string(total))});
}
// disk: type 0, 6 bytes (u16 0, u16 disc, u16 total), or 8 with two trailing zero bytes.
inline Part disk(unsigned disc, unsigned total, bool eight_bytes = false) {
    Bytes v = cat({u16(0), u16(disc), u16(total)});
    if (eight_bytes) append(v, u16(0));
    return ilst_item("disk", {data_atom(0, v)}, {ilst_tag("disk", std::to_string(disc) + "/" + std::to_string(total))});
}
// gnre: type 0, 2 bytes: the ID3v1 genre index + 1.
inline Part gnre(unsigned index_plus_one) { return ilst_item("gnre", {data_atom(0, u16(index_plus_one))}, {ilst_tag("gnre", std::to_string(index_plus_one))}); }
// A big endian integer of `width` bytes in a data atom of type 21 (signed) or 22 (unsigned).
inline Part int_item(const std::string& type4, int64_t value, unsigned width, uint32_t data_type = 21) {
    Bytes v;
    be(v, static_cast<uint64_t>(value), static_cast<int>(width));
    return ilst_item(type4, {data_atom(data_type, v)}, {ilst_tag(type4, std::to_string(value))});
}
// The sized integer types 65-67 and 74-78, fixed width.
inline Part sized_int_item(const std::string& type4, int64_t value, uint32_t data_type) {
    unsigned width = 1;
    switch (data_type) {
        case 65: case 75: width = 1; break;
        case 66: case 76: width = 2; break;
        case 67: case 77: width = 4; break;
        case 74: case 78: width = 8; break;
        default: throw std::invalid_argument("not a sized integer type");
    }
    Bytes v;
    be(v, static_cast<uint64_t>(value), static_cast<int>(width));
    return ilst_item(type4, {data_atom(data_type, v)}, {ilst_tag(type4, std::to_string(value))});
}
inline Part float32_item(const std::string& type4, float value, const std::string& expected) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    return ilst_item(type4, {data_atom(23, u32(bits))}, {ilst_tag(type4, expected)});
}
inline Part float64_item(const std::string& type4, double value, const std::string& expected) {
    uint64_t bits;
    std::memcpy(&bits, &value, 8);
    return ilst_item(type4, {data_atom(24, u64(bits))}, {ilst_tag(type4, expected)});
}
// An item of a type the reader does not interpret: its bytes, as hex in the manifest.
inline Part binary_item(const std::string& type4, uint32_t data_type, const Bytes& v) {
    return ilst_item(type4, {data_atom(data_type, v)}, {ilst_tag(type4, "hex:" + hex_of(v))});
}
// covr: one data atom per image; type 13 JPEG, 14 PNG, 27 BMP (0 or others occur).
struct Image {
    uint32_t type = 14;
    Bytes data;
};
inline Part covr(const std::vector<Image>& images) {
    std::vector<Bytes> datas;
    std::vector<Pic> pics;
    for (const Image& i : images) {
        datas.push_back(data_atom(i.type, i.data));
        pics.push_back(Pic{"ilst", "covr", static_cast<int>(i.type), i.data.size(), md5_hex(i.data)});
    }
    return ilst_item("covr", datas, {}, pics);
}
// ---- freeform: mean, name, data ----
inline Bytes mean_atom(std::string_view s) { return full_box("mean", 0, 0, text(s)); }
inline Bytes name_atom(std::string_view s) { return full_box("name", 0, 0, text(s)); }
inline Part freeform(const std::string& mean, const std::string& name, const std::vector<Bytes>& datas, const std::vector<std::string>& values) {
    Part p;
    p.bytes = box("----", cat({mean_atom(mean), name_atom(name), cat(datas)}));
    for (const std::string& v : values) p.tags.push_back(Tag{"ilst", "----:" + mean + ":" + name, v, ""});
    return p;
}
inline Part freeform_text(const std::string& mean, const std::string& name, const std::string& value) {
    return freeform(mean, name, {data_atom(1, text(value))}, {value});
}

inline Part ilst(const std::vector<Part>& items) { return in_box("ilst", join(items)); }

// `meta` as an ISO full box (version/flags first) with the iTunes handler, the items and optional free padding.
inline Part itunes_meta(const std::vector<Part>& items, size_t padding = 0, bool iso_form = true) {
    Part inner = join({raw(hdlr_meta("mdir", true)), ilst(items)});
    if (padding != 0) inner = join({inner, raw(box("free", zeros(padding)))});
    return iso_form ? in_full_box("meta", 0, 0, inner) : in_box("meta", inner);
}

// ---- QuickTime mdta metadata (digest 6.3): `meta` WITHOUT version/flags, hdlr 'mdta', keys, ilst typed by key index

struct MdtaKey {
    std::string ns = "mdta";   // 'mdta', 'udta', ...
    std::string value;
};
inline Bytes keys_atom(const std::vector<MdtaKey>& keys) {
    Bytes p = u32(keys.size());
    for (const MdtaKey& k : keys) {
        append(p, u32(8 + k.value.size()));
        append(p, text(k.ns));
        append(p, text(k.value));
    }
    return full_box("keys", 0, 0, p);
}
// An item of the mdta ilst: its type is the 1-based index of its key.
inline Part mdta_item(uint32_t index, const std::string& key, const std::vector<Bytes>& datas, const std::vector<std::string>& values) {
    Part p;
    p.bytes = box_n(index, cat(datas));
    for (const std::string& v : values) p.tags.push_back(Tag{"mdta", key_text(key), v, ""});
    return p;
}
inline Part mdta_text(uint32_t index, const std::string& key, const std::string& value) { return mdta_item(index, key, {data_atom(1, text(value))}, {value}); }
inline Part mdta_artwork(uint32_t index, const Image& image) {
    Part p;
    p.bytes = box_n(index, data_atom(image.type, image.data));
    p.pics.push_back(Pic{"mdta", "com.apple.quicktime.artwork", static_cast<int>(image.type), image.data.size(), md5_hex(image.data)});
    return p;
}
inline Part mdta_meta(const std::vector<MdtaKey>& keys, const std::vector<Part>& items, bool iso_form = false) {
    Part inner = join({raw(hdlr_meta("mdta")), raw(keys_atom(keys)), ilst(items)});
    return iso_form ? in_full_box("meta", 0, 0, inner) : in_box("meta", inner);
}

// ---- QuickTime user data text items (digest 6.1): u16 size (the length of the text alone, QTFF and FFmpeg), u16 language, the text; several strings = translations

struct QtString {
    uint16_t language = 0x55C4;   // packed 'und'; < 0x400 and 0x7FFF are Macintosh language codes
    Bytes text;
    std::string utf8;             // what a reader must find
    std::string lang_label;       // "eng", "mac:5", ...
};
inline QtString qt_string_iso(std::string_view lang, const std::string& utf8) { return QtString{pack_language(lang), text(utf8), utf8, std::string(lang)}; }
inline QtString qt_string_utf16(std::string_view lang, const std::u16string& s, const std::string& utf8) {
    Bytes b = u16(0xFEFF);
    for (char16_t c : s) append(b, u16(c));
    return QtString{pack_language(lang), b, utf8, std::string(lang)};
}
inline QtString qt_string_mac(uint16_t mac_language, const Bytes& mac_roman_bytes, const std::string& utf8) {
    return QtString{mac_language, mac_roman_bytes, utf8, mac_language == 0x7FFF ? "mac:unspecified" : "mac:" + std::to_string(mac_language)};
}
inline Part qt_text_item(const std::string& type4, const std::vector<QtString>& strings) {
    Part p;
    Bytes body;
    for (const QtString& s : strings) {
        append(body, u16(s.text.size()));
        append(body, u16(s.language));
        append(body, s.text);
        p.tags.push_back(Tag{"udta", key_text(type4), s.utf8, s.lang_label});
    }
    p.bytes = box(type4, body);
    return p;
}
inline Part udta(const std::vector<Part>& children) { return in_box("udta", join(children)); }

// ---- 3GPP asset boxes (digest 6.6): full boxes; language = pad(1) + packed ISO code; strings NUL terminated UTF-8 or UTF-16 with a BOM

inline Bytes asset_string_bytes(const std::string& utf8) { return cstr(utf8); }
inline Bytes asset_string_utf16(const std::u16string& s) {
    Bytes b = u16(0xFEFF);
    for (char16_t c : s) append(b, u16(c));
    append(b, u16(0));
    return b;
}
inline Part asset_text(const std::string& type4, std::string_view lang, const std::string& utf8, bool utf16 = false, const std::u16string& s16 = u"") {
    Part p;
    p.bytes = full_box(type4, 0, 0, cat({u16(pack_language(lang)), utf16 ? asset_string_utf16(s16) : asset_string_bytes(utf8)}));
    p.tags.push_back(Tag{"3gpp", type4, utf8, std::string(lang)});
    return p;
}
// albm: language, AlbumTitle, then the optional track number (u8).
inline Part asset_albm(std::string_view lang, const std::string& title, std::optional<unsigned> track) {
    Part p;
    Bytes body = cat({u16(pack_language(lang)), cstr(title)});
    if (track) append(body, u8(*track));
    p.bytes = full_box("albm", 0, 0, body);
    p.tags.push_back(Tag{"3gpp", "albm", title, std::string(lang)});
    if (track) p.tags.push_back(Tag{"3gpp", "albm.track", std::to_string(*track), std::string(lang)});
    return p;
}
inline Part asset_yrrc(unsigned year) {
    Part p;
    p.bytes = full_box("yrrc", 0, 0, u16(year));
    p.tags.push_back(Tag{"3gpp", "yrrc", std::to_string(year), ""});
    return p;
}
// urat: 3 pad bytes + the star rating u8 (0 = none, else 10..50).
inline Part asset_urat(unsigned rating) {
    Part p;
    p.bytes = full_box("urat", 0, 0, cat({zeros(3), u8(rating)}));
    p.tags.push_back(Tag{"3gpp", "urat", std::to_string(rating), ""});
    return p;
}
inline Part asset_kywd(std::string_view lang, const std::vector<std::string>& keywords) {
    Part p;
    Bytes body = cat({u16(pack_language(lang)), u8(keywords.size())});
    for (const std::string& k : keywords) {
        append(body, u8(k.size() + 1));
        append(body, cstr(k));
        p.tags.push_back(Tag{"3gpp", "kywd", k, std::string(lang)});
    }
    p.bytes = full_box("kywd", 0, 0, body);
    return p;
}
// loci: language, Name, Role u8, Longitude/Latitude/Altitude as s32 16.16, Astronomical_body, Additional_notes (3GPP TS 26.244 8.2).
inline Part asset_loci(std::string_view lang, const std::string& name, unsigned role, int32_t longitude_16_16, int32_t latitude_16_16, int32_t altitude_16_16,
                       const std::string& body, const std::string& notes) {
    Part p;
    p.bytes = full_box("loci", 0, 0,
                       cat({u16(pack_language(lang)), cstr(name), u8(role), u32(static_cast<uint32_t>(longitude_16_16)), u32(static_cast<uint32_t>(latitude_16_16)),
                            u32(static_cast<uint32_t>(altitude_16_16)), cstr(body), cstr(notes)}));
    p.tags.push_back(Tag{"3gpp", "loci", name, std::string(lang)});
    return p;
}
inline Part asset_thmb(const Bytes& jpeg) {
    Part p;
    p.bytes = full_box("thmb", 0, 0, cat({text("jpeg"), jpeg}));
    p.pics.push_back(Pic{"3gpp", "thmb", -1, jpeg.size(), md5_hex(jpeg)});
    return p;
}
inline Part asset_rtng(std::string_view entity, std::string_view criteria, std::string_view lang, const std::string& info) {
    Part p;
    p.bytes = full_box("rtng", 0, 0, cat({text(entity), text(criteria), u16(pack_language(lang)), cstr(info)}));
    p.tags.push_back(Tag{"3gpp", "rtng", info, std::string(lang)});
    return p;
}
inline Part asset_clsf(std::string_view entity, unsigned table, std::string_view lang, const std::string& info) {
    Part p;
    p.bytes = full_box("clsf", 0, 0, cat({text(entity), u16(table), u16(pack_language(lang)), cstr(info)}));
    p.tags.push_back(Tag{"3gpp", "clsf", info, std::string(lang)});
    return p;
}

// ---- ID32 (digest 6.7): `meta` (ISO full box) with handler ID32 and ID32 boxes: full box, pad+language, a complete ID3v2 tag without a footer

inline Part id32_box(std::string_view lang, const Bytes& id3v2_tag, const std::vector<Tag>& frames) {
    Part p;
    p.bytes = full_box("ID32", 0, 0, cat({u16(pack_language(lang)), id3v2_tag}));
    for (Tag t : frames) {
        t.kind = "id32";
        t.lang = std::string(lang);
        p.tags.push_back(t);
    }
    return p;
}
inline Part id32_meta(const std::vector<Part>& id32_boxes) { return in_full_box("meta", 0, 0, join({raw(hdlr_meta("ID32")), join(id32_boxes)})); }
// A small ID3v2.3 tag with text frames {id, text}.
inline Bytes id3v2_text_tag(const std::vector<std::pair<std::string, std::string>>& frames) {
    Bytes body;
    for (const auto& [id, t] : frames) {
        Bytes data = id3v2_builder::b({0});   // ISO-8859-1
        id3v2_builder::put(data, id3v2_builder::text(t));
        id3v2_builder::put(body, id3v2_builder::frame(id, data, 0, 3));
    }
    return id3v2_builder::tag_bytes(3, 0, body);
}

// ---- chapters (digest 7)

// Nero chpl: version, flags, 4 reserved bytes when the version is not 0 (FFmpeg and the writers use version 1), a u8 count, then
// {u64 start in 100 ns, u8 length, UTF-8 title}.
inline Part chpl(unsigned version, const std::vector<Chap>& chapters, bool reserved_even_for_v0 = false) {
    Bytes body;
    if (version != 0 || reserved_even_for_v0) append(body, u32(0));
    append(body, u8(chapters.size()));
    for (const Chap& c : chapters) {
        append(body, u64(c.start_ms * 10000));
        append(body, u8(c.title.size()));
        append(body, text(c.title));
    }
    Part p;
    p.bytes = full_box("chpl", version, 0, body);
    p.chapters = chapters;
    p.chapter_source = "chpl";
    return p;
}
// A text sample: u16 length (bytes, without the length word), the text (UTF-16 with a BOM, else UTF-8), optional modifier boxes.
inline Bytes text_sample(const std::string& utf8) {
    Bytes b = u16(utf8.size());
    append(b, text(utf8));
    return b;
}
inline Bytes text_sample_utf16(const std::u16string& s) {
    Bytes body = u16(0xFEFF);
    for (char16_t c : s) append(body, u16(c));
    Bytes b = u16(body.size());
    append(b, body);
    return b;
}
// The 3GPP timed text sample entry (3GPP TS 26.245 5.16): display flags, justification, background colour, BoxRecord, StyleRecord, a `ftab`.
inline Bytes tx3g_entry() {
    Bytes ftab = box("ftab", cat({u16(1), u16(1), u8(5), text("Serif")}));
    return box("tx3g", cat({zeros(6), u16(1), u32(0), u8(1), u8(0xFF), u32(0), u16(0), u16(0), u16(0), u16(0), u16(0), u16(0), u16(1), u8(0), u8(18), u32(0xFFFFFFFF), ftab}));
}
// The QuickTime text sample description (QTFF "Text sample description").
inline Bytes qt_text_entry() {
    return box("text", cat({zeros(6), u16(1), u32(0), u32(1), zeros(6), zeros(8), zeros(8), u16(0), u16(0), u8(0), u16(0), zeros(6), u8(0)}));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Tracks and the movie
// ---------------------------------------------------------------------------------------------------------------------------------------

struct Sample {
    Bytes data;
    uint32_t duration = 1024;   // media timescale
};

enum class SizeMode { Table, Constant, Stz2_4, Stz2_8, Stz2_16 };

// What the manifest says about an audio track beyond the tables.
struct AudioExpect {
    std::string codec;                 // the 4CC of the sample entry
    uint32_t rate = 0;                 // the real (output) rate
    unsigned channels = 0;
    unsigned bits = 0;
    bool has_asc = false;
    unsigned asc_aot = 0;              // the core audio object type
    bool asc_sbr = false, asc_ps = false;
    uint32_t asc_core_rate = 0, asc_out_rate = 0;
    unsigned asc_channel_config = 0, asc_channels = 0;
    std::string asc_signalling;        // "none", "hierarchical", "backward"
    unsigned oti = 0;                  // esds objectTypeIndication, 0 = no esds
    std::string decoded_format;        // ffmpeg -f name of the exactly decodable output: s16le, s24le, s32le, s8, u8, f32le; "" = not decodable by the builder
    std::string decoded_md5;
    unsigned decoded_channels = 0;
    uint32_t decoded_rate = 0;
    bool ffprobe_ok = true;            // false: ffprobe is known not to read this entry usefully (a documented exception in the checker)
    bool mutagen_ok = true;
};

struct TrackSpec {
    uint32_t track_id = 1;
    std::string handler = "soun";
    bool qt_hdlr = false;              // the QuickTime counted-name hdlr
    std::string hdlr_name;
    unsigned header_version = 0;       // tkhd and mdhd
    uint32_t tkhd_flags = 3;           // enabled + in movie
    uint32_t timescale = 44100;
    uint16_t language = 0x55C4;        // 'und'
    std::vector<Bytes> entries;        // the stsd entries
    std::vector<Sample> samples;
    std::vector<uint32_t> chunk_plan;  // samples per chunk; the last value repeats; empty = one chunk
    SizeMode size_mode = SizeMode::Table;
    bool use_co64 = false;
    unsigned elst_version = 0;
    std::vector<Edit> edits;
    bool roll = false;                 // sgpd + sbgp 'roll'
    bool data_self = true;             // false: dref without the self flag, the data are "in another file"
    std::string data_url = "other.bin";
    std::vector<std::pair<std::string, std::vector<uint32_t>>> tref;
    Part extra;                        // after mdia: udta, meta
    AudioExpect expect;
    // fragments (the sample tables stay empty when the movie has fragments): the trex defaults
    uint32_t trex_duration = 0, trex_size = 0, trex_flags = 0;
    bool omit_minf_header = false;
    std::vector<Chap> chapters;        // a chapter text track promises these
    uint64_t tkhd_width = 0, tkhd_height = 0;
};

// ---- fragments (digest 8)

enum class BaseMode { Explicit, DefaultBaseIsMoof, Implicit };
struct RunSpec {
    unsigned version = 0;
    size_t count = 0;                  // samples in the run
    bool data_offset = true;
    std::optional<uint32_t> first_sample_flags;
    bool duration = true, size = true, flags = false, composition_offset = false;
    std::vector<uint32_t> sample_flags;        // per sample when `flags`
    std::vector<int32_t> composition_offsets;  // per sample when `composition_offset`
};
struct TrafSpec {
    size_t track_index = 0;
    BaseMode base = BaseMode::DefaultBaseIsMoof;
    bool sample_description_index = false;
    std::optional<uint32_t> default_duration, default_size, default_flags;
    bool duration_is_empty = false;
    int tfdt_version = 0;              // -1: no tfdt
    std::vector<RunSpec> runs;
};
struct FragmentSpec {
    uint32_t sequence = 1;
    std::vector<TrafSpec> trafs;
};
struct FragmentOptions {
    bool mvex = true;
    int mehd_version = -1;             // -1: no mehd
    bool sidx = false;
    unsigned sidx_version = 0;
    size_t sidx_track = 0;
    int mfra_tfra_version = -1;        // -1: no mfra
    bool movie_without_mvex_but_moof = false;
};

struct FtypSpec {
    std::string major = "M4A ";
    uint32_t minor = 0;
    std::vector<std::string> compatible = {"M4A ", "mp42", "isom", "\0\0\0\0"};
};

struct MovieSpec {
    std::optional<FtypSpec> ftyp = FtypSpec{"M4A ", 0, {"M4A ", "mp42", "isom"}};
    unsigned header_version = 0;       // mvhd
    uint32_t timescale = 1000;
    std::vector<TrackSpec> tracks;
    Part moov_extra;                   // moov/udta, moov/meta (QuickTime or ISO)
    Part file_extra;                   // top-level meta
    // layout
    bool mdat_first = false;
    unsigned mdat_count = 1;
    bool mdat_large = false;           // size 1 + u64 in every mdat
    bool last_mdat_size0 = false;
    bool free_between = false;
    bool interleave = false;           // chunks of the tracks round robin
    // fragments
    std::vector<FragmentSpec> fragments;
    FragmentOptions fragment_options;
    Bytes trailer;                     // bytes after the last box
};

// ---- what the file promises

struct Range {
    uint64_t offset = 0, size = 0;
};
struct ManifestTrack {
    uint32_t id = 0;
    std::string handler;
    uint32_t timescale = 0;
    uint64_t media_duration = 0;        // sum of the sample durations, media timescale
    uint64_t sample_count = 0;
    bool enabled = false;
    std::string entry_format;
    bool data_self = true;
    std::vector<Range> ranges;          // the samples in sample order, adjacent ones joined
    uint64_t audio_bytes = 0;
    AudioExpect expect;
    std::vector<Edit> edits;
    std::vector<std::pair<std::string, std::vector<uint32_t>>> tref;
};
struct Manifest {
    std::string name;
    std::string major_brand;
    bool has_ftyp = false;
    bool fragmented = false;
    std::vector<ManifestTrack> tracks;
    std::vector<Tag> tags;
    std::vector<Pic> pics;
    std::vector<std::pair<std::string, std::vector<Chap>>> chapter_sets;   // per source ("chpl", "track")
    size_t file_size = 0;
    uint32_t movie_timescale = 0;
    std::string note;
    // which tools can be compared (the rest is a documented exception of the checker)
    bool ffprobe_ok = true;
    bool mutagen_ok = true;
    std::string mutagen_note;
    std::string ffprobe_note;
    std::vector<Range> sidx_refs;       // the byte sizes of the sidx references, as {first_offset, size}
    std::vector<std::string> ffprobe_skip, mutagen_skip;   // areas ("duration", "chapters", ...) a tool is known to see differently, with the reason in the note
};
struct Built {
    Bytes bytes;
    Manifest manifest;
};

namespace detail {

inline std::vector<uint32_t> chunk_counts(const TrackSpec& t) {
    std::vector<uint32_t> counts;
    size_t left = t.samples.size();
    if (left == 0) return counts;
    const std::vector<uint32_t> plan = t.chunk_plan.empty() ? std::vector<uint32_t>{static_cast<uint32_t>(left)} : t.chunk_plan;
    for (size_t i = 0; left > 0; ++i) {
        const uint32_t want = plan[std::min(i, plan.size() - 1)];
        if (want == 0) throw std::invalid_argument("chunk plan with a zero");
        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(want, left));
        counts.push_back(n);
        left -= n;
    }
    return counts;
}

inline uint64_t total_duration(const TrackSpec& t) {
    uint64_t d = 0;
    for (const Sample& s : t.samples) d += s.duration;
    return d;
}

inline Bytes stts_of(const TrackSpec& t) {
    std::vector<std::pair<uint32_t, uint32_t>> runs;
    for (const Sample& s : t.samples) {
        if (!runs.empty() && runs.back().second == s.duration) ++runs.back().first;
        else runs.push_back({1, s.duration});
    }
    return stts(runs);
}

inline Bytes stsc_of(const std::vector<uint32_t>& counts) {
    std::vector<StscEntry> entries;
    for (size_t i = 0; i < counts.size(); ++i)
        if (entries.empty() || entries.back().samples_per_chunk != counts[i]) entries.push_back(StscEntry{static_cast<uint32_t>(i + 1), counts[i], 1});
    return stsc(entries);
}

inline Bytes stsz_of(const TrackSpec& t) {
    std::vector<uint32_t> sizes;
    for (const Sample& s : t.samples) sizes.push_back(static_cast<uint32_t>(s.data.size()));
    switch (t.size_mode) {
        case SizeMode::Table: return stsz_table(sizes);
        case SizeMode::Constant:
            for (uint32_t s : sizes)
                if (s != sizes[0]) throw std::invalid_argument("constant sample size with different sizes");
            return stsz_constant(sizes.empty() ? 0 : sizes[0], static_cast<uint32_t>(sizes.size()));
        case SizeMode::Stz2_4: return stz2(4, sizes);
        case SizeMode::Stz2_8: return stz2(8, sizes);
        case SizeMode::Stz2_16: return stz2(16, sizes);
    }
    return {};
}

inline uint64_t scaled(uint64_t value, uint32_t from, uint32_t to) { return from == 0 ? 0 : (value * to + from / 2) / from; }

// The whole trak.  `offsets` are the absolute chunk offsets (ignored for an empty-table, fragmented track).
inline Part trak_of(const TrackSpec& t, uint32_t movie_timescale, const std::vector<uint64_t>& offsets, bool fragmented) {
    const uint64_t media_duration = fragmented ? 0 : total_duration(t);
    Bytes stbl_body;
    append(stbl_body, stsd(t.entries));
    if (fragmented) {
        append(stbl_body, stts({}));
        append(stbl_body, stsc({}));
        append(stbl_body, stsz_table({}));
        append(stbl_body, t.use_co64 ? co64({}) : stco({}));
    } else {
        append(stbl_body, stts_of(t));
        append(stbl_body, stsc_of(chunk_counts(t)));
        append(stbl_body, stsz_of(t));
        append(stbl_body, t.use_co64 ? co64(offsets) : stco(offsets));
        if (t.roll) {
            append(stbl_body, sgpd_roll());
            append(stbl_body, sbgp_roll(static_cast<uint32_t>(t.samples.size())));
        }
    }
    Bytes minf_body;
    if (!t.omit_minf_header) {
        if (t.handler == "soun") append(minf_body, smhd());
        else if (t.handler == "vide") append(minf_body, vmhd());
        else append(minf_body, nmhd());
    }
    append(minf_body, dinf(t.data_self, t.data_url));
    append(minf_body, box("stbl", stbl_body));
    Bytes mdia_body = mdhd(t.header_version, t.timescale, media_duration, t.language);
    append(mdia_body, t.qt_hdlr ? hdlr_qt(t.handler, t.hdlr_name) : hdlr_iso(t.handler, t.hdlr_name));
    append(mdia_body, box("minf", minf_body));
    const uint64_t track_duration = fragmented ? 0 : scaled(media_duration, t.timescale, movie_timescale);
    Bytes trak_body = tkhd(t.header_version, t.tkhd_flags, t.track_id, track_duration, t.handler == "soun" ? 0x0100 : 0, static_cast<uint32_t>(t.tkhd_width << 16),
                           static_cast<uint32_t>(t.tkhd_height << 16));
    if (!t.edits.empty()) append(trak_body, box("edts", elst(t.elst_version, t.edits)));
    if (!t.tref.empty()) {
        Bytes tr;
        for (const auto& [type, ids] : t.tref) {
            Bytes ids_b;
            for (uint32_t id : ids) append(ids_b, u32(id));
            append(tr, box(type, ids_b));
        }
        append(trak_body, box("tref", tr));
    }
    append(trak_body, box("mdia", mdia_body));
    append(trak_body, t.extra.bytes);
    Part p = t.extra;
    p.bytes = box("trak", trak_body);
    return p;
}

}  // namespace detail

// Chapter text track: one sample per chapter, the sample's start time is the chapter start (digest 7).
inline TrackSpec chapter_track(uint32_t track_id, const std::vector<Chap>& chapters, uint64_t total_ms, bool tx3g = true, bool utf16 = false,
                               const std::vector<std::u16string>& titles16 = {}) {
    TrackSpec t;
    t.track_id = track_id;
    t.handler = "text";
    t.timescale = 1000;
    t.tkhd_flags = 2;   // in movie, not enabled (QTFF: the chapter text track normally is not)
    t.entries = {tx3g ? tx3g_entry() : qt_text_entry()};
    for (size_t i = 0; i < chapters.size(); ++i) {
        const uint64_t end = i + 1 < chapters.size() ? chapters[i + 1].start_ms : total_ms;
        Sample s;
        s.data = utf16 ? text_sample_utf16(titles16.at(i)) : text_sample(chapters[i].title);
        s.duration = static_cast<uint32_t>(end - chapters[i].start_ms);
        t.samples.push_back(s);
    }
    t.chapters = chapters;
    return t;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace detail {

inline Bytes join_samples(const TrackSpec& t, size_t from, size_t count) {
    Bytes b;
    for (size_t i = 0; i < count; ++i) append(b, t.samples[from + i].data);
    return b;
}

inline void add_range(std::vector<Range>& ranges, uint64_t offset, uint64_t size) {
    if (size == 0) return;
    if (!ranges.empty() && ranges.back().offset + ranges.back().size == offset) ranges.back().size += size;
    else ranges.push_back(Range{offset, size});
}

inline ManifestTrack manifest_track_of(const TrackSpec& t, bool fragmented) {
    ManifestTrack m;
    m.id = t.track_id;
    m.handler = t.handler;
    m.timescale = t.timescale;
    m.media_duration = total_duration(t);
    m.sample_count = t.samples.size();
    m.enabled = (t.tkhd_flags & 1) != 0;
    m.data_self = t.data_self;
    m.expect = t.expect;
    m.edits = t.edits;
    m.tref = t.tref;
    if (!t.entries.empty() && t.entries[0].size() >= 8) {
        for (size_t i = 4; i < 8; ++i) m.entry_format.push_back(static_cast<char>(t.entries[0][i]));
    }
    (void)fragmented;
    return m;
}

inline Bytes mdat_header(uint64_t payload, bool large, bool size0) {
    if (size0) return cat({u32(0), text("mdat")});
    if (large) return cat({u32(1), text("mdat"), u64(16 + payload)});
    return cat({u32(8 + payload), text("mdat")});
}

inline void collect_promises(const MovieSpec& spec, Manifest& m) {
    auto take = [&](const Part& p) {
        m.tags.insert(m.tags.end(), p.tags.begin(), p.tags.end());
        m.pics.insert(m.pics.end(), p.pics.begin(), p.pics.end());
        if (!p.chapters.empty()) m.chapter_sets.push_back({p.chapter_source, p.chapters});
    };
    take(spec.moov_extra);
    take(spec.file_extra);
    for (const TrackSpec& t : spec.tracks) {
        take(t.extra);
        if (!t.chapters.empty()) m.chapter_sets.push_back({"track", t.chapters});
    }
}

// ---- the movie box

inline Bytes moov_of(const MovieSpec& spec, const std::vector<std::vector<uint64_t>>& offsets, const Bytes& mvex_box, uint64_t movie_duration) {
    uint32_t next_id = 1;
    for (const TrackSpec& t : spec.tracks) next_id = std::max(next_id, t.track_id + 1);
    Bytes body = mvhd(spec.header_version, spec.timescale, movie_duration, next_id);
    const bool fragmented = !spec.fragments.empty();
    if (!mvex_box.empty()) append(body, mvex_box);
    for (size_t i = 0; i < spec.tracks.size(); ++i) append(body, trak_of(spec.tracks[i], spec.timescale, offsets.empty() ? std::vector<uint64_t>{} : offsets[i], fragmented).bytes);
    append(body, spec.moov_extra.bytes);
    return box("moov", body);
}

inline uint64_t movie_duration_of(const MovieSpec& spec) {
    uint64_t d = 0;
    for (const TrackSpec& t : spec.tracks) d = std::max(d, scaled(total_duration(t), t.timescale, spec.timescale));
    return d;
}

}  // namespace detail

// ---- the classic layout: ftyp, moov and the mdats in either order

inline Built classic_file(const MovieSpec& spec) {
    Built out;
    Manifest& m = out.manifest;
    m.has_ftyp = spec.ftyp.has_value();
    if (spec.ftyp) m.major_brand = spec.ftyp->major;
    Bytes head;
    if (spec.ftyp) {
        FtypSpec f = *spec.ftyp;
        std::vector<std::string> compat;
        for (const std::string& c : f.compatible) compat.push_back(c);
        head = ftyp(f.major, f.minor, compat);
    }
    // chunks: payloads per track
    struct Chunk {
        size_t track, index, first_sample, count;
        Bytes data;
        uint64_t offset = 0;
    };
    std::vector<std::vector<Chunk>> chunks(spec.tracks.size());
    for (size_t t = 0; t < spec.tracks.size(); ++t) {
        const auto counts = detail::chunk_counts(spec.tracks[t]);
        size_t at = 0;
        for (size_t c = 0; c < counts.size(); ++c) {
            chunks[t].push_back(Chunk{t, c, at, counts[c], detail::join_samples(spec.tracks[t], at, counts[c]), 0});
            at += counts[c];
        }
    }
    std::vector<Chunk*> order;   // the chunks in file order (tracks with data in another file take no place)
    if (spec.interleave) {
        for (size_t c = 0;; ++c) {
            bool any = false;
            for (size_t t = 0; t < chunks.size(); ++t)
                if (spec.tracks[t].data_self && c < chunks[t].size()) {
                    order.push_back(&chunks[t][c]);
                    any = true;
                }
            if (!any) break;
        }
    } else {
        for (size_t t = 0; t < chunks.size(); ++t)
            if (spec.tracks[t].data_self)
                for (Chunk& c : chunks[t]) order.push_back(&c);
    }
    // the mdats: consecutive groups of the chunk order
    const unsigned mdat_count = std::max(1u, spec.mdat_count);
    std::vector<std::pair<size_t, size_t>> groups;   // [begin, end) in `order`
    for (unsigned k = 0; k < mdat_count; ++k) groups.push_back({order.size() * k / mdat_count, order.size() * (k + 1) / mdat_count});
    std::vector<uint64_t> payload_size(mdat_count, 0);
    for (unsigned k = 0; k < mdat_count; ++k)
        for (size_t i = groups[k].first; i < groups[k].second; ++i) payload_size[k] += order[i]->data.size();
    // the movie box once with zero offsets for its size, then with the real ones
    std::vector<std::vector<uint64_t>> offsets(spec.tracks.size());
    for (size_t t = 0; t < spec.tracks.size(); ++t) offsets[t].assign(chunks[t].size(), 0);
    const uint64_t duration = detail::movie_duration_of(spec);
    const size_t moov_size = detail::moov_of(spec, offsets, {}, duration).size();
    // the byte positions of the mdats
    const uint64_t start_of_media = spec.mdat_first ? head.size() : head.size() + moov_size;
    uint64_t at = start_of_media;
    std::vector<Bytes> mdat_bytes;
    std::vector<uint64_t> mdat_payload_start(mdat_count, 0);
    for (unsigned k = 0; k < mdat_count; ++k) {
        const bool last = k + 1 == mdat_count;
        const bool size0 = last && spec.last_mdat_size0;
        Bytes header = detail::mdat_header(payload_size[k], spec.mdat_large, size0);
        mdat_payload_start[k] = at + header.size();
        uint64_t p = mdat_payload_start[k];
        Bytes payload;
        for (size_t i = groups[k].first; i < groups[k].second; ++i) {
            order[i]->offset = p;
            p += order[i]->data.size();
            append(payload, order[i]->data);
        }
        Bytes whole = header;
        append(whole, payload);
        if (spec.free_between && !last) append(whole, box("free", zeros(8)));
        at += whole.size();
        mdat_bytes.push_back(std::move(whole));
    }
    // data of tracks in another file: virtual offsets
    uint64_t virtual_at = 0x1000;
    for (size_t t = 0; t < chunks.size(); ++t)
        if (!spec.tracks[t].data_self)
            for (Chunk& c : chunks[t]) {
                c.offset = virtual_at;
                virtual_at += c.data.size();
            }
    for (size_t t = 0; t < chunks.size(); ++t)
        for (size_t c = 0; c < chunks[t].size(); ++c) offsets[t][c] = chunks[t][c].offset;
    const Bytes moov = detail::moov_of(spec, offsets, {}, duration);
    if (moov.size() != moov_size) throw std::logic_error("the movie box changed its size");
    Bytes file = head;
    if (spec.mdat_first) {
        for (const Bytes& b : mdat_bytes) append(file, b);
        append(file, moov);
    } else {
        append(file, moov);
        for (const Bytes& b : mdat_bytes) append(file, b);
    }
    append(file, spec.file_extra.bytes);
    append(file, spec.trailer);
    // the manifest
    for (size_t t = 0; t < spec.tracks.size(); ++t) {
        ManifestTrack mt = detail::manifest_track_of(spec.tracks[t], false);
        for (const Chunk& c : chunks[t]) {
            uint64_t o = c.offset;
            for (size_t s = 0; s < c.count; ++s) {
                const uint64_t n = spec.tracks[t].samples[c.first_sample + s].data.size();
                if (spec.tracks[t].data_self) detail::add_range(mt.ranges, o, n);
                mt.audio_bytes += n;
                o += n;
            }
        }
        m.tracks.push_back(std::move(mt));
    }
    detail::collect_promises(spec, m);
    m.file_size = file.size();
    out.bytes = std::move(file);
    return out;
}

// ---- fragmented layout

namespace detail {

inline Bytes mvex_of(const MovieSpec& spec, uint64_t fragment_duration) {
    Bytes body;
    const FragmentOptions& o = spec.fragment_options;
    if (o.mehd_version == 0) append(body, full_box("mehd", 0, 0, u32(fragment_duration)));
    if (o.mehd_version == 1) append(body, full_box("mehd", 1, 0, u64(fragment_duration)));
    for (const TrackSpec& t : spec.tracks) append(body, full_box("trex", 0, 0, cat({u32(t.track_id), u32(1), u32(t.trex_duration), u32(t.trex_size), u32(t.trex_flags)})));
    return box("mvex", body);
}

struct RunPlan {
    size_t track, first_sample, count;
    uint64_t data_start = 0, data_size = 0;
};

}  // namespace detail

inline Built fragmented_file(const MovieSpec& spec) {
    using namespace detail;
    Built out;
    Manifest& m = out.manifest;
    m.fragmented = true;
    m.has_ftyp = spec.ftyp.has_value();
    Bytes file;
    if (spec.ftyp) {
        m.major_brand = spec.ftyp->major;
        file = ftyp(spec.ftyp->major, spec.ftyp->minor, spec.ftyp->compatible);
    }
    uint64_t total_duration_movie = 0;
    for (const TrackSpec& t : spec.tracks) total_duration_movie = std::max(total_duration_movie, scaled(detail::total_duration(t), t.timescale, spec.timescale));
    const Bytes mvex = spec.fragment_options.mvex ? mvex_of(spec, total_duration_movie) : Bytes{};
    append(file, moov_of(spec, {}, mvex, 0));
    // the manifest tracks (ranges are filled while the fragments are laid out)
    for (const TrackSpec& t : spec.tracks) m.tracks.push_back(manifest_track_of(t, true));
    std::vector<size_t> next_sample(spec.tracks.size(), 0);
    std::vector<uint64_t> next_time(spec.tracks.size(), 0);
    // sidx comes before the first moof; its references need the fragment sizes, so the fragments are built first
    struct Built1 {
        Bytes moof, mdat;
        uint64_t duration_sidx_track = 0;
        std::vector<uint64_t> tfdt_time;         // per traf
        std::vector<size_t> traf_track;
    };
    std::vector<Built1> built;
    size_t sidx_size = 0;
    if (spec.fragment_options.sidx) {
        const size_t refs = spec.fragments.size();
        sidx_size = 12 + 8 + (spec.fragment_options.sidx_version == 0 ? 8 : 16) + 4 + refs * 12;
    }
    uint64_t position = file.size() + sidx_size;   // where the next moof starts
    // pass over the fragments in order
    for (const FragmentSpec& f : spec.fragments) {
        // the plan of the data
        std::vector<std::vector<RunPlan>> plans(f.trafs.size());
        {
            auto next_sample_local = next_sample;
            for (size_t i = 0; i < f.trafs.size(); ++i)
                for (const RunSpec& r : f.trafs[i].runs) {
                    const size_t tr = f.trafs[i].track_index;
                    plans[i].push_back(RunPlan{tr, next_sample_local[tr], r.count, 0, 0});
                    next_sample_local[tr] += r.count;
                }
        }
        // build the moof with the data offsets zero, measure, build again
        Bytes moof;
        Bytes mdat_payload;
        std::vector<uint64_t> tfdt_times;
        std::vector<size_t> traf_tracks;
        for (int pass = 0; pass < 2; ++pass) {
            const uint64_t moof_start = position;
            const uint64_t data_start = moof_start + (pass == 0 ? 0 : moof.size()) + 8;   // the mdat payload
            Bytes body = full_box("mfhd", 0, 0, u32(f.sequence));
            mdat_payload.clear();
            tfdt_times.clear();
            traf_tracks.clear();
            uint64_t cursor = data_start;   // the next data byte in the mdat
            uint64_t last_run_end = moof_start;   // the implicit base: the first traf of a moof starts at the moof, the next ones at the end of the previous traf's data
            auto local_time = next_time;
            for (size_t i = 0; i < f.trafs.size(); ++i) {
                const TrafSpec& tf = f.trafs[i];
                const TrackSpec& track = spec.tracks.at(tf.track_index);
                // the base data offset by rule
                const uint64_t traf_data_start = cursor;
                uint64_t base = 0;
                switch (tf.base) {
                    case BaseMode::Explicit: base = data_start; break;
                    case BaseMode::DefaultBaseIsMoof: base = moof_start; break;
                    case BaseMode::Implicit: base = last_run_end; break;
                }
                if (!tf.runs.empty() && !tf.runs[0].data_offset) {
                    if (tf.base == BaseMode::DefaultBaseIsMoof) throw std::invalid_argument("a first run without data_offset needs an explicit or implicit base at the data");
                    base = traf_data_start;
                }
                uint32_t tfhd_flags = 0;
                Bytes tfhd_body = u32(track.track_id);
                if (tf.base == BaseMode::Explicit) {
                    tfhd_flags |= 0x1;
                    append(tfhd_body, u64(base));
                }
                if (tf.sample_description_index) {
                    tfhd_flags |= 0x2;
                    append(tfhd_body, u32(1));
                }
                if (tf.default_duration) {
                    tfhd_flags |= 0x8;
                    append(tfhd_body, u32(*tf.default_duration));
                }
                if (tf.default_size) {
                    tfhd_flags |= 0x10;
                    append(tfhd_body, u32(*tf.default_size));
                }
                if (tf.default_flags) {
                    tfhd_flags |= 0x20;
                    append(tfhd_body, u32(*tf.default_flags));
                }
                if (tf.duration_is_empty) tfhd_flags |= 0x10000;
                if (tf.base == BaseMode::DefaultBaseIsMoof) tfhd_flags |= 0x20000;
                Bytes traf_body = full_box("tfhd", 0, tfhd_flags, tfhd_body);
                if (tf.tfdt_version >= 0) {
                    append(traf_body, full_box("tfdt", static_cast<unsigned>(tf.tfdt_version), 0, tf.tfdt_version == 0 ? u32(local_time[tf.track_index]) : u64(local_time[tf.track_index])));
                }
                tfdt_times.push_back(local_time[tf.track_index]);
                traf_tracks.push_back(tf.track_index);
                // the runs
                uint64_t run_cursor = cursor;
                for (size_t r = 0; r < tf.runs.size(); ++r) {
                    const RunSpec& rs = tf.runs[r];
                    const RunPlan& plan = plans[i][r];
                    uint32_t flags = 0;
                    if (rs.data_offset) flags |= 0x1;
                    if (rs.first_sample_flags) flags |= 0x4;
                    if (rs.duration) flags |= 0x100;
                    if (rs.size) flags |= 0x200;
                    if (rs.flags) flags |= 0x400;
                    if (rs.composition_offset) flags |= 0x800;
                    Bytes b = u32(rs.count);
                    if (rs.data_offset) append(b, u32(static_cast<uint32_t>(static_cast<int32_t>(static_cast<int64_t>(run_cursor) - static_cast<int64_t>(base)))));
                    if (rs.first_sample_flags) append(b, u32(*rs.first_sample_flags));
                    for (size_t s = 0; s < rs.count; ++s) {
                        const Sample& sample = track.samples.at(plan.first_sample + s);
                        // a value that is not in the run must be the default
                        const uint32_t def_duration = tf.default_duration ? *tf.default_duration : track.trex_duration;
                        const uint32_t def_size = tf.default_size ? *tf.default_size : track.trex_size;
                        if (rs.duration) append(b, u32(sample.duration));
                        else if (sample.duration != def_duration) throw std::invalid_argument("run without durations: a sample differs from the default");
                        if (rs.size) append(b, u32(sample.data.size()));
                        else if (sample.data.size() != def_size) throw std::invalid_argument("run without sizes: a sample differs from the default");
                        if (rs.flags) append(b, u32(rs.sample_flags.at(s)));
                        if (rs.composition_offset) append(b, u32(static_cast<uint32_t>(rs.composition_offsets.at(s))));
                        append(mdat_payload, sample.data);
                        run_cursor += sample.data.size();
                        local_time[tf.track_index] += sample.duration;
                    }
                    append(traf_body, full_box("trun", rs.version, flags, b));
                    last_run_end = run_cursor;
                }
                cursor = run_cursor;
                append(body, box("traf", traf_body));
            }
            moof = box("moof", body);
            if (pass == 1) {
                next_time = local_time;
            }
        }
        // consume the samples for real and record the ranges
        {
            uint64_t at = position + moof.size() + 8;
            for (size_t i = 0; i < f.trafs.size(); ++i)
                for (size_t r = 0; r < f.trafs[i].runs.size(); ++r) {
                    const size_t tr = f.trafs[i].track_index;
                    for (size_t s = 0; s < f.trafs[i].runs[r].count; ++s) {
                        const Sample& sample = spec.tracks[tr].samples.at(next_sample[tr]++);
                        detail::add_range(m.tracks[tr].ranges, at, sample.data.size());
                        m.tracks[tr].audio_bytes += sample.data.size();
                        at += sample.data.size();
                    }
                }
        }
        Built1 b1;
        b1.moof = moof;
        b1.mdat = box("mdat", mdat_payload);
        b1.tfdt_time = tfdt_times;
        b1.traf_track = traf_tracks;
        position += b1.moof.size() + b1.mdat.size();
        built.push_back(std::move(b1));
    }
    for (size_t t = 0; t < spec.tracks.size(); ++t)
        if (next_sample[t] != spec.tracks[t].samples.size()) throw std::invalid_argument("the fragments do not cover every sample of track " + std::to_string(t));
    // sidx: one reference per fragment (moof + mdat), durations of the sidx track's samples in it
    if (spec.fragment_options.sidx) {
        const FragmentOptions& o = spec.fragment_options;
        const TrackSpec& st = spec.tracks.at(o.sidx_track);
        Bytes p = cat({u32(st.track_id), u32(st.timescale)});
        if (o.sidx_version == 0) append(p, cat({u32(0), u32(0)}));
        else append(p, cat({u64(0), u64(0)}));
        append(p, u16(0));
        append(p, u16(spec.fragments.size()));
        size_t consumed = 0;
        for (size_t f = 0; f < spec.fragments.size(); ++f) {
            uint64_t duration = 0;
            for (const TrafSpec& tf : spec.fragments[f].trafs)
                if (tf.track_index == o.sidx_track)
                    for (const RunSpec& r : tf.runs)
                        for (size_t s = 0; s < r.count; ++s) duration += st.samples[consumed++].duration;
            const uint64_t size = built[f].moof.size() + built[f].mdat.size();
            append(p, u32(size & 0x7FFFFFFF));   // reference_type 0 = moof
            append(p, u32(duration));
            append(p, u32(0x90000000));          // starts_with_SAP = 1, SAP_type 1, delta 0
            m.sidx_refs.push_back(Range{0, size});
        }
        Bytes sidx_box = full_box("sidx", o.sidx_version, 0, p);
        if (sidx_box.size() != sidx_size) throw std::logic_error("sidx size");
        append(file, sidx_box);
    }
    std::vector<uint64_t> moof_offsets;
    for (const Built1& b1 : built) {
        moof_offsets.push_back(file.size());
        append(file, b1.moof);
        append(file, b1.mdat);
    }
    if (spec.fragment_options.mfra_tfra_version >= 0) {
        const unsigned v = static_cast<unsigned>(spec.fragment_options.mfra_tfra_version);
        Bytes mfra_body;
        for (size_t t = 0; t < spec.tracks.size(); ++t) {
            Bytes entries;
            uint32_t n = 0;
            for (size_t f = 0; f < built.size(); ++f)
                for (size_t k = 0; k < built[f].traf_track.size(); ++k)
                    if (built[f].traf_track[k] == t) {
                        ++n;
                        if (v == 0) append(entries, cat({u32(built[f].tfdt_time[k]), u32(moof_offsets[f])}));
                        else append(entries, cat({u64(built[f].tfdt_time[k]), u64(moof_offsets[f])}));
                        append(entries, cat({u8(k + 1), u8(1), u8(1)}));
                    }
            // reserved(26) + length_size_of_traf_num(2) + trun_num(2) + sample_num(2) as one u32; one byte numbers = 0
            append(mfra_body, full_box("tfra", v, 0, cat({u32(spec.tracks[t].track_id), u32(0), u32(n), entries})));
        }
        const size_t mfra_size = 8 + mfra_body.size() + 16;
        append(mfra_body, full_box("mfro", 0, 0, u32(mfra_size)));
        append(file, box("mfra", mfra_body));
    }
    append(file, spec.file_extra.bytes);
    append(file, spec.trailer);
    detail::collect_promises(spec, m);
    m.file_size = file.size();
    out.bytes = std::move(file);
    return out;
}

inline Built file_of(const MovieSpec& spec) {
    Built b = spec.fragments.empty() ? classic_file(spec) : fragmented_file(spec);
    b.manifest.movie_timescale = spec.timescale;
    return b;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The manifest as JSON (read by tools/check/mp4_reference.py --selftest)
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace json {

inline std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (u < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", u);
            out += buf;
        } else {
            out += c;   // UTF-8 stays as it is
        }
    }
    return out + "\"";
}
inline std::string boolean(bool b) { return b ? "true" : "false"; }

inline std::string expect_json(const AudioExpect& e) {
    std::ostringstream o;
    o << "{\"codec\": " << quote(e.codec) << ", \"rate\": " << e.rate << ", \"channels\": " << e.channels << ", \"bits\": " << e.bits << ", \"has_asc\": " << boolean(e.has_asc)
      << ", \"asc\": {\"aot\": " << e.asc_aot << ", \"sbr\": " << boolean(e.asc_sbr) << ", \"ps\": " << boolean(e.asc_ps) << ", \"core_rate\": " << e.asc_core_rate
      << ", \"out_rate\": " << e.asc_out_rate << ", \"channel_config\": " << e.asc_channel_config << ", \"channels\": " << e.asc_channels
      << ", \"signalling\": " << quote(e.asc_signalling) << "}, \"oti\": " << e.oti << ", \"decoded_format\": " << quote(e.decoded_format)
      << ", \"decoded_md5\": " << quote(e.decoded_md5) << ", \"decoded_channels\": " << e.decoded_channels << ", \"decoded_rate\": " << e.decoded_rate
      << ", \"ffprobe_ok\": " << boolean(e.ffprobe_ok) << ", \"mutagen_ok\": " << boolean(e.mutagen_ok) << "}";
    return o.str();
}

inline std::string manifest_json(const Manifest& m) {
    std::ostringstream o;
    o << "{\"name\": " << quote(m.name) << ", \"major_brand\": " << quote(m.major_brand) << ", \"has_ftyp\": " << boolean(m.has_ftyp) << ", \"fragmented\": " << boolean(m.fragmented)
      << ", \"file_size\": " << m.file_size << ", \"movie_timescale\": " << m.movie_timescale << ", \"ffprobe_ok\": " << boolean(m.ffprobe_ok) << ", \"mutagen_ok\": " << boolean(m.mutagen_ok) << ", \"ffprobe_note\": "
      << quote(m.ffprobe_note) << ", \"mutagen_note\": " << quote(m.mutagen_note) << ", \"note\": " << quote(m.note) << ",\n   \"tracks\": [";
    for (size_t i = 0; i < m.tracks.size(); ++i) {
        const ManifestTrack& t = m.tracks[i];
        o << (i ? ",\n     " : "\n     ") << "{\"id\": " << t.id << ", \"handler\": " << quote(t.handler) << ", \"timescale\": " << t.timescale << ", \"media_duration\": " << t.media_duration
          << ", \"sample_count\": " << t.sample_count << ", \"enabled\": " << boolean(t.enabled) << ", \"entry_format\": " << quote(t.entry_format) << ", \"data_self\": "
          << boolean(t.data_self) << ", \"audio_bytes\": " << t.audio_bytes << ", \"expect\": " << expect_json(t.expect) << ", \"edits\": [";
        for (size_t k = 0; k < t.edits.size(); ++k)
            o << (k ? ", " : "") << "[" << t.edits[k].segment_duration << ", " << t.edits[k].media_time << ", " << t.edits[k].rate << "]";
        o << "], \"tref\": {";
        for (size_t k = 0; k < t.tref.size(); ++k) {
            o << (k ? ", " : "") << quote(t.tref[k].first) << ": [";
            for (size_t j = 0; j < t.tref[k].second.size(); ++j) o << (j ? ", " : "") << t.tref[k].second[j];
            o << "]";
        }
        o << "}, \"ranges\": [";
        for (size_t k = 0; k < t.ranges.size(); ++k) o << (k ? ", " : "") << "[" << t.ranges[k].offset << ", " << t.ranges[k].size << "]";
        o << "]}";
    }
    o << "],\n   \"tags\": [";
    for (size_t i = 0; i < m.tags.size(); ++i)
        o << (i ? ",\n     " : "\n     ") << "{\"kind\": " << quote(m.tags[i].kind) << ", \"key\": " << quote(m.tags[i].key) << ", \"value\": " << quote(m.tags[i].value)
          << ", \"lang\": " << quote(m.tags[i].lang) << ", \"ffprobe\": " << boolean(m.tags[i].ffprobe) << ", \"mutagen\": " << boolean(m.tags[i].mutagen) << "}";
    o << "],\n   \"pictures\": [";
    for (size_t i = 0; i < m.pics.size(); ++i)
        o << (i ? ",\n     " : "\n     ") << "{\"kind\": " << quote(m.pics[i].kind) << ", \"key\": " << quote(m.pics[i].key) << ", \"type\": " << m.pics[i].type << ", \"size\": " << m.pics[i].size
          << ", \"md5\": " << quote(m.pics[i].md5) << "}";
    o << "],\n   \"chapter_sets\": [";
    for (size_t k = 0; k < m.chapter_sets.size(); ++k) {
        o << (k ? ", " : "") << "{\"source\": " << quote(m.chapter_sets[k].first) << ", \"chapters\": [";
        for (size_t i = 0; i < m.chapter_sets[k].second.size(); ++i)
            o << (i ? ", " : "") << "{\"start_ms\": " << m.chapter_sets[k].second[i].start_ms << ", \"title\": " << quote(m.chapter_sets[k].second[i].title) << "}";
        o << "]}";
    }
    o << "], \"ffprobe_skip\": [";
    for (size_t i = 0; i < m.ffprobe_skip.size(); ++i) o << (i ? ", " : "") << quote(m.ffprobe_skip[i]);
    o << "], \"mutagen_skip\": [";
    for (size_t i = 0; i < m.mutagen_skip.size(); ++i) o << (i ? ", " : "") << quote(m.mutagen_skip[i]);
    o << "], \"sidx_refs\": [";
    for (size_t i = 0; i < m.sidx_refs.size(); ++i) o << (i ? ", " : "") << m.sidx_refs[i].size;
    o << "]}";
    return o.str();
}

}  // namespace json

// ---------------------------------------------------------------------------------------------------------------------------------------
// High-level audio tracks: samples with known content and the expectation of what a reader finds
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace tracks {

// A deterministic test signal: sample `i` of channel `c`, within `bits` signed bits.
inline int32_t signal(size_t i, unsigned c, unsigned bits) {
    const int64_t half = 1ll << (bits - 1);
    const int64_t v = static_cast<int64_t>((i * 37 + c * 1013 + (i / 7) * 211) % static_cast<size_t>(1ull << bits)) - half;
    return static_cast<int32_t>(v);
}

struct Pcm {
    std::string format = "twos";   // twos, sowt, in24, in32, raw , fl32, lpcm
    unsigned channels = 2;
    unsigned bits = 16;
    uint32_t rate = 44100;
    size_t frames = 3000;
    unsigned qt_version = 0;       // 0, 1 or 2 (2 for lpcm)
    bool little_endian = false;    // sowt is little endian anyway; with lpcm (version 2) any format may be little endian
    uint32_t chunk_frames = 1000;
    bool iso = false;              // ISO shape (no QuickTime fields), for twos in an ISO file
    uint32_t track_id = 1;
};

// PCM, one frame per sample (the sample tables count frames: constant stsz, stts delta 1, the timescale the rate).
inline TrackSpec pcm(const Pcm& p) {
    const bool big_endian = !(p.little_endian || p.format == "sowt");
    TrackSpec t;
    t.track_id = p.track_id;
    t.timescale = p.rate;
    t.qt_hdlr = !p.iso;
    t.hdlr_name = "";
    const unsigned width = p.bits / 8;
    Bytes decoded;
    for (size_t i = 0; i < p.frames; ++i) {
        Bytes frame;
        for (unsigned c = 0; c < p.channels; ++c) {
            Bytes one;
            if (p.format == "raw ") {
                one = u8(static_cast<unsigned>(signal(i, c, 8) + 128));   // offset binary
                append(decoded, one);
            } else if (p.format == "fl32") {
                const float f = static_cast<float>(signal(i, c, 16)) / 32768.0f;
                uint32_t bitsf;
                std::memcpy(&bitsf, &f, 4);
                Bytes be4 = u32(bitsf);
                one = be4;
                Bytes le4(be4.rbegin(), be4.rend());
                append(decoded, le4);
            } else {
                const int32_t v = signal(i, c, p.bits);
                Bytes be_bytes;
                be(be_bytes, static_cast<uint64_t>(static_cast<int64_t>(v)), static_cast<int>(width));
                Bytes le_bytes(be_bytes.rbegin(), be_bytes.rend());
                one = big_endian ? be_bytes : le_bytes;
                append(decoded, le_bytes);
            }
            append(frame, one);
        }
        t.samples.push_back(Sample{frame, 1});
    }
    t.chunk_plan = {p.chunk_frames};
    t.size_mode = SizeMode::Constant;
    const uint32_t rate_field = rate_16_16(p.rate);
    const unsigned frame_bytes = p.channels * width;
    if (p.qt_version == 2) {
        // lpcm: flags float 1, big endian 2, signed 4, packed 8
        const uint32_t flags = (p.format == "fl32" ? 1u : 4u) | 8u | (big_endian ? 2u : 0u);
        t.entries = {qt_audio_entry_v2("lpcm", p.rate, p.channels, p.bits, flags, frame_bytes, 1)};
    } else if (p.qt_version == 1) {
        t.entries = {qt_audio_entry_v1(p.format, p.channels, p.bits, 0, rate_field, 1, width, frame_bytes, width)};
    } else {
        t.entries = {audio_entry(p.format, p.channels, p.bits, rate_field)};
    }
    t.expect.codec = p.qt_version == 2 ? "lpcm" : p.format;
    t.expect.rate = p.rate;
    t.expect.channels = p.channels;
    t.expect.bits = p.bits;
    if (p.format == "raw ") t.expect.decoded_format = "u8";
    else if (p.format == "fl32") t.expect.decoded_format = "f32le";
    else if (p.bits == 8) t.expect.decoded_format = "s8";
    else if (p.bits == 16) t.expect.decoded_format = "s16le";
    else if (p.bits == 24) t.expect.decoded_format = "s24le";
    else t.expect.decoded_format = "s32le";
    t.expect.decoded_md5 = md5_hex(decoded);
    t.expect.decoded_channels = p.channels;
    t.expect.decoded_rate = p.rate;
    return t;
}

struct Alac {
    unsigned channels = 2;
    unsigned bits = 16;
    uint32_t rate = 44100;
    size_t frames_total = 10000;
    uint32_t frame_length = 4096;
    bool quicktime_form = false;       // the older form: a QuickTime v1 entry with `wave`/`frma`/`alac`/terminator
    std::optional<uint32_t> layout_tag = std::nullopt;
    uint32_t track_id = 1;
};
inline TrackSpec alac(const Alac& a) {
    TrackSpec t;
    t.track_id = a.track_id;
    t.timescale = a.rate;
    std::vector<std::vector<int32_t>> channels(a.channels);
    Bytes decoded;
    for (size_t i = 0; i < a.frames_total; ++i)
        for (unsigned c = 0; c < a.channels; ++c) {
            const int32_t v = signal(i, c, a.bits);
            channels[c].push_back(v);
            Bytes le;
            const unsigned width = a.bits == 16 ? 2 : 4;
            const int64_t shifted = a.bits == 16 ? v : static_cast<int64_t>(v) * 256;   // 24 bit decoded to s32 by ffmpeg's alac: left aligned
            for (unsigned k = 0; k < width; ++k) le.push_back(static_cast<std::byte>((static_cast<uint64_t>(shifted) >> (8 * k)) & 0xFF));
            append(decoded, le);
        }
    for (size_t at = 0; at < a.frames_total; at += a.frame_length) {
        const size_t n = std::min<size_t>(a.frame_length, a.frames_total - at);
        t.samples.push_back(Sample{alac_escape_frame(channels, at, n, a.bits, a.frame_length), static_cast<uint32_t>(n)});
    }
    t.chunk_plan = {4};
    AlacCookie c;
    c.frame_length = a.frame_length;
    c.bit_depth = a.bits;
    c.channels = a.channels;
    c.sample_rate = a.rate;
    c.max_frame_bytes = 0;
    if (a.quicktime_form) {
        t.entries = {qt_audio_entry_v1("alac", a.channels, a.bits, 0xFFFE, rate_16_16(a.rate), a.frame_length, 0, 0, 2,
                                       cat({wave({frma("alac"), alac_box(c)}), a.layout_tag ? chan(*a.layout_tag) : Bytes{}}))};
    } else {
        t.entries = {audio_entry("alac", a.channels, a.bits, rate_16_16(a.rate), alac_box(c, a.layout_tag))};
    }
    t.expect.codec = "alac";
    t.expect.rate = a.rate;
    t.expect.channels = a.channels;
    t.expect.bits = a.bits;
    if (a.channels <= 2 && !a.layout_tag) {
        t.expect.decoded_format = a.bits == 16 ? "s16le" : "s32le";
        t.expect.decoded_md5 = md5_hex(decoded);
        t.expect.decoded_channels = a.channels;
        t.expect.decoded_rate = a.rate;
    }
    return t;
}

struct Flac {
    unsigned channels = 2;
    unsigned bits = 16;
    uint32_t rate = 44100;
    uint64_t total = 12000;
    uint32_t block = 4096;
    uint32_t track_id = 1;
};
inline TrackSpec flac(const Flac& f) {
    testsupport::flacb::StreamSpec s;
    s.rate = f.rate;
    s.channels = f.channels;
    s.bits = f.bits;
    s.total_samples = f.total;
    s.block_size = f.block;
    const auto a = testsupport::flacb::audio(s);
    TrackSpec t;
    t.track_id = f.track_id;
    t.timescale = f.rate;
    for (size_t i = 0; i < a.frame_offsets.size(); ++i) {
        const size_t from = a.frame_offsets[i];
        const size_t to = i + 1 < a.frame_offsets.size() ? a.frame_offsets[i + 1] : a.frames.size();
        const uint32_t block = static_cast<uint32_t>(std::min<uint64_t>(f.block, f.total - static_cast<uint64_t>(i) * f.block));
        t.samples.push_back(Sample{Bytes(a.frames.begin() + static_cast<std::ptrdiff_t>(from), a.frames.begin() + static_cast<std::ptrdiff_t>(to)), block});
    }
    t.chunk_plan = {2};
    t.entries = {audio_entry("fLaC", f.channels, f.bits, rate_16_16(f.rate), dfla({testsupport::flacb::streaminfo_block(a.info)}))};
    t.expect.codec = "fLaC";
    t.expect.rate = f.rate;
    t.expect.channels = f.channels;
    t.expect.bits = f.bits;
    // the decoded samples: interleaved, little endian, whole bytes
    Bytes decoded;
    const unsigned width = f.bits == 16 ? 2 : 4;
    for (size_t i = 0; i < a.samples[0].size(); ++i)
        for (const auto& ch : a.samples) {
            const int64_t v = f.bits == 16 ? ch[i] : static_cast<int64_t>(ch[i]) * (f.bits == 24 ? 256 : 1);
            for (unsigned k = 0; k < width; ++k) decoded.push_back(static_cast<std::byte>((static_cast<uint64_t>(v) >> (8 * k)) & 0xFF));
        }
    if (f.bits == 16 || f.bits == 24 || f.bits == 32) {
        t.expect.decoded_format = f.bits == 16 ? "s16le" : "s32le";
        t.expect.decoded_md5 = md5_hex(decoded);
        t.expect.decoded_channels = f.channels;
        t.expect.decoded_rate = f.rate;
    }
    return t;
}

struct Aac {
    Asc config;
    unsigned frames = 20;
    uint32_t frame_duration = 1024;    // samples per access unit in the media timescale (2048 for SBR at the output rate)
    uint32_t rate = 44100;             // the timescale
    unsigned channels = 2;             // the channels of the payload frames (1 mono, else stereo frames)
    unsigned oti = 0x40;
    bool esds_four_byte_lengths = false;
    uint32_t avg_bitrate = 12000, max_bitrate = 16000;
    std::string entry = "mp4a";
    uint32_t track_id = 1;
    bool quicktime_wave = false;       // the QuickTime packaging: v1 entry, wave{frma, mp4a, esds, terminator}
    std::optional<unsigned> entry_channels, entry_bits;
    std::optional<uint32_t> entry_rate_field;
};
inline TrackSpec aac(const Aac& a) {
    TrackSpec t;
    t.track_id = a.track_id;
    t.timescale = a.rate;
    for (unsigned i = 0; i < a.frames; ++i) t.samples.push_back(Sample{a.channels == 1 ? aac_silent_mono() : aac_silent_stereo(), a.frame_duration});
    t.chunk_plan = {5};
    EsdsSpec e;
    e.oti = a.oti;
    e.avg_bitrate = a.avg_bitrate;
    e.max_bitrate = a.max_bitrate;
    e.buffer_size = 1536;
    e.decoder_specific_info = asc(a.config);
    e.length_bytes = a.esds_four_byte_lengths ? 4 : 1;
    const unsigned ec = a.entry_channels.value_or(a.config.channel_config == 0 ? (a.config.pce ? a.config.pce->channels() : 2) : a.config.channel_config);
    const unsigned eb = a.entry_bits.value_or(16);
    const uint32_t rf = a.entry_rate_field.value_or(rate_16_16(a.rate));
    if (a.quicktime_wave)
        t.entries = {qt_audio_entry_v1(a.entry, ec, eb, 0xFFFE, rf, 1024, 0, 0, 2, wave({frma("mp4a"), box("mp4a", u32(0)), esds(e)}))};
    else
        t.entries = {audio_entry(a.entry, ec, eb, rf, esds(e))};
    t.expect.codec = a.entry;
    t.expect.oti = a.oti;
    t.expect.has_asc = true;
    t.expect.asc_aot = a.config.aot;
    t.expect.asc_sbr = a.config.sbr;
    t.expect.asc_ps = a.config.ps;
    t.expect.asc_core_rate = a.config.rate;
    t.expect.asc_out_rate = a.config.sbr ? a.config.ext_rate : a.config.rate;
    t.expect.asc_channel_config = a.config.channel_config;
    t.expect.asc_channels = a.config.channel_config == 0 ? (a.config.pce ? a.config.pce->channels() : 0)
                                                         : (a.config.channel_config == 7 ? 8 : (a.config.channel_config == 6 ? 6 : a.config.channel_config));
    t.expect.asc_signalling = a.config.signalling == AscSignalling::None ? "none" : (a.config.signalling == AscSignalling::Hierarchical ? "hierarchical" : "backward");
    t.expect.rate = t.expect.asc_out_rate;
    t.expect.channels = a.config.ps ? 2 : t.expect.asc_channels;
    t.expect.bits = 0;
    return t;
}

// MP3 in MP4: mp4a + esds OTI 0x6B (MPEG-1 audio) or 0x69 (MPEG-2 audio), no DecoderSpecificInfo; one MPEG frame per sample.
inline TrackSpec mp3_esds(testsupport::mpegb::FrameSpec fs, unsigned frames, unsigned oti = 0x6B, uint32_t track_id = 1) {
    TrackSpec t;
    t.track_id = track_id;
    t.timescale = fs.sample_rate;
    const unsigned per_frame = fs.version == 3 ? 1152 : 576;
    const Bytes all = testsupport::mpegb::cbr(frames, fs);
    // split the frames
    size_t at = 0;
    testsupport::mpegb::FrameSpec cur = fs;
    for (unsigned i = 0; i < frames; ++i) {
        const uint64_t num = testsupport::mpegb::length_numerator(fs);
        const uint64_t base = num / fs.sample_rate;
        const uint64_t before = (static_cast<uint64_t>(i) * num) / fs.sample_rate;
        const uint64_t after = (static_cast<uint64_t>(i + 1) * num) / fs.sample_rate;
        cur.padding = (after - before - base) != 0;
        const size_t n = testsupport::mpegb::frame_length(cur);
        t.samples.push_back(Sample{Bytes(all.begin() + static_cast<std::ptrdiff_t>(at), all.begin() + static_cast<std::ptrdiff_t>(at + n)), per_frame});
        at += n;
    }
    t.chunk_plan = {8};
    EsdsSpec e;
    e.oti = oti;
    e.avg_bitrate = fs.kbps * 1000;
    e.max_bitrate = fs.kbps * 1000;
    t.entries = {audio_entry("mp4a", fs.mode == 3 ? 1 : 2, 16, rate_16_16(fs.sample_rate), esds(e))};
    t.expect.codec = "mp4a";
    t.expect.oti = oti;
    t.expect.rate = fs.sample_rate;
    t.expect.channels = fs.mode == 3 ? 1 : 2;
    return t;
}
// QuickTime '.mp3' entry (QT 4.1+): a v1 entry with compression ID -2.
inline TrackSpec mp3_qt(testsupport::mpegb::FrameSpec fs, unsigned frames, uint32_t track_id = 1) {
    TrackSpec t = mp3_esds(fs, frames, 0x6B, track_id);
    const unsigned per_frame = fs.version == 3 ? 1152 : 576;
    t.entries = {qt_audio_entry_v1(".mp3", fs.mode == 3 ? 1 : 2, 16, 0xFFFE, rate_16_16(fs.sample_rate), per_frame, 0, 0, 2)};
    t.expect.codec = ".mp3";
    t.expect.oti = 0;
    t.qt_hdlr = true;
    return t;
}

// AC-3 / E-AC-3 / Opus: configuration only, the sample bytes need not decode.
inline TrackSpec ac3(const Dac3& d, unsigned frames = 10, uint32_t track_id = 1) {
    static const unsigned rates[4] = {48000, 44100, 32000, 0};
    static const unsigned ch[8] = {2, 1, 2, 3, 3, 4, 4, 5};
    TrackSpec t;
    t.track_id = track_id;
    t.timescale = rates[d.fscod];
    for (unsigned i = 0; i < frames; ++i) t.samples.push_back(Sample{ac3_syncframe(d), 1536});
    t.chunk_plan = {5};
    const unsigned channels = ch[d.acmod] + d.lfeon;
    t.entries = {audio_entry("ac-3", 2, 16, rate_16_16(rates[d.fscod]), dac3(d))};   // ChannelCount and SampleSize "shall be ignored": 2 / 16
    t.expect.codec = "ac-3";
    t.expect.rate = rates[d.fscod];
    t.expect.channels = channels;
    return t;
}
inline TrackSpec eac3(unsigned data_rate_kbps, const std::vector<Dec3Sub>& subs, uint32_t rate, unsigned channels, unsigned frames = 10, uint32_t track_id = 1) {
    TrackSpec t;
    t.track_id = track_id;
    t.timescale = rate;
    for (unsigned i = 0; i < frames; ++i) t.samples.push_back(Sample{eac3_syncframe(subs.at(0).fscod, subs.at(0).acmod, subs.at(0).lfeon, subs.at(0).bsid), 1536});
    t.chunk_plan = {5};
    t.entries = {audio_entry("ec-3", 2, 16, rate_16_16(rate), dec3(data_rate_kbps, subs))};
    t.expect.codec = "ec-3";
    t.expect.rate = rate;
    t.expect.channels = channels;
    return t;
}
inline TrackSpec opus(const Dops& d, unsigned frames = 10, uint32_t track_id = 1) {
    TrackSpec t;
    t.track_id = track_id;
    t.timescale = 48000;
    for (unsigned i = 0; i < frames; ++i) t.samples.push_back(Sample{bytes_of({0xF8, 0xFF, 0xFE}), 960});   // a CELP-less 20 ms silence packet
    t.chunk_plan = {5};
    t.entries = {audio_entry("Opus", d.channels, 16, 48000u << 16, dops(d))};
    t.expect.codec = "Opus";
    t.expect.rate = 48000;
    t.expect.channels = d.channels;
    return t;
}

}  // namespace tracks

}  // namespace testsupport::mp4b
