// SPDX-License-Identifier: LGPL-2.1-or-later
// The synthetic Monkey's Audio builder against the layout of docs/formats/monkeys-audio-sources.md and hand-written bytes.  The hidden export test
// writes a set of files for tools/check/ape_audio_reference.py --selftest, which reads them with the independent Python reference, ffprobe and
// mutagen (the builder is not proven by the library).
#include "catch2/catch_amalgamated.hpp"

#include "support/ape_builder.hpp"
#include "support/matrix.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace apeb = testsupport::apeb;
namespace fs = std::filesystem;

namespace {

apeb::Bytes bytes_of(std::initializer_list<int> v) {
    apeb::Bytes b;
    for (int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

apeb::Bytes slice(const apeb::Bytes& b, uint64_t at, uint64_t n) {
    return apeb::Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
}

uint64_t le(const apeb::Bytes& b, uint64_t at, int n) {
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | static_cast<uint8_t>(b[static_cast<size_t>(at) + static_cast<size_t>(i)]);
    return v;
}

std::string hex(const apeb::Md5Digest& d) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    for (const uint8_t v : d) {
        s += digits[v >> 4];
        s += digits[v & 15];
    }
    return s;
}

apeb::Bytes text(const std::string& t) {
    apeb::Bytes b;
    for (const char c : t) b.push_back(static_cast<std::byte>(c));
    return b;
}

}  // namespace

TEST_CASE("ape builder: MD5 matches the vectors of RFC 1321", "[ape-builder]") {
    CHECK(hex(apeb::md5(text(""))) == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(hex(apeb::md5(text("abc"))) == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(hex(apeb::md5(text("message digest"))) == "f96b697d7cb7938d525a2f31aaf161d0");
    CHECK(hex(apeb::md5(text("12345678901234567890123456789012345678901234567890123456789012345678901234567890"))) == "57edf4a22be3c955ac49da2e2107b67a");
}

TEST_CASE("ape builder: the new format has the descriptor, the header and the seek table at the offsets of the digest", "[ape-builder]") {
    const apeb::Built b = apeb::build(apeb::Spec{});
    // 3 frames of 1000 bytes: descriptor 52, header 24, seek table 12, no header data, frames 3000
    REQUIRE(b.bytes.size() == 52 + 24 + 12 + 3000);
    CHECK(b.descriptor_offset == 0);
    CHECK(b.header_offset == 52);
    CHECK(b.seek_table_offset == 76);
    CHECK(b.seek_table_bytes == 12);
    CHECK(b.header_data_offset == 88);
    CHECK(b.first_frame_offset == 88);
    CHECK(b.frames_end == 3088);
    CHECK(b.terminating_end == 3088);
    CHECK(b.tag_start == 3088);
    CHECK(b.total_blocks == 2 * 73728 + 1000);

    // APE_DESCRIPTOR: cID "MAC ", nVersion 3990 = 0x0F96, 2 bytes padding, nDescriptorBytes 52, nHeaderBytes 24, nSeekTableBytes 12,
    // nHeaderDataBytes 0, nAPEFrameDataBytes 3000 = 0x0BB8, nAPEFrameDataBytesHigh 0, nTerminatingDataBytes 0
    CHECK(slice(b.bytes, 0, 36) == bytes_of({'M', 'A', 'C', ' ', 0x96, 0x0F, 0, 0, 52, 0, 0, 0, 24, 0, 0, 0, 12, 0, 0, 0, 0, 0, 0, 0, 0xB8, 0x0B, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    // APE_HEADER: level 2000 = 0x07D0, flags 0, blocks per frame 73728 = 0x00012000, final 1000 = 0x03E8, frames 3, bits 16, channels 2, rate 44100 = 0xAC44
    CHECK(slice(b.bytes, 52, 24) == bytes_of({0xD0, 0x07, 0, 0, 0x00, 0x20, 0x01, 0, 0xE8, 0x03, 0, 0, 3, 0, 0, 0, 16, 0, 2, 0, 0x44, 0xAC, 0, 0}));
    // the seek table: the offsets of the frames from the start of the file: 88, 1088 = 0x440, 2088 = 0x828
    CHECK(slice(b.bytes, 76, 12) == bytes_of({0x58, 0, 0, 0, 0x40, 0x04, 0, 0, 0x28, 0x08, 0, 0}));
    REQUIRE(b.frame_offsets.size() == 3);
    CHECK(b.frame_offsets[0] == 88);
    CHECK(b.frame_offsets[1] == 1088);
    CHECK(b.frame_offsets[2] == 2088);
}

TEST_CASE("ape builder: cFileMD5 is computed out of order, the seek table and the header after the data", "[ape-builder]") {
    apeb::Spec s;
    s.header_data = apeb::wav_header(2, 44100, 16, 1000);
    s.terminating = bytes_of({1, 2, 3, 4, 5});
    const apeb::Built b = apeb::build(s);
    // first from the end of the seek table to the end of the terminating data, then from the end of the descriptor to the end of the seek table
    apeb::Md5 m;
    m.update(slice(b.bytes, b.seek_table_offset + b.seek_table_bytes, b.terminating_end - (b.seek_table_offset + b.seek_table_bytes)));
    m.update(slice(b.bytes, 52, b.seek_table_offset + b.seek_table_bytes - 52));
    const apeb::Md5Digest expected = m.finish();
    CHECK(hex(b.md5) == hex(expected));
    for (size_t i = 0; i < 16; ++i) CHECK(static_cast<uint8_t>(b.bytes[36 + i]) == expected[i]);
    // the digest does not cover the descriptor and the tag: the field cannot depend on them
    apeb::Spec t = s;
    t.ape_tag = true;
    t.id3v1 = true;
    CHECK(hex(apeb::build(t).md5) == hex(expected));
    // a fixed value is written as given
    apeb::Spec f;
    f.md5 = apeb::Md5Digest{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const apeb::Built fb = apeb::build(f);
    CHECK(slice(fb.bytes, 36, 16) == bytes_of({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}));
}

TEST_CASE("ape builder: header data, terminating data and the extra bytes of the descriptor and the header", "[ape-builder]") {
    apeb::Spec s;
    s.descriptor_extra = 8;
    s.header_extra = 4;
    s.header_data = apeb::wav_header(2, 44100, 16, 3000);
    s.terminating = bytes_of({9, 8, 7});
    const apeb::Built b = apeb::build(s);
    REQUIRE(s.header_data.size() == 44);
    CHECK(le(b.bytes, 8, 4) == 60);    // nDescriptorBytes
    CHECK(le(b.bytes, 12, 4) == 28);   // nHeaderBytes
    CHECK(le(b.bytes, 20, 4) == 44);   // nHeaderDataBytes
    CHECK(le(b.bytes, 32, 4) == 3);    // nTerminatingDataBytes
    CHECK(slice(b.bytes, 52, 8) == bytes_of({0xDD, 0xDD, 0xDD, 0xDD, 0xDD, 0xDD, 0xDD, 0xDD}));
    CHECK(b.header_offset == 60);
    CHECK(slice(b.bytes, 60 + 24, 4) == bytes_of({0xEE, 0xEE, 0xEE, 0xEE}));
    CHECK(b.seek_table_offset == 60 + 28);
    CHECK(b.header_data_offset == 60 + 28 + 12);
    CHECK(b.first_frame_offset == 60 + 28 + 12 + 44);
    CHECK(slice(b.bytes, b.header_data_offset, 4) == text("RIFF"));
    CHECK(b.terminating_end == b.frames_end + 3);
    CHECK(slice(b.bytes, b.frames_end, 3) == bytes_of({9, 8, 7}));
    // the first seek entry is the first frame, from the start of the file
    CHECK(le(b.bytes, b.seek_table_offset, 4) == b.first_frame_offset);
}

TEST_CASE("ape builder: every frame size is rounded up to 4, the seek table follows the sizes", "[ape-builder]") {
    apeb::Spec s;
    s.frame_sizes = {1001, 4, 7};
    const apeb::Built b = apeb::build(s);
    REQUIRE(b.frame_sizes.size() == 3);
    CHECK(b.frame_sizes[0] == 1004);
    CHECK(b.frame_sizes[1] == 4);
    CHECK(b.frame_sizes[2] == 8);
    CHECK(b.frames_end - b.first_frame_offset == 1016);
    CHECK(le(b.bytes, 24, 4) == 1016);   // nAPEFrameDataBytes
    CHECK(le(b.bytes, b.seek_table_offset, 4) == b.first_frame_offset);
    CHECK(le(b.bytes, b.seek_table_offset + 4, 4) == b.first_frame_offset + 1004);
    CHECK(le(b.bytes, b.seek_table_offset + 8, 4) == b.first_frame_offset + 1008);
    for (uint64_t off : b.frame_offsets) CHECK(((off - b.first_frame_offset) & 3) == 0);
}

TEST_CASE("ape builder: no frames and no seek table", "[ape-builder]") {
    apeb::Spec s;
    s.frames = 0;
    const apeb::Built z = apeb::build(s);
    CHECK(z.total_blocks == 0);
    CHECK(le(z.bytes, 16, 4) == 0);        // nSeekTableBytes
    CHECK(le(z.bytes, 52 + 12, 4) == 0);   // nTotalFrames
    CHECK(z.bytes.size() == 52 + 24);
    apeb::Spec n;
    n.seek_table = false;
    const apeb::Built nb = apeb::build(n);
    CHECK(le(nb.bytes, 16, 4) == 0);
    CHECK(nb.first_frame_offset == 76);
    CHECK(le(nb.bytes, 52 + 12, 4) == 3);
}

TEST_CASE("ape builder: the high word of the frame data size and the other header fields are written where the digest puts them", "[ape-builder]") {
    apeb::Spec s;
    s.frame_bytes_high_field = 0x12345678;
    s.format_flags = 0x0024;
    s.channels = 1;
    s.bits = 24;
    s.sample_rate = 96000;
    s.level = 5000;
    s.version = 3980;
    const apeb::Built b = apeb::build(s);
    CHECK(le(b.bytes, 4, 2) == 3980);
    CHECK(le(b.bytes, 28, 4) == 0x12345678);
    CHECK(le(b.bytes, 52, 2) == 5000);
    CHECK(le(b.bytes, 54, 2) == 0x24);
    CHECK(le(b.bytes, 52 + 16, 2) == 24);
    CHECK(le(b.bytes, 52 + 18, 2) == 1);
    CHECK(le(b.bytes, 52 + 20, 4) == 96000);
}

TEST_CASE("ape builder: the old format 3970 with peak level, seek elements and the WAV header", "[ape-builder]") {
    apeb::Spec s;
    s.version = 3970;
    s.peak_level = true;
    s.seek_elements = true;
    s.header_data = apeb::wav_header(2, 44100, 16, 3000);
    s.terminating = bytes_of({7, 7});
    const apeb::Built b = apeb::build(s);
    CHECK_FALSE(b.new_format);
    // APE_HEADER_OLD: "MAC ", version 3970 = 0x0F82, level 2000, flags 4 | 16 = 20, channels 2, rate 44100, nHeaderBytes 44, nTerminatingBytes 2,
    // nTotalFrames 3, nFinalFrameBlocks 1000
    CHECK(slice(b.bytes, 0, 32) == bytes_of({'M', 'A', 'C', ' ', 0x82, 0x0F, 0xD0, 0x07, 20, 0, 2, 0, 0x44, 0xAC, 0, 0, 44, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 0xE8, 0x03, 0, 0}));
    // the peak level, then the number of seek elements
    CHECK(slice(b.bytes, 32, 8) == bytes_of({0xCD, 0xAB, 0x34, 0x12, 3, 0, 0, 0}));
    CHECK(b.header_data_offset == 40);
    CHECK(slice(b.bytes, 40, 4) == text("RIFF"));
    CHECK(b.seek_table_offset == 84);
    CHECK(b.seek_table_bytes == 12);
    CHECK(b.bit_table_offset == 0);
    CHECK(b.first_frame_offset == 96);
    // the seek table: 96, 96 + 1000 = 1096 = 0x448, 2096 = 0x830
    CHECK(slice(b.bytes, 84, 12) == bytes_of({96, 0, 0, 0, 0x48, 0x04, 0, 0, 0x30, 0x08, 0, 0}));
    CHECK(b.blocks_per_frame == 73728u * 4u);
    CHECK(b.total_blocks == 2ull * 73728 * 4 + 1000);
    CHECK(b.terminating_end - b.frames_end == 2);
}

TEST_CASE("ape builder: the old format derives the blocks per frame, the bit table exists below 3810, the flags carry the bits", "[ape-builder]") {
    CHECK(apeb::old_blocks_per_frame(3970, 2000) == 294912);
    CHECK(apeb::old_blocks_per_frame(3950, 1000) == 294912);
    CHECK(apeb::old_blocks_per_frame(3949, 2000) == 73728);
    CHECK(apeb::old_blocks_per_frame(3900, 2000) == 73728);
    CHECK(apeb::old_blocks_per_frame(3890, 2000) == 9216);
    CHECK(apeb::old_blocks_per_frame(3890, 4000) == 73728);
    CHECK(apeb::old_blocks_per_frame(3800, 5000) == 73728);
    CHECK(apeb::old_blocks_per_frame(3800, 3000) == 9216);

    apeb::Spec s;
    s.version = 3800;
    s.bits = 8;
    const apeb::Built b = apeb::build(s);
    CHECK(le(b.bytes, 8, 2) == 1);            // MAC_FORMAT_FLAG_8_BIT
    CHECK(b.blocks_per_frame == 9216);
    // 32 header bytes, no peak level, no seek element count, no WAV header, 3 seek entries, then the bit table of 3 bytes
    CHECK(b.seek_table_offset == 32);
    CHECK(b.bit_table_offset == 44);
    CHECK(b.first_frame_offset == 47);
    CHECK(le(b.bytes, 32, 4) == 47);          // the first seek entry
    s.version = 3810;
    CHECK(apeb::build(s).bit_table_offset == 0);
    CHECK(apeb::build(s).first_frame_offset == 44);
    s.bits = 24;
    CHECK(le(apeb::build(s).bytes, 8, 2) == 8);   // MAC_FORMAT_FLAG_24_BIT
    s.bits = 16;
    CHECK(le(apeb::build(s).bytes, 8, 2) == 0);
    s.bits = 12;
    CHECK_THROWS(apeb::build(s));
}

TEST_CASE("ape builder: CREATE_WAV_HEADER stores no WAV header, an empty seek table needs the seek elements", "[ape-builder]") {
    apeb::Spec s;
    s.version = 3950;
    s.create_wav_header = true;
    s.header_data = apeb::wav_header(2, 44100, 16, 3000);
    const apeb::Built b = apeb::build(s);
    CHECK(le(b.bytes, 8, 2) == 32);
    CHECK(le(b.bytes, 16, 4) == 44);
    CHECK(b.header_data_offset == 32);
    CHECK(b.seek_table_offset == 32);
    CHECK(b.first_frame_offset == 32 + 12);
    apeb::Spec n;
    n.version = 3950;
    n.seek_table = false;
    CHECK_THROWS(apeb::build(n));
    n.seek_elements = true;
    const apeb::Built nb = apeb::build(n);
    CHECK(le(nb.bytes, 32, 4) == 0);
    CHECK(nb.first_frame_offset == 36);
}

TEST_CASE("ape builder: an ID3v2 tag or junk in front moves everything and not the seek table", "[ape-builder]") {
    apeb::Spec s;
    s.front = apeb::id3v2_tag(100);
    REQUIRE(s.front.size() == 110);
    CHECK(slice(s.front, 0, 10) == bytes_of({'I', 'D', '3', 3, 0, 0, 0, 0, 0, 100}));
    const apeb::Built b = apeb::build(s);
    CHECK(b.junk_length == 110);
    CHECK(b.descriptor_offset == 110);
    CHECK(slice(b.bytes, 110, 4) == text("MAC "));
    CHECK(b.first_frame_offset == 110 + 88);
    // the seek table holds the offsets without the junk (FFmpeg adds the junk length)
    CHECK(le(b.bytes, b.seek_table_offset, 4) == 88);
    CHECK(b.frame_offsets[0] == 110 + 88);
    CHECK(apeb::id3v2_tag(300).size() == 310);
    CHECK(slice(apeb::id3v2_tag(300), 6, 4) == bytes_of({0, 0, 2, 44}));   // 300 = 2 * 128 + 44, synchsafe
    // the same for the old format
    apeb::Spec o;
    o.version = 3900;
    o.front = bytes_of({1, 2, 3});
    const apeb::Built ob = apeb::build(o);
    CHECK(ob.descriptor_offset == 3);
    CHECK(slice(ob.bytes, 3, 4) == text("MAC "));
    CHECK(le(ob.bytes, ob.seek_table_offset, 4) == 44);
    CHECK(ob.first_frame_offset == 3 + 44);
}

TEST_CASE("ape builder: the APEv2 tag has a header and a footer, then the ID3v1 tag", "[ape-builder]") {
    apeb::Spec s;
    s.ape_tag = true;
    s.id3v1 = true;
    s.ape_items = {{"Title", "Hi"}};
    const apeb::Built b = apeb::build(s);
    // one item: 4 + 4 + "Title\0" 6 + "Hi" 2 = 16 bytes; the size field counts the item and the footer = 48
    CHECK(b.tag_start == b.frames_end);
    CHECK(b.ape_tag_offset == b.tag_start);
    CHECK(b.ape_tag_size == 32 + 16 + 32);
    CHECK(b.id3v1_offset == b.ape_tag_offset + 80);
    CHECK(b.bytes.size() == b.id3v1_offset + 128);
    const uint64_t t = b.ape_tag_offset;
    CHECK(slice(b.bytes, t, 8) == text("APETAGEX"));
    CHECK(le(b.bytes, t + 8, 4) == 2000);
    CHECK(le(b.bytes, t + 12, 4) == 48);
    CHECK(le(b.bytes, t + 16, 4) == 1);
    CHECK(le(b.bytes, t + 20, 4) == 0xA0000000u);
    CHECK(slice(b.bytes, t + 32, 16) == bytes_of({2, 0, 0, 0, 0, 0, 0, 0, 'T', 'i', 't', 'l', 'e', 0, 'H', 'i'}));
    CHECK(slice(b.bytes, t + 48, 8) == text("APETAGEX"));
    CHECK(le(b.bytes, t + 48 + 8, 4) == 2000);
    CHECK(le(b.bytes, t + 48 + 12, 4) == 48);
    CHECK(le(b.bytes, t + 48 + 20, 4) == 0x80000000u);
    CHECK(slice(b.bytes, b.id3v1_offset, 3) == text("TAG"));

    // APEv1: no header, no flags
    s.ape_version = 1000;
    s.id3v1 = false;
    const apeb::Built v1 = apeb::build(s);
    CHECK(v1.ape_tag_size == 16 + 32);
    CHECK(le(v1.bytes, v1.ape_tag_offset + 16 + 8, 4) == 1000);    // the footer follows the one item of 16 bytes
    CHECK(le(v1.bytes, v1.ape_tag_offset + 16 + 20, 4) == 0);
    CHECK(v1.bytes.size() == v1.ape_tag_offset + 48);
    // APEv2 without the header
    s.ape_version = 2000;
    s.ape_header = false;
    const apeb::Built nh = apeb::build(s);
    CHECK(nh.ape_tag_size == 16 + 32);
    CHECK(le(nh.bytes, nh.ape_tag_offset + 16 + 20, 4) == 0);
    // tags at the end also follow the terminating data
    s.terminating = bytes_of({1, 1, 1});
    const apeb::Built tb = apeb::build(s);
    CHECK(tb.tag_start == tb.terminating_end);
    CHECK(tb.terminating_end == tb.frames_end + 3);
}

namespace {

void write_file(const fs::path& p, const apeb::Bytes& bytes) {
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

}  // namespace

TEST_CASE("export Monkey's Audio files for the reference, ffprobe and mutagen self-check", "[.ape-builder-export]") {
    const std::string dir = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    fs::create_directories(dir);
    size_t count = 0;
    const auto put = [&](const std::string& name, const apeb::Spec& s) {
        write_file(fs::path(dir) / (name + ".ape"), apeb::build(s).bytes);
        ++count;
    };

    testsupport::apeb::for_each_example(put);
    WARN("exported " << count << " Monkey's Audio files to " << dir);
}
