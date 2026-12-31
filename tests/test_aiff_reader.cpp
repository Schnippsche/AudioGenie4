// SPDX-License-Identifier: LGPL-2.1-or-later
// The AIFF reader (FORM/AIFF and FORM/AIFC) on files of the builder (tests/support/riff_builder.hpp, written from the documents and checked
// against ffprobe).  Every expected value comes from the parameters the builder was given (sizes, counts, offsets computed from the chunk
// sizes), never from the reader.  Every model is checked for a consistent layout that covers every byte, consistent tags and valid ranges.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/aiff_reader.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/id3v2_builder.hpp"
#include "support/mpeg_builder.hpp"
#include "support/riff_builder.hpp"
#include "tags/fields.hpp"

#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace rb = testsupport::riffb;
namespace ib = id3v2_builder;
using ag4::Codec;
using ag4::Container;
using ag4::FileModel;
using ag4::LayoutNode;
using ag4::Severity;
using ag4::Understanding;

namespace {

constexpr uint64_t kHeader = 12;   // "FORM", size, "AIFF"/"AIFC"
constexpr uint32_t kNone = 0x4E4F4E45u;   // 'NONE'
constexpr uint32_t kMac3 = 0x4D414333u;   // 'MAC3'

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
}

FileModel read(const ag4::ByteSource& src) {
    ag4::ReaderOptions o;
    FileModel m = ag4::read_aiff(src, o);
    check_model(m, src.size());
    return m;
}

FileModel read(const rb::Bytes& b) {
    const ag4::MemorySource s(b);
    return read(s);
}

int status_of(const rb::Bytes& b) {
    try {
        read(b);
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return 0;
}

// The bytes a chunk takes in the file: header, payload, pad byte.
uint64_t stored(const rb::Chunk& c) { return 8 + c.payload.size() + (c.payload.size() & 1); }

// The offset of chunk `index` in a file of `chunks` whose form starts at `start`.
uint64_t offset_of(const std::vector<rb::Chunk>& chunks, size_t index, uint64_t start = 0) {
    uint64_t at = start + kHeader;
    for (size_t i = 0; i < index; ++i) at += stored(chunks[i]);
    return at;
}

bool has(const FileModel& m, Severity s, std::string_view text) {
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == s && d.text.find(text) != std::string::npos) return true;
    return false;
}

size_t warnings(const FileModel& m) {
    size_t n = 0;
    for (const ag4::Diagnostic& d : m.diagnostics.entries()) n += d.severity == Severity::Warning;
    return n;
}

const LayoutNode* child(const LayoutNode& n, std::string_view name, size_t skip = 0) {
    for (const LayoutNode& c : n.children)
        if (c.name == name && skip-- == 0) return &c;
    return nullptr;
}

const LayoutNode& form(const FileModel& m) {
    const LayoutNode* f = child(m.layout, "FORM");
    REQUIRE(f != nullptr);
    return *f;
}

rb::Bytes text_bytes(std::string_view s) {
    rb::Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

rb::Bytes cat(std::initializer_list<rb::Bytes> parts) {
    rb::Bytes out;
    for (const rb::Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

rb::Bytes pcm(size_t frames, uint16_t channels, uint16_t bits) { return rb::pcm_payload(frames, channels, bits, true, true); }

size_t count_tags(const FileModel& m, ag4::TagType type) {
    size_t n = 0;
    for (const ag4::TagInstance& t : m.tags) n += t.type == type;
    return n;
}

}  // namespace

TEST_CASE("aiff reader: 16 bit stereo 44,100 Hz") {
    const rb::Bytes data = pcm(1000, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::comm(2, 1000, 16, 44100), rb::ssnd(data)};
    const rb::Bytes f = rb::file(rb::Form::Aiff, chunks);
    const FileModel m = read(f);
    CHECK(m.format.container == Container::Aiff);
    CHECK(m.format.version == 1);
    CHECK(m.format.codec == Codec::Pcm);
    CHECK(m.format.raw_codec_id == 0);
    CHECK(m.format.confidence == 100);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.mode == ag4::ChannelMode::Stereo);
    CHECK(m.audio.bits_per_sample == 16);
    CHECK(m.audio.samples == 1000);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.bitrate_nominal == 1411200);
    CHECK(m.audio.bitrate_average == 1411200);
    const uint64_t sound = offset_of(chunks, 1) + 8 + 8;   // the chunk header and the offset/blockSize fields
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == sound);
    CHECK(m.audio_ranges.ranges[0].length == data.size());
    CHECK(m.audio_ranges.exact);
    CHECK(m.audio_ranges.limit == f.size());
    CHECK(m.tags.empty());
    CHECK(warnings(m) == 0);
    CHECK(m.diagnostics.entries().empty());
    const LayoutNode& frm = form(m);
    CHECK(frm.range.offset == 0);
    CHECK(frm.range.length == f.size());
    REQUIRE(frm.children.size() == 3);
    CHECK(frm.children[0].name == "header");
    CHECK(frm.children[0].range.length == kHeader);
    CHECK(frm.children[1].name == "COMM");
    CHECK(frm.children[1].range.offset == kHeader);
    CHECK(frm.children[1].range.length == stored(chunks[0]));
    CHECK(frm.children[1].state == Understanding::Understood);
    const LayoutNode& ssnd = frm.children[2];
    CHECK(ssnd.name == "SSND");
    REQUIRE(ssnd.children.size() == 3);
    CHECK(ssnd.children[0].name == "header");
    CHECK(ssnd.children[1].name == "sound header");
    CHECK(ssnd.children[1].range.offset == sound - 8);
    CHECK(ssnd.children[1].range.length == 8);
    CHECK(ssnd.children[2].name == "audio");
    CHECK(ssnd.children[2].range.offset == sound);
    CHECK(ssnd.children[2].range.length == data.size());
}

TEST_CASE("aiff reader: 8 bit mono 22,050 Hz, an odd SSND chunk with its pad byte") {
    const rb::Bytes data = pcm(777, 1, 8);
    const std::vector<rb::Chunk> chunks{rb::comm(1, 777, 8, 22050), rb::ssnd(data)};
    const rb::Bytes f = rb::file(rb::Form::Aiff, chunks);
    const FileModel m = read(f);
    CHECK(m.audio.channels == 1);
    CHECK(m.audio.mode == ag4::ChannelMode::Mono);
    CHECK(m.audio.bits_per_sample == 8);
    CHECK(m.audio.sample_rate == 22050);
    CHECK(m.audio.samples == 777);
    CHECK(m.audio.bitrate_nominal == 22050 * 8);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].length == 777);
    const LayoutNode& ssnd = form(m).children[2];
    CHECK(ssnd.range.length == 8 + 8 + 777 + 1);
    REQUIRE(child(ssnd, "pad") != nullptr);
    CHECK(child(ssnd, "pad")->range.offset == ssnd.range.offset + 8 + 8 + 777);
    CHECK(warnings(m) == 0);
}

TEST_CASE("aiff reader: 24 bit") {
    const rb::Bytes data = pcm(300, 2, 24);
    const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(2, 300, 24, 48000), rb::ssnd(data)});
    const FileModel m = read(f);
    CHECK(m.format.codec == Codec::Pcm);
    CHECK(m.audio.bits_per_sample == 24);
    CHECK(m.audio.samples == 300);
    CHECK(m.audio.bitrate_nominal == 48000u * 2 * 24);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].length == 300u * 2 * 3);
}

TEST_CASE("aiff reader: six channels are Multichannel") {
    const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(6, 10, 16, 96000), rb::ssnd(pcm(10, 6, 16))});
    const FileModel m = read(f);
    CHECK(m.audio.channels == 6);
    CHECK(m.audio.mode == ag4::ChannelMode::Multichannel);
    CHECK(m.audio.bitrate_nominal == 96000u * 6 * 16);
}

TEST_CASE("aiff reader: AIFF-C NONE with FVER") {
    const rb::Bytes data = pcm(500, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::fver(), rb::comm_c(2, 500, 16, 44100, "NONE", "not compressed"), rb::ssnd(data)};
    const rb::Bytes f = rb::file(rb::Form::Aifc, chunks);
    const FileModel m = read(f);
    CHECK(m.format.container == Container::Aiff);
    CHECK(m.format.version == 2);
    CHECK(m.format.codec == Codec::Pcm);
    CHECK(m.format.raw_codec_id == kNone);
    CHECK(m.audio.bits_per_sample == 16);
    CHECK(m.audio.samples == 500);
    CHECK(m.audio.bitrate_nominal == 1411200);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 2) + 16);
    CHECK(m.audio_ranges.ranges[0].length == data.size());
    CHECK(warnings(m) == 0);
    CHECK(child(form(m), "FVER")->state == Understanding::Understood);
}

TEST_CASE("aiff reader: AIFF-C MAC3 is Other, its bit rate from the sound data") {
    const rb::Bytes data(1000, std::byte{0x55});
    const rb::Bytes f = rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 4000, 16, 8000, "MAC3", "MACE 3:1"), rb::ssnd(data)});
    const FileModel m = read(f);
    CHECK(m.format.codec == Codec::Other);
    CHECK(m.format.raw_codec_id == kMac3);
    CHECK(m.format.version == 2);
    CHECK(m.audio.bits_per_sample == 0);
    CHECK(m.audio.samples == 4000);   // numSampleFrames, exact
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.bitrate_nominal == 16000);   // 1000 bytes x 8 in 4000 / 8000 = 0.5 s
    CHECK(m.audio.bitrate_average == 16000);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].length == 1000);
    CHECK(warnings(m) == 0);
}

namespace {

uint32_t fourcc_of(std::string_view s) {
    return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) | uint32_t(uint8_t(s[3]));
}

}  // namespace

// Deviation 6 (owner, 2026-10-10): the compression types after the 1991 draft.  The expected values come from the table of the decision
// and the builder parameters: 100 frames of 2 channels at 8,000 Hz, the sound data sized by the stored bytes per sample.
TEST_CASE("aiff reader: the AIFF-C compression types of the decision") {
    struct Row {
        const char* type;
        Codec codec;
        uint16_t comm_bits;       // the sampleSize of COMM
        uint16_t model_bits;      // bits_per_sample of the model
        uint16_t stored_bytes;    // bytes one sample takes in the sound data
    };
    const Row rows[] = {
        {"NONE", Codec::Pcm, 16, 16, 2},      {"twos", Codec::Pcm, 16, 16, 2},      {"sowt", Codec::Pcm, 16, 16, 2},
        {"in24", Codec::Pcm, 24, 24, 3},      {"in32", Codec::Pcm, 32, 32, 4},      {"raw ", Codec::Pcm, 8, 8, 1},
        {"fl32", Codec::PcmFloat, 32, 32, 4}, {"FL32", Codec::PcmFloat, 32, 32, 4}, {"fl64", Codec::PcmFloat, 64, 64, 8},
        {"FL64", Codec::PcmFloat, 64, 64, 8}, {"ulaw", Codec::MuLaw, 16, 8, 1},     {"ULAW", Codec::MuLaw, 16, 8, 1},
        {"alaw", Codec::ALaw, 16, 8, 1},      {"ALAW", Codec::ALaw, 16, 8, 1},
    };
    for (const Row& r : rows) {
        CAPTURE(r.type);
        const rb::Bytes data(100u * 2 * r.stored_bytes, std::byte{0x11});
        const rb::Bytes f = rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 100, r.comm_bits, 8000, r.type, "x"), rb::ssnd(data)});
        const FileModel m = read(f);
        CHECK(m.format.codec == r.codec);
        CHECK(m.format.raw_codec_id == fourcc_of(r.type));
        CHECK(m.audio.bits_per_sample == r.model_bits);
        CHECK(m.audio.samples == 100);
        CHECK(m.audio.samples_exact);
        CHECK(m.audio.bitrate_nominal == 8000u * 2 * r.model_bits);
        CHECK(m.audio.bitrate_average == 8000u * 2 * r.model_bits);
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].length == data.size());
        CHECK(m.diagnostics.entries().empty());   // the stored size fits: no "numSampleFrames larger" info
    }
}

TEST_CASE("aiff reader: numSampleFrames larger than the sound data uses the stored size of the type") {
    SECTION("sowt 16 bit: 2 bytes per sample") {
        // 100 frames x 2 channels x 2 bytes = 400 bytes; 399 bytes of sound data are one short
        const FileModel m = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 100, 16, 8000, "sowt", "x"), rb::ssnd(rb::Bytes(399, std::byte{1}))}));
        CHECK(has(m, Severity::Info, "numSampleFrames says 100 frames (400 bytes), the sound data hold 399 bytes"));
    }
    SECTION("fl32: 4 bytes per sample") {
        const FileModel m = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(1, 100, 32, 8000, "fl32", "x"), rb::ssnd(rb::Bytes(399, std::byte{1}))}));
        CHECK(has(m, Severity::Info, "(400 bytes)"));
    }
    SECTION("ulaw with a sampleSize of 16 stores 1 byte per sample") {
        const FileModel full = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(1, 100, 16, 8000, "ulaw", "x"), rb::ssnd(rb::Bytes(100, std::byte{1}))}));
        CHECK(full.diagnostics.entries().empty());
        const FileModel m = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(1, 100, 16, 8000, "ulaw", "x"), rb::ssnd(rb::Bytes(99, std::byte{1}))}));
        CHECK(has(m, Severity::Info, "(100 bytes)"));
    }
    SECTION("raw : 1 byte per sample") {
        const FileModel m = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(1, 100, 8, 8000, "raw ", "x"), rb::ssnd(rb::Bytes(99, std::byte{1}))}));
        CHECK(has(m, Severity::Info, "(100 bytes)"));
    }
}

TEST_CASE("aiff reader: ima4 counts packets of 64 samples") {
    // 2 channels, 7 packets of 2 x 34 = 68 bytes: 7 x 64 samples, exact, the packets fill the SSND (no info)
    const rb::Bytes data(7u * 68, std::byte{0x22});
    const FileModel m = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 7, 16, 44100, "ima4", "IMA 4:1"), rb::ssnd(data)}));
    CHECK(m.format.codec == Codec::Adpcm);
    CHECK(m.format.raw_codec_id == fourcc_of("ima4"));
    CHECK(m.audio.bits_per_sample == 0);
    CHECK(m.audio.samples == 7u * 64);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.bitrate_nominal == data.size() * 8 * 44100 / (7 * 64));   // the bytes in the duration
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].length == data.size());
    CHECK(m.diagnostics.entries().empty());
    // one packet short: the info diagnostic names packets
    const FileModel s = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 7, 16, 44100, "ima4", "IMA 4:1"), rb::ssnd(rb::Bytes(7u * 68 - 1, std::byte{0x22}))}));
    CHECK(has(s, Severity::Info, "numSampleFrames says 7 packets (476 bytes)"));
    // a large count: numSampleFrames x 64 does not overflow
    const FileModel big = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(1, 0xFFFFFFFFu, 16, 44100, "ima4", "x"), rb::ssnd(rb::Bytes(34, std::byte{1}))}));
    CHECK(big.audio.samples == 0xFFFFFFFFull * 64);
}

TEST_CASE("aiff reader: ACE2, ACE8, MAC3, MAC6 and unknown types are Other with 0 bits") {
    for (const char* type : {"ACE2", "ACE8", "MAC3", "MAC6", "GSM ", "QDM2", "zzzz"}) {
        CAPTURE(type);
        const FileModel m = read(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(1, 800, 16, 8000, type, "x"), rb::ssnd(rb::Bytes(400, std::byte{3}))}));
        CHECK(m.format.codec == Codec::Other);
        CHECK(m.format.raw_codec_id == fourcc_of(type));
        CHECK(m.audio.bits_per_sample == 0);
        CHECK(m.audio.samples == 800);
        CHECK(m.audio.bitrate_nominal == 32000);   // 400 bytes x 8 bits in 800 / 8000 = 0.1 s
    }
}

TEST_CASE("aiff reader: AIFF-C without FVER is read with a warning") {
    const rb::Bytes f = rb::file(rb::Form::Aifc, {rb::comm_c(1, 10, 16, 8000, "NONE", "x"), rb::ssnd(pcm(10, 1, 16))});
    const FileModel m = read(f);
    CHECK(m.format.version == 2);
    CHECK(m.audio.samples == 10);
    CHECK(has(m, Severity::Warning, "FVER"));
    CHECK(warnings(m) == 1);
}

TEST_CASE("aiff reader: an FVER with another timestamp is damaged") {
    rb::Chunk v = rb::fver();
    v.payload[3] = std::byte{0x41};
    const rb::Bytes f = rb::file(rb::Form::Aifc, {v, rb::comm_c(1, 10, 16, 8000, "NONE", "x"), rb::ssnd(pcm(10, 1, 16))});
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "0xA2805140"));
    CHECK(child(form(m), "FVER")->state == Understanding::Damaged);
}

TEST_CASE("aiff reader: SSND with offset 64 and block size 4,096") {
    const rb::Bytes data = pcm(100, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::comm(2, 100, 16, 44100), rb::ssnd(data, 64, 4096)};
    const rb::Bytes f = rb::file(rb::Form::Aiff, chunks);
    const FileModel m = read(f);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    const uint64_t payload = offset_of(chunks, 1) + 8;
    CHECK(m.audio_ranges.ranges[0].offset == payload + 8 + 64);
    CHECK(m.audio_ranges.ranges[0].length == data.size());
    CHECK(m.audio.samples == 100);
    const LayoutNode& ssnd = form(m).children[2];
    const LayoutNode* skipped = child(ssnd, "offset data");
    REQUIRE(skipped != nullptr);
    CHECK(skipped->range.offset == payload + 8);
    CHECK(skipped->range.length == 64);
    CHECK(warnings(m) == 0);
}

TEST_CASE("aiff reader: an SSND offset behind the sound data leaves no frames") {
    rb::Chunk s = rb::ssnd(pcm(4, 1, 16));
    s.payload[3] = std::byte{200};   // offset 200 > 8 bytes of sound data
    const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), s});
    const FileModel m = read(f);
    CHECK(m.audio_ranges.ranges.empty());
    CHECK(has(m, Severity::Warning, "behind the sound data"));
    CHECK(m.audio.samples == 4);
}

TEST_CASE("aiff reader: numSampleFrames 0 without SSND is valid") {
    const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(2, 0, 16, 44100)});
    const FileModel m = read(f);
    CHECK(m.audio.samples == 0);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio_ranges.ranges.empty());
    CHECK(m.audio_ranges.exact);
    CHECK(warnings(m) == 0);
    CHECK(m.audio.bitrate_nominal == 1411200);
}

TEST_CASE("aiff reader: numSampleFrames larger than the sound data: the count of COMM stays, the range is the chunk") {
    const rb::Bytes data = pcm(1000, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::comm(2, 2000, 16, 44100), rb::ssnd(data)};
    const FileModel m = read(rb::file(rb::Form::Aiff, chunks));
    CHECK(m.audio.samples == 2000);
    CHECK(m.audio.samples_exact);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].length == data.size());
    CHECK(has(m, Severity::Info, "numSampleFrames says 2000 frames"));
    CHECK(warnings(m) == 0);
}

TEST_CASE("aiff reader: a sample rate that ext80_sample_rate refuses") {
    const rb::Bytes data = pcm(10, 1, 16);
    rb::Chunk c = rb::comm(1, 10, 16, 8000);
    SECTION("NaN") {
        const uint8_t nan[10] = {0x7F, 0xFF, 0xC0, 0, 0, 0, 0, 0, 0, 0};
        for (size_t i = 0; i < 10; ++i) c.payload[8 + i] = static_cast<std::byte>(nan[i]);
        CHECK(status_of(rb::file(rb::Form::Aiff, {c, rb::ssnd(data)})) == AG4_INVALID_STRUCTURE);
    }
    SECTION("zero") { CHECK(status_of(rb::file(rb::Form::Aiff, {rb::comm(1, 10, 16, 0), rb::ssnd(data)})) == AG4_INVALID_STRUCTURE); }
    SECTION("negative") {
        c.payload[8] = std::byte{0xC0};   // the sign bit set
        CHECK(status_of(rb::file(rb::Form::Aiff, {c, rb::ssnd(data)})) == AG4_INVALID_STRUCTURE);
    }
}

TEST_CASE("aiff reader: the ID3 chunk") {
    const rb::Bytes png = text_bytes("\x89PNG\r\n\x1a\nPNGDATA");
    rb::Bytes frames = ib::frame("TIT2", ib::b({0, 'C', 'h', 'u', 'n', 'k'}), 0, 3);
    ib::put(frames, ib::frame("APIC", cat({ib::b({0}), text_bytes("image/png"), ib::b({0, 3, 0}), png}), 0, 3));
    const rb::Bytes tag = ib::tag_bytes(3, 0, frames, 3);
    const rb::Bytes data = pcm(4, 1, 16);
    for (const bool upper : {true, false}) {
        const std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000), rb::ssnd(data), rb::id3(tag, upper)};
        const rb::Bytes f = rb::file(rb::Form::Aiff, chunks);
        const FileModel m = read(f);
        REQUIRE(m.tags.size() == 1);
        const ag4::TagInstance& t = m.tags[0];
        CHECK(t.type == ag4::TagType::Id3v2InContainer);
        CHECK(t.position == ag4::TagPosition::Inside);
        CHECK(t.version_major == 3);
        CHECK(t.range.offset == offset_of(chunks, 2) + 8);
        CHECK(t.range.length == tag.size());
        CHECK(t.items[0].texts == std::vector<std::string>{"Chunk"});
        REQUIRE(m.pictures.size() == 1);
        CHECK(m.pictures[0].tag_id == t.id);
        CHECK(m.pictures[0].mime == "image/png");
        const LayoutNode* chunk = child(form(m), upper ? "ID3 " : "id3 ");
        REQUIRE(chunk != nullptr);
        CHECK(chunk->state == Understanding::Understood);
        CHECK(child(*chunk, "id3v2") != nullptr);
    }
    SECTION("a chunk that holds no ID3v2 tag: an opaque leaf and a warning") {
        const FileModel m = read(rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::ssnd(data), rb::id3(rb::Bytes(20, std::byte{1}), true)}));
        CHECK(m.tags.empty());
        CHECK(has(m, Severity::Warning, "holds no ID3v2 tag"));
        CHECK(child(form(m), "ID3 ")->state == Understanding::Opaque);
    }
}

TEST_CASE("aiff reader: NAME, AUTH, (c) , ANNO and COMT are one AiffText instance") {
    const rb::Bytes data = pcm(4, 1, 16);
    const std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000),
                                        rb::ssnd(data),
                                        rb::text("NAME", "Title"),
                                        rb::text("AUTH", "Artist"),
                                        rb::text("(c) ", "(c) 2026 Me"),
                                        rb::text("ANNO", "A note"),
                                        rb::comt({{100, 7, "first"}, {200, 8, "odd"}})};
    const rb::Bytes f = rb::file(rb::Form::Aiff, chunks);
    const FileModel m = read(f);
    REQUIRE(m.tags.size() == 1);
    const ag4::TagInstance& t = m.tags[0];
    CHECK(t.type == ag4::TagType::AiffText);
    CHECK(t.position == ag4::TagPosition::Inside);
    REQUIRE(t.items.size() == 6);
    CHECK(t.items[0].key == "NAME");
    CHECK(t.items[0].texts == std::vector<std::string>{"Title"});
    CHECK(t.items[1].texts == std::vector<std::string>{"Artist"});
    CHECK(t.items[2].key == "(c) ");
    CHECK(t.items[3].texts == std::vector<std::string>{"A note"});
    CHECK(t.items[4].key == "COMT");
    CHECK(t.items[4].texts == std::vector<std::string>{"first"});
    CHECK(t.items[5].texts == std::vector<std::string>{"odd"});
    // from the header of the first text chunk to the end of the payload of the last one
    CHECK(t.range.offset == offset_of(chunks, 2));
    CHECK(t.range.end() == offset_of(chunks, 6) + 8 + chunks[6].payload.size());
    CHECK(warnings(m) == 0);
    // the chunks are leaves of the FORM, each with its pad byte
    const LayoutNode& frm = form(m);
    CHECK(child(frm, "NAME")->range.length == stored(chunks[2]));
    CHECK(child(frm, "COMT")->range.end() == f.size());
    CHECK(child(frm, "AUTH")->state == Understanding::Understood);
}

TEST_CASE("aiff reader: NAME, ID3 and ANNO are two AiffText instances and one ID3 tag") {
    const rb::Bytes tag = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T', 'i', 't', 'l'}), 0, 3));
    const std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16)), rb::text("NAME", "Nm"), rb::id3(tag, true),
                                        rb::text("ANNO", "An")};
    const rb::Bytes f = rb::file(rb::Form::Aiff, chunks);
    const FileModel m = read(f);   // tags_consistent: the three ranges are disjoint
    REQUIRE(m.tags.size() == 3);
    CHECK(count_tags(m, ag4::TagType::AiffText) == 2);
    CHECK(count_tags(m, ag4::TagType::Id3v2InContainer) == 1);
    CHECK(m.tags[0].type == ag4::TagType::AiffText);   // file order
    CHECK(m.tags[0].items.size() == 1);
    CHECK(m.tags[0].items[0].key == "NAME");
    CHECK(m.tags[1].type == ag4::TagType::Id3v2InContainer);
    CHECK(m.tags[2].type == ag4::TagType::AiffText);
    CHECK(m.tags[2].items.size() == 1);
    CHECK(m.tags[2].items[0].key == "ANNO");
    CHECK(m.tags[0].range.end() <= m.tags[1].range.offset);
    CHECK(m.tags[1].range.end() <= m.tags[2].range.offset);
}

TEST_CASE("aiff reader: a MARK chunk between two text chunks splits the run") {
    const std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000), rb::text("NAME", "Nm"), rb::Chunk{"MARK", rb::Bytes(2, std::byte{0}), {}},
                                        rb::text("AUTH", "Au"), rb::ssnd(pcm(4, 1, 16))};
    const FileModel m = read(rb::file(rb::Form::Aiff, chunks));
    REQUIRE(m.tags.size() == 2);
    CHECK(m.tags[0].items.size() == 1);
    CHECK(m.tags[1].items.size() == 1);
    CHECK(m.tags[0].range.end() <= m.tags[1].range.offset);
}

TEST_CASE("aiff reader: an odd text chunk in front of SSND keeps its pad byte in the layout, outside the tag") {
    const std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000), rb::text("NAME", "abc"), rb::ssnd(pcm(4, 1, 16))};
    REQUIRE(chunks[1].payload.size() == 3);
    const FileModel m = read(rb::file(rb::Form::Aiff, chunks));
    REQUIRE(m.tags.size() == 1);
    CHECK(m.tags[0].range.offset == offset_of(chunks, 1));
    CHECK(m.tags[0].range.length == 8 + 3);   // the tag ends with the payload
    const LayoutNode* name = child(form(m), "NAME");
    REQUIRE(name != nullptr);
    CHECK(name->range.offset == offset_of(chunks, 1));
    CHECK(name->range.length == 8 + 3 + 1);   // the leaf takes the pad byte, so that the next chunk starts where the leaf ends
    CHECK(child(form(m), "SSND")->range.offset == name->range.end());
    CHECK(m.tags[0].items[0].texts == std::vector<std::string>{"abc"});
}

TEST_CASE("aiff reader: a second NAME or COMT is a leaf with a warning and ends the run") {
    const std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16)), rb::text("NAME", "first"), rb::text("ANNO", "a"),
                                        rb::text("NAME", "second"), rb::text("ANNO", "b")};
    const FileModel m = read(rb::file(rb::Form::Aiff, chunks));
    REQUIRE(m.tags.size() == 2);
    CHECK(m.tags[0].items.size() == 2);
    CHECK(m.tags[0].items[0].texts == std::vector<std::string>{"first"});
    CHECK(m.tags[1].items.size() == 1);
    CHECK(m.tags[1].items[0].texts == std::vector<std::string>{"b"});
    CHECK(has(m, Severity::Warning, "a second NAME"));
    CHECK(child(form(m), "NAME", 1)->state == Understanding::Opaque);
}

TEST_CASE("aiff reader: MARK, INST, MIDI, APPL and unknown chunks are leaves") {
    const std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000),
                                        rb::Chunk{"MARK", rb::Bytes(2, std::byte{0}), {}},
                                        rb::Chunk{"INST", rb::Bytes(20, std::byte{0}), {}},
                                        rb::Chunk{"MIDI", rb::Bytes(3, std::byte{0}), {}},
                                        rb::Chunk{"APPL", rb::Bytes(8, std::byte{0}), {}},
                                        rb::Chunk{"JUNK", rb::Bytes(5, std::byte{0}), {}},
                                        rb::ssnd(pcm(4, 1, 16)),
                                        rb::Chunk{"MARK", rb::Bytes(2, std::byte{0}), {}}};
    const FileModel m = read(rb::file(rb::Form::Aiff, chunks));
    const LayoutNode& frm = form(m);
    CHECK(child(frm, "MARK")->state == Understanding::Understood);
    CHECK(child(frm, "MARK")->children.empty());
    CHECK(child(frm, "INST")->state == Understanding::Understood);
    CHECK(child(frm, "MIDI")->range.length == 8 + 3 + 1);
    CHECK(child(frm, "APPL")->state == Understanding::Understood);
    CHECK(child(frm, "JUNK")->state == Understanding::Opaque);
    CHECK(child(frm, "MARK", 1)->state == Understanding::Opaque);
    CHECK(has(m, Severity::Warning, "a second MARK"));
    CHECK(m.tags.empty());
}

TEST_CASE("aiff reader: the Comment is the first comment of a COMT in any run, else the first non-empty ANNO (C1)") {
    const auto comment = [](std::vector<rb::Chunk> chunks) {
        return ag4::field_values(read(rb::file(rb::Form::Aiff, chunks)), ag4::Field::Comment);
    };
    using Values = std::vector<std::string>;
    const rb::Chunk comm = rb::comm(1, 4, 16, 8000), sound = rb::ssnd(pcm(4, 1, 16));
    const rb::Chunk a = rb::text("ANNO", "a"), b = rb::text("ANNO", "b"), empty = rb::text("ANNO", "");
    const rb::Chunk comt = rb::comt({rb::CommentSpec{7, 0, "c"}});
    CHECK(comment({comm, a, sound, comt}) == Values{"c"});                                        // COMT in a later run
    CHECK(comment({comm, a, comt, sound}) == Values{"c"});                                        // the same run
    CHECK(comment({comm, comt, sound, a}) == Values{"c"});
    CHECK(comment({comm, a, sound, b}) == Values{"a"});                                           // no COMT: the first ANNO
    CHECK(comment({comm, empty, sound, b}) == Values{"b"});                                       // the first non-empty one
    CHECK(comment({comm, rb::comt({}), sound, a}) == Values{"a"});                                // a COMT without comments
    CHECK(comment({comm, rb::comt({rb::CommentSpec{7, 0, ""}}), sound, a}) == Values{"a"});       // a COMT with an empty comment
    CHECK(comment({comm, a, sound, rb::comt({rb::CommentSpec{7, 0, ""}, rb::CommentSpec{8, 0, "d"}})}) == Values{"d"});
    CHECK(comment({comm, sound}).empty());

    // one tag alone keeps its own rule, the other fields ask tag by tag
    const FileModel m = read(rb::file(rb::Form::Aiff, {comm, a, rb::text("NAME", "n"), sound, comt, rb::text("AUTH", "w")}));
    REQUIRE(m.tags.size() == 2);
    CHECK(ag4::field_values(m.tags[0], ag4::Field::Comment) == Values{"a"});
    CHECK(ag4::field_values(m, ag4::Field::Title) == Values{"n"});
    CHECK(ag4::field_values(m, ag4::Field::Artist) == Values{"w"});
    CHECK(ag4::aiff_comment_values(m) == Values{"c"});

    // an ID3v2 tag with a Comment comes first, as for every field
    id3v2_builder::Bytes frame = id3v2_builder::b({0, 'e', 'n', 'g', 0});
    id3v2_builder::put(frame, id3v2_builder::text("tag"));
    const rb::Bytes tag = id3v2_builder::tag_bytes(3, 0, id3v2_builder::frame("COMM", frame, 0, 3));
    CHECK(comment({comm, comt, sound, rb::id3(tag, true)}) == Values{"tag"});
}

TEST_CASE("aiff reader: a second COMM or SSND: the first counts") {
    const rb::Bytes first = pcm(100, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::comm(2, 100, 16, 44100), rb::comm(1, 5, 8, 8000), rb::ssnd(first), rb::ssnd(pcm(7, 1, 8))};
    const FileModel m = read(rb::file(rb::Form::Aiff, chunks));
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.samples == 100);
    CHECK(m.audio.bits_per_sample == 16);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 2) + 16);
    CHECK(m.audio_ranges.ranges[0].length == first.size());
    CHECK(has(m, Severity::Warning, "a second COMM"));
    CHECK(has(m, Severity::Warning, "a second SSND"));
    CHECK(child(form(m), "COMM", 1)->state == Understanding::Opaque);
    CHECK(child(form(m), "SSND", 1)->state == Understanding::Opaque);
}

TEST_CASE("aiff reader: structures that are invalid") {
    const rb::Bytes data = pcm(10, 1, 16);
    SECTION("no COMM") { CHECK(status_of(rb::file(rb::Form::Aiff, {rb::ssnd(data)})) == AG4_INVALID_STRUCTURE); }
    SECTION("a COMM of 17 bytes") {
        rb::Chunk c = rb::comm(1, 10, 16, 8000);
        c.payload.resize(17);
        CHECK(status_of(rb::file(rb::Form::Aiff, {c, rb::ssnd(data)})) == AG4_INVALID_STRUCTURE);
    }
    SECTION("an AIFF-C COMM of 18 bytes, without compression type") {
        CHECK(status_of(rb::file(rb::Form::Aifc, {rb::fver(), rb::comm(1, 10, 16, 8000), rb::ssnd(data)})) == AG4_INVALID_STRUCTURE);
    }
    SECTION("an AIFF-C COMM of 22 bytes, without the count byte of the name") {
        rb::Chunk c = rb::comm_c(1, 10, 16, 8000, "NONE", "");
        c.payload.resize(22);
        CHECK(status_of(rb::file(rb::Form::Aifc, {rb::fver(), c, rb::ssnd(data)})) == AG4_INVALID_STRUCTURE);
    }
    SECTION("an AIFF-C COMM of 23 bytes is enough") {
        rb::Chunk c = rb::comm_c(1, 10, 16, 8000, "NONE", "");
        c.payload.resize(23);
        CHECK(status_of(rb::file(rb::Form::Aifc, {rb::fver(), c, rb::ssnd(data)})) == 0);
    }
    SECTION("sample frames without SSND") { CHECK(status_of(rb::file(rb::Form::Aiff, {rb::comm(1, 10, 16, 8000)})) == AG4_INVALID_STRUCTURE); }
    SECTION("an SSND too short for its offset and block size") {
        CHECK(status_of(rb::file(rb::Form::Aiff, {rb::comm(1, 10, 16, 8000), rb::Chunk{"SSND", rb::Bytes(5, std::byte{0}), {}}})) ==
              AG4_INVALID_STRUCTURE);
    }
    SECTION("other forms are not AIFF") {
        rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(1, 10, 16, 8000), rb::ssnd(data)});
        std::memcpy(f.data() + 8, "8SVX", 4);
        CHECK(status_of(f) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 16), rb::data(data)})) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(rb::Bytes(4, std::byte{0})) == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("aiff reader: an ID3v2 tag in front of the FORM") {
    const rb::Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T', 'i', 't', 'l'}), 0, 3));
    REQUIRE(id3.size() % 2 == 1);
    const std::vector<rb::Chunk> chunks{rb::comm(1, 9, 8, 8000), rb::ssnd(pcm(9, 1, 8)), rb::text("NAME", "Nm")};
    const rb::Bytes f = cat({id3, rb::file(rb::Form::Aiff, chunks)});
    const FileModel m = read(f);
    REQUIRE(m.tags.size() == 2);
    CHECK(m.tags[0].type == ag4::TagType::Id3v2_3);
    CHECK(m.tags[0].position == ag4::TagPosition::Start);
    CHECK(m.tags[1].type == ag4::TagType::AiffText);
    CHECK(m.tags[1].range.offset == offset_of(chunks, 2, id3.size()));
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 1, id3.size()) + 16);
    CHECK(m.audio.samples == 9);
    REQUIRE(m.layout.children.size() == 2);
    CHECK(m.layout.children[0].name == "id3v2");
    CHECK(m.layout.children[1].name == "FORM");
    CHECK(m.layout.children[1].range.offset == id3.size());
}

TEST_CASE("aiff reader: bytes behind the FORM chunk that are no tag are one opaque leaf") {
    const rb::Bytes form_bytes = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16))});
    rb::Bytes tail(128, std::byte{0});
    std::memcpy(tail.data(), "TAX", 3);   // no ID3v1 tag
    const rb::Bytes f = cat({form_bytes, tail});
    const FileModel m = read(f);
    CHECK(m.tags.empty());
    const LayoutNode* behind = child(m.layout, "data behind the container");
    REQUIRE(behind != nullptr);
    CHECK(behind->state == Understanding::Opaque);
    CHECK(behind->range.offset == form_bytes.size());
    CHECK(behind->range.length == 128);
    CHECK(has(m, Severity::Info, "128 bytes behind the FORM chunk are no tags"));
    CHECK(m.audio_ranges.limit == form_bytes.size());
}

TEST_CASE("aiff reader: trailing tags behind the FORM chunk are read (deviation 1)") {
    const rb::Bytes form_bytes = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16)), rb::text("NAME", "Name")});
    rb::Bytes id3v1(128, std::byte{0});
    std::memcpy(id3v1.data(), "TAG", 3);
    std::memcpy(id3v1.data() + 3, "Behind", 6);
    const rb::Bytes lyrics = text_bytes("LYRICSBEGIN" + std::string(20, 'x') + "LYRICSEND");   // Lyrics3 v1
    const rb::Bytes f = cat({form_bytes, rb::Bytes(10, std::byte{5}), lyrics, id3v1});
    const FileModel m = read(f);
    REQUIRE(m.tags.size() == 3);
    CHECK(m.tags[0].type == ag4::TagType::AiffText);
    CHECK(m.tags[1].type == ag4::TagType::Lyrics3v1);
    CHECK(m.tags[1].position == ag4::TagPosition::End);
    CHECK(m.tags[1].range.offset == form_bytes.size() + 10);
    CHECK(m.tags[2].type == ag4::TagType::Id3v1);
    CHECK(m.tags[2].range.offset == form_bytes.size() + 10 + lyrics.size());
    CHECK(ag4::field_values(m, ag4::Field::Title) == std::vector<std::string>{"Name"});   // the AIFF text before ID3v1
    REQUIRE(m.layout.children.size() == 4);
    CHECK(m.layout.children[0].name == "FORM");
    CHECK(m.layout.children[1].name == "data behind the container");
    CHECK(m.layout.children[1].range.length == 10);
    CHECK(m.layout.children[2].name == "lyrics3v1");
    CHECK(m.layout.children[3].name == "id3v1");
    CHECK(m.audio_ranges.limit == form_bytes.size());
    // without the text chunk the ID3v1 title fills in
    const rb::Bytes plain = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16))});
    CHECK(ag4::field_values(read(cat({plain, id3v1})), ag4::Field::Title) == std::vector<std::string>{"Behind"});
    // an ID3v1 tag at the end of the file but inside the FORM chunk is not looked for
    rb::Bytes inside(200, std::byte{0});
    std::copy(id3v1.begin(), id3v1.end(), inside.end() - 128);
    const FileModel in_form = read(rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16)), rb::Chunk{"APPL", inside, {}}}));
    CHECK(in_form.tags.empty());
}

TEST_CASE("aiff reader: a FORM size past the end of the file is clamped") {
    const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16))}, 1000000);
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "runs past the end of the file"));
    CHECK(form(m).range.length == f.size());
    CHECK(m.audio_ranges.limit == f.size());
    CHECK(m.audio.samples == 4);
}

TEST_CASE("aiff reader: a cut file whose FORM size runs past its end: the ID3v1 tag at the end is read") {
    const rb::Bytes sound = pcm(100, 2, 16);
    const rb::Bytes tag = testsupport::mpegb::id3v1();
    REQUIRE(tag.size() == 128);
    const auto ssnd = [](const rb::Bytes& data, bool cut) {
        rb::Chunk c = rb::ssnd(data);
        if (cut) c.declared_size = 900000;
        return c;
    };
    const auto cut_file = [](const rb::Chunk& s, const rb::Bytes& behind) {
        return cat({rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), s}, 1000000), behind});
    };
    const auto id3v1_tags = [](const FileModel& m) {
        size_t n = 0;
        for (const ag4::TagInstance& t : m.tags) n += t.type == ag4::TagType::Id3v1 ? 1 : 0;
        return n;
    };
    for (const bool cut : {true, false}) {   // behind a cut and behind a complete SSND chunk
        INFO(cut);
        const rb::Bytes f = cut_file(ssnd(sound, cut), tag);
        const FileModel m = read(f);
        CHECK(id3v1_tags(m) == 1);
        CHECK(has(m, Severity::Warning, "runs past the end of the file"));
        CHECK(form(m).range.length == f.size() - 128);
        CHECK(m.audio.samples == 100);
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].end() == f.size() - 128);
        CHECK(m.audio_ranges.ranges[0].length == sound.size());
    }
    SECTION("bytes a complete chunk claims are no tag") {
        const rb::Bytes f = cut_file(ssnd(cat({sound, tag}), false), {});
        const FileModel m = read(f);
        CHECK(id3v1_tags(m) == 0);
        CHECK(form(m).range.length == f.size());
        CHECK(m.audio_ranges.ranges[0].end() == f.size());
    }
    SECTION("a form that ends with the file claims its bytes: no tag, although the SSND chunk is cut") {
        const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(2, 132, 16, 44100), ssnd(cat({sound, tag}), true)});
        const FileModel m = read(f);
        CHECK(id3v1_tags(m) == 0);
        CHECK(m.audio_ranges.ranges[0].end() == f.size());
    }
    SECTION("no tag: nothing is cut off") {
        const rb::Bytes f = cut_file(ssnd(cat({sound, rb::Bytes(128, std::byte{1})}), true), {});
        const FileModel m = read(f);
        CHECK(m.tags.empty());
        CHECK(m.audio_ranges.ranges[0].end() == f.size());
    }
}

TEST_CASE("aiff reader: an SSND size past the FORM chunk is clamped to the FORM chunk") {
    const rb::Bytes data = pcm(8, 1, 16);
    rb::Chunk s = rb::ssnd(data);
    s.declared_size = s.payload.size() + 1000;
    const rb::Bytes aiff = rb::file(rb::Form::Aiff, {rb::comm(1, 8, 16, 8000), s});
    const rb::Bytes f = cat({aiff, rb::Bytes(600, std::byte{3})});
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "runs past its container"));
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].end() == aiff.size());
    CHECK(m.audio.samples == 8);
    CHECK(child(m.layout, "data behind the container") != nullptr);
}

TEST_CASE("aiff reader: zeros behind the chunks end the walk after one read") {
    const std::vector<rb::Chunk> chunks{rb::comm(1, 16, 16, 8000), rb::ssnd(pcm(16, 1, 16))};
    const uint64_t zeros = 1 << 20;
    const rb::Bytes body = rb::file(rb::Form::Aiff, chunks);
    rb::Bytes f = rb::file(rb::Form::Aiff, chunks, static_cast<uint32_t>(body.size() - 8 + zeros));
    f.resize(f.size() + zeros, std::byte{0});
    const ag4::MemorySource mem(f);
    const ag4::CountingSource counting(mem);
    ag4::ReaderOptions o;
    o.source_is_cached = true;
    const FileModel m = ag4::read_aiff(counting, o);
    check_model(m, f.size());
    CHECK(counting.bytes() < 200);
    const LayoutNode* bad = child(form(m), "unreadable chunks");
    REQUIRE(bad != nullptr);
    CHECK(bad->state == Understanding::Damaged);
    CHECK(bad->range.offset == body.size());
    CHECK(bad->range.length == zeros);
    CHECK(has(m, Severity::Warning, "are no chunks"));
}

TEST_CASE("aiff reader: a damaged COMT marks its text chunks damaged") {
    rb::Chunk c = rb::comt({{1, 2, "text"}});
    c.payload[1] = std::byte{3};   // declares 3 comments, holds 1
    const FileModel m = read(rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16)), rb::text("NAME", "N"), c}));
    REQUIRE(m.tags.size() == 1);
    CHECK(m.tags[0].damaged);
    CHECK(child(form(m), "NAME")->state == Understanding::Damaged);
    CHECK(child(form(m), "COMT")->state == Understanding::Damaged);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// MaxMemoryPerHandle (concept 7.1): the estimate of what the reader keeps
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// read_aiff with limits.max_memory_per_handle = `limit`: 0 for a model (checked as every model is) or the status of the Failure.
int status_at(const rb::Bytes& b, uint64_t limit) {
    ag4::ReaderOptions o;
    o.limits.max_memory_per_handle = limit;
    o.limits.max_tags_per_file = 100000;   // these tests are about the memory, not about the number of tags
    const ag4::MemorySource s(b);
    try {
        check_model(ag4::read_aiff(s, o), b.size());
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return 0;
}

}  // namespace

TEST_CASE("aiff reader: many chunks exceed MaxMemoryPerHandle") {
    // 20,000 empty chunks (160 KB): the chunks of the walk and their layout nodes cost more than 1 MiB (the smallest value the option takes, set
    // explicitly) in either build.  Without the memory budget the reader returned a model.  Then 5,000 ANNO chunks, each a run of its own
    // (an unknown chunk behind each), so 5,000 AiffText tags.
    std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16))};
    for (int i = 0; i < 20000; ++i) chunks.push_back(rb::Chunk{"abcd", {}, {}});
    const rb::Bytes f = rb::file(rb::Form::Aiff, chunks);
    CHECK(f.size() < 200000);
    CHECK(status_at(f, 1 * ag4::Limits::kMiB) == AG4_LIMIT_EXCEEDED);
    CHECK(status_at(f, 64 * ag4::Limits::kMiB) == 0);
    std::vector<rb::Chunk> runs{rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16))};
    for (int i = 0; i < 5000; ++i) {
        runs.push_back(rb::text("ANNO", "a note"));
        runs.push_back(rb::Chunk{"abcd", {}, {}});
    }
    const rb::Bytes t = rb::file(rb::Form::Aiff, runs);
    CHECK(status_at(t, 1 * ag4::Limits::kMiB) == AG4_LIMIT_EXCEEDED);
    CHECK(status_at(t, 64 * ag4::Limits::kMiB) == 0);
}

TEST_CASE("aiff reader: more AiffText runs than MaxTagsPerFile is LimitExceeded") {
    // every ANNO chunk is a run of its own (an unknown chunk behind each), so one AiffText tag each
    const auto file_with_runs = [](int runs) {
        std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16))};
        for (int i = 0; i < runs; ++i) {
            chunks.push_back(rb::text("ANNO", "a note"));
            chunks.push_back(rb::Chunk{"abcd", {}, {}});
        }
        return rb::file(rb::Form::Aiff, chunks);
    };
    const auto status_with = [](const rb::Bytes& f, uint32_t max_tags) {
        ag4::ReaderOptions o;
        o.limits.max_tags_per_file = max_tags;
        const ag4::MemorySource s(f);
        try {
            ag4::read_aiff(s, o);
        } catch (const ag4::Failure& e) {
            return e.status();
        }
        return 0;
    };
    CHECK(status_of(file_with_runs(40)) == AG4_LIMIT_EXCEEDED);
    CHECK(status_of(file_with_runs(32)) == 0);       // the default limit is 32 exactly
    CHECK(status_of(file_with_runs(33)) == AG4_LIMIT_EXCEEDED);
    CHECK(status_with(file_with_runs(40), 40) == 0);
    CHECK(status_with(file_with_runs(40), 39) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("aiff reader: normal files stay below MaxMemoryPerHandle of 1 MiB") {
    const rb::Bytes tag = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T', 'i', 't', 'l'}), 0, 3));
    const rb::Bytes data = pcm(400, 2, 16);
    const std::vector<rb::Chunk> aiff{rb::comm(2, 400, 16, 44100), rb::ssnd(data), rb::text("NAME", "Title"), rb::text("AUTH", "Artist"),
                                      rb::comt({{100, 7, "first"}}), rb::id3(tag, true)};
    const rb::Bytes f = rb::file(rb::Form::Aiff, aiff);
    CHECK(read(f).tags.size() == 2);
    CHECK(status_at(f, 1 * ag4::Limits::kMiB) == 0);
    const rb::Bytes c = rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 400, 16, 44100, "NONE", "not compressed"), rb::ssnd(data),
                                                  rb::text("ANNO", "A note")});
    CHECK(read(c).format.version == 2);
    CHECK(status_at(c, 1 * ag4::Limits::kMiB) == 0);
}

TEST_CASE("aiff reader: the bytes a NUL cuts off a text are charged to MaxMemoryPerHandle, as the text itself would be (A2)") {
    const auto annos = [](char fill) {
        std::vector<rb::Chunk> chunks{rb::comm(1, 4, 16, 8000)};
        for (int i = 0; i < 8; ++i) chunks.push_back(rb::text("ANNO", std::string(512 * 1024, fill)));
        chunks.push_back(rb::ssnd(pcm(4, 1, 16)));
        return rb::file(rb::Form::Aiff, chunks);
    };
    CHECK(status_at(annos('a'), 1 * ag4::Limits::kMiB) == AG4_LIMIT_EXCEEDED);
    CHECK(status_at(annos('\0'), 1 * ag4::Limits::kMiB) == AG4_LIMIT_EXCEEDED);
    CHECK(status_at(annos('\0'), 64 * ag4::Limits::kMiB) == 0);
    // the comments of COMT: 14 comments of 65,534 bytes fit the held chunk alone
    std::vector<rb::CommentSpec> specs;
    for (uint32_t i = 0; i < 14; ++i) specs.push_back({i, 0, std::string(65534, '\0')});
    const rb::Bytes comments = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::comt(specs), rb::ssnd(pcm(4, 1, 16))});
    CHECK(status_at(comments, 1 * ag4::Limits::kMiB) == AG4_LIMIT_EXCEEDED);
    CHECK(status_at(comments, 64 * ag4::Limits::kMiB) == 0);
}

TEST_CASE("aiff reader: the one NUL of an FFmpeg file costs next to nothing against MaxMemoryPerHandle (A2)") {
    // FFmpeg ends an odd text with a NUL inside the chunk size: 400,000 bytes of NAME with one NUL stay below 1 MiB, and so do short values
    const std::string long_text = std::string(399999, 'a') + std::string(1, '\0');
    const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::text("NAME", long_text), rb::ssnd(pcm(4, 1, 16))});
    CHECK(status_at(f, 1 * ag4::Limits::kMiB) == 0);
    const rb::Bytes short_ones = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::text("NAME", std::string("abc\0", 4)), rb::text("ANNO", std::string("note\0x", 6)),
                                                           rb::comt({{1, 0, std::string("c\0", 2)}}), rb::ssnd(pcm(4, 1, 16))});
    CHECK(status_at(short_ones, 1 * ag4::Limits::kMiB) == 0);
    CHECK(ag4::field_values(read(short_ones), ag4::Field::Title) == std::vector<std::string>{"abc"});
}

TEST_CASE("aiff reader: a filler chunk in front of COMM is skipped (A1)") {
    const FileModel m = read(rb::file(rb::Form::Aiff, {rb::Chunk{"    ", rb::Bytes(10), {}}, rb::comm(1, 4, 16, 8000), rb::ssnd(pcm(4, 1, 16))}));
    CHECK(m.format.container == ag4::Container::Aiff);
    CHECK(warnings(m) == 0);
    CHECK(child(form(m), "    ")->state == Understanding::Understood);
}

TEST_CASE("aiff reader: a text value ends at the first NUL, the raw range keeps the whole chunk (A2)") {
    const FileModel m = read(rb::file(rb::Form::Aiff, {rb::comm(1, 4, 16, 8000), rb::text("NAME", std::string("Title\0", 6)),
                                                      rb::comt({rb::CommentSpec{7, 0, std::string("Note\0\0", 6)}}), rb::ssnd(pcm(4, 1, 16))}));
    const ag4::TagInstance& t = m.tags.at(0);
    CHECK(t.items.at(0).texts.at(0) == "Title");
    CHECK(t.items.at(0).raw.length == 8 + 6);
    CHECK(t.items.at(1).texts.at(0) == "Note");
    CHECK(t.items.at(1).raw.length == 8 + 6);
}
