// SPDX-License-Identifier: LGPL-2.1-or-later
// The synthetic WavPack builder against the layout of docs/formats/wavpack-sources.md and hand-written bytes.  The hidden export test writes a set of
// files with a JSON sidecar of the expected values for tools/check/wavpack_reference.py --builder-selftest, which reads them with the independent
// Python reference, ffprobe and mutagen (the builder is not proven by the library).
#include "catch2/catch_amalgamated.hpp"

#include "support/matrix.hpp"
#include "support/wavpack_builder.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace wvb = testsupport::wvb;
namespace fs = std::filesystem;

namespace {

wvb::Bytes bytes_of(std::initializer_list<int> v) {
    wvb::Bytes b;
    for (int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

wvb::Bytes slice(const wvb::Bytes& b, uint64_t at, uint64_t n) {
    return wvb::Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
}

uint64_t le(const wvb::Bytes& b, uint64_t at, int n) {
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | static_cast<uint8_t>(b[static_cast<size_t>(at) + static_cast<size_t>(i)]);
    return v;
}

wvb::Bytes text(const std::string& t) {
    wvb::Bytes b;
    for (const char c : t) b.push_back(static_cast<std::byte>(c));
    return b;
}

wvb::Bytes sub_bytes(const wvb::SubBlock& s) { return wvb::encode_subblock(s); }

}  // namespace

TEST_CASE("wavpack builder: the 32-byte block header is written at the offsets of the digest", "[wavpack-builder]") {
    // the default block: version 0x410, block index 0, total samples 0, 1000 samples, 16 bits, stereo, 44,100 Hz, INITIAL and FINAL, one bitstream
    // sub-block of 40 bytes.  Flags: bytes 2 -> 1, INITIAL 0x800, FINAL 0x1000, magnitude 15 << 18 = 0x3C0000, rate index 9 << 23 = 0x4800000
    const wvb::Bytes b = wvb::build_block(wvb::BlockSpec{});
    REQUIRE(b.size() == 32 + 2 + 40);
    CHECK(slice(b, 0, 32) == bytes_of({'w', 'v', 'p', 'k', 66, 0, 0, 0, 0x10, 0x04, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xE8, 0x03, 0, 0, 0x01, 0x18, 0xBC, 0x04, 0xDE, 0xC0, 0xDE, 0xC0}));
    // the bitstream sub-block: id 0x0a, 20 words
    CHECK(slice(b, 32, 2) == bytes_of({0x0A, 20}));
}

TEST_CASE("wavpack builder: ckSize is the length of the block minus 8", "[wavpack-builder]") {
    for (const size_t n : {size_t{0}, size_t{1}, size_t{2}, size_t{3}, size_t{40}, size_t{509}, size_t{510}, size_t{511}, size_t{512}, size_t{70000}}) {
        wvb::BlockSpec s;
        s.bitstream_bytes = n;
        const wvb::Bytes b = wvb::build_block(s);
        CHECK(le(b, 4, 4) + 8 == b.size());
    }
    wvb::BlockSpec e;
    e.bitstream_bytes = 0;
    CHECK(le(wvb::build_block(e), 4, 4) == 24);   // the header alone: 32 - 8
    // the override changes the field and nothing else
    wvb::BlockSpec d;
    d.ck_delta = 100;
    const wvb::Bytes bd = wvb::build_block(d);
    CHECK(le(bd, 4, 4) == 66 + 100);
    CHECK(bd.size() == 74);
    d.ck_delta = -10;
    CHECK(le(wvb::build_block(d), 4, 4) == 56);
}

TEST_CASE("wavpack builder: block index and total samples are 40 bits, the upper bytes at offsets 10 and 11", "[wavpack-builder]") {
    wvb::BlockSpec s;
    s.block_index = 0xABCDEF0123ull;
    s.total_samples = 0x7F89ABCDEFull;
    const wvb::Bytes b = wvb::build_block(s);
    CHECK(static_cast<uint8_t>(b[10]) == 0xAB);
    CHECK(static_cast<uint8_t>(b[11]) == 0x7F);
    CHECK(slice(b, 12, 4) == bytes_of({0xEF, 0xCD, 0xAB, 0x89}));   // total samples, low 32 bits
    CHECK(slice(b, 16, 4) == bytes_of({0x23, 0x01, 0xEF, 0xCD}));   // block index, low 32 bits
    // bits above 40 are dropped
    s.block_index = 0xFF00000001ull << 8;
    s.total_samples = 0x1'0000'0000'00ull;
    const wvb::Bytes c = wvb::build_block(s);
    CHECK(static_cast<uint8_t>(c[10]) == 0x00);
    CHECK(static_cast<uint8_t>(c[11]) == 0x00);
    CHECK(le(c, 16, 4) == 0x00000100);
}

TEST_CASE("wavpack builder: the version is settable, in and out of the range 0x402 to 0x410", "[wavpack-builder]") {
    for (const uint32_t v : {0x402u, 0x407u, 0x410u, 0x401u, 0x411u, 0x0000u, 0xFFFFu}) {
        wvb::BlockSpec s;
        s.version = v;
        CHECK(le(wvb::build_block(s), 8, 2) == v);
    }
    wvb::BlockSpec s;
    s.version = 0x402;
    CHECK(slice(wvb::build_block(s), 8, 2) == bytes_of({0x02, 0x04}));
}

TEST_CASE("wavpack builder: block_samples, crc and the unknown total", "[wavpack-builder]") {
    wvb::BlockSpec s;
    s.block_samples = 0x12345678;
    s.crc = 0xA1B2C3D4;
    s.total_samples = wvb::kUnknown32;
    const wvb::Bytes b = wvb::build_block(s);
    CHECK(slice(b, 20, 4) == bytes_of({0x78, 0x56, 0x34, 0x12}));
    CHECK(slice(b, 28, 4) == bytes_of({0xD4, 0xC3, 0xB2, 0xA1}));
    CHECK(slice(b, 12, 4) == bytes_of({0xFF, 0xFF, 0xFF, 0xFF}));
    CHECK(static_cast<uint8_t>(b[11]) == 0);
    s.block_samples = 0;
    s.bitstream_bytes = 0;
    CHECK(le(wvb::build_block(s), 20, 4) == 0);
}

TEST_CASE("wavpack builder: every flag sets its bit of the digest and no other", "[wavpack-builder]") {
    const auto flags_of = [](const wvb::BlockFlags& f) { return f.encode(); };
    // all clear: bytes 1 -> 0, nothing else
    wvb::BlockFlags z;
    z.bytes_per_sample = 1;
    z.initial = false;
    z.final_block = false;
    z.magnitude = 0;
    z.rate = 0;
    CHECK(flags_of(z) == 0);
    const auto one = [&](auto set, uint32_t expected) {
        wvb::BlockFlags f = z;
        set(f);
        CHECK(flags_of(f) == expected);
    };
    one([](wvb::BlockFlags& f) { f.bytes_per_sample = 2; }, 1);
    one([](wvb::BlockFlags& f) { f.bytes_per_sample = 3; }, 2);
    one([](wvb::BlockFlags& f) { f.bytes_per_sample = 4; }, 3);
    one([](wvb::BlockFlags& f) { f.mono = true; }, 1u << 2);
    one([](wvb::BlockFlags& f) { f.hybrid = true; }, 1u << 3);
    one([](wvb::BlockFlags& f) { f.joint = true; }, 1u << 4);
    one([](wvb::BlockFlags& f) { f.cross = true; }, 1u << 5);
    one([](wvb::BlockFlags& f) { f.shaping = true; }, 1u << 6);
    one([](wvb::BlockFlags& f) { f.is_float = true; }, 1u << 7);
    one([](wvb::BlockFlags& f) { f.ext_int = true; }, 1u << 8);
    one([](wvb::BlockFlags& f) { f.hybrid_bitrate = true; }, 1u << 9);
    one([](wvb::BlockFlags& f) { f.balanced = true; }, 1u << 10);
    one([](wvb::BlockFlags& f) { f.initial = true; }, 1u << 11);
    one([](wvb::BlockFlags& f) { f.final_block = true; }, 1u << 12);
    one([](wvb::BlockFlags& f) { f.shift = 1; }, 1u << 13);
    one([](wvb::BlockFlags& f) { f.shift = 31; }, 31u << 13);
    one([](wvb::BlockFlags& f) { f.magnitude = 1; }, 1u << 18);
    one([](wvb::BlockFlags& f) { f.magnitude = 31; }, 31u << 18);
    one([](wvb::BlockFlags& f) { f.rate = 1; }, 1u << 23);
    one([](wvb::BlockFlags& f) { f.rate = 15; }, 15u << 23);
    one([](wvb::BlockFlags& f) { f.reserved27 = true; }, 1u << 27);
    one([](wvb::BlockFlags& f) { f.checksum = true; }, 1u << 28);
    one([](wvb::BlockFlags& f) { f.iir = true; }, 1u << 29);
    one([](wvb::BlockFlags& f) { f.false_stereo = true; }, 1u << 30);
    one([](wvb::BlockFlags& f) { f.dsd = true; }, 1u << 31);
    one([](wvb::BlockFlags& f) { f.raw_or = 0x00080000; }, 0x00080000);
    // the flags land at offset 24
    wvb::BlockSpec s;
    s.flags = z;
    s.flags.dsd = true;
    s.flags.checksum = true;
    CHECK(slice(wvb::build_block(s), 24, 4) == bytes_of({0, 0, 0, 0x90}));
}

TEST_CASE("wavpack builder: the rate index 0 to 15 sits in bits 26-23 and the table has the 15 standard rates", "[wavpack-builder]") {
    for (unsigned i = 0; i < 16; ++i) {
        wvb::BlockSpec s;
        s.flags.rate = i;
        const uint32_t f = static_cast<uint32_t>(le(wvb::build_block(s), 24, 4));
        CHECK(((f >> 23) & 15u) == i);
    }
    const uint32_t expected[15] = {6000, 8000, 9600, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 192000};
    for (unsigned i = 0; i < 15; ++i) {
        CHECK(wvb::kRates[i] == expected[i]);
        CHECK(wvb::rate_index(expected[i]) == i);
    }
    CHECK(wvb::rate_index(44101) == 15);
    CHECK(wvb::rate_index(0) == 15);
}

TEST_CASE("wavpack builder: small sub-blocks, the odd bit and the padding", "[wavpack-builder]") {
    // even: id, words, data
    CHECK(sub_bytes({wvb::kIdBitstream, bytes_of({1, 2, 3, 4})}) == bytes_of({0x0A, 2, 1, 2, 3, 4}));
    // odd: bit 0x40, the words count the padded data, one byte of padding
    CHECK(sub_bytes({wvb::kIdBitstream, bytes_of({1, 2, 3})}) == bytes_of({0x4A, 2, 1, 2, 3, 0}));
    CHECK(sub_bytes({wvb::kIdBitstream, bytes_of({9})}) == bytes_of({0x4A, 1, 9, 0}));
    // empty
    CHECK(sub_bytes({wvb::kIdDummy, {}}) == bytes_of({0x00, 0}));
    // the optional bit is part of the id (0x20); the MD5 id 0x26 has it, 0x0a has not
    const wvb::Bytes md5 = sub_bytes({wvb::kIdMd5, wvb::Bytes(16, std::byte{0x77})});
    CHECK(md5.size() == 18);
    CHECK(slice(md5, 0, 2) == bytes_of({0x26, 8}));
    CHECK(slice(sub_bytes({wvb::kIdUnknownOptional, bytes_of({1, 2})}), 0, 2) == bytes_of({0x3E, 1}));
    // 255 words is the largest small sub-block
    const wvb::Bytes big = sub_bytes({wvb::kIdBitstream, wvb::Bytes(510, std::byte{1})});
    CHECK(slice(big, 0, 2) == bytes_of({0x0A, 255}));
    CHECK(big.size() == 512);
    // odd bit and a reserved id bit survive together
    CHECK(slice(sub_bytes({wvb::kIdMd5, wvb::Bytes(3, std::byte{1})}), 0, 2) == bytes_of({0x66, 2}));
}

TEST_CASE("wavpack builder: large sub-blocks have a 3-byte size in words, little endian", "[wavpack-builder]") {
    // forced
    CHECK(sub_bytes({wvb::kIdBitstream, bytes_of({1, 2}), true, std::nullopt}) == bytes_of({0x8A, 1, 0, 0, 1, 2}));
    // by size: 600 bytes = 300 words = 0x12C
    const wvb::Bytes a = sub_bytes({wvb::kIdBitstream, wvb::Bytes(600, std::byte{2})});
    CHECK(slice(a, 0, 4) == bytes_of({0x8A, 0x2C, 0x01, 0x00}));
    CHECK(a.size() == 4 + 600);
    // 511 bytes: odd, padded to 512 = 256 words = 0x100; large, odd
    const wvb::Bytes o = sub_bytes({wvb::kIdBitstream, wvb::Bytes(511, std::byte{3})});
    CHECK(slice(o, 0, 4) == bytes_of({0xCA, 0x00, 0x01, 0x00}));
    CHECK(o.size() == 4 + 512);
    CHECK(static_cast<uint8_t>(o.back()) == 0);
    // a size of 0x010203 words
    wvb::SubBlock w{wvb::kIdBitstream, bytes_of({1, 2}), true, 0x010203u};
    CHECK(slice(sub_bytes(w), 0, 4) == bytes_of({0x8A, 0x03, 0x02, 0x01}));
    // the form follows the real data size, also when the size field is overridden: 600 bytes need the large form, whatever the field says
    wvb::SubBlock lie{wvb::kIdBitstream, wvb::Bytes(600, std::byte{2}), false, 7u};
    CHECK(slice(sub_bytes(lie), 0, 4) == bytes_of({0x8A, 0x07, 0x00, 0x00}));
    CHECK(sub_bytes(lie).size() == 4 + 600);
    // the size override on the small form is written as given
    wvb::SubBlock t{wvb::kIdBitstream, bytes_of({1, 2}), false, 7u};
    CHECK(slice(sub_bytes(t), 0, 2) == bytes_of({0x0A, 7}));
}

TEST_CASE("wavpack builder: the sub-blocks of a block follow each other, the checksum is last", "[wavpack-builder]") {
    wvb::BlockSpec s;
    s.bitstream_bytes = 4;
    s.checksum_bytes = 4;
    s.flags.checksum = true;
    s.before = {wvb::SubBlock{wvb::kIdDummy, bytes_of({0xAA, 0xBB})}};
    s.after = {wvb::SubBlock{wvb::kIdUnknownOptional, bytes_of({0xCC})}};
    s.extended_bytes = 2;
    s.correction_bytes = 6;
    const wvb::Bytes b = wvb::build_block(s);
    uint64_t at = 32;
    std::vector<int> ids;
    while (at < b.size()) {
        const uint8_t id = static_cast<uint8_t>(b[static_cast<size_t>(at)]);
        uint64_t words = 0, hdr = 2;
        if (id & 0x80) {
            words = le(b, at + 1, 3);
            hdr = 4;
        } else {
            words = static_cast<uint8_t>(b[static_cast<size_t>(at + 1)]);
        }
        ids.push_back(id & 0x3F);
        at += hdr + 2 * words;
    }
    CHECK(at == b.size());
    CHECK(ids == std::vector<int>{0x00, 0x0A, 0x0C, 0x0B, 0x3E, 0x2F});
    CHECK(slice(b, b.size() - 6, 2) == bytes_of({0x2F, 2}));
    CHECK(le(b, 24, 4) >> 28 == 1);
    CHECK(le(b, 4, 4) + 8 == b.size());
    // a 2-byte checksum
    wvb::BlockSpec c;
    c.bitstream_bytes = 0;
    c.checksum_bytes = 2;
    const wvb::Bytes cb = wvb::build_block(c);
    CHECK(cb.size() == 32 + 2 + 2);
    CHECK(slice(cb, 32, 2) == bytes_of({0x2F, 1}));
}

TEST_CASE("wavpack builder: the channel info 0x0d in the old form, sizes 1 to 5", "[wavpack-builder]") {
    CHECK(wvb::encode_channel_info({6, 1, 0x3F, 1}) == bytes_of({6}));
    CHECK(wvb::encode_channel_info({2, 1, 0x03, 2}) == bytes_of({2, 0x03}));
    CHECK(wvb::encode_channel_info({6, 1, 0x3F, 3}) == bytes_of({6, 0x3F, 0x00}));
    CHECK(wvb::encode_channel_info({8, 1, 0x63F, 4}) == bytes_of({8, 0x3F, 0x06, 0x00}));
    CHECK(wvb::encode_channel_info({8, 1, 0x63F, 5}) == bytes_of({8, 0x3F, 0x06, 0x00, 0x00}));
    CHECK(wvb::encode_channel_info({3, 1, 0x12345678, 5}) == bytes_of({3, 0x78, 0x56, 0x34, 0x12}));
    // the mask keeps only the bytes that fit
    CHECK(wvb::stored_mask({2, 1, 0x1FF, 2}) == 0xFF);
    CHECK(wvb::stored_mask({2, 1, 0x1FF, 1}) == 0);
    CHECK(wvb::stored_mask({2, 1, 0x12345678, 4}) == 0x345678);
    CHECK(wvb::stored_mask({2, 1, 0x12345678, 5}) == 0x12345678);
    CHECK(wvb::stored_channels({300, 1, 0, 3}) == 300 - 256);
}

TEST_CASE("wavpack builder: the channel info 0x0d in the new form, sizes 6 and 7, with the extended count and stream count", "[wavpack-builder]") {
    // 6 channels in 3 streams: count - 1 = 5, streams - 1 = 2, byte 2 = 0, the mask in bytes 3-5
    CHECK(wvb::encode_channel_info({6, 3, 0x3F, 6}) == bytes_of({5, 2, 0x00, 0x3F, 0x00, 0x00}));
    // 300 channels, 260 streams: count - 1 = 299 = 0x12B -> byte 0 0x2B, high nibble 1 in the low nibble of byte 2;
    // streams - 1 = 259 = 0x103 -> byte 1 0x03, high nibble 1 in the high nibble of byte 2
    CHECK(wvb::encode_channel_info({300, 260, 0x00ABCDEF, 6}) == bytes_of({0x2B, 0x03, 0x11, 0xEF, 0xCD, 0xAB}));
    // size 7 adds byte 6 as bits 24-31 of the mask
    CHECK(wvb::encode_channel_info({300, 260, 0x12ABCDEF, 7}) == bytes_of({0x2B, 0x03, 0x11, 0xEF, 0xCD, 0xAB, 0x12}));
    // size 6 drops the top mask byte
    CHECK(wvb::encode_channel_info({300, 260, 0x12ABCDEF, 6}) == bytes_of({0x2B, 0x03, 0x11, 0xEF, 0xCD, 0xAB}));
    CHECK(wvb::stored_mask({300, 260, 0x12ABCDEF, 6}) == 0xABCDEF);
    CHECK(wvb::stored_mask({300, 260, 0x12ABCDEF, 7}) == 0x12ABCDEF);
    CHECK(wvb::stored_channels({300, 260, 0, 6}) == 300);
    CHECK(wvb::stored_channels({1, 1, 0, 7}) == 1);
    // the largest count the form holds: 4096 channels, 4096 streams
    CHECK(wvb::encode_channel_info({4096, 4096, 0, 6}) == bytes_of({0xFF, 0xFF, 0xFF, 0, 0, 0}));
}

TEST_CASE("wavpack builder: the channel info as a sub-block of a block, odd sizes get the odd bit", "[wavpack-builder]") {
    wvb::BlockSpec s;
    s.bitstream_bytes = 0;
    s.channel_info = wvb::ChannelInfo{6, 3, 0x3F, 1};   // one data byte: odd
    CHECK(slice(wvb::build_block(s), 32, 4) == bytes_of({0x4D, 1, 6, 0}));
    s.channel_info = wvb::ChannelInfo{6, 3, 0x3F, 4};
    CHECK(slice(wvb::build_block(s), 32, 6) == bytes_of({0x0D, 2, 6, 0x3F, 0x00, 0x00}));
    s.channel_info = wvb::ChannelInfo{6, 3, 0x3F, 7};   // seven bytes: odd, padded to eight
    const wvb::Bytes b = wvb::build_block(s);
    CHECK(slice(b, 32, 2) == bytes_of({0x4D, 4}));
    CHECK(b.size() == 32 + 2 + 8);
    s.channel_info = wvb::ChannelInfo{6, 3, 0x3F, 6};
    CHECK(slice(wvb::build_block(s), 32, 2) == bytes_of({0x0D, 3}));
}

TEST_CASE("wavpack builder: the custom sample rate sub-block 0x27 is a 24-bit little endian value", "[wavpack-builder]") {
    wvb::BlockSpec s;
    s.bitstream_bytes = 0;
    s.custom_rate = 705600;   // 0x0AC440
    s.flags.rate = 15;
    const wvb::Bytes b = wvb::build_block(s);
    // three data bytes: odd, so id 0x27 | 0x40, 2 words, one byte of padding
    CHECK(slice(b, 32, 6) == bytes_of({0x67, 2, 0x40, 0xC4, 0x0A, 0x00}));
    CHECK(((le(b, 24, 4) >> 23) & 15) == 15);
}

TEST_CASE("wavpack builder: the DSD rate sub-block 0x0e starts with the shift byte", "[wavpack-builder]") {
    wvb::BlockSpec s;
    s.bitstream_bytes = 0;
    s.dsd_shift = 5;
    s.flags.dsd = true;
    const wvb::Bytes b = wvb::build_block(s);
    CHECK(slice(b, 32, 3) == bytes_of({0x0E, 8, 5}));
    CHECK(b.size() == 32 + 2 + 16);
    CHECK((le(b, 24, 4) >> 31) == 1);
}

TEST_CASE("wavpack builder: a regular file is a series of blocks that follow each other by ckSize + 8", "[wavpack-builder]") {
    const wvb::Built f = wvb::build(wvb::Params{});
    REQUIRE(f.block_offsets.size() == 3);
    uint64_t at = 0;
    for (size_t i = 0; i < 3; ++i) {
        CHECK(f.block_offsets[i] == at);
        CHECK(slice(f.bytes, at, 4) == text("wvpk"));
        at += le(f.bytes, at + 4, 4) + 8;
        // the block index counts the samples of the blocks before
        CHECK(le(f.bytes, f.block_offsets[i] + 16, 4) == i * 1000);
        CHECK(le(f.bytes, f.block_offsets[i] + 12, 4) == 3000);   // the total in every block
    }
    CHECK(at == f.bytes.size());
    CHECK(f.e.audio_start == 0);
    CHECK(f.e.audio_end == f.bytes.size());
    CHECK(f.e.block_count == 3);
    CHECK(f.e.audio_blocks == 3);
    CHECK(f.e.sample_rate == 44100);
    CHECK(f.e.channels == 2);
    CHECK(f.e.bits == 16);
    CHECK(f.e.total_known);
    CHECK(f.e.total_samples == 3000);
    CHECK(f.e.sum_of_block_samples == 3000);
    CHECK_FALSE(f.e.has_mask);
}

TEST_CASE("wavpack builder: multichannel sequences are INITIAL ... FINAL of stereo blocks and a last mono block", "[wavpack-builder]") {
    const auto flags_at = [](const wvb::Built& f, size_t i) { return static_cast<uint32_t>(le(f.bytes, f.block_offsets[i] + 24, 4)); };
    {
        // 3 channels: stereo, mono; two sequences
        wvb::Params p;
        p.channels = 3;
        p.sequences = 2;
        const wvb::Built f = wvb::build(p);
        REQUIRE(f.block_offsets.size() == 4);
        CHECK((flags_at(f, 0) & (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono)) == wvb::kFlagInitial);
        CHECK((flags_at(f, 1) & (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono)) == (wvb::kFlagFinal | wvb::kFlagMono));
        CHECK((flags_at(f, 2) & (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono)) == wvb::kFlagInitial);
        CHECK((flags_at(f, 3) & (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono)) == (wvb::kFlagFinal | wvb::kFlagMono));
        // the blocks of a sequence share the block index
        CHECK(le(f.bytes, f.block_offsets[0] + 16, 4) == 0);
        CHECK(le(f.bytes, f.block_offsets[1] + 16, 4) == 0);
        CHECK(le(f.bytes, f.block_offsets[2] + 16, 4) == 1000);
        CHECK(le(f.bytes, f.block_offsets[3] + 16, 4) == 1000);
        CHECK(f.e.channels == 3);
        CHECK(f.e.audio_blocks == 4);
        CHECK(f.e.sum_of_block_samples == 2000);
    }
    {
        // 6 channels: three stereo blocks; the middle one has neither INITIAL nor FINAL
        wvb::Params p;
        p.channels = 6;
        p.sequences = 1;
        const wvb::Built f = wvb::build(p);
        REQUIRE(f.block_offsets.size() == 3);
        CHECK((flags_at(f, 0) & (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono)) == wvb::kFlagInitial);
        CHECK((flags_at(f, 1) & (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono)) == 0);
        CHECK((flags_at(f, 2) & (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono)) == wvb::kFlagFinal);
    }
    {
        // 5 channels: stereo, stereo, mono
        wvb::Params p;
        p.channels = 5;
        p.sequences = 1;
        const wvb::Built f = wvb::build(p);
        REQUIRE(f.block_offsets.size() == 3);
        CHECK((flags_at(f, 2) & (wvb::kFlagFinal | wvb::kFlagMono)) == (wvb::kFlagFinal | wvb::kFlagMono));
        CHECK((flags_at(f, 1) & wvb::kFlagMono) == 0);
    }
    {
        // 1 channel: one mono block with both flags
        wvb::Params p;
        p.channels = 1;
        p.sequences = 1;
        const wvb::Built f = wvb::build(p);
        REQUIRE(f.block_offsets.size() == 1);
        CHECK((flags_at(f, 0) & (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono)) == (wvb::kFlagInitial | wvb::kFlagFinal | wvb::kFlagMono));
    }
}

TEST_CASE("wavpack builder: the channel info goes in the first block of every sequence, with the expected count and mask", "[wavpack-builder]") {
    wvb::Params p;
    p.channels = 6;
    p.sequences = 2;
    p.channel_info_auto = true;
    p.info_size = 6;
    const wvb::Built f = wvb::build(p);
    REQUIRE(f.block_offsets.size() == 6);
    for (size_t i = 0; i < 6; ++i) {
        const uint64_t at = f.block_offsets[i] + 32;
        const bool first_of_sequence = i % 3 == 0;
        if (first_of_sequence) {
            // 6 channels in 3 streams, mask 0x3F, new form
            CHECK(slice(f.bytes, at, 8) == bytes_of({0x0D, 3, 5, 2, 0x00, 0x3F, 0x00, 0x00}));
        } else {
            CHECK(static_cast<uint8_t>(f.bytes[static_cast<size_t>(at)]) == wvb::kIdBitstream);
        }
    }
    CHECK(f.e.has_mask);
    CHECK(f.e.channel_mask == 0x3F);
    CHECK(f.e.channels == 6);
    // without the sub-block there is no mask
    p.channel_info_auto = false;
    CHECK_FALSE(wvb::build(p).e.has_mask);
}

TEST_CASE("wavpack builder: bits per sample set the bytes per sample and the magnitude, float is 32 bits, DSD has none", "[wavpack-builder]") {
    const auto first_flags = [](const wvb::Params& p) { return static_cast<uint32_t>(le(wvb::build(p).bytes, 24, 4)); };
    for (const auto& [bits, bytes] : {std::pair{8u, 0u}, {16u, 1u}, {24u, 2u}, {32u, 3u}}) {
        wvb::Params p;
        p.bits = bits;
        const uint32_t f = first_flags(p);
        CHECK((f & 3u) == bytes);
        CHECK(((f >> 18) & 31u) == bits - 1);
        CHECK(wvb::build(p).e.bits == bits);
    }
    wvb::Params fl;
    fl.is_float = true;
    CHECK((first_flags(fl) & 3u) == 3u);
    CHECK((first_flags(fl) & wvb::kFlagFloat) != 0);
    CHECK(wvb::build(fl).e.bits == 32);
    wvb::Params d;
    d.dsd = true;
    d.bits = 8;
    CHECK((first_flags(d) & wvb::kFlagDsd) != 0);
    CHECK(wvb::build(d).e.bits == 0);
}

TEST_CASE("wavpack builder: standard rates use the index, other rates index 15 and the sub-block 0x27", "[wavpack-builder]") {
    wvb::Params p;
    p.sequences = 1;
    p.sample_rate = 48000;
    wvb::Built f = wvb::build(p);
    CHECK(((le(f.bytes, 24, 4) >> 23) & 15) == 10);
    CHECK(static_cast<uint8_t>(f.bytes[32]) == wvb::kIdBitstream);
    p.sample_rate = 44101;
    f = wvb::build(p);
    CHECK(((le(f.bytes, 24, 4) >> 23) & 15) == 15);
    CHECK(slice(f.bytes, 32, 6) == bytes_of({0x67, 2, 0x45, 0xAC, 0x00, 0x00}));   // 44101 = 0x00AC45
    CHECK(f.e.sample_rate == 44101);
    CHECK(f.e.rate_multiplier == 0);
    // the DSD rate (owner's rule, 2026-10-22): the header rate x the multiplier (1 << shift of 0x0e, 1 without it), no factor 4
    p.sample_rate = 44100;
    CHECK(wvb::build(p).e.rate_multiplier == 0);
    p.dsd = true;
    p.bits = 8;
    CHECK(wvb::build(p).e.sample_rate == 44100);
    CHECK(wvb::build(p).e.rate_multiplier == 1);
    p.dsd_shift = 3;
    CHECK(wvb::build(p).e.sample_rate == 352800);
    CHECK(wvb::build(p).e.rate_multiplier == 8);
    p.sample_rate = 44101;   // a custom rate (0x27)
    CHECK(wvb::build(p).e.sample_rate == 352808);
    CHECK(wvb::build(p).e.rate_multiplier == 8);
    p.sample_rate = 192000;   // above 32 bits: unknown
    p.dsd_shift = 31;
    CHECK(wvb::build(p).e.sample_rate == 0);
}

TEST_CASE("wavpack builder: blocks without audio, the unknown total and a first block index that is not 0", "[wavpack-builder]") {
    wvb::Params p;
    p.leading_meta_blocks = 1;
    p.trailing_meta_blocks = 1;
    p.sequences = 2;
    const wvb::Built f = wvb::build(p);
    REQUIRE(f.block_offsets.size() == 4);
    // the leading block: no samples, a RIFF header 0x21 of 44 bytes (22 words), no bitstream
    CHECK(le(f.bytes, 20, 4) == 0);
    CHECK(slice(f.bytes, 32, 2) == bytes_of({0x21, 22}));
    CHECK(slice(f.bytes, 34, 4) == text("RIFF"));
    CHECK(le(f.bytes, 4, 4) == 24 + 2 + 44);
    // the trailing block: a RIFF trailer 0x22 of 9 bytes (odd), at the block index of the end
    const uint64_t t = f.block_offsets[3];
    CHECK(le(f.bytes, t + 20, 4) == 0);
    CHECK(le(f.bytes, t + 16, 4) == 2000);
    CHECK(slice(f.bytes, t + 32, 2) == bytes_of({0x62, 5}));
    CHECK(f.e.block_count == 4);
    CHECK(f.e.audio_blocks == 2);
    CHECK(f.e.first_audio_block == 1);
    CHECK(f.e.sum_of_block_samples == 4000 - 2000);

    wvb::Params u;
    u.unknown_total = true;
    const wvb::Built uf = wvb::build(u);
    CHECK(le(uf.bytes, 12, 4) == 0xFFFFFFFFu);
    CHECK_FALSE(uf.e.total_known);
    wvb::Params n;
    n.first_block_index = 5000;
    const wvb::Built nf = wvb::build(n);
    CHECK(le(nf.bytes, 16, 4) == 5000);
    CHECK(nf.e.first_audio_block_index == 5000);
    CHECK_FALSE(nf.e.total_known);
}

TEST_CASE("wavpack builder: a total beyond 32 bits is written in 40 bits", "[wavpack-builder]") {
    wvb::Params p;
    p.sequences = 5;
    p.samples_per_block = 0x40000000u;
    const wvb::Built f = wvb::build(p);
    CHECK(f.e.total_samples == 0x140000000ull);
    CHECK(static_cast<uint8_t>(f.bytes[11]) == 1);
    CHECK(le(f.bytes, 12, 4) == 0x40000000u);
    // the fifth block has the block index 0x100000000: the upper byte at offset 10
    const uint64_t at = f.block_offsets[4];
    CHECK(static_cast<uint8_t>(f.bytes[static_cast<size_t>(at + 10)]) == 1);
    CHECK(le(f.bytes, at + 16, 4) == 0);
    CHECK(static_cast<uint8_t>(f.bytes[static_cast<size_t>(f.block_offsets[3] + 10)]) == 0);
}

TEST_CASE("wavpack builder: the tags around the blocks", "[wavpack-builder]") {
    wvb::Params p;
    p.tags.front = testsupport::apeb::id3v2_tag(100);
    p.tags.ape_tag = true;
    p.tags.id3v1 = true;
    const wvb::Built f = wvb::build(p);
    CHECK(f.e.audio_start == 110);
    CHECK(f.block_offsets[0] == 110);
    CHECK(slice(f.bytes, 110, 4) == text("wvpk"));
    CHECK(f.tag_start == f.e.audio_end);
    CHECK(f.ape_tag_offset == f.tag_start);
    CHECK(slice(f.bytes, f.ape_tag_offset, 8) == text("APETAGEX"));
    CHECK(f.id3v1_offset == f.ape_tag_offset + f.ape_tag_size);
    CHECK(slice(f.bytes, f.id3v1_offset, 3) == text("TAG"));
    CHECK(f.bytes.size() == f.id3v1_offset + 128);
    // the blocks end where the tags begin
    CHECK(f.block_offsets.back() + f.block_sizes.back() == f.tag_start);
    // no tags: nothing behind
    const wvb::Built n = wvb::build(wvb::Params{});
    CHECK(n.tag_start == n.bytes.size());
    CHECK(n.ape_tag_offset == 0);
    CHECK(n.id3v1_offset == 0);
}

TEST_CASE("wavpack builder: a ckSize past the end of the file ends the audio at the end of the file", "[wavpack-builder]") {
    wvb::Params p;
    p.ck_delta_last = 100;
    const wvb::Built f = wvb::build(p);
    const uint64_t last = f.block_offsets.back();
    CHECK(le(f.bytes, last + 4, 4) + 8 == f.block_sizes.back() + 100);
    CHECK(f.e.audio_end == f.bytes.size());   // the claim is clamped to the file
    CHECK(f.block_offsets.back() + f.block_sizes.back() == f.bytes.size());
}

TEST_CASE("wavpack builder: the filler bitstreams differ between blocks and are repeatable", "[wavpack-builder]") {
    const wvb::Built a = wvb::build(wvb::Params{});
    const wvb::Built b = wvb::build(wvb::Params{});
    CHECK(a.bytes == b.bytes);
    CHECK(slice(a.bytes, 34, 40) != slice(a.bytes, a.block_offsets[1] + 34, 40));
}

TEST_CASE("wavpack builder: every example is a chain of blocks whose sub-blocks add up exactly", "[wavpack-builder]") {
    std::set<std::string> names;
    size_t count = 0;
    wvb::for_each_example([&](const std::string& name, const wvb::Params& p, const std::vector<std::string>&) {
        ++count;
        CHECK(names.insert(name).second);
        const wvb::Built f = wvb::build(p);
        if (p.ck_delta_last != 0) return;
        uint64_t at = f.e.audio_start;
        size_t blocks = 0;
        while (at < f.tag_start) {
            REQUIRE(at + 32 <= f.bytes.size());
            REQUIRE(slice(f.bytes, at, 4) == text("wvpk"));
            const uint64_t end = at + le(f.bytes, at + 4, 4) + 8;
            REQUIRE(end <= f.tag_start);
            uint64_t sb = at + 32;
            while (sb < end) {
                const uint8_t id = static_cast<uint8_t>(f.bytes[static_cast<size_t>(sb)]);
                uint64_t words = 0;
                if (id & 0x80) {
                    words = le(f.bytes, sb + 1, 3);
                    sb += 4;
                } else {
                    words = static_cast<uint8_t>(f.bytes[static_cast<size_t>(sb + 1)]);
                    sb += 2;
                }
                sb += 2 * words;
            }
            CHECK(sb == end);
            at = end;
            ++blocks;
        }
        CHECK(at == f.tag_start);
        CHECK(blocks == f.e.block_count);
    });
    CHECK(count >= 50);
}

namespace {

void write_file(const fs::path& p, const wvb::Bytes& bytes) {
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

std::string json_of(const wvb::Built& f, const std::vector<std::string>& diag) {
    const wvb::Expected& e = f.e;
    std::ostringstream o;
    o << "{\"version\": " << e.version << ", \"sample_rate\": " << e.sample_rate << ", \"rate_multiplier\": " << e.rate_multiplier << ", \"channels\": " << e.channels << ", \"bits_per_sample\": ";
    if (e.bits) o << e.bits;
    else o << "null";
    o << ", \"total_samples\": ";
    if (e.total_known) o << e.total_samples;
    else o << "null";
    o << ", \"sum_of_block_samples\": " << e.sum_of_block_samples << ", \"blocks\": " << e.block_count << ", \"audio_blocks\": " << e.audio_blocks
      << ", \"first_audio_block\": " << e.first_audio_block << ", \"first_audio_block_index\": " << e.first_audio_block_index << ", \"audio_range\": ["
      << e.audio_start << ", " << e.audio_end << "], \"channel_mask\": ";
    if (e.has_mask) o << e.channel_mask;
    else o << "null";
    o << ", \"hybrid\": " << (e.hybrid ? "true" : "false") << ", \"float\": " << (e.is_float ? "true" : "false") << ", \"dsd\": " << (e.dsd ? "true" : "false")
      << ", \"diagnostics\": [";
    for (size_t i = 0; i < diag.size(); ++i) o << (i ? ", " : "") << '"' << diag[i] << '"';
    o << "]}\n";
    return o.str();
}

}  // namespace

TEST_CASE("export WavPack files for the reference, ffprobe and mutagen self-check", "[.wavpack-builder-export]") {
    const std::string dir = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    fs::create_directories(dir);
    size_t count = 0;
    wvb::for_each_example([&](const std::string& name, const wvb::Params& p, const std::vector<std::string>& diag) {
        const wvb::Built f = wvb::build(p);
        write_file(fs::path(dir) / (name + ".wv"), f.bytes);
        const std::string j = json_of(f, diag);
        write_file(fs::path(dir) / (name + ".json"), wvb::Bytes(reinterpret_cast<const std::byte*>(j.data()), reinterpret_cast<const std::byte*>(j.data()) + j.size()));
        ++count;
    });
    WARN("exported " << count << " WavPack files to " << dir);
}
