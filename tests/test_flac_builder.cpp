// SPDX-License-Identifier: LGPL-2.1-or-later
// The synthetic FLAC builder against RFC 9639 (the published check values, the coded number of 9.1.5, the examples of appendix D byte for byte),
// RFC 1321 and hand-computed layouts.  The hidden export test writes a set of files for tools/check/flac_reference.py --selftest, which reads them
// with ffprobe and decodes them with the reference decoder `flac` (the builder is not proven by the library).
#include "catch2/catch_amalgamated.hpp"

#include "support/flac_builder.hpp"
#include "support/matrix.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fb = testsupport::flacb;
namespace fs = std::filesystem;

namespace {

fb::Bytes from_hex(const std::string& text) {
    fb::Bytes out;
    int pending = -1;
    for (char c : text) {
        int v;
        if (c >= '0' && c <= '9')
            v = c - '0';
        else if (c >= 'a' && c <= 'f')
            v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            v = c - 'A' + 10;
        else
            continue;
        if (pending < 0) {
            pending = v;
        } else {
            out.push_back(static_cast<std::byte>(pending * 16 + v));
            pending = -1;
        }
    }
    return out;
}

fb::Bytes slice(const fb::Bytes& b, size_t from, size_t to) { return fb::Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to)); }

fb::Bytes text_bytes(const std::string& s) {
    fb::Bytes b;
    fb::detail::put_text(b, s);
    return b;
}

std::string hex_of(const fb::Bytes& b) {
    std::string s;
    char buf[4];
    for (std::byte x : b) {
        std::snprintf(buf, sizeof buf, "%02X", std::to_integer<unsigned>(x));
        s += buf;
    }
    return s;
}
std::string hex_of(const std::array<uint8_t, 16>& a) {
    fb::Bytes b;
    for (uint8_t x : a) b.push_back(static_cast<std::byte>(x));
    return hex_of(b);
}

uint64_t at_be(const fb::Bytes& b, size_t pos, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 8) | std::to_integer<uint64_t>(b[pos + static_cast<size_t>(i)]);
    return v;
}

// RFC 9639 appendix D.1, example file 1 (0x39 bytes): the complete file.
const char* kExample1 =
    "664c 6143 8000 0022 1000 1000  0000 0f00 000f 0ac4 42f0 0000  0001 3e84 b418 07dc 6903 0758"
    "6a3d ad1a 2e0f fff8 6918 0000  bf03 58fd 0312 8baa 9a";

// RFC 9639 appendix D.2, example file 2 (0xe3 bytes): the metadata blocks up to 0x88, then two frames with fixed predictors.
const char* kExample2 =
    "664c 6143 0000 0022 0010 0010  0000 1700 0044 0ac4 42f0 0000  0013 d5b0 5649 75e9 8b8d 8b93"
    "0422 757b 8103 0300 0012 0000  0000 0000 0000 0000 0000 0000  0000 0010 0400 003a 2000 0000"
    "7265 6665 7265 6e63 6520 6c69  6246 4c41 4320 312e 332e 3320  3230 3139 3038 3034 0100 0000"
    "0e00 0000 5449 544c 453d d7a9  d79c d795 d79d 8100 0006 0000  0000 0000"
    "fff8 6998 000f 9912  0867 0162 3d14 4299 8f5d f70d  6fe0 0c17 caeb 2100 0ee7 a77a"
    "24a1 590c 1217 b603 097b 784f  aa9a 33d2 85e0 70ad 5b1b 4851  b401 0d99 d2cd 1a68 f1e6 b810"
    "fff8 6918 0102 a402 c382 c40b  c14a 03ee 48dd 03b6 7c13 30";

// RFC 9639 appendix D.3, example file 3 (0x49 bytes): one frame with a linear predictor.
const char* kExample3 =
    "664c 6143 8000 0022 1000 1000  0000 1f00 001f 07d0 0070 0000  0018 f8f9 e396 f5cb cfc6 dc80"
    "7f99 7790 6b32 fff8 6802 0017  e944 004f 6f31 3d10 47d2 27cb  6d09 0831 452b dc28 2222 8057  a3";

// RFC 9639 D.2.9: the 19 interchannel samples of example 2, interleaved, signed little endian (the MD5 message).
const char* kExample2Samples =
    "8428 B617 7946 3129 5E3A 2722 D445 D128 0B3D B723 EB45 DF28"
    "723f 1E25 9D46 4929 B841 7026 5747 B829 8F43 8127 AEC7 14DF"
    "9FC4 41DD 54C7 E4DE A5C4 40DD 1EC6 33DE 82C3 90DC 0BC4 02DD"
    "4AC1 3EDB";

}  // namespace

// ---- checksums

TEST_CASE("CRC-8 and CRC-16 give the published check values", "[flac-builder]") {
    const fb::Bytes nine = text_bytes("123456789");
    CHECK(fb::crc8(nine) == 0xF4);     // CRC-8 x^8+x^2+x+1, init 0, no reflection (CRC-8/SMBUS)
    CHECK(fb::crc16(nine) == 0xFEE8);  // CRC-16 x^16+x^15+x^2+1, init 0, no reflection (CRC-16/UMTS)
    CHECK(fb::crc8({}) == 0);
    CHECK(fb::crc16({}) == 0);
    // a range
    const fb::Bytes padded = text_bytes("xx123456789yy");
    CHECK(fb::crc8(padded, 2, 11) == 0xF4);
    CHECK(fb::crc16(padded, 2, 11) == 0xFEE8);
}

TEST_CASE("the frame CRCs of the RFC 9639 examples are reproduced", "[flac-builder]") {
    const fb::Bytes e2 = from_hex(kExample2);
    REQUIRE(e2.size() == 0xE3);
    // the frame headers of example 2 (0x88..0x8e and 0xcc..0xd2): the CRC-8 is the last header byte
    CHECK(fb::crc8(e2, 0x88, 0x8E) == 0x99);
    CHECK(fb::crc8(e2, 0xCC, 0xD2) == 0xA4);
    // the CRC-16 covers the whole frame without its last two bytes
    CHECK(fb::crc16(e2, 0x88, 0xCC - 2) == at_be(e2, 0xCC - 2, 2));
    CHECK(at_be(e2, 0xCC - 2, 2) == 0xB810);
    CHECK(fb::crc16(e2, 0xCC, e2.size() - 2) == at_be(e2, e2.size() - 2, 2));
    CHECK(at_be(e2, e2.size() - 2, 2) == 0x1330);
    const fb::Bytes e3 = from_hex(kExample3);
    REQUIRE(e3.size() == 0x49);
    CHECK(fb::crc8(e3, 0x2A, 0x30) == 0xE9);
    CHECK(fb::crc16(e3, 0x2A, e3.size() - 2) == 0x57A3);
    const fb::Bytes e1 = from_hex(kExample1);
    REQUIRE(e1.size() == 0x39);
    CHECK(fb::crc8(e1, 0x2A, 0x30) == 0xBF);
    CHECK(fb::crc16(e1, 0x2A, e1.size() - 2) == 0xAA9A);
}

TEST_CASE("MD5 gives the RFC 1321 test suite and the RFC 9639 example sums", "[flac-builder]") {
    CHECK(hex_of(fb::md5({})) == "D41D8CD98F00B204E9800998ECF8427E");
    CHECK(hex_of(fb::md5(text_bytes("abc"))) == "900150983CD24FB0D6963F7D28E17F72");
    CHECK(hex_of(fb::md5(text_bytes("message digest"))) == "F96B697D7CB7938D525A2F31AAF161D0");
    CHECK(hex_of(fb::md5(text_bytes("12345678901234567890123456789012345678901234567890123456789012345678901234567890"))) ==
          "57EDF4A22BE3C955AC49DA2E2107B67A");
    // RFC 9639 D.1.4: the two samples 25588 and 10416 (0xf463b028 as bytes) have the MD5 of example 1
    CHECK(hex_of(fb::md5(from_hex("f463b028"))) == "3E84B41807DC690307586A3DAD1A2E0F");
    CHECK(hex_of(fb::md5_of_samples({{25588}, {10416}}, 16)) == "3E84B41807DC690307586A3DAD1A2E0F");
    // RFC 9639 D.2.9: 19 stereo samples
    CHECK(hex_of(fb::md5(from_hex(kExample2Samples))) == "D5B0564975E98B8D8B930422757B8103");
    // sign extension to whole bytes (RFC 9639 8.2): a 12-bit -1 is FF FF; a 4-bit -8 is F8
    CHECK(hex_of(fb::md5_of_samples({{-1}}, 12)) == hex_of(fb::md5(from_hex("ffff"))));
    CHECK(hex_of(fb::md5_of_samples({{-8}}, 4)) == hex_of(fb::md5(from_hex("f8"))));
    // interleaving: first sample of channel 1, first sample of channel 2, second sample of channel 1, ...
    CHECK(hex_of(fb::md5_of_samples({{1, 3}, {2, 4}}, 8)) == hex_of(fb::md5(from_hex("01020304"))));
}

// ---- the coded number

TEST_CASE("the coded number: RFC 9639 9.1.5 and the boundaries of each length", "[flac-builder]") {
    CHECK(hex_of(fb::encode_number(51000000000ull)) == "FEAF9FB5A3B880");   // the example of 9.1.5: 51 billion samples
    CHECK(hex_of(fb::encode_number(0)) == "00");
    CHECK(hex_of(fb::encode_number(0x7F)) == "7F");
    CHECK(hex_of(fb::encode_number(0x80)) == "C280");
    CHECK(hex_of(fb::encode_number(0x7FF)) == "DFBF");
    CHECK(hex_of(fb::encode_number(0x800)) == "E0A080");
    CHECK(hex_of(fb::encode_number(0xFFFF)) == "EFBFBF");
    CHECK(hex_of(fb::encode_number(0x10000)) == "F0908080");
    CHECK(hex_of(fb::encode_number(0x1FFFFF)) == "F7BFBFBF");
    CHECK(hex_of(fb::encode_number(0x200000)) == "F888808080");
    CHECK(hex_of(fb::encode_number(0x3FFFFFF)) == "FBBFBFBFBF");
    CHECK(hex_of(fb::encode_number(0x4000000)) == "FC8480808080");
    CHECK(hex_of(fb::encode_number(0x7FFFFFFF)) == "FDBFBFBFBFBF");
    CHECK(hex_of(fb::encode_number(0x80000000ull)) == "FE828080808080");
    CHECK(hex_of(fb::encode_number(0xFFFFFFFFFull)) == "FEBFBFBFBFBFBF");   // 2^36 - 1: the largest
    CHECK_THROWS(fb::encode_number(0x1000000000ull));
    // the length by value
    for (uint64_t v : {0x7Full, 0x80ull, 0x7FFull, 0x800ull, 0xFFFFull, 0x10000ull, 0x1FFFFFull, 0x200000ull, 0x3FFFFFFull, 0x4000000ull, 0x7FFFFFFFull, 0x80000000ull})
    {
        CAPTURE(v);
        CHECK(fb::encode_number(v).size() == (v <= 0x7F ? 1u : v <= 0x7FF ? 2u : v <= 0xFFFF ? 3u : v <= 0x1FFFFF ? 4u : v <= 0x3FFFFFF ? 5u : v <= 0x7FFFFFFF ? 6u : 7u));
    }
}

// ---- the tables

TEST_CASE("block size codes follow table 14", "[flac-builder]") {
    CHECK(fb::block_size_code(192) == 1);
    for (unsigned v = 2; v <= 5; ++v) CHECK(fb::block_size_code(144u << v) == v);    // 144 * 2^v: 576, 1152, 2304, 4608
    for (unsigned v = 8; v <= 15; ++v) CHECK(fb::block_size_code(1u << v) == v);     // 2^v: 256 ... 32768
    CHECK(fb::block_size_code(100) == 6);       // uncommon, minus 1 in 8 bits
    CHECK(fb::block_size_code(16) == 6);
    CHECK(fb::block_size_code(255) == 6);
    CHECK(fb::block_size_code(257) == 7);       // 257 - 1 = 256 does not fit 8 bits: the 16-bit form
    CHECK(fb::block_size_code(1000) == 7);
    CHECK(fb::block_size_code(65535) == 7);
}

TEST_CASE("sample rate codes follow table 15", "[flac-builder]") {
    const std::pair<uint32_t, unsigned> table[] = {{88200, 1}, {176400, 2}, {192000, 3}, {8000, 4},  {16000, 5}, {22050, 6},
                                                   {24000, 7}, {32000, 8},  {44100, 9},  {48000, 10}, {96000, 11}};
    for (auto [hz, code] : table) CHECK(fb::sample_rate_code(hz) == code);
    CHECK(fb::sample_rate_code(9000) == 12);      // kHz, 8 bits
    CHECK(fb::sample_rate_code(255000) == 12);
    CHECK(fb::sample_rate_code(11025) == 13);     // Hz, 16 bits
    CHECK(fb::sample_rate_code(7350) == 13);
    CHECK(fb::sample_rate_code(65535) == 13);
    CHECK(fb::sample_rate_code(70010) == 14);     // Hz / 10, 16 bits
    CHECK(fb::sample_rate_code(655350) == 14);
    CHECK(fb::sample_rate_code(1000000) == 0);    // only in STREAMINFO
    CHECK(fb::bit_depth_code(8) == 1);            // table 17
    CHECK(fb::bit_depth_code(12) == 2);
    CHECK(fb::bit_depth_code(16) == 4);
    CHECK(fb::bit_depth_code(20) == 5);
    CHECK(fb::bit_depth_code(24) == 6);
    CHECK(fb::bit_depth_code(32) == 7);
    CHECK(fb::bit_depth_code(4) == 0);
    CHECK(fb::bit_depth_code(18) == 0);
}

// ---- STREAMINFO

TEST_CASE("STREAMINFO is bit packed as RFC 9639 8.2 and example 1 say", "[flac-builder]") {
    fb::StreamInfo si;
    si.min_block = si.max_block = 4096;
    si.min_frame = si.max_frame = 15;
    si.rate = 44100;
    si.channels = 2;
    si.bits = 16;
    si.total_samples = 1;
    const fb::Bytes md5 = from_hex("3e84b41807dc690307586a3dad1a2e0f");
    for (size_t i = 0; i < 16; ++i) si.md5[i] = std::to_integer<uint8_t>(md5[i]);
    const fb::Bytes e1 = from_hex(kExample1);
    CHECK(fb::streaminfo(si) == slice(e1, 8, 42));
    CHECK(fb::stream({fb::streaminfo_block(si)}) == slice(e1, 0, 42));
    // hand computed: rate 96000 = 0x17700 in 20 bits, 8 channels = 0b111, 24 bits = 23 = 0b10111, 36 one bits
    fb::StreamInfo big;
    big.min_block = 16;
    big.max_block = 65535;
    big.min_frame = 0;
    big.max_frame = 0xFFFFFF;
    big.rate = 96000;
    big.channels = 8;
    big.bits = 24;
    big.total_samples = 0xFFFFFFFFFull;
    const fb::Bytes p = fb::streaminfo(big);
    REQUIRE(p.size() == 34);
    CHECK(hex_of(slice(p, 0, 10)) == "0010FFFF000000FFFFFF");
    CHECK(hex_of(slice(p, 10, 18)) == "17700F7FFFFFFFFF");
    CHECK(hex_of(slice(p, 18, 34)) == "00000000000000000000000000000000");
    // the example with total samples 19 and 32 kHz mono 8 bits (examples 2 and 3)
    fb::StreamInfo three;
    three.min_block = three.max_block = 4096;
    three.min_frame = three.max_frame = 31;
    three.rate = 32000;
    three.channels = 1;
    three.bits = 8;
    three.total_samples = 24;
    const fb::Bytes e3 = from_hex(kExample3);
    const fb::Bytes q = fb::streaminfo(three);
    CHECK(slice(q, 0, 18) == slice(e3, 8, 26));   // up to the MD5, which example 3 does not repeat in the text
}

// ---- the metadata blocks

TEST_CASE("RFC 9639 example 2: the metadata blocks byte for byte", "[flac-builder]") {
    const fb::Bytes e2 = from_hex(kExample2);
    fb::StreamInfo si;
    si.min_block = si.max_block = 16;
    si.min_frame = 23;
    si.max_frame = 68;
    si.rate = 44100;
    si.channels = 2;
    si.bits = 16;
    si.total_samples = 19;
    const fb::Bytes md5 = from_hex("d5b0564975e98b8d8b930422757b8103");
    for (size_t i = 0; i < 16; ++i) si.md5[i] = std::to_integer<uint8_t>(md5[i]);
    const fb::Bytes meta = fb::stream({fb::streaminfo_block(si), fb::seektable({fb::SeekPoint{0, 0, 16}}),
                                       fb::vorbis_comment("reference libFLAC 1.3.3 20190804", {"TITLE=\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"}), fb::padding(6)});
    REQUIRE(meta.size() == 0x88);
    CHECK(hex_of(meta) == hex_of(slice(e2, 0, 0x88)));
}

TEST_CASE("RFC 9639 example 1: the whole file byte for byte, with wasted bits", "[flac-builder]") {
    const fb::Bytes e1 = from_hex(kExample1);
    fb::FrameSpec f;
    f.number = 0;
    f.rate = 44100;
    f.channels_code = 1;
    f.bits = 16;
    f.samples = {{25588}, {10416}};
    f.wasted = {2, 4};
    f.kind = fb::FrameSpec::Verbatim;
    CHECK(hex_of(fb::frame(f)) == hex_of(slice(e1, 0x2A, e1.size())));
    // the same stream assembled from the parts
    fb::StreamInfo si;
    si.min_block = si.max_block = 4096;
    si.min_frame = si.max_frame = 15;
    si.total_samples = 1;
    si.md5 = fb::md5_of_samples(f.samples, 16);
    CHECK(hex_of(fb::stream({fb::streaminfo_block(si)}, fb::frame(f))) == hex_of(e1));
}

TEST_CASE("the frame headers of the RFC 9639 examples", "[flac-builder]") {
    const fb::Bytes e2 = from_hex(kExample2);
    const fb::Bytes e3 = from_hex(kExample3);
    // example 2, first frame: block size 16 (8-bit uncommon form), 44.1 kHz, side-right, 16 bits, frame number 0
    fb::FrameSpec a;
    a.number = 0;
    a.channels_code = 9;
    a.samples = {std::vector<int32_t>(16, 0), std::vector<int32_t>(16, 0)};
    a.kind = fb::FrameSpec::Constant;
    CHECK(hex_of(slice(fb::frame(a), 0, 7)) == hex_of(slice(e2, 0x88, 0x8F)));
    // example 2, second frame: 3 samples, independent stereo, frame number 1
    fb::FrameSpec b;
    b.number = 1;
    b.channels_code = 1;
    b.samples = {{0, 0, 0}, {0, 0, 0}};
    b.kind = fb::FrameSpec::Constant;
    CHECK(hex_of(slice(fb::frame(b), 0, 7)) == hex_of(slice(e2, 0xCC, 0xD3)));
    // example 3: 24 samples, 32 kHz, mono, 8 bits
    fb::FrameSpec c;
    c.number = 0;
    c.rate = 32000;
    c.channels_code = 0;
    c.bits = 8;
    c.samples = {std::vector<int32_t>(24, 0)};
    c.kind = fb::FrameSpec::Constant;
    CHECK(hex_of(slice(fb::frame(c), 0, 7)) == hex_of(slice(e3, 0x2A, 0x31)));
}

TEST_CASE("the last-block flag and the declared size", "[flac-builder]") {
    const fb::Bytes s = fb::stream({fb::block(0, fb::Bytes(34)), fb::padding(3), fb::block(5, fb::Bytes(2))});
    CHECK(std::to_integer<unsigned>(s[4]) == 0x00);                     // STREAMINFO: not last
    CHECK(std::to_integer<unsigned>(s[4 + 4 + 34]) == 0x01);            // PADDING: type 1, not last
    CHECK(std::to_integer<unsigned>(s[4 + 4 + 34 + 4 + 3]) == 0x85);    // CUESHEET: type 5, last
    CHECK(at_be(s, 4 + 1, 3) == 34);
    // an explicit flag wins
    const fb::Bytes forced = fb::stream({fb::block(0, fb::Bytes(34), true), fb::padding(1)});
    CHECK(std::to_integer<unsigned>(forced[4]) == 0x80);
    CHECK(std::to_integer<unsigned>(forced[4 + 4 + 34]) == 0x81);       // PADDING is last, too
    const fb::Bytes none = fb::stream({fb::block(1, fb::Bytes(1), false)});
    CHECK(std::to_integer<unsigned>(none[4]) == 0x01);
    // a declared size differs from the payload
    const fb::Bytes d = fb::stream({fb::block(1, fb::Bytes(2), {}, 0xABCDEFu)});
    CHECK(at_be(d, 5, 3) == 0xABCDEFu);
    CHECK(d.size() == 4 + 4 + 2);
    // a type of 126 and the empty stream
    CHECK(std::to_integer<unsigned>(fb::stream({fb::block(126, {})})[4]) == 0xFE);
    CHECK(fb::stream({}) == text_bytes("fLaC"));
}

TEST_CASE("PADDING, APPLICATION and SEEKTABLE layouts", "[flac-builder]") {
    const fb::Block pad = fb::padding(5);
    CHECK(pad.type == 1);
    CHECK(pad.payload == fb::Bytes(5, std::byte{0}));
    const fb::Block app = fb::application("abcd", from_hex("0102"));
    CHECK(app.type == 2);
    CHECK(hex_of(app.payload) == "616263640102");
    CHECK(hex_of(fb::application("ab", {}).payload) == "61622020");
    const fb::Block seek = fb::seektable({fb::SeekPoint{0, 0, 16}, fb::SeekPoint{4096, 0x1234, 4096}, fb::placeholder_seek_point()});
    CHECK(seek.type == 3);
    REQUIRE(seek.payload.size() == 3 * 18);
    CHECK(hex_of(slice(seek.payload, 18, 36)) == "0000000000001000" "0000000000001234" "1000");
    CHECK(hex_of(slice(seek.payload, 36, 54)) == "FFFFFFFFFFFFFFFF" "0000000000000000" "0000");
}

TEST_CASE("VORBIS_COMMENT layout: little-endian lengths, raw fields", "[flac-builder]") {
    const fb::Block v = fb::vorbis_comment("ab", {"A=b", "C=dd"});
    CHECK(v.type == 4);
    CHECK(hex_of(v.payload) == "02000000" "6162" "02000000" "03000000" "413D62" "04000000" "433D6464");
    CHECK(v.payload.size() == 25);
    // without fields, and a lying count
    CHECK(hex_of(fb::vorbis_comment("", {}).payload) == "00000000" "00000000");
    CHECK(hex_of(fb::vorbis_comment("x", {"y"}, 7).payload) == "01000000" "78" "07000000" "01000000" "79");
    // a 300-byte field: the length is 0x012C little endian
    const fb::Block longf = fb::vorbis_comment("", {"T=" + std::string(298, 'x')});
    CHECK(hex_of(slice(longf.payload, 8, 12)) == "2C010000");
}

TEST_CASE("PICTURE layout", "[flac-builder]") {
    const fb::Block p = fb::picture(3, "image/png", "d", 1, 2, 24, 0, from_hex("aabbcc"));
    CHECK(p.type == 6);
    CHECK(hex_of(p.payload) ==
          "00000003" "00000009" "696D6167652F706E67" "00000001" "64" "00000001" "00000002" "00000018" "00000000" "00000003" "AABBCC");
    // a URI picture
    const fb::Block u = fb::picture(0, "-->", "", 0, 0, 0, 0, text_bytes("http://x/y.png"));
    CHECK(hex_of(slice(u.payload, 0, 15)) == "00000000" "00000003" "2D2D3E" "00000000");
}

TEST_CASE("CUESHEET layout of a CD-DA with 2 tracks and the lead-out", "[flac-builder]") {
    fb::CueTrack t1;
    t1.offset = 0;
    t1.number = 1;
    t1.isrc = "USRC17607839";
    t1.indexes = {{0, 1}, {588, 2}};
    fb::CueTrack t2;
    t2.offset = 588 * 10;
    t2.number = 2;
    t2.non_audio = true;
    t2.pre_emphasis = true;
    t2.indexes = {{0, 1}};
    fb::CueTrack lead_out;
    lead_out.offset = 588 * 20;
    lead_out.number = 170;
    const fb::Block c = fb::cuesheet("1234567890123", 88200, true, {t1, t2, lead_out});
    CHECK(c.type == 5);
    // 396 fixed bytes + (36 + 2*12) + (36 + 12) + 36
    REQUIRE(c.payload.size() == 396 + 60 + 48 + 36);
    CHECK(hex_of(slice(c.payload, 0, 13)) == "31323334353637383930313233");
    CHECK(c.payload[13] == std::byte{0});
    CHECK(c.payload[127] == std::byte{0});
    CHECK(at_be(c.payload, 128, 8) == 88200);
    CHECK(c.payload[136] == std::byte{0x80});                  // the CD-DA flag
    CHECK(hex_of(slice(c.payload, 137, 138)) == "00");          // reserved
    CHECK(c.payload[394] == std::byte{0});
    CHECK(c.payload[395] == std::byte{3});                      // the number of tracks
    CHECK(at_be(c.payload, 396, 8) == 0);
    CHECK(c.payload[404] == std::byte{1});
    CHECK(hex_of(slice(c.payload, 405, 417)) == "555352433137363037383339");
    CHECK(c.payload[417] == std::byte{0});                      // audio, no pre-emphasis
    CHECK(c.payload[431] == std::byte{2});                      // two index points
    CHECK(at_be(c.payload, 432, 8) == 0);
    CHECK(c.payload[440] == std::byte{1});
    CHECK(hex_of(slice(c.payload, 441, 444)) == "000000");     // reserved
    CHECK(at_be(c.payload, 444, 8) == 588);
    CHECK(c.payload[452] == std::byte{2});
    const size_t track2 = 396 + 36 + 24;
    CHECK(at_be(c.payload, track2, 8) == 5880);
    CHECK(c.payload[track2 + 8] == std::byte{2});
    CHECK(hex_of(slice(c.payload, track2 + 9, track2 + 21)) == "000000000000000000000000");   // no ISRC: 12 NULs
    CHECK(c.payload[track2 + 21] == std::byte{0xC0});          // non-audio and pre-emphasis
    CHECK(c.payload[track2 + 35] == std::byte{1});
    const size_t out = track2 + 36 + 12;
    CHECK(at_be(c.payload, out, 8) == 11760);
    CHECK(c.payload[out + 8] == std::byte{170});
    CHECK(c.payload[out + 35] == std::byte{0});                // the lead-out has no index points
}

// ---- frames

TEST_CASE("the uncommon block size and sample rate follow the coded number", "[flac-builder]") {
    fb::FrameSpec f;
    f.number = 300;      // two bytes: C4 AC
    f.block_size = 1000; // 16-bit form: 999 = 0x03E7
    f.rate = 11025;      // Hz form: 0x2B11
    f.channels_code = 0;
    f.bits = 8;
    f.samples = {std::vector<int32_t>(1000, 5)};
    f.kind = fb::FrameSpec::Constant;
    const fb::Bytes b = fb::frame(f);
    CHECK(hex_of(slice(b, 0, 10)) == "FFF8" "7D" "02" "C4AC" "03E7" "2B11");   // codes 7 and 13 | channels 0, depth code 1
    CHECK(b[10] == static_cast<std::byte>(fb::crc8(b, 0, 10)));
    // kHz form (9000 -> 9) and Hz/10 form (70010 -> 7001 = 0x1B59)
    f.block_size = 100;
    f.samples = {std::vector<int32_t>(100, 5)};
    f.rate = 9000;
    f.number = 0;
    CHECK(hex_of(slice(fb::frame(f), 0, 7)) == "FFF8" "6C" "02" "00" "63" "09");
    f.rate = 70010;
    CHECK(hex_of(slice(fb::frame(f), 0, 8)) == "FFF8" "6E" "02" "00" "63" "1B59");
    // variable block size: the sample number, the blocking strategy bit set
    f.variable = true;
    f.number = 51000000000ull;
    f.rate = 44100;
    const fb::Bytes v = fb::frame(f);
    CHECK(hex_of(slice(v, 0, 4)) == "FFF9" "69" "02");
    CHECK(hex_of(slice(v, 4, 11)) == "FEAF9FB5A3B880");
    // the overrides
    fb::FrameSpec o;
    o.rate = 48000;
    o.bits = 16;
    o.channels_code = 1;
    o.samples = {{1}, {2}};
    o.rate_code = 0u;
    o.bits_code = 0u;
    o.block_code = 7u;
    const fb::Bytes ob = fb::frame(o);
    CHECK(hex_of(slice(ob, 0, 7)) == "FFF8" "70" "10" "00" "0000");   // the 16-bit block size field follows the number
}

TEST_CASE("every stereo decorrelation code stores the side channel with one more bit", "[flac-builder]") {
    // left-side, 16 bits: left 32767, right -32768 -> side 65535 needs 17 bits: 0 1111 1111 1111 1111
    fb::FrameSpec f;
    f.number = 0;
    f.channels_code = 8;
    f.bits = 16;
    f.samples = {{32767}, {-32768}};
    fb::Bytes want = from_hex("FFF8 69 88 00 00");
    want.push_back(static_cast<std::byte>(fb::crc8(want)));
    fb::detail::append(want, from_hex("02 7FFF 02 7FFF80"));
    fb::detail::put_be(want, fb::crc16(want), 2);
    CHECK(hex_of(fb::frame(f)) == hex_of(want));
    // side-right: the side channel comes first, the right channel has 16 bits
    f.channels_code = 9;
    // the subframes are not byte aligned in between: 8 + 17 + 8 + 16 = 49 bits, padded to 56 bits
    {
        fb::BitWriter w;
        w.put(0x02, 8);
        w.put(0xFFFF, 17);
        w.put(0x02, 8);
        w.put(0x8000, 16);
        w.align();
        want = from_hex("FFF8 69 98 00 00");
        want.push_back(static_cast<std::byte>(fb::crc8(want)));
        fb::detail::append(want, w.bytes());
        fb::detail::put_be(want, fb::crc16(want), 2);
    }
    CHECK(hex_of(fb::frame(f)) == hex_of(want));
    // mid-side, 8 bits: left 3, right 4 -> mid (3 + 4) >> 1 = 3 in 8 bits, side -1 in 9 bits
    f.channels_code = 10;
    f.bits = 8;
    f.samples = {{3}, {4}};
    {
        fb::BitWriter w;
        w.put(0x02, 8);
        w.put(0x03, 8);
        w.put(0x02, 8);
        w.put(0x1FF, 9);
        w.align();
        want = from_hex("FFF8 69 A2 00 00");
        want.push_back(static_cast<std::byte>(fb::crc8(want)));
        fb::detail::append(want, w.bytes());
        fb::detail::put_be(want, fb::crc16(want), 2);
    }
    CHECK(hex_of(fb::frame(f)) == hex_of(want));
    // mid-side with negative odd sums: floor division by shifting: (-3 + -4) >> 1 = -4, side = 1
    f.samples = {{-3}, {-4}};
    {
        fb::BitWriter w;
        w.put(0x02, 8);
        w.put_signed(-4, 8);
        w.put(0x02, 8);
        w.put_signed(1, 9);
        w.align();
        want = from_hex("FFF8 69 A2 00 00");
        want.push_back(static_cast<std::byte>(fb::crc8(want)));
        fb::detail::append(want, w.bytes());
        fb::detail::put_be(want, fb::crc16(want), 2);
    }
    CHECK(hex_of(fb::frame(f)) == hex_of(want));
}

TEST_CASE("a CONSTANT subframe stores one sample; a wasted-bits subframe stores fewer bits", "[flac-builder]") {
    fb::FrameSpec f;
    f.number = 0;
    f.channels_code = 0;
    f.bits = 8;
    f.kind = fb::FrameSpec::Constant;
    f.samples = {std::vector<int32_t>(20, -2)};
    fb::Bytes want = from_hex("FFF8 69 02 00 13");   // block size 20: code 6, 8-bit 19 = 0x13; 44100: code 9; mono, 8 bits
    want.push_back(static_cast<std::byte>(fb::crc8(want)));
    fb::detail::append(want, from_hex("00 FE"));      // constant, no wasted bits, -2
    fb::detail::put_be(want, fb::crc16(want), 2);
    CHECK(hex_of(fb::frame(f)) == hex_of(want));
    // unequal samples are refused for CONSTANT
    f.samples = {{1, 2}};
    CHECK_THROWS(fb::frame(f));
    // 3 wasted bits: flag 1, then 0b001 (k - 1 = 2 in unary); the constant 8 stored in 5 bits
    f.samples = {std::vector<int32_t>(20, 8)};
    f.wasted = {3};
    fb::BitWriter w;
    w.put(0, 1);
    w.put(0, 6);
    w.put(1, 1);
    w.put(0b001, 3);
    w.put(1, 5);   // 8 >> 3
    w.align();
    want = from_hex("FFF8 69 02 00 13");
    want.push_back(static_cast<std::byte>(fb::crc8(want)));
    fb::detail::append(want, w.bytes());
    fb::detail::put_be(want, fb::crc16(want), 2);
    CHECK(hex_of(fb::frame(f)) == hex_of(want));
}

TEST_CASE("corrupted CRCs and refused frames", "[flac-builder]") {
    fb::FrameSpec f;
    f.channels_code = 0;
    f.bits = 8;
    f.samples = {{1, 2, 3, 4}};
    const fb::Bytes good = fb::frame(f);
    f.bad_crc8 = true;
    const fb::Bytes bad8 = fb::frame(f);
    f.bad_crc8 = false;
    f.bad_crc16 = true;
    const fb::Bytes bad16 = fb::frame(f);
    REQUIRE(good.size() == bad8.size());
    REQUIRE(good.size() == bad16.size());
    CHECK(good.size() == 4 + 1 + 1 + 1 + 1 + 4 + 2);   // header 4 + number + uncommon block size 1 + CRC-8 + subframe header 1 + 4 samples + CRC-16
    size_t differs8 = 0, differs16 = 0;
    for (size_t i = 0; i < good.size(); ++i) {
        differs8 += good[i] != bad8[i];
        differs16 += good[i] != bad16[i];
    }
    CHECK(differs8 >= 2);   // the CRC-8 byte, and the CRC-16 over the changed header
    CHECK(differs16 == 2);  // only the two CRC-16 bytes
    CHECK(fb::crc16(good, 0, good.size() - 2) == at_be(good, good.size() - 2, 2));
    CHECK(fb::crc8(good, 0, 6) == std::to_integer<unsigned>(good[6]));
    // wrong number of channels or samples
    f.bad_crc16 = false;
    f.samples = {{1}, {2}};
    CHECK_THROWS(fb::frame(f));
    f.channels_code = 1;
    f.samples = {{1, 2}, {3}};
    CHECK_THROWS(fb::frame(f));
}

TEST_CASE("pcm_samples stay inside the bit depth and differ per channel", "[flac-builder]") {
    for (unsigned bits : {4u, 8u, 12u, 16u, 20u, 24u, 32u}) {
        const auto s = fb::pcm_samples(3, 500, bits);
        REQUIRE(s.size() == 3);
        const int64_t lo = -(int64_t(1) << (bits - 1)), hi = (int64_t(1) << (bits - 1)) - 1;
        bool channels_differ = false, varies = false;
        for (size_t i = 0; i < 500; ++i) {
            for (const auto& c : s) {
                CHECK(c[i] >= lo);
                CHECK(c[i] <= hi);
            }
            channels_differ |= s[0][i] != s[1][i];
            varies |= s[0][i] != s[0][0];
        }
        CHECK(channels_differ);
        CHECK(varies);
    }
    CHECK(fb::pcm_samples(2, 10, 16) == fb::pcm_samples(2, 10, 16));   // deterministic
    CHECK(fb::pcm_samples(1, 10, 16, 5)[0][0] == fb::pcm_samples(1, 15, 16)[0][5]);   // `start` continues the sequence
}

TEST_CASE("a built stream: every frame ends in its own CRC-16 and STREAMINFO matches", "[flac-builder]") {
    for (unsigned code : {1u, 8u, 9u, 10u}) {
        for (fb::FrameSpec::Kind kind : {fb::FrameSpec::Constant, fb::FrameSpec::Verbatim}) {
            fb::StreamSpec spec;
            spec.channels = 2;
            spec.stereo_code = code;
            spec.kind = kind;
            spec.block_size = 1152;
            spec.total_samples = 1152 * 2 + 100;
            const fb::Audio a = fb::audio(spec);
            REQUIRE(a.frame_offsets.size() == 3);
            for (size_t i = 0; i < 3; ++i) {
                const size_t from = a.frame_offsets[i], to = i + 1 < 3 ? a.frame_offsets[i + 1] : a.frames.size();
                CHECK(fb::crc16(a.frames, from, to - 2) == at_be(a.frames, to - 2, 2));
                CHECK(std::to_integer<unsigned>(a.frames[from]) == 0xFF);
                CHECK(std::to_integer<unsigned>(a.frames[from + 1]) == 0xF8);
            }
            CHECK(a.info.total_samples == 2404);
            CHECK(a.info.min_block == 1152);
            CHECK(a.info.max_block == 1152);
            CHECK(a.info.min_frame <= a.info.max_frame);
            CHECK(a.samples[0].size() == 2404);
            CHECK(a.info.md5 == fb::md5_of_samples(a.samples, 16));
        }
    }
    // a single short block is its own minimum; a variable stream has the sample numbers as coded numbers
    fb::StreamSpec one;
    one.total_samples = 100;
    CHECK(fb::audio(one).info.min_block == 100);
    CHECK(fb::audio(one).info.max_block == 100);
    one.total_samples = 1;   // STREAMINFO block sizes stay within 16-65535 (8.2) even when the single block is shorter
    CHECK(fb::audio(one).info.min_block == 16);
    CHECK(fb::audio(one).info.max_block == 16);
    CHECK(fb::audio(one).info.total_samples == 1);
    fb::StreamSpec var;
    var.block_sizes = {4096, 1000, 2000};
    const fb::Audio v = fb::audio(var);
    CHECK(v.info.total_samples == 7096);
    CHECK(v.info.min_block == 1000);   // the last block (2000) is excluded; 4096 and 1000 count
    CHECK(v.info.max_block == 4096);
    REQUIRE(v.frame_offsets.size() == 3);
    CHECK(std::to_integer<unsigned>(v.frames[v.frame_offsets[1] + 1]) == 0xF9);
    // the number of the second frame: 4096 as a 3-byte coded number E1 80 80? 4096 = 0x1000 -> E1 80 80
    CHECK(hex_of(slice(v.frames, v.frame_offsets[1] + 4, v.frame_offsets[1] + 7)) == "E18080");
    // total 0 in STREAMINFO and no MD5
    fb::StreamSpec unknown;
    unknown.streaminfo_total = false;
    unknown.set_md5 = false;
    const fb::Audio u = fb::audio(unknown);
    CHECK(u.info.total_samples == 0);
    CHECK(u.info.md5 == std::array<uint8_t, 16>{});
}

TEST_CASE("SparseSource is shared with the RIFF builder", "[flac-builder]") {
    const fb::Bytes s = fb::stream({fb::padding(2)});
    fb::SparseSource src(1ull << 33, {{0, s}});
    std::vector<std::byte> head(4);
    CHECK(src.read_at(0, head) == 4);
    CHECK(head == text_bytes("fLaC"));
    CHECK(src.size() == (1ull << 33));
}

// ---- the export for tools/check/flac_reference.py --selftest

namespace {

// A tiny PNG by hand: 1x1 RGB, one stored deflate block (RFC 2083, RFC 1950/1951).
fb::Bytes tiny_png() {
    auto crc32 = [](const fb::Bytes& data) {
        uint32_t crc = 0xFFFFFFFFu;
        for (std::byte b : data) {
            crc ^= std::to_integer<uint32_t>(b);
            for (int k = 0; k < 8; ++k) crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
        return ~crc;
    };
    auto chunk = [&](const char* type, const fb::Bytes& payload) {
        fb::Bytes body = text_bytes(type);
        fb::detail::append(body, payload);
        fb::Bytes out;
        fb::detail::put_be(out, payload.size(), 4);
        fb::detail::append(out, body);
        fb::detail::put_be(out, crc32(body), 4);
        return out;
    };
    fb::Bytes png = from_hex("89504E470D0A1A0A");
    fb::Bytes ihdr;
    fb::detail::put_be(ihdr, 1, 4);
    fb::detail::put_be(ihdr, 1, 4);
    fb::detail::append(ihdr, from_hex("0802000000"));   // 8 bits, colour type 2 (RGB), deflate, no filter method, no interlace
    fb::detail::append(png, chunk("IHDR", ihdr));
    const fb::Bytes raw = from_hex("00 FF8000");      // filter byte 0, one orange pixel
    uint32_t s1 = 1, s2 = 0;                          // Adler-32
    for (std::byte b : raw) {
        s1 = (s1 + std::to_integer<uint32_t>(b)) % 65521;
        s2 = (s2 + s1) % 65521;
    }
    fb::Bytes z = from_hex("7801 01 0400 FBFF");      // zlib header, final stored block of 4 bytes (LEN, NLEN)
    fb::detail::append(z, raw);
    fb::detail::put_be(z, (s2 << 16) | s1, 4);
    fb::detail::append(png, chunk("IDAT", z));
    fb::detail::append(png, chunk("IEND", {}));
    return png;
}

struct Entry {
    std::string name;
    uint32_t rate = 0;
    unsigned channels = 0, bits = 0;
    uint64_t samples = 0;             // the true number of samples
    uint64_t streaminfo_total = 0;    // as STREAMINFO says
    bool md5 = true;
    bool variable = false;
    size_t frames = 0;
    uint64_t first_frame = 0;         // offset of the first frame
    uint64_t file_size = 0;
    std::vector<unsigned> blocks;     // metadata block types in order
    std::map<std::string, std::string> tags;   // lower-case names (several values of one name are joined with "; ")
    unsigned pictures = 0;
    std::string channel_mask;         // "" or the WAVEFORMATEXTENSIBLE_CHANNEL_MASK text
    bool external_reader = true;      // ffprobe is expected to read it
    std::string note;
};

std::string json_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\r')
            out += "\\r";
        else if (c == '\n')
            out += "\\n";
        else {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
    }
    return out;
}

}  // namespace

TEST_CASE("export FLAC files for the ffprobe and flac self-check", "[.flac-builder-export]") {
    const std::string dir = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    fs::create_directories(dir);
    std::vector<Entry> entries;
    auto put = [&](Entry e, const fb::Audio& a, const std::vector<fb::Block>& extra, bool variable, const std::string& name) {
        std::vector<fb::Block> blocks{fb::streaminfo_block(a.info)};
        blocks.insert(blocks.end(), extra.begin(), extra.end());
        const fb::Bytes bytes = fb::stream(blocks, a.frames);
        std::ofstream out(fs::path(dir) / name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(out.good());
        e.name = name;
        e.rate = a.info.rate;
        e.channels = a.info.channels;
        e.bits = a.info.bits;
        e.samples = a.samples.empty() ? 0 : a.samples[0].size();
        e.streaminfo_total = a.info.total_samples;
        e.md5 = a.info.md5 != std::array<uint8_t, 16>{};
        e.variable = variable;
        e.frames = a.frame_offsets.size();
        e.first_frame = bytes.size() - a.frames.size();
        e.file_size = bytes.size();
        e.blocks.clear();
        for (const fb::Block& b : blocks) e.blocks.push_back(b.type);
        entries.push_back(std::move(e));
    };
    auto simple = [&](const std::string& name, const fb::StreamSpec& spec, std::vector<fb::Block> extra = {}, Entry e = {}) {
        put(std::move(e), fb::audio(spec), extra, spec.variable || !spec.block_sizes.empty(), name);
    };
    auto spec_of = [](uint32_t rate, unsigned channels, unsigned bits, uint64_t total = 5000, uint32_t block = 4096) {
        fb::StreamSpec s;
        s.rate = rate;
        s.channels = channels;
        s.bits = bits;
        s.total_samples = total;
        s.block_size = block;
        return s;
    };

    // ---- mono at 8, 16 and 24 bits
    for (unsigned bits : {8u, 16u, 24u}) simple("mono_" + std::to_string(bits) + "bit.flac", spec_of(44100, 1, bits));
    // ---- stereo 16 bits with every channel code, and 24 and 32 bits with mid-side (the 33-bit side channel)
    {
        const std::pair<unsigned, const char*> codes[] = {{1, "independent"}, {8, "leftside"}, {9, "sideright"}, {10, "midside"}};
        for (auto [code, name] : codes) {
            fb::StreamSpec s = spec_of(44100, 2, 16);
            s.stereo_code = code;
            simple(std::string("stereo16_") + name + ".flac", s);
            fb::StreamSpec c = s;
            c.kind = fb::FrameSpec::Constant;
            simple(std::string("stereo16_") + name + "_constant.flac", c);
        }
        fb::StreamSpec s24 = spec_of(48000, 2, 24);
        s24.stereo_code = 10;
        simple("stereo24_midside.flac", s24);
        fb::StreamSpec s32 = spec_of(96000, 2, 32);
        s32.stereo_code = 8;
        simple("stereo32_leftside.flac", s32);
        s32.stereo_code = 9;
        simple("stereo32_sideright.flac", s32);
        s32.stereo_code = 10;
        simple("stereo32_midside.flac", s32);
        fb::StreamSpec s8 = spec_of(8000, 2, 8);
        s8.stereo_code = 10;
        simple("stereo8_midside.flac", s8);
    }
    // ---- 3 to 8 channels with the default layouts of 9.1.3
    for (unsigned ch = 3; ch <= 8; ++ch) simple(std::to_string(ch) + "ch_16bit.flac", spec_of(48000, ch, 16, 3000));
    simple("6ch_24bit.flac", spec_of(48000, 6, 24, 3000));
    // ---- bit depths
    for (unsigned bits : {4u, 12u, 20u, 32u}) simple("mono_" + std::to_string(bits) + "bit.flac", spec_of(44100, 1, bits));
    simple("stereo12_independent.flac", spec_of(44100, 2, 12));
    // ---- rates
    for (uint32_t rate : {8000u, 22050u, 32000u, 48000u, 96000u, 192000u, 88200u, 176400u, 24000u, 16000u})
        simple("rate_" + std::to_string(rate) + ".flac", spec_of(rate, 2, 16, 4000));
    simple("rate_11025_hz16.flac", spec_of(11025, 2, 16, 4000));        // the Hz form
    simple("rate_9000_khz8.flac", spec_of(9000, 2, 16, 4000));          // the kHz form
    simple("rate_7350_hz16.flac", spec_of(7350, 1, 16, 4000));
    simple("rate_70010_hz10.flac", spec_of(70010, 1, 16, 4000));        // the Hz / 10 form
    simple("rate_655350_hz10.flac", spec_of(655350, 1, 16, 4000));      // the largest STREAMINFO rate in that form
    {
        fb::StreamSpec s = spec_of(44100, 2, 16, 4000);
        s.rate_code = 0u;
        s.bits_code = 0u;
        simple("rate_and_depth_from_streaminfo.flac", s);
        fb::StreamSpec r = spec_of(1000000, 1, 16, 4000);
        simple("rate_1000000_streaminfo_only.flac", r);   // code 0 chosen by the builder
    }
    // ---- block sizes
    {
        fb::StreamSpec s = spec_of(44100, 2, 16, 1152 * 3 + 100, 1152);
        simple("block_1152_fixed_last_100.flac", s);
        s = spec_of(44100, 2, 16, 4096 * 2 + 100, 4096);
        simple("block_4096_fixed_last_100.flac", s);
        s = spec_of(44100, 1, 16, 1000, 100);
        simple("block_100_fixed_uncommon8.flac", s);
        s = spec_of(44100, 1, 16, 5000, 1000);
        simple("block_1000_fixed_uncommon16.flac", s);
        s = spec_of(44100, 1, 16, 16 * 5, 16);
        simple("block_16_fixed.flac", s);
        s = spec_of(44100, 1, 16, 16384 * 2 + 5, 16384);
        s.kind = fb::FrameSpec::Constant;
        simple("block_16384_constant.flac", s);
        // every table 14 value in one variable block size stream
        fb::StreamSpec all = spec_of(44100, 1, 8);
        all.block_sizes = {192, 576, 1152, 2304, 4608, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 100, 1000, 16, 70};
        all.kind = fb::FrameSpec::Constant;
        simple("block_every_code_variable.flac", all);
        // a variable block size stream with ordinary sizes
        fb::StreamSpec v = spec_of(44100, 2, 16);
        v.block_sizes = {4096, 1000, 2000, 16, 700};
        simple("block_variable.flac", v);
        // a fixed block size stream with a frame number above 127 (a two-byte coded number): 300 frames of 16 samples
        fb::StreamSpec many = spec_of(8000, 1, 8, 16 * 300, 16);
        many.kind = fb::FrameSpec::Constant;
        simple("fixed_300_frames_coded_number.flac", many);
        // a variable stream whose sample numbers need 3 and 4 bytes
        fb::StreamSpec wide = spec_of(44100, 1, 8);
        wide.block_sizes = {32768, 32768, 32768, 32768, 32768};
        wide.kind = fb::FrameSpec::Constant;
        simple("block_variable_sample_numbers.flac", wide);
        // the second frame starts at sample 2047 = 0x7FF (the largest two-byte coded number) or at 2048 = 0x800 (the smallest three-byte one)
        fb::StreamSpec edge = spec_of(44100, 1, 8);
        edge.block_sizes = {2047, 16, 16};
        edge.kind = fb::FrameSpec::Constant;
        simple("block_variable_number_0x7ff.flac", edge);
        edge.block_sizes = {2048, 16, 16};
        simple("block_variable_number_0x800.flac", edge);
    }
    // ---- FIXED and LPC subframes with the Rice coded residual (RFC 9639 9.2.5-9.2.7)
    {
        for (unsigned order = 0; order <= 4; ++order) {
            fb::StreamSpec s = spec_of(44100, 2, 16);
            s.kind = fb::FrameSpec::Fixed;
            s.order = order;
            simple("fixed_order" + std::to_string(order) + ".flac", s);
        }
        fb::StreamSpec s = spec_of(44100, 2, 16);
        s.kind = fb::FrameSpec::Fixed;
        s.order = 2;
        s.stereo_code = 10;
        s.partition_order = 4;
        simple("fixed_order2_midside_partitions4.flac", s);
        s.stereo_code = 8;
        s.order = 3;
        s.partition_order = 8;
        simple("fixed_order3_leftside_partitions8.flac", s);
        s.stereo_code = 9;
        s.order = 1;
        s.partition_order = 1;
        simple("fixed_order1_sideright_partitions1.flac", s);
        s = spec_of(44100, 2, 16);
        s.kind = fb::FrameSpec::Fixed;
        s.order = 1;
        s.wasted = {2, 3};
        simple("fixed_order1_wasted_bits.flac", s);
        s = spec_of(44100, 1, 8);
        s.kind = fb::FrameSpec::Fixed;
        s.order = 2;
        s.rice = {0};
        simple("fixed_order2_rice0.flac", s);
        s = spec_of(44100, 2, 16);
        s.kind = fb::FrameSpec::Fixed;
        s.order = 1;
        s.rice = {14};
        simple("fixed_order1_rice14.flac", s);
        s = spec_of(44100, 1, 16);
        s.kind = fb::FrameSpec::Fixed;
        s.order = 0;
        s.rice5 = true;
        s.rice = {30};
        simple("fixed_order0_rice5_30.flac", s);
        s = spec_of(44100, 1, 16);
        s.kind = fb::FrameSpec::Fixed;
        s.order = 2;
        s.partition_order = 2;
        s.rice = {fb::kRiceEscape, 4, fb::kRiceEscape, 7};
        simple("fixed_order2_escaped_partitions.flac", s);
        s = spec_of(44100, 2, 16);
        s.kind = fb::FrameSpec::Fixed;
        s.order = 0;
        s.rice5 = true;
        s.rice = {fb::kRiceEscape};
        simple("fixed_order0_all_escaped_rice5.flac", s);
        // LPC
        fb::StreamSpec l = spec_of(44100, 1, 16);
        l.kind = fb::FrameSpec::Lpc;
        l.order = 1;
        l.lpc_precision = 2;
        l.lpc_coefficients = {1};
        simple("lpc_order1.flac", l);
        l.order = 2;
        l.lpc_precision = 3;
        l.lpc_coefficients = {2, -1};
        l.partition_order = 3;
        simple("lpc_order2_partitions3.flac", l);
        fb::StreamSpec l8 = spec_of(48000, 2, 24);
        l8.kind = fb::FrameSpec::Lpc;
        l8.stereo_code = 10;
        l8.order = 8;
        l8.lpc_precision = 5;
        l8.lpc_shift = 1;
        l8.lpc_coefficients = {3, -2, 1, 0, 0, 1, -1, 0};
        l8.partition_order = 3;
        simple("lpc_order8_midside24_shift1.flac", l8);
        fb::StreamSpec l32 = spec_of(44100, 1, 16);
        l32.kind = fb::FrameSpec::Lpc;
        l32.order = 32;
        l32.lpc_precision = 15;
        l32.lpc_shift = 4;
        for (int j = 0; j < 32; ++j) l32.lpc_coefficients.push_back((j % 5) - 2);
        l32.partition_order = 2;
        simple("lpc_order32_precision15_shift4.flac", l32);
        fb::StreamSpec lx = spec_of(44100, 2, 16);
        lx.kind = fb::FrameSpec::Lpc;
        lx.order = 2;
        lx.lpc_precision = 15;
        lx.lpc_shift = 14;
        lx.lpc_coefficients = {16383, -16384};
        lx.rice5 = true;
        lx.partition_order = 1;
        lx.rice = {fb::kRiceEscape, 12};
        simple("lpc_order2_extreme_coefficients_rice5.flac", lx);
        fb::StreamSpec lv = spec_of(44100, 2, 16);
        lv.kind = fb::FrameSpec::Lpc;
        lv.order = 4;
        lv.lpc_precision = 4;
        lv.lpc_coefficients = {1, 1, -1, 0};
        lv.partition_order = 4;
        lv.block_sizes = {4096, 1000, 2000, 16, 700};
        simple("lpc_order4_variable_blocks.flac", lv);
        fb::StreamSpec lw = spec_of(48000, 8, 16, 3000);
        lw.kind = fb::FrameSpec::Lpc;
        lw.order = 3;
        lw.lpc_precision = 6;
        lw.lpc_shift = 2;
        lw.lpc_coefficients = {8, -4, 0};
        lw.wasted = {0, 1, 2, 0, 0, 3, 0, 1};
        simple("lpc_order3_8ch_wasted_bits.flac", lw);
    }
    // ---- total samples and MD5 unknown
    {
        fb::StreamSpec s = spec_of(44100, 2, 16, 5000);
        s.streaminfo_total = false;
        simple("streaminfo_total_unknown.flac", s);
        s.set_md5 = false;
        simple("streaminfo_total_and_md5_unknown.flac", s);
        s = spec_of(44100, 2, 16, 5000);
        s.set_md5 = false;
        simple("streaminfo_md5_unknown.flac", s);
        s = spec_of(44100, 1, 16, 1);
        simple("one_sample.flac", s);
    }
    // ---- wasted bits
    {
        fb::StreamSpec s = spec_of(44100, 2, 16, 5000);
        s.wasted = {4, 0};
        simple("wasted_bits_stereo.flac", s);
        s = spec_of(44100, 1, 24, 5000);
        s.wasted = {8};
        simple("wasted_bits_mono24.flac", s);
        s = spec_of(44100, 1, 16, 5000);
        s.wasted = {3};
        s.kind = fb::FrameSpec::Constant;
        simple("wasted_bits_constant.flac", s);
    }
    // ---- the Vorbis comment
    {
        Entry e;
        e.tags = {{"title", "Title"}, {"artist", "Artist One; Artist Two"}, {"album", "Album"}, {"date", "2026"}, {"tracknumber", "3"}};
        simple("vorbis_comment.flac", spec_of(44100, 2, 16),
               {fb::vorbis_comment("AG4 flac_builder", {"TITLE=Title", "ARTIST=Artist One", "ARTIST=Artist Two", "ALBUM=Album", "DATE=2026", "TRACKNUMBER=3"})}, e);
        Entry u;
        u.tags = {{"title", "\xC3\x9C" "ber \xE2\x82\xAC \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"}, {"artist", "J\xC3\xBCrgen"}};
        simple("vorbis_comment_utf8.flac", spec_of(44100, 2, 16),
               {fb::vorbis_comment("AG4", {"TITLE=\xC3\x9C" "ber \xE2\x82\xAC \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D", "ARTIST=J\xC3\xBCrgen"})}, u);
        Entry m;
        m.tags = {{"title", "Surround"}};
        m.channel_mask = "0x60F";
        simple("vorbis_comment_channel_mask_6ch.flac", spec_of(48000, 6, 16, 3000),
               {fb::vorbis_comment("AG4", {"TITLE=Surround", "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x60F"})}, m);
        Entry z;
        z.channel_mask = "0x0004";
        simple("vorbis_comment_channel_mask_lfe.flac", spec_of(48000, 1, 16, 3000), {fb::vorbis_comment("AG4", {"WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x0004"})}, z);
        Entry empty;
        simple("vorbis_comment_empty.flac", spec_of(44100, 2, 16), {fb::vorbis_comment("", {})}, empty);
        Entry vendor;
        simple("vorbis_comment_vendor_only.flac", spec_of(44100, 2, 16), {fb::vorbis_comment("only a vendor", {})}, vendor);
    }
    // ---- a picture
    {
        Entry e;
        e.pictures = 1;
        simple("picture_png.flac", spec_of(44100, 2, 16), {fb::picture(3, "image/png", "Front cover", 1, 1, 24, 0, tiny_png())}, e);
        Entry two;
        two.pictures = 2;
        two.tags = {{"title", "With pictures"}};
        simple("pictures_two.flac", spec_of(44100, 2, 16),
               {fb::vorbis_comment("AG4", {"TITLE=With pictures"}), fb::picture(3, "image/png", "Front", 1, 1, 24, 0, tiny_png()),
                fb::picture(4, "image/png", "Back", 1, 1, 24, 0, tiny_png())},
               two);
        Entry linked;
        linked.pictures = 1;
        linked.external_reader = false;
        linked.note = "a linked picture (-->): ffprobe may or may not open it";
        simple("picture_linked.flac", spec_of(44100, 2, 16), {fb::picture(3, "-->", "link", 0, 0, 0, 0, text_bytes("file:///nonexistent/cover.png"))}, linked);
    }
    // ---- the other blocks
    {
        simple("padding.flac", spec_of(44100, 2, 16), {fb::padding(1000)});
        simple("padding_empty_and_two.flac", spec_of(44100, 2, 16), {fb::padding(0), fb::padding(7)});
        simple("application.flac", spec_of(44100, 2, 16), {fb::application("test", text_bytes("some application data"))});
        fb::StreamSpec s = spec_of(44100, 2, 16, 8192 * 2);
        simple("seektable.flac", s, {fb::seektable({fb::SeekPoint{0, 0, 4096}, fb::SeekPoint{4096, 5000, 4096}, fb::placeholder_seek_point(), fb::placeholder_seek_point()})});
        fb::StreamSpec cd = spec_of(44100, 2, 16, 588 * 75, 4096);
        cd.kind = fb::FrameSpec::Constant;
        fb::CueTrack t1;
        t1.number = 1;
        t1.isrc = "USRC17607839";
        t1.indexes = {{0, 1}};
        fb::CueTrack t2;
        t2.offset = 588 * 37;
        t2.number = 2;
        t2.indexes = {{0, 0}, {588, 1}};
        fb::CueTrack lead_out;
        lead_out.offset = 588 * 75;
        lead_out.number = 170;
        simple("cuesheet_cdda.flac", cd, {fb::cuesheet("1234567890123", 88200, true, {t1, t2, lead_out})});
        fb::CueTrack n1;
        n1.number = 1;
        n1.indexes = {{0, 1}};
        fb::CueTrack n_out;
        n_out.offset = 5000;
        n_out.number = 255;
        simple("cuesheet_not_cdda.flac", spec_of(48000, 2, 16, 5000), {fb::cuesheet("", 0, false, {n1, n_out})});
        simple("reserved_block_type.flac", spec_of(44100, 2, 16), {fb::block(100, from_hex("0102030405"))});
    }
    // ---- everything together
    {
        Entry e;
        e.tags = {{"title", "Everything"}, {"artist", "AG4"}};
        e.pictures = 1;
        fb::CueTrack t1;
        t1.number = 1;
        t1.indexes = {{0, 1}};
        fb::CueTrack lead_out;
        lead_out.offset = 5880;
        lead_out.number = 170;
        simple("all_blocks.flac", spec_of(44100, 2, 16, 5880),
               {fb::seektable({fb::SeekPoint{0, 0, 4096}, fb::placeholder_seek_point()}), fb::application("abcd", text_bytes("data")),
                fb::vorbis_comment("AG4 flac_builder", {"TITLE=Everything", "ARTIST=AG4"}), fb::cuesheet("", 0, true, {t1, lead_out}),
                fb::picture(3, "image/png", "", 1, 1, 24, 0, tiny_png()), fb::padding(64)},
               e);
    }

    // The tags of the vorbis_comment-based entries: the entries were pushed with their tags in `e`; `put` keeps them.
    std::ostringstream json;
    json << "{\n  \"files\": [\n";
    for (size_t i = 0; i < entries.size(); ++i) {
        const Entry& e = entries[i];
        json << "    {\"name\": \"" << e.name << "\", \"rate\": " << e.rate << ", \"channels\": " << e.channels << ", \"bits\": " << e.bits
             << ", \"samples\": " << e.samples << ", \"streaminfo_total\": " << e.streaminfo_total << ", \"md5\": " << (e.md5 ? "true" : "false")
             << ", \"variable\": " << (e.variable ? "true" : "false") << ", \"frames\": " << e.frames << ", \"first_frame\": " << e.first_frame
             << ", \"file_size\": " << e.file_size << ", \"blocks\": [";
        for (size_t k = 0; k < e.blocks.size(); ++k) json << (k ? ", " : "") << e.blocks[k];
        json << "], \"tags\": {";
        size_t k = 0;
        for (const auto& [key, value] : e.tags) json << (k++ ? ", " : "") << "\"" << key << "\": \"" << json_escape(value) << "\"";
        json << "}, \"pictures\": " << e.pictures << ", \"channel_mask\": \"" << e.channel_mask << "\", \"external_reader\": "
             << (e.external_reader ? "true" : "false") << ", \"note\": \"" << json_escape(e.note) << "\"}" << (i + 1 < entries.size() ? "," : "") << "\n";
    }
    json << "  ]\n}\n";
    std::ofstream manifest(fs::path(dir) / "manifest.json", std::ios::binary);
    manifest << json.str();
    REQUIRE(manifest.good());
    CHECK(entries.size() >= 60);
}
