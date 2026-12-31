// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "formats/mpeg_frame.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

using namespace ag4;
using namespace ag4::mpeg;

namespace {

// Every combination of the standard, written by tools/check/gen_mpeg_cases.py from the tables and formulas of ISO 11172-3 / 13818-3 in Python.
struct Case {
    uint8_t bytes[4];
    int valid;
    int version;       // the bits of the header: 0 = MPEG 2.5, 2 = MPEG 2, 3 = MPEG 1
    int layer;         // 1 to 3
    int mode;          // ChannelMode
    uint32_t bitrate;  // bit/s
    uint32_t sample_rate;
    uint32_t samples;
    uint32_t length;
    int side_info_offset;
};

const Case kCases[] = {
#include "mpeg_header_cases.inc"
};

std::optional<FrameHeader> parse(std::array<uint8_t, 4> b) {
    std::array<std::byte, 4> bytes{std::byte{b[0]}, std::byte{b[1]}, std::byte{b[2]}, std::byte{b[3]}};
    return parse_frame_header(bytes);
}

FrameHeader must_parse(std::array<uint8_t, 4> b) {
    auto h = parse(b);
    REQUIRE(h.has_value());
    return *h;
}

}  // namespace

TEST_CASE("mpeg frame: every header of the standard decodes to the values of the Python reference") {
    size_t valid = 0;
    size_t invalid = 0;
    for (const Case& c : kCases) {
        const auto h = parse({c.bytes[0], c.bytes[1], c.bytes[2], c.bytes[3]});
        INFO("header " << std::hex << int(c.bytes[0]) << " " << int(c.bytes[1]) << " " << int(c.bytes[2]) << " " << int(c.bytes[3]));
        REQUIRE(h.has_value() == (c.valid != 0));
        if (!c.valid) {
            ++invalid;
            continue;
        }
        ++valid;
        CHECK(static_cast<int>(h->version) == c.version);
        CHECK(static_cast<int>(h->layer) == c.layer);
        CHECK(static_cast<int>(h->mode) == c.mode);
        CHECK(h->bitrate == c.bitrate);
        CHECK(h->sample_rate == c.sample_rate);
        CHECK(h->samples == c.samples);
        CHECK(h->length == c.length);
        CHECK(h->side_info_offset == c.side_info_offset);
    }
    CHECK(valid == 3 * 3 * 14 * 3 * 2 * 4);  // version x layer x bit rate index x sample rate index x padding x mode
    CHECK(invalid == 11 + 6);                // every sync bit, and the six reserved or unsupported field values
}

TEST_CASE("mpeg frame: kMaxFrameLength is the longest frame of the tables, and 1729 for MPEG 1") {
    uint32_t longest = 0;
    uint32_t longest_mpeg1 = 0;
    for (const Case& c : kCases) {
        if (!c.valid) continue;
        longest = std::max(longest, c.length);
        if (c.version == 3) longest_mpeg1 = std::max(longest_mpeg1, c.length);
    }
    CHECK(longest == kMaxFrameLength);
    CHECK(longest_mpeg1 == 1729);
}

TEST_CASE("mpeg frame: published frame lengths") {
    // Layer III, MPEG 1, 128 kbit/s at 44.1 kHz: 417 bytes, 418 with the padding bit (the numbers of the Fraunhofer / ISO documentation)
    CHECK(must_parse({0xFF, 0xFB, 0x90, 0x00}).length == 417);
    CHECK(must_parse({0xFF, 0xFB, 0x92, 0x00}).length == 418);
    // 128 kbit/s at 48 kHz: 144 * 128000 / 48000 = 384; at 32 kHz: 576
    CHECK(must_parse({0xFF, 0xFB, 0x94, 0x00}).length == 384);
    CHECK(must_parse({0xFF, 0xFB, 0x98, 0x00}).length == 576);
    // Layer I, 384 kbit/s at 44.1 kHz: 104 slots of 4 bytes = 416 (the division is done before the multiplication by 4)
    CHECK(must_parse({0xFF, 0xFF, 0xC0, 0x00}).length == 416);
    // MPEG 2 Layer III, 64 kbit/s at 22.05 kHz: 72 * 64000 / 22050 = 208
    CHECK(must_parse({0xFF, 0xF3, 0x80, 0x00}).length == 208);
    // MPEG 2.5 Layer III, 8 kbit/s at 8 kHz: 72 * 8000 / 8000 = 72
    CHECK(must_parse({0xFF, 0xE3, 0x18, 0x00}).length == 72);
}

TEST_CASE("mpeg frame: samples per frame and the decoded fields of one header") {
    const FrameHeader h = must_parse({0xFF, 0xFB, 0x90, 0x64});  // MPEG 1 Layer III, no CRC, 128 kbit/s, 44.1 kHz, joint stereo
    CHECK(h.version == Version::Mpeg1);
    CHECK(h.layer == Layer::III);
    CHECK(h.protection_absent);
    CHECK(h.bitrate == 128000);
    CHECK(h.sample_rate == 44100);
    CHECK(h.samples == 1152);
    CHECK(h.mode == ChannelMode::JointStereo);  // 0x64 = 01 10 01 00: the mode bits are 01
    CHECK(must_parse({0xFF, 0xF3, 0x80, 0xC4}).samples == 576);  // MPEG 2 Layer III
    CHECK(must_parse({0xFF, 0xE3, 0x18, 0xC4}).samples == 576);  // MPEG 2.5 Layer III
    CHECK(must_parse({0xFF, 0xFF, 0xC0, 0x00}).samples == 384);  // Layer I
    CHECK(must_parse({0xFF, 0xFD, 0x90, 0x00}).samples == 1152);  // Layer II
}

TEST_CASE("mpeg frame: same_stream compares version, layer and sample rate only") {
    const FrameHeader a = must_parse({0xFF, 0xFB, 0x90, 0x00});   // 128 kbit/s, 44.1 kHz
    const FrameHeader b = must_parse({0xFF, 0xFB, 0xB2, 0xC0});   // 160 kbit/s, 44.1 kHz, padding, mono
    CHECK(same_stream(a, b));
    CHECK_FALSE(same_stream(a, must_parse({0xFF, 0xFB, 0x94, 0x00})));  // 48 kHz
    CHECK(same_stream(a, must_parse({0xFF, 0xFA, 0x90, 0x00})));        // the CRC protection bit is not part of the stream
    CHECK_FALSE(same_stream(a, must_parse({0xFF, 0xFD, 0x90, 0x00})));  // Layer II
    CHECK_FALSE(same_stream(a, must_parse({0xFF, 0xF3, 0x80, 0x00})));  // MPEG 2
}
