// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "core/budget.hpp"
#include "formats/mpeg_scan.hpp"
#include "formats/mpeg_vbr.hpp"
#include "formats/tag_extents.hpp"
#include "io/source.hpp"
#include "support/mpeg_builder.hpp"

#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

using namespace ag4;
using namespace ag4::mpeg;
using namespace testsupport::mpegb;

namespace {

FrameHeader header_of(const Bytes& f) {
    const auto h = parse_frame_header(std::span<const std::byte, 4>(f.data(), 4));
    REQUIRE(h.has_value());
    return *h;
}

std::optional<HeaderFrame> parse(const Bytes& f) { return parse_header_frame(f, header_of(f)); }

Bytes ascii(const char* s) { return text(s); }

Bytes read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Bytes b(c.size());
    std::memcpy(b.data(), c.data(), c.size());
    return b;
}

// The first frame of a file, found as the reader will find it: behind the leading tags, the first run of three frames.
Bytes first_frame_of(const Bytes& file) {
    MemorySource src(file);
    Diagnostics diag;
    const TagExtents tags = find_tag_extents(src, Limits::defaults(), diag);
    Budget budget(Limits::defaults());
    const auto run = find_first_run(src, tags.audio_start, tags.audio_end, budget);
    REQUIRE(run.has_value());
    const auto begin = file.begin() + static_cast<std::ptrdiff_t>(run->start);
    return Bytes(begin, begin + run->first.length);
}

}  // namespace

TEST_CASE("lame_crc16: the published check value of CRC-16/ARC") {
    const Bytes nine = ascii("123456789");
    CHECK(lame_crc16(0, nine) == 0xBB3D);
    CHECK(crc16_arc(nine.data(), nine.size()) == 0xBB3D);   // the builder's own implementation gives the same
    CHECK(lame_crc16(0, {}) == 0);
    const Bytes a = ascii("12345"), b = ascii("6789");
    CHECK(lame_crc16(lame_crc16(0, a), b) == 0xBB3D);       // in two steps
}

TEST_CASE("Xing header: the fields in the order of their flags") {
    XingSpec x;
    x.flags = 3;
    x.frames = 1000;
    x.bytes = 417000;
    const auto h = parse(xing_frame(FrameSpec{}, x));
    REQUIRE(h.has_value());
    CHECK(h->vbr.kind == VbrKind::Xing);
    CHECK(h->vbr.has_frames);
    CHECK(h->vbr.has_bytes);
    CHECK(h->vbr.frames == 1000);
    CHECK(h->vbr.bytes == 417000);
    CHECK(h->tag_offset == 36);
    CHECK_FALSE(h->lame.found);

    x.flags = 2;   // bytes only: they follow the flags directly
    const auto b = parse(xing_frame(FrameSpec{}, x));
    REQUIRE(b.has_value());
    CHECK_FALSE(b->vbr.has_frames);
    CHECK(b->vbr.bytes == 417000);
}

TEST_CASE("Xing header: with the table of contents and the quality") {
    XingSpec x;
    x.flags = 7;
    x.frames = 0x01020304;
    x.bytes = 0x0A0B0C0D;
    const auto seven = parse(xing_frame(FrameSpec{}, x));
    REQUIRE(seven.has_value());
    CHECK(seven->vbr.frames == 0x01020304);
    CHECK(seven->vbr.bytes == 0x0A0B0C0D);

    x.flags = 15;
    x.quality = 57;
    const auto fifteen = parse(xing_frame(FrameSpec{}, x));
    REQUIRE(fifteen.has_value());
    CHECK(fifteen->vbr.quality == 57);   // behind the 100 bytes of the table of contents

    x.flags = 9;   // frames and quality, no bytes and no table
    const auto nine = parse(xing_frame(FrameSpec{}, x));
    REQUIRE(nine.has_value());
    CHECK(nine->vbr.frames == 0x01020304);
    CHECK_FALSE(nine->vbr.has_bytes);
    CHECK(nine->vbr.quality == 57);
}

TEST_CASE("Info header, and the offsets for mono and MPEG 2") {
    XingSpec x;
    x.info = true;
    x.frames = 40;
    const auto info = parse(xing_frame(FrameSpec{}, x));
    REQUIRE(info.has_value());
    CHECK(info->vbr.kind == VbrKind::Info);

    FrameSpec mono;
    mono.mode = 3;
    CHECK(parse(xing_frame(mono, x))->tag_offset == 21);
    FrameSpec mpeg2;
    mpeg2.version = 2;
    mpeg2.kbps = 64;
    mpeg2.sample_rate = 22050;
    CHECK(parse(xing_frame(mpeg2, x))->tag_offset == 21);
    mpeg2.mode = 3;
    CHECK(parse(xing_frame(mpeg2, x))->tag_offset == 13);
}

TEST_CASE("VBRI header of Fraunhofer") {
    const auto h = parse(vbri_frame(FrameSpec{}, 1, 576, 75, 123456, 4321));
    REQUIRE(h.has_value());
    CHECK(h->vbr.kind == VbrKind::Vbri);
    CHECK(h->vbr.bytes == 123456);
    CHECK(h->vbr.frames == 4321);
    CHECK(h->vbr.quality == 75);
    CHECK(h->tag_offset == 36);
}

TEST_CASE("Xing behind a CRC, and behind a protection bit that lies") {
    FrameSpec crc;
    crc.crc = true;
    XingSpec x;
    x.frames = 77;
    const auto with_crc = parse(xing_frame(crc, x));
    REQUIRE(with_crc.has_value());
    CHECK(with_crc->tag_offset == 38);
    CHECK(with_crc->vbr.frames == 77);

    // the protection bit says "CRC follows", but the encoder wrote the header at the plain offset
    Bytes lying = xing_frame(FrameSpec{}, x);
    lying[1] = static_cast<std::byte>(static_cast<unsigned>(lying[1]) & 0xFEu);
    const auto found = parse(lying);
    REQUIRE(found.has_value());
    CHECK(found->tag_offset == 36);
    CHECK(found->vbr.frames == 77);
}

TEST_CASE("a frame without a header frame") {
    CHECK_FALSE(parse(frame(FrameSpec{})).has_value());
}

TEST_CASE("LAME tag: delay, padding, encoder and the CRC of the tag") {
    XingSpec x;
    x.info = true;
    x.frames = 100;
    x.bytes = 41800;
    x.lame = true;
    x.encoder = "LAME3.100";
    x.revision = 0;
    x.vbr_method = 1;
    x.delay = 576;
    x.padding = 1152;
    x.music_length = 41800;
    x.music_crc = 0x1234;
    const auto h = parse(xing_frame(FrameSpec{}, x));
    REQUIRE(h.has_value());
    REQUIRE(h->lame.found);
    CHECK(std::string(h->lame.encoder) == "LAME3.100");
    CHECK(h->lame.vbr_method == 1);
    CHECK(h->lame.encoder_delay == 576);
    CHECK(h->lame.encoder_padding == 1152);
    CHECK(h->lame.lowpass_hz == 16000);
    CHECK(h->lame.music_length == 41800);
    CHECK(h->lame.music_crc == 0x1234);
    CHECK(h->lame.tag_crc_valid);

    x.correct_tag_crc = false;
    const auto bad = parse(xing_frame(FrameSpec{}, x));
    REQUIRE(bad.has_value());
    CHECK(bad->lame.found);
    CHECK_FALSE(bad->lame.tag_crc_valid);

    // mono and MPEG 2: the CRC field lies inside the first 190 bytes (at 21 + 154 = 175 and 13 + 154 = 167) and counts as zero
    x.correct_tag_crc = true;
    for (FrameSpec s : {FrameSpec{3, 3, 128, 44100, false, 3, false}, FrameSpec{2, 3, 64, 22050, false, 3, false}, FrameSpec{2, 3, 64, 22050, false, 0, false}}) {
        const auto m = parse(xing_frame(s, x));
        REQUIRE(m.has_value());
        CHECK(m->lame.found);
        CHECK(m->lame.tag_crc_valid);
    }

    // delay and padding at their 12-bit limits
    x.correct_tag_crc = true;
    x.delay = 4095;
    x.padding = 4095;
    const auto edge = parse(xing_frame(FrameSpec{}, x));
    CHECK(edge->lame.encoder_delay == 4095);
    CHECK(edge->lame.encoder_padding == 4095);
}

TEST_CASE("LAME tag: only behind a header with all four fields, and only of a known revision and encoder") {
    XingSpec x;
    x.lame = true;
    x.delay = 576;
    x.revision = 2;
    CHECK_FALSE(parse(xing_frame(FrameSpec{}, x))->lame.found);   // an unknown revision
    x.revision = 1;
    CHECK(parse(xing_frame(FrameSpec{}, x))->lame.found);
    x.encoder = "XYZ3.100";
    CHECK_FALSE(parse(xing_frame(FrameSpec{}, x))->lame.found);   // not one of the encoders that write the tag
    x.encoder = "Lavc61.19";
    CHECK(parse(xing_frame(FrameSpec{}, x))->lame.found);
}

TEST_CASE("real files: the Info header and the Lavc tag that FFmpeg wrote") {
    // delay and padding as FFmpeg reports them for these files (PyAV 17): the start time of the stream is delay + 529 samples (1105), and the
    // decoded samples are frames * samples per frame - delay - padding (44100 of 40 * 1152; 22050 of 41 * 576)
    struct Expected {
        const char* name;
        uint32_t delay;
        uint32_t padding;
    };
    for (const Expected& e : {Expected{"no_tags_xing.mp3", 576, 1404}, Expected{"tagged.mp3", 576, 1404},
                              Expected{"with_cover.mp3", 576, 1404}, Expected{"mono_22k.mp3", 576, 990}}) {
        INFO(e.name);
        const Bytes frame = first_frame_of(read_file(std::string(AG4_TEST_DATA_DIR) + "/mp3/" + e.name));
        const auto h = parse_header_frame(frame, header_of(frame));
        REQUIRE(h.has_value());
        CHECK(h->vbr.kind == VbrKind::Info);
        REQUIRE(h->lame.found);
        CHECK(std::string(h->lame.encoder).rfind("Lavc", 0) == 0);
        CHECK(h->lame.encoder_delay == e.delay);
        CHECK(h->lame.encoder_padding == e.padding);
        CHECK(h->lame.tag_crc_valid);   // FFmpeg computed this CRC: the reflected polynomial is the right one (lesson L10 of AG3)
    }
    // files without a header frame
    for (const char* name : {"no_tags_cbr.mp3", "id3v1_only.mp3", "id3v23_comm.mp3"}) {
        INFO(name);
        const Bytes frame = first_frame_of(read_file(std::string(AG4_TEST_DATA_DIR) + "/mp3/" + name));
        CHECK_FALSE(parse_header_frame(frame, header_of(frame)).has_value());
    }
}

TEST_CASE("header_is_plausible: the rules of AG3") {
    const FrameHeader h = header_of(frame(FrameSpec{}));   // 128 kbit/s, 44.1 kHz: 417.96 bytes per frame on average
    const uint64_t audio = 417 + cbr(1000, FrameSpec{}).size();   // the header frame and 1000 frames

    VbrHeader info{VbrKind::Info, true, true, 1000, static_cast<uint32_t>(audio), 0};
    CHECK(header_is_plausible(info, h, audio));
    info.frames = 1025;   // 2.5 % more frames than the file has
    CHECK_FALSE(header_is_plausible(info, h, audio));
    info.frames = 1000;
    info.bytes = static_cast<uint32_t>(audio * 101 / 100);   // 1 % more bytes: too much for a constant bit rate
    CHECK_FALSE(header_is_plausible(info, h, audio));

    VbrHeader xing{VbrKind::Xing, true, true, 1000, static_cast<uint32_t>(audio * 130 / 100), 0};
    CHECK_FALSE(header_is_plausible(xing, h, audio));   // 30 %
    xing.bytes = static_cast<uint32_t>(audio * 120 / 100);
    CHECK(header_is_plausible(xing, h, audio));         // 20 %
    xing.has_bytes = false;
    xing.bytes = 0;
    CHECK(header_is_plausible(xing, h, audio));         // a frame count alone says nothing about the size

    VbrHeader empty{VbrKind::Xing, false, false, 0, 0, 0};
    CHECK_FALSE(header_is_plausible(empty, h, audio));
}
