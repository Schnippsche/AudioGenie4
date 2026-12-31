// SPDX-License-Identifier: LGPL-2.1-or-later
// The synthetic MP4 builder against the values the digest (docs/formats/mp4-sources.md) quotes from the free sources (Apple's example sizes of
// elst/sgpd, the packed language 'jpn', the Opus and FLAC encapsulation layouts, ETSI's dac3/dec3 field tables) and against layouts derived by
// hand from the bit tables.  The hidden export test writes a set of files plus a manifest for tools/check/mp4_reference.py --selftest, which
// reads them with ffprobe/ffmpeg and mutagen and with its own reader (the builder is not proven by the library).
#include "catch2/catch_amalgamated.hpp"

#include "support/matrix.hpp"
#include "support/mp4_builder.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

namespace mb = testsupport::mp4b;
namespace fs = std::filesystem;
using mb::Bytes;

namespace {

Bytes from_hex(const std::string& text) {
    Bytes out;
    int pending = -1;
    for (char c : text) {
        int v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else continue;
        if (pending < 0) {
            pending = v;
        } else {
            out.push_back(static_cast<std::byte>(pending * 16 + v));
            pending = -1;
        }
    }
    return out;
}
std::string hex(const Bytes& b) { return mb::hex_of(b); }
uint32_t be32_at(const Bytes& b, size_t at) {
    return (std::to_integer<uint32_t>(b[at]) << 24) | (std::to_integer<uint32_t>(b[at + 1]) << 16) | (std::to_integer<uint32_t>(b[at + 2]) << 8) | std::to_integer<uint32_t>(b[at + 3]);
}
std::string type_at(const Bytes& b, size_t at) {
    std::string s;
    for (size_t i = 0; i < 4; ++i) s += static_cast<char>(b[at + i]);
    return s;
}
Bytes slice(const Bytes& b, size_t from, size_t to) { return Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to)); }

struct Found {
    size_t start = 0, size = 0;   // the box including its header
    bool ok = false;
};
// The first box of `type` among the children of [from, to) (a plain walk of 32-bit sizes), descending through `containers`.
Found find_box(const Bytes& b, const std::string& type, size_t from, size_t to) {
    size_t at = from;
    while (at + 8 <= to) {
        const size_t size = be32_at(b, at);
        if (size < 8 || at + size > to) break;
        if (type_at(b, at + 4) == type) return Found{at, size, true};
        at += size;
    }
    return {};
}
Found find_path(const Bytes& b, std::initializer_list<const char*> path) {
    size_t from = 0, to = b.size();
    Found f;
    for (const char* t : path) {
        f = find_box(b, t, from, to);
        if (!f.ok) return f;
        from = f.start + 8;
        to = f.start + f.size;
    }
    return f;
}
Bytes payload_of(const Bytes& b, const Found& f) { return slice(b, f.start + 8, f.start + f.size); }

// Decodes an expandable length (7 bits per byte, bit 7 = another byte follows), up to 4 bytes.
std::pair<uint32_t, size_t> read_expandable(const Bytes& b, size_t at) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4; ++i) {
        const unsigned x = std::to_integer<unsigned>(b[at + i]);
        v = (v << 7) | (x & 0x7F);
        if ((x & 0x80) == 0) return {v, i + 1};
    }
    return {v, 4};
}

Bytes sample_bytes(unsigned seed, size_t n) {
    Bytes b;
    for (size_t i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((seed * 31 + i * 7) & 0xFF));
    return b;
}
mb::Sample sample_of(unsigned seed, size_t n, uint32_t duration = 1024) { return mb::Sample{sample_bytes(seed, n), duration}; }

mb::MovieSpec m4a(std::vector<mb::TrackSpec> tracks) {
    mb::MovieSpec m;
    m.ftyp = mb::FtypSpec{"M4A ", 0, {"M4A ", "mp42", "isom"}};
    m.tracks = std::move(tracks);
    return m;
}
mb::MovieSpec quicktime(std::vector<mb::TrackSpec> tracks) {
    mb::MovieSpec m;
    m.ftyp = mb::FtypSpec{"qt  ", 0x20040600, {"qt  "}};
    m.tracks = std::move(tracks);
    return m;
}
mb::MovieSpec isom(std::vector<mb::TrackSpec> tracks) {
    mb::MovieSpec m;
    m.ftyp = mb::FtypSpec{"isom", 512, {"isom", "iso2", "mp41"}};
    m.tracks = std::move(tracks);
    return m;
}
mb::MovieSpec gp3(std::vector<mb::TrackSpec> tracks) {
    mb::MovieSpec m;
    m.ftyp = mb::FtypSpec{"3gp6", 0x100, {"3gp6", "3gp4", "isom"}};
    m.tracks = std::move(tracks);
    return m;
}

mb::TrackSpec aac_lc(unsigned frames = 20) {
    mb::tracks::Aac a;
    a.frames = frames;
    return mb::tracks::aac(a);
}

// The bytes of a track's ranges, joined: they must be the samples in sample order.
Bytes bytes_of_ranges(const Bytes& file, const mb::ManifestTrack& t) {
    Bytes out;
    for (const mb::Range& r : t.ranges) mb::append(out, slice(file, static_cast<size_t>(r.offset), static_cast<size_t>(r.offset + r.size)));
    return out;
}
Bytes samples_joined(const mb::TrackSpec& t) {
    Bytes out;
    for (const mb::Sample& s : t.samples) mb::append(out, s.data);
    return out;
}

// the images made once by FFmpeg: ffmpeg -f lavfi -i color=c=red:s=8x8 -frames:v 1 -q:v 31 x.jpg (and blue 4x4 x.png, green 4x4 x.bmp)
const char* const kJpegHex =
    "ffd8ffe000104a46494600010200000100010000fffe00104c61766336322e32382e31303000ffdb004300083e3e493e49555555555555645d6468686864646464686868707070838383707070686870707c7c83838f93"
    "8f8787838793939b9b9bbabab2b2d9d9e0ffffffffc4004c0001010000000000000000000000000000000601010100000000000000000000000000000607100100000000000000000000000000000000110100000000"
    "000000000000000000000000ffc00011080008000803012200021100031100ffda000c03010002110311003f008b004d7f7fffd9";
const char* const kPngHex =
    "89504e470d0a1a0a0000000d49484452000000040000000408020000002693092900000009704859730000000100000001004f25c4d60000001349444154789c636460f8c700032c70165e0e00323e010c7977051e00000000"
    "49454e44ae426082";
const char* const kBmpHex =
    "424d66000000000000003600000028000000040000000400000001001800000000003000000000000000000000000000000000000000007f00007f00007f00007f00007f00007f00007f00007f00007f00007f00007f00007f"
    "00007f00007f00007f00007f00";

}  // namespace

// ---- primitives and boxes

TEST_CASE("boxes: size, type, full box, 64-bit size and size 0", "[mp4][builder]") {
    CHECK(hex(mb::box("free", from_hex("0102"))) == "0000000A667265650102");
    CHECK(hex(mb::full_box("mvhd", 1, 0x000203, from_hex("AA"))) == "0000000D6D766864" "01000203" "AA");
    CHECK(hex(mb::large_box("mdat", from_hex("AABB"))) == "00000001" "6D646174" "0000000000000012" "AABB");   // 16 + 2 bytes in total
    CHECK(hex(mb::box_to_end("mdat", from_hex("AA"))) == "00000000" "6D646174" "AA");
    CHECK(hex(mb::terminator_atom()) == "0000000800000000");   // QTFF: size 8, type 0
    CHECK_THROWS(mb::box("abc"));
    // (c)nam as a type: the byte 0xA9
    CHECK(hex(mb::box(mb::cc("nam"))) == "00000008A96E616D");
    CHECK(mb::key_text(mb::cc("nam")) == "\xC2\xA9nam");
}

TEST_CASE("the packed language of ISO 639-2/T: jpn = 0x2A0E", "[mp4][builder]") {
    // QTFF "Language code values": ((c1-0x60)<<10)|((c2-0x60)<<5)|(c3-0x60); 'j' = 10, 'p' = 16, 'n' = 14 -> 0x2800 | 0x0200 | 0x000E
    CHECK(mb::pack_language("jpn") == 0x2A0E);
    CHECK(mb::pack_language("und") == 0x55C4);
    CHECK(mb::pack_language("eng") == 0x15C7);
    // and in an mdhd: ... timescale, duration, language, quality
    const Bytes m = mb::mdhd(0, 44100, 1000, mb::pack_language("jpn"));
    CHECK(hex(slice(m, m.size() - 4, m.size())) == "2A0E0000");
    CHECK(m.size() == 32);
    const Bytes m1 = mb::mdhd(1, 44100, 1000, mb::pack_language("jpn"));
    CHECK(m1.size() == 44);
    CHECK(hex(slice(m1, m1.size() - 4, m1.size())) == "2A0E0000");
}

// ---- headers

TEST_CASE("mvhd tkhd mdhd: v0 and v1 sizes and fields", "[mp4][builder]") {
    CHECK(mb::mvhd(0, 1000, 5000, 2).size() == 108);   // QTFF "Movie header atom": 8 + 4 + 96
    CHECK(mb::mvhd(1, 1000, 5000, 2).size() == 120);
    CHECK(mb::tkhd(0, 3, 1, 5000).size() == 92);
    CHECK(mb::tkhd(1, 3, 1, 5000).size() == 104);
    const Bytes v1 = mb::mvhd(1, 600, 0x100000000ull, 7);
    CHECK(hex(slice(v1, 12 + 16, 12 + 16 + 4)) == "00000258");                            // timescale
    CHECK(hex(slice(v1, 12 + 20, 12 + 28)) == "0000000100000000");                       // 64-bit duration
    CHECK(be32_at(v1, v1.size() - 4) == 7);                                              // next track ID
}

TEST_CASE("hdlr: ISO form (NUL terminated name) and QuickTime form (counted name)", "[mp4][builder]") {
    const Bytes iso = mb::hdlr_iso("soun", "SoundHandler");
    CHECK(be32_at(iso, 0) == 8 + 4 + 4 + 4 + 12 + 13);
    CHECK(hex(slice(iso, 8, 20)) == "00000000" "00000000" "736F756E");   // version/flags, pre_defined, handler_type
    CHECK(iso.back() == std::byte{0});
    const Bytes qt = mb::hdlr_qt("soun", "Sound");
    CHECK(hex(slice(qt, 12, 20)) == "6D686C72" "736F756E");   // 'mhlr' then the subtype
    CHECK(be32_at(qt, 0) == 8 + 4 + 4 + 4 + 12 + 1 + 5);
    CHECK(qt[qt.size() - 6] == std::byte{5});   // the count byte
    // the iTunes metadata handler, as FFmpeg writes it: 0, 0, 'mdir', 'appl', 0, 0, 0x00 -> 33 bytes
    CHECK(mb::hdlr_meta("mdir", true).size() == 33);
    CHECK(hex(slice(mb::hdlr_meta("mdir", true), 16, 24)) == "6D646972" "6170706C");
}

// ---- sample tables

TEST_CASE("elst, sgpd and sbgp: Apple's example sizes", "[mp4][builder]") {
    // QTFF Appendix G, "Representing encoder delay explicitly": the elst is 28 bytes, the sgpd 26 bytes.
    const Bytes e = mb::elst(0, {mb::Edit{240000, 2112, 0x10000}});
    CHECK(e.size() == 28);
    CHECK(hex(e) == "0000001C" "656C7374" "00000000" "00000001" "0003A980" "00000840" "00010000");
    const Bytes g = mb::sgpd_roll();
    CHECK(g.size() == 26);
    CHECK(hex(g) == "0000001A" "73677064" "01000000" "726F6C6C" "00000002" "00000001" "FFFF");
    // The example gives the sbgp 22 bytes; its own field list (type, entry count, sample count, group description index after the full box
    // header) and the ISO box add up to 28.  The builder writes the 28 (see the questions in the report).
    const Bytes s = mb::sbgp_roll(237);
    CHECK(s.size() == 28);
    CHECK(hex(s) == "0000001C" "73626770" "00000000" "726F6C6C" "00000001" "000000ED" "00000001");
    // version 1 elst: u64 duration, s64 media time; an empty edit has media time -1
    const Bytes e1 = mb::elst(1, {mb::Edit{1000, -1, 0x10000}, mb::Edit{5000, 0, 0x10000}});
    CHECK(e1.size() == 12 + 4 + 2 * 20);
    CHECK(hex(slice(e1, 16, 36)) == "00000000000003E8" "FFFFFFFFFFFFFFFF" "00010000");
}

TEST_CASE("stsz, stz2, stts, stsc, stco, co64 layouts", "[mp4][builder]") {
    CHECK(hex(mb::stsz_table({10, 20})) == "0000001C" "7374737A" "00000000" "00000000" "00000002" "0000000A" "00000014");
    CHECK(hex(mb::stsz_constant(6, 3)) == "00000014" "7374737A" "00000000" "00000006" "00000003");
    // stz2: reserved u24, field_size u8, count u32, then packed MSB first; two 4-bit sizes per byte, the high nibble first, padded
    CHECK(hex(mb::stz2(4, {1, 2, 3})) == "00000016" "73747A32" "00000000" "00000004" "00000003" "1230");
    CHECK(hex(mb::stz2(8, {1, 2})) == "00000016" "73747A32" "00000000" "00000008" "00000002" "0102");
    CHECK(hex(mb::stz2(16, {258})) == "00000016" "73747A32" "00000000" "00000010" "00000001" "0102");
    CHECK(hex(mb::stco({100, 200})) == "00000018" "7374636F" "00000000" "00000002" "00000064" "000000C8");
    CHECK(hex(mb::co64({0x100000000ull})) == "00000018" "636F3634" "00000000" "00000001" "0000000100000000");
    CHECK(hex(mb::stts({{3, 1024}, {1, 500}})) == "00000020" "73747473" "00000000" "00000002" "00000003" "00000400" "00000001" "000001F4");
}

TEST_CASE("the chunking plan becomes the stsc runs", "[mp4][builder]") {
    mb::TrackSpec t = aac_lc();
    t.samples.clear();
    for (unsigned i = 0; i < 7; ++i) t.samples.push_back(sample_of(i, 5));
    t.chunk_plan = {3};   // chunks of 3, 3 and 1
    mb::MovieSpec m = m4a({t});
    const mb::Built b = mb::file_of(m);
    const Found f = find_path(b.bytes, {"moov", "trak", "mdia", "minf", "stbl", "stsc"});
    REQUIRE(f.ok);
    // entry 1: from chunk 1, 3 samples per chunk; entry 2: from chunk 3, 1 sample per chunk (the run changes where the count changes)
    CHECK(hex(payload_of(b.bytes, f)) == "00000000" "00000002" "00000001" "00000003" "00000001" "00000003" "00000001" "00000001");
    // one chunk offset per chunk
    const Found co = find_path(b.bytes, {"moov", "trak", "mdia", "minf", "stbl", "stco"});
    REQUIRE(co.ok);
    CHECK(be32_at(b.bytes, co.start + 12) == 3);
    // an equal plan with the last value repeated: {2, 3} = 2, 3, 2
    t.chunk_plan = {2, 3};
    const mb::Built b2 = mb::file_of(m4a({t}));
    const Found f2 = find_path(b2.bytes, {"moov", "trak", "mdia", "minf", "stbl", "stsc"});
    CHECK(hex(payload_of(b2.bytes, f2)) == "00000000" "00000003" "00000001" "00000002" "00000001" "00000002" "00000003" "00000001" "00000003" "00000002" "00000001");
}

TEST_CASE("sample ranges: sample order, chunks of two tracks interleaved, joined where adjacent", "[mp4][builder]") {
    mb::TrackSpec a = aac_lc();
    a.samples.clear();
    for (unsigned i = 0; i < 6; ++i) a.samples.push_back(sample_of(i, 4 + i));
    a.chunk_plan = {2};
    mb::TrackSpec c = aac_lc();
    c.track_id = 2;
    c.samples.clear();
    for (unsigned i = 0; i < 4; ++i) c.samples.push_back(sample_of(100 + i, 3));
    c.chunk_plan = {2};
    mb::MovieSpec m = m4a({a, c});
    m.interleave = true;
    const mb::Built b = mb::file_of(m);
    REQUIRE(b.manifest.tracks.size() == 2);
    // chunk order: a0 c0 a1 c1 a2: the chunks of a are not adjacent, so a has three ranges, c two
    CHECK(b.manifest.tracks[0].ranges.size() == 3);
    CHECK(b.manifest.tracks[1].ranges.size() == 2);
    CHECK(bytes_of_ranges(b.bytes, b.manifest.tracks[0]) == samples_joined(a));
    CHECK(bytes_of_ranges(b.bytes, b.manifest.tracks[1]) == samples_joined(c));
    // consecutive in the file when the tracks are not interleaved: one range per track
    mb::MovieSpec n = m4a({a, c});
    const mb::Built b2 = mb::file_of(n);
    CHECK(b2.manifest.tracks[0].ranges.size() == 1);
    CHECK(bytes_of_ranges(b2.bytes, b2.manifest.tracks[0]) == samples_joined(a));
    // the offsets are absolute file offsets (digest 2.2): the first range starts after the mdat header
    CHECK(b2.manifest.tracks[0].ranges[0].offset > 8);
    CHECK(type_at(b2.bytes, static_cast<size_t>(b2.manifest.tracks[0].ranges[0].offset) - 4) == "mdat");
}

TEST_CASE("layouts: mdat first, several mdats, 64-bit and size-0 mdat, co64, stz2", "[mp4][builder]") {
    mb::TrackSpec t = aac_lc(12);
    t.chunk_plan = {3};
    for (int variant = 0; variant < 6; ++variant) {
        mb::TrackSpec x = t;
        mb::MovieSpec m = m4a({x});
        switch (variant) {
            case 0: m.mdat_first = true; break;
            case 1: m.mdat_count = 3; m.free_between = true; break;
            case 2: m.mdat_large = true; break;
            case 3: m.last_mdat_size0 = true; m.mdat_first = false; break;
            case 4: m.tracks[0].use_co64 = true; break;
            case 5: m.tracks[0].size_mode = mb::SizeMode::Stz2_4; break;
        }
        const mb::Built b = mb::file_of(m);
        CHECK(bytes_of_ranges(b.bytes, b.manifest.tracks[0]) == samples_joined(t));
        if (variant == 2) {   // the mdat header is size 1 + u64
            // walk the top level: a size of 1 is followed by the u64 size after the type
            size_t at = 0;
            bool seen = false;
            while (at + 8 <= b.bytes.size()) {
                uint64_t sz = be32_at(b.bytes, at);
                if (type_at(b.bytes, at + 4) == "mdat") {
                    CHECK(sz == 1);
                    sz = (uint64_t(be32_at(b.bytes, at + 8)) << 32) | be32_at(b.bytes, at + 12);
                    seen = true;
                } else if (sz == 1) {
                    sz = (uint64_t(be32_at(b.bytes, at + 8)) << 32) | be32_at(b.bytes, at + 12);
                }
                at += static_cast<size_t>(sz);
            }
            CHECK(seen);
        }
        if (variant == 3) {
            // the last box is an mdat of size 0 that extends to the end of the file
            size_t at = 0;
            size_t last = 0;
            while (at + 8 <= b.bytes.size()) {
                const size_t sz = be32_at(b.bytes, at);
                last = at;
                if (sz == 0) break;
                at += sz;
            }
            CHECK(type_at(b.bytes, last + 4) == "mdat");
            CHECK(be32_at(b.bytes, last) == 0);
        }
        if (variant == 4) CHECK(find_path(b.bytes, {"moov", "trak", "mdia", "minf", "stbl", "co64"}).ok);
        if (variant == 5) CHECK(find_path(b.bytes, {"moov", "trak", "mdia", "minf", "stbl", "stz2"}).ok);
    }
    // the size of an mdat-first file: the moov follows the mdat
    mb::MovieSpec first = m4a({t});
    first.mdat_first = true;
    const mb::Built f = mb::file_of(first);
    CHECK(find_box(f.bytes, "mdat", 0, f.bytes.size()).start < find_box(f.bytes, "moov", 0, f.bytes.size()).start);
}

// ---- esds, the expandable length and the AudioSpecificConfig

TEST_CASE("the expandable length: 7 bits per byte, round trips", "[mp4][builder]") {
    CHECK(hex(mb::expandable_length(0)) == "00");
    CHECK(hex(mb::expandable_length(5)) == "05");
    CHECK(hex(mb::expandable_length(127)) == "7F");
    CHECK(hex(mb::expandable_length(128)) == "8100");
    CHECK(hex(mb::expandable_length(300)) == "822C");              // 300 = 2 * 128 + 44
    CHECK(hex(mb::expandable_length(16383)) == "FF7F");
    CHECK(hex(mb::expandable_length(16384)) == "818000");
    CHECK(hex(mb::expandable_length(0x0FFFFFFF)) == "FFFFFF7F");
    CHECK(hex(mb::expandable_length(5, 4)) == "80808005");           // the 4-byte form FFmpeg writes
    CHECK_THROWS(mb::expandable_length(0x10000000));
    for (uint32_t v : {0u, 1u, 126u, 127u, 128u, 129u, 255u, 256u, 16383u, 16384u, 16385u, 2097151u, 2097152u, 268435455u}) {
        for (unsigned at_least : {1u, 2u, 4u}) {
            const Bytes b = mb::expandable_length(v, at_least);
            const auto [back, used] = read_expandable(b, 0);
            CHECK(back == v);
            CHECK(used == b.size());
            CHECK(b.size() >= at_least);
        }
    }
}

TEST_CASE("esds: descriptors, the 4-byte lengths, the ES flags", "[mp4][builder]") {
    mb::EsdsSpec s;
    s.avg_bitrate = 128000;
    s.max_bitrate = 160000;
    s.buffer_size = 6144;
    s.decoder_specific_info = from_hex("1210");
    const Bytes e = mb::esds(s);
    // version/flags, ES_Descriptor(0x03): ES_ID 0, flags 0, DecoderConfig(0x04): OTI 0x40, stream type 5 (0x15), buffer, max, avg, DSI(0x05) 1210, SLConfig(0x06) 02
    CHECK(hex(mb::Bytes(e.begin() + 8, e.end())) ==
          "00000000" "03" "19" "0000" "00" "04" "11" "40" "15" "001800" "00027100" "0001F400" "05" "02" "1210" "06" "01" "02");
    s.length_bytes = 4;
    const Bytes e4 = mb::esds(s);
    CHECK(hex(slice(e4, 12, 16)) == "03808080");
    CHECK(e4.size() == e.size() + 3 * 4);   // four descriptors, three more bytes each
    // dependsOn, URL and OCR fields
    mb::EsdsSpec t;
    t.depends_on_es_id = 7;
    t.url = "ab";
    t.ocr_es_id = 9;
    t.priority = 3;
    const Bytes ef = mb::esds(t);
    CHECK(hex(slice(ef, 14, 24)) == "0000" "E3" "0007" "02" "6162" "0009");
}

TEST_CASE("AudioSpecificConfig: bit layouts derived by hand", "[mp4][builder]") {
    // AAC-LC, 44.1 kHz, stereo: aot 2 = 00010, frequency index 4 = 0100, channel configuration 2 = 0010, GASpecificConfig 000
    //   00010 0100 0010 000 -> 0001 0010 0001 0000 -> 0x12 0x10
    mb::Asc lc;
    CHECK(hex(mb::asc(lc)) == "1210");
    // explicit rate 50000 Hz (0xC350): aot 00010, index 1111, 24 bits 000000001100001101010000, channels 0010, GA 000 (40 bits)
    //   0001 0111 | 1000 0000 | 0110 0001 | 1010 1000 | 0001 0000 -> 17 80 61 A8 10
    mb::Asc explicit_rate;
    explicit_rate.rate = 50000;
    CHECK(hex(mb::asc(explicit_rate)) == "178061A810");
    mb::Asc forced;
    forced.force_explicit_rate = true;   // 44100 = 0xAC44 written explicitly: 00010 1111 000000001010110001000100 0010 000
    //   0001 0111 | 1000 0000 | 0101 0110 | 0010 0010 | 0001 0000 -> 17 80 56 22 10
    CHECK(hex(mb::asc(forced)) == "1780562210");
    // HE-AAC, hierarchical: aot 5 = 00101, core rate 22050 (index 7 = 0111), channels 0010, extension rate 44100 (0100), core aot 2 (00010), GA 000
    //   00101 0111 0010 0100 00010 000 (25 bits) -> 0010 1011 | 1001 0010 | 0000 1000 | 0 -> 2B 92 08 00
    mb::Asc he;
    he.aot = 2;
    he.rate = 22050;
    he.signalling = mb::AscSignalling::Hierarchical;
    he.sbr = true;
    he.ext_rate = 44100;
    CHECK(hex(mb::asc(he)) == "2B920800");
    // HE-AAC v2, hierarchical: aot 29 = 11101, core rate 22050 (0111), channels 1 (0001), extension rate 44100 (0100), core aot 2, GA
    //   11101 0111 0001 0100 00010 000 -> 1110 1011 | 1000 1010 | 0000 1000 | 0 -> EB 8A 08 00
    mb::Asc ps = he;
    ps.channel_config = 1;
    ps.ps = true;
    CHECK(hex(mb::asc(ps)) == "EB8A0800");
    // HE-AAC, backward compatible (sync extension 0x2B7): aot 2, core rate 22050, channels 2, GA 000 (16 bits: 0001 0011 1001 0000), then
    //   0x2B7 = 010 1011 0111 (11 bits), extension aot 5 = 00101, sbrPresentFlag 1, extension rate 44100 = 0100:
    //   01010110 11100101 10100 -> 56 E5 A0 -> 13 90 56 E5 A0
    mb::Asc bc = he;
    bc.signalling = mb::AscSignalling::Backward;
    CHECK(hex(mb::asc(bc)) == "139056E5A0");
    // ... with parametric stereo: after the extension rate, 0x548 = 101 0100 1000 (11 bits) and psPresentFlag 1
    //   13 90 | 0x2B7 00101 1 0100 0x548 1 -> 0001001110010000 01010110111 00101 1 0100 10101001000 1
    //   = 00010011 10010000 01010110 11100101 10100101 01001000 1 -> 13 90 56 E5 A5 48 80
    mb::Asc bps = bc;
    bps.ps = true;
    CHECK(hex(mb::asc(bps)) == "139056E5A54880");
    // an audio object type of 32 or more uses the escape: 31 = 11111 then (aot - 32) in 6 bits; USAC (42): 11111 001010, 44100 0100, stereo 0010
    //   1111 1001 | 0100 1000 | 010 -> F9 48 40
    mb::Asc usac;
    usac.aot = 42;
    CHECK(hex(mb::asc(usac)) == "F94840");
}

TEST_CASE("AudioSpecificConfig: program config element with channel configuration 0", "[mp4][builder]") {
    mb::Asc a;
    a.channel_config = 0;
    mb::Pce p;
    p.front = {{true, 0}};   // one channel pair element
    a.pce = p;
    // 15 bits (aot, rate, channel configuration 0, GA) + the PCE: 4+2+4+4+4+4+2+3+4+1+1+1 = 34 bits, 5 bits for the pair, alignment, 8 bits comment length
    const Bytes bytes = mb::asc(a);
    CHECK(bytes.size() == 8);
    CHECK(p.channels() == 2);
    CHECK_THROWS(mb::asc(mb::Asc{.channel_config = 0}));
}

TEST_CASE("dac3 and dec3: ETSI TS 102 366 F.4 field tables", "[mp4][builder]") {
    // fscod 0 (48 kHz), bsid 8, bsmod 0, acmod 7 (3/2), lfeon 1, bit_rate_code 14 (384 kbit/s), reserved 5 bits:
    //   00 01000 000 111 1 01110 00000 -> 0001 0000 | 0011 1101 | 1100 0000 -> 10 3D C0
    mb::Dac3 d;
    CHECK(hex(mb::dac3(d)) == "0000000B" "64616333" "103DC0");
    // dec3: data_rate 640 (13 bits 0001010000000), num_ind_sub 0 (3 bits), then fscod 0, bsid 16, reserved, asvc 0, bsmod 0, acmod 7, lfeon 1,
    // reserved 3, num_dep_sub 0, reserved 1
    //   0001010000000 000 | 00 10000 0 0 000 111 1 000 0000 0 -> 14 00 | 20 0F 00
    CHECK(hex(mb::dec3(640, {mb::Dec3Sub{}})) == "0000000D" "64656333" "1400" "200F00");
    // with a dependent substream: num_dep_sub 1 and chan_loc 9 bits (0x001): ... 0001 | 000000001 (the byte-aligned record is 32 bits)
    mb::Dec3Sub dep;
    dep.num_dep_sub = 1;
    dep.chan_loc = 1;
    const Bytes withdep = mb::dec3(768, {dep});
    CHECK(withdep.size() == 8 + 2 + 4);
}

TEST_CASE("dOps (big endian), dfLa and the ALAC cookie: the published layouts", "[mp4][builder]") {
    // Opus encapsulation: Version 0, OutputChannelCount 2, PreSkip 312 (0x0138), InputSampleRate 48000 (0xBB80), OutputGain 0, family 0 - all big endian
    mb::Dops d;
    CHECK(hex(mb::dops(d)) == "00000013" "644F7073" "00" "02" "0138" "0000BB80" "0000" "00");
    mb::Dops five;
    five.channels = 6;
    five.family = 1;
    five.stream_count = 4;
    five.coupled_count = 2;
    five.mapping = {0, 4, 1, 2, 3, 5};
    five.gain = -256;
    CHECK(hex(mb::dops(five)) == "0000001B" "644F7073" "00" "06" "0138" "0000BB80" "FF00" "01" "04" "02" "000401020305");
    // FLAC encapsulation: dfLa is a FULL box (version 0), then the metadata blocks: 0x80 (last, STREAMINFO) 000022 + 34 bytes
    testsupport::flacb::StreamInfo si;
    si.rate = 48000;
    si.channels = 2;
    si.bits = 16;
    si.total_samples = 96000;
    const Bytes dfla = mb::dfla({testsupport::flacb::streaminfo_block(si)});
    CHECK(dfla.size() == 8 + 4 + 4 + 34);
    CHECK(hex(slice(dfla, 8, 16)) == "00000000" "80000022");
    CHECK(hex(slice(dfla, 4, 8)) == "64664C61");
    // the ALAC cookie: 24 bytes; the box is 36 bytes, 60 with the channel layout info
    mb::AlacCookie c;
    c.sample_rate = 44100;
    CHECK(mb::alac_cookie(c).size() == 24);
    CHECK(hex(mb::alac_cookie(c)) == "00001000" "00" "10" "28" "0A" "0E" "02" "00FF" "00000000" "00000000" "0000AC44");
    CHECK(mb::alac_box(c).size() == 36);
    const Bytes withlayout = mb::alac_box(c, (101u << 16) | 2u);   // kALACChannelLayoutTag_Stereo
    CHECK(withlayout.size() == 60);
    CHECK(hex(slice(withlayout, 36, 60)) == "00000018" "6368616E" "00000000" "00650002" "00000000" "00000000");
}

TEST_CASE("sample entries: ISO 36 bytes, QuickTime v1 +16, v2 72 bytes", "[mp4][builder]") {
    CHECK(mb::audio_entry("mp4a", 2, 16, 44100u << 16).size() == 36);
    CHECK(hex(mb::audio_entry("mp4a", 2, 16, 44100u << 16)) ==
          "00000024" "6D703461" "000000000000" "0001" "0000" "0000" "00000000" "0002" "0010" "0000" "0000" "AC440000");
    CHECK(mb::qt_audio_entry_v1("twos", 2, 16, 0, 44100u << 16, 1, 2, 4, 2).size() == 52);
    CHECK(mb::qt_audio_entry_v2("lpcm", 44100.0, 2, 16, 0xC, 4, 1).size() == 72);
    const Bytes v2 = mb::qt_audio_entry_v2("lpcm", 44100.0, 2, 16, 0xC, 4, 1);
    CHECK(hex(slice(v2, 16, 24)) == "0002" "0000" "00000000");       // version 2, revision, vendor
    CHECK(hex(slice(v2, 24, 36)) == "0003" "0010" "FFFE" "0000" "00010000");   // always3, always16, alwaysMinus2, always0, always65536
    CHECK(be32_at(v2, 36) == 72);                                    // sizeOfStructOnly
    CHECK(hex(slice(v2, 40, 48)) == "40E5888000000000");            // 44100.0 as a big endian float64
    CHECK(be32_at(v2, 48) == 2);                                     // numAudioChannels
    CHECK(be32_at(v2, 52) == 0x7F000000);
    CHECK(mb::rate_16_16(96000) == (65535u << 16));
}

// ---- metadata

TEST_CASE("ilst items and the data atom", "[mp4][builder]") {
    // data: size, 'data', version 0 + flags = the type code (24 bits), locale u32, value
    CHECK(hex(mb::data_atom(1, mb::text("Hi"))) == "00000012" "64617461" "00000001" "00000000" "4869");
    const mb::Part t = mb::text_item(mb::cc("nam"), "Hi");
    CHECK(hex(t.bytes) == "0000001A" "A96E616D" "00000012" "64617461" "00000001" "00000000" "4869");
    REQUIRE(t.tags.size() == 1);
    CHECK(t.tags[0].key == "\xC2\xA9nam");
    // trkn: type 0, 8 bytes u16 0, u16 track, u16 total, u16 0
    CHECK(hex(mb::trkn(3, 12).bytes) == "00000020" "74726B6E" "00000018" "64617461" "00000000" "00000000" "0000" "0003" "000C" "0000");
    CHECK(mb::trkn(3, 12).tags[0].value == "3/12");
    // disk: 6 bytes (or 8 with trailing zeros)
    CHECK(hex(mb::disk(1, 2).bytes) == "0000001E" "6469736B" "00000016" "64617461" "00000000" "00000000" "0000" "0001" "0002");
    CHECK(mb::disk(1, 2, true).bytes.size() == 0x20);
    // gnre: 2 bytes, the ID3v1 index + 1
    CHECK(hex(mb::gnre(18).bytes) == "0000001A" "676E7265" "00000012" "64617461" "00000000" "00000000" "0012");
    // freeform: mean, name, data
    const mb::Part f = mb::freeform_text("com.apple.iTunes", "ISRC", "USAAA1234567");
    CHECK(f.tags[0].key == "----:com.apple.iTunes:ISRC");
    CHECK(type_at(f.bytes, 4) == "----");
    CHECK(mb::mean_atom("com.apple.iTunes").size() == 12 + 16);
    CHECK(type_at(f.bytes, 12) == "mean");
}

TEST_CASE("meta: the QuickTime form has no version/flags, the ISO form has", "[mp4][builder]") {
    const mb::Part iso = mb::itunes_meta({mb::text_item(mb::cc("nam"), "x")});
    CHECK(type_at(iso.bytes, 4) == "meta");
    CHECK(hex(slice(iso.bytes, 8, 12)) == "00000000");
    CHECK(type_at(iso.bytes, 16) == "hdlr");   // after the version/flags: size, 'hdlr'
    const mb::Part qt = mb::mdta_meta({mb::MdtaKey{"mdta", "com.apple.quicktime.title"}}, {mb::mdta_text(1, "com.apple.quicktime.title", "x")});
    CHECK(type_at(qt.bytes, 4) == "meta");
    CHECK(type_at(qt.bytes, 12) == "hdlr");    // directly after the header
    // keys: version/flags, count, then {size (with these 8 bytes), namespace, value}
    CHECK(hex(mb::keys_atom({mb::MdtaKey{"mdta", "ab"}})) == "0000001A" "6B657973" "00000000" "00000001" "0000000A" "6D647461" "6162");
    // the ilst item of an mdta is typed by the 1-based key index
    CHECK(type_at(mb::mdta_text(2, "k", "v").bytes, 4) == std::string("\0\0\0\2", 4));
}

TEST_CASE("QuickTime user data text items, 3GPP asset boxes, ID32", "[mp4][builder]") {
    // (c)nam: per string u16 size (the text alone), u16 language, the text; the second string has the Macintosh language 5 (Swedish) and the
    // Mac Roman byte 0x8E (e acute)
    const mb::Part u = mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Hi"), mb::qt_string_mac(5, from_hex("8E"), "\xC3\xA9")});
    CHECK(hex(u.bytes) == "00000013" "A96E616D" "0002" "15C7" "4869" "0001" "0005" "8E");
    REQUIRE(u.tags.size() == 2);
    CHECK(u.tags[1].lang == "mac:5");
    CHECK(u.tags[1].value == "\xC3\xA9");
    // 3GPP: a full box, the packed language, a NUL terminated string (UTF-16 with a BOM on request)
    CHECK(hex(mb::asset_text("titl", "eng", "Hi").bytes) == "00000011" "7469746C" "00000000" "15C7" "486900");
    CHECK(hex(mb::asset_text("titl", "eng", "Hi", true, u"Hi").bytes) == "00000016" "7469746C" "00000000" "15C7" "FEFF" "00480069" "0000");
    CHECK(hex(mb::asset_yrrc(2026).bytes) == "0000000E" "79727263" "00000000" "07EA");
    CHECK(hex(mb::asset_urat(40).bytes) == "00000010" "75726174" "00000000" "00000028");
    CHECK(mb::asset_albm("eng", "A", 3).tags.size() == 2);
    // ID32: a full box, pad + language, a complete ID3v2 tag
    const mb::Bytes tag = mb::id3v2_text_tag({{"TIT2", "T"}});
    const mb::Part id = mb::id32_box("eng", tag, {mb::Tag{"", "TIT2", "T", ""}});
    CHECK(type_at(id.bytes, 4) == "ID32");
    CHECK(hex(slice(id.bytes, 12, 14)) == "15C7");
    CHECK(type_at(id.bytes, 14) == std::string("ID3\x03"));
    CHECK(id.tags[0].kind == "id32");
}

TEST_CASE("chpl layouts", "[mp4][builder]") {
    const mb::Part v1 = mb::chpl(1, {mb::Chap{0, "A"}, mb::Chap{1500, "Bc"}});
    // version 1: 4 reserved bytes, a u8 count, then {u64 in 100 ns, u8 length, title}
    CHECK(hex(v1.bytes) == "00000026" "6368706C" "01000000" "00000000" "02" "0000000000000000" "01" "41" "0000000000E4E1C0" "02" "4263");
    const mb::Part v0 = mb::chpl(0, {mb::Chap{0, "A"}});
    CHECK(hex(v0.bytes) == "00000017" "6368706C" "00000000" "01" "0000000000000000" "01" "41");
    CHECK(v1.chapters.size() == 2);
}

// ---- fragments written from the same builder: the three base offset rules, the tfhd/trex defaults, every trun flag

TEST_CASE("fragments: ranges in sample order for every base offset rule", "[mp4][builder]") {
    for (mb::BaseMode base : {mb::BaseMode::Explicit, mb::BaseMode::DefaultBaseIsMoof, mb::BaseMode::Implicit}) {
        mb::TrackSpec t = aac_lc(10);
        mb::MovieSpec m = isom({t});
        for (unsigned f = 0; f < 3; ++f) {
            mb::FragmentSpec fr;
            fr.sequence = f + 1;
            mb::TrafSpec tf;
            tf.track_index = 0;
            tf.base = base;
            mb::RunSpec r;
            r.count = f < 2 ? 4 : 2;
            tf.runs = {r};
            fr.trafs = {tf};
            m.fragments.push_back(fr);
        }
        const mb::Built b = mb::file_of(m);
        CHECK(bytes_of_ranges(b.bytes, b.manifest.tracks[0]) == samples_joined(t));
        CHECK(b.manifest.fragmented);
        // with one fragment per mdat directly behind its moof the samples are not adjacent across fragments (a moof lies between)
        CHECK(b.manifest.tracks[0].ranges.size() == 3);
        // tfhd flags: explicit base 0x1, default-base-is-moof 0x20000, neither: 0
        const Found moof = find_box(b.bytes, "moof", 0, b.bytes.size());
        REQUIRE(moof.ok);
        const Found tfhd = find_path(slice(b.bytes, moof.start, moof.start + moof.size), {"moof", "traf", "tfhd"});
        REQUIRE(tfhd.ok);
        const Bytes moof_bytes = slice(b.bytes, moof.start, moof.start + moof.size);
        const uint32_t flags = be32_at(moof_bytes, tfhd.start + 8) & 0xFFFFFF;
        CHECK(flags == (base == mb::BaseMode::Explicit ? 0x1u : base == mb::BaseMode::DefaultBaseIsMoof ? 0x20000u : 0u));
    }
}

TEST_CASE("trun: the optional fields follow the flags in the order duration, size, flags, composition offset", "[mp4][builder]") {
    mb::TrackSpec t = aac_lc(2);
    mb::MovieSpec m = isom({t});
    mb::FragmentSpec fr;
    mb::TrafSpec tf;
    mb::RunSpec r;
    r.count = 2;
    r.data_offset = true;
    r.first_sample_flags = 0x02000000;
    r.duration = r.size = r.flags = r.composition_offset = true;
    r.sample_flags = {0x11111111, 0x22222222};
    r.composition_offsets = {5, -3};
    r.version = 1;
    tf.runs = {r};
    fr.trafs = {tf};
    m.fragments = {fr};
    const mb::Built b = mb::file_of(m);
    const Bytes moof = payload_of(b.bytes, find_box(b.bytes, "moof", 0, b.bytes.size()));
    // find the trun inside the moof payload
    size_t at = 0;
    for (; at + 4 <= moof.size(); ++at)
        if (type_at(moof, at) == "trun") break;
    REQUIRE(at + 4 < moof.size());
    // after the type: version 1 + flags 0x000F05 (data offset 0x1, first sample flags 0x4, duration 0x100, size 0x200, flags 0x400, cto 0x800)
    CHECK(hex(slice(moof, at + 4, at + 8)) == "01000F05");
    CHECK(be32_at(moof, at + 8) == 2);                                // sample count
    CHECK(be32_at(moof, at + 16) == 0x02000000);                      // the first sample flags follow the data offset
    // sample 1: duration 1024, size 6, flags, composition offset
    CHECK(hex(slice(moof, at + 20, at + 36)) == "00000400" "00000006" "11111111" "00000005");
    CHECK(hex(slice(moof, at + 36, at + 52)) == "00000400" "00000006" "22222222" "FFFFFFFD");
}

TEST_CASE("the tfhd defaults and trex fill what a run leaves out", "[mp4][builder]") {
    mb::TrackSpec t = aac_lc(6);
    t.trex_duration = 1024;
    t.trex_size = 6;
    mb::MovieSpec m = isom({t});
    mb::FragmentSpec fr;
    mb::TrafSpec tf;
    mb::RunSpec r;
    r.count = 6;
    r.duration = r.size = false;
    tf.runs = {r};
    fr.trafs = {tf};
    m.fragments = {fr};
    CHECK_NOTHROW(mb::file_of(m));
    m.tracks[0].trex_size = 7;   // a sample that differs from the default must not be left out
    CHECK_THROWS(mb::file_of(m));
}

TEST_CASE("sidx and mfra", "[mp4][builder]") {
    mb::TrackSpec t = aac_lc(8);
    mb::MovieSpec m = isom({t});
    for (unsigned f = 0; f < 2; ++f) {
        mb::FragmentSpec fr;
        fr.sequence = f + 1;
        mb::TrafSpec tf;
        mb::RunSpec r;
        r.count = 4;
        tf.runs = {r};
        fr.trafs = {tf};
        m.fragments.push_back(fr);
    }
    m.fragment_options.sidx = true;
    m.fragment_options.mfra_tfra_version = 1;
    m.fragment_options.mehd_version = 1;
    const mb::Built b = mb::file_of(m);
    const Found sidx = find_box(b.bytes, "sidx", 0, b.bytes.size());
    REQUIRE(sidx.ok);
    // reference_ID, timescale, v0: earliest presentation time and first offset u32, reserved u16, reference_count u16, then 12 bytes per reference
    CHECK(sidx.size == 12 + 8 + 8 + 4 + 2 * 12);
    CHECK(b.manifest.sidx_refs.size() == 2);
    // the anchor is the first byte after the sidx: the first moof starts there (first_offset 0)
    CHECK(type_at(b.bytes, sidx.start + sidx.size + 4) == "moof");
    // mfro: the last 4 bytes of the file hold the size of the mfra
    const uint32_t mfra_size = be32_at(b.bytes, b.bytes.size() - 4);
    CHECK(type_at(b.bytes, b.bytes.size() - mfra_size + 4) == "mfra");
    CHECK(be32_at(b.bytes, b.bytes.size() - mfra_size) == mfra_size);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The export for tools/check/mp4_reference.py --selftest
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct Exporter {
    fs::path dir;
    std::vector<std::string> manifests;
    size_t count = 0;
    void put(const std::string& name, const mb::MovieSpec& spec, const std::function<void(mb::Manifest&)>& tweak = {}) {
        mb::Built b = mb::file_of(spec);
        b.manifest.name = name;
        if (tweak) tweak(b.manifest);
        std::ofstream out(dir / name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(b.bytes.data()), static_cast<std::streamsize>(b.bytes.size()));
        REQUIRE(out.good());
        manifests.push_back(mb::json::manifest_json(b.manifest));
        ++count;
    }
};

std::vector<mb::FragmentSpec> frag_plan(size_t track, size_t total, size_t per, mb::BaseMode base, int tfdt = 0, bool defaults = false) {
    std::vector<mb::FragmentSpec> out;
    size_t done = 0;
    unsigned seq = 1;
    while (done < total) {
        const size_t n = std::min(per, total - done);
        mb::FragmentSpec f;
        f.sequence = seq++;
        mb::TrafSpec tf;
        tf.track_index = track;
        tf.base = base;
        tf.tfdt_version = tfdt;
        mb::RunSpec r;
        r.count = n;
        if (defaults) {
            tf.default_duration = 1024;
            tf.default_size = 6;
            r.duration = r.size = false;
        }
        tf.runs = {r};
        f.trafs = {tf};
        out.push_back(f);
        done += n;
    }
    return out;
}

mb::Bytes img(const char* h) { return from_hex(h); }

}  // namespace

TEST_CASE("export MP4 files for the ffprobe, ffmpeg and mutagen self-check", "[.mp4-builder-export]") {
    const std::string dir = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    fs::create_directories(dir);
    Exporter out;
    out.dir = dir;
    using mb::tracks::Aac;
    using mb::tracks::Pcm;

    // ---- PCM in QuickTime (sound description versions 0, 1 and 2) and in an ISO file
    out.put("pcm_twos16_v0.mov", quicktime({mb::tracks::pcm(Pcm{.format = "twos"})}));
    out.put("pcm_twos16_v1.mov", quicktime({mb::tracks::pcm(Pcm{.format = "twos", .qt_version = 1})}));
    out.put("pcm_sowt16_v0.mov", quicktime({mb::tracks::pcm(Pcm{.format = "sowt"})}));
    out.put("pcm_sowt16_v1.mov", quicktime({mb::tracks::pcm(Pcm{.format = "sowt", .qt_version = 1})}));
    out.put("pcm_twos8_mono_v0.mov", quicktime({mb::tracks::pcm(Pcm{.format = "twos", .channels = 1, .bits = 8})}));
    out.put("pcm_raw8_v0.mov", quicktime({mb::tracks::pcm(Pcm{.format = "raw ", .bits = 8})}));
    out.put("pcm_in24_v1.mov", quicktime({mb::tracks::pcm(Pcm{.format = "in24", .bits = 24, .qt_version = 1})}));
    out.put("pcm_in32_v1.mov", quicktime({mb::tracks::pcm(Pcm{.format = "in32", .bits = 32, .qt_version = 1})}));
    out.put("pcm_fl32_v1.mov", quicktime({mb::tracks::pcm(Pcm{.format = "fl32", .bits = 32, .qt_version = 1})}));
    out.put("pcm_lpcm_v2_s16le.mov", quicktime({mb::tracks::pcm(Pcm{.format = "twos", .qt_version = 2, .little_endian = true})}));
    out.put("pcm_lpcm_v2_s16be.mov", quicktime({mb::tracks::pcm(Pcm{.format = "twos", .qt_version = 2})}));
    out.put("pcm_lpcm_v2_s24be.mov", quicktime({mb::tracks::pcm(Pcm{.format = "in24", .bits = 24, .qt_version = 2})}));
    out.put("pcm_lpcm_v2_s32le.mov", quicktime({mb::tracks::pcm(Pcm{.format = "in32", .bits = 32, .qt_version = 2, .little_endian = true})}));
    out.put("pcm_lpcm_v2_f32be.mov", quicktime({mb::tracks::pcm(Pcm{.format = "fl32", .bits = 32, .qt_version = 2})}));
    out.put("pcm_lpcm_v2_s16le_96000.mov", quicktime({mb::tracks::pcm(Pcm{.format = "twos", .rate = 96000, .qt_version = 2, .little_endian = true})}));
    {
        // six channels with a channel layout atom (MPEG 5.1 A = (121 << 16) | 6) behind the version 2 fixed part
        mb::TrackSpec t = mb::tracks::pcm(Pcm{.format = "twos", .channels = 6, .rate = 48000, .qt_version = 2, .little_endian = true});
        t.entries = {mb::qt_audio_entry_v2("lpcm", 48000.0, 6, 16, 0xC, 12, 1, mb::chan((121u << 16) | 6u))};
        out.put("pcm_lpcm_v2_6ch_chan.mov", quicktime({t}));
    }
    out.put("pcm_twos16_isom.mp4", isom({mb::tracks::pcm(Pcm{.format = "twos", .iso = true})}));
    out.put("pcm_twos16_chunks_of_one.mov", [&] {
        mb::TrackSpec t = mb::tracks::pcm(Pcm{.format = "twos", .frames = 50, .chunk_frames = 1});
        return quicktime({t});
    }());

    // ---- ALAC
    out.put("alac_16_stereo.m4a", m4a({mb::tracks::alac({})}));
    out.put("alac_24_stereo.m4a", m4a({mb::tracks::alac(mb::tracks::Alac{.bits = 24})}));
    out.put("alac_16_mono.m4a", m4a({mb::tracks::alac(mb::tracks::Alac{.channels = 1})}));
    out.put("alac_16_48000_short_last.m4a", m4a({mb::tracks::alac(mb::tracks::Alac{.rate = 48000, .frames_total = 9000, .frame_length = 4000})}));
    out.put("alac_16_stereo_layout.m4a", m4a({mb::tracks::alac(mb::tracks::Alac{.layout_tag = (101u << 16) | 2u})}));
    out.put("alac_quicktime_form.mov", quicktime({mb::tracks::alac(mb::tracks::Alac{.quicktime_form = true})}));
    out.put("alac_quicktime_form_layout.mov", quicktime({mb::tracks::alac(mb::tracks::Alac{.quicktime_form = true, .layout_tag = (101u << 16) | 2u})}));

    // ---- FLAC
    out.put("flac_16_stereo.mp4", isom({mb::tracks::flac({})}));
    out.put("flac_16_mono.mp4", isom({mb::tracks::flac(mb::tracks::Flac{.channels = 1})}));
    out.put("flac_24_stereo.mp4", isom({mb::tracks::flac(mb::tracks::Flac{.bits = 24, .rate = 48000})}));
    out.put("flac_16_96000.mp4", isom({mb::tracks::flac(mb::tracks::Flac{.rate = 96000})}));   // the entry holds 65535, STREAMINFO the truth

    // ---- AAC: sampling frequencies, object types, channel configurations
    out.put("aac_lc_44100_stereo.m4a", m4a({aac_lc()}));
    for (uint32_t rate : {96000u, 88200u, 64000u, 48000u, 32000u, 24000u, 22050u, 16000u, 12000u, 11025u, 8000u, 7350u}) {
        Aac a;
        a.config.rate = rate;
        a.rate = rate;
        out.put("aac_lc_rate_" + std::to_string(rate) + ".m4a", m4a({mb::tracks::aac(a)}));
    }
    {
        Aac a;
        a.config.rate = 50000;
        a.rate = 50000;
        out.put("aac_lc_rate_50000_explicit.m4a", m4a({mb::tracks::aac(a)}));
        Aac f;
        f.config.force_explicit_rate = true;
        out.put("aac_lc_rate_44100_forced_explicit.m4a", m4a({mb::tracks::aac(f)}));
    }
    for (unsigned aot : {1u, 3u, 4u}) {
        Aac a;
        a.config.aot = aot;
        out.put("aac_aot_" + std::to_string(aot) + ".m4a", m4a({mb::tracks::aac(a)}));
    }
    {
        Aac a;
        a.config.frame_length_flag = true;
        out.put("aac_frame_960.m4a", m4a({mb::tracks::aac(a)}));
        Aac d;
        d.config.depends_on_core = true;
        d.config.core_coder_delay = 100;
        out.put("aac_depends_on_core.m4a", m4a({mb::tracks::aac(d)}));
        Aac er;
        er.config.aot = 17;
        er.config.ep_config = 0;
        out.put("aac_er_lc.m4a", m4a({mb::tracks::aac(er)}));
        Aac ld;
        ld.config.aot = 23;
        ld.config.frame_length_flag = true;
        out.put("aac_er_ld.m4a", m4a({mb::tracks::aac(ld)}));
        // an audio object type of 32 or more is written with the escape 31 + (aot - 32): Layer-3 (34) has no further configuration
        Aac l3;
        l3.config.aot = 34;
        out.put("aac_aot_34_layer3_escape.m4a", m4a({mb::tracks::aac(l3)}), [](mb::Manifest& m) {
            m.ffprobe_note = "ffprobe maps AOT 34 to its own codec; only the demuxed rate and channels are compared";
        });
    }
    for (unsigned cfg = 1; cfg <= 7; ++cfg) {
        Aac a;
        a.config.channel_config = cfg;
        a.channels = cfg == 1 ? 1 : 2;
        out.put("aac_channel_config_" + std::to_string(cfg) + ".m4a", m4a({mb::tracks::aac(a)}));
    }
    {
        Aac pce2;
        pce2.config.channel_config = 0;
        mb::Pce p;
        p.front = {{true, 0}};
        pce2.config.pce = p;
        out.put("aac_pce_stereo.m4a", m4a({mb::tracks::aac(pce2)}));
        Aac pce51;
        pce51.config.channel_config = 0;
        mb::Pce q;
        q.front = {{false, 0}, {true, 1}};
        q.back = {{true, 2}};
        q.lfe = {0};
        pce51.config.pce = q;
        out.put("aac_pce_5_1.m4a", m4a({mb::tracks::aac(pce51)}));
    }
    // ---- AAC with SBR / PS signalling (the payload frames are silent LC frames; ffprobe reads the configuration)
    {
        Aac he;
        he.config.rate = 22050;
        he.config.signalling = mb::AscSignalling::Hierarchical;
        he.config.sbr = true;
        he.config.ext_rate = 44100;
        he.rate = 44100;
        he.frame_duration = 2048;
        out.put("aac_he_hierarchical.m4a", m4a({mb::tracks::aac(he)}));
        Aac hb = he;
        hb.config.signalling = mb::AscSignalling::Backward;
        out.put("aac_he_backward_2b7.m4a", m4a({mb::tracks::aac(hb)}));
        Aac h48 = he;
        h48.config.rate = 24000;
        h48.config.ext_rate = 48000;
        h48.rate = 48000;
        out.put("aac_he_hierarchical_48000.m4a", m4a({mb::tracks::aac(h48)}));
        Aac hx = he;
        hx.config.ext_rate_explicit = true;
        out.put("aac_he_hierarchical_explicit_ext_rate.m4a", m4a({mb::tracks::aac(hx)}));
        Aac ps = he;
        ps.config.channel_config = 1;
        ps.config.ps = true;
        ps.channels = 1;
        out.put("aac_hev2_hierarchical.m4a", m4a({mb::tracks::aac(ps)}));
        Aac pb = ps;
        pb.config.signalling = mb::AscSignalling::Backward;
        out.put("aac_hev2_backward_2b7_548.m4a", m4a({mb::tracks::aac(pb)}));
    }
    // ---- esds shapes, entries that disagree with the configuration, QuickTime packaging
    {
        Aac a;
        a.esds_four_byte_lengths = true;
        out.put("aac_esds_4byte_lengths.m4a", m4a({mb::tracks::aac(a)}));
        Aac e;
        e.entry_channels = 1;
        e.entry_bits = 8;
        e.entry_rate_field = 8000u << 16;
        out.put("aac_entry_disagrees_with_asc.m4a", m4a({mb::tracks::aac(e)}));
        Aac q;
        q.quicktime_wave = true;
        out.put("aac_quicktime_wave.mov", quicktime({mb::tracks::aac(q)}));
        Aac m2;
        m2.oti = 0x66;
        out.put("aac_oti_0x66.m4a", m4a({mb::tracks::aac(m2)}));
        mb::TrackSpec flags = aac_lc();
        mb::EsdsSpec es;
        es.es_id = 2;
        es.depends_on_es_id = 7;
        es.url = "";
        es.ocr_es_id = 9;
        es.priority = 3;
        es.avg_bitrate = 12000;
        es.decoder_specific_info = mb::asc(mb::Asc{});
        flags.entries = {mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::esds(es))};
        out.put("aac_esds_es_flags.m4a", m4a({flags}));
    }
    // ---- sample tables: chunking, sizes, offsets
    {
        mb::TrackSpec t = aac_lc(24);
        t.chunk_plan = {1};
        out.put("aac_chunks_of_1.m4a", m4a({t}));
        t.chunk_plan = {1, 2, 3, 4};
        out.put("aac_chunks_1_2_3_4_then_4.m4a", m4a({t}));
        t.chunk_plan = {24};
        out.put("aac_one_chunk.m4a", m4a({t}));
        t.chunk_plan = {5};
        t.use_co64 = true;
        out.put("aac_co64.m4a", m4a({t}));
        t.use_co64 = false;
        t.size_mode = mb::SizeMode::Constant;
        out.put("aac_stsz_constant.m4a", m4a({t}));
        t.size_mode = mb::SizeMode::Stz2_4;
        out.put("aac_stz2_4bit.m4a", m4a({t}));
        t.size_mode = mb::SizeMode::Stz2_8;
        out.put("aac_stz2_8bit.m4a", m4a({t}));
        t.size_mode = mb::SizeMode::Stz2_16;
        out.put("aac_stz2_16bit.m4a", m4a({t}));
        // varied sample sizes (the frames are repeated silence, padded with unreferenced bytes at the end of the sample)
        mb::TrackSpec v = aac_lc(10);
        for (size_t i = 0; i < v.samples.size(); ++i) mb::append(v.samples[i].data, mb::zeros(i));   // the decoder ignores bytes after the frame
        out.put("aac_stsz_table_varied.m4a", m4a({v}));
        v.size_mode = mb::SizeMode::Stz2_4;
        for (mb::Sample& s : v.samples) s.data.resize(6 + (&s - &v.samples[0]) % 5);
        out.put("aac_stz2_4bit_varied.m4a", m4a({v}));
        // 64-bit header versions
        mb::TrackSpec w = aac_lc();
        w.header_version = 1;
        w.elst_version = 1;
        w.edits = {mb::Edit{500, -1, 0x10000}, mb::Edit{464, 0, 0x10000}};
        mb::MovieSpec mw = m4a({w});
        mw.header_version = 1;
        out.put("aac_header_version_1.m4a", mw);
    }
    // ---- file layouts
    {
        mb::MovieSpec m = m4a({aac_lc(24)});
        m.tracks[0].chunk_plan = {4};
        m.mdat_first = true;
        out.put("aac_mdat_before_moov.m4a", m);
        m.mdat_first = false;
        m.mdat_count = 3;
        out.put("aac_three_mdats.m4a", m);
        m.free_between = true;
        out.put("aac_three_mdats_free.m4a", m);
        m.mdat_count = 1;
        m.free_between = false;
        m.mdat_large = true;
        out.put("aac_mdat_64bit_size.m4a", m);
        m.mdat_large = false;
        m.last_mdat_size0 = true;
        out.put("aac_mdat_size_0.m4a", m);
        m.last_mdat_size0 = false;
        m.ftyp.reset();
        out.put("aac_no_ftyp.m4a", m);
        mb::MovieSpec b = m4a({aac_lc(12)});
        b.ftyp = mb::FtypSpec{"M4B ", 0, {"M4B ", "mp42", "isom"}};
        out.put("aac_brand_m4b.m4b", b);
        b.ftyp = mb::FtypSpec{"mp42", 0, {"mp42", "isom"}};
        out.put("aac_brand_mp42.mp4", b);
        mb::TrackSpec video;
        video.track_id = 3;
        video.handler = "vide";
        video.timescale = 30;
        video.tkhd_flags = 3;
        video.entries = {mb::box("mp4v", mb::zeros(78))};
        video.samples = {sample_of(1, 20, 1), sample_of(2, 20, 1)};
        video.tkhd_width = 16;
        video.tkhd_height = 16;
        mb::MovieSpec av = m4a({aac_lc(12), video});
        av.interleave = true;
        out.put("aac_with_video_track.m4a", av, [](mb::Manifest& m2) { m2.ffprobe_note = "the video entry is a stub"; });
    }
    // ---- several tracks
    {
        mb::TrackSpec a = aac_lc(12);
        mb::TrackSpec b = aac_lc(8);
        b.track_id = 2;
        b.language = mb::pack_language("deu");
        mb::MovieSpec m = m4a({a, b});
        m.interleave = true;
        out.put("aac_two_audio_tracks.m4a", m);
        b.tkhd_flags = 2;   // not enabled
        mb::TrackSpec c = aac_lc(8);
        c.track_id = 3;
        c.tkhd_flags = 0;
        out.put("aac_second_track_disabled.m4a", m4a({a, b, c}));
    }
    // ---- edit lists and encoder delay (QTFF Appendix G): 40 AAC packets = 40960 samples, 2112 of delay, 576 remainder
    {
        mb::TrackSpec t = aac_lc(40);
        t.edits = {mb::Edit{40 * 1024 - 2112 - 576, 2112, 0x10000}};
        t.roll = true;
        mb::MovieSpec m = m4a({t});
        m.timescale = 44100;
        out.put("aac_edit_delay_2112_roll.m4a", m);
        mb::MovieSpec ms = m4a({t});
        ms.tracks[0].edits = {mb::Edit{(40 * 1024 - 2112 - 576) * 1000 / 44100, 2112, 0x10000}};   // the same in a movie timescale of 1000: 868 ms
        out.put("aac_edit_delay_movie_timescale_1000.m4a", ms);
        t.roll = false;
        mb::MovieSpec nr = m4a({t});
        nr.timescale = 44100;
        out.put("aac_edit_delay_no_roll.m4a", nr);
        t.elst_version = 1;
        nr.tracks = {t};
        out.put("aac_edit_delay_elst_v1.m4a", nr);
        t.elst_version = 0;
        t.edits = {mb::Edit{22050, -1, 0x10000}, mb::Edit{20000, 1024, 0x10000}};   // half a second of silence, then 20000 samples
        nr.tracks = {t};
        out.put("aac_empty_edit_then_edit.m4a", nr);
    }
    // ---- MP3 in MP4 and in QuickTime
    {
        testsupport::mpegb::FrameSpec f1;
        out.put("mp3_mpeg1_esds_0x6b.m4a", m4a({mb::tracks::mp3_esds(f1, 40)}));
        testsupport::mpegb::FrameSpec f2;
        f2.version = 2;
        f2.kbps = 64;
        f2.sample_rate = 22050;
        out.put("mp3_mpeg2_esds_0x69.m4a", m4a({mb::tracks::mp3_esds(f2, 40, 0x69)}));
        testsupport::mpegb::FrameSpec f3;
        f3.mode = 3;
        f3.kbps = 64;
        out.put("mp3_mono_esds.m4a", m4a({mb::tracks::mp3_esds(f3, 40)}));
        out.put("mp3_quicktime_dot_mp3.mov", quicktime({mb::tracks::mp3_qt(f1, 40)}));
    }
    // ---- AC-3, E-AC-3, Opus: configuration only
    {
        out.put("ac3_5_1_48000.mp4", isom({mb::tracks::ac3(mb::Dac3{})}));
        mb::Dac3 st;
        st.fscod = 1;
        st.acmod = 2;
        st.lfeon = 0;
        st.bit_rate_code = 10;
        out.put("ac3_stereo_44100.mp4", isom({mb::tracks::ac3(st)}));
        mb::Dac3 mono;
        mono.fscod = 2;
        mono.acmod = 1;
        mono.lfeon = 0;
        mono.bit_rate_code = 5;
        out.put("ac3_mono_32000.mp4", isom({mb::tracks::ac3(mono)}));
        out.put("eac3_5_1_48000.mp4", isom({mb::tracks::eac3(640, {mb::Dec3Sub{}}, 48000, 6)}));
        mb::Dec3Sub dep;
        dep.num_dep_sub = 1;
        dep.chan_loc = 1;
        dep.lfeon = 0;
        dep.acmod = 7;
        out.put("eac3_dependent_substream.mp4", isom({mb::tracks::eac3(768, {dep}, 48000, 7)}));
        mb::TrackSpec op = mb::tracks::opus(mb::Dops{});
        op.edits = {mb::Edit{9600 - 312, 312, 0x10000}};
        op.roll = true;
        mb::MovieSpec om = isom({op});
        om.timescale = 48000;
        out.put("opus_stereo_preskip_elst_roll.mp4", om);
        mb::Dops six;
        six.channels = 6;
        six.family = 1;
        six.stream_count = 4;
        six.coupled_count = 2;
        six.mapping = {0, 4, 1, 2, 3, 5};
        six.input_rate = 44100;
        six.gain = 256;
        out.put("opus_6ch_family1.mp4", isom({mb::tracks::opus(six)}));
    }
    // ---- iTunes metadata (moov/udta/meta, handler mdir)
    {
        auto with_meta = [&](const std::vector<mb::Part>& items, size_t padding = 0, bool iso_form = true) {
            mb::MovieSpec m = m4a({aac_lc()});
            m.moov_extra = mb::udta({mb::itunes_meta(items, padding, iso_form)});
            return m;
        };
        out.put("ilst_text.m4a",
                with_meta({mb::text_item(mb::cc("nam"), "Title \xC3\x9C\xC3\xAF \xE6\x97\xA5\xE6\x9C\xAC"), mb::text_item(mb::cc("ART"), "Artist"), mb::text_item(mb::cc("alb"), "Album"),
                           mb::text_item("aART", "Album Artist"), mb::text_item(mb::cc("wrt"), "Composer"), mb::text_item(mb::cc("day"), "2026-10-11"),
                           mb::text_item(mb::cc("gen"), "Genre"), mb::text_item(mb::cc("cmt"), "Comment"), mb::text_item(mb::cc("too"), "Encoder 1.0"),
                           mb::text_item(mb::cc("grp"), "Group"), mb::text_item(mb::cc("lyr"), "La la\nla"), mb::text_item("cprt", "(c) 2026"),
                           mb::text_item("desc", "Description"), mb::text_item("soal", "Sort Album"), mb::text_item("tvsh", "Show")},
                          64));
        out.put("ilst_numbers.m4a",
                with_meta({mb::trkn(3, 12), mb::disk(1, 2), mb::int_item("tmpo", 128, 2), mb::int_item("cpil", 1, 1), mb::int_item("pgap", 1, 1), mb::int_item("rtng", 1, 1),
                           mb::int_item("stik", 1, 1), mb::int_item("tvsn", 2, 4), mb::int_item("tves", 11, 4), mb::int_item("plID", 0x1122334455ll, 8), mb::int_item("akID", 1, 1),
                           mb::gnre(18)}));
        out.put("ilst_numbers_disk8_trkn_zero.m4a", with_meta({mb::trkn(0, 0), mb::disk(3, 5, true)}));
        out.put("ilst_data_types.m4a",
                with_meta({mb::text_item_utf16(mb::cc("nam"), u"UTF-16 Über", "UTF-16 \xC3\x9C" "ber"), mb::text_item("soal", "Sort Album", 4),
                           mb::text_item_utf16("soar", u"Sort Artist", "Sort Artist", 5), mb::text_item_untyped(mb::cc("alb"), "Untyped Album"), mb::int_item("tmpo", 120, 1, 21),
                           mb::int_item("tvsn", -5, 2, 21), mb::int_item("tves", 70000, 3, 21), mb::int_item("cnID", 123456789, 4, 21), mb::int_item("geID", 200, 1, 22),
                           mb::int_item("atID", 60000, 2, 22), mb::int_item("sfID", 3000000, 3, 22), mb::int_item("cmID", 4000000000ll, 4, 22),
                           mb::sized_int_item("sz65", -3, 65), mb::sized_int_item("sz66", -300, 66), mb::sized_int_item("sz67", -70000, 67),
                           mb::sized_int_item("sz74", -5000000000ll, 74), mb::sized_int_item("sz75", 200, 75), mb::sized_int_item("sz76", 60000, 76),
                           mb::sized_int_item("sz77", 4000000000ll, 77), mb::sized_int_item("sz78", 5000000000ll, 78), mb::float32_item("fl32", 4.5f, "4.5"),
                           mb::float64_item("fl64", 0.25, "0.25"), mb::binary_item("sjis", 3, from_hex("83418342")), mb::binary_item("unkn", 99, from_hex("010203"))}));
        out.put("ilst_covers.m4a", with_meta({mb::text_item(mb::cc("nam"), "Covers"),
                                              mb::covr({mb::Image{13, img(kJpegHex)}, mb::Image{14, img(kPngHex)}, mb::Image{27, img(kBmpHex)}, mb::Image{0, img(kPngHex)}})}));
        out.put("ilst_freeform.m4a",
                with_meta({mb::freeform_text("com.apple.iTunes", "iTunSMPB", " 00000000 00000840 000001C0 0000000000008000 00000000 00000000 00000000 00000000 00000000 00000000 00000000 00000000"),
                           mb::freeform_text("com.apple.iTunes", "replaygain_track_gain", "-6.50 dB"), mb::freeform_text("com.apple.iTunes", "replaygain_album_gain", "-7.25 dB"),
                           mb::freeform_text("com.apple.iTunes", "ISRC", "USAAA2600001"), mb::freeform_text("org.example", "Name \xC3\xA4", "Value"),
                           mb::freeform("com.apple.iTunes", "MULTI", {mb::data_atom(1, mb::text("one")), mb::data_atom(1, mb::text("two"))}, {"one", "two"})}));
        out.put("ilst_multi_value.m4a", with_meta({mb::text_item_multi(mb::cc("ART"), {"First", "Second"}), mb::text_item_multi(mb::cc("gen"), {"G1", "G2", "G3"})}));
        // the ilst of the other meta form (no version/flags) in the iTunes position: a deviation FFmpeg tolerates and mutagen does not
        {
            mb::MovieSpec q = with_meta({mb::text_item(mb::cc("nam"), "QT form")}, 0, false);
            // mutagen skips four bytes after every meta (digest 6.2) and so misreads the QuickTime form
            mb::for_tools(q.moov_extra, true, false);
            out.put("ilst_meta_quicktime_form.m4a", q);
        }
        // ilst at the position of a track
        mb::MovieSpec tr = m4a({aac_lc()});
        tr.tracks[0].extra = mb::udta({mb::itunes_meta({mb::text_item(mb::cc("nam"), "Track level")})});
        mb::for_tools(tr.tracks[0].extra, true, false);   // mutagen reads only moov/udta/meta/ilst
        out.put("ilst_in_trak_udta.m4a", tr);
    }
    // ---- QuickTime mdta metadata (moov/meta without version/flags, keys, ilst typed by key index)
    {
        const std::vector<mb::MdtaKey> keys = {{"mdta", "com.apple.quicktime.title"}, {"mdta", "com.apple.quicktime.artist"}, {"mdta", "com.apple.quicktime.album"},
                                               {"mdta", "com.apple.quicktime.author"}, {"mdta", "com.apple.quicktime.comment"}, {"mdta", "com.apple.quicktime.copyright"},
                                               {"mdta", "com.apple.quicktime.creationdate"}, {"mdta", "com.apple.quicktime.software"}, {"mdta", "com.apple.quicktime.artwork"},
                                               {"mdta", "com.apple.quicktime.rating.user"}, {"mdta", "com.apple.quicktime.location.ISO6709"}, {"udta", "\xA9" "nam"}};
        std::vector<mb::Part> items = {mb::mdta_text(1, keys[0].value, "QT Title \xC3\xA9"), mb::mdta_text(2, keys[1].value, "QT Artist"), mb::mdta_text(3, keys[2].value, "QT Album"),
                                       mb::mdta_text(4, keys[3].value, "QT Author"), mb::mdta_text(5, keys[4].value, "QT Comment"), mb::mdta_text(6, keys[5].value, "QT (c)"),
                                       mb::mdta_text(7, keys[6].value, "2026-10-11T12:00:00+0200"), mb::mdta_text(8, keys[7].value, "AG4 test"),
                                       mb::mdta_artwork(9, mb::Image{14, img(kPngHex)}),
                                       mb::mdta_item(10, keys[9].value, {mb::data_atom(23, mb::u32(0x40900000))}, {"4.5"}),
                                       mb::mdta_text(11, keys[10].value, "+52.5200+013.4050/"), mb::mdta_text(12, keys[11].value, "udta namespace")};
        mb::MovieSpec q = quicktime({mb::tracks::pcm(Pcm{})});
        q.moov_extra = mb::mdta_meta(keys, items);
        out.put("mdta_quicktime_moov.mov", q);
        mb::MovieSpec iso = isom({aac_lc()});
        iso.moov_extra = mb::mdta_meta(keys, items, true);
        out.put("mdta_iso_form_moov.mp4", iso);
        mb::MovieSpec tr = quicktime({mb::tracks::pcm(Pcm{})});
        tr.tracks[0].extra = mb::mdta_meta({keys[0], keys[1]}, {mb::mdta_text(1, keys[0].value, "Track Title"), mb::mdta_text(2, keys[1].value, "Track Artist")});
        mb::for_tools(tr.tracks[0].extra, false, false);   // FFmpeg reads the keys atom only in moov
        out.put("mdta_quicktime_trak.mov", tr);
        // an item whose key index has no key (an opaque item): it must not appear as a tag
        mb::MovieSpec bad = quicktime({mb::tracks::pcm(Pcm{})});
        mb::Part orphan;
        orphan.bytes = mb::box_n(7, mb::data_atom(1, mb::text("orphan")));
        bad.moov_extra = mb::mdta_meta({keys[0]}, {mb::mdta_text(1, keys[0].value, "Only"), orphan});
        out.put("mdta_item_without_key.mov", bad);
    }
    // ---- QuickTime user data text items, Macintosh and ISO languages
    {
        mb::MovieSpec q = quicktime({mb::tracks::pcm(Pcm{})});
        q.moov_extra = mb::udta({mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Title"), mb::qt_string_iso("deu", "Titel \xC3\xBC"), mb::qt_string_iso("jpn", "\xE3\x82\xBF\xE3\x82\xA4\xE3\x83\x88\xE3\x83\xAB")}),
                                  mb::qt_text_item(mb::cc("ART"), {mb::qt_string_mac(0, from_hex("4172746973748E"), "Artist\xC3\xA9")}),   // English, Mac Roman: e acute = 0x8E
                                  mb::qt_text_item(mb::cc("alb"), {mb::qt_string_mac(0x7FFF, from_hex("416C62756D"), "Album")}),
                                  mb::qt_text_item(mb::cc("cpy"), {mb::qt_string_utf16("eng", u"Copyright ©", "Copyright \xC2\xA9")}),
                                  mb::qt_text_item(mb::cc("day"), {mb::qt_string_iso("und", "2026")}), mb::qt_text_item(mb::cc("swr"), {mb::qt_string_iso("eng", "Software")}),
                                  mb::qt_text_item(mb::cc("inf"), {mb::qt_string_iso("eng", "Info")})});
        out.put("udta_quicktime_text.mov", q);
        mb::MovieSpec t = quicktime({mb::tracks::pcm(Pcm{})});
        t.tracks[0].extra = mb::udta({mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Track title")})});
        out.put("udta_quicktime_trak.mov", t);
    }
    // ---- 3GPP asset boxes
    {
        mb::MovieSpec g = gp3({aac_lc()});
        g.moov_extra = mb::udta({mb::asset_text("titl", "eng", "3GP Title"), mb::asset_text("titl", "deu", "Titel \xC3\xBC"), mb::asset_text("titl", "jpn", "\xE3\x82\xBF", true, u"タ"),
                                 mb::asset_text("dscp", "eng", "Description"), mb::asset_text("cprt", "eng", "Copyright"), mb::asset_text("perf", "eng", "Performer"),
                                 mb::asset_text("auth", "eng", "Author"), mb::asset_text("gnre", "eng", "Genre"), mb::asset_albm("eng", "Album", 4), mb::asset_yrrc(2026),
                                 mb::asset_urat(40), mb::asset_kywd("eng", {"alpha", "beta"}), mb::asset_text("coll", "eng", "Collection"),
                                 mb::asset_loci("eng", "Berlin", 0, 13 * 65536 + 26214, 52 * 65536 + 32768, 34 * 65536, "Earth", "Notes"), mb::asset_rtng("BBFC", "PG13", "eng", "Rated"), mb::asset_clsf("CLSF", 0, "eng", "Classified"), mb::asset_thmb(img(kJpegHex))});
        out.put("assets_3gpp.3gp", g);
        mb::MovieSpec m = m4a({aac_lc()});
        m.moov_extra = g.moov_extra;
        out.put("assets_3gpp_in_m4a.m4a", m);
    }
    // ---- ID32
    {
        const mb::Bytes tag1 = mb::id3v2_text_tag({{"TIT2", "ID3 Title"}, {"TPE1", "ID3 Artist"}});
        const mb::Bytes tag2 = mb::id3v2_text_tag({{"TIT2", "Titel"}});
        mb::MovieSpec m = m4a({aac_lc()});
        m.moov_extra = mb::id32_meta({mb::id32_box("eng", tag1, {mb::Tag{"", "TIT2", "ID3 Title", ""}, mb::Tag{"", "TPE1", "ID3 Artist", ""}}),
                                      mb::id32_box("deu", tag2, {mb::Tag{"", "TIT2", "Titel", ""}})});
        out.put("id32_in_moov.m4a", m);
        mb::MovieSpec f = m4a({aac_lc()});
        f.file_extra = mb::id32_meta({mb::id32_box("eng", tag1, {mb::Tag{"", "TIT2", "ID3 Title", ""}, mb::Tag{"", "TPE1", "ID3 Artist", ""}})});
        out.put("id32_file_level.m4a", f);
    }
    // ---- all four kinds in one file
    {
        mb::MovieSpec m = m4a({aac_lc()});
        m.moov_extra = mb::udta({mb::itunes_meta({mb::text_item(mb::cc("nam"), "iTunes Title"), mb::text_item(mb::cc("ART"), "iTunes Artist"), mb::trkn(1, 9)}),
                                 mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "QT user data title")}), mb::asset_text("titl", "eng", "3GPP title")});
        m.moov_extra = mb::join({m.moov_extra, mb::mdta_meta({{"mdta", "com.apple.quicktime.title"}}, {mb::mdta_text(1, "com.apple.quicktime.title", "mdta title")})});
        m.file_extra = mb::id32_meta({mb::id32_box("eng", mb::id3v2_text_tag({{"TIT2", "ID3 title"}}), {mb::Tag{"", "TIT2", "ID3 title", ""}})});
        out.put("tags_all_kinds.m4a", m, [](mb::Manifest& mm) { mm.mutagen_note = "only the iTunes items are compared with mutagen"; });
    }
    // ---- chapters
    {
        const std::vector<mb::Chap> chapters = {{0, "Intro"}, {100, "Chapter \xC3\xA9 2"}, {250, "\xE6\x97\xA5\xE6\x9C\xAC"}};
        const uint64_t total_ms = 464;   // 20 frames of 1024 samples at 44100 Hz are 464.4 ms
        auto with_chpl = [&](unsigned version, bool reserved_v0) {
            mb::MovieSpec m = m4a({aac_lc()});
            m.ftyp = mb::FtypSpec{"M4B ", 0, {"M4B ", "mp42", "isom"}};
            m.moov_extra = mb::udta({mb::chpl(version, chapters, reserved_v0)});
            return m;
        };
        out.put("chapters_chpl_v1.m4b", with_chpl(1, false));
        out.put("chapters_chpl_v0.m4b", with_chpl(0, false));
        {
            // mutagen always skips the four reserved bytes, FFmpeg only when the version is not 0: v0 with the reserved bytes is read by mutagen only
            // as the writer intended; the reference follows the digest (decision of the owner needed) - the case stays out of the cross-check.
        }
        auto with_track = [&](bool tx3g, bool utf16, bool qt) {
            mb::TrackSpec text = mb::chapter_track(2, chapters, total_ms, tx3g, utf16, {u"Intro", u"Chapter é 2", u"日本"});
            text.qt_hdlr = qt;
            mb::TrackSpec audio = qt ? mb::tracks::pcm(Pcm{.frames = 20480}) : aac_lc();
            audio.tref = {{"chap", {2}}};
            mb::MovieSpec m = qt ? quicktime({audio, text}) : m4a({audio, text});
            if (!qt) m.ftyp = mb::FtypSpec{"M4B ", 0, {"M4B ", "mp42", "isom"}};
            return m;
        };
        out.put("chapters_track_tx3g.m4b", with_track(true, false, false));
        out.put("chapters_track_tx3g_utf16.m4b", with_track(true, true, false));
        out.put("chapters_track_text_quicktime.mov", with_track(false, false, true));
        out.put("chapters_track_text_utf16_quicktime.mov", with_track(false, true, true));
        mb::MovieSpec both = with_track(true, false, false);
        both.moov_extra = mb::udta({mb::chpl(1, chapters)});
        out.put("chapters_track_and_chpl.m4b", both);
        // the chapter track of an audio track that is not enabled is not used
        mb::MovieSpec dis = with_track(true, false, false);
        dis.tracks[0].tkhd_flags = 2;
        dis.tracks[1].chapters.clear();
        // QTFF: the chap reference counts only in an enabled track; FFmpeg uses it regardless (a disagreement, reported)
        out.put("chapters_chap_ref_from_disabled_track.m4b", dis, [](mb::Manifest& m) { m.ffprobe_skip = {"chapters"}; });
    }
    // ---- fragmented files
    {
        auto frag = [&](mb::BaseMode base, int tfdt, bool defaults) {
            mb::TrackSpec t = aac_lc(20);
            if (defaults) {
                t.trex_duration = 1024;
                t.trex_size = 6;
            }
            mb::MovieSpec m = isom({t});
            m.fragments = frag_plan(0, 20, 5, base, tfdt, defaults);
            return m;
        };
        mb::MovieSpec a = frag(mb::BaseMode::DefaultBaseIsMoof, 1, false);
        a.fragment_options.sidx = true;
        a.fragment_options.mfra_tfra_version = 1;
        a.fragment_options.mehd_version = 1;
        out.put("frag_default_base_is_moof_sidx_mfra.mp4", a);
        out.put("frag_explicit_base_offset.mp4", frag(mb::BaseMode::Explicit, 0, false));
        out.put("frag_implicit_base_offset.mp4", frag(mb::BaseMode::Implicit, -1, false));
        out.put("frag_defaults_from_trex_and_tfhd.mp4", frag(mb::BaseMode::DefaultBaseIsMoof, 0, true));
        mb::MovieSpec v0 = frag(mb::BaseMode::DefaultBaseIsMoof, 0, false);
        v0.fragment_options.sidx = true;
        v0.fragment_options.sidx_version = 1;
        v0.fragment_options.mfra_tfra_version = 0;
        v0.fragment_options.mehd_version = 0;
        out.put("frag_sidx_v1_tfra_v0_mehd_v0.mp4", v0);
        mb::MovieSpec noex = frag(mb::BaseMode::DefaultBaseIsMoof, 0, false);
        noex.fragment_options.mvex = false;
        out.put("frag_moof_without_mvex.mp4", noex, [](mb::Manifest& m) {
            m.ffprobe_ok = false;
            m.ffprobe_note = "damaged on purpose: FFmpeg refuses a moof without mvex in moov";
        });
        // every trun flag, version 1 composition offsets (signed), first sample flags, several runs in a traf
        {
            mb::TrackSpec t = aac_lc(12);
            mb::MovieSpec m = isom({t});
            mb::FragmentSpec fr;
            fr.sequence = 1;
            mb::TrafSpec tf;
            tf.base = mb::BaseMode::DefaultBaseIsMoof;
            tf.tfdt_version = 1;
            mb::RunSpec r1;
            r1.count = 4;
            r1.first_sample_flags = 0x02000000;
            r1.flags = r1.composition_offset = true;
            r1.version = 1;
            r1.sample_flags = {0x01010000, 0x01010000, 0x01010000, 0x01010000};
            r1.composition_offsets = {0, -1, 2, -3};
            mb::RunSpec r2;
            r2.count = 3;
            r2.data_offset = false;   // continues behind the previous run
            r2.duration = false;
            r2.size = false;
            mb::RunSpec r3;
            r3.count = 5;
            r3.duration = false;
            tf.runs = {r1, r2, r3};
            tf.default_duration = 1024;
            tf.default_size = 6;
            tf.default_flags = 0;
            tf.sample_description_index = true;
            fr.trafs = {tf};
            m.fragments = {fr};
            out.put("frag_trun_all_flags_three_runs.mp4", m);
        }
        // two tracks in each moof
        {
            mb::TrackSpec a1 = aac_lc(8);
            mb::TrackSpec a2 = aac_lc(8);
            a2.track_id = 2;
            mb::MovieSpec m = isom({a1, a2});
            for (unsigned f = 0; f < 2; ++f) {
                mb::FragmentSpec fr;
                fr.sequence = f + 1;
                for (size_t k = 0; k < 2; ++k) {
                    mb::TrafSpec tf;
                    tf.track_index = k;
                    tf.base = k == 0 ? mb::BaseMode::DefaultBaseIsMoof : mb::BaseMode::Explicit;
                    mb::RunSpec r;
                    r.count = 4;
                    tf.runs = {r};
                    fr.trafs.push_back(tf);
                }
                m.fragments.push_back(fr);
            }
            m.fragment_options.mfra_tfra_version = 1;
            out.put("frag_two_tracks_per_moof.mp4", m);
        }
    }

    // ---- a traf with the tfhd flag duration-is-empty (no samples for its interval) next to one that carries samples
    {
        mb::TrackSpec a1 = aac_lc(8);
        mb::TrackSpec a2 = aac_lc(0);
        a2.track_id = 2;
        mb::MovieSpec m = isom({a1, a2});
        for (unsigned f = 0; f < 2; ++f) {
            mb::FragmentSpec fr;
            fr.sequence = f + 1;
            mb::TrafSpec t0;
            t0.track_index = 0;
            mb::RunSpec r;
            r.count = 4;
            t0.runs = {r};
            mb::TrafSpec t1;
            t1.track_index = 1;
            t1.duration_is_empty = true;
            fr.trafs = {t0, t1};
            m.fragments.push_back(fr);
        }
        out.put("frag_traf_duration_is_empty.mp4", m);
    }

    // ---- the manifest
    std::ofstream manifest(fs::path(dir) / "manifest.json", std::ios::binary);
    manifest << "{\"files\": [\n";
    for (size_t i = 0; i < out.manifests.size(); ++i) manifest << "  " << out.manifests[i] << (i + 1 < out.manifests.size() ? ",\n" : "\n");
    manifest << "]}\n";
    REQUIRE(manifest.good());
    CHECK(out.count >= 100);
}
