// SPDX-License-Identifier: LGPL-2.1-or-later
// The synthetic AAC builder against the layout of docs/formats/aac-sources.md and hand-computed bytes.  The hidden export test writes a set of
// files with a JSON sidecar of the expected values for tools/check/aac_builder_selftest.py, which reads them with the independent Python
// reference, ffprobe and mutagen (the builder is not proven by the library).
#include "catch2/catch_amalgamated.hpp"

#include "support/aac_builder.hpp"
#include "support/matrix.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace aacb = testsupport::aacb;
namespace fs = std::filesystem;

namespace {

aacb::Bytes bytes_of(std::initializer_list<int> v) {
    aacb::Bytes b;
    for (int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

aacb::Bytes slice(const aacb::Bytes& b, uint64_t at, uint64_t n) {
    return aacb::Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
}

aacb::Bytes text(const std::string& t) {
    aacb::Bytes b;
    for (const char c : t) b.push_back(static_cast<std::byte>(c));
    return b;
}

unsigned u8(const aacb::Bytes& b, uint64_t at) { return static_cast<unsigned>(b[static_cast<size_t>(at)]); }

// A decoder of the 7-byte header by shifts and masks, written separately from the builder's bit writer.
struct Fields {
    unsigned sync, id, layer, prot, profile, sfi, priv, cfg, orig, home, cid, cstart, length, fullness, blocks;
};
Fields decode(const aacb::Bytes& b, uint64_t at) {
    const uint64_t v = (uint64_t{u8(b, at)} << 48) | (uint64_t{u8(b, at + 1)} << 40) | (uint64_t{u8(b, at + 2)} << 32) | (uint64_t{u8(b, at + 3)} << 24) |
                       (uint64_t{u8(b, at + 4)} << 16) | (uint64_t{u8(b, at + 5)} << 8) | u8(b, at + 6);
    Fields f{};
    f.sync = static_cast<unsigned>(v >> 44);
    f.id = static_cast<unsigned>((v >> 43) & 1);
    f.layer = static_cast<unsigned>((v >> 41) & 3);
    f.prot = static_cast<unsigned>((v >> 40) & 1);
    f.profile = static_cast<unsigned>((v >> 38) & 3);
    f.sfi = static_cast<unsigned>((v >> 34) & 15);
    f.priv = static_cast<unsigned>((v >> 33) & 1);
    f.cfg = static_cast<unsigned>((v >> 30) & 7);
    f.orig = static_cast<unsigned>((v >> 29) & 1);
    f.home = static_cast<unsigned>((v >> 28) & 1);
    f.cid = static_cast<unsigned>((v >> 27) & 1);
    f.cstart = static_cast<unsigned>((v >> 26) & 1);
    f.length = static_cast<unsigned>((v >> 13) & 0x1FFF);
    f.fullness = static_cast<unsigned>((v >> 2) & 0x7FF);
    f.blocks = static_cast<unsigned>(v & 3) + 1;
    return f;
}

uint64_t id3v2_total(const aacb::Bytes& b, uint64_t at) {   // header + synchsafe size + footer
    const uint64_t size = (uint64_t{u8(b, at + 6)} << 21) | (uint64_t{u8(b, at + 7)} << 14) | (uint64_t{u8(b, at + 8)} << 7) | u8(b, at + 9);
    return 10 + size + ((u8(b, at + 3) == 4 && (u8(b, at + 5) & 0x10)) ? 10 : 0);
}

}  // namespace

TEST_CASE("aac builder: a known 7-byte header (MPEG-4, LC, 44,100 Hz, stereo, 371 bytes, variable rate)", "[aac-builder]") {
    // FF F1 50 80 2E 7F FC: sync 0xFFF, ID 0, layer 0, protection_absent 1 | profile 1 (LC), index 4, private 0, config 2 | length 371,
    // buffer fullness 0x7FF, one raw data block
    aacb::Header h;
    h.frame_length = 371;
    h.fullness = 0x7FF;
    CHECK(aacb::encode_header(h) == bytes_of({0xFF, 0xF1, 0x50, 0x80, 0x2E, 0x7F, 0xFC}));
}

TEST_CASE("aac builder: a known header with every field away from its default (MPEG-2, Main, 48 kHz, 6 channels, CRC, 4 blocks)", "[aac-builder]") {
    aacb::Header h;
    h.id = 1;
    h.protection_absent = 0;
    h.profile = 0;
    h.sfi = 3;
    h.channel_config = 6;
    h.frame_length = 1000;
    h.fullness = 0x123;
    h.blocks_minus_one = 3;
    CHECK(aacb::encode_header(h) == bytes_of({0xFF, 0xF8, 0x0D, 0x80, 0x7D, 0x04, 0x8F}));
}

TEST_CASE("aac builder: each header field sets its own bits", "[aac-builder]") {
    const aacb::Bytes base = aacb::encode_header(aacb::Header{.id = 0, .protection_absent = 0, .profile = 0, .sfi = 0, .private_bit = 0, .channel_config = 0,
                                                              .original = 0, .home = 0, .copyright_id = 0, .copyright_start = 0, .frame_length = 0, .fullness = 0,
                                                              .blocks_minus_one = 0});
    CHECK(base == bytes_of({0xFF, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00}));
    const auto with = [&](auto set) {
        aacb::Header h{.id = 0, .protection_absent = 0, .profile = 0, .sfi = 0, .private_bit = 0, .channel_config = 0, .original = 0, .home = 0,
                       .copyright_id = 0, .copyright_start = 0, .frame_length = 0, .fullness = 0, .blocks_minus_one = 0};
        set(h);
        return aacb::encode_header(h);
    };
    CHECK(with([](aacb::Header& h) { h.id = 1; }) == bytes_of({0xFF, 0xF8, 0, 0, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.layer = 3; }) == bytes_of({0xFF, 0xF6, 0, 0, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.protection_absent = 1; }) == bytes_of({0xFF, 0xF1, 0, 0, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.profile = 3; }) == bytes_of({0xFF, 0xF0, 0xC0, 0, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.sfi = 12; }) == bytes_of({0xFF, 0xF0, 0x30, 0, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.private_bit = 1; }) == bytes_of({0xFF, 0xF0, 0x02, 0, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.channel_config = 7; }) == bytes_of({0xFF, 0xF0, 0x01, 0xC0, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.channel_config = 1; }) == bytes_of({0xFF, 0xF0, 0x00, 0x40, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.original = 1; }) == bytes_of({0xFF, 0xF0, 0, 0x20, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.home = 1; }) == bytes_of({0xFF, 0xF0, 0, 0x10, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.copyright_id = 1; }) == bytes_of({0xFF, 0xF0, 0, 0x08, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.copyright_start = 1; }) == bytes_of({0xFF, 0xF0, 0, 0x04, 0, 0, 0}));
    CHECK(with([](aacb::Header& h) { h.frame_length = 0x1FFF; }) == bytes_of({0xFF, 0xF0, 0, 0x03, 0xFF, 0xE0, 0}));
    CHECK(with([](aacb::Header& h) { h.frame_length = 1; }) == bytes_of({0xFF, 0xF0, 0, 0, 0, 0x20, 0}));
    CHECK(with([](aacb::Header& h) { h.fullness = 0x7FF; }) == bytes_of({0xFF, 0xF0, 0, 0, 0, 0x1F, 0xFC}));
    CHECK(with([](aacb::Header& h) { h.fullness = 1; }) == bytes_of({0xFF, 0xF0, 0, 0, 0, 0, 0x04}));
    CHECK(with([](aacb::Header& h) { h.blocks_minus_one = 3; }) == bytes_of({0xFF, 0xF0, 0, 0, 0, 0, 0x03}));
}

TEST_CASE("aac builder: a value that does not fit its field is refused", "[aac-builder]") {
    aacb::Header h;
    h.frame_length = 0x2000;
    CHECK_THROWS(aacb::encode_header(h));
    h = aacb::Header{};
    h.sfi = 16;
    CHECK_THROWS(aacb::encode_header(h));
    aacb::Stream s;
    s.block_bytes = {aacb::kMaxFrameLength - 6};
    std::vector<aacb::FrameInfo> f;
    CHECK_THROWS(aacb::build_stream(s, f));
    s.block_bytes = {aacb::kMaxFrameLength - 7};
    CHECK_NOTHROW(aacb::build_stream(s, f));
}

TEST_CASE("aac builder: the sampling frequency table", "[aac-builder]") {
    CHECK(aacb::kRates == std::array<uint32_t, 13>{96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350});
}

TEST_CASE("aac builder: a frame without CRC is the header and the raw data block, its length field says so", "[aac-builder]") {
    aacb::Stream s;
    s.frames = 3;
    s.block_bytes = {100};
    std::vector<aacb::FrameInfo> frames;
    const aacb::Bytes b = aacb::build_stream(s, frames);
    REQUIRE(frames.size() == 3);
    CHECK(b.size() == 3 * 107);
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(frames[i].offset == i * 107);
        CHECK(frames[i].length == 107);
        const Fields f = decode(b, frames[i].offset);
        CHECK(f.sync == 0xFFF);
        CHECK(f.length == 107);
        CHECK(f.prot == 1);
        CHECK(f.blocks == 1);
    }
}

TEST_CASE("aac builder: the CRC adds 2 bytes to a one-block frame and 4 bytes per block to a frame of several", "[aac-builder]") {
    for (unsigned blocks = 1; blocks <= 4; ++blocks) {
        for (const bool crc : {false, true}) {
            aacb::Stream s;
            s.frames = 1;
            s.blocks.assign(1, blocks);   // not = {blocks}: a false -Warray-bounds of gcc 14 at -O3
            s.crc = crc;
            s.block_bytes = {50};
            std::vector<aacb::FrameInfo> frames;
            const aacb::Bytes b = aacb::build_stream(s, frames);
            const size_t overhead = !crc ? 0 : (blocks == 1 ? 2 : 4 * blocks);
            CHECK(b.size() == 7 + blocks * 50 + overhead);
            const Fields f = decode(b, 0);
            CHECK(f.length == b.size());
            CHECK(f.prot == (crc ? 0u : 1u));
            CHECK(f.blocks == blocks);
        }
    }
}

TEST_CASE("aac builder: the position table of a CRC frame of several blocks lists the starts of the blocks 2 to n", "[aac-builder]") {
    aacb::Stream s;
    s.frames = 1;
    s.blocks = {3};
    s.crc = true;
    s.block_bytes = {10, 20, 30};
    std::vector<aacb::FrameInfo> frames;
    const aacb::Bytes b = aacb::build_stream(s, frames);
    // 7 header + 2 positions (4 bytes) + crc (2) + blocks 10 + 20 + 30 with a CRC each (6)
    CHECK(b.size() == 7 + 4 + 2 + 60 + 6);
    CHECK(decode(b, 0).length == b.size());
    CHECK(u8(b, 7) * 256 + u8(b, 8) == 12);   // block 2 starts 10 + its CRC behind block 1 = 12 bytes into the blocks
    CHECK(u8(b, 9) * 256 + u8(b, 10) == 34);  // block 3 starts 12 + 20 + 2
}

TEST_CASE("aac builder: the buffer fullness is 0x7FF in a variable rate stream, in one frame, or never", "[aac-builder]") {
    const auto fullness_of = [](aacb::Stream s) {
        std::vector<aacb::FrameInfo> frames;
        const aacb::Bytes b = aacb::build_stream(s, frames);
        std::vector<unsigned> out;
        for (const auto& f : frames) out.push_back(decode(b, f.offset).fullness);
        return out;
    };
    aacb::Stream s;
    s.frames = 3;
    CHECK(fullness_of(s) == std::vector<unsigned>{0x300, 0x300, 0x300});
    s.vbr = true;
    CHECK(fullness_of(s) == std::vector<unsigned>{0x7FF, 0x7FF, 0x7FF});
    s.vbr = false;
    s.vbr_only_frame = 1;
    CHECK(fullness_of(s) == std::vector<unsigned>{0x300, 0x7FF, 0x300});
}

TEST_CASE("aac builder: block counts and payload sizes cycle", "[aac-builder]") {
    aacb::Stream s;
    s.frames = 5;
    s.blocks = {1, 2, 4};
    s.block_bytes = {10, 20};
    std::vector<aacb::FrameInfo> frames;
    const aacb::Bytes b = aacb::build_stream(s, frames);
    REQUIRE(frames.size() == 5);
    const unsigned expected_blocks[] = {1, 2, 4, 1, 2};
    // block sizes in order over all blocks: 10 20 10 20 10 20 10 20 10 20 ...
    const size_t expected_len[] = {7 + 10, 7 + 20 + 10, 7 + 20 + 10 + 20 + 10, 7 + 20, 7 + 10 + 20};
    for (size_t i = 0; i < 5; ++i) {
        const Fields f = decode(b, frames[i].offset);
        CHECK(f.blocks == expected_blocks[i]);
        CHECK(f.length == expected_len[i]);
        CHECK(frames[i].blocks == expected_blocks[i]);
    }
}

TEST_CASE("aac builder: a stream is a chain of frames whose lengths add up", "[aac-builder]") {
    aacb::Stream s;
    s.frames = 20;
    s.block_bytes = {60, 100, 150, 31, 400, 0};
    s.blocks = {1, 3, 2};
    s.crc = true;
    std::vector<aacb::FrameInfo> frames;
    const aacb::Bytes b = aacb::build_stream(s, frames);
    uint64_t at = 0;
    for (const auto& fi : frames) {
        REQUIRE(fi.offset == at);
        const Fields f = decode(b, at);
        CHECK(f.sync == 0xFFF);
        at += f.length;
    }
    CHECK(at == b.size());
}

TEST_CASE("aac builder: no byte 0xFF in the payload, so no sync word by accident", "[aac-builder]") {
    aacb::Stream s;
    s.frames = 30;
    s.block_bytes = {500};
    std::vector<aacb::FrameInfo> frames;
    const aacb::Bytes b = aacb::build_stream(s, frames);
    size_t sync_bytes = 0;
    for (const std::byte x : b)
        if (x == std::byte{0xFF}) ++sync_bytes;
    CHECK(sync_bytes == frames.size());   // exactly one per header
    CHECK(aacb::detail::filler(5, 4000) == aacb::detail::filler(5, 4000));
    CHECK(aacb::detail::filler(5, 100) != aacb::detail::filler(6, 100));
}

TEST_CASE("aac builder: the header fields of the stream options", "[aac-builder]") {
    aacb::Stream s;
    s.id = 1;
    s.profile = 2;
    s.sfi = 8;
    s.channel_config = 5;
    s.private_bit = s.original = s.home = s.copyright_id = s.copyright_start = true;
    s.frames = 2;
    std::vector<aacb::FrameInfo> frames;
    const aacb::Bytes b = aacb::build_stream(s, frames);
    const Fields f = decode(b, 0);
    CHECK(f.id == 1);
    CHECK(f.layer == 0);
    CHECK(f.profile == 2);
    CHECK(f.sfi == 8);
    CHECK(f.cfg == 5);
    CHECK(f.priv == 1);
    CHECK(f.orig == 1);
    CHECK(f.home == 1);
    CHECK(f.cid == 1);
    CHECK(f.cstart == 1);
}

TEST_CASE("aac builder: the program config element of a stereo stream, bit by bit", "[aac-builder]") {
    // tag 0000, object type 01, index 0100, 1 front 0001, 0 side 0000, 0 back 0000, 0 LFE 00, 0 data 000, 0 coupling 0000, no mixdown 0 0 0,
    // front element: pair 1, tag 0000 -> 39 bits, aligned to 40, then the comment length 0
    aacb::BitWriter w;
    aacb::write_pce(w, aacb::pce_stereo(), 0);
    CHECK(w.bytes() == bytes_of({0x05, 0x04, 0x00, 0x00, 0x20, 0x00}));
    CHECK(w.bit_count() == 48);
}

TEST_CASE("aac builder: the alignment of the PCE counts from the base", "[aac-builder]") {
    // with the three bits of id_syn_ele in front, the 39 bits end at 42 and the alignment pads to 48
    aacb::BitWriter w;
    w.w(5, 3);
    aacb::write_pce(w, aacb::pce_stereo(), 0);
    CHECK(w.bytes() == bytes_of({0xA0, 0xA0, 0x80, 0x00, 0x04, 0x00, 0x00}));
    // a comment starts at the aligned byte (the padding is zero, so only a comment shows where the alignment fell)
    aacb::Pce c = aacb::pce_stereo();
    c.comment = "A";
    aacb::BitWriter x;
    x.w(5, 3);
    aacb::write_pce(x, c, 0);
    CHECK(x.bytes() == bytes_of({0xA0, 0xA0, 0x80, 0x00, 0x04, 0x00, 0x01, 0x41}));
    aacb::BitWriter y;
    aacb::write_pce(y, c, 0);
    CHECK(y.bytes() == bytes_of({0x05, 0x04, 0x00, 0x00, 0x20, 0x01, 0x41}));
    // the base after 4 more bits: aligned relative to it
    aacb::BitWriter v;
    v.w(0xF, 4);
    aacb::write_pce(v, aacb::pce_stereo(), 4);
    CHECK(v.bit_count() == 4 + 48);
}

TEST_CASE("aac builder: the PCE channel counts and the optional parts", "[aac-builder]") {
    CHECK(aacb::pce_mono().channels() == 1);
    CHECK(aacb::pce_stereo().channels() == 2);
    CHECK(aacb::pce_51().channels() == 6);
    aacb::Pce p = aacb::pce_51();
    aacb::BitWriter plain;
    aacb::write_pce(plain, p, 0);
    // the optional parts: mono mixdown 1 + 4 bits, stereo mixdown 1 + 4, matrix mixdown 1 + 3, 2 associated data x 4, 3 coupling x 5, a comment
    p.mono_mixdown = 1;
    p.stereo_mixdown = 2;
    p.matrix_mixdown = 3;
    p.assoc = 2;
    p.coupling = 3;
    p.comment = "abc";
    aacb::BitWriter full;
    aacb::write_pce(full, p, 0);
    // the fixed part is 39 + 3 elements x 5 + 1 LFE x 4 - 4 (the stereo front) ... count it: 4+2+4+4+4+4+2+3+4 = 31, flags 3, elements, LFE 4
    const size_t base_bits = 31 + 3 + 3 * 5 + 4;
    const size_t plain_bits = ((base_bits + 7) / 8) * 8 + 8;
    CHECK(plain.bit_count() == plain_bits);
    const size_t full_bits = 31 + 3 + 4 + 4 + 3 + 3 * 5 + 4 + 2 * 4 + 3 * 5;
    CHECK(full.bit_count() == ((full_bits + 7) / 8) * 8 + 8 + 24);
}

TEST_CASE("aac builder: a PCE stream begins its first raw data block with id_syn_ele 5 and the PCE", "[aac-builder]") {
    aacb::Stream s;
    s.channel_config = 0;
    s.pce = aacb::pce_stereo();
    s.frames = 2;
    s.block_bytes = {30};
    s.blocks = {3, 1};   // the first frame is forced to one block
    std::vector<aacb::FrameInfo> frames;
    const aacb::Bytes b = aacb::build_stream(s, frames);
    const Fields f = decode(b, 0);
    CHECK(f.cfg == 0);
    CHECK(f.blocks == 1);
    CHECK(slice(b, 7, 7) == bytes_of({0xA0, 0xA0, 0x80, 0x00, 0x04, 0x00, 0x00}));
    CHECK(f.length == 7 + 30);
    CHECK(decode(b, frames[1].offset).blocks == 1);
    // a comment shows where the PCE alignment counts from: the raw data block, not the PCE
    aacb::Stream k;
    k.channel_config = 0;
    k.pce = aacb::pce_stereo();
    k.pce->comment = "A";
    k.frames = 1;
    k.block_bytes = {30};
    CHECK(slice(aacb::build_stream(k, frames), 7, 8) == bytes_of({0xA0, 0xA0, 0x80, 0x00, 0x04, 0x00, 0x01, 0x41}));
    // without a PCE, the first element of a channel configuration 0 stream is id_syn_ele 0 (the top 3 bits of the first byte are 0)
    aacb::Stream n;
    n.channel_config = 0;
    n.frames = 1;
    const aacb::Bytes nb = aacb::build_stream(n, frames);
    CHECK((u8(nb, 7) >> 5) == 0);
    // a PCE that does not fit is cut by block_bytes when pce_fit is off
    aacb::Stream c;
    c.channel_config = 0;
    c.pce = aacb::pce_51();
    c.pce_fit = false;
    c.block_bytes = {4};
    c.frames = 1;
    CHECK(aacb::build_stream(c, frames).size() == 7 + 4);
    c.pce_fit = true;
    CHECK(aacb::build_stream(c, frames).size() > 7 + 4);
}

TEST_CASE("aac builder: the ADIF header, bit by bit (CBR, one stereo PCE)", "[aac-builder]") {
    // ADIF | copyright 0, original 0, home 0, bitstream_type 0 | bit rate 128000 (23 bits) | 0 = one PCE | buffer fullness 0x12345 (20 bits) | the PCE
    // aligned from the start of the header, 17 bytes in all
    const aacb::Bytes h = aacb::build_adif_header(aacb::Adif{});
    CHECK(h == bytes_of({'A', 'D', 'I', 'F', 0x00, 0x3E, 0x80, 0x00, 0x24, 0x68, 0xA0, 0xA0, 0x80, 0x00, 0x04, 0x00, 0x00}));
}

TEST_CASE("aac builder: the ADIF header fields", "[aac-builder]") {
    aacb::Adif a;
    a.vbr = true;   // no buffer fullness: 4 + 4 + (4 + 23 + 4 + 1 + 1 + 1... ) see the sizes below
    a.pces = {aacb::pce_stereo()};
    // 32 + 4 + 23 + 4 = 63 bits, the PCE (39) -> 102, aligned to 104, comment 8 -> 112 = 14 bytes
    CHECK(aacb::build_adif_header(a).size() == 14);
    a.copyright_id_present = true;   // + 72 bits: 174 -> 176 -> 184 = 23 bytes
    CHECK(aacb::build_adif_header(a).size() == 23);
    a.vbr = false;                    // + 20 bits: 63 + 72 + 20 = 155 + 39 = 194 -> 200 -> 208 = 26 bytes
    CHECK(aacb::build_adif_header(a).size() == 26);
    a.copyright_id_present = false;
    a.pces = {aacb::pce_stereo(), aacb::pce_stereo()};
    // CBR: 83 + 39 = 122 -> 128 + 8 = 136; second: + 20 = 156 + 39 = 195 -> 200 + 8 = 208 = 26 bytes
    CHECK(aacb::build_adif_header(a).size() == 26);
    // the flag and rate bits
    aacb::Adif f;
    f.vbr = true;
    f.original = true;
    f.home = true;
    f.bit_rate = 0x7FFFFF;
    const aacb::Bytes b = aacb::build_adif_header(f);
    CHECK(slice(b, 0, 4) == text("ADIF"));
    CHECK(u8(b, 4) == 0x7F);   // copyright 0, original 1, home 1, vbr 1, bit rate bits 22-20 = 111
    CHECK(u8(b, 5) == 0xFF);
    CHECK(u8(b, 6) == 0xFF);
    CHECK(u8(b, 7) >> 7 == 1);   // the last bit of the bit rate
    aacb::Adif zero_pce;
    zero_pce.pces.clear();
    CHECK_THROWS(aacb::build_adif_header(zero_pce));
}

TEST_CASE("aac builder: ADIF with the copyright id puts 72 bits behind the flag", "[aac-builder]") {
    aacb::Adif a;
    a.copyright_id_present = true;
    const aacb::Bytes b = aacb::build_adif_header(a);
    CHECK((u8(b, 4) >> 7) == 1);
    // the 72 bits are bytes 4.. shifted by one bit: 'A' (0x41) = 0100 0001 after the flag bit 1 gives 1010 0000 | 1...
    CHECK(u8(b, 4) == (0x80u | (0x41u >> 1)));
    CHECK(u8(b, 5) == (((0x41u & 1u) << 7) | (0x42u >> 1)));
}

TEST_CASE("aac builder: tags are built the way the M2.3 tests build them", "[aac-builder]") {
    using aacb::TagSpec;
    // ID3v2: the versions, the padding, the footer
    for (const int v : {2, 3, 4}) {
        const aacb::Bytes t = aacb::build_tag(TagSpec::id3v2(v));
        CHECK(slice(t, 0, 3) == text("ID3"));
        CHECK(u8(t, 3) == static_cast<unsigned>(v));
        CHECK(id3v2_total(t, 0) == t.size());
    }
    const aacb::Bytes padded = aacb::build_tag(TagSpec::id3v2(3, 500));
    CHECK(id3v2_total(padded, 0) == padded.size());
    CHECK(padded.size() >= 510 + 10);
    for (size_t i = padded.size() - 500; i < padded.size(); ++i) CHECK(padded[i] == std::byte{0});
    const aacb::Bytes footed = aacb::build_tag(TagSpec::id3v2(4, 0, true));
    CHECK(u8(footed, 5) == 0x10);
    CHECK(slice(footed, footed.size() - 10, 3) == text("3DI"));
    CHECK(id3v2_total(footed, 0) == footed.size());
    CHECK(slice(footed, footed.size() - 4, 4) == slice(footed, 6, 4));   // the footer repeats the size
    // the footer is a v2.4 feature only
    CHECK(aacb::build_tag(TagSpec::id3v2(3, 0, true)).size() == aacb::build_tag(TagSpec::id3v2(3)).size());
    // ID3v1: 128 bytes, TAG, genre 255
    const aacb::Bytes v1 = aacb::build_tag(TagSpec::id3v1());
    CHECK(v1.size() == 128);
    CHECK(slice(v1, 0, 3) == text("TAG"));
    CHECK(slice(v1, 3, 9) == text("Synthetic"));
    CHECK(u8(v1, 127) == 0xFF);
    // APEv2 with a header: header, one item, footer; the size counts the item and the footer
    const aacb::Bytes ape = aacb::build_tag(TagSpec::ape(2000, true));
    CHECK(slice(ape, 0, 8) == text("APETAGEX"));
    CHECK(ape.size() == 32 + (8 + 6 + 9) + 32);
    CHECK(u8(ape, 8) == 0xD0);
    CHECK(u8(ape, 9) == 0x07);
    CHECK(u8(ape, 12) == 23 + 32);                 // the size field
    CHECK(u8(ape, 23) == 0xA0);                    // flags of the header: bit 31 header present, bit 29 this is the header
    CHECK(u8(ape, ape.size() - 9) == 0x80);        // flags of the footer: bit 31
    // APEv2 without a header and APEv1 have a footer only
    CHECK(aacb::build_tag(TagSpec::ape(2000, false)).size() == 23 + 32);
    const aacb::Bytes v1ape = aacb::build_tag(TagSpec::ape(1000, false));
    CHECK(v1ape.size() == 23 + 32);
    CHECK(u8(v1ape, 23 + 8) == 0xE8);              // 1000 = 0x3E8
    CHECK(u8(v1ape, 23 + 9) == 0x03);
    CHECK(aacb::build_tag(TagSpec::ape(1000, true)).size() == 23 + 32);   // APEv1 never has a header
    // Lyrics3 v2: LYRICSBEGIN + fields + six digits (of 11 + the fields) + LYRICS200
    const aacb::Bytes l2 = aacb::build_tag(TagSpec::lyrics3v2(50));
    CHECK(slice(l2, 0, 11) == text("LYRICSBEGIN"));
    CHECK(slice(l2, l2.size() - 9, 9) == text("LYRICS200"));
    CHECK(l2.size() == 11 + (3 + 5 + 50) + 6 + 9);
    CHECK(slice(l2, l2.size() - 15, 6) == text("000069"));
    // Lyrics3 v1
    const aacb::Bytes l1 = aacb::build_tag(TagSpec::lyrics3v1(50));
    CHECK(l1.size() == 11 + 50 + 9);
    CHECK(slice(l1, l1.size() - 9, 9) == text("LYRICSEND"));
}

TEST_CASE("aac builder: tags in front and behind are placed in the order given and the expected extents match", "[aac-builder]") {
    aacb::Params p;
    p.front = {aacb::TagSpec::id3v2(3, 20), aacb::TagSpec::ape(2000, true)};
    p.back = {aacb::TagSpec::lyrics3v2(), aacb::TagSpec::id3v1()};
    const aacb::Built f = aacb::build(p);
    const aacb::Expected& e = f.e;
    REQUIRE(e.tags_front.size() == 2);
    CHECK(e.tags_front[0].kind == "id3v2");
    CHECK(e.tags_front[0].offset == 0);
    CHECK(e.tags_front[1].kind == "ape");
    CHECK(e.tags_front[1].offset == e.tags_front[0].size);
    CHECK(e.first_frame == e.tags_front[0].size + e.tags_front[1].size);
    CHECK(f.bytes[static_cast<size_t>(e.first_frame)] == std::byte{0xFF});
    REQUIRE(e.tags_back.size() == 2);
    CHECK(e.tags_back[0].kind == "lyrics3");
    CHECK(e.tags_back[0].offset == e.audio_end);
    CHECK(e.tags_back[1].kind == "id3v1");
    CHECK(e.tags_back[1].offset == f.bytes.size() - 128);
    CHECK(e.tags_back[0].offset + e.tags_back[0].size == e.tags_back[1].offset);
    CHECK(slice(f.bytes, e.tags_back[1].offset, 3) == text("TAG"));
    CHECK(e.file_size == f.bytes.size());
    CHECK(e.audio_end - e.first_frame == 8 * 107);
    // only ID3v2 and APEv2 with a header can be in front
    aacb::Params bad;
    bad.front = {aacb::TagSpec::id3v1()};
    CHECK_THROWS(aacb::build(bad));
    bad.front = {aacb::TagSpec::ape(1000, false)};
    CHECK_THROWS(aacb::build(bad));
}

TEST_CASE("aac builder: the expected values of a plain stream", "[aac-builder]") {
    aacb::Params p;
    p.streams[0].frames = 10;
    p.streams[0].blocks = {2};
    p.streams[0].sfi = 3;
    p.streams[0].channel_config = 6;
    p.streams[0].profile = 0;
    p.streams[0].id = 1;
    p.streams[0].crc = true;
    p.streams[0].vbr = true;
    const aacb::Built f = aacb::build(p);
    const aacb::Expected& e = f.e;
    CHECK(e.container == "adts");
    CHECK(e.frames == 10);
    CHECK(e.samples == 10 * 2 * 1024);
    CHECK(e.sample_rate == 48000);
    CHECK(e.channels == 6);
    CHECK(e.channel_config == 6);
    CHECK(e.profile == 1);
    CHECK(e.mpeg_version == "MPEG-2");
    CHECK(e.vbr);
    CHECK(e.crc);
    CHECK(e.first_frame == 0);
    CHECK(e.audio_end == f.bytes.size());
    CHECK(e.diagnostics.empty());
    CHECK(f.frame_offsets.size() == 10);
    CHECK(f.frame_offsets[1] == f.frame_lengths[0]);
    // channel configuration 7 is 8 channels
    p.streams[0].channel_config = 7;
    CHECK(aacb::build(p).e.channels == 8);
    p.streams[0].channel_config = 0;
    p.streams[0].pce = aacb::pce_51();
    const aacb::Built pc = aacb::build(p);
    CHECK(pc.e.channels == 6);
    CHECK(pc.e.channel_config == 0);
    CHECK(pc.e.frames == 10);
    CHECK(pc.e.samples == 9 * 2 * 1024 + 1024);   // the first frame has one block
}

TEST_CASE("aac builder: concatenations count the frames of the first stream's parameters only", "[aac-builder]") {
    aacb::Params p;
    p.streams.resize(3);
    p.streams[1].sfi = 3;
    p.streams[2].frames = 5;
    const aacb::Built f = aacb::build(p);
    CHECK(f.e.frames == 13);
    CHECK(f.e.samples == 13 * 1024);
    CHECK(f.e.sample_rate == 44100);
    CHECK(f.e.diagnostics == std::vector<std::string>{"fixed_header_change", "damaged"});
    // a different CRC flag or private bit is the same stream
    aacb::Params q;
    q.streams.resize(2);
    q.streams[1].crc = true;
    q.streams[1].private_bit = true;
    const aacb::Built g = aacb::build(q);
    CHECK(g.e.frames == 16);
    CHECK(g.e.diagnostics.empty());
    // tags between two streams are ID3v2 tags inside the stream
    aacb::Params t;
    t.streams.resize(2);
    t.streams[1].tag_before = aacb::TagSpec::id3v2(4, 10);
    const aacb::Built h = aacb::build(t);
    REQUIRE(h.e.id3v2_inside.size() == 1);
    CHECK(h.e.id3v2_inside[0].offset == 8 * 107);
    CHECK(h.e.frames == 16);
    CHECK(h.e.diagnostics == std::vector<std::string>{"id3v2_inside"});
    CHECK(slice(h.bytes, h.e.id3v2_inside[0].offset, 3) == text("ID3"));
    CHECK(h.e.id3v2_inside[0].offset + h.e.id3v2_inside[0].size == h.frame_offsets[8]);
    // and between two frames
    aacb::Params in;
    in.streams[0].inside = {{3, aacb::TagSpec::id3v2(3)}};
    const aacb::Built k = aacb::build(in);
    REQUIRE(k.e.id3v2_inside.size() == 1);
    CHECK(k.e.id3v2_inside[0].offset == 3 * 107);
    CHECK(k.frame_offsets[3] == 3 * 107 + k.e.id3v2_inside[0].size);
    CHECK(k.e.frames == 8);
}

TEST_CASE("aac builder: junk and zeros between the tags and the first frame", "[aac-builder]") {
    aacb::Params p;
    p.front = {aacb::TagSpec::id3v2(3)};
    p.gap_zeros = 30;
    p.gap_junk = 20;
    const aacb::Built f = aacb::build(p);
    const uint64_t tag = f.e.tags_front[0].size;
    CHECK(f.e.first_frame == tag + 50);
    for (uint64_t i = 0; i < 30; ++i) CHECK(f.bytes[static_cast<size_t>(tag + i)] == std::byte{0});
    for (uint64_t i = 30; i < 50; ++i) CHECK(f.bytes[static_cast<size_t>(tag + i)] != std::byte{0xFF});
    CHECK(f.e.diagnostics == std::vector<std::string>{"junk"});
    CHECK(f.bytes[static_cast<size_t>(f.e.first_frame)] == std::byte{0xFF});
}

TEST_CASE("aac builder: a cut last frame", "[aac-builder]") {
    aacb::Params p;
    p.keep_last_frame = 40;
    const aacb::Built f = aacb::build(p);
    CHECK(f.bytes.size() == 7 * 107 + 40);
    CHECK(f.e.frames == 7);
    CHECK(f.e.samples == 7 * 1024);
    CHECK(f.e.audio_end == f.bytes.size());
    CHECK(f.e.diagnostics == std::vector<std::string>{"cut_frame"});
    p.keep_last_frame = 5;   // inside the header
    const aacb::Built g = aacb::build(p);
    CHECK(g.bytes.size() == 7 * 107 + 5);
    CHECK(g.e.frames == 7);
    CHECK(g.e.diagnostics == std::vector<std::string>{"damaged"});
    p.keep_last_frame = 107;
    CHECK_THROWS(aacb::build(p));
    // tags behind a cut frame
    p.keep_last_frame = 40;
    p.back = {aacb::TagSpec::id3v1()};
    const aacb::Built h = aacb::build(p);
    CHECK(h.e.audio_end == 7 * 107 + 40);
    CHECK(h.e.tags_back[0].offset == 7 * 107 + 40);
}

TEST_CASE("aac builder: ADIF files and their expected values", "[aac-builder]") {
    aacb::Params p;
    aacb::Adif a;
    a.pces = {aacb::pce_51(3), aacb::pce_stereo()};
    a.vbr = true;
    a.body_bytes = 500;
    a.bit_rate = 64000;
    p.adif = a;
    p.front = {aacb::TagSpec::id3v2(4)};
    p.back = {aacb::TagSpec::id3v1()};
    const aacb::Built f = aacb::build(p);
    const aacb::Expected& e = f.e;
    CHECK(e.container == "adif");
    CHECK(e.first_frame == e.tags_front[0].size);
    CHECK(slice(f.bytes, e.first_frame, 4) == text("ADIF"));
    CHECK(e.sample_rate == 48000);
    CHECK(e.channels == 6);
    CHECK(e.profile == 2);
    CHECK(e.mpeg_version == "MPEG-2");
    CHECK(e.vbr);
    CHECK(e.bitstream_type == 1);
    CHECK(e.adif_bit_rate == 64000);
    CHECK(e.pce_count == 2);
    CHECK(e.body_size == 500);
    CHECK(e.samples == 0);
    CHECK(e.audio_end == e.first_frame + e.adif_header_size + 500);
    CHECK(e.diagnostics.empty());
    p.adif->bit_rate = 0;
    CHECK(aacb::build(p).e.diagnostics == std::vector<std::string>{"adif_bitrate_zero"});
}

TEST_CASE("aac builder: the expected diagnostics of channel configuration 0", "[aac-builder]") {
    aacb::Params p;
    p.streams[0].channel_config = 0;
    CHECK(aacb::build(p).e.diagnostics == std::vector<std::string>{"pce_missing"});
    CHECK(aacb::build(p).e.channels == 0);
    p.streams[0].blocks = {2};
    CHECK(aacb::build(p).e.diagnostics == std::vector<std::string>{"pce_multi_block"});
    p.streams[0].blocks = {1};
    p.streams[0].pce = aacb::pce_51();
    p.streams[0].pce_fit = false;
    p.streams[0].block_bytes = {4};
    const aacb::Built f = aacb::build(p);
    CHECK(f.e.diagnostics == std::vector<std::string>{"pce_truncated"});
    CHECK(f.e.channels == 0);
}

TEST_CASE("aac builder: every example is a chain of frames (or an ADIF header) whose sizes add up exactly", "[aac-builder]") {
    std::set<std::string> names;
    size_t count = 0;
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        ++count;
        CHECK(names.insert(name).second);
        const aacb::Built f = aacb::build(p);
        const aacb::Expected& e = f.e;
        CHECK(e.file_size == f.bytes.size());
        CHECK(e.first_frame <= e.audio_end);
        CHECK(e.audio_end <= f.bytes.size());
        // the tags at the start and at the end are contiguous and bound the audio
        uint64_t at = 0;
        for (const auto& t : e.tags_front) {
            CHECK(t.offset == at);
            at += t.size;
        }
        CHECK(e.first_frame >= at);
        uint64_t back = e.audio_end;
        for (const auto& t : e.tags_back) {
            CHECK(t.offset == back);
            back += t.size;
        }
        CHECK(back == f.bytes.size());
        if (e.container == "adif") {
            CHECK(slice(f.bytes, e.first_frame, 4) == text("ADIF"));
            CHECK(e.first_frame + e.adif_header_size + e.body_size == e.audio_end);
            return;
        }
        // walk by frame_length: frames, the tags inside and the damaged parts (only those the example declares)
        const std::set<std::string> diag(e.diagnostics.begin(), e.diagnostics.end());
        if (!diag.count("fixed_header_change") && !diag.count("cut_frame") && !diag.count("damaged")) {
            uint64_t pos = e.first_frame;
            uint64_t frames = 0, samples = 0;
            size_t inside = 0;
            while (pos < e.audio_end) {
                if (slice(f.bytes, pos, 3) == text("ID3")) {
                    REQUIRE(inside < e.id3v2_inside.size());
                    CHECK(e.id3v2_inside[inside].offset == pos);
                    CHECK(e.id3v2_inside[inside].size == id3v2_total(f.bytes, pos));
                    pos += e.id3v2_inside[inside].size;
                    ++inside;
                    continue;
                }
                REQUIRE(pos + 7 <= e.audio_end);
                const Fields h = decode(f.bytes, pos);
                REQUIRE(h.sync == 0xFFF);
                CHECK(h.layer == 0);
                CHECK(h.length >= (h.prot ? 7u : 9u));
                REQUIRE(pos + h.length <= e.audio_end);
                CHECK(pos == f.frame_offsets[static_cast<size_t>(frames)]);
                CHECK(h.length == f.frame_lengths[static_cast<size_t>(frames)]);
                ++frames;
                samples += h.blocks * 1024;
                pos += h.length;
            }
            CHECK(pos == e.audio_end);
            CHECK(frames == e.frames);
            CHECK(samples == e.samples);
            CHECK(inside == e.id3v2_inside.size());
        }
    });
    CHECK(count >= 90);
}

TEST_CASE("aac builder: the examples cover every rate index, channel configuration, profile, block count and tag placement", "[aac-builder]") {
    std::set<unsigned> rates, cfgs, profiles, blocks;
    std::set<std::string> tag_kinds_front, tag_kinds_back, diag;
    bool crc = false, vbr = false, adif = false, adif_vbr = false, adif_cbr = false, copyright = false, many_pce = false, rate0 = false;
    aacb::for_each_example([&](const std::string&, const aacb::Params& p) {
        const aacb::Built f = aacb::build(p);
        const aacb::Expected& e = f.e;
        for (const auto& t : e.tags_front) tag_kinds_front.insert(t.kind + std::to_string(t.version));
        for (const auto& t : e.tags_back) tag_kinds_back.insert(t.kind + std::to_string(t.version));
        for (const auto& d : e.diagnostics) diag.insert(d);
        if (e.container == "adif") {
            adif = true;
            adif_vbr = adif_vbr || e.vbr;
            adif_cbr = adif_cbr || !e.vbr;
            copyright = copyright || e.copyright_id;
            many_pce = many_pce || e.pce_count > 1;
            rate0 = rate0 || e.adif_bit_rate == 0;
            return;
        }
        for (const aacb::Stream& s : p.streams) {
            if (s.sfi < 13) rates.insert(s.sfi);
            cfgs.insert(s.channel_config);
            profiles.insert(s.profile);
            for (const unsigned b : s.blocks) blocks.insert(b);
            crc = crc || s.crc;
        }
        vbr = vbr || e.vbr;
    });
    CHECK(rates.size() == 13);
    CHECK(cfgs == std::set<unsigned>{0, 1, 2, 3, 4, 5, 6, 7});
    CHECK(profiles == std::set<unsigned>{0, 1, 2, 3});
    CHECK(blocks == std::set<unsigned>{1, 2, 3, 4});
    CHECK(crc);
    CHECK(vbr);
    CHECK(adif);
    CHECK(adif_vbr);
    CHECK(adif_cbr);
    CHECK(copyright);
    CHECK(many_pce);
    CHECK(rate0);
    for (const char* k : {"id3v22", "id3v23", "id3v24", "ape2000"}) CHECK(tag_kinds_front.count(k) == 1);
    for (const char* k : {"ape2000", "ape1000", "id3v10", "lyrics32", "lyrics31"}) CHECK(tag_kinds_back.count(k) == 1);
    for (const char* d : {"junk", "fixed_header_change", "damaged", "cut_frame", "id3v2_inside", "pce_missing", "pce_multi_block", "pce_truncated", "adif_bitrate_zero"})
        CHECK(diag.count(d) == 1);
}

namespace {

void write_file(const fs::path& p, const aacb::Bytes& bytes) {
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

void tags_json(std::ostringstream& o, const std::vector<aacb::TagInfo>& v) {
    o << "[";
    for (size_t i = 0; i < v.size(); ++i)
        o << (i ? ", " : "") << "{\"kind\": \"" << v[i].kind << "\", \"offset\": " << v[i].offset << ", \"size\": " << v[i].size << ", \"version\": " << v[i].version << "}";
    o << "]";
}

std::string json_of(const aacb::Built& f) {
    const aacb::Expected& e = f.e;
    std::ostringstream o;
    o << "{\"container\": \"" << e.container << "\", \"file_size\": " << e.file_size << ", \"frames\": " << e.frames << ", \"samples\": " << e.samples
      << ", \"sample_rate\": " << e.sample_rate << ", \"channels\": " << e.channels << ", \"channel_config\": " << e.channel_config << ", \"profile\": " << e.profile
      << ", \"mpeg_version\": \"" << e.mpeg_version << "\", \"vbr\": " << (e.vbr ? "true" : "false") << ", \"crc\": " << (e.crc ? "true" : "false")
      << ", \"first_frame\": " << e.first_frame << ", \"audio_end\": " << e.audio_end << ", \"tags_front\": ";
    tags_json(o, e.tags_front);
    o << ", \"tags_back\": ";
    tags_json(o, e.tags_back);
    o << ", \"id3v2_inside\": ";
    tags_json(o, e.id3v2_inside);
    o << ", \"frame_lengths\": [";
    for (size_t i = 0; i < f.frame_lengths.size(); ++i) o << (i ? ", " : "") << f.frame_lengths[i];
    o << "], \"copyright_id\": " << (e.copyright_id ? "true" : "false") << ", \"bitstream_type\": " << e.bitstream_type << ", \"adif_bit_rate\": " << e.adif_bit_rate
      << ", \"pce_count\": " << e.pce_count << ", \"adif_header_size\": " << e.adif_header_size << ", \"body_size\": " << e.body_size << ", \"diagnostics\": [";
    for (size_t i = 0; i < e.diagnostics.size(); ++i) o << (i ? ", " : "") << '"' << e.diagnostics[i] << '"';
    o << "]}\n";
    return o.str();
}

}  // namespace

TEST_CASE("export AAC files for the reference, ffprobe and mutagen self-check", "[.aac-builder-export]") {
    const std::string dir = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    fs::create_directories(dir);
    size_t count = 0;
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        const aacb::Built f = aacb::build(p);
        write_file(fs::path(dir) / (name + (p.adif ? ".adif" : ".aac")), f.bytes);
        const std::string j = json_of(f);
        write_file(fs::path(dir) / (name + ".json"), aacb::Bytes(reinterpret_cast<const std::byte*>(j.data()), reinterpret_cast<const std::byte*>(j.data()) + j.size()));
        ++count;
    });
    WARN("exported " << count << " AAC files to " << dir);
}
