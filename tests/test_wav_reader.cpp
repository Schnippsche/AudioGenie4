// SPDX-License-Identifier: LGPL-2.1-or-later
// The WAV reader (RIFF/WAVE, RIFX, RF64, BW64) on files of the builder (tests/support/riff_builder.hpp, written from the documents and checked
// against ffprobe).  Every expected value comes from the parameters the builder was given (sizes, counts, offsets computed from the chunk
// sizes), never from the reader.  Every model is checked for a consistent layout that covers every byte, consistent tags and valid ranges.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "digest/digest.hpp"
#include "formats/wav_reader.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/call_context.hpp"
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

constexpr uint64_t kHeader = 12;   // "RIFF", size, "WAVE"

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
}

FileModel read(const ag4::ByteSource& src) {
    ag4::ReaderOptions o;
    FileModel m = ag4::read_wav(src, o);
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

const LayoutNode& form(const FileModel& m, std::string_view name = "RIFF") {
    const LayoutNode* f = child(m.layout, name);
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

// An ADPCM fmt chunk (IMA ADPCM 0x0011, WAVEFORMATEX with cbSize 2: wSamplesPerBlock), mono 22,050 Hz, 4 bits, 256-byte blocks.
rb::Chunk fmt_ima() {
    rb::Bytes extra;
    extra.push_back(std::byte{0xF9});   // 505 samples per block
    extra.push_back(std::byte{0x01});
    return rb::fmt_ex(0x0011, 1, 22050, 11100, 256, 4, extra);
}

}  // namespace

TEST_CASE("wav reader: PCM 16 bit stereo 44,100 Hz") {
    const rb::Bytes pcm = rb::pcm_payload(1000, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 44100, 16), rb::data(pcm)};
    const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
    const FileModel m = read(f);
    CHECK(m.format.container == Container::Wav);
    CHECK(m.format.codec == Codec::Pcm);
    CHECK(m.format.raw_codec_id == 1);
    CHECK(m.format.confidence == 100);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.mode == ag4::ChannelMode::Stereo);
    CHECK(m.audio.bits_per_sample == 16);
    CHECK(m.audio.samples == pcm.size() / 4);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.bitrate_nominal == 1411200);
    CHECK(m.audio.bitrate_average == 1411200);
    const uint64_t data_payload = offset_of(chunks, 1) + 8;
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == data_payload);
    CHECK(m.audio_ranges.ranges[0].length == pcm.size());
    CHECK(m.audio_ranges.exact);
    CHECK(m.audio_ranges.limit == f.size());
    CHECK(m.tags.empty());
    CHECK(warnings(m) == 0);
    // the layout: the form with its header and the chunks; the data payload is "audio"
    const LayoutNode& riff = form(m);
    CHECK(riff.range.offset == 0);
    CHECK(riff.range.length == f.size());
    REQUIRE(riff.children.size() == 3);
    CHECK(riff.children[0].name == "header");
    CHECK(riff.children[0].range.length == kHeader);
    CHECK(riff.children[1].name == "fmt ");
    CHECK(riff.children[1].range.offset == offset_of(chunks, 0));
    CHECK(riff.children[1].range.length == stored(chunks[0]));
    const LayoutNode* audio = child(riff.children[2], "audio");
    REQUIRE(audio != nullptr);
    CHECK(audio->range.offset == data_payload);
    CHECK(audio->range.length == pcm.size());
}

TEST_CASE("wav reader: PCM 8 bit mono") {
    const rb::Bytes pcm = rb::pcm_payload(777, 1, 8);
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 11025, 8), rb::data(pcm)});
    const FileModel m = read(f);
    CHECK(m.audio.channels == 1);
    CHECK(m.audio.mode == ag4::ChannelMode::Mono);
    CHECK(m.audio.bits_per_sample == 8);
    CHECK(m.audio.samples == 777);
    CHECK(m.audio.bitrate_nominal == 11025 * 8);
    // 777 bytes: the data chunk has a pad byte, which belongs to the chunk in the layout
    const LayoutNode& data = form(m).children[2];
    CHECK(data.range.length == 8 + 777 + 1);
    REQUIRE(child(data, "pad") != nullptr);
    CHECK(child(data, "pad")->range.offset == data.range.offset + 8 + 777);
}

TEST_CASE("wav reader: the pad byte of an odd chunk in front of data") {
    const rb::Bytes pcm = rb::pcm_payload(10, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 48000, 16), rb::Chunk{"abcd", rb::Bytes(5, std::byte{7}), {}}, rb::data(pcm)};
    const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
    const FileModel m = read(f);
    const LayoutNode& riff = form(m);
    REQUIRE(riff.children.size() == 4);
    CHECK(riff.children[2].name == "abcd");
    CHECK(riff.children[2].range.length == 8 + 5 + 1);
    CHECK(riff.children[2].state == Understanding::Opaque);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 2) + 8);
    CHECK(m.audio.samples == 10);
}

TEST_CASE("wav reader: 24 bit WAVE_FORMAT_EXTENSIBLE with six channels") {
    const rb::Bytes pcm = rb::pcm_payload(100, 6, 24);
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_extensible(6, 96000, 24, 20, 0x3F, rb::ks_subformat(1)), rb::data(pcm)});
    const FileModel m = read(f);
    CHECK(m.format.codec == Codec::Pcm);
    CHECK(m.format.raw_codec_id == 0xFFFE);
    CHECK(m.audio.channels == 6);
    CHECK(m.audio.mode == ag4::ChannelMode::Multichannel);
    CHECK(m.audio.speaker_mask == 0x3F);
    CHECK(m.audio.bits_per_sample == 20);
    CHECK(m.audio.samples == 100);
    CHECK(m.audio.bitrate_nominal == 96000u * 18 * 8);
}

TEST_CASE("wav reader: IEEE float") {
    const rb::Bytes pcm(8 * 50, std::byte{0});
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 32, 3), rb::fact(50), rb::data(pcm)});
    const FileModel m = read(f);
    CHECK(m.format.codec == Codec::PcmFloat);
    CHECK(m.audio.bits_per_sample == 32);
    CHECK(m.audio.samples == 50);
    CHECK(m.audio.samples_exact);
}

TEST_CASE("wav reader: A-law with fact") {
    const rb::Bytes payload(300, std::byte{0xD5});
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8, 6), rb::fact(300), rb::data(payload)});
    const FileModel m = read(f);
    CHECK(m.format.codec == Codec::ALaw);
    CHECK(m.audio.samples == 300);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.bits_per_sample == 8);
    CHECK(m.diagnostics.entries().empty());
}

TEST_CASE("wav reader: IMA ADPCM with and without fact") {
    const rb::Bytes payload(512, std::byte{0x11});
    SECTION("with fact: the sample count of fact") {
        const rb::Bytes f = rb::file(rb::Form::Riff, {fmt_ima(), rb::fact(1010), rb::data(payload)});
        const FileModel m = read(f);
        CHECK(m.format.codec == Codec::Adpcm);
        CHECK(m.format.raw_codec_id == 0x11);
        CHECK(m.audio.bits_per_sample == 0);
        CHECK(m.audio.samples == 1010);
        CHECK(m.audio.samples_exact);
        CHECK(m.audio.bitrate_nominal == 11100 * 8);
        CHECK(warnings(m) == 0);
    }
    SECTION("without fact: unknown, a warning") {
        const rb::Bytes f = rb::file(rb::Form::Riff, {fmt_ima(), rb::data(payload)});
        const FileModel m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK_FALSE(m.audio.samples_exact);
        CHECK(has(m, Severity::Warning, "the required fact chunk is missing"));
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].length == payload.size());
    }
}

TEST_CASE("wav reader: MPEG Layer 3 and MPEG1WAVEFORMAT Layer 2 without frames: fmt and fact") {
    rb::Bytes payload(1253, std::byte{0});
    payload[0] = std::byte{0xFF};   // no run of frames (deviation 4): the specification's values, a warning
    SECTION("MPEGLAYER3WAVEFORMAT") {
        const std::vector<rb::Chunk> chunks{rb::fmt_mpeg3(2, 44100, 16000), rb::fact(1152 * 3), rb::data(payload)};
        const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
        const FileModel m = read(f);
        CHECK(m.format.codec == Codec::Mp3);
        CHECK(m.format.raw_codec_id == 0x55);
        CHECK(m.audio.samples == 1152 * 3);
        CHECK(m.audio.samples_exact);
        CHECK(m.audio.bits_per_sample == 0);
        CHECK(m.audio.bitrate_nominal == 128000);
        CHECK(m.audio.bitrate_average == 128000);
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 2) + 8);
        CHECK(m.audio_ranges.ranges[0].length == payload.size());
        CHECK(m.audio_ranges.exact);
        CHECK(m.format.version == 0);   // nothing from frames
        CHECK(has(m, Severity::Warning, "the data chunk holds no MPEG frames"));
        CHECK(warnings(m) == 1);
    }
    SECTION("MPEG1WAVEFORMAT with layer 2") {
        const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_mpeg1(2, 48000, 24000, 2), rb::fact(1152 * 2), rb::data(payload)});
        const FileModel m = read(f);
        CHECK(m.format.codec == Codec::Mp2);
        CHECK(m.format.raw_codec_id == 0x50);
        CHECK(m.audio.samples == 1152 * 2);
        CHECK(m.audio.bitrate_nominal == 192000);
        CHECK(has(m, Severity::Warning, "the data chunk holds no MPEG frames"));
    }
    SECTION("without fact: unknown, two warnings") {
        const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::data(rb::Bytes(5000, std::byte{0}))});
        const FileModel m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK_FALSE(m.audio.samples_exact);
        CHECK(has(m, Severity::Warning, "the data chunk holds no MPEG frames"));
        CHECK(has(m, Severity::Warning, "the required fact chunk is missing"));
    }
}

namespace mb = testsupport::mpegb;

TEST_CASE("wav reader: MPEG data: the frames give the properties, fact is a cross-check (deviation 4)") {
    SECTION("MPEGLAYER3WAVEFORMAT, CBR 128 kbit/s, 100 frames, a fact 4 x too large") {
        const rb::Bytes frames = mb::cbr(100, mb::FrameSpec{});
        const std::vector<rb::Chunk> chunks{rb::fmt_mpeg3(2, 44100, 16000), rb::fact(4 * 100 * 1152), rb::data(frames)};
        const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
        const FileModel m = read(f);
        CHECK(m.format.container == Container::Wav);
        CHECK(m.format.codec == Codec::Mp3);
        CHECK(m.format.raw_codec_id == 0x55);
        CHECK(m.format.version == 10);
        CHECK(m.format.layer == 3);
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.channels == 2);
        CHECK(m.audio.mode == ag4::ChannelMode::Stereo);
        CHECK(m.audio.samples == 100 * 1152);
        CHECK_FALSE(m.audio.samples_exact);   // as in an MP3 file: a CBR stream without a header frame is not walked, its size tells the frames
        CHECK(m.audio.bitrate_nominal == 128000);
        CHECK(m.audio.bitrate_average == 128000);
        CHECK_FALSE(m.audio.vbr);
        CHECK(m.audio.bits_per_sample == 0);
        CHECK(has(m, Severity::Info, "the fact chunk says 460800 samples, the MPEG frames 115200"));
        CHECK(warnings(m) == 0);
        // the ranges and the layout of the data chunk stay the payload
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 2) + 8);
        CHECK(m.audio_ranges.ranges[0].length == frames.size());
        CHECK(m.audio_ranges.exact);
        const LayoutNode* data = child(form(m), "data");
        REQUIRE(data != nullptr);
        REQUIRE(child(*data, "audio") != nullptr);
        CHECK(child(*data, "audio")->range.length == frames.size());
        // ExactFrameScan walks the frames, as in an MP3 file
        const ag4::MemorySource src(f);
        ag4::ReaderOptions o;
        o.exact_frame_scan = true;
        const FileModel exact = ag4::read_wav(src, o);
        CHECK(exact.audio.samples == 100 * 1152);
        CHECK(exact.audio.samples_exact);
    }
    SECTION("a fact within one frame of the frames: no diagnostic; no fact: none either") {
        const rb::Bytes frames = mb::cbr(100, mb::FrameSpec{});
        const FileModel near = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::fact(100 * 1152 - 1105), rb::data(frames)}));
        CHECK(near.audio.samples == 100 * 1152);
        CHECK(near.diagnostics.entries().empty());
        const FileModel none = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::data(frames)}));
        CHECK(none.audio.samples == 100 * 1152);
        CHECK(none.diagnostics.entries().empty());
    }
    SECTION("a Xing header frame with a LAME tag: frames, delay and padding") {
        const rb::Bytes audio = mb::cbr(200, mb::FrameSpec{});
        mb::XingSpec x;
        x.info = true;
        x.frames = 200;
        x.bytes = static_cast<uint32_t>(417 + audio.size());
        x.lame = true;
        x.delay = 576;
        x.padding = 1234;
        const rb::Bytes payload = mb::cat({mb::xing_frame(mb::FrameSpec{}, x), audio});
        const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::fact(1), rb::data(payload)}));
        CHECK(m.audio.samples == 200 * 1152);
        CHECK(m.audio.samples_exact);
        CHECK(m.audio.encoder_delay == 576);
        CHECK(m.audio.encoder_padding == 1234);
        CHECK(has(m, Severity::Info, "the fact chunk says 1 samples"));
    }
    SECTION("VBR frames: vbr and the average bit rate") {
        const std::vector<int> rates{128, 160, 96, 192, 112};
        std::vector<int> list;
        for (size_t i = 0; i < 300; ++i) list.push_back(rates[i % 5]);
        const rb::Bytes frames = mb::vbr(list, mb::FrameSpec{});
        const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::fact(300 * 1152), rb::data(frames)}));
        CHECK(m.audio.vbr);
        CHECK(m.audio.samples == 300 * 1152);
        CHECK(m.audio.samples_exact);   // walked
        CHECK(m.audio.bitrate_nominal == 128000);   // the first frame
        CHECK(m.audio.bitrate_average == static_cast<uint64_t>(frames.size()) * 8 * 44100 / (300 * 1152));   // bytes x 8 / duration
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("MPEG1WAVEFORMAT layer 2: Mp2 from the frames") {
        mb::FrameSpec l2;
        l2.layer = 2;
        l2.kbps = 192;
        l2.sample_rate = 48000;
        const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg1(2, 48000, 24000, 2), rb::fact(100 * 1152), rb::data(mb::cbr(100, l2))}));
        CHECK(m.format.codec == Codec::Mp2);
        CHECK(m.format.raw_codec_id == 0x50);
        CHECK(m.format.layer == 2);
        CHECK(m.audio.samples == 100 * 1152);
        CHECK(m.audio.bitrate_nominal == 192000);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("MPEG1WAVEFORMAT with several head layer bits: the frames decide") {
        const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg1(2, 44100, 16000, 6), rb::fact(100 * 1152), rb::data(mb::cbr(100, mb::FrameSpec{}))}));
        CHECK(m.format.codec == Codec::Mp3);
        CHECK(m.format.layer == 3);
        CHECK(m.audio.samples == 100 * 1152);
    }
    SECTION("fmt says 48,000 Hz and mono, the frames 44,100 Hz and stereo: the frames win") {
        const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg3(1, 48000, 16000), rb::fact(100 * 1152), rb::data(mb::cbr(100, mb::FrameSpec{}))}));
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.channels == 2);
        CHECK(has(m, Severity::Warning, "the fmt chunk says 48000 Hz, the MPEG frames 44100 Hz"));
        CHECK(has(m, Severity::Warning, "the fmt chunk says 1 channels, the MPEG frames 2"));
    }
    SECTION("the frames end with the data chunk: frames in a chunk behind it are not counted") {
        const rb::Bytes frames = mb::cbr(100, mb::FrameSpec{});
        const rb::Bytes more = mb::cbr(60, mb::FrameSpec{});
        const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::data(frames), rb::Chunk{"JUNK", more, {}}}));
        CHECK(m.audio.samples == 100 * 1152);
        // the same with a walk
        const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::data(frames), rb::Chunk{"JUNK", more, {}}});
        const ag4::MemorySource src(f);
        ag4::ReaderOptions o;
        o.exact_frame_scan = true;
        CHECK(ag4::read_wav(src, o).audio.samples == 100 * 1152);
    }
    SECTION("a wavl list with MPEG data keeps fact") {
        const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::fact(12345), rb::list("wavl", {rb::data(mb::cbr(100, mb::FrameSpec{}))})}));
        CHECK(m.audio.samples == 12345);
        CHECK(m.format.version == 0);
    }
}

TEST_CASE("wav reader: a fact chunk of a PCM file that differs is ignored") {
    const rb::Bytes pcm = rb::pcm_payload(200, 2, 16);
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::fact(999), rb::data(pcm)});
    const FileModel m = read(f);
    CHECK(m.audio.samples == 200);
    CHECK(m.audio.samples_exact);
    CHECK(has(m, Severity::Info, "the fact chunk says 999 samples"));
    CHECK(warnings(m) == 0);
}

TEST_CASE("wav reader: the block alignment of fmt divides the data, not channels x bytes") {
    // 16-bit stereo in blocks of 8 bytes (a block align the fmt chunk declares; RIFF 1991: duration = data bytes / wBlockAlign)
    const rb::Bytes payload(800, std::byte{1});
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_ex(1, 2, 44100, 44100 * 8, 8, 16, {}), rb::data(payload)});
    const FileModel m = read(f);
    CHECK(m.audio.samples == 100);
}

TEST_CASE("wav reader: block alignment 0 gives an unknown length") {
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_ex(1, 2, 44100, 176400, 0, 16, {}), rb::data(rb::Bytes(40, std::byte{0}))});
    const FileModel m = read(f);
    CHECK(m.audio.samples == 0);
    CHECK_FALSE(m.audio.samples_exact);
    CHECK(has(m, Severity::Warning, "block alignment is 0"));
}

TEST_CASE("wav reader: LIST/wavl with two data chunks and a slnt chunk") {
    const rb::Bytes a = rb::pcm_payload(30, 2, 16);
    const rb::Bytes b = rb::pcm_payload(20, 2, 16);
    const std::vector<rb::Chunk> inner{rb::data(a), rb::slnt(500), rb::data(b)};
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 44100, 16), rb::fact(30 + 500 + 20), rb::list("wavl", inner)};
    const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
    const FileModel m = read(f);
    CHECK(m.audio.samples == 30 + 500 + 20);
    CHECK(m.audio.samples_exact);
    const uint64_t list = offset_of(chunks, 2);
    const uint64_t first = list + 12;   // LIST header, "wavl"
    const uint64_t second = first + stored(inner[0]) + stored(inner[1]);
    REQUIRE(m.audio_ranges.ranges.size() == 2);
    CHECK(m.audio_ranges.ranges[0].offset == first + 8);
    CHECK(m.audio_ranges.ranges[0].length == a.size());
    CHECK(m.audio_ranges.ranges[1].offset == second + 8);
    CHECK(m.audio_ranges.ranges[1].length == b.size());
    CHECK(m.diagnostics.entries().empty());
    const LayoutNode* wavl = child(form(m), "LIST");
    REQUIRE(wavl != nullptr);
    CHECK(child(*wavl, "list type") != nullptr);
    CHECK(child(*wavl, "slnt") != nullptr);
    CHECK(child(*wavl, "data", 1) != nullptr);
}

TEST_CASE("wav reader: LIST/INFO with CSET in front of it and behind it") {
    const rb::Chunk info = rb::list("INFO", {rb::zstr("INAM", "\x80uro"), rb::zstr("IART", "Artist")});
    const rb::Bytes pcm = rb::pcm_payload(4, 1, 16);
    for (const bool cset_first : {true, false}) {
        const std::vector<rb::Chunk> chunks = cset_first ? std::vector<rb::Chunk>{rb::cset(1252), rb::fmt_pcm(1, 8000, 16), rb::data(pcm), info}
                                                         : std::vector<rb::Chunk>{rb::fmt_pcm(1, 8000, 16), rb::data(pcm), info, rb::cset(1252)};
        const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
        const FileModel m = read(f);
        REQUIRE(m.tags.size() == 1);
        const ag4::TagInstance& t = m.tags[0];
        CHECK(t.type == ag4::TagType::RiffInfo);
        CHECK(t.position == ag4::TagPosition::Inside);
        const uint64_t at = offset_of(chunks, cset_first ? 3 : 2);
        CHECK(t.range.offset == at);
        REQUIRE(t.items.size() == 2);
        CHECK(t.items[0].texts == std::vector<std::string>{"\xE2\x82\xAC" "uro"});   // CSET 1252: 0x80 is the euro sign
        CHECK(t.items[1].texts == std::vector<std::string>{"Artist"});
        const LayoutNode* list = child(form(m), "LIST");
        REQUIRE(list != nullptr);
        CHECK(list->state == Understanding::Understood);
        CHECK(child(*list, "INAM") != nullptr);
        CHECK(child(*list, "IART") != nullptr);
    }
    SECTION("without CSET: ISO 8859-1") {
        const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 16), rb::data(pcm), info});
        const FileModel m = read(f);
        REQUIRE(m.tags.size() == 1);
        CHECK(m.tags[0].items[0].texts == std::vector<std::string>{"\xC2\x80" "uro"});
    }
}

TEST_CASE("wav reader: RIFX is RIFF with big-endian numbers") {
    const rb::Bytes pcm = rb::pcm_payload(64, 2, 16, true);
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 22050, 16, 1, true), rb::data(pcm)};
    const rb::Bytes f = rb::file(rb::Form::Rifx, chunks);
    const FileModel m = read(f);
    CHECK(m.format.container == Container::Rifx);
    CHECK(m.audio.sample_rate == 22050);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.samples == 64);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 1) + 8);
    CHECK(child(m.layout, "RIFX") != nullptr);
}

TEST_CASE("wav reader: RF64 with 4 GiB + 2 bytes of data (a sparse source)") {
    const uint64_t data_size = (4ull << 30) + 2;
    const std::vector<rb::Chunk> chunks{rb::ds64(0, data_size, data_size / 4), rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", {}, 0xFFFFFFFFu}};
    rb::Bytes head = rb::file(rb::Form::Rf64, chunks);
    const uint64_t size = head.size() + data_size;
    // the form size in ds64: everything behind the 8 bytes of "RF64" and its size
    const rb::Chunk ds = rb::ds64(size - 8, data_size, data_size / 4);
    std::memcpy(head.data() + kHeader + 8, ds.payload.data(), ds.payload.size());
    const rb::SparseSource src(size, {{0, head}});
    const FileModel m = read(src);
    CHECK(m.format.container == Container::Rf64);
    CHECK(m.audio.samples == data_size / 4);
    CHECK(m.audio.samples_exact);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == head.size());
    CHECK(m.audio_ranges.ranges[0].length == data_size);
    CHECK(m.audio_ranges.exact);
    CHECK(m.audio_ranges.limit == size);
    CHECK(warnings(m) == 0);
    CHECK(form(m, "RF64").range.length == size);
}

TEST_CASE("wav reader: RF64 uses a ds64 value only for a size of -1") {
    const rb::Bytes pcm = rb::pcm_payload(100, 2, 16);
    // data says 400 bytes (not -1): ds64's 1,000 is not used
    const std::vector<rb::Chunk> chunks{rb::ds64(0, 1000, 250), rb::fmt_pcm(2, 44100, 16), rb::data(pcm)};
    rb::Bytes f = rb::file(rb::Form::Rf64, chunks);
    const rb::Chunk ds = rb::ds64(f.size() - 8, 1000, 250);
    std::memcpy(f.data() + kHeader + 8, ds.payload.data(), ds.payload.size());
    const FileModel m = read(f);
    CHECK(m.audio.samples == 100);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].length == pcm.size());
    CHECK(warnings(m) == 0);
}

TEST_CASE("wav reader: RF64 whose fact says -1 takes the sample count of ds64") {
    const rb::Bytes payload(512, std::byte{0x11});
    const std::vector<rb::Chunk> chunks{rb::ds64(0, 0, 4321), fmt_ima(), rb::fact(0xFFFFFFFFu), rb::data(payload)};
    rb::Bytes f = rb::file(rb::Form::Rf64, chunks);
    const rb::Chunk ds = rb::ds64(f.size() - 8, 0, 4321);
    std::memcpy(f.data() + kHeader + 8, ds.payload.data(), ds.payload.size());
    const FileModel m = read(f);
    CHECK(m.audio.samples == 4321);
    CHECK(m.audio.samples_exact);
}

TEST_CASE("wav reader: RF64 with a ds64 table entry for another chunk") {
    const rb::Bytes pcm = rb::pcm_payload(10, 2, 16);
    const rb::Chunk big{"abcd", rb::Bytes(6, std::byte{5}), 0xFFFFFFFFu};
    const std::vector<rb::Chunk> chunks{rb::ds64(0, 0, 0, {{"abcd", 6}}), rb::fmt_pcm(2, 44100, 16), big, rb::data(pcm)};
    rb::Bytes f = rb::file(rb::Form::Rf64, chunks);
    const rb::Chunk ds = rb::ds64(f.size() - 8, 0, 0, {{"abcd", 6}});
    std::memcpy(f.data() + kHeader + 8, ds.payload.data(), ds.payload.size());
    const FileModel m = read(f);
    CHECK(m.audio.samples == 10);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 3) + 8);
    const LayoutNode* abcd = child(form(m, "RF64"), "abcd");
    REQUIRE(abcd != nullptr);
    CHECK(abcd->range.length == 8 + 6);
    CHECK(warnings(m) == 0);
}

TEST_CASE("wav reader: RF64 without ds64: the -1 sizes are clamped") {
    const rb::Bytes pcm = rb::pcm_payload(25, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", pcm, 0xFFFFFFFFu}};
    const rb::Bytes f = rb::file(rb::Form::Rf64, chunks);
    const FileModel m = read(f);
    CHECK(m.format.container == Container::Rf64);
    CHECK(has(m, Severity::Warning, "the first chunk is not ds64"));
    CHECK(has(m, Severity::Warning, "runs past its container"));
    CHECK(m.audio.samples == 25);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].length == pcm.size());
    CHECK(form(m, "RF64").range.length == f.size());
}

TEST_CASE("wav reader: BW64 reads as RF64, the third ds64 value is a dummy") {
    const rb::Bytes pcm = rb::pcm_payload(40, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::ds64(0, pcm.size(), 77777), rb::fmt_pcm(2, 48000, 16), rb::Chunk{"data", pcm, 0xFFFFFFFFu}};
    rb::Bytes f = rb::file(rb::Form::Bw64, chunks);
    const rb::Chunk ds = rb::ds64(f.size() - 8, pcm.size(), 77777);
    std::memcpy(f.data() + kHeader + 8, ds.payload.data(), ds.payload.size());
    const FileModel m = read(f);
    CHECK(m.format.container == Container::Bw64);
    CHECK(m.audio.samples == 40);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].length == pcm.size());
    CHECK(warnings(m) == 0);
    CHECK(child(m.layout, "BW64") != nullptr);
}

TEST_CASE("wav reader: BW64 whose fact says -1: the dummy is no sample count") {
    const rb::Bytes payload(512, std::byte{0x11});
    const std::vector<rb::Chunk> chunks{rb::ds64(0, 0, 4321), fmt_ima(), rb::fact(0xFFFFFFFFu), rb::data(payload)};
    rb::Bytes f = rb::file(rb::Form::Bw64, chunks);
    const rb::Chunk ds = rb::ds64(f.size() - 8, 0, 4321);
    std::memcpy(f.data() + kHeader + 8, ds.payload.data(), ds.payload.size());
    const FileModel m = read(f);
    CHECK(m.audio.samples == 0);
    CHECK_FALSE(m.audio.samples_exact);
    CHECK(has(m, Severity::Warning, "BW64 has no sample count"));
}

TEST_CASE("wav reader: an ID3v2 tag of odd size in front of the form") {
    const rb::Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T', 'i', 't', 'l'}), 0, 3));
    REQUIRE(id3.size() % 2 == 1);
    const rb::Bytes pcm = rb::pcm_payload(9, 1, 8);   // odd: a pad byte
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(1, 8000, 8), rb::data(pcm), rb::list("INFO", {rb::zstr("INAM", "x")})};
    const rb::Bytes f = cat({id3, rb::file(rb::Form::Riff, chunks)});
    const FileModel m = read(f);
    REQUIRE(m.tags.size() == 2);
    CHECK(m.tags[0].type == ag4::TagType::Id3v2_3);
    CHECK(m.tags[0].position == ag4::TagPosition::Start);
    CHECK(m.tags[0].items[0].texts == std::vector<std::string>{"Titl"});
    CHECK(m.tags[1].type == ag4::TagType::RiffInfo);
    CHECK(m.tags[1].range.offset == offset_of(chunks, 2, id3.size()));   // the pad bytes count from the chunks, not from the file
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 1, id3.size()) + 8);
    CHECK(m.audio.samples == 9);
    REQUIRE(m.layout.children.size() == 2);
    CHECK(m.layout.children[0].name == "id3v2");
    CHECK(m.layout.children[0].range.length == id3.size());
    CHECK(m.layout.children[1].name == "RIFF");
    CHECK(m.layout.children[1].range.offset == id3.size());
}

TEST_CASE("wav reader: the id3 chunk") {
    const rb::Bytes png = text_bytes("\x89PNG\r\n\x1a\nPNGDATA");
    rb::Bytes frames = ib::frame("TIT2", ib::b({0, 'C', 'h', 'u', 'n', 'k'}), 0, 3);
    ib::put(frames, ib::frame("APIC", cat({ib::b({0}), text_bytes("image/png"), ib::b({0, 3, 0}), png}), 0, 3));
    const rb::Bytes tag = ib::tag_bytes(3, 0, frames, 3);
    const rb::Bytes pcm = rb::pcm_payload(4, 1, 16);
    for (const bool upper : {false, true}) {
        const std::vector<rb::Chunk> chunks{rb::fmt_pcm(1, 8000, 16), rb::data(pcm), rb::id3(tag, upper)};
        const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
        const FileModel m = read(f);
        REQUIRE(m.tags.size() == 1);
        const ag4::TagInstance& t = m.tags[0];
        CHECK(t.type == ag4::TagType::Id3v2InContainer);
        CHECK(t.position == ag4::TagPosition::Inside);
        CHECK(t.version_major == 3);
        CHECK(t.version_minor == 0);
        CHECK(t.range.offset == offset_of(chunks, 2) + 8);
        CHECK(t.range.length == tag.size());
        CHECK(t.items[0].texts == std::vector<std::string>{"Chunk"});
        REQUIRE(m.pictures.size() == 1);
        CHECK(m.pictures[0].tag_index == 0);
        CHECK(m.pictures[0].tag_id == t.id);
        CHECK(m.pictures[0].mime == "image/png");
        const LayoutNode* chunk = child(form(m), upper ? "ID3 " : "id3 ");
        REQUIRE(chunk != nullptr);
        CHECK(chunk->state == Understanding::Understood);
        CHECK(child(*chunk, "id3v2") != nullptr);
    }
    SECTION("a chunk that holds no ID3v2 tag: an opaque leaf and a warning") {
        const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 16), rb::data(pcm), rb::id3(rb::Bytes(20, std::byte{1}))});
        const FileModel m = read(f);
        CHECK(m.tags.empty());
        CHECK(has(m, Severity::Warning, "holds no ID3v2 tag"));
        CHECK(child(form(m), "id3 ")->state == Understanding::Opaque);
    }
    SECTION("a tag larger than its chunk is not read") {
        rb::Bytes cut(tag.begin(), tag.end() - 4);
        const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 16), rb::data(pcm), rb::id3(cut)});
        const FileModel m = read(f);
        CHECK(m.tags.empty());
        CHECK(has(m, Severity::Warning, "is larger than the chunk"));
    }
}

TEST_CASE("wav reader: bext, cart and DISP are tags") {
    rb::BextSpec b;
    b.description = "A description";
    b.originator = "Originator";
    rb::CartSpec c;
    c.title = "Cart title";
    const rb::Bytes pcm = rb::pcm_payload(4, 1, 16);
    const std::vector<rb::Chunk> chunks{rb::bext(b), rb::fmt_pcm(1, 8000, 16), rb::data(pcm), rb::cart(c), rb::disp(1, text_bytes(std::string("Shown\0", 6)))};
    const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
    const FileModel m = read(f);
    REQUIRE(m.tags.size() == 3);
    CHECK(m.tags[0].type == ag4::TagType::RiffBext);
    CHECK(m.tags[0].range.offset == offset_of(chunks, 0) + 8);
    CHECK(m.tags[0].items[0].key == "Description");
    CHECK(m.tags[0].items[0].texts == std::vector<std::string>{"A description"});
    CHECK(m.tags[1].type == ag4::TagType::RiffCart);
    CHECK(m.tags[1].range.offset == offset_of(chunks, 3) + 8);
    CHECK(m.tags[2].type == ag4::TagType::RiffDisp);
    CHECK(m.tags[2].items[0].texts == std::vector<std::string>{"Shown"});
    CHECK(m.tags[0].id == 1);   // assign_ids ran
    CHECK(child(form(m), "bext")->state == Understanding::Understood);
}

TEST_CASE("wav reader: zeros behind the chunks end the walk after one read") {
    const rb::Bytes pcm = rb::pcm_payload(16, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 44100, 16), rb::data(pcm)};
    const uint64_t zeros = 1 << 20;
    const rb::Bytes body = rb::file(rb::Form::Riff, chunks);
    rb::Bytes f = rb::file(rb::Form::Riff, chunks, static_cast<uint32_t>(body.size() - 8 + zeros));
    f.resize(f.size() + zeros, std::byte{0});
    const ag4::MemorySource mem(f);
    const ag4::CountingSource counting(mem);
    ag4::ReaderOptions o;
    o.source_is_cached = true;   // every read reaches the counting source
    const FileModel m = ag4::read_wav(counting, o);
    check_model(m, f.size());
    CHECK(counting.bytes() < 200);   // the leading-tag check, the header, three chunk headers and fmt: never the zeros
    const LayoutNode* bad = child(form(m), "unreadable chunks");
    REQUIRE(bad != nullptr);
    CHECK(bad->state == Understanding::Damaged);
    CHECK(bad->range.offset == body.size());
    CHECK(bad->range.length == zeros);
    CHECK(has(m, Severity::Warning, "are no chunks"));
    CHECK(m.audio.samples == 16);
}

// Deviation 8 (owner, 2026-10-10): the RIFF forms read chunk IDs with the IFF alphabet (printable ASCII 0x20-0x7E), because the "_PMX"
// chunk of Adobe's XMP specification (part 3) is outside the 1991 RIFF alphabet.
TEST_CASE("wav reader: an _PMX chunk (XMP) between fmt and data is an understood leaf") {
    const rb::Bytes pcm = rb::pcm_payload(100, 2, 16);
    const std::string xmp = "<?xpacket begin='' id='W5M0MpCehiHzreSzNTczkc9d'?><x:xmpmeta xmlns:x='adobe:ns:meta/'/><?xpacket end='w'?>";
    const rb::Chunk pmx{"_PMX", text_bytes(xmp), {}};   // an odd or even length: the pad byte is handled by the builder
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 44100, 16), pmx, rb::data(pcm)};
    const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
    const FileModel m = read(f);
    CHECK(m.audio.samples == 100);
    CHECK(m.audio.samples_exact);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 2) + 8);
    CHECK(m.audio_ranges.ranges[0].length == pcm.size());
    CHECK(m.tags.empty());   // no XMP codec: a layout leaf, no tag
    const LayoutNode* leaf = child(form(m), "_PMX");
    REQUIRE(leaf != nullptr);
    CHECK(leaf->state == Understanding::Understood);
    CHECK(leaf->range.offset == offset_of(chunks, 1));
    CHECK(leaf->range.length == stored(chunks[1]));
    CHECK(child(form(m), "unreadable chunks") == nullptr);
    CHECK(warnings(m) == 0);
}

TEST_CASE("wav reader: chunk IDs with a control byte, NUL or 0x7F still end the walk") {
    const rb::Bytes pcm = rb::pcm_payload(8, 1, 16);
    const rb::Chunk info = rb::list("INFO", {rb::zstr("INAM", "Hidden")});
    const std::string ids[] = {std::string("a\x01" "bc", 4), std::string("ab\0d", 4), std::string("ab\x7f" "d", 4), std::string("ab\xe9" "d", 4)};
    for (const std::string& id : ids) {
        CAPTURE(id);
        const std::vector<rb::Chunk> chunks{rb::fmt_pcm(1, 8000, 16), rb::data(pcm), rb::Chunk{id, rb::Bytes(4, std::byte{1}), {}}, info};
        const FileModel m = read(rb::file(rb::Form::Riff, chunks));
        CHECK(m.audio.samples == 8);
        CHECK(m.tags.empty());   // the INFO list behind the bad ID is never reached
        const LayoutNode* bad = child(form(m), "unreadable chunks");
        REQUIRE(bad != nullptr);
        CHECK(bad->state == Understanding::Damaged);
        CHECK(bad->range.offset == offset_of(chunks, 2));
        CHECK(has(m, Severity::Warning, "are no chunks"));
    }
}

TEST_CASE("wav reader: an INFO subchunk with an ID like I_AB is read") {
    const rb::Bytes pcm = rb::pcm_payload(8, 1, 16);
    const rb::Chunk info = rb::list("INFO", {rb::zstr("INAM", "Name"), rb::zstr("I_AB", "Odd id"), rb::zstr("IART", "Artist")});
    const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 16), rb::data(pcm), info}));
    REQUIRE(m.tags.size() == 1);
    REQUIRE(m.tags[0].items.size() == 3);
    CHECK(m.tags[0].items[1].key == "I_AB");
    CHECK(m.tags[0].items[1].texts == std::vector<std::string>{"Odd id"});
    CHECK(m.tags[0].items[2].texts == std::vector<std::string>{"Artist"});   // the walk went on behind it
    CHECK(m.tags[0].damaged == false);
}

TEST_CASE("wav reader: bytes behind the RIFF chunk that are no tag are one opaque leaf") {
    const rb::Bytes pcm = rb::pcm_payload(16, 2, 16);
    const rb::Bytes riff = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm)});
    rb::Bytes tail(128, std::byte{0});
    std::memcpy(tail.data(), "TAX", 3);   // no ID3v1 tag
    const rb::Bytes f = cat({riff, tail});
    const FileModel m = read(f);
    CHECK(m.tags.empty());
    const LayoutNode* behind = child(m.layout, "data behind the container");
    REQUIRE(behind != nullptr);
    CHECK(behind->state == Understanding::Opaque);
    CHECK(behind->range.offset == riff.size());
    CHECK(behind->range.length == 128);
    CHECK(has(m, Severity::Info, "128 bytes behind the RIFF chunk are no tags"));
    CHECK(m.audio_ranges.limit == riff.size());
}

namespace {

// An ID3v1 tag (ID3v1 1.0: "TAG", title, artist, album 30 bytes each, year 4, comment 30, genre) with `title` and `year`.
rb::Bytes id3v1_tag(std::string_view title, std::string_view year = "1984") {
    rb::Bytes b(128, std::byte{0});
    std::memcpy(b.data(), "TAG", 3);
    std::memcpy(b.data() + 3, title.data(), title.size());
    std::memcpy(b.data() + 93, year.data(), year.size());
    b[127] = std::byte{255};
    return b;
}

// Lyrics3 v2 with one field IND ("00", 2 bytes): "LYRICSBEGIN", the fields, the size of both in six digits, "LYRICS200".
rb::Bytes lyrics3v2_tag() {
    const std::string body = "LYRICSBEGININD00002" "00";
    return text_bytes(body + "0000" + std::to_string(body.size()) + "LYRICS200");
}

// An APE tag (APEv2 with header and footer) with one item Title = `title`.
rb::Bytes ape_tag(std::string_view title) {
    rb::Bytes item;
    const uint32_t n = static_cast<uint32_t>(title.size());
    for (int i = 0; i < 4; ++i) item.push_back(static_cast<std::byte>((n >> (8 * i)) & 0xFF));
    for (int i = 0; i < 4; ++i) item.push_back(std::byte{0});
    const rb::Bytes key = text_bytes("Title");
    item.insert(item.end(), key.begin(), key.end());
    item.push_back(std::byte{0});
    const rb::Bytes value = text_bytes(title);
    item.insert(item.end(), value.begin(), value.end());
    auto block = [&](bool header) {
        rb::Bytes b = text_bytes("APETAGEX");
        const uint32_t fields[4] = {2000, static_cast<uint32_t>(item.size() + 32), 1, 0x80000000u | (header ? 0x20000000u : 0u)};
        for (uint32_t v : fields)
            for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        b.resize(32, std::byte{0});
        return b;
    };
    return cat({block(true), item, block(false)});
}

std::string title_of(const FileModel& m) {
    const std::vector<std::string> v = ag4::field_values(m, ag4::Field::Title);
    return v.empty() ? std::string() : v.front();
}

}  // namespace

TEST_CASE("wav reader: trailing tags behind the RIFF chunk are read (deviation 1)") {
    const rb::Bytes pcm = rb::pcm_payload(16, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 44100, 16), rb::data(pcm)};
    const rb::Bytes riff = rb::file(rb::Form::Riff, chunks);
    SECTION("an ID3v1 tag directly behind the form") {
        const rb::Bytes f = cat({riff, id3v1_tag("Behind", "1999")});
        const FileModel m = read(f);
        REQUIRE(m.tags.size() == 1);
        CHECK(m.tags[0].type == ag4::TagType::Id3v1);
        CHECK(m.tags[0].position == ag4::TagPosition::End);
        CHECK(m.tags[0].range.offset == riff.size());
        CHECK(m.tags[0].range.length == 128);
        CHECK(title_of(m) == "Behind");
        CHECK(ag4::field_values(m, ag4::Field::Year) == std::vector<std::string>{"1999"});
        CHECK(child(m.layout, "data behind the container") == nullptr);
        const LayoutNode* tag = child(m.layout, "id3v1");
        REQUIRE(tag != nullptr);
        CHECK(tag->range.offset == riff.size());
        CHECK(m.layout.children.back().name == "id3v1");   // behind the form node
        CHECK(warnings(m) == 0);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("bytes that are no tag, then APE, Lyrics3 v2 and ID3v1") {
        const rb::Bytes junk(77, std::byte{3});
        const rb::Bytes ape = ape_tag("From APE");
        const rb::Bytes lyrics = lyrics3v2_tag();
        const rb::Bytes f = cat({riff, junk, ape, lyrics, id3v1_tag("From ID3v1")});
        const FileModel m = read(f);
        REQUIRE(m.tags.size() == 3);
        CHECK(m.tags[0].type == ag4::TagType::Ape2);
        CHECK(m.tags[0].range.offset == riff.size() + 77);
        CHECK(m.tags[1].type == ag4::TagType::Lyrics3v2);
        CHECK(m.tags[1].range.offset == riff.size() + 77 + ape.size());
        CHECK(m.tags[2].type == ag4::TagType::Id3v1);
        CHECK(title_of(m) == "From APE");   // APE before ID3v1
        const LayoutNode* behind = child(m.layout, "data behind the container");
        REQUIRE(behind != nullptr);
        CHECK(behind->range.offset == riff.size());
        CHECK(behind->range.length == 77);
        CHECK(has(m, Severity::Info, "77 bytes behind the RIFF chunk are no tags"));
        // the layout: the form, the bytes behind it, the three tags
        REQUIRE(m.layout.children.size() == 5);
        CHECK(m.layout.children[0].name == "RIFF");
        CHECK(m.layout.children[2].name == "ape");
        CHECK(m.layout.children[3].name == "lyrics3v2");
        CHECK(m.layout.children[4].name == "id3v1");
    }
    SECTION("an ID3v1 tag inside the form is not looked for: the tags start behind it") {
        // the RIFF size covers 128 bytes of a JUNK chunk whose last 128 bytes look like an ID3v1 tag, and the file ends with the form
        rb::Bytes junk_payload(200, std::byte{0});
        const rb::Bytes tag = id3v1_tag("Inside");
        std::copy(tag.begin(), tag.end(), junk_payload.end() - 128);
        const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm), rb::Chunk{"JUNK", junk_payload, {}}});
        const FileModel m = read(f);
        CHECK(m.tags.empty());
        CHECK(title_of(m).empty());
    }
    SECTION("an ID3v1 tag that begins in front of the form end is not accepted") {
        // the RIFF size says the form ends 1 byte into the "TAG" block: the block is not a tag behind the container
        rb::Bytes f = cat({riff, id3v1_tag("Across")});
        const uint32_t size = static_cast<uint32_t>(riff.size() - 8 + 1);
        for (int i = 0; i < 4; ++i) f[4 + static_cast<size_t>(i)] = static_cast<std::byte>((size >> (8 * i)) & 0xFF);
        const FileModel m = read(f);
        CHECK(m.tags.empty());
        const LayoutNode* behind = child(m.layout, "data behind the container");
        REQUIRE(behind != nullptr);
        CHECK(behind->range.offset == riff.size() + 1);
        CHECK(behind->range.length == 127);
    }
    SECTION("the trailing tags count against max_tags_per_file with the tags in front of and inside the form") {
        const rb::Bytes info_riff = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm), rb::list("INFO", {rb::zstr("INAM", "A")})});
        const rb::Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3));
        const rb::Bytes f = cat({id3, info_riff, ape_tag("B"), id3v1_tag("C")});
        const ag4::MemorySource src(f);
        ag4::ReaderOptions o;
        o.limits.max_tags_per_file = 4;
        CHECK(ag4::read_wav(src, o).tags.size() == 4);
        o.limits.max_tags_per_file = 3;
        CHECK_THROWS_AS(ag4::read_wav(src, o), ag4::Failure);
    }
}

TEST_CASE("wav reader: INFO wins over a trailing ID3v1 tag, which fills in without INFO") {
    const rb::Bytes pcm = rb::pcm_payload(16, 2, 16);
    const rb::Bytes with_info = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm), rb::list("INFO", {rb::zstr("INAM", "A")})});
    CHECK(title_of(read(cat({with_info, id3v1_tag("B")}))) == "A");
    const rb::Bytes without = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm)});
    CHECK(title_of(read(cat({without, id3v1_tag("B")}))) == "B");
}

TEST_CASE("wav reader: a trailing ID3v1 tag changes neither the ranges nor the digest") {
    const rb::Bytes pcm = rb::pcm_payload(1000, 2, 16);
    const rb::Bytes riff = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm)});
    const rb::Bytes tagged = cat({riff, id3v1_tag("Title")});
    const FileModel plain = read(riff);
    const FileModel with_tag = read(tagged);
    REQUIRE(plain.audio_ranges.ranges.size() == 1);
    REQUIRE(with_tag.audio_ranges.ranges.size() == 1);
    CHECK(with_tag.audio_ranges.ranges[0].offset == plain.audio_ranges.ranges[0].offset);
    CHECK(with_tag.audio_ranges.ranges[0].length == plain.audio_ranges.ranges[0].length);
    CHECK(with_tag.audio_ranges.limit == plain.audio_ranges.limit);
    CHECK(with_tag.audio.samples == plain.audio.samples);
    // the digest is the hash of the bytes of the ranges (concept 8): the same ranges over the same bytes
    const ag4::MemorySource a(riff), b(tagged);
    ag4::CallContext context(nullptr);
    CHECK(ag4::hash_ranges(a, plain.audio_ranges.ranges, ag4::DigestAlgorithm::Md5, 4096, context) ==
          ag4::hash_ranges(b, with_tag.audio_ranges.ranges, ag4::DigestAlgorithm::Md5, 4096, context));
}

TEST_CASE("wav reader: a RIFF size past the end of the file is clamped") {
    const rb::Bytes pcm = rb::pcm_payload(16, 2, 16);
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm)}, 1000000);
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "runs past the end of the file"));
    CHECK(form(m).range.length == f.size());
    CHECK(m.audio.samples == 16);
    CHECK(m.audio_ranges.limit == f.size());
}

TEST_CASE("wav reader: a cut file whose RIFF size runs past its end: the ID3v1 tag at the end is read") {
    // as a file of the library has it (MP3 frames in WAVE, cut by a download, tagged afterwards by a program that took it for an MP3 file)
    const rb::Bytes pcm = rb::pcm_payload(100, 2, 16);
    const rb::Bytes tag = testsupport::mpegb::id3v1();
    REQUIRE(tag.size() == 128);
    const auto cut_file = [](std::vector<rb::Chunk> chunks, const rb::Bytes& behind) { return cat({rb::file(rb::Form::Riff, chunks, 1000000), behind}); };
    const auto id3v1_tags = [](const FileModel& m) {
        size_t n = 0;
        for (const ag4::TagInstance& t : m.tags) n += t.type == ag4::TagType::Id3v1 ? 1 : 0;
        return n;
    };
    SECTION("behind the cut data chunk: a tag, and no audio") {
        const rb::Bytes f = cut_file({rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", pcm, 900000}}, tag);
        const FileModel m = read(f);
        CHECK(id3v1_tags(m) == 1);
        CHECK(has(m, Severity::Warning, "runs past the end of the file"));
        CHECK(form(m).range.length == f.size() - 128);
        CHECK(m.audio.samples == 100);
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].end() == f.size() - 128);
        CHECK(m.audio_ranges.ranges[0].length == pcm.size());
    }
    SECTION("behind a complete data chunk") {
        const rb::Bytes f = cut_file({rb::fmt_pcm(2, 44100, 16), rb::data(pcm)}, tag);
        const FileModel m = read(f);
        CHECK(id3v1_tags(m) == 1);
        CHECK(form(m).range.length == f.size() - 128);
        CHECK(m.audio.samples == 100);
    }
    SECTION("bytes a complete chunk claims are no tag") {
        const FileModel m = read(cut_file({rb::fmt_pcm(2, 44100, 16), rb::data(cat({pcm, tag}))}, {}));
        CHECK(id3v1_tags(m) == 0);
        CHECK(m.audio.samples == 132);
    }
    SECTION("a form that ends with the file claims its bytes: no tag, although the data chunk is cut") {
        const FileModel m = read(rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", cat({pcm, tag}), 900000}}));
        CHECK(id3v1_tags(m) == 0);
        CHECK(m.audio.samples == 132);
    }
    SECTION("no tag: nothing is cut off") {
        const FileModel m = read(cut_file({rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", cat({pcm, rb::Bytes(128, std::byte{1})}), 900000}}, {}));
        CHECK(m.tags.empty());
        CHECK(m.audio.samples == 132);
    }
}

TEST_CASE("wav reader: a data size past the RIFF chunk is clamped to the RIFF chunk") {
    const rb::Bytes pcm = rb::pcm_payload(16, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", pcm, pcm.size() + 1000}};
    const rb::Bytes riff = rb::file(rb::Form::Riff, chunks);
    // 600 more bytes in the file, behind the RIFF chunk: the data chunk ends with the RIFF chunk, not with the file
    const rb::Bytes f = cat({riff, rb::Bytes(600, std::byte{3})});
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "runs past its container"));
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].end() == riff.size());
    CHECK(m.audio.samples == 16);
    CHECK(child(m.layout, "data behind the container") != nullptr);
}

TEST_CASE("wav reader: a data chunk of size 0") {
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data({})});
    const FileModel m = read(f);
    CHECK(m.audio.samples == 0);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio_ranges.ranges.empty());
    CHECK(warnings(m) == 0);
}

TEST_CASE("wav reader: the first of two data chunks counts") {
    const rb::Bytes a = rb::pcm_payload(12, 2, 16);
    const rb::Bytes b = rb::pcm_payload(30, 2, 16);
    const std::vector<rb::Chunk> chunks{rb::fmt_pcm(2, 44100, 16), rb::data(a), rb::data(b), rb::fmt_pcm(1, 8000, 8)};
    const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
    const FileModel m = read(f);
    CHECK(m.audio.samples == 12);
    CHECK(m.audio.sample_rate == 44100);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == offset_of(chunks, 1) + 8);
    CHECK(has(m, Severity::Warning, "a second data chunk"));
    CHECK(has(m, Severity::Warning, "a second fmt chunk"));
}

TEST_CASE("wav reader: invalid structures") {
    const rb::Bytes pcm = rb::pcm_payload(4, 1, 16);
    CHECK(status_of(rb::file(rb::Form::Riff, {rb::data(pcm), rb::fmt_pcm(1, 8000, 16)})) == AG4_INVALID_STRUCTURE);   // data in front of fmt
    CHECK(status_of(rb::file(rb::Form::Riff, {rb::list("wavl", {rb::data(pcm)}), rb::fmt_pcm(1, 8000, 16)})) == AG4_INVALID_STRUCTURE);
    CHECK(status_of(rb::file(rb::Form::Riff, {rb::data(pcm)})) == AG4_INVALID_STRUCTURE);                              // no fmt
    CHECK(status_of(rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 16)})) == AG4_INVALID_STRUCTURE);                   // no wave data
    CHECK(status_of(rb::file(rb::Form::Riff, {rb::fmt_pcm(0, 8000, 16), rb::data(pcm)})) == AG4_INVALID_STRUCTURE);    // fmt refused
    CHECK(status_of(rb::file(rb::Form::Aiff, {rb::comm(1, 0, 16, 8000)})) == AG4_UNSUPPORTED_FORMAT);
    rb::Bytes not_wave = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 16), rb::data(pcm)});
    std::memcpy(not_wave.data() + 8, "AVI ", 4);
    CHECK(status_of(not_wave) == AG4_UNSUPPORTED_FORMAT);
    CHECK(status_of(text_bytes("RIFF")) == AG4_UNSUPPORTED_FORMAT);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// MaxMemoryPerHandle (concept 7.1): the estimate of what the reader keeps
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// read_wav with limits.max_memory_per_handle = `limit`: 0 for a model (checked as every model is) or the status of the Failure.
int status_at(const rb::Bytes& b, uint64_t limit) {
    ag4::ReaderOptions o;
    o.limits.max_memory_per_handle = limit;
    const ag4::MemorySource s(b);
    try {
        check_model(ag4::read_wav(s, o), b.size());
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return 0;
}

// The charge of one layout node (container_tags.hpp layout_node_memory).
uint64_t node_charge(std::string_view name) { return ag4::memory_bytes<LayoutNode>() + name.size(); }

}  // namespace

TEST_CASE("wav reader: LIST chunks of many empty subchunks exceed MaxMemoryPerHandle (the review finding of M2.6c)") {
    // 8 LISTs of 8,000 empty subchunks: 512 KB of file, 64,000 chunks of a walk and as many layout nodes (more than 200 bytes each in either build).
    // Without the memory budget the reader kept them all and returned a model; 1 MiB, the smallest value the option takes, is set explicitly.
    const std::vector<rb::Chunk> empty(8000, rb::Chunk{"abcd", {}, {}});
    std::vector<rb::Chunk> chunks{rb::fmt_pcm(1, 8000, 8), rb::data(rb::pcm_payload(4, 1, 8))};
    for (int i = 0; i < 8; ++i) chunks.push_back(rb::list("adtl", empty));
    const rb::Bytes f = rb::file(rb::Form::Riff, chunks);
    CHECK(f.size() < 600000);
    CHECK(status_at(f, 1 * ag4::Limits::kMiB) == AG4_LIMIT_EXCEEDED);
    CHECK(status_at(f, 64 * ag4::Limits::kMiB) == 0);
    // the data chunks of a wavl list, each a range of the model
    std::vector<rb::Chunk> data(8000, rb::data(rb::pcm_payload(1, 1, 8)));
    const rb::Bytes w = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), rb::fact(8000), rb::list("wavl", data)});
    CHECK(status_at(w, 1 * ag4::Limits::kMiB) == AG4_LIMIT_EXCEEDED);
    CHECK(status_at(w, 64 * ag4::Limits::kMiB) == 0);
}

TEST_CASE("wav reader: more tag chunks than MaxTagsPerFile is LimitExceeded") {
    // bext and id3 chunks alternating with unknown chunks: one tag each
    const rb::Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3));
    rb::BextSpec bext;
    bext.description = "D";
    const auto file_with_tags = [&](int tags) {
        std::vector<rb::Chunk> chunks{rb::fmt_pcm(1, 8000, 8), rb::data(rb::pcm_payload(4, 1, 8))};
        for (int i = 0; i < tags; ++i) {
            chunks.push_back(i % 2 == 0 ? rb::bext(bext) : rb::id3(id3));
            chunks.push_back(rb::Chunk{"abcd", {}, {}});
        }
        return rb::file(rb::Form::Riff, chunks);
    };
    const auto status_with = [](const rb::Bytes& f, uint32_t max_tags) {
        ag4::ReaderOptions o;
        o.limits.max_tags_per_file = max_tags;
        const ag4::MemorySource s(f);
        try {
            ag4::read_wav(s, o);
        } catch (const ag4::Failure& e) {
            return e.status();
        }
        return 0;
    };
    CHECK(status_of(file_with_tags(40)) == AG4_LIMIT_EXCEEDED);
    CHECK(status_of(file_with_tags(32)) == 0);       // the default limit is 32 exactly
    CHECK(status_of(file_with_tags(33)) == AG4_LIMIT_EXCEEDED);
    CHECK(status_with(file_with_tags(40), 40) == 0);
    CHECK(status_with(file_with_tags(40), 39) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("wav reader: the memory estimate of a small file, up to MaxMemoryPerHandle exactly") {
    // fmt and data (4 bytes): the two chunks of the walk; the layout nodes file, RIFF, header, fmt , data with header and audio; the payload of
    // data and the audio range
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), rb::data(rb::pcm_payload(4, 1, 8))});
    CHECK(read(f).diagnostics.entries().empty());
    const uint64_t total = 2 * ag4::memory_bytes<ag4::RiffChunk>() + node_charge("file") + node_charge("RIFF") + node_charge("header") +
                           node_charge("fmt ") + node_charge("data") + node_charge("header") + node_charge("audio") +
                           2 * ag4::memory_bytes<ag4::ByteRange>();
    CHECK(status_at(f, total) == 0);
    CHECK(status_at(f, total - 1) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("wav reader: normal files stay below MaxMemoryPerHandle of 1 MiB") {
    // 1 MiB, the smallest value the option takes, is enough for files with every kind of tag, for RIFX, RF64, BW64 and a wavl list
    const rb::Bytes png = text_bytes("\x89PNG\r\n\x1a\nPNGDATA");
    rb::Bytes frames = ib::frame("TIT2", ib::b({0, 'C', 'h', 'u', 'n', 'k'}), 0, 3);
    ib::put(frames, ib::frame("APIC", cat({ib::b({0}), text_bytes("image/png"), ib::b({0, 3, 0}), png}), 0, 3));
    const rb::Bytes id3 = ib::tag_bytes(3, 0, frames, 3);
    rb::BextSpec bext;
    bext.description = "A description";
    rb::CartSpec cart;
    cart.title = "Cart title";
    const rb::Bytes pcm = rb::pcm_payload(400, 2, 16);
    const std::vector<rb::Chunk> tagged{rb::bext(bext), rb::fmt_pcm(2, 44100, 16), rb::cset(1252), rb::data(pcm),
                                        rb::list("INFO", {rb::zstr("INAM", "Title"), rb::zstr("IART", "Artist")}), rb::cart(cart),
                                        rb::disp(1, text_bytes(std::string("Shown\0", 6))), rb::id3(id3)};
    const rb::Bytes riff = cat({ib::tag_bytes(4, 0, ib::frame("TIT2", ib::b({3, 'F'}))), rb::file(rb::Form::Riff, tagged), id3v1_tag("Behind")});
    CHECK(read(riff).tags.size() == 7);
    CHECK(status_at(riff, 1 * ag4::Limits::kMiB) == 0);
    const rb::Bytes rifx = rb::file(rb::Form::Rifx, {rb::fmt_pcm(2, 44100, 16, 1, true), rb::data(rb::pcm_payload(400, 2, 16, true))});
    CHECK(status_at(rifx, 1 * ag4::Limits::kMiB) == 0);
    for (const rb::Form form : {rb::Form::Rf64, rb::Form::Bw64}) {
        rb::Bytes f = rb::file(form, {rb::ds64(0, pcm.size(), 400), rb::fmt_pcm(2, 48000, 16), rb::Chunk{"data", pcm, 0xFFFFFFFFu}});
        const rb::Chunk ds = rb::ds64(f.size() - 8, pcm.size(), 400);
        std::memcpy(f.data() + kHeader + 8, ds.payload.data(), ds.payload.size());
        CHECK(read(f).audio.samples == 400);
        CHECK(status_at(f, 1 * ag4::Limits::kMiB) == 0);
    }
    const rb::Bytes wavl = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::fact(500), rb::list("wavl", {rb::data(pcm), rb::slnt(100)})});
    CHECK(status_at(wavl, 1 * ag4::Limits::kMiB) == 0);
}
