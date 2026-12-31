// SPDX-License-Identifier: LGPL-2.1-or-later
// The header codec of Monkey's Audio against the digest docs/formats/monkeys-audio-sources.md: the new format (descriptor, header, seek table, header
// data) and the old format (the 32-byte header with its extras, the WAV header, the seek table, the bit table below 3.81), the derived values, and the
// limits of the sizes.  Files come from the builder (tests/support/ape_builder.hpp, itself checked against the Python reference, ffprobe and mutagen);
// every expected value is the value given to the builder or the builder's report of the layout it wrote, never a recomputation of the codec's logic.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/ape_audio.hpp"
#include "io/source.hpp"
#include "support/ape_builder.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace apeb = testsupport::apeb;
using namespace ag4;

namespace {

ApeHeader parse(const apeb::Bytes& bytes, uint64_t start, std::vector<std::string>* problems = nullptr) {
    const MemorySource src{std::span<const std::byte>(bytes)};
    return parse_ape_header(src, start, problems);
}

// The status of the Failure the parse throws; AG4_OK (0) if it does not throw.
int status_of(const apeb::Bytes& bytes, uint64_t start = 0) {
    try {
        (void)parse(bytes, start);
    } catch (const Failure& e) {
        return e.status();
    }
    return 0;
}

bool mentions(const std::vector<std::string>& problems, const std::string& text) {
    return std::any_of(problems.begin(), problems.end(), [&](const std::string& p) { return p.find(text) != std::string::npos; });
}

void put(apeb::Bytes& b, uint64_t at, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b[static_cast<size_t>(at) + static_cast<size_t>(i)] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
}

apeb::Bytes cut(const apeb::Bytes& b, uint64_t n) { return apeb::Bytes(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(n)); }

}  // namespace

TEST_CASE("ape audio: every field of a new-format file", "[ape-audio]") {
    apeb::Spec s;
    s.version = 3990;
    s.level = 4000;
    s.sample_rate = 48000;
    s.channels = 2;
    s.bits = 24;
    s.blocks_per_frame = 12345;
    s.final_frame_blocks = 777;
    s.frames = 5;
    s.frame_bytes = 1001;
    s.header_data = apeb::wav_header(2, 48000, 24, 1000);
    s.terminating = apeb::Bytes(10, std::byte{0x55});
    const apeb::Built b = apeb::build(s);
    std::vector<std::string> problems;
    const ApeHeader h = parse(b.bytes, 0, &problems);

    CHECK(problems.empty());
    CHECK(h.new_format);
    CHECK(h.version == 3990);
    CHECK(h.start == 0);
    CHECK(h.descriptor_bytes == 52);
    CHECK(h.header_bytes == 24);
    CHECK(h.compression_level == 4000);
    CHECK(h.format_flags == 0);
    CHECK(h.blocks_per_frame == 12345);
    CHECK(h.final_frame_blocks == 777);
    CHECK(h.total_frames == 5);
    CHECK(h.bits_per_sample == 24);
    CHECK(h.channels == 2);
    CHECK(h.sample_rate == 48000);
    CHECK(h.md5 == b.md5);
    CHECK(h.descriptor.offset == 0);
    CHECK(h.descriptor.length == 52);
    CHECK(h.header.offset == b.header_offset);
    CHECK(h.header.length == 24);
    CHECK(h.seek_table.offset == b.seek_table_offset);
    CHECK(h.seek_table.length == b.seek_table_bytes);
    CHECK(h.seek_table_bytes == 20);
    CHECK(h.seek_entries == 5);
    CHECK(h.header_data.offset == b.header_data_offset);
    CHECK(h.header_data.length == 44);
    CHECK(h.header_data_bytes == 44);
    CHECK(h.bit_table.length == 0);
    CHECK(h.first_frame_offset == b.first_frame_offset);
    CHECK(h.frame_data_bytes == b.frames_end - b.first_frame_offset);
    CHECK(h.frame_data_bytes == 5u * 1004u);   // every frame is rounded up to a multiple of 4
    CHECK(h.terminating_bytes == 10);
    REQUIRE(h.frames_end.has_value());
    CHECK(*h.frames_end == b.frames_end);
    REQUIRE(h.terminating_end.has_value());
    CHECK(*h.terminating_end == b.terminating_end);
    CHECK_FALSE(h.frames_past_file);
    CHECK_FALSE(h.terminating_past_file);
    CHECK_FALSE(h.peak_level.has_value());
    CHECK_FALSE(h.seek_elements.has_value());
    CHECK(h.total_blocks() == b.total_blocks);
    CHECK(h.total_blocks() == 4u * 12345u + 777u);
}

TEST_CASE("ape audio: the new format begins at version 3980", "[ape-audio]") {
    for (const uint32_t v : {3980u, 3981u, 3990u}) {
        apeb::Spec s;
        s.version = v;
        const ApeHeader h = parse(apeb::build(s).bytes, 0);
        CHECK(h.new_format);
        CHECK(h.descriptor_bytes == 52);
    }
    for (const uint32_t v : {3800u, 3900u, 3970u, 3979u}) {
        apeb::Spec s;
        s.version = v;
        const ApeHeader h = parse(apeb::build(s).bytes, 0);
        CHECK_FALSE(h.new_format);
        CHECK(h.descriptor_bytes == 0);
        CHECK_FALSE(h.frames_end.has_value());
        CHECK_FALSE(h.terminating_end.has_value());
    }
}

TEST_CASE("ape audio: descriptor and header with extra bytes", "[ape-audio]") {
    apeb::Spec s;
    s.descriptor_extra = 12;
    s.header_extra = 6;
    s.header_data = apeb::wav_header(2, 44100, 16, 100);
    const apeb::Built b = apeb::build(s);
    const ApeHeader h = parse(b.bytes, 0);
    CHECK(h.descriptor_bytes == 64);
    CHECK(h.header_bytes == 30);
    CHECK(h.header.offset == b.header_offset);
    CHECK(h.header.offset == 64);
    CHECK(h.seek_table.offset == b.seek_table_offset);
    CHECK(h.header_data.offset == b.header_data_offset);
    CHECK(h.first_frame_offset == b.first_frame_offset);
    CHECK(*h.frames_end == b.frames_end);
    CHECK(h.total_frames == 3);
    CHECK(h.sample_rate == 44100);   // the fixed header fields are read at the right place despite the extra bytes
    CHECK(h.md5 == b.md5);
}

TEST_CASE("ape audio: the format flags of a new-format file are kept and reported", "[ape-audio]") {
    apeb::Spec s;
    s.format_flags = apeb::kFlagCrc | apeb::kFlagHasPeakLevel;
    std::vector<std::string> problems;
    const ApeHeader h = parse(apeb::build(s).bytes, 0, &problems);
    CHECK(h.format_flags == 6);
    CHECK(h.bits_per_sample == 16);   // the stored bits, not derived from the flags
    CHECK(mentions(problems, "obsolete format flags"));
    CHECK_FALSE(h.peak_level.has_value());
}

TEST_CASE("ape audio: junk in front of the magic moves every offset", "[ape-audio]") {
    for (const uint32_t version : {3990u, 3950u, 3800u}) {
        apeb::Spec s;
        s.version = version;
        s.front = apeb::id3v2_tag(500);
        s.header_data = apeb::wav_header(2, 44100, 16, 100);
        const apeb::Built b = apeb::build(s);
        REQUIRE(b.junk_length == 510);
        const ApeHeader h = parse(b.bytes, b.junk_length);
        CHECK(h.start == 510);
        CHECK(h.header.offset == b.header_offset);
        CHECK(h.seek_table.offset == b.seek_table_offset);
        CHECK(h.header_data.offset == b.header_data_offset);
        CHECK(h.first_frame_offset == b.first_frame_offset);
        CHECK(h.total_blocks() == b.total_blocks);
        if (version >= 3980) {
            CHECK(h.descriptor.offset == 510);
            CHECK(*h.frames_end == b.frames_end);
            CHECK(*h.terminating_end == b.terminating_end);
        }
        // the magic is not at 0
        CHECK(status_of(b.bytes, 0) == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("ape audio: every field of an old-format file", "[ape-audio]") {
    apeb::Spec s;
    s.version = 3970;
    s.level = 3000;
    s.sample_rate = 22050;
    s.channels = 1;
    s.bits = 8;
    s.final_frame_blocks = 4321;
    s.frames = 4;
    s.header_data = apeb::wav_header(1, 22050, 8, 100);
    s.terminating = apeb::Bytes(7, std::byte{1});
    const apeb::Built b = apeb::build(s);
    std::vector<std::string> problems;
    const ApeHeader h = parse(b.bytes, 0, &problems);

    CHECK(problems.empty());
    CHECK_FALSE(h.new_format);
    CHECK(h.version == 3970);
    CHECK(h.compression_level == 3000);
    CHECK(h.format_flags == apeb::kFlag8Bit);
    CHECK(h.channels == 1);
    CHECK(h.sample_rate == 22050);
    CHECK(h.bits_per_sample == 8);
    CHECK(h.total_frames == 4);
    CHECK(h.final_frame_blocks == 4321);
    CHECK(h.blocks_per_frame == b.blocks_per_frame);
    CHECK(h.blocks_per_frame == 73728u * 4u);   // the version is 3950 or later
    CHECK(h.terminating_bytes == 7);
    CHECK(h.header_bytes == 32);
    CHECK(h.header.offset == 0);
    CHECK(h.header.length == 32);
    CHECK(h.header_data.offset == b.header_data_offset);
    CHECK(h.header_data.offset == 32);
    CHECK(h.header_data.length == s.header_data.size());
    CHECK(h.seek_table.offset == b.seek_table_offset);
    CHECK(h.seek_table.length == b.seek_table_bytes);
    CHECK(h.seek_entries == 4);
    CHECK(h.bit_table.length == 0);
    CHECK(h.first_frame_offset == b.first_frame_offset);
    CHECK_FALSE(h.peak_level.has_value());
    CHECK_FALSE(h.seek_elements.has_value());
    CHECK(h.total_blocks() == b.total_blocks);
    CHECK(h.total_blocks() == 3u * 294912u + 4321u);
    // the old header has no frame data size
    CHECK(h.frame_data_bytes == 0);
    CHECK_FALSE(h.frames_end.has_value());
    CHECK_FALSE(h.terminating_end.has_value());
    CHECK_FALSE(h.frames_past_file);
    CHECK_FALSE(h.terminating_past_file);
}

TEST_CASE("ape audio: the blocks per frame of the old format come from the version and the level", "[ape-audio]") {
    struct Row {
        uint32_t version;
        uint32_t level;
        uint32_t expected;
    };
    // the digest: 73728 x 4 from 3950; 73728 from 3900, and from 3800 with a level of 4000 or more; else 9216
    const Row rows[] = {
        {3800, 2000, 9216},   {3800, 3000, 9216},   {3800, 3999, 9216},   {3800, 4000, 73728},  {3800, 5000, 73728}, {3809, 1000, 9216},
        {3890, 2000, 9216},   {3890, 3999, 9216},   {3890, 4000, 73728},  {3890, 5000, 73728},  {3899, 3000, 9216},  {3899, 4000, 73728},
        {3900, 1000, 73728},  {3900, 2000, 73728},  {3949, 2000, 73728},  {3949, 5000, 73728},  {3950, 1000, 294912}, {3950, 5000, 294912},
        {3970, 2000, 294912}, {3970, 4000, 294912},
    };
    for (const Row& r : rows) {
        CAPTURE(r.version, r.level);
        apeb::Spec s;
        s.version = r.version;
        s.level = r.level;
        s.frames = 2;
        s.final_frame_blocks = 5;
        const apeb::Built b = apeb::build(s);
        const ApeHeader h = parse(b.bytes, 0);
        CHECK(h.blocks_per_frame == r.expected);
        CHECK(h.total_blocks() == uint64_t{r.expected} + 5u);
    }
}

TEST_CASE("ape audio: the bits per sample of the old format come from the flags", "[ape-audio]") {
    for (const uint32_t bits : {8u, 16u, 24u}) {
        apeb::Spec s;
        s.version = 3900;
        s.bits = bits;
        std::vector<std::string> problems;
        const ApeHeader h = parse(apeb::build(s).bytes, 0, &problems);
        CHECK(h.bits_per_sample == bits);
        CHECK(problems.empty());
    }
    // both flags: 8 bits win, reported
    apeb::Spec s;
    s.version = 3900;
    s.bits = 8;
    s.format_flags = apeb::kFlag24Bit;
    std::vector<std::string> problems;
    const ApeHeader h = parse(apeb::build(s).bytes, 0, &problems);
    CHECK(h.bits_per_sample == 8);
    CHECK(mentions(problems, "both"));
}

TEST_CASE("ape audio: peak level, seek elements and CREATE_WAV_HEADER of the old format", "[ape-audio]") {
    apeb::Spec s;
    s.version = 3900;
    s.peak_level = true;
    s.seek_elements = true;
    s.header_data = apeb::wav_header(2, 44100, 16, 100);
    apeb::Built b = apeb::build(s);
    ApeHeader h = parse(b.bytes, 0);
    CHECK(h.format_flags == (apeb::kFlagHasPeakLevel | apeb::kFlagHasSeekElements));
    REQUIRE(h.peak_level.has_value());
    CHECK(*h.peak_level == 0x1234ABCDu);   // the value the builder writes
    REQUIRE(h.seek_elements.has_value());
    CHECK(*h.seek_elements == 3);
    CHECK(h.header_bytes == 40);
    CHECK(h.header.length == 40);
    CHECK(h.header_data.offset == 40);
    CHECK(h.header_data.offset == b.header_data_offset);
    CHECK(h.seek_table.offset == b.seek_table_offset);
    CHECK(h.first_frame_offset == b.first_frame_offset);

    // only the peak level
    s.seek_elements = false;
    b = apeb::build(s);
    h = parse(b.bytes, 0);
    CHECK(h.peak_level.has_value());
    CHECK_FALSE(h.seek_elements.has_value());
    CHECK(h.header_bytes == 36);
    CHECK(h.seek_entries == 3);   // without the seek elements flag: one entry per frame
    CHECK(h.first_frame_offset == b.first_frame_offset);

    // only the seek elements, and no seek table at all
    s.peak_level = false;
    s.seek_elements = true;
    s.seek_table = false;
    b = apeb::build(s);
    h = parse(b.bytes, 0);
    REQUIRE(h.seek_elements.has_value());
    CHECK(*h.seek_elements == 0);
    CHECK(h.seek_entries == 0);
    CHECK(h.seek_table.length == 0);
    CHECK(h.header_bytes == 36);
    CHECK(h.first_frame_offset == b.first_frame_offset);

    // CREATE_WAV_HEADER: the WAV header is not stored whatever the header field says (the builder writes 44)
    apeb::Spec w;
    w.version = 3900;
    w.create_wav_header = true;
    b = apeb::build(w);
    h = parse(b.bytes, 0);
    CHECK((h.format_flags & apeb::kFlagCreateWavHeader) != 0);
    CHECK(h.header_data_bytes == 0);
    CHECK(h.header_data.length == 0);
    CHECK(h.seek_table.offset == 32);
    CHECK(h.first_frame_offset == b.first_frame_offset);
}

TEST_CASE("ape audio: the bit table exists below version 3810 only", "[ape-audio]") {
    for (const uint32_t v : {3800u, 3809u, 3810u, 3811u}) {
        CAPTURE(v);
        apeb::Spec s;
        s.version = v;
        s.frames = 6;
        s.header_data = apeb::wav_header(2, 44100, 16, 100);
        const apeb::Built b = apeb::build(s);
        const ApeHeader h = parse(b.bytes, 0);
        if (v < 3810) {
            REQUIRE(b.bit_table_offset != 0);
            CHECK(h.bit_table.offset == b.bit_table_offset);
            CHECK(h.bit_table.length == 6);
            CHECK(h.first_frame_offset == b.bit_table_offset + 6);
        } else {
            CHECK(b.bit_table_offset == 0);
            CHECK(h.bit_table.length == 0);
            CHECK(h.first_frame_offset == h.seek_table.offset + h.seek_table.length);
        }
        CHECK(h.first_frame_offset == b.first_frame_offset);
    }
}

TEST_CASE("ape audio: zero frames is no audio and a warning", "[ape-audio]") {
    for (const uint32_t v : {3990u, 3900u}) {
        apeb::Spec s;
        s.version = v;
        s.frames = 0;
        s.final_frame_blocks = 999;
        std::vector<std::string> problems;
        const ApeHeader h = parse(apeb::build(s).bytes, 0, &problems);
        CHECK(h.total_frames == 0);
        CHECK(h.total_blocks() == 0);
        CHECK(mentions(problems, "no frames"));
        CHECK(h.seek_entries == 0);
    }
}

TEST_CASE("ape audio: a seek table with fewer entries than frames, zero channels and zero rate are warnings", "[ape-audio]") {
    apeb::Spec s;
    s.frames = 5;
    s.channels = 0;
    s.sample_rate = 0;
    apeb::Built b = apeb::build(s);
    put(b.bytes, b.header_offset + 12, 9, 4);   // nTotalFrames: 9 frames, 5 seek entries
    std::vector<std::string> problems;
    const ApeHeader h = parse(b.bytes, 0, &problems);
    CHECK(h.total_frames == 9);
    CHECK(h.seek_entries == 5);
    CHECK(mentions(problems, "seek table has 5 entries for 9 frames"));
    CHECK(mentions(problems, "channels is zero"));
    CHECK(mentions(problems, "sample rate is zero"));
    CHECK(h.total_blocks() == 8u * 73728u + 1000u);   // still computed

    apeb::Spec ok;
    std::vector<std::string> none;
    (void)parse(apeb::build(ok).bytes, 0, &none);
    CHECK(none.empty());
}

TEST_CASE("ape audio: each truncation point of a new-format file", "[ape-audio]") {
    apeb::Spec s;
    s.front = apeb::id3v2_tag(20);
    s.descriptor_extra = 4;
    s.header_extra = 4;
    s.header_data = apeb::wav_header(2, 44100, 16, 100);
    const apeb::Built b = apeb::build(s);
    const uint64_t header_end = b.header_offset + 28;   // the descriptor (56) and the header (28) end here
    REQUIRE(header_end == b.junk_length + 56 + 28);
    for (uint64_t n = b.junk_length; n < b.first_frame_offset; ++n) {
        CAPTURE(n);
        // inside the magic, the descriptor and the header: Truncated; inside the seek table and the header data (in front of the audio): cut at the end
        // of the file and reported (deviation 2, owner 2026-10-17)
        const int expected = n < header_end ? AG4_TRUNCATED : 0;
        CHECK(status_of(cut(b.bytes, n), b.junk_length) == expected);
        if (n < header_end) continue;
        std::vector<std::string> problems;
        const ApeHeader h = parse(cut(b.bytes, n), b.junk_length, &problems);
        const bool in_seek_table = n < b.header_data_offset;
        CHECK(mentions(problems, in_seek_table ? "the seek table of 12 bytes at offset " + std::to_string(b.seek_table_offset) + " runs past the end of the file"
                                               : "the header data of 44 bytes at offset " + std::to_string(b.header_data_offset) + " run past the end of the file"));
        REQUIRE(h.cut_at.has_value());
        CHECK(*h.cut_at == (in_seek_table ? b.seek_table_offset : b.header_data_offset));
        CHECK(h.seek_table.offset == b.seek_table_offset);
        CHECK(h.seek_table.end() == std::min(n, b.header_data_offset));
        CHECK(h.header_data.end() == n);
        CHECK(h.first_frame_offset == n);
        CHECK(h.seek_table_bytes == 12);   // the stored values are kept
        CHECK(h.header_data_bytes == 44);
        CHECK(h.total_blocks() == b.total_blocks);
    }
    // cut where the audio would start: the header parses, the frames are past the file, nothing in front of them is cut
    const ApeHeader h = parse(cut(b.bytes, b.first_frame_offset), b.junk_length);
    CHECK(h.frames_past_file);
    CHECK(h.terminating_past_file);
    CHECK_FALSE(h.cut_at.has_value());
    // the whole file is fine
    CHECK(status_of(b.bytes, b.junk_length) == 0);
    CHECK_FALSE(parse(b.bytes, b.junk_length).cut_at.has_value());
}

TEST_CASE("ape audio: each truncation point of an old-format file", "[ape-audio]") {
    for (const uint32_t version : {3900u, 3800u}) {
        apeb::Spec s;
        s.version = version;
        s.peak_level = true;
        s.seek_elements = true;
        s.header_data = apeb::wav_header(2, 44100, 16, 100);
        const apeb::Built b = apeb::build(s);
        const uint64_t extras_end = 40;
        for (uint64_t n = 0; n < b.first_frame_offset; ++n) {
            CAPTURE(version, n);
            // the WAV header, the seek table and the bit table are cut at the end of the file and reported (deviation 2)
            const int expected = n < extras_end ? AG4_TRUNCATED : 0;
            CHECK(status_of(cut(b.bytes, n)) == expected);
            if (n < extras_end) continue;
            std::vector<std::string> problems;
            const ApeHeader h = parse(cut(b.bytes, n), 0, &problems);
            const uint64_t first_cut = n < b.seek_table_offset ? b.header_data_offset : (n < b.seek_table_offset + 12 ? b.seek_table_offset : b.bit_table_offset);
            REQUIRE(h.cut_at.has_value());
            CHECK(*h.cut_at == first_cut);
            CHECK(mentions(problems, "past the end of the file"));
            CHECK(h.first_frame_offset == n);
            CHECK(h.header_data.end() == std::min(n, b.seek_table_offset));
            CHECK(h.seek_table.end() == std::min(n, b.seek_table_offset + 12));
            CHECK(h.bit_table.end() == (version < 3810 ? n : h.seek_table.end()));
            CHECK(h.seek_entries == h.seek_table.length / 4);   // the entries that are in the file
            CHECK(h.total_blocks() == b.total_blocks);
        }
        CHECK(status_of(cut(b.bytes, b.first_frame_offset)) == 0);
        CHECK_FALSE(parse(cut(b.bytes, b.first_frame_offset), 0).cut_at.has_value());
    }
}

TEST_CASE("ape audio: versions outside 3800 to 3990 and a wrong magic are unsupported", "[ape-audio]") {
    apeb::Spec s;
    const apeb::Built b = apeb::build(s);
    for (const uint32_t v : {0u, 3000u, 3799u, 3991u, 4000u, 65535u}) {
        CAPTURE(v);
        apeb::Bytes bytes = b.bytes;
        put(bytes, 4, v, 2);
        CHECK(status_of(bytes) == AG4_UNSUPPORTED_FORMAT);
    }
    // the same for the old format
    apeb::Spec o;
    o.version = 3900;
    const apeb::Built ob = apeb::build(o);
    for (const uint32_t v : {3799u, 3991u}) {
        apeb::Bytes bytes = ob.bytes;
        put(bytes, 4, v, 2);
        CHECK(status_of(bytes) == AG4_UNSUPPORTED_FORMAT);
    }
    // the boundaries themselves are read
    for (const uint32_t v : {3800u, 3990u}) {
        apeb::Spec e;
        e.version = v;
        CHECK(status_of(apeb::build(e).bytes) == 0);
    }
    for (const char* magic : {"MAD ", "MAC\0", "mac ", "APE "}) {
        apeb::Bytes bytes = b.bytes;
        for (size_t i = 0; i < 4; ++i) bytes[i] = static_cast<std::byte>(magic[i]);
        CHECK(status_of(bytes) == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("ape audio: descriptor and header sizes below the fixed structures are invalid", "[ape-audio]") {
    apeb::Spec s;
    s.header_data = apeb::wav_header(2, 44100, 16, 100);
    const apeb::Built b = apeb::build(s);
    for (const uint32_t v : {0u, 51u}) {
        apeb::Bytes bytes = b.bytes;
        put(bytes, 8, v, 4);
        CHECK(status_of(bytes) == AG4_INVALID_STRUCTURE);
    }
    for (const uint32_t v : {0u, 23u}) {
        apeb::Bytes bytes = b.bytes;
        put(bytes, 12, v, 4);
        CHECK(status_of(bytes) == AG4_INVALID_STRUCTURE);
    }
    // 52 and 24 are the minimum and fine
    apeb::Bytes bytes = b.bytes;
    put(bytes, 8, 52, 4);
    put(bytes, 12, 24, 4);
    CHECK(status_of(bytes) == 0);
    // sizes that put the header past the end of the file: Truncated
    bytes = b.bytes;
    put(bytes, 8, 0xFFFFFFFFu, 4);
    CHECK(status_of(bytes) == AG4_TRUNCATED);
    bytes = b.bytes;
    put(bytes, 12, 0xFFFFFFFFu, 4);
    CHECK(status_of(bytes) == AG4_TRUNCATED);
}

TEST_CASE("ape audio: a seek table, header data or bit table that run past the file are cut there and reported (deviation 2)", "[ape-audio]") {
    apeb::Spec s;
    s.header_data = apeb::wav_header(2, 44100, 16, 100);
    const apeb::Built b = apeb::build(s);
    const uint64_t size = b.bytes.size();
    // nSeekTableBytes: the values of the corpus (0x7FFFFFFC, 0xFFFFFFFC) and 0xFFFFFFFF
    for (const uint32_t v : {0x7FFFFFFCu, 0xFFFFFFFCu, 0xFFFFFFFFu}) {
        CAPTURE(v);
        apeb::Bytes bytes = b.bytes;
        put(bytes, 16, v, 4);
        std::vector<std::string> problems;
        const ApeHeader h = parse(bytes, 0, &problems);
        CHECK(mentions(problems, "the seek table of " + std::to_string(v) + " bytes at offset " + std::to_string(b.seek_table_offset) +
                                     " runs past the end of the file: cut at " + std::to_string(size)));
        CHECK(mentions(problems, "the header data of 44 bytes at offset " + std::to_string(size) + " run past the end of the file"));
        CHECK(h.seek_table_bytes == v);   // as stored
        CHECK(h.seek_table.offset == b.seek_table_offset);
        CHECK(h.seek_table.end() == size);
        CHECK(h.seek_entries == (size - b.seek_table_offset) / 4);
        CHECK(h.header_data.offset == size);
        CHECK(h.header_data.length == 0);
        CHECK(h.first_frame_offset == size);
        REQUIRE(h.cut_at.has_value());
        CHECK(*h.cut_at == b.seek_table_offset);
        CHECK(h.frames_past_file);
        // the values of the header are read
        CHECK(h.sample_rate == 44100);
        CHECK(h.total_blocks() == b.total_blocks);
    }
    // nHeaderDataBytes 0xFFFFFFFF
    apeb::Bytes bytes = b.bytes;
    put(bytes, 20, 0xFFFFFFFFu, 4);
    std::vector<std::string> problems;
    ApeHeader h = parse(bytes, 0, &problems);
    CHECK(mentions(problems, "the header data of 4294967295 bytes at offset " + std::to_string(b.header_data_offset) + " run past the end of the file"));
    CHECK(h.header_data_bytes == 0xFFFFFFFFu);
    CHECK(h.seek_table.end() == b.header_data_offset);
    CHECK(h.header_data.offset == b.header_data_offset);
    CHECK(h.header_data.end() == size);
    REQUIRE(h.cut_at.has_value());
    CHECK(*h.cut_at == b.header_data_offset);
    // exactly up to the end of the file is inside it
    bytes = b.bytes;
    put(bytes, 20, size - b.header_data_offset, 4);
    problems.clear();
    h = parse(bytes, 0, &problems);
    CHECK(h.first_frame_offset == size);
    CHECK_FALSE(h.cut_at.has_value());
    CHECK_FALSE(mentions(problems, "header data of"));
    // one byte more is not
    put(bytes, 20, size - b.header_data_offset + 1, 4);
    h = parse(bytes, 0);
    REQUIRE(h.cut_at.has_value());
    CHECK(h.first_frame_offset == size);

    // the old format: the seek element count (the corpus: 65536, 0xFFFFFFFF) and the WAV header length
    apeb::Spec o;
    o.version = 3800;
    o.seek_elements = true;
    const apeb::Built ob = apeb::build(o);
    const uint64_t osize = ob.bytes.size();
    for (const uint32_t v : {65536u, 0xFFFFFFFFu}) {
        CAPTURE(v);
        apeb::Bytes ob_bytes = ob.bytes;
        put(ob_bytes, 32, v, 4);
        problems.clear();
        h = parse(ob_bytes, 0, &problems);
        CHECK(mentions(problems, "the seek table of " + std::to_string(uint64_t{v} * 4) + " bytes at offset " + std::to_string(ob.seek_table_offset) + " runs past"));
        CHECK(mentions(problems, "the bit table of 3 bytes at offset " + std::to_string(osize) + " runs past"));
        CHECK(*h.seek_elements == v);
        CHECK(h.seek_table_bytes == uint64_t{v} * 4);
        CHECK(h.seek_table.end() == osize);
        CHECK(h.bit_table.offset == osize);
        CHECK(h.bit_table.length == 0);
        CHECK(h.first_frame_offset == osize);
        CHECK(*h.cut_at == ob.seek_table_offset);
    }
    apeb::Bytes ob_bytes = ob.bytes;
    put(ob_bytes, 16, 0xFFFFFFFFu, 4);   // the WAV header length
    problems.clear();
    h = parse(ob_bytes, 0, &problems);
    CHECK(mentions(problems, "the header data of 4294967295 bytes at offset 36 run past"));
    CHECK(h.header_data.end() == osize);
    CHECK(*h.cut_at == 36);
    // without the seek element flag the frame count gives the seek table (the corpus: 1000 and 0xFFFFFFFF frames)
    apeb::Spec n;
    n.version = 3970;
    const apeb::Built nb = apeb::build(n);
    for (const uint32_t frames : {1000u, 0xFFFFFFFFu}) {
        CAPTURE(frames);
        apeb::Bytes nb_bytes = nb.bytes;
        put(nb_bytes, 24, frames, 4);
        problems.clear();
        h = parse(nb_bytes, 0, &problems);
        CHECK(h.total_frames == frames);
        CHECK(h.seek_table.offset == nb.seek_table_offset);
        CHECK(h.seek_table.end() == nb_bytes.size());
        CHECK(h.first_frame_offset == nb_bytes.size());
        CHECK(mentions(problems, "the seek table of " + std::to_string(uint64_t{frames} * 4) + " bytes"));
        CHECK(h.total_blocks() == uint64_t{frames - 1} * 294912u + 1000u);
    }
    // the bit table (3800): a frame count that the file cannot hold, with the seek table absent
    apeb::Spec t;
    t.version = 3800;
    t.seek_elements = true;
    t.seek_table = false;
    t.frames = 0;
    apeb::Built tb = apeb::build(t);
    put(tb.bytes, 24, 0xFFFFFFFFu, 4);   // nTotalFrames: the bit table is one byte per frame
    problems.clear();
    h = parse(tb.bytes, 0, &problems);
    CHECK(mentions(problems, "the bit table of 4294967295 bytes at offset 36 runs past the end of the file"));
    CHECK(h.bit_table.offset == 36);
    CHECK(h.bit_table.end() == tb.bytes.size());
    CHECK(*h.cut_at == 36);
    // the bit table ends exactly at the end of the file: fine
    apeb::Spec e;
    e.version = 3800;
    e.seek_elements = true;
    e.seek_table = false;
    e.frames = 0;
    apeb::Built eb = apeb::build(e);
    eb.bytes.insert(eb.bytes.end(), 5, std::byte{0});
    put(eb.bytes, 24, 5, 4);
    CHECK_FALSE(parse(eb.bytes, 0).cut_at.has_value());
    put(eb.bytes, 24, 6, 4);
    h = parse(eb.bytes, 0);
    REQUIRE(h.cut_at.has_value());
    CHECK(h.bit_table.length == 5);
}

TEST_CASE("ape audio: frame data and terminating data past the file are recorded, not thrown", "[ape-audio]") {
    apeb::Spec s;
    s.terminating = apeb::Bytes(10, std::byte{9});
    const apeb::Built b = apeb::build(s);
    const uint64_t frame_bytes = b.frames_end - b.first_frame_offset;

    // frame data one byte too long
    apeb::Bytes bytes = b.bytes;
    put(bytes, 24, frame_bytes + 1, 4);
    std::vector<std::string> problems;
    ApeHeader h = parse(bytes, 0, &problems);
    CHECK(h.frames_past_file == false);   // the frames end one byte into the terminating data, still inside the file
    CHECK(*h.frames_end == b.frames_end + 1);
    CHECK(*h.terminating_end == b.terminating_end + 1);
    CHECK(h.terminating_past_file);
    CHECK(mentions(problems, "terminating data run past"));

    // frame data past the end of the file
    bytes = b.bytes;
    put(bytes, 24, b.bytes.size() - b.first_frame_offset + 1, 4);
    problems.clear();
    h = parse(bytes, 0, &problems);
    CHECK(h.frames_past_file);
    CHECK(h.terminating_past_file);
    CHECK(*h.frames_end == b.bytes.size() + 1);
    CHECK(mentions(problems, "frame data run past"));

    // terminating data one byte too long
    bytes = b.bytes;
    put(bytes, 32, 11, 4);
    h = parse(bytes, 0);
    CHECK_FALSE(h.frames_past_file);
    CHECK(h.terminating_past_file);
    CHECK(*h.terminating_end == b.terminating_end + 1);
    CHECK(h.terminating_bytes == 11);

    // a file with nothing after the audio: the exact end is not past the file
    apeb::Spec n;
    const apeb::Built nb = apeb::build(n);
    h = parse(nb.bytes, 0);
    CHECK_FALSE(h.frames_past_file);
    CHECK_FALSE(h.terminating_past_file);
    CHECK(*h.terminating_end == nb.bytes.size());
}

TEST_CASE("ape audio: the frame data size is low | high << 32, and sums that overflow 64 bits are recorded", "[ape-audio]") {
    apeb::Spec s;
    const apeb::Built b = apeb::build(s);

    // the high word
    apeb::Bytes bytes = b.bytes;
    put(bytes, 24, 5, 4);
    put(bytes, 28, 1, 4);
    ApeHeader h = parse(bytes, 0);
    CHECK(h.frame_data_bytes == (uint64_t{1} << 32) + 5u);
    REQUIRE(h.frames_end.has_value());
    CHECK(*h.frames_end == b.first_frame_offset + (uint64_t{1} << 32) + 5u);
    CHECK(h.frames_past_file);

    // 32-bit-sized values (a high word of zero and a low word with the top bit set) are not sign-extended
    bytes = b.bytes;
    put(bytes, 24, 0x80000000u, 4);
    put(bytes, 28, 0, 4);
    h = parse(bytes, 0);
    CHECK(h.frame_data_bytes == 0x80000000u);

    // the maximum: first_frame_offset + 2^64 - 1 overflows
    bytes = b.bytes;
    put(bytes, 24, 0xFFFFFFFFu, 4);
    put(bytes, 28, 0xFFFFFFFFu, 4);
    std::vector<std::string> problems;
    h = parse(bytes, 0, &problems);
    CHECK(h.frame_data_bytes == std::numeric_limits<uint64_t>::max());
    CHECK_FALSE(h.frames_end.has_value());
    CHECK_FALSE(h.terminating_end.has_value());
    CHECK(h.frames_past_file);
    CHECK(h.terminating_past_file);
    CHECK(mentions(problems, "frame data run past"));

    // the frames end exactly at 2^64 - 1, the terminating data do not fit on top
    apeb::Spec t;
    t.terminating = apeb::Bytes(10, std::byte{9});
    const apeb::Built tb = apeb::build(t);
    bytes = tb.bytes;
    const uint64_t rest = std::numeric_limits<uint64_t>::max() - tb.first_frame_offset;
    put(bytes, 24, rest & 0xFFFFFFFFu, 4);
    put(bytes, 28, rest >> 32, 4);
    h = parse(bytes, 0);
    REQUIRE(h.frames_end.has_value());
    CHECK(*h.frames_end == std::numeric_limits<uint64_t>::max());
    CHECK_FALSE(h.terminating_end.has_value());
    CHECK(h.frames_past_file);
    CHECK(h.terminating_past_file);
}

TEST_CASE("ape audio: the block count of a header with extreme counts does not overflow", "[ape-audio]") {
    apeb::Spec s;
    s.frames = 2;
    apeb::Built b = apeb::build(s);
    put(b.bytes, b.header_offset + 4, 0xFFFFFFFFu, 4);    // nBlocksPerFrame
    put(b.bytes, b.header_offset + 8, 0xFFFFFFFFu, 4);    // nFinalFrameBlocks
    const ApeHeader h = parse(b.bytes, 0);
    CHECK(h.total_blocks() == 0xFFFFFFFFull + 0xFFFFFFFFull);
    // the frame count is not trusted for anything but the arithmetic: the seek table is shorter than it
    put(b.bytes, b.header_offset + 12, 0xFFFFFFFFu, 4);
    std::vector<std::string> problems;
    const ApeHeader big = parse(b.bytes, 0, &problems);
    CHECK(big.total_blocks() == 0xFFFFFFFEull * 0xFFFFFFFFull + 0xFFFFFFFFull);
    CHECK(mentions(problems, "seek table has 2 entries"));
}

TEST_CASE("ape audio: the blocks of the final frame must lie in 1 to the blocks per frame (deviation 4)", "[ape-audio]") {
    struct Row {
        uint32_t blocks_per_frame;
        uint32_t final_frame_blocks;
        uint32_t frames;
        bool valid;
    };
    const Row rows[] = {
        {73728, 1000, 3, true},  {1000, 1000, 3, true},          {1000, 1, 3, true},      {0xFFFFFFFFu, 0xFFFFFFFFu, 2, true},
        {0, 1000, 3, false},     {73728, 0, 3, false},           {1000, 1001, 3, false},  {1, 2, 3, false},
        {0, 0, 0, true},         {73728, 0xFFFFFFFFu, 0, true},   // no frames: no audio, nothing to count (the warning is "no frames")
    };
    for (const Row& r : rows) {
        CAPTURE(r.blocks_per_frame, r.final_frame_blocks, r.frames);
        apeb::Spec s;
        s.blocks_per_frame = r.blocks_per_frame;
        s.final_frame_blocks = r.final_frame_blocks;
        s.frames = r.frames;
        CHECK(parse(apeb::build(s).bytes, 0).frame_blocks_valid() == r.valid);
    }
    // the old format, whose blocks per frame come from the version (294912 from 3950)
    for (const uint32_t final_blocks : {0u, 294913u}) {
        apeb::Spec o;
        o.version = 3970;
        o.final_frame_blocks = final_blocks;
        CHECK_FALSE(parse(apeb::build(o).bytes, 0).frame_blocks_valid());
    }
    apeb::Spec o;
    o.version = 3970;
    o.final_frame_blocks = 294912;
    CHECK(parse(apeb::build(o).bytes, 0).frame_blocks_valid());
}

TEST_CASE("ape audio: a source that is not a Monkey's Audio file", "[ape-audio]") {
    CHECK(status_of(apeb::Bytes{}) == AG4_TRUNCATED);
    CHECK(status_of(apeb::Bytes(3, std::byte{'M'})) == AG4_TRUNCATED);
    apeb::Bytes five;
    for (const char c : {'M', 'A', 'C', ' ', '\x5e'}) five.push_back(static_cast<std::byte>(c));
    CHECK(status_of(five) == AG4_TRUNCATED);   // the magic is there, the version is cut
    CHECK(status_of(apeb::Bytes(100, std::byte{0})) == AG4_UNSUPPORTED_FORMAT);
    // a start behind the end of the source
    apeb::Spec s;
    CHECK(status_of(apeb::build(s).bytes, 1000000) == AG4_TRUNCATED);
}
