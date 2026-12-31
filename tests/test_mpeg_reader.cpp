// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/mpeg_reader.hpp"
#include "io/source.hpp"
#include "support/mpeg_builder.hpp"
#include "support/tempdir.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

using namespace ag4;
using namespace testsupport;
using namespace testsupport::mpegb;

namespace {

FileModel read(const Bytes& data, std::string_view hint = {}, bool exact = false, const Limits& limits = Limits::defaults()) {
    MemorySource src(data);
    ReaderOptions o;
    o.limits = limits;
    o.exact_frame_scan = exact;
    o.extension_hint = hint;
    return read_mpeg_audio(src, o);
}

AudioRanges exact_ranges(const Bytes& data, const FileModel& m) {
    MemorySource src(data);
    return compute_audio_ranges(src, m, Limits::defaults());
}

ag4_status status_of_read(const Bytes& data, const Limits& limits = Limits::defaults()) {
    try {
        (void)read(data, {}, false, limits);
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

bool has_diagnostic(const FileModel& m, std::string_view part) {
    for (const Diagnostic& d : m.diagnostics.entries())
        if (d.text.find(part) != std::string::npos) return true;
    return false;
}

const LayoutNode* leaf(const FileModel& m, std::string_view name) {
    for (const LayoutNode& n : m.layout.children)
        if (n.name == name) return &n;
    return nullptr;
}

// The invariants every model has to keep: valid ranges, a consistent layout that accounts for every byte of the file.
void check_invariants(const FileModel& m, const Bytes& data) {
    CHECK(ranges_valid(m.audio_ranges, data.size()));
    CHECK(layout_is_consistent(m.layout, data.size()));
    CHECK(layout_covered_bytes(m.layout) == data.size());
    const AudioRanges exact = exact_ranges(data, m);
    CHECK(exact.exact);
    CHECK(ranges_valid(exact, data.size()));
}

FrameSpec mono22() {
    FrameSpec s;
    s.version = 2;
    s.kbps = 64;
    s.sample_rate = 22050;
    s.mode = 3;
    return s;
}

std::vector<int> alternating(size_t n) {
    std::vector<int> v;
    const int rates[] = {128, 160, 96, 192, 112};
    for (size_t i = 0; i < n; ++i) v.push_back(rates[i % 5]);
    return v;
}

}  // namespace

TEST_CASE("mpeg reader: a constant bit rate file without tags and without a header frame") {
    const Bytes data = cbr(1000, FrameSpec{});
    const FileModel m = read(data);
    CHECK(m.format.container == Container::MpegAudio);
    CHECK(m.format.codec == Codec::Mp3);
    CHECK(m.format.version == 10);
    CHECK(m.format.layer == 3);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.mode == ChannelMode::Stereo);
    CHECK(m.audio.samples == 1000ull * 1152);   // estimated from the size, and the estimate is right for a clean file
    CHECK_FALSE(m.audio.samples_exact);
    CHECK_FALSE(m.audio.vbr);
    CHECK(m.audio.bitrate_nominal == 128000);
    CHECK(m.audio.bitrate_average == 128000);
    const AudioRanges r = exact_ranges(data, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].offset == 0);
    CHECK(r.ranges[0].length == data.size());
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: a Xing header gives the frames, and its frame is not audio") {
    const Bytes audio = vbr(alternating(1000), FrameSpec{});
    XingSpec x;
    x.frames = 1000;
    x.bytes = static_cast<uint32_t>(417 + audio.size());
    const Bytes header = xing_frame(FrameSpec{}, x);
    const Bytes data = cat({header, audio});
    const FileModel m = read(data);
    CHECK(m.audio.samples == 1000ull * 1152);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.vbr);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == header.size());
    REQUIRE(leaf(m, "header frame") != nullptr);
    CHECK(leaf(m, "header frame")->range.length == header.size());
    const AudioRanges r = exact_ranges(data, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].offset == header.size());
    CHECK(r.ranges[0].end() == data.size());
    // the average of the five bit rates
    CHECK(m.audio.bitrate_average > 120000);
    CHECK(m.audio.bitrate_average < 145000);
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: an Info header with a LAME tag gives delay and padding") {
    const Bytes audio = cbr(200, FrameSpec{});
    XingSpec x;
    x.info = true;
    x.frames = 200;
    x.bytes = static_cast<uint32_t>(417 + audio.size());
    x.lame = true;
    x.delay = 576;
    x.padding = 1152;
    const Bytes data = cat({xing_frame(FrameSpec{}, x), audio});
    const FileModel m = read(data);
    CHECK(m.audio.encoder_delay == 576);
    CHECK(m.audio.encoder_padding == 1152);
    CHECK(m.audio.samples == 200ull * 1152);
    CHECK_FALSE(m.audio.vbr);
    CHECK(m.audio.bitrate_average == 128000);
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: mono MPEG 2, Layer II and Layer I") {
    const Bytes mono = cbr(300, mono22());
    const FileModel m = read(mono);
    CHECK(m.audio.channels == 1);
    CHECK(m.audio.mode == ChannelMode::Mono);
    CHECK(m.format.version == 20);
    CHECK(m.audio.sample_rate == 22050);
    CHECK(m.audio.samples == 300ull * 576);
    check_invariants(m, mono);

    FrameSpec l2;
    l2.layer = 2;
    l2.kbps = 192;
    const Bytes two = cbr(100, l2);
    CHECK(read(two).format.codec == Codec::Mp2);
    CHECK(read(two).format.layer == 2);
    CHECK(read(two).audio.samples == 100ull * 1152);

    FrameSpec l1;
    l1.layer = 1;
    l1.kbps = 256;
    const Bytes one = cbr(100, l1);
    CHECK(read(one).format.codec == Codec::Mp1);
    CHECK(read(one).audio.samples == 100ull * 384);
    check_invariants(read(one), one);
}

TEST_CASE("mpeg reader: a leading ID3v2 tag whose content looks like frame syncs") {
    const Bytes tag = id3v2(5000);
    const Bytes data = cat({tag, cbr(300, FrameSpec{})});
    const FileModel m = read(data);
    REQUIRE_FALSE(m.audio_ranges.ranges.empty());
    CHECK(m.audio_ranges.ranges[0].offset == tag.size());
    REQUIRE(leaf(m, "id3v2") != nullptr);
    CHECK(leaf(m, "id3v2")->range.length == tag.size());
    CHECK(m.audio.samples == 300ull * 1152);
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: frames inside an ID3v2 tag are not the audio") {
    // a tag that carries a few frames of another stream (an embedded preview, a private frame): only the frames behind the tag count
    FrameSpec other;
    other.sample_rate = 48000;
    const Bytes inside = cbr(5, other);
    Bytes tag = id3v2(inside.size() + 200, false);
    std::copy(inside.begin(), inside.end(), tag.begin() + 10 + 100);
    const Bytes data = cat({tag, cbr(300, FrameSpec{})});
    const FileModel m = read(data);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio_ranges.ranges[0].offset == tag.size());
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: a damaged first audio frame behind the header frame") {
    // the header frame and the damaged frame are no run of three frames: the audio starts at the first run behind them (Decision 3)
    const Bytes audio = cbr(300, FrameSpec{});
    XingSpec x;
    x.info = true;
    x.frames = 300;
    x.bytes = static_cast<uint32_t>(417 + audio.size());
    Bytes data = cat({xing_frame(FrameSpec{}, x), audio});
    data[417] = std::byte{0xFE};
    const FileModel m = read(data);
    const AudioRanges r = exact_ranges(data, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].offset == 834);
    CHECK(r.ranges[0].end() == data.size());
    CHECK(leaf(m, "header frame") == nullptr);
    CHECK(has_diagnostic(m, "in front of the first frame"));
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: junk between the tag and the first frame") {
    const Bytes tag = id3v2(1000);
    const Bytes data = cat({tag, junk(3000), cbr(300, FrameSpec{})});
    const FileModel m = read(data);
    CHECK(m.audio_ranges.ranges[0].offset == tag.size() + 3000);
    CHECK(has_diagnostic(m, "in front of the first frame"));
    REQUIRE(leaf(m, "data in front of the audio") != nullptr);
    CHECK(leaf(m, "data in front of the audio")->state == Understanding::Damaged);
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: 70,000 bytes of junk behind the last frame") {
    const Bytes audio = cbr(300, FrameSpec{});
    const Bytes data = cat({audio, junk(70000)});
    const FileModel m = read(data);
    CHECK(has_diagnostic(m, "behind the last frame"));
    CHECK(m.audio.samples == 300ull * 1152);   // the tail search found the end, so the estimate is right
    const AudioRanges r = exact_ranges(data, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].end() == audio.size());
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: an ID3v1 tag at the end") {
    const Bytes audio = cbr(300, FrameSpec{});
    const Bytes data = cat({audio, id3v1()});
    const FileModel m = read(data);
    REQUIRE(leaf(m, "id3v1") != nullptr);
    CHECK(m.audio_ranges.limit == audio.size());
    const AudioRanges r = exact_ranges(data, m);
    CHECK(r.ranges[0].end() == audio.size());
    CHECK(m.audio.samples == 300ull * 1152);
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: a VBR file without a header is walked") {
    const Bytes data = vbr(alternating(500), FrameSpec{});
    const FileModel m = read(data);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.samples == 500ull * 1152);
    CHECK(m.audio.vbr);
    CHECK(m.audio_ranges.exact);
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: read_mpeg_stream over a region inside other bytes gives what read_mpeg_audio gives for the stream alone") {
    XingSpec lame;
    lame.info = true;
    lame.frames = 200;
    lame.bytes = static_cast<uint32_t>(417 + cbr(200, FrameSpec{}).size());
    lame.lame = true;
    lame.delay = 576;
    lame.padding = 1152;
    const std::vector<Bytes> streams{cbr(100, FrameSpec{}), cat({xing_frame(FrameSpec{}, lame), cbr(200, FrameSpec{})}),
                                     vbr(alternating(300), FrameSpec{}), cbr(300, mono22())};
    for (const Bytes& stream : streams) {
        const FileModel alone = read(stream);
        // 1,000 zeros in front, the stream, and 50 more frames of the same stream behind the region: they are not part of it
        const Bytes data = cat({zeros(1000), stream, cbr(50, FrameSpec{})});
        MemorySource src(data);
        Diagnostics diag;
        const MpegStream s = read_mpeg_stream(src, 1000, 1000 + stream.size(), ReaderOptions{}, diag);
        CHECK(s.codec == alone.format.codec);
        CHECK(s.version == alone.format.version);
        CHECK(s.layer == alone.format.layer);
        CHECK(s.sample_rate == alone.audio.sample_rate);
        CHECK(s.mode == alone.audio.mode);
        CHECK(s.channels == alone.audio.channels);
        CHECK(s.samples == alone.audio.samples);
        CHECK(s.frames * s.samples_per_frame == alone.audio.samples);
        CHECK(s.samples_exact == alone.audio.samples_exact);
        CHECK(s.bitrate_nominal == alone.audio.bitrate_nominal);
        CHECK(s.bitrate_average == alone.audio.bitrate_average);
        CHECK(s.vbr == alone.audio.vbr);
        CHECK(s.encoder_delay == alone.audio.encoder_delay);
        CHECK(s.encoder_padding == alone.audio.encoder_padding);
        CHECK(s.walked == alone.audio_ranges.exact);
        REQUIRE(alone.audio_ranges.ranges.size() == 1);
        CHECK(s.first_audio == 1000 + alone.audio_ranges.ranges[0].offset);
        CHECK(s.end == 1000 + alone.audio_ranges.ranges[0].end());
        CHECK(s.first_frame == 1000);
        CHECK(s.header_frame == (leaf(alone, "header frame") != nullptr));
    }
    // the expected values from the builder's parameters
    const Bytes lame_data = cat({zeros(1000), streams[1], cbr(50, FrameSpec{})});
    MemorySource src(lame_data);
    Diagnostics diag;
    const MpegStream s = read_mpeg_stream(src, 1000, 1000 + streams[1].size(), ReaderOptions{}, diag);
    CHECK(s.samples == 200ull * 1152);
    CHECK(s.encoder_delay == 576);
    CHECK(s.first_audio == 1000 + 417);
    // no frames in the region: UnsupportedFormat (the frames behind it do not count)
    const Bytes empty = cat({zeros(5000), cbr(50, FrameSpec{})});
    MemorySource empty_src(empty);
    try {
        (void)read_mpeg_stream(empty_src, 0, 5000, ReaderOptions{}, diag);
        FAIL("expected a Failure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("mpeg reader: a cut file") {
    Bytes data = cbr(300, FrameSpec{});
    const size_t whole = data.size();
    data.resize(whole - 200);   // the last frame (418 bytes) loses 200
    const FileModel m = read(data);
    const AudioRanges r = exact_ranges(data, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].end() == cbr(299, FrameSpec{}).size());   // the last whole frame ends the audio
    const FileModel walked = read(data, {}, /*exact=*/true);
    CHECK(walked.audio.samples == 299ull * 1152);
    CHECK(has_diagnostic(walked, "cut"));
    check_invariants(m, data);
    check_invariants(walked, data);
}

TEST_CASE("mpeg reader: a Xing header that does not describe the file is not used") {
    const Bytes audio = vbr(alternating(1000), FrameSpec{});
    XingSpec x;
    x.frames = 5000;
    x.bytes = static_cast<uint32_t>((417 + audio.size()) * 5);
    const Bytes data = cat({xing_frame(FrameSpec{}, x), audio});
    const FileModel m = read(data);
    CHECK(has_diagnostic(m, "does not describe this file"));
    CHECK(has_diagnostic(m, "5000 frames"));
    CHECK(m.audio.samples == 1000ull * 1152);   // counted
    CHECK(m.audio.samples_exact);
    CHECK(m.audio_ranges.ranges[0].offset == 417);   // its frame is still not audio
    check_invariants(m, data);
}

TEST_CASE("mpeg reader: what is not MPEG audio") {
    CHECK(status_of_read(cbr(2, FrameSpec{})) == AG4_UNSUPPORTED_FORMAT);           // two frames are no run
    CHECK(status_of_read(zeros(1024 * 1024)) == AG4_UNSUPPORTED_FORMAT);
    CHECK(status_of_read(junk_with_syncs(2 * 1024 * 1024, 9)) == AG4_WORK_BUDGET_EXCEEDED);   // 1 MiB examined without a structure
    CHECK(status_of_read(Bytes{}) == AG4_UNSUPPORTED_FORMAT);
    // frames only in the second half of the data are not searched (AG3: "only 50 % of the file")
    CHECK(status_of_read(cat({junk(60000), cbr(10, FrameSpec{})})) == AG4_UNSUPPORTED_FORMAT);
    CHECK(status_of_read(cat({junk(3000), cbr(10, FrameSpec{})})) == AG4_OK);
}

TEST_CASE("mpeg reader: more than MaxScanWithoutStructure bytes without a frame end the search, not the analysis") {
    const size_t gap = 1536 * 1024;   // the limit is 1 MiB
    FrameSpec other;
    other.kbps = 160;
    const Bytes audio = cbr(200, FrameSpec{});
    for (const auto& [name, hole] : std::vector<std::pair<std::string, Bytes>>{{"zeros", zeros(gap)}, {"junk", junk(gap)}}) {
        INFO(name);
        const Bytes data = cat({id3v2(400), audio, hole, id3v1()});
        const size_t begin = id3v2(400).size();
        const FileModel m = read(data);
        CHECK(m.tags.size() == 2);
        CHECK(m.audio.samples == 200ull * 1152);
        CHECK_FALSE(m.audio.samples_exact);   // nobody looked at the rest
        CHECK_FALSE(m.audio_ranges.exact);
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == begin);
        CHECK(m.audio_ranges.ranges[0].length == audio.size());
        CHECK(has_diagnostic(m, "no frame within 1048576 bytes"));
        CHECK_FALSE(has_diagnostic(m, "between the first frame and the end"));   // no byte in front of the end is lost
        CHECK_FALSE(has_diagnostic(m, "behind the last frame are not audio"));   // not known
        check_invariants(m, data);
        // the exact ranges are computed with the whole file: they do not depend on the limit
        const AudioRanges r = exact_ranges(data, m);
        REQUIRE(r.ranges.size() == 1);
        CHECK(r.ranges[0].offset == begin);
        CHECK(r.ranges[0].length == audio.size());
        // the exact scan searches the whole file, too
        const FileModel e = read(data, {}, /*exact=*/true);
        CHECK(e.audio.samples == 200ull * 1152);
        CHECK(e.audio.samples_exact);
        CHECK(e.audio_ranges.exact);
        CHECK(has_diagnostic(e, "behind the last frame are not audio"));
        check_invariants(e, data);
    }
    SECTION("frames behind the gap belong to the exact range") {
        const Bytes data = cat({audio, zeros(gap), cbr(100, other)});
        const FileModel m = read(data);
        CHECK(m.audio.samples == 200ull * 1152);
        CHECK_FALSE(m.audio.samples_exact);
        CHECK(m.audio_ranges.ranges[0].length == audio.size());
        const AudioRanges r = exact_ranges(data, m);
        REQUIRE(r.ranges.size() == 1);
        CHECK(r.ranges[0].length == data.size());
        const FileModel e = read(data, {}, /*exact=*/true);
        CHECK(e.audio.samples == 300ull * 1152);
        CHECK(e.audio.samples_exact);
        CHECK(e.audio_ranges.ranges[0].length == data.size());
    }
    SECTION("a gap that ends exactly at the limit is searched, one byte more is not") {
        Limits l = Limits::defaults();
        l.max_scan_without_structure = 5000;
        const FileModel at = read(cat({audio, zeros(5000), cbr(100, other)}), {}, false, l);
        CHECK(at.audio.samples == 300ull * 1152);
        CHECK(at.audio.samples_exact);
        const FileModel over = read(cat({audio, zeros(5001), cbr(100, other)}), {}, false, l);
        CHECK(over.audio.samples == 200ull * 1152);
        CHECK_FALSE(over.audio.samples_exact);
    }
    SECTION("many gaps: all bytes searched in one analysis are bounded, and that ends the search as well") {
        Limits l = Limits::defaults();
        l.max_scan_bytes_per_analysis = 5000;
        const Bytes data = cat({audio, zeros(3000), cbr(100, other), zeros(3000), cbr(100, other)});
        for (const bool exact : {false, true}) {
            const FileModel m = read(data, {}, exact, l);
            CHECK(m.audio.samples == 300ull * 1152);
            CHECK_FALSE(m.audio.samples_exact);
            CHECK(has_diagnostic(m, "3000 bytes between the first frame and the end"));
        }
        // the digest cannot do without the end
        MemorySource src(data);
        const FileModel m = read(data, {}, false, l);
        try {
            (void)compute_audio_ranges(src, m, l);
            FAIL("expected WorkBudgetExceeded");
        } catch (const Failure& f) {
            CHECK(f.status() == AG4_WORK_BUDGET_EXCEEDED);
        }
    }
    SECTION("a header frame counts the frames: only the exact ranges walk") {
        XingSpec x;
        x.frames = 200;
        const Bytes data = cat({xing_frame(FrameSpec{}, x), audio, zeros(gap)});
        const FileModel m = read(data);
        CHECK(m.audio.samples == 200ull * 1152);
        const AudioRanges r = exact_ranges(data, m);
        REQUIRE(r.ranges.size() == 1);
        CHECK(r.ranges[0].length == audio.size());
    }
}

TEST_CASE("mpeg reader: the confidence follows the extension hint") {
    const Bytes data = cbr(50, FrameSpec{});
    CHECK(read(data, "mp3").format.confidence == 100);
    CHECK(read(data, ".MP2").format.confidence == 100);
    CHECK(read(data).format.confidence == 90);
    CHECK(read(data, "wav").format.confidence == 70);
}

TEST_CASE("mpeg reader: the read calls of an analysis") {
    // the head and the tail are one read each (concept 12: 2.5 read calls per file on average); every size of the file is tried, so that the
    // tail never falls on a block boundary that would make it two reads
    // 33 sizes of the audio, 5 frames (about 2 KB) apart: the tail of the file falls on every part of a 64 KiB block
    for (size_t n = 12000; n < 12000 + 33 * 5; n += 5) {
        INFO("frames: " << n);
        const Bytes data = cat({id3v2(2157, false), cbr(n, FrameSpec{}), id3v1()});   // tags at both ends, as most real files have
        MemorySource mem(data);
        CountingSource counting(mem);
        ReaderOptions o;
        (void)read_mpeg_audio(counting, o);
        CHECK(counting.calls() <= 2);
    }
    {   // more than 32 KB of junk behind the audio: the search for the last frames widens to 128 KB (AG3), which reads the blocks of that window:
        // the head block, the 128 KB in blocks, and the block at the end of the file
        const Bytes data = cat({cbr(12000, FrameSpec{}), junk(40000), id3v1()});
        MemorySource mem(data);
        CountingSource counting(mem);
        ReaderOptions o;
        (void)read_mpeg_audio(counting, o);
        CHECK(counting.calls() <= 2 + (128 * 1024) / o.block_size);
    }
    {
        const Bytes data = cbr(12000, FrameSpec{});   // about 5 MB without a header
        MemorySource mem(data);
        CountingSource counting(mem);
        ReaderOptions o;
        const FileModel m = read_mpeg_audio(counting, o);
        CHECK(m.audio.samples == 12000ull * 1152);
        CHECK(counting.calls() <= 2);
    }
    {
        const Bytes audio = cbr(12000, FrameSpec{});
        XingSpec x;
        x.info = true;
        x.frames = 12000;
        x.bytes = static_cast<uint32_t>(417 + audio.size());
        const Bytes data = cat({xing_frame(FrameSpec{}, x), audio});
        MemorySource mem(data);
        CountingSource counting(mem);
        ReaderOptions o;
        (void)read_mpeg_audio(counting, o);
        CHECK(counting.calls() <= 2);
    }
}

#if defined(AG4_PYTHON) && defined(AG4_SOURCE_DIR)
TEST_CASE("mpeg reader: the exact ranges agree with the Python definition (tools/check/mpeg_reference.py)") {
    TempDir dir;
    XingSpec x;
    x.frames = 400;
    const Bytes vbr_audio = vbr(alternating(400), FrameSpec{});
    x.bytes = static_cast<uint32_t>(417 + vbr_audio.size());
    Bytes damaged = cbr(300, FrameSpec{});
    damaged[cbr(150, FrameSpec{}).size()] = std::byte{0xFE};
    Bytes cut = cbr(300, FrameSpec{});
    cut.resize(cut.size() - 100);
    const std::vector<std::pair<std::string, Bytes>> files = {
        {"plain", cbr(500, FrameSpec{})},
        {"tags", cat({id3v2(4000), junk(1234), cbr(500, FrameSpec{}), junk(5000), id3v1()})},
        {"xing", cat({xing_frame(FrameSpec{}, x), vbr_audio})},
        {"damaged", damaged},
        {"cut", cut},
        {"mono", cat({cbr(300, mono22()), junk(70000)})},
        {"damaged_first", [&] { Bytes d = cat({xing_frame(FrameSpec{}, x), vbr_audio}); d[417] = std::byte{0xFE}; return d; }()},
        {"long_gap_at_the_end", cat({cbr(300, FrameSpec{}), zeros(1200 * 1024), id3v1()})},
        {"long_gap_in_the_middle", [&] { FrameSpec o; o.kbps = 160; return cat({cbr(300, FrameSpec{}), zeros(1200 * 1024), cbr(100, o)}); }()},
        // a Lyrics3 v2 tag (LYRICSBEGIN, the field ETT, six digits of the size of both, LYRICS200) written over the end of the last frame, as
        // five files of the library have it: the cut frame is not audio
        {"lyrics3_over_the_last_frame", [&] {
             Bytes d = cbr(300, FrameSpec{});
             const Bytes lyrics = text("LYRICSBEGINETT00005Title000024LYRICS200");
             std::copy(lyrics.begin(), lyrics.end(), d.end() - static_cast<std::ptrdiff_t>(lyrics.size()));
             return cat({d, id3v1()});
         }()},
    };
    for (const auto& [name, data] : files) {
        INFO(name);
        const fs::path file = dir.path() / (name + ".mp3");
        write_file(file, data);
        const FileModel m = read(data);
        const AudioRanges r = exact_ranges(data, m);
        REQUIRE(r.ranges.size() == 1);
        const fs::path out = dir.path() / (name + ".txt");
        std::string command = std::string("\"") + AG4_PYTHON + "\" -I \"" + AG4_SOURCE_DIR + "/tools/check/mpeg_reference.py\" --ranges \"" +
                              utf8(file) + "\" > \"" + utf8(out) + "\"";
#ifdef _WIN32
        command = "\"" + command + "\"";   // cmd.exe removes the outer quotes
#endif
        REQUIRE(std::system(command.c_str()) == 0);
        std::ifstream in(out);
        std::stringstream text;
        text << in.rdbuf();
        std::ostringstream expected;
        expected << "first_audio=" << r.ranges[0].offset << " end=" << r.ranges[0].end();
        CHECK(text.str().rfind(expected.str(), 0) == 0);
        INFO("python: " << text.str());
    }
}
#endif
