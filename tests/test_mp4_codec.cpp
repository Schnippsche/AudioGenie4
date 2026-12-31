// SPDX-License-Identifier: LGPL-2.1-or-later
// The codec configurations of the MP4 family (docs/formats/mp4-sources.md sections 4.2 to 4.7, plan Decisions 2, 3 and 5): esds and its descriptors, the
// AudioSpecificConfig, dac3 / dec3 (ETSI TS 102 366 Annex F), dOps (Opus in ISOBMFF), dfLa (FLAC in ISOBMFF), the ALAC cookie, the MPEG audio frame header
// of the first sample.  The expected values are laid out here bit by bit from the digest (B("...") is a string of bits, spaces ignored, padded with zeros
// to a byte; H("...") is hex) or come from the test builder, which was checked against FFmpeg and mutagen; never from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "formats/mp4_codec.hpp"
#include "formats/mp4_movie.hpp"
#include "io/source.hpp"
#include "support/mp4_builder.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mb = testsupport::mp4b;
using ag4::Codec;
using ag4::Mp4AscSignalling;
using ag4::Mp4Issues;
using ag4::Severity;
using ag4::mp4_type;
using mb::Bytes;

namespace {

Bytes B(std::string_view bits) {
    Bytes out;
    unsigned cur = 0, n = 0;
    for (char c : bits) {
        if (c == ' ') continue;
        REQUIRE((c == '0' || c == '1'));
        cur = (cur << 1) | static_cast<unsigned>(c - '0');
        if (++n == 8) {
            out.push_back(static_cast<std::byte>(cur));
            cur = 0;
            n = 0;
        }
    }
    if (n != 0) out.push_back(static_cast<std::byte>(cur << (8 - n)));
    return out;
}

Bytes H(std::string_view hex) {
    Bytes out;
    int hi = -1;
    for (char c : hex) {
        if (c == ' ') continue;
        const int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : c - 'a' + 10;
        if (hi < 0) {
            hi = v;
        } else {
            out.push_back(static_cast<std::byte>(hi * 16 + v));
            hi = -1;
        }
    }
    REQUIRE(hi < 0);
    return out;
}

bool has(const Mp4Issues& issues, std::string_view text, Severity severity = Severity::Warning) {
    return std::any_of(issues.begin(), issues.end(), [&](const ag4::Mp4Issue& i) { return i.severity == severity && i.text.find(text) != std::string::npos; });
}

Bytes head(const Bytes& b, size_t n) { return Bytes(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(n)); }

std::span<const std::byte> sp(const Bytes& b) { return std::span<const std::byte>(b.data(), b.size()); }

struct Asc {
    Mp4Issues issues;
    std::optional<ag4::Mp4AudioSpecificConfig> c;
    explicit Asc(const Bytes& bytes) { c = ag4::parse_audio_specific_config(sp(bytes), 1000, "asc", issues); }
    const ag4::Mp4AudioSpecificConfig& v() const {
        REQUIRE(c.has_value());
        return *c;
    }
};
Asc asc_bits(std::string_view bits) { return Asc(B(bits)); }

struct Esds {
    Mp4Issues issues;
    std::optional<ag4::Mp4Esds> e;
    explicit Esds(const Bytes& bytes) { e = ag4::parse_esds(sp(bytes), 500, "esds", issues); }
    const ag4::Mp4Esds& v() const {
        REQUIRE(e.has_value());
        return *e;
    }
};

// The payload of the first box of `type` in a built box.
Bytes payload_of(const Bytes& box) { return Bytes(box.begin() + 8, box.end()); }

// The esds of the digest example, written out by hand: ES_Descriptor (id 0, no flags) { DecoderConfigDescriptor (OTI 0x40, stream type 5 / upStream 0 /
// reserved 1 = 0x15, buffer 0x001800, max 128000, avg 120000) { DecoderSpecificInfo 12 10 }, SLConfigDescriptor 02 }.
const char* kEsdsHand = "00 00 00 00  03 19 00 00 00  04 11 40 15 00 18 00 00 01 F4 00 00 01 D4 C0  05 02 12 10  06 01 02";

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// esds
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("esds: every field of the hand-made descriptors", "[mp4]") {
    const Esds r(H(kEsdsHand));
    const ag4::Mp4Esds& e = r.v();
    CHECK(e.es_id == 0);
    CHECK(e.stream_priority == 0);
    CHECK_FALSE(e.depends_on_es_id);
    CHECK_FALSE(e.url);
    CHECK_FALSE(e.ocr_es_id);
    REQUIRE(e.has_decoder_config);
    CHECK(e.object_type == 0x40);
    CHECK(e.stream_type == 5);
    CHECK_FALSE(e.up_stream);
    CHECK(e.buffer_size_db == 0x1800);
    CHECK(e.max_bitrate == 128000);
    CHECK(e.avg_bitrate == 120000);
    REQUIRE(e.has_decoder_specific_info);
    CHECK(e.decoder_specific_info == H("12 10"));
    CHECK(r.issues.empty());
}

TEST_CASE("esds: the four-byte length form 80 80 80 nn", "[mp4]") {
    // the same descriptors with every length written as four bytes (FFmpeg's form): DecoderSpecificInfo 2, DecoderConfig 13 + 7 = 20, ES 3 + 25 + 6 = 34
    const Esds r(H("00 00 00 00  03 80 80 80 22 00 00 00  04 80 80 80 14 40 15 00 18 00 00 01 F4 00 00 01 D4 C0  05 80 80 80 02 12 10  06 80 80 80 01 02"));
    REQUIRE(r.e.has_value());
    CHECK(r.e->has_decoder_config);
    CHECK(r.e->object_type == 0x40);
    CHECK(r.e->avg_bitrate == 120000);
    CHECK(r.e->decoder_specific_info == H("12 10"));
    CHECK(r.issues.empty());
}

TEST_CASE("esds: lengths of one to four bytes decode to the same value", "[mp4]") {
    // DecoderSpecificInfo of 130 bytes: 0x81 0x02 = (1 << 7) | 2 (hand-coded two-byte lengths); DecoderConfig 13 + (1 + 2 + 130) = 146 = 0x81 0x12;
    // ES_Descriptor 3 + (1 + 2 + 146) + 3 = 155 = 0x81 0x1B
    Bytes dsi;
    for (int i = 0; i < 130; ++i) dsi.push_back(static_cast<std::byte>(i));
    const Bytes two = mb::cat({H("00 00 00 00  03 81 1B 00 00 00  04 81 12 40 15 00 18 00 00 01 F4 00 00 01 D4 C0  05 81 02"), dsi, H("06 01 02")});
    const Esds a(two);
    REQUIRE(a.e.has_value());
    CHECK(a.e->decoder_specific_info == dsi);
    CHECK(a.issues.empty());
    // the builder at every width (3 and 4 bytes via 0x80 padding)
    for (unsigned width = 1; width <= 4; ++width) {
        INFO(width);
        mb::EsdsSpec s;
        s.length_bytes = width;
        s.decoder_specific_info = dsi;
        s.avg_bitrate = 7;
        const Esds b(payload_of(mb::esds(s)));
        REQUIRE(b.e.has_value());
        CHECK(b.e->decoder_specific_info == dsi);
        CHECK(b.e->avg_bitrate == 7);
        CHECK(b.issues.empty());
    }
}

TEST_CASE("esds: a length of five bytes is refused, a length past the box is clamped and reported", "[mp4]") {
    {   // the DecoderSpecificInfo length has a fifth byte: the config fields stay, the DSI is lost
        const Esds r(H("00 00 00 00  03 18 00 00 00  04 13 40 15 00 18 00 00 01 F4 00 00 01 D4 C0  05 80 80 80 80 01"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->has_decoder_config);
        CHECK(r.e->avg_bitrate == 120000);
        CHECK_FALSE(r.e->has_decoder_specific_info);
        CHECK(has(r.issues, "more than 4 bytes"));
    }
    {   // the DSI says 9 bytes, 2 are left: clamped to the ES_Descriptor around it
        const Esds r(H("00 00 00 00  03 16 00 00 00  04 11 40 15 00 18 00 00 01 F4 00 00 01 D4 C0  05 09 12 10"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->decoder_specific_info == H("12 10"));
        CHECK(has(r.issues, "clamped"));
    }
    {   // the ES_Descriptor says 200 bytes, the box ends earlier
        const Esds r(H("00 00 00 00  03 81 48 00 00 00  04 11 40 15 00 18 00 00 01 F4 00 00 01 D4 C0  05 02 12 10"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->decoder_specific_info == H("12 10"));
        CHECK(has(r.issues, "clamped"));
    }
    {   // a length cut off in the middle
        const Esds r(H("00 00 00 00  03 80"));
        CHECK_FALSE(r.e.has_value());
        CHECK(has(r.issues, "cut off"));
    }
}

TEST_CASE("esds: version, short boxes and a first descriptor that is not the ES_Descriptor", "[mp4]") {
    CHECK_FALSE(Esds(Bytes{}).e.has_value());
    CHECK_FALSE(Esds(H("00 00 00")).e.has_value());
    {
        const Esds r(H("01 00 00 00  03 19 00 00 00  04 11 40 15 00 18 00 00 01 F4 00 00 01 D4 C0  05 02 12 10  06 01 02"));
        CHECK_FALSE(r.e.has_value());
        CHECK(has(r.issues, "version 1"));
    }
    {
        const Esds r(H("00 00 00 00  04 11 40 15 00 18 00 00 01 F4 00 00 01 D4 C0"));
        CHECK_FALSE(r.e.has_value());
        CHECK(has(r.issues, "not the ES_Descriptor"));
    }
    {   // only the tag: no room for a length
        const Esds r(H("00 00 00 00  03"));
        CHECK_FALSE(r.e.has_value());
        CHECK(has(r.issues, "does not fit"));
    }
}

TEST_CASE("esds: the flags of the ES_Descriptor and their skipped fields", "[mp4]") {
    mb::EsdsSpec s;
    s.es_id = 0x1234;
    s.priority = 9;
    s.depends_on_es_id = 0x0102;
    s.url = "http://x/y";
    s.ocr_es_id = 0x0304;
    s.decoder_specific_info = H("11 90");
    s.oti = 0x66;
    s.avg_bitrate = 99;
    s.max_bitrate = 101;
    s.buffer_size = 0x012345;
    const Esds r(payload_of(mb::esds(s)));
    const ag4::Mp4Esds& e = r.v();
    CHECK(e.es_id == 0x1234);
    CHECK(e.stream_priority == 9);
    REQUIRE(e.depends_on_es_id);
    CHECK(*e.depends_on_es_id == 0x0102);
    REQUIRE(e.url);
    CHECK(*e.url == "http://x/y");
    REQUIRE(e.ocr_es_id);
    CHECK(*e.ocr_es_id == 0x0304);
    REQUIRE(e.has_decoder_config);
    CHECK(e.object_type == 0x66);
    CHECK(e.buffer_size_db == 0x012345);
    CHECK(e.max_bitrate == 101);
    CHECK(e.avg_bitrate == 99);
    CHECK(e.decoder_specific_info == H("11 90"));
    CHECK(r.issues.empty());
    // each flag alone
    for (int which = 0; which < 3; ++which) {
        mb::EsdsSpec t;
        t.decoder_specific_info = H("12 10");
        if (which == 0) t.depends_on_es_id = 7;
        if (which == 1) t.url = "abc";
        if (which == 2) t.ocr_es_id = 9;
        const Esds q(payload_of(mb::esds(t)));
        REQUIRE(q.e.has_value());
        CHECK(q.e->object_type == 0x40);
        CHECK(q.e->decoder_specific_info == H("12 10"));
    }
}

TEST_CASE("esds: an ES_Descriptor cut off inside its optional fields keeps what was read", "[mp4]") {
    {   // URL_Flag with URLlength 200, 4 bytes follow
        const Esds r(H("00 00 00 00  03 08 00 07 40 C8 01 02 03 04"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->es_id == 7);
        CHECK_FALSE(r.e->has_decoder_config);
        CHECK(has(r.issues, "URLstring"));
    }
    {   // dependsOn flag without its two bytes
        const Esds r(H("00 00 00 00  03 04 00 07 80 01"));
        REQUIRE(r.e.has_value());
        CHECK(has(r.issues, "dependsOn_ES_ID"));
    }
    {   // OCR flag without its bytes
        const Esds r(H("00 00 00 00  03 03 00 07 20"));
        REQUIRE(r.e.has_value());
        CHECK(has(r.issues, "OCR_ES_Id"));
    }
    {   // URL length byte missing
        const Esds r(H("00 00 00 00  03 03 00 07 40"));
        REQUIRE(r.e.has_value());
        CHECK(has(r.issues, "URLlength"));
    }
    {   // fewer than the 3 fixed bytes
        const Esds r(H("00 00 00 00  03 02 00 07"));
        CHECK_FALSE(r.e.has_value());
    }
}

TEST_CASE("esds: DecoderConfigDescriptor rules: short body, stream type, forbidden object type, second descriptors, unknown tags", "[mp4]") {
    {   // 12 bytes instead of 13
        const Esds r(H("00 00 00 00  03 11 00 00 00  04 0C 40 15 00 18 00 00 01 F4 00 00 01 D4"));
        REQUIRE(r.e.has_value());
        CHECK_FALSE(r.e->has_decoder_config);
        CHECK(has(r.issues, "13 are needed"));
    }
    {   // stream type 4 (visual) in an audio entry
        mb::EsdsSpec s;
        s.stream_type = 4;
        const Esds r(payload_of(mb::esds(s)));
        REQUIRE(r.e.has_value());
        CHECK(r.e->stream_type == 4);
        CHECK(has(r.issues, "not audio (5)"));
    }
    {   // OTI 0
        mb::EsdsSpec s;
        s.oti = 0;
        const Esds r(payload_of(mb::esds(s)));
        REQUIRE(r.e.has_value());
        CHECK(has(r.issues, "0x00 is forbidden"));
    }
    {   // upStream bit
        const Esds r(H("00 00 00 00  03 12 00 00 00  04 0D 40 17 00 18 00 00 01 F4 00 00 01 D4 C0"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->up_stream);
        CHECK(r.e->stream_type == 5);
    }
    {   // an unknown tag before the DecoderConfigDescriptor, a second one behind it, a second DecoderSpecificInfo: the first of each counts
        const Esds r(H("00 00 00 00  03 28 00 00 00  99 01 AA  04 11 40 15 00 18 00 00 01 F4 00 00 01 D4 C0  05 02 12 10  04 0D 69 15 00 00 00 00 00 00 00 00 00 00 00"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->object_type == 0x40);
        CHECK(r.e->decoder_specific_info == H("12 10"));
    }
    {   // no DecoderConfigDescriptor at all
        const Esds r(H("00 00 00 00  03 06 00 00 00  06 01 02"));
        REQUIRE(r.e.has_value());
        CHECK_FALSE(r.e->has_decoder_config);
        CHECK(has(r.issues, "no DecoderConfigDescriptor"));
    }
    {   // MPEG audio: no DecoderSpecificInfo
        mb::EsdsSpec s;
        s.oti = 0x6B;
        const Esds r(payload_of(mb::esds(s)));
        REQUIRE(r.e.has_value());
        CHECK(r.e->object_type == 0x6B);
        CHECK_FALSE(r.e->has_decoder_specific_info);
        CHECK(r.issues.empty());
    }
}

TEST_CASE("esds: every truncation of a valid box is survived", "[mp4]") {
    const Bytes full = H(kEsdsHand);
    for (size_t n = 0; n <= full.size(); ++n) {
        INFO(n);
        const Bytes cut(full.begin(), full.begin() + static_cast<std::ptrdiff_t>(n));
        const Esds r(cut);
        if (n < 6) CHECK_FALSE(r.e.has_value());
        if (n == full.size()) CHECK(r.issues.empty());
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// AudioSpecificConfig
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("asc: AAC-LC 44100 stereo, bit by bit", "[mp4]") {
    const Bytes bytes = B("00010 0100 0010 000");
    REQUIRE(bytes == H("12 10"));   // the well-known 1210
    const Asc r(bytes);
    const auto& c = r.v();
    CHECK(c.signalling == Mp4AscSignalling::None);
    CHECK(c.outer_audio_object_type == 2);
    CHECK(c.audio_object_type == 2);
    CHECK(c.sampling_frequency_index == 4);
    CHECK(c.core_sample_rate == 44100);
    CHECK(c.channel_configuration == 2);
    CHECK(c.channels == 2);
    CHECK(c.output_sample_rate == 44100);
    CHECK(c.output_channels == 2);
    CHECK_FALSE(c.sbr);
    CHECK_FALSE(c.ps);
    CHECK(c.extension_audio_object_type == 0);
    CHECK(c.specific_config_parsed);
    CHECK(c.frame_length == 1024);
    CHECK(c.complete);
    CHECK(c.profile() == 2);
    CHECK(r.issues.empty());
}

TEST_CASE("asc: the sampling frequency table, all 13 indexes", "[mp4]") {
    const uint32_t rates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    for (unsigned i = 0; i < 13; ++i) {
        std::string bits = "00010 ";
        for (int b = 3; b >= 0; --b) bits += ((i >> b) & 1) ? '1' : '0';
        bits += " 0001 000";
        const Asc r = asc_bits(bits);
        INFO(i);
        CHECK(r.v().core_sample_rate == rates[i]);
        CHECK(r.v().channels == 1);
        CHECK(r.issues.empty());
    }
}

TEST_CASE("asc: the explicit 24-bit rate and the reserved indexes", "[mp4]") {
    {
        const Asc r = asc_bits("00010 1111 000000001001001110101000 0010 000");   // 0x0093A8
        CHECK(r.v().sampling_frequency_index == 15);
        CHECK(r.v().core_sample_rate == 37800);
        CHECK(r.v().channels == 2);
        CHECK(r.v().output_sample_rate == 37800);
        CHECK(r.issues.empty());
    }
    {
        const Asc r = asc_bits("00010 1111 000000000000000000000000 0010 000");
        CHECK(r.v().core_sample_rate == 0);
        CHECK(has(r.issues, "explicit sampling frequency is 0"));
    }
    for (const char* idx : {"1101", "1110"}) {
        const Asc r = asc_bits(std::string("00010 ") + idx + " 0010 000");
        CHECK(r.v().core_sample_rate == 0);
        CHECK(r.v().output_sample_rate == 0);
        CHECK(r.v().channels == 2);
        CHECK(has(r.issues, "is reserved"));
    }
}

TEST_CASE("asc: the audio object type escape 31 + 6 bits", "[mp4]") {
    {
        const Asc r = asc_bits("11111 000100 0100 0010");   // 32 + 4 = 36 (ALS)
        CHECK(r.v().audio_object_type == 36);
        CHECK(r.v().core_sample_rate == 44100);
        CHECK(r.v().channels == 2);
        CHECK_FALSE(r.v().specific_config_parsed);
        CHECK(r.v().frame_length == 0);
        CHECK(r.issues.empty());
    }
    {
        const Asc r = asc_bits("11111 000010 0011 0001");   // 34 = Layer-3, 48000, mono
        CHECK(r.v().audio_object_type == 34);
        CHECK(r.v().core_sample_rate == 48000);
        CHECK(r.v().profile() == 34);
    }
    {
        const Asc r = asc_bits("11111 111111 0100 0010");   // 32 + 63
        CHECK(r.v().audio_object_type == 95);
    }
    {   // the escape consumes bits: 11111 then only 3 bits left of the 6
        const Asc r(H("F8"));
        CHECK_FALSE(r.c.has_value());
    }
}

TEST_CASE("asc: the channel configurations", "[mp4]") {
    struct Row {
        unsigned cfg, channels;
    };
    const Row rows[] = {{1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 5}, {6, 6}, {7, 8}, {11, 7}, {12, 8}, {13, 24}, {14, 8}};
    for (const Row& row : rows) {
        std::string bits = "00010 0100 ";
        for (int b = 3; b >= 0; --b) bits += ((row.cfg >> b) & 1) ? '1' : '0';
        bits += " 000";
        const Asc r = asc_bits(bits);
        INFO(row.cfg);
        CHECK(r.v().channels == row.channels);
        CHECK(r.v().output_channels == row.channels);
        CHECK(r.issues.empty());
    }
    for (unsigned cfg : {8u, 9u, 10u, 15u}) {
        std::string bits = "00010 0100 ";
        for (int b = 3; b >= 0; --b) bits += ((cfg >> b) & 1) ? '1' : '0';
        bits += " 000";
        const Asc r = asc_bits(bits);
        INFO(cfg);
        CHECK(r.v().channels == 0);
        CHECK(r.v().channel_configuration == cfg);
        CHECK(has(r.issues, "channel configuration " + std::to_string(cfg) + " is reserved"));
    }
}

TEST_CASE("asc: GASpecificConfig fields", "[mp4]") {
    {   // frameLengthFlag: 960
        const Asc r = asc_bits("00010 0100 0010 1 0 0");
        CHECK(r.v().frame_length_flag);
        CHECK(r.v().frame_length == 960);
    }
    {   // ER AAC LD: 512 / 480; epConfig present
        const Asc a = asc_bits("10111 0100 0010 0 0 0 00");
        CHECK(a.v().audio_object_type == 23);
        CHECK(a.v().frame_length == 512);
        CHECK(a.v().ep_config == 0);
        const Asc b = asc_bits("10111 0100 0010 1 0 0 00");
        CHECK(b.v().frame_length == 480);
    }
    {   // dependsOnCoreCoder with a 14-bit delay
        const Asc r = asc_bits("00010 0100 0010 0 1 00000000000101 0");
        CHECK(r.v().depends_on_core_coder);
        CHECK(r.v().core_coder_delay == 5);
        CHECK_FALSE(r.v().extension_flag);
        CHECK(r.v().complete);
    }
    {   // layerNr of AAC scalable (6)
        const Asc r = asc_bits("00110 0100 0010 0 0 0 101");
        CHECK(r.v().layer_nr == 5);
        CHECK(r.v().complete);
    }
    {   // an extensionFlag3 that is set
        const Asc r = asc_bits("00010 0100 0010 0 0 1 1");
        CHECK(r.v().extension_flag);
        CHECK(has(r.issues, "extensionFlag3 is set"));
    }
    {   // every object type of the GA set is parsed; the others are not
        for (unsigned aot : {1u, 2u, 3u, 4u, 6u, 7u, 17u, 19u, 20u, 21u, 22u, 23u}) {
            INFO(aot);
            std::string bits;
            for (int b = 4; b >= 0; --b) bits += ((aot >> b) & 1) ? '1' : '0';
            bits += " 0100 0010 0 0 0";
            if (aot == 6 || aot == 20) bits += " 000";
            if (aot >= 17) bits += " 00";
            const Asc r = asc_bits(bits);
            CHECK(r.v().specific_config_parsed);
            CHECK(r.v().complete);
        }
        const Asc other = asc_bits("01000 0100 0010 0000");   // CELP (8)
        CHECK_FALSE(other.v().specific_config_parsed);
    }
}

TEST_CASE("asc: ER object types with resilience flags and sub frames keep the position exact (a backward SBR signal behind them is found)", "[mp4]") {
    const char* sbr = " 01010110111 00101 1 0011";
    struct Case {
        const char* bits;
    };
    // 22 with extensionFlag: numOfSubFrame 5, layer_length 11, flag3
    // 20 with extensionFlag: layerNr 3, the three resilience flags, flag3, epConfig
    // 17 with extensionFlag: the three resilience flags, flag3, epConfig
    // 23 with extensionFlag: the three resilience flags, flag3, epConfig
    const std::string cases[] = {"10110 0100 0010 0 0 1 00000 00000000000 0 00", "10100 0100 0010 0 0 1 011 000 0 00", "10001 0100 0010 0 0 1 000 0 00",
                                 "10111 0100 0010 0 0 1 000 0 00"};
    for (const std::string& c : cases) {
        INFO(c);
        const Asc r = asc_bits(c + sbr);
        CHECK(r.v().complete);
        CHECK(r.v().ep_config == 0);
        CHECK(r.v().signalling == Mp4AscSignalling::Backward);
        CHECK(r.v().sbr);
        CHECK(r.v().extension_sample_rate == 48000);
    }
    // the non-ER object type 2 has no epConfig: the signal follows the extension flag directly
    const Asc plain = asc_bits(std::string("00010 0100 0010 0 0 1 0") + sbr);
    CHECK(plain.v().sbr);
    CHECK(plain.v().extension_sample_rate == 48000);
}

TEST_CASE("asc: epConfig 2 and 3 are reported and nothing behind them is read", "[mp4]") {
    for (const char* ep : {"10", "11"}) {
        const Asc r = asc_bits(std::string("10111 0100 0010 0 0 0 ") + ep + " 01010110111 00101 1 0011");
        CHECK(r.v().ep_config == (std::string(ep) == "10" ? 2u : 3u));
        CHECK(has(r.issues, "is not supported"));
        CHECK(r.v().signalling == Mp4AscSignalling::None);
        CHECK_FALSE(r.v().sbr);
    }
}

TEST_CASE("asc: hierarchical SBR (object type 5) and PS (29)", "[mp4]") {
    {
        const Asc r = asc_bits("00101 0110 0010 0011 00010 000");   // SBR, core 24000 stereo, extension 48000, core AOT 2
        const auto& c = r.v();
        CHECK(c.signalling == Mp4AscSignalling::Hierarchical);
        CHECK(c.outer_audio_object_type == 5);
        CHECK(c.audio_object_type == 2);
        CHECK(c.extension_audio_object_type == 5);
        CHECK(c.sbr);
        CHECK_FALSE(c.ps);
        CHECK(c.core_sample_rate == 24000);
        CHECK(c.extension_sampling_frequency_index == 3);
        CHECK(c.extension_sample_rate == 48000);
        CHECK(c.output_sample_rate == 48000);
        CHECK(c.channels == 2);
        CHECK(c.output_channels == 2);
        CHECK(c.profile() == 5);
        CHECK(c.specific_config_parsed);
        CHECK(c.frame_length == 1024);
        CHECK(r.issues.empty());
    }
    {
        const Asc r = asc_bits("11101 0110 0001 0011 00010 000");   // PS, mono core
        const auto& c = r.v();
        CHECK(c.outer_audio_object_type == 29);
        CHECK(c.audio_object_type == 2);
        CHECK(c.sbr);
        CHECK(c.ps);
        CHECK(c.channels == 1);
        CHECK(c.output_channels == 2);
        CHECK(c.output_sample_rate == 48000);
        CHECK(c.profile() == 29);
    }
    {   // an explicit extension rate
        const Asc r = asc_bits("00101 0110 0010 1111 000000001100001101010000 00010 000");   // 0x00C350 = 50000
        CHECK(r.v().extension_sample_rate == 50000);
        CHECK(r.v().output_sample_rate == 50000);
    }
    {   // the core object type through the escape
        const Asc r = asc_bits("00101 0110 0010 0011 11111 000100 0000");   // 36
        CHECK(r.v().audio_object_type == 36);
        CHECK(r.v().outer_audio_object_type == 5);
        CHECK_FALSE(r.v().specific_config_parsed);
    }
    {   // a reserved extension index
        const Asc r = asc_bits("00101 0110 0010 1101 00010 000");
        CHECK(r.v().extension_sample_rate == 0);
        CHECK(r.v().output_sample_rate == 0);
        CHECK(has(r.issues, "extension sampling frequency index 13 is reserved"));
    }
    {   // core object type 22 reads the extensionChannelConfiguration
        const Asc r = asc_bits("00101 0110 0010 0011 10110 0010 0 0 0 00");
        CHECK(r.v().audio_object_type == 22);
        CHECK(r.v().extension_channel_configuration == 2);
        CHECK(r.v().specific_config_parsed);
        CHECK(r.v().complete);
        CHECK(r.v().ep_config == 0);
    }
    {   // no backward probing behind the hierarchical form: the bits that would be a sync are ignored
        const Asc r = asc_bits("00101 0110 0010 0011 00010 000 01010110111 00101 1 0011");
        CHECK(r.v().signalling == Mp4AscSignalling::Hierarchical);
        CHECK(r.v().extension_sample_rate == 48000);
        CHECK(r.v().core_sample_rate == 24000);
    }
    {   // truncated inside the signalling: the outer type stays, nothing else is claimed
        const Asc r(H("2B 11"));
        REQUIRE(r.c.has_value());
        CHECK_FALSE(r.c->complete);
        CHECK(r.c->audio_object_type == 5);
        CHECK(has(r.issues, "SBR / PS signalling"));
    }
}

TEST_CASE("asc: backward compatible SBR (0x2B7) and PS (0x548)", "[mp4]") {
    {
        const Asc r = asc_bits("00010 0110 0010 000 01010110111 00101 1 0011");
        const auto& c = r.v();
        CHECK(c.signalling == Mp4AscSignalling::Backward);
        CHECK(c.outer_audio_object_type == 2);
        CHECK(c.audio_object_type == 2);
        CHECK(c.extension_audio_object_type == 5);
        CHECK(c.sbr);
        CHECK_FALSE(c.ps);
        CHECK(c.core_sample_rate == 24000);
        CHECK(c.extension_sample_rate == 48000);
        CHECK(c.output_sample_rate == 48000);
        CHECK(c.output_channels == 2);
        CHECK(c.profile() == 5);
        CHECK(c.complete);
        CHECK(r.issues.empty());
    }
    {   // + PS: 0x548 and the flag
        const Asc r = asc_bits("00010 0110 0001 000 01010110111 00101 1 0011 10101001000 1");
        const auto& c = r.v();
        CHECK(c.sbr);
        CHECK(c.ps);
        CHECK(c.channels == 1);
        CHECK(c.output_channels == 2);
        CHECK(c.profile() == 29);
    }
    {   // the PS flag 0
        const Asc r = asc_bits("00010 0110 0001 000 01010110111 00101 1 0011 10101001000 0");
        CHECK_FALSE(r.v().ps);
        CHECK(r.v().sbr);
        CHECK(r.v().output_channels == 1);
    }
    {   // another 11 bits where 0x548 would be, or fewer than 12 bits left: no PS
        const Asc other = asc_bits("00010 0110 0001 000 01010110111 00101 1 0011 11111111111 1");
        CHECK_FALSE(other.v().ps);
        const Asc none = asc_bits("00010 0110 0001 000 01010110111 00101 1 0011");
        CHECK_FALSE(none.v().ps);
    }
    {   // signalled but sbrPresentFlag 0: the extension type stays, no SBR
        const Asc r = asc_bits("00010 0110 0010 000 01010110111 00101 0");
        CHECK(r.v().signalling == Mp4AscSignalling::Backward);
        CHECK(r.v().extension_audio_object_type == 5);
        CHECK_FALSE(r.v().sbr);
        CHECK(r.v().output_sample_rate == 24000);
        CHECK(r.v().profile() == 2);
    }
    {   // extension object type 22: sbrPresentFlag, rate, extensionChannelConfiguration
        const Asc r = asc_bits("00010 0110 0010 000 01010110111 10110 1 0011 0010");
        CHECK(r.v().signalling == Mp4AscSignalling::Backward);
        CHECK(r.v().extension_audio_object_type == 22);
        CHECK(r.v().sbr);
        CHECK(r.v().extension_sample_rate == 48000);
        CHECK(r.v().extension_channel_configuration == 2);
        CHECK(r.v().profile() == 2);
    }
    {   // an explicit extension rate in the backward form
        const Asc r = asc_bits("00010 0110 0010 000 01010110111 00101 1 1111 000000001100001101010000");
        CHECK(r.v().extension_sample_rate == 50000);
    }
    {   // a reserved extension index in the backward form
        const Asc r = asc_bits("00010 0110 0010 000 01010110111 00101 1 1101");
        CHECK(r.v().sbr);
        CHECK(r.v().extension_sample_rate == 0);
        CHECK(has(r.issues, "extension sampling frequency index 13 is reserved"));
    }
    {   // truncated behind the extension object type
        const Asc r = asc_bits("00010 0110 0010 000 01010110111 00101");
        CHECK(r.v().signalling == Mp4AscSignalling::Backward);
        CHECK_FALSE(r.v().complete);
        CHECK(has(r.issues, "backward compatible"));
    }
    {   // not a sync word, or another extension object type, or fewer than 16 bits left
        const Asc zeros = asc_bits("00010 0110 0010 000 0000000000000000");
        CHECK(zeros.v().signalling == Mp4AscSignalling::None);
        CHECK_FALSE(zeros.v().sbr);
        const Asc other = asc_bits("00010 0110 0010 000 01010110111 00010 1 0011");
        CHECK(other.v().signalling == Mp4AscSignalling::None);
        CHECK_FALSE(other.v().sbr);
        const Asc short_tail = asc_bits("00010 0110 0010 000 01010110");   // 8 bits left: below the 16 the probe needs
        CHECK(short_tail.v().signalling == Mp4AscSignalling::None);
    }
    {   // an object type without a parsed specific config is not probed
        const Asc r = asc_bits("11111 000100 0100 0010 01010110111 00101 1 0011");
        CHECK(r.v().signalling == Mp4AscSignalling::None);
    }
}

TEST_CASE("asc: program_config_element for channel configuration 0", "[mp4]") {
    {   // 5.1: front SCE + CPE, back CPE, one LFE; comment "hi"
        const Asc r = asc_bits(
            "00010 0100 0000 000 "
            "0001 01 0100 0010 0000 0001 01 000 0000 0 0 0 "
            "0 0000 1 0000 1 0001 0000 000 "
            "00000010 01101000 01101001");
        const auto& c = r.v();
        CHECK(c.channel_configuration == 0);
        REQUIRE(c.pce.has_value());
        CHECK(c.pce->instance_tag == 1);
        CHECK(c.pce->object_type == 1);
        CHECK(c.pce->sampling_frequency_index == 4);
        REQUIRE(c.pce->front.size() == 2);
        CHECK_FALSE(c.pce->front[0].cpe);
        CHECK(c.pce->front[1].cpe);
        CHECK(c.pce->side.empty());
        REQUIRE(c.pce->back.size() == 1);
        CHECK(c.pce->back[0].cpe);
        CHECK(c.pce->back[0].tag == 1);
        REQUIRE(c.pce->lfe.size() == 1);
        CHECK(c.pce->comment == "hi");
        CHECK(c.pce->channels == 6);
        CHECK(c.channels == 6);
        CHECK(c.output_channels == 6);
        CHECK(c.complete);
        CHECK(r.issues.empty());
    }
    {   // the mixdown fields; one front channel
        const Asc r = asc_bits(
            "00010 0100 0000 000 "
            "0000 00 0100 0001 0000 0000 00 000 0000 "
            "1 0101 1 0110 1 10 1 "
            "0 0000 000000 00000000");
        REQUIRE(r.v().pce.has_value());
        CHECK(r.v().pce->mono_mixdown == 5);
        CHECK(r.v().pce->stereo_mixdown == 6);
        CHECK(r.v().pce->matrix_mixdown == 2);
        CHECK(r.v().pce->pseudo_surround);
        CHECK(r.v().channels == 1);
        CHECK(r.v().pce->comment.empty());
    }
    {   // associated data and coupling elements are not channels
        const Asc r = asc_bits(
            "00010 0100 0000 000 "
            "0000 00 0100 0001 0001 0000 00 001 0001 000 "
            "0 0000 1 0001 0111 1 0010 000 00000000");
        REQUIRE(r.v().pce.has_value());
        REQUIRE(r.v().pce->side.size() == 1);
        REQUIRE(r.v().pce->assoc_data.size() == 1);
        CHECK(r.v().pce->assoc_data[0] == 7);
        REQUIRE(r.v().pce->coupling.size() == 1);
        CHECK(r.v().pce->coupling[0].cpe);
        CHECK(r.v().pce->coupling[0].tag == 2);
        CHECK(r.v().channels == 3);
    }
    {   // no channels at all
        const Asc r = asc_bits("00010 0100 0000 000 0000 00 0100 0000 0000 0000 00 000 0000 000 000000 00000000");
        CHECK(r.v().channels == 0);
        CHECK(has(r.issues, "describes no channels"));
    }
    {   // a comment longer than the bytes that are left
        const Asc r = asc_bits(
            "00010 0100 0000 000 "
            "0001 01 0100 0010 0000 0001 01 000 0000 0 0 0 "
            "0 0000 1 0000 1 0001 0000 000 "
            "00000100 01101000 01101001");
        CHECK(r.v().channels == 0);
        CHECK_FALSE(r.v().complete);
        CHECK(has(r.issues, "inside the GASpecificConfig"));
    }
    {   // the program_config_element cut off in the element lists
        const Asc r(H("12 00 04 01"));
        CHECK(r.v().channels == 0);
        CHECK_FALSE(r.v().complete);
    }
    {   // configuration 0 for an object type whose specific config is not read: reported, 0 channels
        const Asc r = asc_bits("11111 000100 0100 0000");
        CHECK(r.v().channels == 0);
        CHECK(has(r.issues, "program_config_element", Severity::Info));
    }
}

TEST_CASE("asc: truncated inputs", "[mp4]") {
    CHECK_FALSE(Asc(Bytes{}).c.has_value());
    CHECK_FALSE(Asc(H("12")).c.has_value());
    {
        const Asc r(H("12"));
        CHECK(has(r.issues, "before the channel configuration"));
    }
    {   // the layerNr of AAC scalable is missing
        const Asc r = asc_bits("00110 0100 0010 000");
        REQUIRE(r.c.has_value());
        CHECK_FALSE(r.c->complete);
        CHECK(r.c->frame_length == 0);
        CHECK(has(r.issues, "inside the GASpecificConfig"));
    }
    {   // every prefix of a valid hierarchical config: nothing crashes, the header needs 13 bits
        const Bytes full = B("00101 0110 0010 0011 00010 000");
        for (size_t n = 0; n <= full.size(); ++n) {
            Mp4Issues issues;
            const auto c = ag4::parse_audio_specific_config(std::span<const std::byte>(full.data(), n), 0, "asc", issues);
            if (n < 2) CHECK_FALSE(c.has_value());
        }
    }
}

TEST_CASE("asc: the builder's configurations (checked against FFmpeg and mutagen in the selftest) parse to what was put in", "[mp4]") {
    struct Case {
        mb::Asc cfg;
        unsigned aot;
        bool sbr, ps;
        uint32_t core, out;
        unsigned channels, out_channels;
        Mp4AscSignalling sig;
    };
    std::vector<Case> cases;
    {
        mb::Asc a;
        cases.push_back({a, 2, false, false, 44100, 44100, 2, 2, Mp4AscSignalling::None});
    }
    {
        mb::Asc a;
        a.rate = 37800;
        a.channel_config = 1;
        a.force_explicit_rate = true;
        cases.push_back({a, 2, false, false, 37800, 37800, 1, 1, Mp4AscSignalling::None});
    }
    {
        mb::Asc a;
        a.rate = 24000;
        a.signalling = mb::AscSignalling::Hierarchical;
        a.sbr = true;
        a.ext_rate = 48000;
        cases.push_back({a, 2, true, false, 24000, 48000, 2, 2, Mp4AscSignalling::Hierarchical});
    }
    {
        mb::Asc a;
        a.rate = 24000;
        a.channel_config = 1;
        a.signalling = mb::AscSignalling::Hierarchical;
        a.sbr = true;
        a.ps = true;
        a.ext_rate = 48000;
        cases.push_back({a, 2, true, true, 24000, 48000, 1, 2, Mp4AscSignalling::Hierarchical});
    }
    {
        mb::Asc a;
        a.rate = 22050;
        a.signalling = mb::AscSignalling::Backward;
        a.sbr = true;
        a.ext_rate = 44100;
        cases.push_back({a, 2, true, false, 22050, 44100, 2, 2, Mp4AscSignalling::Backward});
    }
    {
        mb::Asc a;
        a.rate = 22050;
        a.channel_config = 1;
        a.signalling = mb::AscSignalling::Backward;
        a.sbr = true;
        a.ps = true;
        a.ext_rate = 44100;
        cases.push_back({a, 2, true, true, 22050, 44100, 1, 2, Mp4AscSignalling::Backward});
    }
    {
        mb::Asc a;
        a.channel_config = 6;
        cases.push_back({a, 2, false, false, 44100, 44100, 6, 6, Mp4AscSignalling::None});
    }
    {
        mb::Asc a;
        a.channel_config = 0;
        mb::Pce p;
        p.front = {{false, 0}, {true, 1}};
        p.back = {{true, 0}};
        p.lfe = {0};
        p.comment = "comment";
        a.pce = p;
        cases.push_back({a, 2, false, false, 44100, 44100, 6, 6, Mp4AscSignalling::None});
    }
    for (const Case& c : cases) {
        const Asc r(mb::asc(c.cfg));
        INFO(mb::hex_of(mb::asc(c.cfg)));
        const auto& v = r.v();
        CHECK(v.audio_object_type == c.aot);
        CHECK(v.sbr == c.sbr);
        CHECK(v.ps == c.ps);
        CHECK(v.core_sample_rate == c.core);
        CHECK(v.output_sample_rate == c.out);
        CHECK(v.channels == c.channels);
        CHECK(v.output_channels == c.out_channels);
        CHECK(v.signalling == c.sig);
        CHECK(v.complete);
        CHECK(r.issues.empty());
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// AC-3 and E-AC-3
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {
struct Dac3R {
    Mp4Issues issues;
    std::optional<ag4::Mp4Ac3> a;
    explicit Dac3R(const Bytes& b) { a = ag4::parse_dac3(sp(b), 7, "dac3", issues); }
};
struct Dec3R {
    Mp4Issues issues;
    std::optional<ag4::Mp4Eac3> e;
    explicit Dec3R(const Bytes& b) { e = ag4::parse_dec3(sp(b), 7, "dec3", issues); }
};
}  // namespace

TEST_CASE("dac3: 48 kHz 3/2 + LFE at 448 kbit/s, bit by bit", "[mp4]") {
    // fscod 00, bsid 01000, bsmod 000, acmod 111, lfeon 1, bit_rate_code 01111 (448), reserved 00000
    const Bytes b = B("00 01000 000 111 1 01111 00000");
    REQUIRE(b == H("10 3D E0"));
    const Dac3R r(b);
    REQUIRE(r.a.has_value());
    CHECK(r.a->fscod == 0);
    CHECK(r.a->bsid == 8);
    CHECK(r.a->bsmod == 0);
    CHECK(r.a->acmod == 7);
    CHECK(r.a->lfeon);
    CHECK(r.a->bit_rate_code == 15);
    CHECK(r.a->sample_rate == 48000);
    CHECK(r.a->channels == 6);
    CHECK(r.a->bit_rate == 448000);
    CHECK(r.issues.empty());
}

TEST_CASE("dac3: the tables of ETSI TS 102 366 (rates, acmod channels, bit rates) and the reserved values", "[mp4]") {
    auto make = [](unsigned fscod, unsigned acmod, unsigned lfe, unsigned code) {
        std::string s;
        auto put = [&](unsigned v, int n) {
            for (int b = n - 1; b >= 0; --b) s += ((v >> b) & 1) ? '1' : '0';
        };
        put(fscod, 2);
        put(8, 5);
        put(0, 3);
        put(acmod, 3);
        put(lfe, 1);
        put(code, 5);
        put(0, 5);
        return B(s);
    };
    const uint32_t rates[3] = {48000, 44100, 32000};
    for (unsigned f = 0; f < 3; ++f) CHECK(Dac3R(make(f, 2, 0, 4)).a->sample_rate == rates[f]);
    {
        const Dac3R r(make(3, 2, 0, 4));
        REQUIRE(r.a.has_value());
        CHECK(r.a->sample_rate == 0);
        CHECK(has(r.issues, "fscod 3 is reserved"));
    }
    const unsigned channels[8] = {2, 1, 2, 3, 3, 4, 4, 5};   // 1+1, 1/0, 2/0, 3/0, 2/1, 3/1, 2/2, 3/2
    for (unsigned a = 0; a < 8; ++a) {
        CHECK(Dac3R(make(0, a, 0, 4)).a->channels == channels[a]);
        CHECK(Dac3R(make(0, a, 1, 4)).a->channels == channels[a] + 1);
    }
    const uint32_t kbps[19] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640};
    for (unsigned c = 0; c < 19; ++c) {
        const Dac3R r(make(0, 7, 1, c));
        CHECK(r.a->bit_rate == kbps[c] * 1000);
        CHECK(r.issues.empty());
    }
    for (unsigned c = 19; c < 32; ++c) {
        const Dac3R r(make(0, 7, 1, c));
        CHECK(r.a->bit_rate == 0);
        CHECK(has(r.issues, "above 18"));
    }
}

TEST_CASE("dac3: too short a box, extra bytes ignored", "[mp4]") {
    CHECK_FALSE(Dac3R(Bytes{}).a.has_value());
    const Dac3R r(H("10 3D"));
    CHECK_FALSE(r.a.has_value());
    CHECK(has(r.issues, "3 are needed"));
    const Dac3R more(H("10 3D C0 FF FF"));
    REQUIRE(more.a.has_value());
    CHECK(more.a->channels == 6);
}

TEST_CASE("dec3: one independent substream 5.1 at 768 kbit/s, bit by bit", "[mp4]") {
    // data_rate 768 (13 bits), num_ind_sub 0 (3 bits); fscod 00, bsid 10000, reserved 0, asvc 0, bsmod 000, acmod 111, lfeon 1, reserved 000, num_dep_sub 0000, reserved 0
    const Bytes b = B("0001100000000 000 00 10000 0 0 000 111 1 000 0000 0");
    const Dec3R r(b);
    REQUIRE(r.e.has_value());
    CHECK(r.e->data_rate == 768);
    CHECK(r.e->bit_rate == 768000);
    CHECK(r.e->declared_substreams == 1);
    REQUIRE(r.e->substreams.size() == 1);
    const auto& s = r.e->substreams[0];
    CHECK(s.fscod == 0);
    CHECK(s.bsid == 16);
    CHECK_FALSE(s.asvc);
    CHECK(s.bsmod == 0);
    CHECK(s.acmod == 7);
    CHECK(s.lfeon);
    CHECK(s.num_dep_sub == 0);
    CHECK(s.channels == 6);
    CHECK(r.e->sample_rate == 48000);
    CHECK(r.e->channels == 6);
    CHECK(r.issues.empty());
}

TEST_CASE("dec3: dependent substreams add channels by chan_loc; several independent substreams; the flags", "[mp4]") {
    auto sub = [](unsigned fscod, unsigned asvc, unsigned acmod, unsigned lfe, unsigned dep, unsigned chan_loc) {
        std::string s;
        auto put = [&](unsigned v, int n) {
            for (int b = n - 1; b >= 0; --b) s += ((v >> b) & 1) ? '1' : '0';
        };
        put(fscod, 2);
        put(16, 5);
        put(0, 1);
        put(asvc, 1);
        put(0, 3);
        put(acmod, 3);
        put(lfe, 1);
        put(0, 3);
        put(dep, 4);
        if (dep > 0) put(chan_loc, 9);
        else put(0, 1);
        return s;
    };
    // bit n of chan_loc: Lc/Rc 2, Lrs/Rrs 2, Cs 1, Ts 1, Lsd/Rsd 2, Lw/Rw 2, Lvh/Rvh 2, Cvh 1, LFE2 1
    const unsigned weights[9] = {2, 2, 1, 1, 2, 2, 2, 1, 1};
    for (unsigned bit = 0; bit < 9; ++bit) {
        const Dec3R r(B("0000001100100 000 " + sub(0, 0, 7, 1, 1, 1u << bit)));
        REQUIRE(r.e.has_value());
        INFO(bit);
        REQUIRE(!r.e->substreams.empty());
        CHECK(r.e->substreams[0].chan_loc == (1u << bit));
        CHECK(r.e->channels == 6 + weights[bit]);
    }
    {
        const Dec3R r(B("0000001100100 000 " + sub(0, 0, 7, 1, 2, 0x1FF)));
        REQUIRE(r.e.has_value());
        CHECK(r.e->channels == 6 + 14);
        REQUIRE(!r.e->substreams.empty());
        CHECK(r.e->substreams[0].num_dep_sub == 2);
    }
    {   // two independent substreams (num_ind_sub 1): the second is an associated service at 44.1 kHz; the main program is substream 0
        const Dec3R r(B("0000010000000 001 " + sub(0, 0, 2, 0, 0, 0) + sub(1, 1, 1, 0, 0, 0)));
        REQUIRE(r.e.has_value());
        CHECK(r.e->declared_substreams == 2);
        REQUIRE(r.e->substreams.size() == 2);
        REQUIRE(r.e->substreams.size() > 1);
        CHECK(r.e->substreams[1].fscod == 1);
        CHECK(r.e->substreams[1].asvc);
        CHECK(r.e->substreams[1].channels == 1);
        CHECK(r.e->channels == 2);
        CHECK(r.e->sample_rate == 48000);
        CHECK(r.issues.empty());
    }
    {   // the three rates; fscod 3 = reduced rates from the bitstream
        const uint32_t rates[3] = {48000, 44100, 32000};
        for (unsigned f = 0; f < 3; ++f) CHECK(Dec3R(B("0000001100100 000 " + sub(f, 0, 2, 0, 0, 0))).e->sample_rate == rates[f]);
        const Dec3R r(B("0000001100100 000 " + sub(3, 0, 2, 0, 0, 0)));
        REQUIRE(r.e.has_value());
        CHECK(r.e->sample_rate == 0);
        CHECK(has(r.issues, "reduced sample rate", Severity::Info));
    }
    {   // the maximum data rate
        const Dec3R r(B("1111111111111 000 " + sub(0, 0, 2, 0, 0, 0)));
        CHECK(r.e->data_rate == 8191);
    }
}

TEST_CASE("dec3: cut-off boxes", "[mp4]") {
    CHECK_FALSE(Dec3R(H("30")).e.has_value());
    {   // declares two independent substreams, one fits
        const Dec3R r(B("0000001100100 001 00 10000 0 0 000 111 1 000 0000 0"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->substreams.size() == 1);
        CHECK(has(r.issues, "declares 2 independent substreams, 1 fit"));
    }
    {   // a dependent substream whose 9 bits are cut: the substream is dropped
        const Dec3R r(B("0000001100100 000 00 10000 0 0 000 111 1 000 0001 0"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->substreams.empty());
        CHECK(r.e->channels == 0);
        CHECK(has(r.issues, "declares 1 independent substreams, 0 fit"));
    }
    {   // only the header, no substream
        const Dec3R r(H("30 00"));
        REQUIRE(r.e.has_value());
        CHECK(r.e->substreams.empty());
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Opus
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {
struct DopsR {
    Mp4Issues issues;
    std::optional<ag4::Mp4Opus> o;
    explicit DopsR(const Bytes& b) { o = ag4::parse_dops(sp(b), 7, "dOps", issues); }
};
}  // namespace

TEST_CASE("dOps: family 0 stereo, every field big endian", "[mp4]") {
    // Version 0, OutputChannelCount 2, PreSkip 312 (0x0138), InputSampleRate 48000 (0x0000BB80), OutputGain 0, ChannelMappingFamily 0
    const DopsR r(H("00 02 01 38 00 00 BB 80 00 00 00"));
    REQUIRE(r.o.has_value());
    CHECK(r.o->version == 0);
    CHECK(r.o->output_channel_count == 2);
    CHECK(r.o->pre_skip == 312);
    CHECK(r.o->input_sample_rate == 48000);
    CHECK(r.o->output_gain == 0);
    CHECK(r.o->channel_mapping_family == 0);
    CHECK(r.o->channel_mapping.empty());
    CHECK(r.issues.empty());
}

TEST_CASE("dOps: family 1 with the stream counts and the channel mapping, a negative gain", "[mp4]") {
    // 6 channels: 4 streams, 2 coupled, mapping 0 4 1 2 3 5 (the Vorbis 5.1 order of RFC 7845), gain 0xFF00 = -256 (-1 dB in Q7.8), input rate 44100
    const DopsR r(H("00 06 00 50 00 00 AC 44 FF 00 01 04 02 00 04 01 02 03 05"));
    REQUIRE(r.o.has_value());
    CHECK(r.o->output_channel_count == 6);
    CHECK(r.o->pre_skip == 80);
    CHECK(r.o->input_sample_rate == 44100);
    CHECK(r.o->output_gain == -256);
    CHECK(r.o->channel_mapping_family == 1);
    CHECK(r.o->stream_count == 4);
    CHECK(r.o->coupled_count == 2);
    CHECK(r.o->channel_mapping == std::vector<uint8_t>({0, 4, 1, 2, 3, 5}));
    CHECK(r.issues.empty());
}

TEST_CASE("dOps: unknown version, short boxes, a cut-off mapping, impossible channel counts", "[mp4]") {
    {
        const DopsR r(H("01 02 01 38 00 00 BB 80 00 00 00"));
        CHECK_FALSE(r.o.has_value());
        CHECK(has(r.issues, "version 1"));
    }
    CHECK_FALSE(DopsR(Bytes{}).o.has_value());
    {
        const DopsR r(H("00 02 01 38 00 00 BB 80 00 00"));
        CHECK_FALSE(r.o.has_value());
        CHECK(has(r.issues, "11 are needed"));
    }
    {   // family 1 without the two counts
        const DopsR r(H("00 06 01 38 00 00 BB 80 00 00 01"));
        REQUIRE(r.o.has_value());
        CHECK(r.o->channel_mapping.empty());
        CHECK(has(r.issues, "cut off"));
    }
    {   // family 1, 6 channels, 3 mapping entries
        const DopsR r(H("00 06 01 38 00 00 BB 80 00 00 01 04 02 00 04 01"));
        REQUIRE(r.o.has_value());
        CHECK(r.o->channel_mapping.size() == 3);
        CHECK(has(r.issues, "3 of 6 entries"));
    }
    {
        const DopsR r(H("00 03 01 38 00 00 BB 80 00 00 00"));
        REQUIRE(r.o.has_value());
        CHECK(has(r.issues, "family 0 allows 1 or 2 channels"));
    }
    {
        const DopsR r(H("00 00 01 38 00 00 BB 80 00 00 00"));
        CHECK(has(r.issues, "OutputChannelCount is 0"));
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// FLAC
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {
// STREAMINFO of RFC 9639 8.2 by hand: blocks 4096 / 4096, frames 0 / 0, 44100 Hz (20 bits 0x0AC44), 2 channels (001), 16 bits (01111), 441000 samples
// (36 bits 0x00006BAA8), MD5 00 01 .. 0F.
const char* kStreamInfoHand = "10 00 10 00 00 00 00 00 00 00  0A C4 42 F0 00 06 BA A8  00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F";
struct DflaR {
    Mp4Issues issues;
    std::optional<ag4::Mp4FlacConfig> c;
    explicit DflaR(const Bytes& b) { c = ag4::parse_dfla(sp(b), 7, "dfLa", issues); }
};
}  // namespace

TEST_CASE("dfLa: the STREAMINFO block through the FLAC reader's parser", "[mp4]") {
    const DflaR r(mb::cat({H("00 00 00 00  80 00 00 22"), H(kStreamInfoHand)}));
    REQUIRE(r.c.has_value());
    CHECK(r.c->stream_info.sample_rate == 44100);
    CHECK(r.c->stream_info.channels == 2);
    CHECK(r.c->stream_info.bits == 16);
    CHECK(r.c->stream_info.min_block == 4096);
    CHECK(r.c->stream_info.max_block == 4096);
    CHECK(r.c->total_samples == 441000);
    CHECK(r.c->stream_info.md5[15] == std::byte{0x0F});
    CHECK(r.issues.empty());
}

TEST_CASE("dfLa: further blocks are ignored; the first block must be a complete STREAMINFO", "[mp4]") {
    {   // STREAMINFO (not last) + a VORBIS_COMMENT block
        const DflaR r(mb::cat({H("00 00 00 00  00 00 00 22"), H(kStreamInfoHand), H("84 00 00 08  00 00 00 00 00 00 00 00")}));
        REQUIRE(r.c.has_value());
        CHECK(r.c->stream_info.sample_rate == 44100);
        CHECK(r.issues.empty());
    }
    {   // a 96 kHz 24 bit 5.1 stream: the entry could only hold 48000 / 16 (digest 4.6)
        mb::Bytes si = H(kStreamInfoHand);
        // 96000 = 0x17700; 6 channels = 101; 24 bits = 10111; samples 0
        const Bytes packed = B("00010111011100000000 101 10111 000000000000000000000000000000000000");
        std::copy(packed.begin(), packed.end(), si.begin() + 10);
        const DflaR r(mb::cat({H("00 00 00 00  80 00 00 22"), si}));
        REQUIRE(r.c.has_value());
        CHECK(r.c->stream_info.sample_rate == 96000);
        CHECK(r.c->stream_info.channels == 6);
        CHECK(r.c->stream_info.bits == 24);
        CHECK(r.c->total_samples == 0);
    }
    {   // the first block is a PADDING block
        const DflaR r(mb::cat({H("00 00 00 00  81 00 00 22"), H(kStreamInfoHand)}));
        CHECK_FALSE(r.c.has_value());
        CHECK(has(r.issues, "not STREAMINFO"));
    }
    {   // unknown version
        const DflaR r(mb::cat({H("01 00 00 00  80 00 00 22"), H(kStreamInfoHand)}));
        CHECK_FALSE(r.c.has_value());
        CHECK(has(r.issues, "version 1"));
    }
    {   // a STREAMINFO that states 35 bytes
        const DflaR r(mb::cat({H("00 00 00 00  80 00 00 23"), H(kStreamInfoHand), H("00")}));
        REQUIRE(r.c.has_value());
        CHECK(has(r.issues, "35 bytes, 34 are defined"));
    }
    {   // cut off: 20 of 34 bytes
        const DflaR r(mb::cat({H("00 00 00 00  80 00 00 22"), head(H(kStreamInfoHand), 20)}));
        CHECK_FALSE(r.c.has_value());
        CHECK(has(r.issues, "cut off"));
    }
    CHECK_FALSE(DflaR(Bytes{}).c.has_value());
    CHECK_FALSE(DflaR(H("00 00 00 00")).c.has_value());
}

TEST_CASE("dfLa: the values outside the RFC's rules are forwarded from the STREAMINFO parser", "[mp4]") {
    mb::Bytes si = H(kStreamInfoHand);
    si[1] = std::byte{0x08};   // minimum block size 8 (< 16): 0x0008? the bytes 0..1 are the minimum
    si[0] = std::byte{0x00};
    const DflaR r(mb::cat({H("00 00 00 00  80 00 00 22"), si}));
    REQUIRE(r.c.has_value());
    CHECK(has(r.issues, "a block size below 16"));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// ALAC
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {
// Apple's magic cookie by hand: frameLength 4096, compatibleVersion 0, bitDepth 16, pb 40, mb 10, kb 14, numChannels 2, maxRun 255,
// maxFrameBytes 0x1A2B, avgBitRate 320000, sampleRate 44100; with the version and flags of the box in front.
const char* kAlacHand = "00 00 00 00  00 00 10 00  00 10 28 0A 0E 02 00 FF  00 00 1A 2B  00 04 E2 00  00 00 AC 44";
const char* kAlacLayoutStereo = "00 00 00 18  63 68 61 6E  00 00 00 00  00 65 00 02  00 00 00 00  00 00 00 00";   // size 24, 'chan', versionFlags, tag, 2 reserved
struct AlacR {
    Mp4Issues issues;
    std::optional<ag4::Mp4AlacConfig> a;
    AlacR(const Bytes& b, std::optional<ag4::Mp4ChannelLayout> chan = std::nullopt) { a = ag4::parse_alac(sp(b), chan, 7, "alac", issues); }
};
}  // namespace

TEST_CASE("alac: every field of the cookie", "[mp4]") {
    const AlacR r(H(kAlacHand));
    REQUIRE(r.a.has_value());
    CHECK(r.a->frame_length == 4096);
    CHECK(r.a->compatible_version == 0);
    CHECK(r.a->bit_depth == 16);
    CHECK(r.a->pb == 40);
    CHECK(r.a->mb == 10);
    CHECK(r.a->kb == 14);
    CHECK(r.a->channels == 2);
    CHECK(r.a->max_run == 255);
    CHECK(r.a->max_frame_bytes == 0x1A2B);
    CHECK(r.a->avg_bit_rate == 320000);
    CHECK(r.a->sample_rate == 44100);
    CHECK(r.a->layout_source == ag4::Mp4AlacLayoutSource::None);
    CHECK(r.a->layout_tag == 0);
    CHECK(r.issues.empty());
}

TEST_CASE("alac: the channel layout info behind the cookie, and the chan box of the wave form", "[mp4]") {
    {
        const AlacR r(mb::cat({H(kAlacHand), H(kAlacLayoutStereo)}));
        REQUIRE(r.a.has_value());
        CHECK(r.a->layout_source == ag4::Mp4AlacLayoutSource::InCookie);
        CHECK(r.a->layout_tag == 0x00650002);
        CHECK(r.issues.empty());
    }
    {   // the wave form: no layout info in the cookie, the 'chan' box of the entry
        const AlacR r(H(kAlacHand), ag4::Mp4ChannelLayout{0x00650002, 0, 0});
        REQUIRE(r.a.has_value());
        CHECK(r.a->layout_source == ag4::Mp4AlacLayoutSource::ChanBox);
        CHECK(r.a->layout_tag == 0x00650002);
        CHECK(r.issues.empty());
    }
    {   // both: the cookie wins, a difference is reported
        const AlacR r(mb::cat({H(kAlacHand), H(kAlacLayoutStereo)}), ag4::Mp4ChannelLayout{0x00640001, 0, 0});
        CHECK(r.a->layout_tag == 0x00650002);
        CHECK(has(r.issues, "differs from the 'chan' box"));
    }
    {   // the same in both: quiet
        const AlacR r(mb::cat({H(kAlacHand), H(kAlacLayoutStereo)}), ag4::Mp4ChannelLayout{0x00650002, 0, 0});
        CHECK(r.issues.empty());
    }
}

TEST_CASE("alac: the eight layout tags of the cookie description and their channel counts", "[mp4]") {
    // Mono (100 << 16) | 1, Stereo (101 << 16) | 2, MPEG_3_0_B (113 << 16) | 3, MPEG_4_0_B (116 << 16) | 4, MPEG_5_0_D (120 << 16) | 5,
    // MPEG_5_1_D (124 << 16) | 6, AAC_6_1 (142 << 16) | 7, MPEG_7_1_B (127 << 16) | 8
    const uint32_t tags[8] = {(100u << 16) | 1, (101u << 16) | 2, (113u << 16) | 3, (116u << 16) | 4, (120u << 16) | 5, (124u << 16) | 6, (142u << 16) | 7, (127u << 16) | 8};
    for (unsigned i = 0; i < 8; ++i) {
        Bytes cookie = H(kAlacHand);
        cookie[4 + 9] = static_cast<std::byte>(i + 1);   // numChannels
        const AlacR ok(cookie, ag4::Mp4ChannelLayout{tags[i], 0, 0});
        INFO(i);
        CHECK(ok.a->layout_tag == tags[i]);
        CHECK(ok.issues.empty());
        cookie[4 + 9] = static_cast<std::byte>(i == 0 ? 2 : 1);   // a different channel count
        const AlacR bad(cookie, ag4::Mp4ChannelLayout{tags[i], 0, 0});
        CHECK(has(bad.issues, "channels, numChannels is"));
    }
    {   // a tag that is not one of the eight: Info
        const AlacR r(H(kAlacHand), ag4::Mp4ChannelLayout{0x00930002, 0, 0});
        CHECK(has(r.issues, "not one of the eight", Severity::Info));
    }
}

TEST_CASE("alac: unknown versions, short boxes, and suspicious values", "[mp4]") {
    {
        Bytes b = H(kAlacHand);
        b[0] = std::byte{1};
        const AlacR r(b);
        CHECK_FALSE(r.a.has_value());
        CHECK(has(r.issues, "version 1"));
    }
    {
        Bytes b = H(kAlacHand);
        b[4 + 4] = std::byte{1};   // compatibleVersion
        const AlacR r(b);
        CHECK_FALSE(r.a.has_value());
        CHECK(has(r.issues, "compatibleVersion is 1"));
    }
    CHECK_FALSE(AlacR(Bytes{}).a.has_value());
    {
        Bytes b = H(kAlacHand);
        b.resize(27);
        const AlacR r(b);
        CHECK_FALSE(r.a.has_value());
        CHECK(has(r.issues, "28 are needed"));
    }
    {   // frameLength 0, bitDepth 40, numChannels 0, sampleRate 0
        Bytes b = H(kAlacHand);
        for (size_t i = 4; i < 8; ++i) b[i] = std::byte{0};
        b[4 + 5] = std::byte{40};
        b[4 + 9] = std::byte{0};
        for (size_t i = 24; i < 28; ++i) b[i] = std::byte{0};
        const AlacR r(b);
        REQUIRE(r.a.has_value());
        CHECK(has(r.issues, "frameLength is 0"));
        CHECK(has(r.issues, "bitDepth 40 is above 32"));
        CHECK(has(r.issues, "numChannels is 0"));
        CHECK(has(r.issues, "sampleRate is 0"));
    }
    {   // a layout info cut off after 10 bytes
        const AlacR r(mb::cat({H(kAlacHand), head(H(kAlacLayoutStereo), 10)}));
        REQUIRE(r.a.has_value());
        CHECK(r.a->layout_source == ag4::Mp4AlacLayoutSource::None);
        CHECK(has(r.issues, "10 bytes, 24 are needed"));
    }
    {   // a layout info of the wrong size
        Bytes layout = H(kAlacLayoutStereo);
        layout[3] = std::byte{20};
        const AlacR r(mb::cat({H(kAlacHand), layout}));
        CHECK(has(r.issues, "states 20 bytes, 24 are defined"));
    }
    {   // bytes that are not a layout info
        const AlacR r(mb::cat({H(kAlacHand), H("01 02 03")}));
        REQUIRE(r.a.has_value());
        CHECK(has(r.issues, "3 bytes behind the cookie", Severity::Info));
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// MPEG audio
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mpeg audio: the first frame header of the sample", "[mp4]") {
    struct Row {
        const char* hdr;
        ag4::mpeg::Version version;
        ag4::mpeg::Layer layer;
        uint32_t rate, channels, bitrate, samples;
    };
    // FF FB 90 64: MPEG-1 Layer III, 128 kbit/s, 44100 Hz, joint stereo; FF FB 90 C4 the same mono; FF F3 80 C4 MPEG-2 Layer III 64 kbit/s 22050 mono;
    // FF FF 10 00 MPEG-1 Layer I 32 kbit/s stereo; FF FD 80 00 MPEG-1 Layer II 128 kbit/s stereo
    const Row rows[] = {{"FF FB 90 64", ag4::mpeg::Version::Mpeg1, ag4::mpeg::Layer::III, 44100, 2, 128000, 1152},
                        {"FF FB 90 C4", ag4::mpeg::Version::Mpeg1, ag4::mpeg::Layer::III, 44100, 1, 128000, 1152},
                        {"FF F3 80 C4", ag4::mpeg::Version::Mpeg2, ag4::mpeg::Layer::III, 22050, 1, 64000, 576},
                        {"FF FF 10 00", ag4::mpeg::Version::Mpeg1, ag4::mpeg::Layer::I, 44100, 2, 32000, 384},
                        {"FF FD 80 00", ag4::mpeg::Version::Mpeg1, ag4::mpeg::Layer::II, 44100, 2, 128000, 1152}};
    for (const Row& row : rows) {
        INFO(row.hdr);
        Mp4Issues issues;
        const Bytes b = H(row.hdr);
        const auto m = ag4::parse_mpeg_audio_sample(sp(b), 0, 9, "s", issues);
        REQUIRE(m.has_value());
        CHECK(m->version == row.version);
        CHECK(m->layer == row.layer);
        CHECK(m->sample_rate == row.rate);
        CHECK(m->channels == row.channels);
        CHECK(m->bit_rate == row.bitrate);
        CHECK(m->samples_per_frame == row.samples);
        CHECK(issues.empty());
    }
}

TEST_CASE("mpeg audio: object type against the frame, invalid and short samples", "[mp4]") {
    {
        Mp4Issues issues;
        const Bytes b = H("FF F3 80 C4");
        CHECK(ag4::parse_mpeg_audio_sample(sp(b), 0x6B, 0, "s", issues).has_value());
        CHECK(has(issues, "0x6B is MPEG-1 audio", Severity::Info));
    }
    {
        Mp4Issues issues;
        const Bytes b = H("FF FB 90 64");
        CHECK(ag4::parse_mpeg_audio_sample(sp(b), 0x69, 0, "s", issues).has_value());
        CHECK(has(issues, "0x69 is MPEG-2 audio", Severity::Info));
        issues.clear();
        CHECK(ag4::parse_mpeg_audio_sample(sp(b), 0x6B, 0, "s", issues).has_value());
        CHECK(issues.empty());
    }
    {
        Mp4Issues issues;
        const Bytes b = H("00 00 00 00");
        CHECK_FALSE(ag4::parse_mpeg_audio_sample(sp(b), 0x6B, 0, "s", issues).has_value());
        CHECK(has(issues, "valid MPEG audio frame header"));
    }
    {
        Mp4Issues issues;
        const Bytes b = H("FF FB 90");
        CHECK_FALSE(ag4::parse_mpeg_audio_sample(sp(b), 0x6B, 0, "s", issues).has_value());
        CHECK(has(issues, "needs 4"));
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The codec of an entry (Decision 3)
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("codec mapping of the sample entries that need no configuration", "[mp4]") {
    struct Row {
        const char* format;
        Codec codec;
    };
    const Row rows[] = {{".mp3", Codec::Mp3},       {"alac", Codec::Alac},   {"fLaC", Codec::Flac},      {"Opus", Codec::Opus},       {"ac-3", Codec::Ac3},
                        {"ec-3", Codec::Eac3},      {"lpcm", Codec::Pcm},    {"twos", Codec::Pcm},       {"sowt", Codec::Pcm},        {"in24", Codec::Pcm},
                        {"in32", Codec::Pcm},       {"raw ", Codec::Pcm},    {"NONE", Codec::Pcm},       {"fl32", Codec::PcmFloat},   {"fl64", Codec::PcmFloat},
                        {"ulaw", Codec::MuLaw},     {"alaw", Codec::ALaw},   {"ima4", Codec::Adpcm},     {"mp4a", Codec::Other},      {"enca", Codec::Other},
                        {"samr", Codec::Other},     {"QDM2", Codec::Other},  {"zzzz", Codec::Other}};
    for (const Row& row : rows) {
        INFO(row.format);
        CHECK(ag4::mp4_codec_for_format(mb::fourcc(row.format)) == row.codec);
    }
    CHECK(ag4::mp4_codec_for_format(0x6D730055) == Codec::Mp3);
    CHECK(ag4::mp4_codec_for_format(mb::fourcc("lpcm"), 0x1) == Codec::PcmFloat);
    CHECK(ag4::mp4_codec_for_format(mb::fourcc("lpcm"), 0x4) == Codec::Pcm);
    CHECK(ag4::mp4_codec_for_format(mb::fourcc("twos"), 0x1) == Codec::Pcm);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// read_codec_config on entries of built files
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

mb::MovieSpec movie_of(std::vector<mb::TrackSpec> tracks, const char* major = "M4A ", std::vector<std::string> compat = {"M4A ", "mp42", "isom"}) {
    mb::MovieSpec m;
    m.ftyp = mb::FtypSpec{major, 0, std::move(compat)};
    m.tracks = std::move(tracks);
    return m;
}

// A built file, walked and read; the codec info of the first entry of the first track.
struct Config {
    Bytes f;
    ag4::MemorySource src;
    ag4::Limits limits;
    ag4::Budget budget;
    ag4::Mp4Walk walk;
    ag4::Mp4Movie movie;
    Mp4Issues issues;
    ag4::Mp4CodecInfo info;

    explicit Config(const mb::MovieSpec& spec, bool pass_first_sample = true) : f(mb::file_of(spec).bytes), src(f), budget(limits) {
        walk = ag4::walk_boxes(src, {0, f.size()}, 0, 0, limits, budget);
        const ag4::Mp4Box* ftyp = ag4::find_box(walk.boxes, mp4_type("ftyp"));
        const bool qt = ftyp != nullptr && ag4::mp4_is_quicktime(src, *ftyp);
        const ag4::Mp4Box* moov = ag4::find_box(walk.boxes, mp4_type("moov"));
        REQUIRE(moov != nullptr);
        movie = ag4::read_mp4_movie(src, *moov, qt, budget);
        REQUIRE(movie.tracks.size() >= 1);
        const ag4::Mp4Track& t = movie.tracks[0];
        REQUIRE(t.entries.size() >= 1);
        std::optional<ag4::ByteRange> first;
        if (pass_first_sample) {
            const ag4::Mp4SampleList list = ag4::locate_samples(src, t.table, budget, 1);
            if (!list.samples.empty()) first = ag4::ByteRange{list.samples[0].offset, list.samples[0].size};
        }
        info = ag4::read_codec_config(src, t.entries[0], "moov/trak/mdia/minf/stbl/stsd/entry", issues, first);
    }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;
};

}  // namespace

TEST_CASE("read_codec_config: AAC-LC from esds and the AudioSpecificConfig", "[mp4]") {
    mb::tracks::Aac a;
    a.avg_bitrate = 123456;
    a.max_bitrate = 130000;
    const Config c(movie_of({mb::tracks::aac(a)}));
    CHECK(c.info.raw_codec_id == mb::fourcc("mp4a"));
    CHECK(c.info.format == mb::fourcc("mp4a"));
    CHECK(c.info.codec == Codec::Aac);
    CHECK(c.info.profile == 2);
    CHECK(c.info.sample_rate == 44100);
    CHECK(c.info.core_sample_rate == 44100);
    CHECK(c.info.channels == 2);
    CHECK(c.info.bits == 0);
    CHECK(c.info.nominal_bit_rate == 123456);
    CHECK(c.info.max_bit_rate == 130000);
    CHECK_FALSE(c.info.wants_first_sample);
    REQUIRE(c.info.esds.has_value());
    CHECK(c.info.esds->object_type == 0x40);
    REQUIRE(c.info.asc.has_value());
    CHECK(c.info.asc->audio_object_type == 2);
    CHECK_FALSE(c.info.encrypted);
    CHECK(c.issues.empty());
}

TEST_CASE("read_codec_config: HE-AAC and HE-AAC v2 give the output rate, the channels of the output and the extension profile", "[mp4]") {
    {
        mb::tracks::Aac a;
        a.config.rate = 24000;
        a.config.signalling = mb::AscSignalling::Hierarchical;
        a.config.sbr = true;
        a.config.ext_rate = 48000;
        a.rate = 48000;
        const Config c(movie_of({mb::tracks::aac(a)}));
        CHECK(c.info.codec == Codec::Aac);
        CHECK(c.info.profile == 5);
        CHECK(c.info.sample_rate == 48000);
        CHECK(c.info.core_sample_rate == 24000);
        CHECK(c.info.channels == 2);
    }
    {
        mb::tracks::Aac a;
        a.config.rate = 22050;
        a.config.channel_config = 1;
        a.config.signalling = mb::AscSignalling::Backward;
        a.config.sbr = true;
        a.config.ps = true;
        a.config.ext_rate = 44100;
        a.channels = 1;
        const Config c(movie_of({mb::tracks::aac(a)}));
        CHECK(c.info.profile == 29);
        CHECK(c.info.sample_rate == 44100);
        CHECK(c.info.core_sample_rate == 22050);
        CHECK(c.info.channels == 2);
    }
}

TEST_CASE("read_codec_config: the audio object types decide the codec of an OTI 0x40 entry", "[mp4]") {
    struct Row {
        unsigned aot;
        Codec codec;
    };
    // AAC family 1 2 3 4 6 17 19 20 22 23 (the ones the builder can write with a parsed specific config), layers 32 / 33 / 34, ALS 36 and USAC 42 are Other
    const Row rows[] = {{1, Codec::Aac},  {2, Codec::Aac},  {3, Codec::Aac},  {4, Codec::Aac},  {17, Codec::Aac}, {19, Codec::Aac}, {23, Codec::Aac},
                        {32, Codec::Mp1}, {33, Codec::Mp2},  {34, Codec::Mp3},  {36, Codec::Other}, {42, Codec::Other}, {7, Codec::Other}};
    for (const Row& row : rows) {
        INFO(row.aot);
        mb::tracks::Aac a;
        a.config.aot = row.aot;
        const Config c(movie_of({mb::tracks::aac(a)}));
        CHECK(c.info.codec == row.codec);
        CHECK(c.info.profile == row.aot);
        CHECK(c.info.sample_rate == 44100);
    }
}

TEST_CASE("read_codec_config: other object type indications", "[mp4]") {
    {   // 0x67: AAC of 13818-7 LC, the profile from the AudioSpecificConfig
        mb::tracks::Aac a;
        a.oti = 0x67;
        const Config c(movie_of({mb::tracks::aac(a)}));
        CHECK(c.info.codec == Codec::Aac);
        CHECK(c.info.profile == 2);
        CHECK(c.info.sample_rate == 44100);
    }
    for (unsigned oti : {0x66u, 0x67u, 0x68u}) {   // without a DecoderSpecificInfo the profile comes from the OTI: Main 1, LC 2, SSR 3
        mb::TrackSpec t = mb::tracks::aac(mb::tracks::Aac{});
        mb::EsdsSpec e;
        e.oti = oti;
        t.entries = {mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::esds(e))};
        const Config c(movie_of({t}));
        INFO(oti);
        CHECK(c.info.codec == Codec::Aac);
        CHECK(c.info.profile == oti - 0x65);
        CHECK(c.info.sample_rate == 0);
    }
    {   // 0xAD (Opus in an esds), 0xA5 (withdrawn AC-3): Other
        for (unsigned oti : {0xADu, 0xA5u}) {
            mb::TrackSpec t = mb::tracks::aac(mb::tracks::Aac{});
            mb::EsdsSpec e;
            e.oti = oti;
            e.decoder_specific_info = H("12 10");
            t.entries = {mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::esds(e))};
            const Config c(movie_of({t}));
            CHECK(c.info.codec == Codec::Other);
            CHECK(c.info.profile == 0);
            CHECK(has(c.issues, "is not read as audio", Severity::Info));
        }
    }
    {   // 0x40 without a DecoderSpecificInfo
        mb::TrackSpec t = mb::tracks::aac(mb::tracks::Aac{});
        mb::EsdsSpec e;
        t.entries = {mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::esds(e))};
        const Config c(movie_of({t}));
        CHECK(c.info.codec == Codec::Other);
        CHECK(c.info.sample_rate == 0);
        CHECK(has(c.issues, "audio object type is unknown"));
    }
    {   // an mp4a entry without esds, and with an unreadable one
        mb::TrackSpec t = mb::tracks::aac(mb::tracks::Aac{});
        t.entries = {mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100))};
        const Config c(movie_of({t}));
        CHECK(c.info.codec == Codec::Other);
        CHECK(has(c.issues, "has no 'esds'"));
        t.entries = {mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::full_box("esds", 1, 0, H("03 00")))};
        const Config d(movie_of({t}));
        CHECK(d.info.codec == Codec::Other);
        CHECK_FALSE(d.info.esds.has_value());
    }
}

TEST_CASE("read_codec_config: MP3 in MP4 takes the layer, rate and channels from the first frame", "[mp4]") {
    testsupport::mpegb::FrameSpec fs;   // MPEG-1 Layer III 128 kbit/s 44100 joint stereo
    fs.mode = 1;
    {
        const Config c(movie_of({mb::tracks::mp3_esds(fs, 6)}));
        CHECK(c.info.codec == Codec::Mp3);
        CHECK(c.info.wants_first_sample);
        CHECK(c.info.sample_rate == 44100);
        CHECK(c.info.channels == 2);
        CHECK(c.info.profile == 0);
        REQUIRE(c.info.mpeg.has_value());
        CHECK(c.info.mpeg->layer == ag4::mpeg::Layer::III);
        CHECK(c.info.nominal_bit_rate == 128000);
        CHECK(c.issues.empty());
    }
    {   // without the first sample: not decided
        const Config c(movie_of({mb::tracks::mp3_esds(fs, 6)}), false);
        CHECK(c.info.codec == Codec::Other);
        CHECK(c.info.wants_first_sample);
        CHECK(c.info.sample_rate == 0);
    }
    {   // MPEG-2 22050 mono under 0x69; Layer II and I
        testsupport::mpegb::FrameSpec lsf;
        lsf.version = 2;
        lsf.kbps = 64;
        lsf.sample_rate = 22050;
        lsf.mode = 3;
        const Config c(movie_of({mb::tracks::mp3_esds(lsf, 6, 0x69)}));
        CHECK(c.info.codec == Codec::Mp3);
        CHECK(c.info.sample_rate == 22050);
        CHECK(c.info.channels == 1);
        testsupport::mpegb::FrameSpec l2;
        l2.layer = 2;
        l2.kbps = 128;
        const Config c2(movie_of({mb::tracks::mp3_esds(l2, 6)}));
        CHECK(c2.info.codec == Codec::Mp2);
        testsupport::mpegb::FrameSpec l1;
        l1.layer = 1;
        l1.kbps = 128;
        const Config c1(movie_of({mb::tracks::mp3_esds(l1, 6)}));
        CHECK(c1.info.codec == Codec::Mp1);
    }
    {   // a QuickTime `.mp3` entry
        const Config c(movie_of({mb::tracks::mp3_qt(fs, 6)}, "qt  ", {"qt  "}));
        CHECK(c.info.codec == Codec::Mp3);
        CHECK(c.info.wants_first_sample);
        CHECK(c.info.sample_rate == 44100);
        CHECK(c.info.channels == 2);
        CHECK_FALSE(c.info.esds.has_value());
    }
    {   // a first sample that is no frame
        mb::TrackSpec t = mb::tracks::mp3_esds(fs, 6);
        t.samples[0].data = H("00 00 00 00 00 00");
        const Config c(movie_of({t}));
        CHECK(c.info.codec == Codec::Other);
        CHECK(c.info.sample_rate == 0);
        CHECK(has(c.issues, "valid MPEG audio frame header"));
    }
}

TEST_CASE("read_codec_config: ALAC in both forms", "[mp4]") {
    for (bool qt : {false, true}) {
        mb::tracks::Alac a;
        a.channels = 2;
        a.rate = 48000;
        a.frames_total = 8192;
        a.quicktime_form = qt;
        a.layout_tag = (101u << 16) | 2;
        const Config c(qt ? movie_of({mb::tracks::alac(a)}, "qt  ", {"qt  "}) : movie_of({mb::tracks::alac(a)}));
        INFO(qt);
        CHECK(c.info.codec == Codec::Alac);
        CHECK(c.info.sample_rate == 48000);
        CHECK(c.info.channels == 2);
        CHECK(c.info.bits == 16);
        REQUIRE(c.info.alac.has_value());
        CHECK(c.info.alac->frame_length == 4096);
        CHECK(c.info.alac->layout_tag == ((101u << 16) | 2));
        CHECK(c.info.alac->layout_source == (qt ? ag4::Mp4AlacLayoutSource::ChanBox : ag4::Mp4AlacLayoutSource::InCookie));
        CHECK(c.issues.empty());
    }
    {   // 24 bit mono without a layout
        mb::tracks::Alac a;
        a.channels = 1;
        a.bits = 24;
        a.frames_total = 5000;
        const Config c(movie_of({mb::tracks::alac(a)}));
        CHECK(c.info.bits == 24);
        CHECK(c.info.channels == 1);
        CHECK(c.info.alac->layout_source == ag4::Mp4AlacLayoutSource::None);
    }
}

TEST_CASE("read_codec_config: FLAC, AC-3, E-AC-3 and Opus", "[mp4]") {
    {
        mb::tracks::Flac f;
        f.rate = 96000;   // the entry can only hold 65535
        f.bits = 24;
        f.channels = 2;
        f.total = 9000;
        const Config c(movie_of({mb::tracks::flac(f)}));
        CHECK(c.info.codec == Codec::Flac);
        CHECK(c.info.sample_rate == 96000);
        CHECK(c.info.channels == 2);
        CHECK(c.info.bits == 24);
        CHECK(c.info.flac->total_samples == 9000);
    }
    {
        mb::Dac3 d;
        d.fscod = 1;
        d.acmod = 7;
        d.lfeon = 1;
        d.bit_rate_code = 12;
        const Config c(movie_of({mb::tracks::ac3(d)}));
        CHECK(c.info.codec == Codec::Ac3);
        CHECK(c.info.sample_rate == 44100);
        CHECK(c.info.channels == 6);   // the entry says 2: ChannelCount shall be ignored
        CHECK(c.info.nominal_bit_rate == 256000);
    }
    {
        mb::Dec3Sub s;
        s.acmod = 7;
        s.lfeon = 1;
        s.num_dep_sub = 1;
        s.chan_loc = 0x1;   // Lc/Rc
        const Config c(movie_of({mb::tracks::eac3(768, {s}, 48000, 8)}));
        CHECK(c.info.codec == Codec::Eac3);
        CHECK(c.info.sample_rate == 48000);
        CHECK(c.info.channels == 8);
        CHECK(c.info.nominal_bit_rate == 768000);
    }
    {
        mb::Dops d;
        d.channels = 2;
        d.pre_skip = 312;
        d.input_rate = 44100;
        const Config c(movie_of({mb::tracks::opus(d)}));
        CHECK(c.info.codec == Codec::Opus);
        CHECK(c.info.sample_rate == 48000);
        CHECK(c.info.channels == 2);
        REQUIRE(c.info.opus.has_value());
        CHECK(c.info.opus->pre_skip == 312);
        CHECK(c.info.opus->input_sample_rate == 44100);
    }
}

TEST_CASE("read_codec_config: a missing configuration box is reported, the codec stays", "[mp4]") {
    struct Row {
        const char* format;
        Codec codec;
        const char* box;
    };
    const Row rows[] = {{"ac-3", Codec::Ac3, "dac3"}, {"ec-3", Codec::Eac3, "dec3"}, {"Opus", Codec::Opus, "dOps"}, {"fLaC", Codec::Flac, "dfLa"}, {"alac", Codec::Alac, "alac"}};
    for (const Row& row : rows) {
        INFO(row.format);
        mb::TrackSpec t = mb::tracks::aac(mb::tracks::Aac{});
        t.entries = {mb::audio_entry(row.format, 2, 16, mb::rate_16_16(48000))};
        const Config c(movie_of({t}));
        CHECK(c.info.codec == row.codec);
        CHECK(c.info.sample_rate == 0);
        CHECK(c.info.channels == 0);
        CHECK(has(c.issues, std::string("has no '") + row.box + "'"));
    }
}

TEST_CASE("read_codec_config: PCM and the other formats need no configuration", "[mp4]") {
    mb::tracks::Pcm p;
    p.format = "twos";
    const Config c(movie_of({mb::tracks::pcm(p)}, "qt  ", {"qt  "}));
    CHECK(c.info.codec == Codec::Pcm);
    CHECK(c.info.raw_codec_id == mb::fourcc("twos"));
    CHECK(c.info.sample_rate == 0);
    CHECK(c.info.channels == 0);
    CHECK(c.issues.empty());
    mb::tracks::Pcm l;
    l.format = "lpcm";
    l.qt_version = 2;
    const Config f(movie_of({mb::tracks::pcm(l)}, "qt  ", {"qt  "}));
    CHECK(f.info.codec == Codec::Pcm);   // the builder writes the signed integer flag
    mb::tracks::Pcm fl;
    fl.format = "fl32";
    fl.bits = 32;
    fl.qt_version = 2;
    const Config g(movie_of({mb::tracks::pcm(fl)}, "qt  ", {"qt  "}));
    CHECK(g.info.codec == Codec::PcmFloat);   // lpcm with the float flag
}

TEST_CASE("read_codec_config: an encrypted entry is read as its original format, with a warning", "[mp4]") {
    mb::tracks::Aac a;
    mb::TrackSpec t = mb::tracks::aac(a);
    mb::EsdsSpec e;
    e.decoder_specific_info = H("12 10");
    t.entries = {mb::audio_entry("enca", 2, 16, mb::rate_16_16(44100), mb::cat({mb::esds(e), mb::box("sinf", mb::frma("mp4a"))}))};
    const Config c(movie_of({t}));
    CHECK(c.info.encrypted);
    CHECK(c.info.raw_codec_id == mb::fourcc("enca"));
    CHECK(c.info.format == mb::fourcc("mp4a"));
    CHECK(c.info.codec == Codec::Aac);
    CHECK(c.info.sample_rate == 44100);
    CHECK(has(c.issues, "encrypted"));
    // no frma
    t.entries = {mb::audio_entry("enca", 2, 16, mb::rate_16_16(44100), mb::esds(e))};
    const Config d(movie_of({t}));
    CHECK(d.info.encrypted);
    CHECK(d.info.codec == Codec::Unknown);
    CHECK(has(d.issues, "no 'sinf/frma'"));
}

TEST_CASE("read_codec_config: the QuickTime packaging (wave with frma, mp4a, esds) is read like the ISO one", "[mp4]") {
    mb::tracks::Aac a;
    a.quicktime_wave = true;
    a.config.rate = 24000;
    a.config.signalling = mb::AscSignalling::Hierarchical;
    a.config.sbr = true;
    a.config.ext_rate = 48000;
    const Config c(movie_of({mb::tracks::aac(a)}, "qt  ", {"qt  "}));
    CHECK(c.info.codec == Codec::Aac);
    CHECK(c.info.profile == 5);
    CHECK(c.info.sample_rate == 48000);
    CHECK(c.issues.empty());
}
