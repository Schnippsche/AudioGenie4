// SPDX-License-Identifier: LGPL-2.1-or-later
// The metadata blocks of a native FLAC stream against RFC 9639 section 8: the block walk (8.1), STREAMINFO (8.2, with the byte strings of the
// examples of appendix D), APPLICATION (8.4), SEEKTABLE (8.5) and CUESHEET (8.7).  Streams come from the builder (tests/support/flac_builder.hpp,
// itself checked against ffprobe and libFLAC) or are written by hand from the RFC; expected values come from the RFC and from the parameters given
// to the builder, never from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/flac_metadata.hpp"
#include "io/source.hpp"
#include "support/flac_builder.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace fb = testsupport::flacb;
using ag4::FlacBlockType;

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

bool has(const std::vector<std::string>& problems, const std::string& part) {
    return std::any_of(problems.begin(), problems.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; });
}

constexpr uint32_t kMax = 4096;

// The budgets of one walk, with the default limits (no test here comes near them).
struct Fresh {
    ag4::Budget budget{ag4::Limits{}};
    operator ag4::Budget&() { return budget; }
};

// RFC 9639 appendix D.1, example file 1: STREAMINFO is the 34 bytes behind the 8 bytes "fLaC" and the block header.
const char* kExample1Streaminfo = "1000 1000 00000f 00000f 0ac442f000000001 3e84b41807dc690307586a3dad1a2e0f";
// Appendix D.2, example file 2: the metadata blocks (STREAMINFO, SEEKTABLE, VORBIS_COMMENT, PADDING) up to 0x88.
const char* kExample2Blocks =
    "664c 6143 0000 0022 0010 0010  0000 1700 0044 0ac4 42f0 0000  0013 d5b0 5649 75e9 8b8d 8b93"
    "0422 757b 8103 0300 0012 0000  0000 0000 0000 0000 0000 0000  0000 0010 0400 003a 2000 0000"
    "7265 6665 7265 6e63 6520 6c69  6246 4c41 4320 312e 332e 3320  3230 3139 3038 3034 0100 0000"
    "0e00 0000 5449 544c 453d d7a9  d79c d795 d79d 8100 0006 0000  0000 0000";

ag4::FlacBlockWalk walk(const fb::Bytes& file, uint32_t max_blocks = kMax) {
    const ag4::MemorySource src(file);
    ag4::Budget budget(ag4::Limits{});
    return ag4::walk_flac_blocks(src, 4, file.size(), max_blocks, budget);
}

fb::Bytes with_frames_audio(std::vector<fb::Block> blocks, fb::Bytes* frames_out = nullptr) {
    fb::StreamSpec spec;
    spec.channels = 1;
    spec.total_samples = 64;
    spec.block_size = 32;
    const fb::Audio a = fb::audio(spec);
    if (frames_out) *frames_out = a.frames;
    return fb::stream_of(a, blocks);
}

}  // namespace

// ---- the walk

TEST_CASE("flac walk: every block type in order with its ranges", "[flac-metadata]") {
    const std::vector<fb::Block> blocks{
        fb::streaminfo_block(fb::StreamInfo{}),
        fb::padding(7),
        fb::application("abcd", fb::Bytes(3, std::byte{9})),
        fb::seektable({{0, 0, 16}, {16, 100, 16}}),
        fb::vorbis_comment("vendor", {"TITLE=x"}),
        fb::cuesheet("", 0, false, {fb::CueTrack{0, 255, "", false, false, {}}}),
        fb::picture(3, "image/png", "d", 1, 1, 24, 0, fb::Bytes(5, std::byte{1})),
    };
    fb::Bytes frames;
    const fb::Bytes file = fb::stream(blocks, fb::Bytes(10, std::byte{0xAA}));
    const auto w = walk(file);
    REQUIRE(w.blocks.size() == 7);
    const uint8_t types[] = {0, 1, 2, 3, 4, 5, 6};
    uint64_t pos = 4;
    for (size_t i = 0; i < 7; ++i) {
        const uint64_t size = blocks[i].payload.size();
        CHECK(w.blocks[i].type == types[i]);
        CHECK(w.blocks[i].header.offset == pos);
        CHECK(w.blocks[i].header.length == 4);
        CHECK(w.blocks[i].payload.offset == pos + 4);
        CHECK(w.blocks[i].payload.length == size);
        CHECK(w.blocks[i].declared == size);
        CHECK_FALSE(w.blocks[i].clamped);
        CHECK(w.blocks[i].last == (i == 6));
        pos += 4 + size;
    }
    CHECK(w.audio_start == pos);
    CHECK(w.audio_start == file.size() - 10);
    CHECK(w.last_seen);
    CHECK_FALSE(w.stopped_early);
    CHECK(static_cast<uint8_t>(FlacBlockType::Picture) == 6);
}

TEST_CASE("flac walk: RFC 9639 example 2 gives its four blocks and the audio at 0x88", "[flac-metadata]") {
    const fb::Bytes file = from_hex(kExample2Blocks);
    REQUIRE(file.size() == 0x88);
    const auto w = walk(file);
    REQUIRE(w.blocks.size() == 4);
    CHECK(w.blocks[0].type == 0);
    CHECK(w.blocks[0].declared == 0x22);
    CHECK(w.blocks[1].type == 3);
    CHECK(w.blocks[1].declared == 0x12);
    CHECK(w.blocks[2].type == 4);
    CHECK(w.blocks[2].declared == 0x3A);
    CHECK(w.blocks[3].type == 1);
    CHECK(w.blocks[3].declared == 6);
    CHECK(w.blocks[3].last);
    CHECK_FALSE(w.blocks[0].last);
    CHECK(w.audio_start == 0x88);
    CHECK(w.last_seen);
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("flac walk: the last flag ends the walk behind its block", "[flac-metadata]") {
    // the padding in the middle carries the flag; the application behind it is not a metadata block of this walk
    const fb::Bytes file = fb::stream({fb::streaminfo_block(fb::StreamInfo{}), fb::block(1, fb::Bytes(5, std::byte{0}), true),
                                        fb::block(2, fb::Bytes(8, std::byte{0}), false)});
    const auto w = walk(file);
    REQUIRE(w.blocks.size() == 2);
    CHECK(w.blocks[1].last);
    CHECK_FALSE(w.blocks[0].last);
    CHECK(w.audio_start == 4 + 4 + 34 + 4 + 5);
    CHECK(w.last_seen);
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("flac walk: a block without the flag followed by the end of the source", "[flac-metadata]") {
    const fb::Bytes file = fb::stream({fb::block(0, fb::Bytes(34, std::byte{0}), false), fb::block(1, fb::Bytes(2, std::byte{0}), false)});
    const auto w = walk(file);
    REQUIRE(w.blocks.size() == 2);
    CHECK_FALSE(w.last_seen);
    CHECK_FALSE(w.stopped_early);
    CHECK(w.audio_start == file.size());
}

TEST_CASE("flac walk: a reserved type is listed and the walk goes on, type 127 ends it", "[flac-metadata]") {
    const fb::Bytes reserved = fb::stream({fb::streaminfo_block(fb::StreamInfo{}), fb::block(7, fb::Bytes(3, std::byte{1}), false),
                                           fb::block(126, fb::Bytes(1, std::byte{1}), false), fb::padding(2)});
    const auto w = walk(reserved);
    REQUIRE(w.blocks.size() == 4);
    CHECK(w.blocks[1].type == 7);
    CHECK(w.blocks[2].type == 126);
    CHECK(w.last_seen);

    const fb::Bytes forbidden = fb::stream({fb::streaminfo_block(fb::StreamInfo{}), fb::block(127, fb::Bytes(3, std::byte{1}), false), fb::padding(2)});
    const auto f = walk(forbidden);
    REQUIRE(f.blocks.size() == 1);   // the block of type 127 is not listed
    CHECK(f.stopped_early);
    CHECK_FALSE(f.last_seen);
    CHECK(f.audio_start == 4 + 4 + 34);   // its own position

    // type 127 with the last flag is the byte 0xFF: the first byte of every frame sync code
    const fb::Bytes ff = fb::stream({fb::streaminfo_block(fb::StreamInfo{}), fb::block(127, {}, true)});
    const auto g = walk(ff);
    CHECK(g.blocks.size() == 1);
    CHECK(g.stopped_early);
    CHECK_FALSE(g.last_seen);
    CHECK(g.audio_start == 4 + 4 + 34);
}

TEST_CASE("flac walk: a size past the source is clamped and ends the walk", "[flac-metadata]") {
    const fb::Bytes file = fb::stream({fb::streaminfo_block(fb::StreamInfo{}), fb::block(1, fb::Bytes(10, std::byte{0}), false, 1000), fb::padding(3)});
    const auto w = walk(file);
    REQUIRE(w.blocks.size() == 2);
    const auto& b = w.blocks[1];
    CHECK(b.clamped);
    CHECK(b.declared == 1000);
    CHECK(b.payload.offset == 4 + 4 + 34 + 4);
    CHECK(b.payload.length == file.size() - b.payload.offset);   // the rest of the source: 10 + the next header and payload
    CHECK(w.stopped_early);
    CHECK(w.audio_start == file.size());

    // the largest size the 24 bits allow
    const fb::Bytes big = fb::stream({fb::block(1, fb::Bytes(4, std::byte{0}), false, 0xFFFFFF)});
    const auto v = walk(big);
    REQUIRE(v.blocks.size() == 1);
    CHECK(v.blocks[0].declared == 0xFFFFFF);
    CHECK(v.blocks[0].clamped);
    CHECK(v.blocks[0].payload.length == 4);
}

TEST_CASE("flac walk: the 24-bit size is big endian over three bytes", "[flac-metadata]") {
    const fb::Bytes file = fb::stream({fb::block(1, fb::Bytes(0x010203, std::byte{0}), true)});
    const auto w = walk(file);
    REQUIRE(w.blocks.size() == 1);
    CHECK(w.blocks[0].declared == 0x010203);
    CHECK(w.blocks[0].payload.length == 0x010203);
    CHECK(w.audio_start == 4 + 4 + 0x010203);
    CHECK_FALSE(w.blocks[0].clamped);
}

TEST_CASE("flac walk: fewer than 4 bytes for a header end the walk", "[flac-metadata]") {
    fb::Bytes file = fb::stream({fb::block(0, fb::Bytes(34, std::byte{0}), false)});
    const size_t clean = file.size();
    file.push_back(std::byte{1});
    file.push_back(std::byte{0});
    file.push_back(std::byte{0});
    const auto w = walk(file);
    REQUIRE(w.blocks.size() == 1);
    CHECK(w.stopped_early);
    CHECK_FALSE(w.last_seen);
    CHECK(w.audio_start == clean);
    // an empty range
    const ag4::MemorySource src(file);
    const auto e = ag4::walk_flac_blocks(src, 4, 4, kMax, Fresh{});
    CHECK(e.blocks.empty());
    CHECK(e.audio_start == 4);
}

TEST_CASE("flac walk: a stream whose last block lacks the flag stops at the first frame (0xFF is type 127)", "[flac-metadata]") {
    fb::Bytes frames;
    const fb::Bytes file = with_frames_audio({fb::padding(6)}, &frames);
    // STREAMINFO has the flag only if it is the final block; here it is not, and neither is the padding
    fb::StreamSpec spec;
    spec.channels = 1;
    spec.total_samples = 64;
    spec.block_size = 32;
    const fb::Audio a = fb::audio(spec);
    const fb::Bytes none = fb::stream({fb::block(0, fb::streaminfo(a.info), false), fb::block(1, fb::Bytes(6, std::byte{0}), false)}, a.frames);
    const auto w = walk(none);
    // The frame starts with 0xFF 0xF8: the walk reads it as the header of a block of type 127 (forbidden) and ends there, audio_start at the frame.
    REQUIRE(w.blocks.size() == 2);
    CHECK(w.stopped_early);
    CHECK_FALSE(w.last_seen);
    CHECK(w.audio_start == none.size() - a.frames.size());
    CHECK(w.audio_start == 4 + 4 + 34 + 4 + 6);
    // the correct stream (flag set) gives the same audio_start with last_seen
    const auto ok = walk(file);
    CHECK(ok.last_seen);
    CHECK(ok.audio_start == file.size() - frames.size());
}

TEST_CASE("flac walk: more than max_blocks blocks is LimitExceeded", "[flac-metadata]") {
    std::vector<fb::Block> blocks;
    for (int i = 0; i < 10; ++i) blocks.push_back(fb::padding(1));
    const fb::Bytes file = fb::stream(blocks);
    const ag4::MemorySource src(file);
    try {
        (void)ag4::walk_flac_blocks(src, 4, file.size(), 9, Fresh{});
        FAIL("expected a Failure");
    } catch (const ag4::Failure& e) {
        CHECK(e.status() == AG4_LIMIT_EXCEEDED);
    }
    CHECK(ag4::walk_flac_blocks(src, 4, file.size(), 10, Fresh{}).blocks.size() == 10);
    CHECK_THROWS_AS(ag4::walk_flac_blocks(src, 4, file.size(), 0, Fresh{}), ag4::Failure);
}

TEST_CASE("flac walk: 4 bytes are read per block", "[flac-metadata]") {
    std::vector<fb::Block> blocks;
    for (int i = 0; i < 50; ++i) blocks.push_back(fb::padding(1000));
    const fb::Bytes file = fb::stream(blocks);
    const ag4::MemorySource mem(file);
    const ag4::CountingSource src(mem);
    const auto w = ag4::walk_flac_blocks(src, 4, file.size(), kMax, Fresh{});
    CHECK(w.blocks.size() == 50);
    CHECK(src.calls() == 50);
    CHECK(src.bytes() == 200);
}

TEST_CASE("flac walk: end is limited to the source", "[flac-metadata]") {
    const fb::Bytes file = fb::stream({fb::padding(5)});
    const ag4::MemorySource src(file);
    const auto w = ag4::walk_flac_blocks(src, 4, 1u << 30, kMax, Fresh{});
    CHECK(w.blocks.size() == 1);
    CHECK(w.audio_start == file.size());
}

// ---- STREAMINFO

TEST_CASE("streaminfo: the bytes of RFC 9639 example 1", "[flac-metadata]") {
    const fb::Bytes b = from_hex(kExample1Streaminfo);
    REQUIRE(b.size() == 34);
    std::vector<std::string> problems;
    const auto si = ag4::parse_flac_streaminfo(b, &problems);
    REQUIRE(si);
    CHECK(si->min_block == 4096);
    CHECK(si->max_block == 4096);
    CHECK(si->min_frame == 15);
    CHECK(si->max_frame == 15);
    CHECK(si->sample_rate == 44100);
    CHECK(si->channels == 2);
    CHECK(si->bits == 16);
    CHECK(si->total_samples == 1);   // one interchannel sample (two channels)
    const char* md5 = "3e84b41807dc690307586a3dad1a2e0f";   // D.1.4
    const fb::Bytes want = from_hex(md5);
    for (size_t i = 0; i < 16; ++i) CHECK(si->md5[i] == want[i]);
    CHECK(problems.empty());
}

TEST_CASE("streaminfo: the bytes of RFC 9639 example 2", "[flac-metadata]") {
    const fb::Bytes file = from_hex(kExample2Blocks);
    const auto si = ag4::parse_flac_streaminfo(std::span<const std::byte>(file).subspan(8, 34));
    REQUIRE(si);
    CHECK(si->min_block == 16);
    CHECK(si->max_block == 16);
    CHECK(si->min_frame == 0x17);
    CHECK(si->max_frame == 0x44);
    CHECK(si->sample_rate == 44100);
    CHECK(si->channels == 2);
    CHECK(si->bits == 16);
    CHECK(si->total_samples == 19);
}

TEST_CASE("streaminfo: every field at its bit position with extreme values", "[flac-metadata]") {
    // each field extreme in turn, the neighbours at values that would show a shifted field
    struct Case {
        fb::StreamInfo si;
        const char* name;
    };
    fb::StreamInfo base;
    base.min_block = 0x1234;
    base.max_block = 0x5678;
    base.min_frame = 0xA5A5A5;
    base.max_frame = 0x5A5A5A;
    base.rate = 0x12345;
    base.channels = 3;
    base.bits = 9;
    base.total_samples = 0x5A5A5A5A5ull;
    for (size_t i = 0; i < 16; ++i) base.md5[i] = static_cast<uint8_t>(0xF0 + i);

    auto check = [](const fb::StreamInfo& in) {
        const fb::Bytes b = fb::streaminfo(in);
        REQUIRE(b.size() == 34);
        const auto si = ag4::parse_flac_streaminfo(b);
        REQUIRE(si);
        CHECK(si->min_block == in.min_block);
        CHECK(si->max_block == in.max_block);
        CHECK(si->min_frame == in.min_frame);
        CHECK(si->max_frame == in.max_frame);
        CHECK(si->sample_rate == in.rate);
        CHECK(si->channels == in.channels);
        CHECK(si->bits == in.bits);
        CHECK(si->total_samples == in.total_samples);
        for (size_t i = 0; i < 16; ++i) CHECK(std::to_integer<uint8_t>(si->md5[i]) == in.md5[i]);
    };
    check(base);
    for (int variant = 0; variant < 2; ++variant) {
        fb::StreamInfo s = base;
        const bool high = variant == 0;
        s.min_block = high ? 65535 : 16;
        check(s);
        s = base;
        s.max_block = high ? 65535 : 16;
        check(s);
        s = base;
        s.min_frame = high ? 0xFFFFFF : 1;
        check(s);
        s = base;
        s.max_frame = high ? 0xFFFFFF : 1;
        check(s);
        s = base;
        s.rate = high ? (1u << 20) - 1 : 1;
        check(s);
        s = base;
        s.channels = high ? 8 : 1;
        check(s);
        s = base;
        s.bits = high ? 32 : 4;
        check(s);
        s = base;
        s.total_samples = high ? (1ull << 36) - 1 : 1;
        check(s);
    }
    fb::StreamInfo r = base;
    r.rate = 655350;   // the largest rate the frame headers can express
    check(r);
    // all extremes at once
    fb::StreamInfo all;
    all.min_block = 65535;
    all.max_block = 65535;
    all.min_frame = all.max_frame = 0xFFFFFF;
    all.rate = (1u << 20) - 1;
    all.channels = 8;
    all.bits = 32;
    all.total_samples = (1ull << 36) - 1;
    all.md5.fill(0xFF);
    check(all);
}

TEST_CASE("streaminfo: fewer than 34 bytes is nullopt, more are ignored", "[flac-metadata]") {
    const fb::Bytes b = fb::streaminfo(fb::StreamInfo{});
    CHECK_FALSE(ag4::parse_flac_streaminfo(std::span<const std::byte>(b).first(33)));
    CHECK_FALSE(ag4::parse_flac_streaminfo({}));
    fb::Bytes longer = b;
    longer.insert(longer.end(), 10, std::byte{0x77});
    const auto si = ag4::parse_flac_streaminfo(longer);
    REQUIRE(si);
    CHECK(si->sample_rate == 44100);
}

TEST_CASE("streaminfo: a value outside the rules of the RFC is reported and kept", "[flac-metadata]") {
    auto problems_of = [](const fb::StreamInfo& in, std::optional<ag4::FlacStreamInfo>* out = nullptr) {
        std::vector<std::string> p;
        const auto si = ag4::parse_flac_streaminfo(fb::streaminfo(in), &p);
        REQUIRE(si);
        if (out) *out = si;
        return p;
    };
    CHECK(problems_of(fb::StreamInfo{}).empty());
    {
        fb::StreamInfo s;   // 16 and 65535 are inside the range
        s.min_block = 16;
        s.max_block = 65535;
        CHECK(problems_of(s).empty());
    }
    {
        fb::StreamInfo s;
        s.min_block = 15;
        std::optional<ag4::FlacStreamInfo> si;
        const auto p = problems_of(s, &si);
        CHECK(has(p, "block size below 16"));
        CHECK(si->min_block == 15);
    }
    {
        fb::StreamInfo s;
        s.min_block = 4096;
        s.max_block = 8;
        const auto p = problems_of(s);
        CHECK(has(p, "block size below 16"));
        CHECK(has(p, "minimum block size is above"));
    }
    {
        fb::StreamInfo s;
        s.min_block = 5000;
        s.max_block = 4999;
        const auto p = problems_of(s);
        CHECK(has(p, "minimum block size is above"));
        CHECK_FALSE(has(p, "below 16"));
    }
    {
        fb::StreamInfo s;
        s.rate = 0;
        std::optional<ag4::FlacStreamInfo> si;
        const auto p = problems_of(s, &si);
        CHECK(has(p, "sample rate is 0"));
        CHECK(si->sample_rate == 0);
    }
    {
        fb::StreamInfo s;
        s.bits = 3;
        std::optional<ag4::FlacStreamInfo> si;
        const auto p = problems_of(s, &si);
        CHECK(has(p, "bits per sample below 4"));
        CHECK(si->bits == 3);
    }
    {
        fb::StreamInfo s;   // a value of 0 for the sizes and the total is "unknown", not a problem
        s.total_samples = 0;
        s.min_frame = s.max_frame = 0;
        CHECK(problems_of(s).empty());
    }
}

TEST_CASE("streaminfo: stream_values carries the values of the frame header parser", "[flac-metadata]") {
    fb::StreamInfo in;
    in.min_block = 1152;
    in.max_block = 4608;
    in.rate = 96000;
    in.channels = 6;
    in.bits = 24;
    const auto si = ag4::parse_flac_streaminfo(fb::streaminfo(in));
    REQUIRE(si);
    const ag4::FlacStreamValues v = ag4::stream_values(*si);
    CHECK(v.sample_rate == 96000);
    CHECK(v.channels == 6);
    CHECK(v.bits == 24);
    CHECK(v.min_block == 1152);
    CHECK(v.max_block == 4608);
}

// ---- SEEKTABLE

TEST_CASE("seektable: points and placeholders", "[flac-metadata]") {
    const fb::Block t = fb::seektable({{0, 0, 4096}, {4096, 1234, 4096}, {0xFFFFFFFFFFFFFFFEull, 0xFFFFFFFFFFFFFFFFull, 65535},
                                       fb::placeholder_seek_point(), fb::placeholder_seek_point()});
    REQUIRE(t.payload.size() == 90);
    std::vector<std::string> problems;
    const auto pts = ag4::parse_flac_seektable(t.payload, &problems);
    REQUIRE(pts.size() == 5);
    CHECK(pts[0].sample == 0);
    CHECK(pts[0].offset == 0);
    CHECK(pts[0].samples == 4096);
    CHECK_FALSE(pts[0].placeholder);
    CHECK(pts[1].sample == 4096);
    CHECK(pts[1].offset == 1234);
    CHECK(pts[2].sample == 0xFFFFFFFFFFFFFFFEull);
    CHECK(pts[2].offset == 0xFFFFFFFFFFFFFFFFull);
    CHECK(pts[2].samples == 65535);
    CHECK_FALSE(pts[2].placeholder);
    CHECK(pts[3].placeholder);
    CHECK(pts[4].placeholder);
    CHECK(pts[3].sample == ~0ull);
    CHECK(problems.empty());   // any number of placeholders at the end is fine
}

TEST_CASE("seektable: RFC 9639 example 2 has one point", "[flac-metadata]") {
    const fb::Bytes file = from_hex(kExample2Blocks);
    const auto pts = ag4::parse_flac_seektable(std::span<const std::byte>(file).subspan(0x2E, 18));
    REQUIRE(pts.size() == 1);
    CHECK(pts[0].sample == 0);
    CHECK(pts[0].offset == 0);
    CHECK(pts[0].samples == 16);
}

TEST_CASE("seektable: unsorted, duplicate and misplaced points are reported", "[flac-metadata]") {
    std::vector<std::string> p;
    auto pts = ag4::parse_flac_seektable(fb::seektable({{200, 0, 1}, {100, 0, 1}}).payload, &p);
    CHECK(pts.size() == 2);
    CHECK(has(p, "not sorted"));
    CHECK_FALSE(has(p, "same sample"));

    p.clear();
    pts = ag4::parse_flac_seektable(fb::seektable({{100, 0, 1}, {100, 5, 1}}).payload, &p);
    CHECK(pts.size() == 2);
    CHECK(has(p, "same sample number"));
    CHECK_FALSE(has(p, "not sorted"));

    p.clear();
    pts = ag4::parse_flac_seektable(fb::seektable({{100, 0, 1}, fb::placeholder_seek_point(), {200, 0, 1}}).payload, &p);
    CHECK(pts.size() == 3);
    CHECK(has(p, "behind a placeholder"));

    p.clear();   // a damaged table gives one text per kind, not one per point
    std::vector<fb::SeekPoint> many;
    for (uint64_t i = 100; i > 0; --i) many.push_back({i, 0, 1});
    (void)ag4::parse_flac_seektable(fb::seektable(many).payload, &p);
    CHECK(p.size() == 1);
}

TEST_CASE("seektable: a size that is no multiple of 18 gives the whole points", "[flac-metadata]") {
    fb::Bytes b = fb::seektable({{0, 0, 1}}).payload;
    b.insert(b.end(), 17, std::byte{0});   // 35 bytes
    std::vector<std::string> p;
    const auto pts = ag4::parse_flac_seektable(b, &p);
    REQUIRE(pts.size() == 1);
    CHECK(has(p, "multiple of 18"));
    b.resize(35);
    std::vector<std::string> q;
    CHECK(ag4::parse_flac_seektable(std::span<const std::byte>(b).first(17), &q).empty());
    CHECK(has(q, "multiple of 18"));
    std::vector<std::string> r;
    CHECK(ag4::parse_flac_seektable({}, &r).empty());
    CHECK(r.empty());
    // 36 bytes of zero: two points of sample 0 (a duplicate), the count is size / 18
    CHECK(ag4::parse_flac_seektable(fb::Bytes(36, std::byte{0})).size() == 2);
}

// ---- APPLICATION

TEST_CASE("application: the ID and the data range", "[flac-metadata]") {
    const fb::Block a = fb::application("abcd", fb::Bytes(5, std::byte{3}));
    const auto app = ag4::parse_flac_application(a.payload, 1000);
    REQUIRE(app);
    CHECK(std::string(app->id.data(), 4) == "abcd");
    CHECK(app->data.offset == 1004);
    CHECK(app->data.length == 5);
    const auto bare = ag4::parse_flac_application(fb::application("xy", {}).payload, 7);
    REQUIRE(bare);
    CHECK(std::string(bare->id.data(), 4) == "xy  ");
    CHECK(bare->data.offset == 11);
    CHECK(bare->data.length == 0);
    CHECK_FALSE(ag4::parse_flac_application(fb::Bytes(3, std::byte{'a'}), 0));
    CHECK_FALSE(ag4::parse_flac_application({}, 0));
}

// ---- CUESHEET

namespace {

fb::CueTrack track(uint64_t offset, uint8_t number, std::vector<fb::CueIndex> indexes, std::string isrc = {}) {
    fb::CueTrack t;
    t.offset = offset;
    t.number = number;
    t.indexes = std::move(indexes);
    t.isrc = std::move(isrc);
    return t;
}

// A valid CD-DA sheet to start from.
std::vector<fb::CueTrack> cdda_tracks() {
    return {track(0, 1, {{0, 1}}), track(588 * 1000, 2, {{0, 1}}), track(588 * 5000, 170, {})};
}

std::vector<std::string> cue_problems(const fb::Block& b, bool* parsed = nullptr) {
    std::vector<std::string> p;
    const auto s = ag4::parse_flac_cuesheet(b.payload, &p);
    if (parsed) *parsed = s.has_value();
    return p;
}

}  // namespace

TEST_CASE("cuesheet: a CD-DA with two tracks and the lead-out 170", "[flac-metadata]") {
    fb::CueTrack t1 = track(0, 1, {{0, 0}, {588 * 75, 1}}, "USRC17607839");
    fb::CueTrack t2 = track(588 * 1000, 2, {{0, 1}}, "");
    t2.non_audio = true;
    t2.pre_emphasis = true;
    const fb::Block b = fb::cuesheet("1234567890123", 88200, true, {t1, t2, track(588 * 5000, 170, {})});
    std::vector<std::string> problems;
    const auto s = ag4::parse_flac_cuesheet(b.payload, &problems);
    REQUIRE(s);
    CHECK(problems.empty());
    CHECK(s->catalog == "1234567890123");
    CHECK(s->lead_in == 88200);
    CHECK(s->cd_da);
    REQUIRE(s->tracks.size() == 3);
    CHECK(s->tracks[0].offset == 0);
    CHECK(s->tracks[0].number == 1);
    CHECK(s->tracks[0].isrc == "USRC17607839");
    CHECK(s->tracks[0].audio);
    CHECK_FALSE(s->tracks[0].pre_emphasis);
    REQUIRE(s->tracks[0].indexes.size() == 2);
    CHECK(s->tracks[0].indexes[0] == std::make_pair<uint64_t, uint8_t>(0, 0));
    CHECK(s->tracks[0].indexes[1] == std::make_pair<uint64_t, uint8_t>(588 * 75, 1));
    CHECK(s->tracks[1].offset == 588 * 1000);
    CHECK(s->tracks[1].number == 2);
    CHECK(s->tracks[1].isrc.empty());
    CHECK_FALSE(s->tracks[1].audio);
    CHECK(s->tracks[1].pre_emphasis);
    REQUIRE(s->tracks[1].indexes.size() == 1);
    CHECK(s->tracks[2].number == 170);
    CHECK(s->tracks[2].offset == 588 * 5000);
    CHECK(s->tracks[2].indexes.empty());
}

TEST_CASE("cuesheet: not CD-DA, lead-out 255, offsets need not divide by 588", "[flac-metadata]") {
    const fb::Block b = fb::cuesheet("", 0, false, {track(1000, 1, {{0, 1}, {7, 2}}), track(5001, 255, {})});
    std::vector<std::string> problems;
    const auto s = ag4::parse_flac_cuesheet(b.payload, &problems);
    REQUIRE(s);
    CHECK(problems.empty());
    CHECK(s->catalog.empty());
    CHECK_FALSE(s->cd_da);
    REQUIRE(s->tracks.size() == 2);
    CHECK(s->tracks[0].offset == 1000);
    CHECK(s->tracks[0].indexes[1] == std::make_pair<uint64_t, uint8_t>(7, 2));
    CHECK(s->tracks[1].number == 255);
    CHECK(s->tracks[1].offset == 5001);
}

TEST_CASE("cuesheet: the catalog stops at the first NUL", "[flac-metadata]") {
    fb::Block b = fb::cuesheet("ABCDEF", 0, false, {track(0, 255, {})});
    b.payload[2] = std::byte{0};
    std::vector<std::string> p;
    const auto s = ag4::parse_flac_cuesheet(b.payload, &p);
    REQUIRE(s);
    CHECK(s->catalog == "AB");
    CHECK(p.empty());   // what follows the NUL is not looked at
    const auto full = ag4::parse_flac_cuesheet(fb::cuesheet(std::string(128, 'Z'), 0, false, {track(0, 255, {})}).payload);
    REQUIRE(full);
    CHECK(full->catalog == std::string(128, 'Z'));
}

TEST_CASE("cuesheet: every MUST of the RFC is reported once", "[flac-metadata]") {
    bool parsed = false;
    CHECK(cue_problems(fb::cuesheet("1", 0, true, cdda_tracks())).empty());

    auto p = cue_problems(fb::cuesheet("", 0, false, {}), &parsed);   // no track at all
    CHECK(parsed);
    CHECK(has(p, "no track"));

    {   // the lead-out number: CD-DA needs 170, anything else 255
        auto t = cdda_tracks();
        t.back().number = 255;
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "lead-out track number"));
        CHECK(has(cue_problems(fb::cuesheet("", 0, false, {track(0, 1, {{0, 1}}), track(10, 170, {})})), "lead-out track number"));
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, {track(0, 1, {{0, 1}})})), "lead-out track number"));   // the last track is the lead-out
    }
    {   // the lead-out has index points
        auto t = cdda_tracks();
        t.back().indexes = {{0, 1}};
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "lead-out track has index points"));
    }
    {   // another track has none
        auto t = cdda_tracks();
        t[1].indexes.clear();
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "no index point"));
    }
    {   // track number 0, twice used, outside 1-99 for a CD-DA
        auto t = cdda_tracks();
        t[0].number = 0;
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "track number 0"));
        t = cdda_tracks();
        t[1].number = 1;
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "used twice"));
        t = cdda_tracks();
        t[1].number = 100;
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "outside 1-99"));
        CHECK_FALSE(has(cue_problems(fb::cuesheet("", 0, false, {track(0, 1, {{0, 1}}), track(1, 100, {{0, 1}}), track(2, 255, {})})), "outside 1-99"));
    }
    {   // CD-DA offsets
        auto t = cdda_tracks();
        t[1].offset += 1;
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "track offset is not divisible by 588"));
        t = cdda_tracks();
        t[1].indexes = {{589, 1}};
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "index point offset is not divisible by 588"));
        t = cdda_tracks();   // the same offsets are fine without the CD-DA flag
        t[1].offset += 1;
        t[1].indexes = {{589, 1}};
        t.back().number = 255;
        CHECK(cue_problems(fb::cuesheet("", 0, false, t)).empty());
    }
    {   // more than 100 tracks, more than 100 index points
        std::vector<fb::CueTrack> t;
        for (unsigned i = 0; i < 100; ++i) t.push_back(track(588ull * i, static_cast<uint8_t>(1 + i % 99), {{0, 1}}));
        t.push_back(track(588 * 200, 170, {}));
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "more than 100 tracks"));
        CHECK_FALSE(has(cue_problems(fb::cuesheet("", 0, false, t)), "more than 100 tracks"));
        auto u = cdda_tracks();
        u[0].indexes.clear();
        for (unsigned i = 0; i <= 100; ++i) u[0].indexes.push_back({588ull * i, static_cast<uint8_t>(i)});
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, u)), "more than 100 index points"));
    }
    {   // index point numbers: start with 0 or 1, increase by 1
        auto t = cdda_tracks();
        t[0].indexes = {{0, 2}};
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "do not start with 0 or 1"));
        t[0].indexes = {{0, 1}, {588, 3}};
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, t)), "do not start with 0 or 1"));
        t[0].indexes = {{0, 0}, {588, 1}, {1176, 2}};
        CHECK(cue_problems(fb::cuesheet("", 0, true, t)).empty());
    }
    {   // non-printable characters, reserved bits, bytes behind the last track
        CHECK(has(cue_problems(fb::cuesheet(std::string("AB\x01", 3), 0, true, cdda_tracks())), "media catalog number"));
        CHECK(has(cue_problems(fb::cuesheet("", 0, true, {track(0, 1, {{0, 1}}, std::string("US\x7F" "C", 4)), track(588, 170, {})})), "ISRC"));
        fb::Block b = fb::cuesheet("", 0, true, cdda_tracks());
        b.payload[136] |= std::byte{0x01};
        CHECK(has(cue_problems(b), "reserved bits"));
        b = fb::cuesheet("", 0, true, cdda_tracks());
        b.payload[300] = std::byte{1};
        CHECK(has(cue_problems(b), "reserved bits"));
        b = fb::cuesheet("", 0, true, cdda_tracks());
        b.payload[396 + 21] |= std::byte{0x01};   // the flags byte of the first track: a reserved bit
        CHECK(has(cue_problems(b), "reserved bits"));
        b = fb::cuesheet("", 0, true, cdda_tracks());
        b.payload[396 + 36 + 9 + 1] = std::byte{1};   // behind the track header: the reserved bytes of the first index point
        CHECK(has(cue_problems(b), "reserved bits"));
        b = fb::cuesheet("", 0, true, cdda_tracks());
        b.payload.push_back(std::byte{0});
        CHECK(has(cue_problems(b), "bytes behind the last track"));
    }
}

TEST_CASE("cuesheet: a structure that does not fit the payload is nullopt", "[flac-metadata]") {
    const fb::Block b = fb::cuesheet("", 0, true, cdda_tracks());
    const fb::Bytes& p = b.payload;
    CHECK(ag4::parse_flac_cuesheet(p));
    CHECK_FALSE(ag4::parse_flac_cuesheet(std::span<const std::byte>(p).first(395)));
    CHECK_FALSE(ag4::parse_flac_cuesheet({}));
    for (size_t cut : {size_t{1}, size_t{5}, size_t{12}, size_t{36}, size_t{37}, p.size() - 396 - 1})
        CHECK_FALSE(ag4::parse_flac_cuesheet(std::span<const std::byte>(p).first(p.size() - cut)));
    // 255 tracks announced, none present
    fb::Bytes h(p.begin(), p.begin() + 396);
    h[395] = std::byte{255};
    CHECK_FALSE(ag4::parse_flac_cuesheet(h));
    // a track announcing 255 index points that are not there
    fb::Bytes t(p.begin(), p.begin() + 396 + 36);
    t[395] = std::byte{1};
    t[396 + 35] = std::byte{255};
    CHECK_FALSE(ag4::parse_flac_cuesheet(t));
}

TEST_CASE("flac walk: each block kept is charged to the memory budget, up to MaxMemoryPerHandle exactly", "[flac-metadata]") {
    std::vector<fb::Block> blocks;
    for (int i = 0; i < 10; ++i) blocks.push_back(fb::padding(1));
    const fb::Bytes file = fb::stream(blocks);
    const ag4::MemorySource src(file);
    ag4::Limits limits;
    limits.max_memory_per_handle = 10 * ag4::memory_bytes<ag4::FlacBlock>();
    ag4::Budget budget(limits);
    CHECK(ag4::walk_flac_blocks(src, 4, file.size(), kMax, budget).blocks.size() == 10);
    CHECK(budget.memory.used() == limits.max_memory_per_handle);
    limits.max_memory_per_handle -= 1;
    ag4::Budget less(limits);
    try {
        (void)ag4::walk_flac_blocks(src, 4, file.size(), kMax, less);
        FAIL("expected a Failure");
    } catch (const ag4::Failure& e) {
        CHECK(e.status() == AG4_LIMIT_EXCEEDED);
    }
}
