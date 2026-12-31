// SPDX-License-Identifier: LGPL-2.1-or-later
// The Monkey's Audio reader on files of the builder (tests/support/ape_builder.hpp, written from docs/formats/monkeys-audio-sources.md and checked against
// tools/check/ape_audio_reference.py, ffprobe and mutagen).  Every expected value comes from the parameters the builder was given, from the builder's report
// of the layout it wrote or from the digest, never from the reader.  Every model is checked for a consistent layout that covers every byte, consistent
// tags and valid ranges.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "digest/hashes.hpp"
#include "formats/ape_audio_reader.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"
#include "support/ape_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "tags/fields.hpp"

#include <ag4/ag4.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace apeb = testsupport::apeb;
namespace ib = id3v2_builder;
using ag4::ChannelMode;
using ag4::Codec;
using ag4::Container;
using ag4::FileModel;
using ag4::LayoutNode;
using ag4::Severity;
using ag4::TagType;
using ag4::Understanding;

namespace {

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
}

FileModel read(const apeb::Bytes& b, const ag4::ReaderOptions& o = {}) {
    const ag4::MemorySource s{std::span<const std::byte>(b)};
    FileModel m = ag4::read_ape_audio(s, o);
    check_model(m, b.size());
    return m;
}

int status_of(const apeb::Bytes& b, const ag4::ReaderOptions& o = {}) {
    try {
        read(b, o);
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return 0;
}

bool has(const FileModel& m, Severity s, std::string_view text) {
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == s && d.text.find(text) != std::string::npos) return true;
    return false;
}

size_t count(const FileModel& m, Severity s) {
    size_t n = 0;
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == s) ++n;
    return n;
}

std::vector<std::string> names(const LayoutNode& n) {
    std::vector<std::string> r;
    for (const LayoutNode& c : n.children) r.push_back(c.name);
    return r;
}

const LayoutNode* child(const LayoutNode& n, std::string_view name) {
    for (const LayoutNode& c : n.children)
        if (c.name == name) return &c;
    return nullptr;
}

// The range of a top-level layout node; {0, 0} if there is none (a failed CHECK).
ag4::ByteRange range_of(const FileModel& m, std::string_view name) {
    const LayoutNode* n = child(m.layout, name);
    CHECK(n != nullptr);
    return n ? n->range : ag4::ByteRange{0, 0};
}

std::vector<std::string> field(const FileModel& m, ag4::Field f) { return ag4::field_values(m, f); }

void put(apeb::Bytes& b, uint64_t at, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b[static_cast<size_t>(at) + static_cast<size_t>(i)] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
}

apeb::Bytes cat(apeb::Bytes a, const apeb::Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

apeb::Bytes slice(const apeb::Bytes& b, uint64_t from, uint64_t to) {
    return apeb::Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to));
}

// The audio range of concept 8, as the builder wrote it: from "MAC " to the tags at the end.
void check_range(const FileModel& m, const apeb::Built& b) {
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.exact);
    CHECK(!m.audio_ranges.in_sample_order);
    CHECK(m.audio_ranges.ranges[0].offset == b.descriptor_offset);
    CHECK(m.audio_ranges.ranges[0].end() == b.tag_start);
    CHECK(m.audio_ranges.limit == b.tag_start);
}

const apeb::Bytes kId3 = ib::tag_bytes(3, 0, cat(ib::frame("TIT2", ib::b({0, 'F', 'r', 'o', 'n', 't'}), 0, 3), ib::frame("TPE1", ib::b({0, 'I', 'D', '3'}), 0, 3)));

// ag4_open through custom I/O over the bytes
struct Opened {
    testsupport::MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    ag4_status status = AG4_OK;
    explicit Opened(const apeb::Bytes& data, const char* extension = "ape") {
        stream.data = data;
        io = testsupport::memory_io(stream, extension);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        status = ag4_open(nullptr, &o, &file, nullptr);
    }
    ~Opened() { ag4_close(file); }
    Opened(const Opened&) = delete;
    Opened& operator=(const Opened&) = delete;
};

std::vector<uint8_t> md5_digest(const ag4_file* f) {
    std::vector<uint8_t> out(16, 0);
    int32_t scheme = 0;
    REQUIRE(ag4_audio_digest(f, AG4_DIGEST_MD5, nullptr, out.data(), 16, &scheme, nullptr) == AG4_OK);
    return out;
}

std::vector<uint8_t> md5_of(const apeb::Bytes& data) {
    const auto h = ag4::make_hasher(ag4::DigestAlgorithm::Md5);
    h->update(data);
    std::vector<uint8_t> r;
    for (const std::byte x : h->finish()) r.push_back(static_cast<uint8_t>(x));
    return r;
}

}  // namespace

TEST_CASE("ape audio reader: every property of a new-format file", "[ape-audio-reader]") {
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
    const apeb::Built b = apeb::build(s);
    const FileModel m = read(b.bytes);

    CHECK(m.format.container == Container::MonkeysAudio);
    CHECK(m.format.codec == Codec::Ape);
    CHECK(m.format.raw_codec_id == 0);
    CHECK(m.format.version == 3990);
    CHECK(m.format.profile == 4000);   // the compression level as stored: extra high
    CHECK(m.format.confidence == 100);
    const ag4::AudioProperties& a = m.audio;
    CHECK(a.sample_rate == 48000);
    CHECK(a.channels == 2);
    CHECK(a.mode == ChannelMode::Stereo);
    CHECK(a.bits_per_sample == 24);
    CHECK(a.samples == 4 * 12345 + 777);   // (frames - 1) * blocks per frame + final frame blocks (Decision 2)
    CHECK(a.samples == b.total_blocks);
    CHECK(!a.samples_exact);
    CHECK(a.vbr);
    CHECK(a.encoder_delay == 0);
    CHECK(a.encoder_padding == 0);
    // the average bit rate over the frame data: 5 frames of 1004 bytes (rounded up to 4)
    const uint64_t frame_bytes = b.frames_end - b.first_frame_offset;
    CHECK(frame_bytes == 5 * 1004);
    CHECK(a.bitrate_average == frame_bytes * 8 * 48000 / (4 * 12345 + 777));
    CHECK(a.bitrate_nominal == a.bitrate_average);
    check_range(m, b);
    CHECK(m.audio_ranges.ranges[0].offset == 0);
    CHECK(m.audio_ranges.ranges[0].length == b.bytes.size());
    // the layout: every part at the builder's offsets
    CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table", "frames"});
    CHECK(range_of(m, "descriptor").offset == 0);
    CHECK(range_of(m, "descriptor").length == 52);
    CHECK(range_of(m, "header").offset == b.header_offset);
    CHECK(range_of(m, "header").length == 24);
    CHECK(range_of(m, "seek table").offset == b.seek_table_offset);
    CHECK(range_of(m, "seek table").length == 20);
    CHECK(range_of(m, "frames").offset == b.first_frame_offset);
    CHECK(range_of(m, "frames").end() == b.frames_end);
    CHECK(m.diagnostics.entries().empty());
    CHECK(m.tags.empty());
}

TEST_CASE("ape audio reader: header data, terminating data and the extra bytes of descriptor and header", "[ape-audio-reader]") {
    apeb::Spec s;
    s.header_data = apeb::wav_header(2, 44100, 16, 3000);
    s.terminating = apeb::Bytes(37, std::byte{0x5A});
    s.descriptor_extra = 16;
    s.header_extra = 8;
    const apeb::Built b = apeb::build(s);
    const FileModel m = read(b.bytes);
    CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table", "header data", "frames", "terminating data"});
    CHECK(range_of(m, "descriptor").length == 68);
    CHECK(range_of(m, "header").offset == b.header_offset);
    CHECK(range_of(m, "header").length == 32);
    CHECK(range_of(m, "header data").offset == b.header_data_offset);
    CHECK(range_of(m, "header data").length == 44);
    CHECK(range_of(m, "frames").offset == b.first_frame_offset);
    CHECK(range_of(m, "frames").end() == b.frames_end);
    CHECK(range_of(m, "terminating data").offset == b.frames_end);
    CHECK(range_of(m, "terminating data").end() == b.terminating_end);
    check_range(m, b);
    // the bit rate counts the frame data only (not the header data or the terminating data)
    CHECK(m.audio.bitrate_average == (b.frames_end - b.first_frame_offset) * 8 * 44100 / b.total_blocks);
    CHECK(m.diagnostics.entries().empty());
}

TEST_CASE("ape audio reader: the compression levels and the version are the profile and the version", "[ape-audio-reader]") {
    for (const uint32_t level : {1000u, 2000u, 3000u, 4000u, 5000u}) {
        apeb::Spec s;
        s.level = level;
        s.version = 3980;
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(m.format.profile == level);
        CHECK(m.format.version == 3980);
    }
    apeb::Spec s;
    s.version = 3970;
    s.level = 5000;
    const FileModel m = read(apeb::build(s).bytes);
    CHECK(m.format.profile == 5000);
    CHECK(m.format.version == 3970);
}

TEST_CASE("ape audio reader: the old format", "[ape-audio-reader]") {
    SECTION("3.97 with peak level, seek elements and the WAV header") {
        apeb::Spec s;
        s.version = 3970;
        s.peak_level = true;
        s.seek_elements = true;
        s.header_data = apeb::wav_header(2, 44100, 16, 3000);
        s.final_frame_blocks = 5000;
        s.frames = 4;
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(m.format.container == Container::MonkeysAudio);
        CHECK(m.format.codec == Codec::Ape);
        CHECK(m.format.version == 3970);
        CHECK(m.audio.bits_per_sample == 16);
        CHECK(m.audio.samples == 3ull * 73728 * 4 + 5000);   // blocks per frame 73728 x 4 from 3.95 (digest)
        CHECK(!m.audio.samples_exact);
        CHECK(names(m.layout) == std::vector<std::string>{"header", "header data", "seek table", "frames"});
        CHECK(range_of(m, "header").offset == 0);
        CHECK(range_of(m, "header").length == 40);   // 32 + peak level + seek element count
        CHECK(range_of(m, "header data").offset == b.header_data_offset);
        CHECK(range_of(m, "header data").length == 44);
        CHECK(range_of(m, "seek table").offset == b.seek_table_offset);
        CHECK(range_of(m, "seek table").length == 16);
        CHECK(range_of(m, "frames").offset == b.first_frame_offset);
        CHECK(range_of(m, "frames").end() == b.frames_end);
        check_range(m, b);
        // the old header has no frame data size: the bit rate is the audio range over the duration
        CHECK(m.audio.bitrate_average == b.bytes.size() * 8 * 44100 / m.audio.samples);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("3.80: the bit table and 9216 blocks per frame") {
        apeb::Spec s;
        s.version = 3800;
        s.level = 2000;
        s.frames = 3;
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout) == std::vector<std::string>{"header", "seek table", "bit table", "frames"});
        CHECK(range_of(m, "bit table").offset == b.bit_table_offset);
        CHECK(range_of(m, "bit table").length == 3);
        CHECK(range_of(m, "frames").offset == b.first_frame_offset);
        CHECK(m.audio.samples == 2ull * 9216 + 1000);
        check_range(m, b);
    }
    SECTION("the bits per sample from the flags") {
        apeb::Spec s;
        s.version = 3970;
        s.bits = 8;
        CHECK(read(apeb::build(s).bytes).audio.bits_per_sample == 8);
        s.bits = 24;
        CHECK(read(apeb::build(s).bytes).audio.bits_per_sample == 24);
    }
    SECTION("CREATE_WAV_HEADER and no seek table") {
        apeb::Spec s;
        s.version = 3970;
        s.create_wav_header = true;
        s.seek_table = false;
        s.seek_elements = true;
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout) == std::vector<std::string>{"header", "frames"});
        CHECK(range_of(m, "header").length == 36);
        CHECK(range_of(m, "frames").offset == b.first_frame_offset);
        check_range(m, b);
        CHECK(has(m, Severity::Warning, "the seek table has 0 entries for 3 frames"));
    }
}

TEST_CASE("ape audio reader: the terminating bytes of the old format are the end of the region", "[ape-audio-reader]") {
    apeb::Spec s;
    s.version = 3970;
    s.channels = 1;
    s.terminating = apeb::Bytes(9, std::byte{0x33});
    SECTION("without tags") {
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout) == std::vector<std::string>{"header", "seek table", "frames", "terminating data"});
        CHECK(range_of(m, "frames").end() == b.frames_end);
        CHECK(range_of(m, "terminating data").offset == b.frames_end);
        CHECK(range_of(m, "terminating data").length == 9);
        check_range(m, b);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("in front of the tags at the end") {
        s.ape_tag = true;
        s.id3v1 = true;
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout) == std::vector<std::string>{"header", "seek table", "frames", "terminating data", "ape", "id3v1"});
        CHECK(range_of(m, "terminating data").offset == b.frames_end);
        CHECK(range_of(m, "terminating data").end() == b.tag_start);
        check_range(m, b);
    }
    SECTION("more terminating bytes than the region has: a warning, the region is frames") {
        apeb::Bytes f = apeb::build(s).bytes;
        const apeb::Built b = apeb::build(s);
        const uint64_t room = b.terminating_end - b.first_frame_offset;
        put(f, 20, room + 1, 4);   // nTerminatingBytes of APE_HEADER_OLD
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"header", "seek table", "frames"});
        CHECK(range_of(m, "frames").end() == f.size());
        CHECK(has(m, Severity::Warning, "counts " + std::to_string(room + 1) + " terminating bytes, " + std::to_string(room) + " bytes follow"));
        put(f, 20, room, 4);   // exactly the region: no frames, no warning
        const FileModel n = read(f);
        CHECK(names(n.layout) == std::vector<std::string>{"header", "seek table", "terminating data"});
        CHECK(count(n, Severity::Warning) == 0);
    }
}

TEST_CASE("ape audio reader: the audio range is everything between the tags at the start and at the end (concept 8)", "[ape-audio-reader]") {
    for (const uint32_t version : {3990u, 3970u}) {
        CAPTURE(version);
        apeb::Spec s;
        s.version = version;
        s.terminating = apeb::Bytes(6, std::byte{0x22});
        s.header_data = apeb::wav_header(2, 44100, 16, 3000);
        SECTION("no tags") {
            const apeb::Built b = apeb::build(s);
            const FileModel m = read(b.bytes);
            check_range(m, b);
            CHECK(m.tags.empty());
            CHECK(count(m, Severity::Warning) == 0);
        }
        SECTION("an ID3v2 tag in front") {
            s.front = kId3;
            const apeb::Built b = apeb::build(s);
            const FileModel m = read(b.bytes);
            check_range(m, b);
            CHECK(m.audio_ranges.ranges[0].offset == kId3.size());
            REQUIRE(m.tags.size() == 1);
            CHECK(m.tags[0].type == TagType::Id3v2_3);
            CHECK(m.tags[0].position == ag4::TagPosition::Start);
            CHECK(m.tags[0].range.length == kId3.size());
            CHECK(names(m.layout).front() == "id3v2");
            CHECK(count(m, Severity::Warning) == 0);
        }
        SECTION("APEv2 and ID3v1 behind") {
            s.ape_tag = true;
            s.id3v1 = true;
            const apeb::Built b = apeb::build(s);
            const FileModel m = read(b.bytes);
            check_range(m, b);
            CHECK(m.audio_ranges.ranges[0].offset == 0);
            REQUIRE(m.tags.size() == 2);
            CHECK(m.tags[0].type == TagType::Ape2);
            CHECK(m.tags[0].position == ag4::TagPosition::End);
            CHECK(m.tags[0].range.offset == b.ape_tag_offset);
            CHECK(m.tags[0].range.length == b.ape_tag_size);
            CHECK(m.tags[1].type == TagType::Id3v1);
            CHECK(m.tags[1].range.offset == b.id3v1_offset);
            const std::vector<std::string> n = names(m.layout);
            CHECK(std::vector<std::string>(n.end() - 2, n.end()) == std::vector<std::string>{"ape", "id3v1"});
            CHECK(count(m, Severity::Warning) == 0);
        }
        SECTION("all of them, and APEv1") {
            s.front = kId3;
            s.ape_tag = true;
            s.id3v1 = true;
            s.ape_version = 1000;
            const apeb::Built b = apeb::build(s);
            const FileModel m = read(b.bytes);
            check_range(m, b);
            CHECK(m.audio_ranges.ranges[0].offset == kId3.size());
            REQUIRE(m.tags.size() == 3);
            CHECK(m.tags[1].type == TagType::Ape1);
            CHECK(count(m, Severity::Warning) == 0);
        }
    }
}

TEST_CASE("ape audio reader: the layout accounts for every byte, in order, without overlaps", "[ape-audio-reader]") {
    for (const uint32_t version : {3990u, 3980u, 3970u, 3950u, 3900u, 3810u, 3800u}) {
        CAPTURE(version);
        apeb::Spec s;
        s.version = version;
        s.front = kId3;
        s.header_data = apeb::wav_header(2, 44100, 16, 3000);
        s.terminating = apeb::Bytes(5, std::byte{0x44});
        s.peak_level = true;
        s.seek_elements = true;
        s.ape_tag = true;
        s.id3v1 = true;
        const FileModel m = read(apeb::build(s).bytes);   // read() checks the layout
        uint64_t p = 0;
        for (const LayoutNode& c : m.layout.children) {
            CHECK(c.range.offset == p);
            CHECK(c.range.length > 0);
            p = c.range.end();
        }
    }
}

TEST_CASE("ape audio reader: junk in front of MAC is found by a bounded scan and reported", "[ape-audio-reader]") {
    apeb::Spec s;
    SECTION("junk without a tag") {
        s.front = apeb::Bytes(100, std::byte{0x00});
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout) == std::vector<std::string>{"junk", "descriptor", "header", "seek table", "frames"});
        CHECK(range_of(m, "junk").offset == 0);
        CHECK(range_of(m, "junk").length == 100);
        CHECK(child(m.layout, "junk")->state == Understanding::Opaque);
        CHECK(has(m, Severity::Warning, "100 bytes in front of \"MAC \" are no tag"));
        check_range(m, b);   // the junk is not audio
        CHECK(m.audio_ranges.ranges[0].offset == 100);
        CHECK(m.audio.samples == b.total_blocks);
    }
    SECTION("an ID3v2 tag, then junk") {
        s.front = cat(kId3, apeb::Bytes(7, std::byte{0x01}));
        s.version = 3970;
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout) == std::vector<std::string>{"id3v2", "junk", "header", "seek table", "frames"});
        CHECK(range_of(m, "junk").offset == kId3.size());
        CHECK(range_of(m, "junk").length == 7);
        CHECK(has(m, Severity::Warning, "7 bytes in front of"));
        check_range(m, b);
        CHECK(m.tags.size() == 1);
    }
    SECTION("the bound is limits.max_scan_without_structure bytes of junk") {
        ag4::ReaderOptions o;
        o.limits.max_scan_without_structure = 100;
        s.front = apeb::Bytes(100, std::byte{0x00});
        CHECK(status_of(apeb::build(s).bytes, o) == 0);
        s.front = apeb::Bytes(101, std::byte{0x00});
        CHECK(status_of(apeb::build(s).bytes, o) == AG4_UNSUPPORTED_FORMAT);
        o.limits.max_scan_without_structure = 101;
        CHECK(status_of(apeb::build(s).bytes, o) == 0);
    }
    SECTION("the bound counts from the end of the tags at the start") {
        ag4::ReaderOptions o;
        o.limits.max_scan_without_structure = 10;
        s.front = cat(kId3, apeb::Bytes(10, std::byte{0x00}));
        CHECK(status_of(apeb::build(s).bytes, o) == 0);
    }
    SECTION("junk across the pieces of the scan (64 KiB)") {
        for (const size_t n : {65533u, 65534u, 65535u, 65536u, 65537u, 131072u}) {
            CAPTURE(n);
            s.front = apeb::Bytes(n, std::byte{0x00});
            const apeb::Built b = apeb::build(s);
            const FileModel m = read(b.bytes);
            check_range(m, b);
            CHECK(range_of(m, "junk").length == n);
        }
    }
    SECTION("a false magic in the junk (a version outside 3800..3990 behind it) is skipped (deviation 3)") {
        for (const uint32_t version : {0u, 3799u, 3991u, 4000u, 0xFFFFu}) {
            CAPTURE(version);
            s.front = cat(apeb::Bytes{std::byte{'x'}, std::byte{'M'}, std::byte{'A'}, std::byte{'C'}, std::byte{' '}, static_cast<std::byte>(version & 0xFF),
                                      static_cast<std::byte>(version >> 8)},
                          apeb::Bytes(60, std::byte{0x01}));
            const apeb::Built b = apeb::build(s);
            const FileModel m = read(b.bytes);
            CHECK(range_of(m, "junk").length == s.front.size());
            CHECK(has(m, Severity::Warning, std::to_string(s.front.size()) + " bytes in front of \"MAC \" are no tag"));
            check_range(m, b);
            CHECK(m.audio.samples == b.total_blocks);
        }
        // a false magic alone: nothing is found
        CHECK(status_of(cat(apeb::Bytes{std::byte{'x'}, std::byte{'M'}, std::byte{'A'}, std::byte{'C'}, std::byte{' '}, std::byte{0xA0}, std::byte{0x0F}},
                            apeb::Bytes(100, std::byte{0}))) == AG4_UNSUPPORTED_FORMAT);
        // a magic directly behind the tags at the start is taken whatever its version (Decision 1: UnsupportedFormat), even with a real one behind it
        s.front = cat(apeb::Bytes{std::byte{'M'}, std::byte{'A'}, std::byte{'C'}, std::byte{' '}, std::byte{0xA0}, std::byte{0x0F}}, apeb::Bytes(60, std::byte{0x01}));
        CHECK(status_of(apeb::build(s).bytes) == AG4_UNSUPPORTED_FORMAT);
    }
    SECTION("no MAC at all, and a file shorter than the magic") {
        CHECK(status_of(apeb::Bytes(5000, std::byte{0x00})) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(apeb::Bytes{std::byte{'M'}, std::byte{'A'}, std::byte{'C'}}) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(apeb::Bytes{}) == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("ape audio reader: versions outside 3.80 to 3.99 are UnsupportedFormat, also from ag4_open", "[ape-audio-reader]") {
    for (const uint32_t version : {3799u, 3991u, 4000u, 3000u}) {
        CAPTURE(version);
        apeb::Spec s;
        s.version = version;
        const apeb::Bytes f = apeb::build(s).bytes;
        CHECK(status_of(f) == AG4_UNSUPPORTED_FORMAT);
        const Opened o(f);
        CHECK(o.status == AG4_UNSUPPORTED_FORMAT);
        CHECK(o.file == nullptr);
    }
    for (const uint32_t version : {3800u, 3990u}) {
        apeb::Spec s;
        s.version = version;
        const Opened o(apeb::build(s).bytes);
        CHECK(o.status == AG4_OK);
    }
}

TEST_CASE("ape audio reader: zero frames is no audio, with a warning", "[ape-audio-reader]") {
    for (const uint32_t version : {3990u, 3970u}) {
        CAPTURE(version);
        apeb::Spec s;
        s.version = version;
        s.frames = 0;
        s.final_frame_blocks = 0;
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(m.audio.samples == 0);
        CHECK(m.audio.bitrate_average == 0);
        CHECK(m.audio.bitrate_nominal == 0);
        CHECK(has(m, Severity::Warning, "no frames"));
        CHECK(child(m.layout, "frames") == nullptr);
        check_range(m, b);   // the header is still the range of concept 8
    }
}

TEST_CASE("ape audio reader: findings of the header codec become diagnostics", "[ape-audio-reader]") {
    SECTION("obsolete format flags in a new-format file are an information") {
        apeb::Spec s;
        s.format_flags = 2;   // CRC
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(has(m, Severity::Info, "obsolete format flags (2)"));
        CHECK(count(m, Severity::Warning) == 0);
        CHECK(count(m, Severity::Info) == 1);
    }
    SECTION("zero channels and a zero sample rate are warnings") {
        apeb::Spec s;
        s.channels = 0;
        s.sample_rate = 0;
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(has(m, Severity::Warning, "the number of channels is zero"));
        CHECK(has(m, Severity::Warning, "the sample rate is zero"));
        CHECK(m.audio.channels == 0);
        CHECK(m.audio.mode == ChannelMode::Unknown);
        CHECK(m.audio.bitrate_average == 0);
    }
    SECTION("more than 255 channels") {
        apeb::Spec s;
        s.channels = 256;
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(has(m, Severity::Warning, "256 channels, more than 255"));
        CHECK(m.audio.channels == 0);
    }
    SECTION("mono and multichannel") {
        apeb::Spec s;
        s.channels = 1;
        CHECK(read(apeb::build(s).bytes).audio.mode == ChannelMode::Mono);
        s.channels = 6;
        CHECK(read(apeb::build(s).bytes).audio.mode == ChannelMode::Multichannel);
    }
    SECTION("a file cut inside the parts in front of the frames is read with a warning (deviation 2); inside the header it is Truncated") {
        apeb::Spec s;
        s.header_data = apeb::wav_header(2, 44100, 16, 3000);
        const apeb::Built b = apeb::build(s);
        const apeb::Bytes f = slice(b.bytes, 0, b.header_data_offset + 10);
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table", "header data"});
        CHECK(range_of(m, "header data").offset == b.header_data_offset);
        CHECK(range_of(m, "header data").length == 10);
        CHECK(has(m, Severity::Warning, "the header data of 44 bytes at offset " + std::to_string(b.header_data_offset) + " run past the end of the file"));
        CHECK(m.audio.samples == b.total_blocks);
        CHECK(m.audio_ranges.ranges[0].end() == f.size());
        CHECK(status_of(slice(b.bytes, 0, 40)) == AG4_TRUNCATED);
    }
}

TEST_CASE("ape audio reader: a seek table, header data or bit table past the file are cut to the region with a warning (deviation 2)", "[ape-audio-reader]") {
    SECTION("new format: nSeekTableBytes 0xFFFFFFFC, the tags behind are found") {
        apeb::Spec s;
        s.ape_tag = true;
        s.id3v1 = true;
        const apeb::Built b = apeb::build(s);
        apeb::Bytes f = b.bytes;
        put(f, 16, 0xFFFFFFFCu, 4);
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table", "ape", "id3v1"});
        CHECK(range_of(m, "seek table").offset == b.seek_table_offset);
        CHECK(range_of(m, "seek table").end() == b.tag_start);   // cut at the region, not at the file
        CHECK(has(m, Severity::Warning, "the seek table of 4294967292 bytes at offset " + std::to_string(b.seek_table_offset) + " runs past the end of the file"));
        check_range(m, b);   // concept 8: from "MAC " to the tags at the end
        REQUIRE(m.tags.size() == 2);
        CHECK(m.tags[0].type == TagType::Ape2);
        CHECK(m.tags[1].type == TagType::Id3v1);
        // the properties come from the header; the frames have no bytes, so there is no bit rate
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.channels == 2);
        CHECK(m.audio.samples == b.total_blocks);
        CHECK(m.audio.bitrate_average == 0);
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Synthetic"});
        const Opened o(f);
        CHECK(o.status == AG4_OK);
    }
    SECTION("new format: nHeaderDataBytes 0xFFFFFFFF") {
        apeb::Spec s;
        s.header_data = apeb::wav_header(2, 44100, 16, 3000);
        const apeb::Built b = apeb::build(s);
        apeb::Bytes f = b.bytes;
        put(f, 20, 0xFFFFFFFFu, 4);
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table", "header data"});
        CHECK(range_of(m, "seek table").end() == b.header_data_offset);
        CHECK(range_of(m, "header data").offset == b.header_data_offset);
        CHECK(range_of(m, "header data").end() == f.size());
        CHECK(has(m, Severity::Warning, "the header data of 4294967295 bytes at offset " + std::to_string(b.header_data_offset) + " run past"));
        check_range(m, b);
        CHECK(m.audio.samples == b.total_blocks);
    }
    SECTION("old format: a seek element count of 0xFFFFFFFF in front of an APE tag") {
        apeb::Spec s;
        s.version = 3970;
        s.seek_elements = true;
        s.ape_tag = true;
        s.terminating = apeb::Bytes(9, std::byte{0x33});
        const apeb::Built b = apeb::build(s);
        apeb::Bytes f = b.bytes;
        put(f, 32, 0xFFFFFFFFu, 4);
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"header", "seek table", "ape"});
        CHECK(range_of(m, "seek table").offset == b.seek_table_offset);
        CHECK(range_of(m, "seek table").end() == b.tag_start);
        CHECK(has(m, Severity::Warning, "the seek table of 17179869180 bytes at offset " + std::to_string(b.seek_table_offset) + " runs past"));
        // the frames start at the cut, which is the region's end: the terminating bytes do not fit behind it
        CHECK(has(m, Severity::Warning, "counts 9 terminating bytes, 0 bytes follow"));
        check_range(m, b);
        CHECK(m.audio.samples == b.total_blocks);
        CHECK(m.tags.size() == 1);
    }
    SECTION("old format 3.80 without the seek element flag and a frame count of 0xFFFFFFFF: the seek table and the bit table") {
        apeb::Spec s;
        s.version = 3800;
        const apeb::Built b = apeb::build(s);
        apeb::Bytes f = b.bytes;
        put(f, 24, 0xFFFFFFFFu, 4);
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"header", "seek table"});
        CHECK(range_of(m, "seek table").end() == f.size());
        CHECK(has(m, Severity::Warning, "the seek table of 17179869180 bytes"));
        CHECK(has(m, Severity::Warning, "the bit table of 4294967295 bytes at offset " + std::to_string(f.size()) + " runs past"));
        check_range(m, b);
        CHECK(m.audio.samples == 0xFFFFFFFEull * 9216 + 1000);
        const Opened o(f);
        CHECK(o.status == AG4_OK);
    }
    SECTION("a file cut inside the seek table") {
        apeb::Spec s;
        const apeb::Built b = apeb::build(s);
        const apeb::Bytes f = slice(b.bytes, 0, b.seek_table_offset + 6);
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table"});
        CHECK(range_of(m, "seek table").length == 6);
        CHECK(has(m, Severity::Warning, "the seek table of 12 bytes"));
        CHECK(has(m, Severity::Warning, "the seek table has 1 entries for 3 frames"));
        CHECK(m.audio_ranges.ranges[0].end() == f.size());
    }
}

TEST_CASE("ape audio reader: a block count the header cannot hold or a sample rate past 2^31 - 1 make the duration unknown (deviation 4)", "[ape-audio-reader]") {
    const auto unknown = [](const FileModel& m) {
        CHECK(m.audio.samples == 0);
        CHECK(m.audio.bitrate_average == 0);
        CHECK(m.audio.bitrate_nominal == 0);
        CHECK(has(m, Severity::Warning, "the duration is unknown"));
    };
    SECTION("blocks per frame 0, final frame blocks 0 or above the blocks per frame") {
        struct Row {
            uint32_t blocks_per_frame;
            uint32_t final_frame_blocks;
        };
        for (const Row r : {Row{0, 1000}, Row{73728, 0}, Row{1000, 1001}, Row{1, 0xFFFFFFFFu}}) {
            CAPTURE(r.blocks_per_frame, r.final_frame_blocks);
            apeb::Spec s;
            s.blocks_per_frame = r.blocks_per_frame;
            s.final_frame_blocks = r.final_frame_blocks;
            const FileModel m = read(apeb::build(s).bytes);
            unknown(m);
            CHECK(has(m, Severity::Warning, "blocks per frame " + std::to_string(r.blocks_per_frame) + ", final frame blocks " + std::to_string(r.final_frame_blocks)));
            CHECK(m.audio.sample_rate == 44100);   // the other values stay
            CHECK(m.audio.channels == 2);
        }
        // the limits themselves are counted
        for (const Row r : {Row{1000, 1000}, Row{1000, 1}}) {
            apeb::Spec s;
            s.blocks_per_frame = r.blocks_per_frame;
            s.final_frame_blocks = r.final_frame_blocks;
            const FileModel m = read(apeb::build(s).bytes);
            CHECK(m.audio.samples == 2u * 1000u + r.final_frame_blocks);
            CHECK(m.diagnostics.entries().empty());
        }
        // no frames: no audio, the warning is "no frames" only
        apeb::Spec z;
        z.frames = 0;
        z.blocks_per_frame = 0;
        z.final_frame_blocks = 0;
        const FileModel m = read(apeb::build(z).bytes);
        CHECK(count(m, Severity::Warning) == 1);
        CHECK(has(m, Severity::Warning, "no frames"));
    }
    SECTION("the old format: final frame blocks 0 or above the derived blocks per frame") {
        for (const uint32_t final_blocks : {0u, 294913u}) {
            apeb::Spec s;
            s.version = 3970;
            s.final_frame_blocks = final_blocks;
            unknown(read(apeb::build(s).bytes));
        }
        apeb::Spec s;
        s.version = 3970;
        s.final_frame_blocks = 294912;
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(m.audio.samples == 3u * 294912u);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("a sample rate above 2^31 - 1, which the C ABI cannot carry") {
        for (const uint32_t rate : {0x80000000u, 0xFFFFFFFFu}) {
            CAPTURE(rate);
            apeb::Spec s;
            s.sample_rate = rate;
            const FileModel m = read(apeb::build(s).bytes);
            unknown(m);
            CHECK(has(m, Severity::Warning, "the sample rate " + std::to_string(rate) + " is above 2147483647"));
            CHECK(m.audio.sample_rate == rate);   // the model keeps the stored value
        }
        apeb::Spec s;
        s.sample_rate = 0x7FFFFFFFu;
        const apeb::Built b = apeb::build(s);
        const FileModel m = read(b.bytes);
        CHECK(m.audio.samples == b.total_blocks);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("bits per sample other than 8, 16, 24 and 32 are a warning, the value is kept") {
        for (const uint32_t bits : {0u, 1u, 12u, 20u, 64u}) {
            CAPTURE(bits);
            apeb::Spec s;
            s.bits = bits;
            const apeb::Built b = apeb::build(s);
            const FileModel m = read(b.bytes);
            CHECK(m.audio.bits_per_sample == bits);
            CHECK(has(m, Severity::Warning, std::to_string(bits) + " bits per sample"));
            CHECK(m.audio.samples == b.total_blocks);   // the duration does not depend on it
        }
        for (const uint32_t bits : {8u, 16u, 24u, 32u}) {
            apeb::Spec s;
            s.bits = bits;
            const FileModel m = read(apeb::build(s).bytes);
            CHECK(m.audio.bits_per_sample == bits);
            CHECK(m.diagnostics.entries().empty());
        }
    }
}

TEST_CASE("ape audio reader: junk in front through ag4_open, with the extensions ape and apl only (deviation 3)", "[ape-audio-reader]") {
    apeb::Spec s;
    s.front = apeb::Bytes(1000, std::byte{0x5A});
    s.ape_tag = true;
    const apeb::Built b = apeb::build(s);
    for (const char* ext : {"ape", "APL", ".Ape"}) {
        CAPTURE(ext);
        const Opened o(b.bytes, ext);
        REQUIRE(o.status == AG4_OK);
        ag4_identity id{};
        id.struct_size = sizeof id;
        REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_MONKEYS_AUDIO);
        ag4_audio_properties p{};
        p.struct_size = sizeof p;
        REQUIRE(ag4_get_audio_properties(o.file, &p, nullptr) == AG4_OK);
        CHECK(p.audio_start == 1000);
        CHECK(p.audio_end == static_cast<int64_t>(b.tag_start));
        CHECK(p.samples == static_cast<int64_t>(b.total_blocks));
    }
    for (const char* ext : {"mp3", "wav", ""}) {
        CAPTURE(ext);
        const Opened o(b.bytes, ext);
        CHECK(o.status == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("ape audio reader: the descriptor sizes are a cross-check, sizes past the region are clamped", "[ape-audio-reader]") {
    apeb::Spec s;
    s.terminating = apeb::Bytes(20, std::byte{0x66});
    const apeb::Built b = apeb::build(s);
    SECTION("frames past the end of the file") {
        const apeb::Bytes f = slice(b.bytes, 0, b.frames_end - 100);
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table", "frames"});
        CHECK(range_of(m, "frames").end() == f.size());
        CHECK(has(m, Severity::Warning, "the frame data run past the end of the file"));
        CHECK(has(m, Severity::Warning, "the descriptor sizes end at " + std::to_string(b.terminating_end) + ", the tags at the end (or the end of the file) start at " +
                                            std::to_string(f.size()) + ": the frame data are cut there"));
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].end() == f.size());
        // the bit rate counts the frame data in the file
        CHECK(m.audio.bitrate_average == (f.size() - b.first_frame_offset) * 8 * 44100 / b.total_blocks);
    }
    SECTION("frames past the end of the file in front of a tag: cut at the tag") {
        apeb::Spec t = s;
        t.ape_tag = true;
        const apeb::Built tb = apeb::build(t);
        apeb::Bytes f = slice(tb.bytes, 0, tb.frames_end - 100);
        const apeb::Bytes tag = slice(tb.bytes, tb.ape_tag_offset, tb.bytes.size());
        f = cat(f, tag);
        const FileModel m = read(f);
        CHECK(range_of(m, "frames").end() == tb.frames_end - 100);
        CHECK(names(m.layout).back() == "ape");
        CHECK(has(m, Severity::Warning, "the frame data are cut there"));
        CHECK(m.audio_ranges.ranges[0].end() == tb.frames_end - 100);
    }
    SECTION("the high word of the frame data size") {
        apeb::Spec t = s;
        t.frame_bytes_high_field = 1;
        const apeb::Built tb = apeb::build(t);
        const FileModel m = read(tb.bytes);
        CHECK(range_of(m, "frames").end() == tb.bytes.size());
        CHECK(child(m.layout, "terminating data") == nullptr);
        CHECK(has(m, Severity::Warning, "the frame data are cut there"));
        check_range(m, tb);
    }
    SECTION("terminating data past the end of the file") {
        const apeb::Bytes f = slice(b.bytes, 0, b.frames_end + 5);
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table", "frames", "terminating data"});
        CHECK(range_of(m, "terminating data").offset == b.frames_end);
        CHECK(range_of(m, "terminating data").length == 5);
        CHECK(has(m, Severity::Warning, "the terminating data run past the end of the file"));
        CHECK(has(m, Severity::Warning, ": the terminating data are cut there"));
    }
    SECTION("bytes behind the descriptor sizes that are no tag") {
        const apeb::Bytes f = cat(b.bytes, apeb::Bytes(30, std::byte{0x77}));
        const FileModel m = read(f);
        CHECK(names(m.layout) == std::vector<std::string>{"descriptor", "header", "seek table", "frames", "terminating data", "unaccounted data"});
        CHECK(range_of(m, "unaccounted data").offset == b.terminating_end);
        CHECK(range_of(m, "unaccounted data").length == 30);
        CHECK(child(m.layout, "unaccounted data")->state == Understanding::Opaque);
        CHECK(has(m, Severity::Warning, "the descriptor sizes end at " + std::to_string(b.terminating_end) + ", the tags at the end (or the end of the file) start at " +
                                            std::to_string(f.size()) + ": the bytes between them are not accounted for"));
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].end() == f.size());   // concept 8: up to the tags at the end
        CHECK(count(m, Severity::Warning) == 1);
    }
}

TEST_CASE("ape audio reader: the general fields come from the APE tag first, then ID3v2, ID3v1, Lyrics3", "[ape-audio-reader]") {
    apeb::Spec s;
    s.ape_tag = true;
    SECTION("the APEv2 tag") {
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Synthetic"});
        CHECK(field(m, ag4::Field::Artist) == std::vector<std::string>{"Builder"});
    }
    SECTION("APE before ID3v2 and ID3v1") {
        s.front = kId3;
        s.id3v1 = true;
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Synthetic"});
        CHECK(field(m, ag4::Field::Artist) == std::vector<std::string>{"Builder"});
    }
    SECTION("a field the APE tag lacks comes from ID3v2") {
        s.front = kId3;
        s.id3v1 = true;
        s.ape_items = {{"Album", "Only Album"}};
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Front"});
        CHECK(field(m, ag4::Field::Artist) == std::vector<std::string>{"ID3"});
        CHECK(field(m, ag4::Field::Album) == std::vector<std::string>{"Only Album"});
    }
    SECTION("ID3v2 before ID3v1") {
        s.ape_tag = false;
        s.front = kId3;
        s.id3v1 = true;
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Front"});
    }
    SECTION("ID3v1 alone") {
        s.ape_tag = false;
        s.id3v1 = true;
        const FileModel m = read(apeb::build(s).bytes);
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Synthetic ID3v1"});
    }
}

TEST_CASE("ape audio reader: the limits", "[ape-audio-reader]") {
    apeb::Spec s;
    s.front = kId3;
    s.ape_tag = true;
    s.id3v1 = true;
    const apeb::Bytes f = apeb::build(s).bytes;
    ag4::ReaderOptions o;
    o.limits.max_tags_per_file = 2;   // ID3v2, APE, ID3v1
    CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
    o.limits.max_tags_per_file = 3;
    CHECK(status_of(f, o) == 0);
    o = ag4::ReaderOptions{};
    o.limits.max_memory_per_handle = 256;
    CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("ape audio reader: a source that is a BlockCache of the caller is used as it is", "[ape-audio-reader]") {
    const apeb::Bytes f = apeb::build(apeb::Spec{}).bytes;
    const ag4::MemorySource s{std::span<const std::byte>(f)};
    ag4::ReaderOptions o;
    o.source_is_cached = true;
    CHECK(ag4::read_ape_audio(s, o).audio.sample_rate == 44100);
}

TEST_CASE("ape audio reader: through ag4_open, and the digest does not change with the tags", "[ape-audio-reader]") {
    apeb::Spec s;
    s.header_data = apeb::wav_header(2, 44100, 16, 3000);
    s.terminating = apeb::Bytes(8, std::byte{0x12});
    const apeb::Built plain = apeb::build(s);
    s.front = kId3;
    s.ape_tag = true;
    s.id3v1 = true;
    const apeb::Built tagged = apeb::build(s);

    const Opened a(plain.bytes);
    const Opened b(tagged.bytes);
    REQUIRE(a.status == AG4_OK);
    REQUIRE(b.status == AG4_OK);
    ag4_identity id{};
    id.struct_size = sizeof id;
    REQUIRE(ag4_get_identity(b.file, &id, nullptr) == AG4_OK);
    CHECK(id.container == AG4_CONTAINER_MONKEYS_AUDIO);
    CHECK(id.codec == AG4_CODEC_APE);
    CHECK(id.version == 3990);
    CHECK(id.profile == 2000);
    ag4_audio_properties p{};
    p.struct_size = sizeof p;
    REQUIRE(ag4_get_audio_properties(b.file, &p, nullptr) == AG4_OK);
    CHECK(p.sample_rate == 44100);
    CHECK(p.channels == 2);
    CHECK(p.bits_per_sample == 16);
    CHECK(p.samples == static_cast<int64_t>(tagged.total_blocks));
    CHECK(p.samples_exact == 0);
    CHECK(p.audio_start == static_cast<int64_t>(tagged.descriptor_offset));
    CHECK(p.audio_end == static_cast<int64_t>(tagged.tag_start));
    int64_t pairs[4] = {};
    int32_t n = 0;
    REQUIRE(ag4_get_audio_ranges(b.file, nullptr, pairs, 2, &n, nullptr) == AG4_OK);
    CHECK(n == 1);
    CHECK(pairs[0] == static_cast<int64_t>(tagged.descriptor_offset));
    CHECK(pairs[1] == static_cast<int64_t>(tagged.tag_start - tagged.descriptor_offset));
    // the digest is the hash of the audio range, the same with and without the tags
    const std::vector<uint8_t> da = md5_digest(a.file);
    CHECK(da == md5_digest(b.file));
    CHECK(da == md5_of(plain.bytes));
    CHECK(da == md5_of(slice(tagged.bytes, tagged.descriptor_offset, tagged.tag_start)));
    // the fields from the APE tag
    char buf[64] = {};
    int32_t needed = 0;
    REQUIRE(ag4_get_field(b.file, AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) == AG4_OK);
    CHECK(std::string(buf) == "Synthetic");
}

TEST_CASE("ape reader: audio_cut says that the audio should reach further than the tags at the end (step 7a, Q6)", "[ape-audio]") {
    apeb::Spec tagged;
    tagged.ape_tag = true;
    CHECK_FALSE(read(apeb::build(tagged).bytes).audio_cut);
    SECTION("frames cut at the end of the file") {
        const apeb::Built b = apeb::build(apeb::Spec{});
        CHECK(read(apeb::Bytes(b.bytes.begin(), b.bytes.end() - 100)).audio_cut);
    }
    SECTION("frame data that reach over the APE tag") {
        apeb::Built b = apeb::build(tagged);
        b.bytes[25] = static_cast<std::byte>(static_cast<unsigned>(b.bytes[25]) + 1);   // nAPEFrameDataBytes (offset 24) + 256
        CHECK(read(b.bytes).audio_cut);
    }
    SECTION("frame data that end in front of the tag are not cut") {
        apeb::Built b = apeb::build(tagged);
        b.bytes[25] = static_cast<std::byte>(static_cast<unsigned>(b.bytes[25]) - 1);
        CHECK_FALSE(read(b.bytes).audio_cut);
    }
    SECTION("a seek table past the end of the file") {
        const apeb::Built b = apeb::build(apeb::Spec{});
        CHECK(read(apeb::Bytes(b.bytes.begin(), b.bytes.begin() + static_cast<std::ptrdiff_t>(b.seek_table_offset + 2))).audio_cut);
    }
    SECTION("the old format: more terminating bytes than follow the header") {
        apeb::Spec s;
        s.version = 3970;
        s.terminating = apeb::Bytes(500, std::byte{1});
        s.frames = 1;
        s.frame_bytes = 16;
        const apeb::Built b = apeb::build(s);
        CHECK_FALSE(read(b.bytes).audio_cut);
        CHECK(read(apeb::Bytes(b.bytes.begin(), b.bytes.end() - 100)).audio_cut);
    }
}
