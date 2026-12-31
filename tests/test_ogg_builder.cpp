// SPDX-License-Identifier: LGPL-2.1-or-later
// The synthetic Ogg builder against the layouts of docs/formats/ogg-sources.md and hand-written bytes: page fields, the CRC (against values computed by
// the independent Python reference and written by FFmpeg's muxer), lacing, pagination, the four codec headers, the comment packets, chains, groups and
// the audio ranges.  The hidden export test writes the examples with a JSON sidecar for tools/check/ogg_builder_selftest.py, which reads them with the
// independent Python reference, ffprobe and mutagen (the builder is not proven by the library).
#include "catch2/catch_amalgamated.hpp"

#include "support/matrix.hpp"
#include "support/ogg_builder.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace ob = testsupport::oggb;
namespace fs = std::filesystem;

namespace {

ob::Bytes bytes_of(std::initializer_list<int> v) {
    ob::Bytes b;
    for (const int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

ob::Bytes text(const std::string& t) {
    ob::Bytes b;
    for (const char c : t) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

ob::Bytes from_hex(const std::string& hex) {
    ob::Bytes b;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) b.push_back(static_cast<std::byte>(digit(hex[i]) * 16 + digit(hex[i + 1])));
    return b;
}

ob::Bytes slice(const ob::Bytes& b, uint64_t at, uint64_t n) {
    REQUIRE(at + n <= b.size());
    return ob::Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
}

uint64_t le(const ob::Bytes& b, uint64_t at, int n) {
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | static_cast<uint8_t>(b[static_cast<size_t>(at) + static_cast<size_t>(i)]);
    return v;
}

// A second CRC, table driven (libogg's form), to check the bit-by-bit one of the builder against.
uint32_t table_crc(const ob::Bytes& data) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t r = i << 24;
            for (int k = 0; k < 8; ++k) r = (r & 0x80000000u) ? (r << 1) ^ 0x04C11DB7u : r << 1;
            t[i] = r;
        }
        return t;
    }();
    uint32_t r = 0;
    for (const std::byte x : data) r = (r << 8) ^ table[((r >> 24) & 0xFF) ^ static_cast<uint8_t>(x)];
    return r;
}

// A minimal page walker of the test (not the builder's bookkeeping): the pages of `file` from the first "OggS" on until something is not a page.
struct TPage {
    size_t pos = 0, size = 0, header = 0;
    uint8_t flags = 0;
    int64_t granule = 0;
    uint32_t serial = 0, sequence = 0, stored_crc = 0, computed_crc = 0;
    std::vector<uint8_t> lacing;
};

std::vector<TPage> walk(const ob::Bytes& f, size_t* end = nullptr) {
    std::vector<TPage> pages;
    size_t pos = 0;
    while (pos + 4 <= f.size() && slice(f, pos, 4) != text("OggS")) ++pos;
    while (pos + 27 <= f.size() && slice(f, pos, 4) == text("OggS")) {
        TPage p;
        p.pos = pos;
        p.flags = static_cast<uint8_t>(f[pos + 5]);
        p.granule = static_cast<int64_t>(le(f, pos + 6, 8));
        p.serial = static_cast<uint32_t>(le(f, pos + 14, 4));
        p.sequence = static_cast<uint32_t>(le(f, pos + 18, 4));
        p.stored_crc = static_cast<uint32_t>(le(f, pos + 22, 4));
        const size_t nseg = static_cast<size_t>(le(f, pos + 26, 1));
        p.header = 27 + nseg;
        size_t sum = 0;
        for (size_t i = 0; i < nseg; ++i) {
            p.lacing.push_back(static_cast<uint8_t>(f[pos + 27 + i]));
            sum += p.lacing.back();
        }
        p.size = p.header + sum;
        if (pos + p.size > f.size()) break;
        ob::Bytes raw = slice(f, pos, p.size);
        for (size_t i = 22; i < 26; ++i) raw[i] = std::byte{0};
        p.computed_crc = table_crc(raw);
        pages.push_back(p);
        pos += p.size;
    }
    if (end) *end = pos;
    return pages;
}

// The packets of each serial number, assembled from the walked pages.
std::map<uint32_t, std::vector<ob::Bytes>> packets_of(const ob::Bytes& f, const std::vector<TPage>& pages) {
    std::map<uint32_t, std::vector<ob::Bytes>> out;
    std::map<uint32_t, ob::Bytes> open;
    std::map<uint32_t, bool> is_open;
    for (const TPage& p : pages) {
        size_t at = p.pos + p.header;
        ob::Bytes& cur = open[p.serial];
        if (!(p.flags & ob::kContinued)) {
            REQUIRE_FALSE(is_open[p.serial]);   // a packet left open without a continued page
            cur.clear();
        } else {
            REQUIRE(is_open[p.serial]);
        }
        for (const uint8_t l : p.lacing) {
            cur.insert(cur.end(), f.begin() + static_cast<std::ptrdiff_t>(at), f.begin() + static_cast<std::ptrdiff_t>(at + l));
            at += l;
            if (l < 255) {
                out[p.serial].push_back(cur);
                cur.clear();
                is_open[p.serial] = false;
            } else {
                is_open[p.serial] = true;
            }
        }
    }
    return out;
}

ob::Bytes cat(std::initializer_list<ob::Bytes> parts) {
    ob::Bytes b;
    for (const ob::Bytes& p : parts) b.insert(b.end(), p.begin(), p.end());
    return b;
}

ob::Packet pk(size_t size, int64_t granule, bool ends_page = false, uint32_t seed = 1) {
    ob::Packet p;
    p.data = ob::detail::filler(seed, size);
    p.granule = granule;
    p.ends_page = ends_page;
    return p;
}

}  // namespace

// ---- the CRC and the page

TEST_CASE("ogg builder: the CRC is the unreflected 0x04c11db7 CRC with init 0 and no final XOR", "[ogg-builder]") {
    // 0x89A1897F: computed by tools/check/ogg_reference.py, bit by bit and table driven (python -I, 2026-10-23); not zlib's 0xCBF43926
    CHECK(ob::crc(text("123456789")) == 0x89A1897Fu);
    CHECK(table_crc(text("123456789")) == 0x89A1897Fu);
    CHECK(ob::crc(ob::Bytes{}) == 0u);
    CHECK(ob::crc(bytes_of({0, 0, 0, 0})) == 0u);   // init 0, so zero bytes keep the register at zero
    ob::Bytes long_buf = ob::detail::filler(3, 5000);
    CHECK(ob::crc(long_buf) == table_crc(long_buf));
}

TEST_CASE("ogg builder: the page header is written at the offsets of RFC 3533", "[ogg-builder]") {
    ob::PageSpec s;
    s.flags = ob::kBos;
    s.granule = 0x1122334455LL;
    s.serial = 0x01020304;
    s.sequence = 5;
    s.lacing = {4};
    s.body = text("abcd");
    const ob::Bytes b = ob::build_page(s);
    // hand-written; the checksum 0xEFED9F61 (little endian 61 9F ED EF) is the reference's value for these bytes
    CHECK(b == from_hex("4f676753000255443322110000000403020105000000619fedef010461626364"));
    CHECK(slice(b, 0, 4) == text("OggS"));
    CHECK(le(b, 4, 1) == 0);
    CHECK(le(b, 5, 1) == 2);
    CHECK(le(b, 6, 8) == 0x1122334455ULL);
    CHECK(le(b, 14, 4) == 0x01020304u);
    CHECK(le(b, 18, 4) == 5u);
    CHECK(le(b, 22, 4) == 0xEFED9F61u);
    CHECK(le(b, 26, 1) == 1);
    CHECK(le(b, 27, 1) == 4);
    CHECK(b.size() == 27 + 1 + 4);
}

TEST_CASE("ogg builder: the pages match the first pages FFmpeg's muxer wrote (independent evidence for the CRC)", "[ogg-builder]") {
    // ffmpeg 8.1 -bitexact, libopus and libvorbis: the first page of each file, serial 0, taken byte for byte (2026-10-23)
    ob::PageSpec s;
    s.flags = ob::kBos;
    s.serial = 0;
    s.sequence = 0;
    s.granule = 0;
    ob::OpusHead h;   // pre-skip 312, 48000 Hz, stereo, gain 0, family 0
    s.body = ob::opus_head_packet(h);
    s.lacing = ob::lacing_of(s.body.size());
    CHECK(ob::build_page(s) == from_hex("4f6767530002000000000000000000000000000000001cd5c5f701134f707573486561640102380180bb0000000000"));
    ob::VorbisId v;
    v.sample_rate = 48000;
    v.bitrate_nominal = 112000;
    s.body = ob::vorbis_identification(v);
    s.lacing = ob::lacing_of(s.body.size());
    CHECK(ob::build_page(s) == from_hex("4f6767530002000000000000000000000000000000006bb9d95a011e01766f72626973000000000280bb00000000000080b5010000000000b801"));
}

TEST_CASE("ogg builder: version, flags, granule -1 and a wrong checksum on purpose", "[ogg-builder]") {
    ob::PageSpec s;
    s.flags = ob::kContinued | ob::kEos;
    s.granule = -1;
    s.lacing = {};
    const ob::Bytes b = ob::build_page(s);
    CHECK(b.size() == 27);
    CHECK(le(b, 5, 1) == 5);
    CHECK(le(b, 6, 8) == 0xFFFFFFFFFFFFFFFFULL);
    CHECK(le(b, 26, 1) == 0);
    s.crc_override = 0xDEADBEEF;
    CHECK(le(ob::build_page(s), 22, 4) == 0xDEADBEEFu);
    s.crc_override.reset();
    s.version = 1;
    CHECK(le(ob::build_page(s), 4, 1) == 1);
    s.version = 0;
    s.lacing = {3};
    CHECK_THROWS(ob::build_page(s));   // the body does not match
    s.lacing.assign(256, 0);
    CHECK_THROWS(ob::build_page(s));   // more than 255 segments
}

TEST_CASE("ogg builder: the largest page is 27 + 255 + 255 * 255 bytes", "[ogg-builder]") {
    ob::PageSpec s;
    s.lacing.assign(255, 255);
    s.body = ob::detail::filler(1, 255 * 255);
    CHECK(ob::build_page(s).size() == 65307);
}

// ---- lacing and pagination

TEST_CASE("ogg builder: lacing values of one packet", "[ogg-builder]") {
    CHECK(ob::lacing_of(0) == std::vector<uint8_t>{0});
    CHECK(ob::lacing_of(1) == std::vector<uint8_t>{1});
    CHECK(ob::lacing_of(254) == std::vector<uint8_t>{254});
    CHECK(ob::lacing_of(255) == std::vector<uint8_t>{255, 0});
    CHECK(ob::lacing_of(256) == std::vector<uint8_t>{255, 1});
    CHECK(ob::lacing_of(510) == std::vector<uint8_t>{255, 255, 0});
    CHECK(ob::lacing_of(511) == std::vector<uint8_t>{255, 255, 1});
}

TEST_CASE("ogg builder: packets of 255 and 510 bytes and empty packets are laced as the digest says", "[ogg-builder]") {
    ob::PageOptions o;
    o.serial = 9;
    o.bos = false;
    const ob::Paged p = ob::paginate({pk(255, 10), pk(510, 20), pk(0, 30), pk(3, 40)}, o);
    REQUIRE(p.pages.size() == 1);
    const std::vector<TPage> w = walk(p.pages[0]);
    REQUIRE(w.size() == 1);
    CHECK(w[0].lacing == std::vector<uint8_t>{255, 0, 255, 255, 0, 0, 3});
    CHECK(w[0].granule == 40);
    CHECK(w[0].flags == ob::kEos);   // eos on the last page, no bos requested
    CHECK(w[0].stored_crc == w[0].computed_crc);
}

TEST_CASE("ogg builder: a packet over several pages gets the continued flag and granule -1 where none ends", "[ogg-builder]") {
    ob::PageOptions o;
    o.serial = 9;
    o.max_segments = 2;
    // the first packet is the bos page alone; the second (600 bytes: 255 255 90) fills page 1 and ends on page 2 (continued)
    const ob::Paged p = ob::paginate({pk(5, 0), pk(600, 100, false, 2), pk(10, 200, false, 3)}, o);
    REQUIRE(p.pages.size() == 3);
    ob::Bytes file;
    for (const ob::Bytes& pg : p.pages) file.insert(file.end(), pg.begin(), pg.end());
    const std::vector<TPage> w = walk(file);
    REQUIRE(w.size() == 3);
    CHECK(w[0].flags == ob::kBos);
    CHECK(w[0].lacing == std::vector<uint8_t>{5});
    CHECK(w[0].granule == 0);
    CHECK(w[1].flags == 0);
    CHECK(w[1].lacing == std::vector<uint8_t>{255, 255});
    CHECK(w[1].granule == -1);
    CHECK(w[2].flags == (ob::kContinued | ob::kEos));
    CHECK(w[2].lacing == std::vector<uint8_t>{90, 10});
    CHECK(w[2].granule == 200);
    CHECK(w[0].sequence == 0);
    CHECK(w[1].sequence == 1);
    CHECK(w[2].sequence == 2);
    const auto packets = packets_of(file, w);
    REQUIRE(packets.at(9).size() == 3);
    CHECK(packets.at(9)[1] == ob::detail::filler(2, 600));
    // the pieces of the 600-byte packet: 510 bytes on page 1, 90 on page 2
    REQUIRE(p.info[1].pieces.size() == 1);
    CHECK(p.info[1].pieces[0].size == 510);
    REQUIRE(p.info[2].pieces.size() == 2);
    CHECK(p.info[2].pieces[0].size == 90);
    CHECK(p.info[2].pieces[1].offset == 90);
}

TEST_CASE("ogg builder: a terminating zero lacing value alone on the next page", "[ogg-builder]") {
    ob::PageOptions o;
    o.serial = 9;
    o.max_segments = 2;
    // 510 bytes: 255 255 0.  The first two segments fill the page; the 0 continues on the next page with an empty body.
    const ob::Paged p = ob::paginate({pk(1, 0), pk(510, 77)}, o);
    REQUIRE(p.pages.size() == 3);
    ob::Bytes file;
    for (const ob::Bytes& pg : p.pages) file.insert(file.end(), pg.begin(), pg.end());
    const std::vector<TPage> w = walk(file);
    REQUIRE(w.size() == 3);
    CHECK(w[1].lacing == std::vector<uint8_t>{255, 255});
    CHECK(w[1].granule == -1);
    CHECK(w[2].lacing == std::vector<uint8_t>{0});
    CHECK(w[2].flags == (ob::kContinued | ob::kEos));
    CHECK(w[2].granule == 77);
    CHECK(w[2].size == 28);
    CHECK(packets_of(file, w).at(9)[1].size() == 510);
}

TEST_CASE("ogg builder: 255 segments in one page, 256 segments over two", "[ogg-builder]") {
    ob::PageOptions o;
    o.serial = 3;
    o.bos = false;
    // 254 * 255 + 10 bytes: 254 full segments and the remainder = 255 segments
    ob::Paged p = ob::paginate({pk(254 * 255 + 10, 5)}, o);
    REQUIRE(p.pages.size() == 1);
    CHECK(p.info[0].header_size == 27 + 255);
    CHECK(p.pages[0].size() == 27 + 255 + 254 * 255 + 10);
    // one segment more: 255 * 255 + 10 bytes need 256 segments
    p = ob::paginate({pk(255 * 255 + 10, 6)}, o);
    REQUIRE(p.pages.size() == 2);
    CHECK(p.info[0].header_size == 27 + 255);
    CHECK(p.info[0].granule == -1);
    CHECK((p.info[1].flags & ob::kContinued) != 0);
    CHECK(p.info[1].granule == 6);
    // a packet that is a multiple of 255 and fills all 255 segments but one: the 0 fits as the 255th
    p = ob::paginate({pk(254 * 255, 7)}, o);
    REQUIRE(p.pages.size() == 1);
    CHECK(p.info[0].header_size == 27 + 255);
}

TEST_CASE("ogg builder: ends_page, bos, eos, serial and sequence numbers", "[ogg-builder]") {
    ob::PageOptions o;
    o.serial = 0xAABBCCDD;
    o.first_sequence = 7;
    o.eos = false;
    const ob::Paged p = ob::paginate({pk(4, 0), pk(4, 0, true), pk(4, 0), pk(4, 99)}, o);
    // page 0: the first packet alone (bos); page 1: packets 1; page 2: packets 2 and 3
    REQUIRE(p.pages.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        CHECK(p.info[i].serial == 0xAABBCCDD);
        CHECK(p.info[i].sequence == 7 + i);
        CHECK((p.info[i].flags & ob::kEos) == 0);
    }
    CHECK(p.info[0].flags == ob::kBos);
    CHECK(p.info[1].flags == 0);
    CHECK(p.info[2].granule == 99);
    o.eos = true;
    o.last_granule = -1;
    const ob::Paged q = ob::paginate({pk(4, 0), pk(4, 50)}, o);
    CHECK((q.info.back().flags & ob::kEos) != 0);
    CHECK(q.info.back().granule == -1);
}

// ---- base64 and the picture block

TEST_CASE("ogg builder: base64 against the vectors of RFC 4648", "[ogg-builder]") {
    CHECK(ob::base64(text("")) == "");
    CHECK(ob::base64(text("f")) == "Zg==");
    CHECK(ob::base64(text("fo")) == "Zm8=");
    CHECK(ob::base64(text("foo")) == "Zm9v");
    CHECK(ob::base64(text("foob")) == "Zm9vYg==");
    CHECK(ob::base64(text("fooba")) == "Zm9vYmE=");
    CHECK(ob::base64(text("foobar")) == "Zm9vYmFy");
}

TEST_CASE("ogg builder: the picture block is the big endian FLAC PICTURE layout", "[ogg-builder]") {
    ob::Picture p;
    p.type = 3;
    p.mime = "image/png";
    p.description = "ab";
    p.width = 2;
    p.height = 3;
    p.depth = 24;
    p.colors = 0;
    p.data_size = 5;
    const ob::Bytes b = ob::picture_block(p);
    REQUIRE(b.size() == 4 + 4 + 9 + 4 + 2 + 16 + 4 + 5);
    CHECK(slice(b, 0, 8) == bytes_of({0, 0, 0, 3, 0, 0, 0, 9}));
    CHECK(slice(b, 8, 9) == text("image/png"));
    CHECK(slice(b, 17, 6) == bytes_of({0, 0, 0, 2, 'a', 'b'}));
    CHECK(slice(b, 23, 20) == bytes_of({0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 24, 0, 0, 0, 0, 0, 0, 0, 5}));
}

// ---- the codec headers

TEST_CASE("ogg builder: the comment data and the Vorbis, Opus, FLAC and Speex comment packets", "[ogg-builder]") {
    ob::CommentSpec c;
    c.vendor = "ab";
    c.fields = {{"A", "b"}};
    const ob::Bytes data = bytes_of({2, 0, 0, 0, 'a', 'b', 1, 0, 0, 0, 3, 0, 0, 0, 'A', '=', 'b'});
    CHECK(ob::comment_data(c) == data);
    CHECK(ob::vorbis_comment_packet(c) == cat({bytes_of({3, 'v', 'o', 'r', 'b', 'i', 's'}), data, bytes_of({1})}));
    CHECK(ob::vorbis_comment_packet(c, ob::Framing::Clear) == cat({bytes_of({3, 'v', 'o', 'r', 'b', 'i', 's'}), data, bytes_of({0})}));
    CHECK(ob::vorbis_comment_packet(c, ob::Framing::Missing) == cat({bytes_of({3, 'v', 'o', 'r', 'b', 'i', 's'}), data}));
    CHECK(ob::opus_tags_packet(c) == cat({text("OpusTags"), data}));   // no framing bit
    c.trailing = bytes_of({9, 9});
    CHECK(ob::opus_tags_packet(c) == cat({text("OpusTags"), data, bytes_of({9, 9})}));
    // a FLAC VORBIS_COMMENT block: type 4, the last flag 0x80, a 24-bit big endian length
    CHECK(ob::flac_block_packet(4, false, data) == cat({bytes_of({4, 0, 0, 17}), data}));
    CHECK(ob::flac_block_packet(4, true, data)[0] == std::byte{0x84});
    // with a picture the field is METADATA_BLOCK_PICTURE=<base64 of the block>
    ob::CommentSpec d;
    d.fields = {};
    d.pictures = {ob::Picture{}};
    const std::vector<ob::Field> f = ob::all_fields(d);
    REQUIRE(f.size() == 1);
    CHECK(f[0].first == "METADATA_BLOCK_PICTURE");
    CHECK(f[0].second == ob::base64(ob::picture_block(ob::Picture{})));
}

TEST_CASE("ogg builder: the Vorbis identification header has 30 bytes at the offsets of the digest", "[ogg-builder]") {
    const ob::Bytes b = ob::vorbis_identification(ob::VorbisId{});
    CHECK(b == bytes_of({1, 'v', 'o', 'r', 'b', 'i', 's', 0, 0, 0, 0, 2, 0x44, 0xAC, 0, 0, 0, 0, 0, 0, 0x00, 0xF4, 0x01, 0, 0, 0, 0, 0, 0xB8, 1}));
    CHECK(b.size() == 30);
    ob::VorbisId v;
    v.bitrate_max = -1;
    v.framing_flag = false;
    v.blocksize_0 = 6;
    v.blocksize_1 = 13;
    const ob::Bytes c = ob::vorbis_identification(v);
    CHECK(le(c, 16, 4) == 0xFFFFFFFFu);   // bitrate_maximum is signed
    CHECK(le(c, 28, 1) == 0xD6);          // blocksize_1 in the high nibble
    CHECK(le(c, 29, 1) == 0);
    const ob::Bytes setup = ob::vorbis_setup_packet(100);
    CHECK(setup.size() == 100);
    CHECK(slice(setup, 0, 7) == bytes_of({5, 'v', 'o', 'r', 'b', 'i', 's'}));
}

TEST_CASE("ogg builder: OpusHead for the families 0, 1 and 255", "[ogg-builder]") {
    ob::OpusHead h;
    CHECK(ob::opus_head_packet(h) == bytes_of({'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 2, 0x38, 0x01, 0x80, 0xBB, 0, 0, 0, 0, 0}));
    h.channels = 6;
    h.family = 1;
    h.stream_count = 4;
    h.coupled_count = 2;
    h.output_gain = -256;
    h.input_rate = 44100;
    h.pre_skip = 0;
    const ob::Bytes f1 = ob::opus_head_packet(h);
    CHECK(f1 == bytes_of({'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 6, 0, 0, 0x44, 0xAC, 0, 0, 0x00, 0xFF, 1, 4, 2, 0, 4, 1, 2, 3, 5}));
    CHECK(f1.size() == 21 + 6);
    h.channels = 3;
    h.family = 255;
    h.stream_count = 3;
    h.coupled_count = 0;
    const ob::Bytes f255 = ob::opus_head_packet(h);
    CHECK(f255.size() == 21 + 3);
    CHECK(slice(f255, 18, 6) == bytes_of({255, 3, 0, 0, 1, 2}));
}

TEST_CASE("ogg builder: the FLAC first packet has 51 bytes and the native STREAMINFO bit layout", "[ogg-builder]") {
    ob::FlacId f;
    f.total_samples = 0x123456789ULL;   // 36 bits
    f.min_frame = 0x010203;
    f.max_frame = 0x040506;
    const ob::Bytes b = ob::flac_first_packet(f);
    REQUIRE(b.size() == 51);
    CHECK(slice(b, 0, 13) == bytes_of({0x7F, 'F', 'L', 'A', 'C', 1, 0, 0, 2, 'f', 'L', 'a', 'C'}));
    CHECK(slice(b, 13, 4) == bytes_of({0, 0, 0, 34}));          // STREAMINFO, not last, length 34
    CHECK(slice(b, 17, 4) == bytes_of({0x10, 0x00, 0x10, 0x00}));   // block sizes 4096
    CHECK(slice(b, 21, 6) == bytes_of({1, 2, 3, 4, 5, 6}));
    // 44100 Hz (20 bits) = 0x0AC44, 2 channels (1), 16 bits (15), 36-bit total: 0A C4 42 F1 23 45 67 89
    CHECK(slice(b, 27, 8) == bytes_of({0x0A, 0xC4, 0x42, 0xF1, 0x23, 0x45, 0x67, 0x89}));
    f.header_packets = 7;
    f.last_metadata_block = true;
    const ob::Bytes c = ob::flac_first_packet(f);
    CHECK(slice(c, 7, 2) == bytes_of({0, 7}));   // big endian
    CHECK(c[13] == std::byte{0x80});
}

TEST_CASE("ogg builder: the Speex header has 80 bytes at the offsets of the digest", "[ogg-builder]") {
    const ob::Bytes b = ob::speex_header_packet(ob::SpeexHeader{});
    REQUIRE(b.size() == 80);
    CHECK(slice(b, 0, 8) == text("Speex   "));
    CHECK(slice(b, 8, 5) == text("1.2.1"));
    CHECK(le(b, 13, 1) == 0);
    CHECK(le(b, 28, 4) == 1);
    CHECK(le(b, 32, 4) == 80);
    CHECK(le(b, 36, 4) == 16000);
    CHECK(le(b, 40, 4) == 1);
    CHECK(le(b, 44, 4) == 4);
    CHECK(le(b, 48, 4) == 1);
    CHECK(le(b, 52, 4) == 0xFFFFFFFFu);
    CHECK(le(b, 56, 4) == 320);
    CHECK(le(b, 60, 4) == 0);
    CHECK(le(b, 64, 4) == 1);
    CHECK(le(b, 68, 4) == 0);
    CHECK(le(b, 72, 8) == 0);
}

// ---- whole streams and files

TEST_CASE("ogg builder: the first pages have the sizes of the digest (58, 47, 79, 108 bytes)", "[ogg-builder]") {
    CHECK(ob::build_stream(ob::vorbis_spec()).paged.pages[0].size() == 27 + 1 + 30);
    CHECK(ob::build_stream(ob::opus_spec()).paged.pages[0].size() == 27 + 1 + 19);
    CHECK(ob::build_stream(ob::flac_spec()).paged.pages[0].size() == 27 + 1 + 51);
    CHECK(ob::build_stream(ob::speex_spec()).paged.pages[0].size() == 27 + 1 + 80);
    // header-only pages have granule 0 and the setup header ends its page
    const ob::BuiltStream v = ob::build_stream(ob::vorbis_spec());
    CHECK(v.paged.info[0].granule == 0);
    CHECK(v.paged.info[1].granule == 0);
    CHECK(v.paged.info[2].granule == 8 * 1024);   // the audio page (all eight packets fit)
    CHECK(v.comment_packet == 1);
    CHECK(v.duration_samples == 8 * 1024);
}

TEST_CASE("ogg builder: Opus durations subtract the pre-skip, the first audio granule includes it", "[ogg-builder]") {
    const ob::BuiltStream o = ob::build_stream(ob::opus_spec());
    CHECK(o.pre_skip == 312);
    CHECK(o.last_granule == 312 + 8 * 960);
    CHECK(o.duration_samples == 8 * 960);
    CHECK(o.duration_seconds.value() == Catch::Approx(8 * 960 / 48000.0));
    ob::StreamSpec s = ob::opus_spec();
    s.last_granule = 100;
    const ob::BuiltStream low = ob::build_stream(s);
    CHECK_FALSE(low.duration_samples.has_value());
    CHECK(low.diagnostics.size() == 1);
}

TEST_CASE("ogg builder: FLAC header packet count, blocks and the total samples", "[ogg-builder]") {
    ob::StreamSpec s = ob::flac_spec();
    s.flac_native_pictures = {ob::Picture{}};
    s.flac_padding_blocks = 2;
    const ob::BuiltStream f = ob::build_stream(s);
    // packets: first, comment, picture, padding, padding, then audio
    REQUIRE(f.packets.size() == 5 + 8);
    CHECK(le(f.packets[0].data, 7, 1) == 0);
    CHECK(static_cast<uint8_t>(f.packets[0].data[8]) == 4);   // (comment, picture, 2 padding) = 4 header packets after the first
    CHECK(f.packets[1].data[0] == std::byte{4});
    CHECK(f.packets[2].data[0] == std::byte{6});
    CHECK(f.packets[3].data[0] == std::byte{1});
    CHECK(f.packets[4].data[0] == std::byte{0x81});   // the last metadata block has the flag
    CHECK(f.packets[4].ends_page);
    CHECK(f.paged.info[1].granule == 0);   // header pages
    // total samples = the natural total (8 packets of 4096 samples), 36 bits at offset 27 of the first packet
    CHECK(slice(f.packets[0].data, 31, 4) == bytes_of({0, 0, 0x80, 0}));   // 32768 = 8 * 4096
    CHECK((le(f.packets[0].data, 30, 1) & 0xF) == 0);
    CHECK(f.diagnostics.empty());
    s.flac_total_samples = 5000;
    CHECK(ob::build_stream(s).diagnostics.size() == 1);
}

TEST_CASE("ogg builder: audio packets are told from header packets by their first bytes", "[ogg-builder]") {
    const ob::BuiltStream v = ob::build_stream(ob::vorbis_spec());
    for (size_t i = 0; i < 3; ++i) CHECK((static_cast<uint8_t>(v.packets[i].data[0]) & 1) == 1);   // header packets: types 1, 3, 5
    for (size_t i = 3; i < v.packets.size(); ++i) CHECK((static_cast<uint8_t>(v.packets[i].data[0]) & 1) == 0);
    const ob::BuiltStream f = ob::build_stream(ob::flac_spec());
    for (size_t i = 2; i < f.packets.size(); ++i) {   // after the first packet and the comment block (padding is block 1 with the last flag)
        const uint8_t t = static_cast<uint8_t>(f.packets[i].data[0]);
        if (i < 3) CHECK(t == 0x81);
        else CHECK(slice(f.packets[i].data, 0, 2) == bytes_of({0xFF, 0xF8}));   // the frame sync code
    }
}

TEST_CASE("ogg builder: eos, granule -1 and framing variants name their diagnostics", "[ogg-builder]") {
    ob::StreamSpec s = ob::vorbis_spec();
    s.eos = false;
    CHECK(ob::build_stream(s).diagnostics == std::vector<std::string>{"no eos page"});
    s = ob::vorbis_spec();
    s.last_granule = -1;
    const ob::BuiltStream m = ob::build_stream(s);
    CHECK(m.diagnostics == std::vector<std::string>{"the last page has granule -1"});
    CHECK_FALSE(m.duration_seconds.has_value());
    s = ob::vorbis_spec();
    s.framing = ob::Framing::Clear;
    CHECK(ob::build_stream(s).diagnostics == std::vector<std::string>{"framing bit not set"});
    s.framing = ob::Framing::Missing;
    CHECK(ob::build_stream(s).diagnostics == std::vector<std::string>{"no framing bit"});
}

TEST_CASE("ogg builder: a chain has unique serial numbers, a bos page after each eos page and summed durations", "[ogg-builder]") {
    ob::FileSpec f;
    f.links = {{ob::vorbis_spec(0x10)}, {ob::opus_spec(0x11)}, {ob::vorbis_spec(0x12, 1, 22050)}};
    const ob::File file = ob::build_file(f);
    const std::vector<TPage> w = walk(file.bytes);
    REQUIRE(w.size() == file.pages.size());
    size_t bos = 0, eos = 0;
    std::vector<uint32_t> bos_serials;
    for (const TPage& p : w) {
        if (p.flags & ob::kBos) {
            ++bos;
            bos_serials.push_back(p.serial);
            // a bos page follows an eos page (or starts the file)
        }
        if (p.flags & ob::kEos) ++eos;
    }
    CHECK(bos == 3);
    CHECK(eos == 3);
    CHECK(bos_serials == std::vector<uint32_t>{0x10, 0x11, 0x12});
    for (size_t i = 1; i < w.size(); ++i)
        if (w[i].flags & ob::kBos) CHECK((w[i - 1].flags & ob::kEos) != 0);
    CHECK(file.links == 3);
    const double expect = 8 * 1024 / 44100.0 + 8 * 960 / 48000.0 + 8 * 1024 / 22050.0;
    REQUIRE(file.duration_seconds.has_value());
    CHECK(*file.duration_seconds == Catch::Approx(expect));
}

TEST_CASE("ogg builder: a grouped file has the bos pages together first, the foreign stream is opaque and not in the ranges", "[ogg-builder]") {
    ob::FileSpec f;
    f.links = {{ob::foreign_spec(0x20), ob::vorbis_spec(0x21), ob::opus_spec(0x22)}};
    const ob::File file = ob::build_file(f);
    const std::vector<TPage> w = walk(file.bytes);
    REQUIRE(w.size() > 6);
    for (size_t i = 0; i < 3; ++i) CHECK((w[i].flags & ob::kBos) != 0);
    for (size_t i = 3; i < w.size(); ++i) CHECK((w[i].flags & ob::kBos) == 0);
    CHECK(w[0].serial == 0x20);
    CHECK(slice(file.bytes, w[0].pos + w[0].header, 8) == bytes_of({'f', 'i', 's', 'h', 'e', 'a', 'd', 0}));
    CHECK(file.links == 1);
    CHECK(file.streams[0].audio == false);
    // the range bytes are exactly the bodies of the vorbis and opus pages minus their comment packets
    uint64_t body = 0;
    for (const TPage& p : w)
        if (p.serial != 0x20) body += p.size - p.header;
    const uint64_t comments = file.streams[1].packets[1].data.size() + file.streams[2].packets[1].data.size();
    CHECK(file.audio_bytes == body - comments);
    // the longest audio stream decides the duration of the group
    CHECK(*file.duration_seconds == Catch::Approx(std::max(8 * 1024 / 44100.0, 8 * 960 / 48000.0)));
}

TEST_CASE("ogg builder: ID3v2 at the start, ID3v1 and APE at the end", "[ogg-builder]") {
    const ob::Bytes v2 = ob::id3v2_prefix();
    CHECK(slice(v2, 0, 5) == bytes_of({'I', 'D', '3', 3, 0}));
    const size_t body = (static_cast<size_t>(v2[6]) << 21) | (static_cast<size_t>(v2[7]) << 14) | (static_cast<size_t>(v2[8]) << 7) | static_cast<size_t>(v2[9]);   // synchsafe
    CHECK(v2.size() == 10 + body);
    const ob::Bytes v1 = ob::id3v1_suffix();
    CHECK(v1.size() == 128);
    CHECK(slice(v1, 0, 3) == text("TAG"));
    const ob::Bytes ape = ob::ape_suffix();
    CHECK(slice(ape, ape.size() - 32, 8) == text("APETAGEX"));
    CHECK(le(ape, ape.size() - 20, 4) == ape.size());   // tag size = items + footer
    ob::FileSpec f;
    f.links = {{ob::opus_spec()}};
    f.id3v2_at_start = true;
    f.ape_at_end = true;
    f.id3v1_at_end = true;
    const ob::File file = ob::build_file(f);
    size_t end = 0;
    const std::vector<TPage> w = walk(file.bytes, &end);
    CHECK(w.front().pos == v2.size());
    CHECK(file.bytes.size() - end == ape.size() + v1.size());
}

TEST_CASE("ogg builder: every example is a sequence of pages with a good CRC, whole packets and exact audio ranges", "[ogg-builder]") {
    size_t count = 0;
    ob::for_each_example([&](const std::string& name, const ob::FileSpec& spec) {
        INFO(name);
        ++count;
        const ob::File file = ob::build_file(spec);
        size_t end = 0;
        const std::vector<TPage> w = walk(file.bytes, &end);
        REQUIRE(w.size() == file.pages.size());
        for (size_t i = 0; i < w.size(); ++i) {
            CHECK(w[i].pos == file.pages[i].offset);
            CHECK(w[i].stored_crc == w[i].computed_crc);
            CHECK(w[i].size <= 65307);
        }
        // the packets of each stream reassemble to the packets the builder put in
        const auto got = packets_of(file.bytes, w);
        for (const ob::BuiltStream& st : file.streams) {
            const auto it = got.find(st.spec.serial);
            REQUIRE(it != got.end());
            REQUIRE(it->second.size() == st.packets.size());
            for (size_t i = 0; i < st.packets.size(); ++i) CHECK(it->second[i] == st.packets[i].data);
        }
        // sequence numbers per stream count up from 0, one bos page per stream, a page with granule -1 has no finished packet
        std::map<uint32_t, uint32_t> next;
        for (const TPage& p : w) {
            CHECK(p.sequence == next[p.serial]++);
        }
        // the ranges: sorted, disjoint, inside page bodies, and their bytes are those of the audio packets (single stream or chain: in order)
        uint64_t last_end = 0, sum = 0;
        for (const ob::Range& r : file.audio_ranges) {
            CHECK(r.begin >= last_end);
            CHECK(r.end > r.begin);
            last_end = r.end;
            sum += r.end - r.begin;
            bool inside = false;
            for (const TPage& p : w) inside = inside || (r.begin >= p.pos + p.header && r.end <= p.pos + p.size);
            CHECK(inside);
        }
        CHECK(sum == file.audio_bytes);
        bool only_one_stream_per_link = true;
        for (const auto& link : spec.links) only_one_stream_per_link = only_one_stream_per_link && link.size() == 1;
        if (only_one_stream_per_link) {
            ob::Bytes from_ranges, from_packets;
            for (const ob::Range& r : file.audio_ranges) from_ranges.insert(from_ranges.end(), file.bytes.begin() + static_cast<std::ptrdiff_t>(r.begin), file.bytes.begin() + static_cast<std::ptrdiff_t>(r.end));
            for (const ob::BuiltStream& st : file.streams)
                for (size_t i = 0; i < st.packets.size(); ++i)
                    if (st.metadata_packets != 0 && i == 0) {   // FLAC: without the count of the metadata packets
                        const ob::Bytes& d = st.packets[0].data;
                        from_packets.insert(from_packets.end(), d.begin(), d.begin() + 7);
                        from_packets.insert(from_packets.end(), d.begin() + 9, d.end());
                    } else if (static_cast<int>(i) != st.comment_packet && !(st.metadata_packets != 0 && i <= st.metadata_packets)) from_packets.insert(from_packets.end(), st.packets[i].data.begin(), st.packets[i].data.end());
            CHECK(from_ranges == from_packets);
        }
    });
    CHECK(count >= 45);
}

// ---- the export

namespace {

void write_file(const fs::path& p, const ob::Bytes& bytes) {
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

std::string json_string(const std::string& s) {
    std::string o = "\"";
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            o += buf;
        } else {
            o += ch;
        }
    }
    return o + "\"";
}

std::string json_double(const std::optional<double>& d) {
    if (!d) return "null";
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.17g", *d);
    return buf;
}

std::string json_of(const ob::File& f) {
    std::ostringstream o;
    o << "{\"file_size\": " << f.bytes.size() << ", \"pages\": " << f.pages.size() << ", \"links\": " << f.links << ", \"duration_seconds\": " << json_double(f.duration_seconds)
      << ", \"audio_bytes\": " << f.audio_bytes << ", \"audio_ranges\": [";
    for (size_t i = 0; i < f.audio_ranges.size(); ++i) o << (i ? ", " : "") << '[' << f.audio_ranges[i].begin << ", " << f.audio_ranges[i].end << ']';
    o << "], \"diagnostics\": [";
    std::vector<std::string> diag = f.diagnostics;
    for (const ob::BuiltStream& s : f.streams) diag.insert(diag.end(), s.diagnostics.begin(), s.diagnostics.end());
    for (size_t i = 0; i < diag.size(); ++i) o << (i ? ", " : "") << json_string(diag[i]);
    o << "], \"streams\": [";
    for (size_t i = 0; i < f.streams.size(); ++i) {
        const ob::BuiltStream& s = f.streams[i];
        o << (i ? ", " : "") << "{\"serial\": " << s.spec.serial << ", \"codec\": " << json_string(ob::codec_name(s.spec.codec)) << ", \"audio\": " << (s.audio ? "true" : "false")
          << ", \"link\": " << f.link_of[i] << ", \"channels\": " << s.channels << ", \"sample_rate\": " << s.sample_rate << ", \"pages\": " << s.paged.pages.size()
          << ", \"packets\": " << s.packets.size() << ", \"last_granule\": " << s.last_granule << ", \"duration_seconds\": " << json_double(s.duration_seconds)
          << ", \"comment_packet\": " << s.comment_packet << ", \"vendor\": " << (s.audio ? json_string(s.vendor) : "null") << ", \"fields\": [";
        for (size_t k = 0; k < s.fields.size(); ++k) o << (k ? ", " : "") << '[' << json_string(s.fields[k].first) << ", " << json_string(s.fields[k].second) << ']';
        o << "]}";
    }
    o << "]}\n";
    return o.str();
}

}  // namespace

TEST_CASE("export Ogg files for the reference, ffprobe and mutagen self-check", "[.ogg-builder-export]") {
    const std::string dir = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    fs::create_directories(dir);
    size_t count = 0;
    ob::for_each_example([&](const std::string& name, const ob::FileSpec& spec) {
        const ob::File f = ob::build_file(spec);
        // the extension is the one the file would have in practice (the Python side only reads the content)
        const ob::Codec first = f.streams[0].spec.codec == ob::Codec::Foreign && f.streams.size() > 1 ? f.streams[1].spec.codec : f.streams[0].spec.codec;
        const char* ext = first == ob::Codec::Opus ? ".opus" : first == ob::Codec::Speex ? ".spx" : first == ob::Codec::Flac ? ".oga" : ".ogg";
        write_file(fs::path(dir) / (name + ext), f.bytes);
        const std::string j = json_of(f);
        write_file(fs::path(dir) / (name + ".json"), ob::Bytes(reinterpret_cast<const std::byte*>(j.data()), reinterpret_cast<const std::byte*>(j.data()) + j.size()));
        ++count;
    });
    WARN("exported " << count << " Ogg files to " << dir);
}
