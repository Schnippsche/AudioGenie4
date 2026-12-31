// SPDX-License-Identifier: LGPL-2.1-or-later
// The codec headers of Ogg against the digest docs/formats/ogg-sources.md: the recognition of the first packet, the identification headers of Vorbis,
// Opus, FLAC and Speex field by field, and the frames of the comment packets.  The headers come from the builder (tests/support/ogg_builder.hpp,
// checked against the Python reference, ffprobe and mutagen); the expected values are the values given to the builder or bytes written by hand.
#include "catch2/catch_amalgamated.hpp"

#include "formats/ogg_headers.hpp"
#include "formats/ogg_page.hpp"
#include "support/ogg_builder.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ob = testsupport::oggb;
using namespace ag4;

namespace {

using Bytes = ob::Bytes;

std::span<const std::byte> sp(const Bytes& b) { return std::span<const std::byte>(b); }

Bytes text(const std::string& t) { return ob::detail::bytes_of_text(t); }

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes b;
    for (const Bytes& p : parts) b.insert(b.end(), p.begin(), p.end());
    return b;
}

bool has_problem(const std::vector<std::string>& v, const std::string& part) {
    for (const std::string& s : v)
        if (s.find(part) != std::string::npos) return true;
    return false;
}

Bytes head_with(const ob::OpusHead& h) { return ob::opus_head_packet(h); }

}  // namespace

// ---- recognition

TEST_CASE("ogg headers: the first packet names the codec", "[ogg-headers]") {
    CHECK(identify_ogg_codec(sp(ob::vorbis_identification(ob::VorbisId{}))) == OggCodec::Vorbis);
    CHECK(identify_ogg_codec(sp(ob::opus_head_packet(ob::OpusHead{}))) == OggCodec::Opus);
    CHECK(identify_ogg_codec(sp(ob::flac_first_packet(ob::FlacId{}))) == OggCodec::Flac);
    CHECK(identify_ogg_codec(sp(ob::speex_header_packet(ob::SpeexHeader{}))) == OggCodec::Speex);
    // exactly the magic is enough, one byte less is not
    CHECK(identify_ogg_codec(sp(text("\x01vorbis"))) == OggCodec::Vorbis);
    CHECK(identify_ogg_codec(sp(text("\x01vorbi"))) == OggCodec::Unknown);
    CHECK(identify_ogg_codec(sp(text("OpusHead"))) == OggCodec::Opus);
    CHECK(identify_ogg_codec(sp(text("OpusHea"))) == OggCodec::Unknown);
    CHECK(identify_ogg_codec(sp(text("\x7f" "FLAC"))) == OggCodec::Flac);
    CHECK(identify_ogg_codec(sp(text("\x7f" "FLA"))) == OggCodec::Unknown);
    CHECK(identify_ogg_codec(sp(text("Speex   "))) == OggCodec::Speex);
    CHECK(identify_ogg_codec(sp(text("Speex  "))) == OggCodec::Unknown);   // the magic has three trailing spaces
    // other magics and wrong bytes
    CHECK(identify_ogg_codec(sp(text("\x03vorbis"))) == OggCodec::Unknown);   // the comment packet is not an identification
    CHECK(identify_ogg_codec(sp(text("OpusTags"))) == OggCodec::Unknown);
    CHECK(identify_ogg_codec(sp(text(std::string("fishead\0", 8)))) == OggCodec::Unknown);
    CHECK(identify_ogg_codec(sp(text("Speex 1 "))) == OggCodec::Unknown);
    CHECK(identify_ogg_codec(std::span<const std::byte>()) == OggCodec::Unknown);
    CHECK(std::string(ogg_codec_name(OggCodec::Vorbis)) == "Vorbis");
    CHECK(std::string(ogg_codec_name(OggCodec::Opus)) == "Opus");
    CHECK(std::string(ogg_codec_name(OggCodec::Flac)) == "Flac");
    CHECK(std::string(ogg_codec_name(OggCodec::Speex)) == "Speex");
    CHECK(std::string(ogg_codec_name(OggCodec::Unknown)) == "Unknown");
}

TEST_CASE("ogg headers: the bos page names the codec of its first packet", "[ogg-headers]") {
    const auto bos_page = [](const Bytes& first, uint8_t flags = ob::kBos) {
        ob::PageSpec s;
        s.flags = flags;
        s.lacing = ob::lacing_of(first.size());
        s.body = first;
        return ob::build_page(s);
    };
    CHECK(identify_ogg_bos_page(sp(bos_page(ob::vorbis_identification(ob::VorbisId{})))) == OggCodec::Vorbis);
    CHECK(identify_ogg_bos_page(sp(bos_page(ob::opus_head_packet(ob::OpusHead{})))) == OggCodec::Opus);
    CHECK(identify_ogg_bos_page(sp(bos_page(ob::flac_first_packet(ob::FlacId{})))) == OggCodec::Flac);
    CHECK(identify_ogg_bos_page(sp(bos_page(ob::speex_header_packet(ob::SpeexHeader{})))) == OggCodec::Speex);
    // a buffer that holds the header and part of the packet is enough
    const Bytes full = bos_page(ob::opus_head_packet(ob::OpusHead{}));
    CHECK(identify_ogg_bos_page(sp(full).first(28 + 8)) == OggCodec::Opus);
    CHECK(identify_ogg_bos_page(sp(full).first(28 + 7)) == OggCodec::Unknown);
    CHECK(identify_ogg_bos_page(sp(full).first(27)) == OggCodec::Unknown);   // the segment table is not there
    // not a bos page, or a continued one
    CHECK(identify_ogg_bos_page(sp(bos_page(ob::opus_head_packet(ob::OpusHead{}), 0))) == OggCodec::Unknown);
    CHECK(identify_ogg_bos_page(sp(bos_page(ob::opus_head_packet(ob::OpusHead{}), ob::kBos | ob::kContinued))) == OggCodec::Unknown);
    // another stream, an empty first packet, a first packet that is too short for the magic, junk
    CHECK(identify_ogg_bos_page(sp(bos_page(text(std::string("fishead\0", 8) + "more")))) == OggCodec::Unknown);
    CHECK(identify_ogg_bos_page(sp(bos_page(Bytes()))) == OggCodec::Unknown);
    CHECK(identify_ogg_bos_page(sp(bos_page(text("Opus")))) == OggCodec::Unknown);
    CHECK(identify_ogg_bos_page(sp(text("not a page at all, nothing but text"))) == OggCodec::Unknown);
    // the magic must lie inside the first packet: a first packet of 3 bytes followed by the rest of the magic in the second packet
    ob::PageSpec s;
    s.flags = ob::kBos;
    s.lacing = {3, 5};
    s.body = cat({text("Opu"), text("sHead")});
    CHECK(identify_ogg_bos_page(sp(ob::build_page(s))) == OggCodec::Unknown);
}

// ---- Vorbis

TEST_CASE("ogg headers: the Vorbis identification, field by field", "[ogg-headers]") {
    ob::VorbisId v;
    v.version = 0;
    v.channels = 6;
    v.sample_rate = 96000;
    v.bitrate_max = 500000;
    v.bitrate_nominal = 256000;
    v.bitrate_min = -1;
    v.blocksize_0 = 7;
    v.blocksize_1 = 12;
    std::vector<std::string> problems;
    const auto h = parse_vorbis_identification(sp(ob::vorbis_identification(v)), &problems);
    REQUIRE(h);
    CHECK(h->version == 0);
    CHECK(h->channels == 6);
    CHECK(h->sample_rate == 96000);
    CHECK(h->bitrate_max == 500000);
    CHECK(h->bitrate_nominal == 256000);
    CHECK(h->bitrate_min == -1);
    CHECK(h->blocksize_0_exp == 7);
    CHECK(h->blocksize_1_exp == 12);
    CHECK(h->framing_flag);
    CHECK(problems.empty());
    // the largest values of the u32 fields
    v.sample_rate = 0xFFFFFFFFu;
    v.channels = 255;
    v.bitrate_nominal = INT32_MIN;
    const auto big = parse_vorbis_identification(sp(ob::vorbis_identification(v)));
    REQUIRE(big);
    CHECK(big->sample_rate == 0xFFFFFFFFu);
    CHECK(big->channels == 255);
    CHECK(big->bitrate_nominal == INT32_MIN);
    // bytes behind the 30 are ignored
    CHECK(parse_vorbis_identification(sp(cat({ob::vorbis_identification(ob::VorbisId{}), text("more")}))));
}

TEST_CASE("ogg headers: the Vorbis identification, truncation and rules", "[ogg-headers]") {
    const Bytes good = ob::vorbis_identification(ob::VorbisId{});
    REQUIRE(good.size() == 30);
    for (size_t n = 0; n < 30; ++n) CHECK_FALSE(parse_vorbis_identification(sp(good).first(n)));   // every cut is refused
    Bytes wrong = good;
    wrong[1] = std::byte{'x'};
    CHECK_FALSE(parse_vorbis_identification(sp(wrong)));
    const auto problems_of = [](ob::VorbisId v) {
        std::vector<std::string> p;
        REQUIRE(parse_vorbis_identification(sp(ob::vorbis_identification(v)), &p));
        return p;
    };
    ob::VorbisId v;
    v.version = 1;
    CHECK(has_problem(problems_of(v), "vorbis_version 1"));
    v = ob::VorbisId{};
    v.channels = 0;
    CHECK(has_problem(problems_of(v), "0 channels"));
    v = ob::VorbisId{};
    v.sample_rate = 0;
    CHECK(has_problem(problems_of(v), "sample rate 0"));
    for (const auto& [b0, b1] : std::vector<std::pair<int, int>>{{5, 11}, {8, 14}, {9, 8}, {0, 0}, {15, 15}}) {
        v = ob::VorbisId{};
        v.blocksize_0 = static_cast<uint8_t>(b0);
        v.blocksize_1 = static_cast<uint8_t>(b1);
        INFO(b0 << " " << b1);
        CHECK(has_problem(problems_of(v), "blocksizes"));
    }
    for (const auto& [b0, b1] : std::vector<std::pair<int, int>>{{6, 6}, {6, 13}, {13, 13}, {8, 11}}) {
        v = ob::VorbisId{};
        v.blocksize_0 = static_cast<uint8_t>(b0);
        v.blocksize_1 = static_cast<uint8_t>(b1);
        INFO(b0 << " " << b1);
        CHECK(problems_of(v).empty());
    }
    v = ob::VorbisId{};
    v.framing_flag = false;
    CHECK(has_problem(problems_of(v), "framing flag"));
    // the values are kept alongside the problems
    v.channels = 0;
    std::vector<std::string> p;
    const auto h = parse_vorbis_identification(sp(ob::vorbis_identification(v)), &p);
    REQUIRE(h);
    CHECK(h->channels == 0);
    CHECK(p.size() == 2);
}

// ---- Opus

TEST_CASE("ogg headers: OpusHead, family 0, field by field", "[ogg-headers]") {
    ob::OpusHead o;
    o.channels = 2;
    o.pre_skip = 65535;
    o.input_rate = 44100;
    o.output_gain = -32768;
    std::vector<std::string> problems;
    const auto h = parse_opus_head(sp(head_with(o)), &problems);
    REQUIRE(h);
    CHECK(h->version == 1);
    CHECK(h->version_supported);
    CHECK(h->channels == 2);
    CHECK(h->pre_skip == 65535);
    CHECK(h->input_rate == 44100);
    CHECK(h->output_gain == -32768);
    CHECK(h->mapping_family == 0);
    CHECK(h->stream_count == 1);
    CHECK(h->coupled_count == 1);
    CHECK(h->mapping.empty());
    CHECK(problems.empty());
    o.channels = 1;
    o.output_gain = 32767;
    o.input_rate = 0;
    o.pre_skip = 0;
    const auto mono = parse_opus_head(sp(head_with(o)));
    REQUIRE(mono);
    CHECK(mono->coupled_count == 0);
    CHECK(mono->output_gain == 32767);
    CHECK(mono->input_rate == 0);
    CHECK(mono->pre_skip == 0);
}

TEST_CASE("ogg headers: OpusHead with a mapping table", "[ogg-headers]") {
    ob::OpusHead o;
    o.channels = 6;
    o.family = 1;
    o.stream_count = 4;
    o.coupled_count = 2;
    std::vector<std::string> problems;
    auto h = parse_opus_head(sp(head_with(o)), &problems);
    REQUIRE(h);
    CHECK(h->channels == 6);
    CHECK(h->mapping_family == 1);
    CHECK(h->stream_count == 4);
    CHECK(h->coupled_count == 2);
    CHECK(h->mapping == std::vector<uint8_t>{0, 4, 1, 2, 3, 5});
    CHECK(problems.empty());
    CHECK(head_with(o).size() == 21 + 6);
    // family 255 (and 2 to 254) with 3 channels
    o.channels = 3;
    o.family = 255;
    o.stream_count = 3;
    o.coupled_count = 0;
    problems.clear();
    h = parse_opus_head(sp(head_with(o)), &problems);
    REQUIRE(h);
    CHECK(h->mapping_family == 255);
    CHECK(h->mapping == std::vector<uint8_t>{0, 1, 2});
    CHECK(problems.empty());
    // the table is cut: the counts are read where they are, the table as far as it goes, a problem is reported
    const Bytes full = head_with(o);
    problems.clear();
    h = parse_opus_head(sp(full).first(full.size() - 1), &problems);
    REQUIRE(h);
    CHECK(h->mapping == std::vector<uint8_t>{0, 1});
    CHECK(has_problem(problems, "needs 24"));
    problems.clear();
    h = parse_opus_head(sp(full).first(20), &problems);   // before the counts
    REQUIRE(h);
    CHECK(h->stream_count == 0);
    CHECK(h->mapping.empty());
    CHECK(has_problem(problems, "needs 24"));
    // a table with bytes to spare
    problems.clear();
    h = parse_opus_head(sp(cat({full, text("zz")})), &problems);
    REQUIRE(h);
    CHECK(h->mapping.size() == 3);
    CHECK(has_problem(problems, "24 expected"));
}

TEST_CASE("ogg headers: OpusHead, truncation and rules", "[ogg-headers]") {
    const Bytes good = head_with(ob::OpusHead{});
    REQUIRE(good.size() == 19);
    for (size_t n = 0; n < 19; ++n) CHECK_FALSE(parse_opus_head(sp(good).first(n)));
    Bytes wrong = good;
    wrong[0] = std::byte{'o'};
    CHECK_FALSE(parse_opus_head(sp(wrong)));
    const auto problems_of = [](const ob::OpusHead& o, size_t extra = 0) {
        std::vector<std::string> p;
        Bytes b = ob::opus_head_packet(o);
        b.insert(b.end(), extra, std::byte{0});
        REQUIRE(parse_opus_head(sp(b), &p));
        return p;
    };
    ob::OpusHead o;
    // the version byte: the major nibble decides
    for (const uint8_t ver : {uint8_t{0}, uint8_t{1}, uint8_t{15}}) {
        o = ob::OpusHead{};
        o.version = ver;
        const auto h = parse_opus_head(sp(head_with(o)));
        REQUIRE(h);
        CHECK(h->version == ver);
        CHECK(h->version_supported);
        CHECK(problems_of(o).empty());
    }
    for (const uint8_t ver : {uint8_t{16}, uint8_t{17}, uint8_t{0xFF}}) {
        o = ob::OpusHead{};
        o.version = ver;
        const auto h = parse_opus_head(sp(head_with(o)));
        REQUIRE(h);
        CHECK_FALSE(h->version_supported);
        CHECK(has_problem(problems_of(o), "major version"));
    }
    o = ob::OpusHead{};
    o.channels = 0;
    CHECK(has_problem(problems_of(o), "0 channels"));
    o.channels = 3;   // family 0 allows 1 or 2
    CHECK(has_problem(problems_of(o), "family 0 with 3 channels"));
    o = ob::OpusHead{};
    CHECK(has_problem(problems_of(o, 1), "family 0 header of 20 bytes"));
    o.family = 1;
    o.channels = 9;
    CHECK(has_problem(problems_of(o), "family 1 with 9 channels"));
    o.channels = 8;
    CHECK_FALSE(has_problem(problems_of(o), "family 1 with"));
    o.family = 255;
    o.channels = 9;
    CHECK_FALSE(has_problem(problems_of(o), "family 1 with"));   // only family 1 is limited to 8
}

TEST_CASE("ogg headers: OpusHead stream and coupled counts follow RFC 7845 5.1.1", "[ogg-headers]") {
    // N >= 1, M <= N, M + N <= 255; reported for every family with a table, never for family 0 (no table, the counts are implied)
    const auto problems_of = [](uint8_t family, uint8_t channels, uint8_t n, uint8_t m) {
        ob::OpusHead o;
        o.family = family;
        o.channels = channels;
        o.stream_count = n;
        o.coupled_count = m;
        std::vector<std::string> p;
        const auto h = parse_opus_head(sp(ob::opus_head_packet(o)), &p);
        REQUIRE(h);
        CHECK(h->stream_count == n);   // the values are kept alongside the problems
        CHECK(h->coupled_count == m);
        return p;
    };
    for (const uint8_t family : {uint8_t{1}, uint8_t{2}, uint8_t{255}}) {
        INFO("family " << int{family});
        CHECK(has_problem(problems_of(family, 2, 0, 0), "stream count of 0"));
        CHECK(has_problem(problems_of(family, 2, 1, 2), "2 coupled streams of 1"));
        CHECK_FALSE(has_problem(problems_of(family, 2, 1, 1), "coupled streams of"));   // M = N is allowed
        CHECK_FALSE(has_problem(problems_of(family, 2, 1, 0), "coupled streams of"));
        CHECK(has_problem(problems_of(family, 2, 200, 56), "together at most 255"));
        CHECK_FALSE(has_problem(problems_of(family, 2, 200, 55), "together at most 255"));   // 255 is allowed
        CHECK(problems_of(family, 2, 1, 1).empty());
        CHECK(problems_of(family, 2, 2, 0).empty());
    }
    // family 0 carries no counts: nothing to report, whatever follows
    std::vector<std::string> p;
    REQUIRE(parse_opus_head(sp(ob::opus_head_packet(ob::OpusHead{})), &p));
    CHECK(p.empty());
}

// ---- FLAC in Ogg

TEST_CASE("ogg headers: the FLAC first packet, field by field", "[ogg-headers]") {
    ob::FlacId f;
    f.major = 1;
    f.minor = 0;
    f.header_packets = 515;
    f.min_block = 1152;
    f.max_block = 4608;
    f.min_frame = 0x123456;
    f.max_frame = 0xABCDEF;
    f.sample_rate = 0xFFFFF;   // 20 bits
    f.channels = 8;
    f.bits_per_sample = 24;
    f.total_samples = 0xFFFFFFFFFull;   // 36 bits
    std::vector<std::string> problems;
    const Bytes pkt = ob::flac_first_packet(f);
    REQUIRE(pkt.size() == 51);
    const auto h = parse_ogg_flac_identification(sp(pkt), &problems);
    REQUIRE(h);
    CHECK(h->major == 1);
    CHECK(h->minor == 0);
    CHECK(h->header_packets == 515);
    CHECK_FALSE(h->streaminfo_last);
    CHECK(h->streaminfo.min_block == 1152);
    CHECK(h->streaminfo.max_block == 4608);
    CHECK(h->streaminfo.min_frame == 0x123456);
    CHECK(h->streaminfo.max_frame == 0xABCDEF);
    CHECK(h->streaminfo.sample_rate == 0xFFFFFu);
    CHECK(h->streaminfo.channels == 8);
    CHECK(h->streaminfo.bits == 24);
    CHECK(h->streaminfo.total_samples == 0xFFFFFFFFFull);
    CHECK(problems.empty());
    f = ob::FlacId{};
    f.header_packets = 0;
    f.last_metadata_block = true;
    f.total_samples = 0;
    f.channels = 1;
    f.bits_per_sample = 4;
    const auto u = parse_ogg_flac_identification(sp(ob::flac_first_packet(f)));
    REQUIRE(u);
    CHECK(u->header_packets == 0);
    CHECK(u->streaminfo_last);
    CHECK(u->streaminfo.total_samples == 0);
    CHECK(u->streaminfo.channels == 1);
    CHECK(u->streaminfo.bits == 4);
    CHECK(u->streaminfo.sample_rate == 44100);
}

TEST_CASE("ogg headers: the FLAC first packet, truncation and rules", "[ogg-headers]") {
    const Bytes good = ob::flac_first_packet(ob::FlacId{});
    for (size_t n = 0; n < 51; ++n) CHECK_FALSE(parse_ogg_flac_identification(sp(good).first(n)));
    CHECK(parse_ogg_flac_identification(sp(cat({good, text("more")}))));
    const auto with = [&](size_t at, uint8_t v) {
        Bytes b = good;
        b[at] = static_cast<std::byte>(v);
        return b;
    };
    CHECK_FALSE(parse_ogg_flac_identification(sp(with(0, 0x7E))));           // the 0x7F
    CHECK_FALSE(parse_ogg_flac_identification(sp(with(1, 'f'))));            // "FLAC"
    CHECK_FALSE(parse_ogg_flac_identification(sp(with(9, 'F'))));            // "fLaC"
    CHECK_FALSE(parse_ogg_flac_identification(sp(with(13, 0x04))));          // the first block is not STREAMINFO
    CHECK_FALSE(parse_ogg_flac_identification(sp(with(13, 0x84))));
    CHECK(parse_ogg_flac_identification(sp(with(13, 0x80))));                // STREAMINFO with the last flag
    CHECK_FALSE(parse_ogg_flac_identification(sp(with(16, 35))));            // a length other than 34
    CHECK_FALSE(parse_ogg_flac_identification(sp(with(15, 1))));
    std::vector<std::string> p;
    const auto v2 = parse_ogg_flac_identification(sp(with(5, 2)), &p);
    REQUIRE(v2);
    CHECK(v2->major == 2);
    CHECK(has_problem(p, "major version 2"));
    // the problems of the STREAMINFO codec are passed on
    ob::FlacId f;
    f.sample_rate = 0;
    p.clear();
    REQUIRE(parse_ogg_flac_identification(sp(ob::flac_first_packet(f)), &p));
    CHECK_FALSE(p.empty());
}

// ---- Speex

TEST_CASE("ogg headers: the Speex header, field by field", "[ogg-headers]") {
    ob::SpeexHeader s;
    s.version_string = "1.2rc1";
    s.speex_version_id = 0x11111111;
    s.header_size = 80;
    s.rate = 32000;
    s.mode = 2;
    s.mode_bitstream_version = 4;
    s.channels = 2;
    s.bitrate = -1;
    s.frame_size = 640;
    s.vbr = 1;
    s.frames_per_packet = 3;
    s.extra_headers = 5;
    std::vector<std::string> problems;
    const Bytes pkt = ob::speex_header_packet(s);
    REQUIRE(pkt.size() == 80);
    const auto h = parse_speex_header(sp(pkt), &problems);
    REQUIRE(h);
    CHECK(h->version_string == "1.2rc1");
    CHECK(h->speex_version_id == 0x11111111u);
    CHECK(h->header_size == 80);
    CHECK(h->rate == 32000);
    CHECK(h->mode == 2);
    CHECK(h->mode_bitstream_version == 4);
    CHECK(h->channels == 2);
    CHECK(h->bitrate == -1);
    CHECK(h->frame_size == 640);
    CHECK(h->vbr == 1);
    CHECK(h->frames_per_packet == 3);
    CHECK(h->extra_headers == 5);
    CHECK(h->reserved[0] == 0);
    CHECK(h->reserved[1] == 0);
    CHECK(problems.empty());
    // the reserved fields are read, and a version string of all 20 bytes has no NUL
    Bytes b = pkt;
    for (size_t i = 72; i < 80; ++i) b[i] = static_cast<std::byte>(i);
    for (size_t i = 8; i < 28; ++i) b[i] = std::byte{'v'};
    const auto r = parse_speex_header(sp(b));
    REQUIRE(r);
    CHECK(r->reserved[0] == 0x4B4A4948u);
    CHECK(r->reserved[1] == 0x4F4E4D4Cu);
    CHECK(r->version_string == std::string(20, 'v'));
}

TEST_CASE("ogg headers: the Speex header, truncation and rules", "[ogg-headers]") {
    const Bytes good = ob::speex_header_packet(ob::SpeexHeader{});
    for (size_t n = 0; n < 80; ++n) CHECK_FALSE(parse_speex_header(sp(good).first(n)));
    Bytes wrong = good;
    wrong[7] = std::byte{'!'};
    CHECK_FALSE(parse_speex_header(sp(wrong)));
    ob::SpeexHeader s;
    s.header_size = 81;
    std::vector<std::string> p;
    const auto h = parse_speex_header(sp(ob::speex_header_packet(s)), &p);
    REQUIRE(h);
    CHECK(h->header_size == 81);
    CHECK(has_problem(p, "header_size 81"));
    s.bitrate = 24600;
    CHECK(parse_speex_header(sp(ob::speex_header_packet(s)))->bitrate == 24600);
    CHECK(parse_speex_header(sp(cat({good, text("tail")}))));
}

// ---- the comment packets

TEST_CASE("ogg headers: the Vorbis comment packet and its framing bit", "[ogg-headers]") {
    ob::CommentSpec c;
    const Bytes data = ob::comment_data(c);
    for (const ob::Framing f : {ob::Framing::Set, ob::Framing::Clear, ob::Framing::Missing}) {
        const Bytes pkt = ob::vorbis_comment_packet(c, f);
        const OggCommentPacket k = frame_ogg_comment_packet(OggCodec::Vorbis, sp(pkt));
        REQUIRE(k.recognised);
        CHECK(k.payload_offset == 7);
        CHECK(Bytes(k.payload.begin(), k.payload.end()) == data);
        CHECK(k.fields_complete);
        CHECK(k.framing_required);
        CHECK(k.framing_bit_missing == (f == ob::Framing::Missing));
        CHECK(k.framing_bit_clear == (f == ob::Framing::Clear));
        CHECK(k.trailing_offset == pkt.size());
        CHECK(k.trailing_size == 0);
    }
    // bytes behind the framing byte are trailing, not payload
    c.trailing = text("tail");
    const Bytes pkt = ob::vorbis_comment_packet(c);
    const OggCommentPacket k = frame_ogg_comment_packet(OggCodec::Vorbis, sp(pkt));
    CHECK(k.payload.size() == data.size());
    CHECK(k.trailing_offset == 7 + data.size() + 1);
    CHECK(k.trailing_size == 4);
    CHECK_FALSE(k.framing_bit_missing);
    // a bit 0 that is set among other bits is set
    Bytes odd = ob::vorbis_comment_packet(ob::CommentSpec{});
    odd.back() = std::byte{0xFF};
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Vorbis, sp(odd)).framing_bit_clear);
    odd.back() = std::byte{0xFE};
    CHECK(frame_ogg_comment_packet(OggCodec::Vorbis, sp(odd)).framing_bit_clear);
    // no fields at all
    ob::CommentSpec none;
    none.fields.clear();
    const Bytes e = ob::vorbis_comment_packet(none);
    const OggCommentPacket ke = frame_ogg_comment_packet(OggCodec::Vorbis, sp(e));
    REQUIRE(ke.recognised);
    CHECK(ke.fields_complete);
    CHECK(ke.payload.size() == 4 + none.vendor.size() + 4);
    // the magic: the type byte and "vorbis" in full
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Vorbis, sp(ob::vorbis_identification(ob::VorbisId{}))).recognised);
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Vorbis, sp(pkt).first(6)).recognised);
    CHECK(frame_ogg_comment_packet(OggCodec::Vorbis, sp(pkt).first(7)).recognised);
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Vorbis, sp(ob::opus_tags_packet(ob::CommentSpec{}))).recognised);
}

TEST_CASE("ogg headers: a Vorbis comment packet that ends early", "[ogg-headers]") {
    const Bytes good = ob::vorbis_comment_packet(ob::CommentSpec{}, ob::Framing::Set);
    // every cut inside the vendor or the fields: the fields are incomplete, the framing bit cannot be there, the payload is what there is
    const size_t data_end = good.size() - 1;
    for (size_t n = 7; n < data_end; ++n) {
        const OggCommentPacket k = frame_ogg_comment_packet(OggCodec::Vorbis, sp(good).first(n));
        INFO("cut at " << n);
        REQUIRE(k.recognised);
        CHECK_FALSE(k.fields_complete);
        CHECK(k.framing_bit_missing);
        CHECK(k.payload.size() == n - 7);
        CHECK(k.trailing_size == 0);
    }
    // cut exactly behind the last field: complete, the framing bit is missing
    const OggCommentPacket k = frame_ogg_comment_packet(OggCodec::Vorbis, sp(good).first(data_end));
    CHECK(k.fields_complete);
    CHECK(k.framing_bit_missing);
    CHECK(k.payload.size() == data_end - 7);
    // a count that promises more fields than the packet holds
    Bytes lie = good;
    const size_t count_at = 7 + 4 + ob::CommentSpec{}.vendor.size();
    lie[count_at] = std::byte{0xFF};
    lie[count_at + 1] = std::byte{0xFF};
    lie[count_at + 2] = std::byte{0xFF};
    lie[count_at + 3] = std::byte{0x7F};
    const OggCommentPacket kl = frame_ogg_comment_packet(OggCodec::Vorbis, sp(lie));
    CHECK_FALSE(kl.fields_complete);
    CHECK(kl.framing_bit_missing);
    CHECK(kl.payload.size() == good.size() - 7);
    // a vendor length beyond the packet
    Bytes vend = good;
    vend[7 + 3] = std::byte{0x40};
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Vorbis, sp(vend)).fields_complete);
    // a field length beyond the packet
    Bytes fld = good;
    fld[count_at + 4 + 3] = std::byte{0x40};
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Vorbis, sp(fld)).fields_complete);
}

TEST_CASE("ogg headers: the OpusTags packet has no framing bit", "[ogg-headers]") {
    ob::CommentSpec c;
    const Bytes data = ob::comment_data(c);
    Bytes pkt = ob::opus_tags_packet(c);
    OggCommentPacket k = frame_ogg_comment_packet(OggCodec::Opus, sp(pkt));
    REQUIRE(k.recognised);
    CHECK(k.payload_offset == 8);
    CHECK(Bytes(k.payload.begin(), k.payload.end()) == data);
    CHECK(k.fields_complete);
    CHECK_FALSE(k.framing_required);
    CHECK_FALSE(k.framing_bit_missing);
    CHECK_FALSE(k.framing_bit_clear);
    CHECK(k.trailing_offset == pkt.size());
    CHECK(k.trailing_size == 0);
    // trailing data (RFC 7845) is not payload
    c.trailing = text("\x01trailing");
    pkt = ob::opus_tags_packet(c);
    k = frame_ogg_comment_packet(OggCodec::Opus, sp(pkt));
    CHECK(k.payload.size() == data.size());
    CHECK(k.trailing_offset == 8 + data.size());
    CHECK(k.trailing_size == 9);
    // the magic in full
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Opus, sp(pkt).first(7)).recognised);
    CHECK(frame_ogg_comment_packet(OggCodec::Opus, sp(pkt).first(8)).recognised);
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Opus, sp(ob::vorbis_comment_packet(ob::CommentSpec{}))).recognised);
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Opus, sp(head_with(ob::OpusHead{}))).recognised);
    // cut inside the fields
    k = frame_ogg_comment_packet(OggCodec::Opus, sp(pkt).first(8 + data.size() - 1));
    CHECK_FALSE(k.fields_complete);
    CHECK_FALSE(k.framing_bit_missing);   // no framing bit is expected
}

TEST_CASE("ogg headers: the FLAC comment packet is a native metadata block", "[ogg-headers]") {
    ob::CommentSpec c;
    const Bytes data = ob::comment_data(c);
    // not the last block: 0x04; the last block: 0x84
    for (const bool last : {false, true}) {
        const Bytes pkt = ob::flac_block_packet(4, last, data);
        const OggCommentPacket k = frame_ogg_comment_packet(OggCodec::Flac, sp(pkt));
        REQUIRE(k.recognised);
        CHECK(k.payload_offset == 4);
        CHECK(Bytes(k.payload.begin(), k.payload.end()) == data);
        CHECK(k.last_block == last);
        CHECK(k.declared_length == data.size());
        CHECK_FALSE(k.length_clamped);
        CHECK(k.fields_complete);
        CHECK_FALSE(k.framing_required);
        CHECK(k.trailing_size == 0);
    }
    // other block types are not the comment
    for (const uint8_t type : {uint8_t{0}, uint8_t{1}, uint8_t{2}, uint8_t{3}, uint8_t{5}, uint8_t{6}, uint8_t{127}})
        CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Flac, sp(ob::flac_block_packet(type, false, data))).recognised);
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Flac, sp(ob::flac_block_packet(4, false, data)).first(3)).recognised);
    CHECK(frame_ogg_comment_packet(OggCodec::Flac, sp(ob::flac_block_packet(4, false, Bytes())).first(4)).recognised);
    // a declared length beyond the packet is clamped; one below the packet leaves trailing bytes
    Bytes pkt = ob::flac_block_packet(4, false, data);
    const OggCommentPacket cut = frame_ogg_comment_packet(OggCodec::Flac, sp(pkt).first(pkt.size() - 5));
    CHECK(cut.length_clamped);
    CHECK(cut.declared_length == data.size());
    CHECK_FALSE(cut.fields_complete);
    pkt = ob::flac_block_packet(4, false, cat({data, text("pad")}));
    const OggCommentPacket pad = frame_ogg_comment_packet(OggCodec::Flac, sp(pkt));
    CHECK(pad.fields_complete);
    CHECK(pad.payload.size() == data.size());
    CHECK(pad.trailing_offset == 4 + data.size());
    CHECK(pad.trailing_size == 3);
    pkt = ob::flac_block_packet(4, false, data);
    pkt.insert(pkt.end(), 6, std::byte{0});   // the packet is longer than the block
    const OggCommentPacket longer = frame_ogg_comment_packet(OggCodec::Flac, sp(pkt));
    CHECK_FALSE(longer.length_clamped);
    CHECK(longer.payload.size() == data.size());
    CHECK(longer.trailing_size == 6);
    // a block that is shorter than its fields: incomplete inside the declared block, even though the packet has the bytes
    Bytes lie = ob::flac_block_packet(4, false, data);
    lie[3] = static_cast<std::byte>(static_cast<uint8_t>(data.size()) - 4);
    const OggCommentPacket kl = frame_ogg_comment_packet(OggCodec::Flac, sp(lie));
    CHECK_FALSE(kl.fields_complete);
    CHECK(kl.payload.size() == data.size() - 4);
}

TEST_CASE("ogg headers: the Speex comment packet is the bare comment", "[ogg-headers]") {
    const ob::CommentSpec c;
    const Bytes data = ob::comment_data(c);
    const OggCommentPacket k = frame_ogg_comment_packet(OggCodec::Speex, sp(data));
    REQUIRE(k.recognised);
    CHECK(k.payload_offset == 0);
    CHECK(Bytes(k.payload.begin(), k.payload.end()) == data);
    CHECK(k.fields_complete);
    CHECK_FALSE(k.framing_required);
    CHECK(k.trailing_size == 0);
    const OggCommentPacket e = frame_ogg_comment_packet(OggCodec::Speex, std::span<const std::byte>());
    CHECK(e.recognised);
    CHECK_FALSE(e.fields_complete);
    CHECK(e.payload.empty());
    CHECK_FALSE(frame_ogg_comment_packet(OggCodec::Unknown, sp(data)).recognised);
}

TEST_CASE("ogg headers: the comment walk never trusts a count before the bytes are there", "[ogg-headers]") {
    // vendor 0, count 0xFFFFFFFF, nothing else: the walk stops at the first missing length
    Bytes b = cat({Bytes(4, std::byte{0}), Bytes(4, std::byte{0xFF})});
    OggCommentPacket k = frame_ogg_comment_packet(OggCodec::Speex, sp(b));
    CHECK_FALSE(k.fields_complete);
    CHECK(k.payload.size() == 8);
    // 100000 empty fields promised and delivered: complete
    Bytes many = cat({Bytes(4, std::byte{0}), Bytes{std::byte{0xA0}, std::byte{0x86}, std::byte{1}, std::byte{0}}});
    many.insert(many.end(), 400000, std::byte{0});
    k = frame_ogg_comment_packet(OggCodec::Speex, sp(many));
    CHECK(k.fields_complete);
    CHECK(k.payload.size() == many.size());
    // one field short
    many.pop_back();
    many.pop_back();
    many.pop_back();
    many.pop_back();
    k = frame_ogg_comment_packet(OggCodec::Speex, sp(many));
    CHECK_FALSE(k.fields_complete);
    // a field length of 0xFFFFFFFF with nothing behind it
    const Bytes big = cat({Bytes(4, std::byte{0}), Bytes{std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0}}, Bytes(4, std::byte{0xFF})});
    k = frame_ogg_comment_packet(OggCodec::Speex, sp(big));
    CHECK_FALSE(k.fields_complete);
}

// ---- every example of the builder

TEST_CASE("ogg headers: the identification and the comment packet of every builder example", "[ogg-headers]") {
    size_t checked_streams = 0;
    ob::for_each_example([&](const std::string& name, const ob::FileSpec& spec) {
        const ob::File file = ob::build_file(spec);
        INFO(name);
        for (const ob::BuiltStream& st : file.streams) {
            const Bytes& first = st.packets[0].data;
            const OggCodec codec = identify_ogg_codec(sp(first));
            // the bos page of the stream names the same codec
            const Bytes& bos_page = st.paged.pages[0];
            CHECK(identify_ogg_bos_page(sp(bos_page)) == codec);
            std::vector<std::string> problems;
            switch (st.spec.codec) {
                case ob::Codec::Vorbis: {
                    REQUIRE(codec == OggCodec::Vorbis);
                    const auto h = parse_vorbis_identification(sp(first), &problems);
                    REQUIRE(h);
                    CHECK(h->channels == st.spec.channels);
                    CHECK(h->sample_rate == st.spec.sample_rate);
                    CHECK(h->bitrate_nominal == st.spec.vorbis.bitrate_nominal);
                    CHECK(h->blocksize_0_exp == st.spec.vorbis.blocksize_0);
                    CHECK(h->blocksize_1_exp == st.spec.vorbis.blocksize_1);
                    CHECK(problems.empty());
                    break;
                }
                case ob::Codec::Opus: {
                    REQUIRE(codec == OggCodec::Opus);
                    const auto h = parse_opus_head(sp(first), &problems);
                    REQUIRE(h);
                    CHECK(h->channels == st.spec.channels);
                    CHECK(h->pre_skip == st.spec.opus.pre_skip);
                    CHECK(h->input_rate == st.spec.opus.input_rate);
                    CHECK(h->output_gain == st.spec.opus.output_gain);
                    CHECK(h->mapping_family == st.spec.opus.family);
                    CHECK(problems.empty());
                    break;
                }
                case ob::Codec::Flac: {
                    REQUIRE(codec == OggCodec::Flac);
                    const auto h = parse_ogg_flac_identification(sp(first), &problems);
                    REQUIRE(h);
                    CHECK(h->streaminfo.channels == st.spec.channels);
                    CHECK(h->streaminfo.sample_rate == st.spec.sample_rate);
                    CHECK(h->streaminfo.bits == st.spec.flac.bits_per_sample);
                    CHECK(h->header_packets == st.spec.flac_header_packets.value_or(static_cast<uint16_t>(1 + st.spec.flac_padding_blocks + st.spec.flac_native_pictures.size())));
                    CHECK(h->streaminfo.total_samples == st.spec.flac_total_samples.value_or(static_cast<uint64_t>(
                                                             st.spec.start_granule.value_or(0) +
                                                             static_cast<int64_t>(st.spec.packet_sizes.empty() ? st.spec.audio_packets : st.spec.packet_sizes.size()) * st.spec.samples_per_packet)));
                    break;
                }
                case ob::Codec::Speex: {
                    REQUIRE(codec == OggCodec::Speex);
                    const auto h = parse_speex_header(sp(first), &problems);
                    REQUIRE(h);
                    CHECK(h->channels == st.spec.channels);
                    CHECK(h->rate == st.spec.sample_rate);
                    CHECK(h->header_size == 80);
                    CHECK(problems.empty());
                    break;
                }
                case ob::Codec::Foreign:
                    CHECK(codec == OggCodec::Unknown);
                    CHECK(st.comment_packet < 0);
                    continue;
            }
            ++checked_streams;
            // the comment packet
            REQUIRE(st.comment_packet >= 0);
            const Bytes& pkt = st.packets[static_cast<size_t>(st.comment_packet)].data;
            const OggCodec c = codec;
            const OggCommentPacket k = frame_ogg_comment_packet(c, sp(pkt));
            REQUIRE(k.recognised);
            const Bytes data = ob::comment_data(st.spec.comment);
            CHECK(Bytes(k.payload.begin(), k.payload.end()) == data);
            CHECK(k.fields_complete);
            CHECK(k.framing_required == (c == OggCodec::Vorbis));
            CHECK(k.framing_bit_missing == (c == OggCodec::Vorbis && st.spec.framing == ob::Framing::Missing));
            CHECK(k.framing_bit_clear == (c == OggCodec::Vorbis && st.spec.framing == ob::Framing::Clear));
            const uint64_t expected_offset = c == OggCodec::Vorbis ? 7 : c == OggCodec::Opus ? 8 : c == OggCodec::Flac ? 4 : 0;
            CHECK(k.payload_offset == expected_offset);
            const uint64_t framing = (c == OggCodec::Vorbis && st.spec.framing != ob::Framing::Missing) ? 1 : 0;
            CHECK(k.trailing_offset == expected_offset + data.size() + framing);
            CHECK(k.trailing_size == st.spec.comment.trailing.size());
            // the pictures are fields of the payload
            CHECK((st.spec.comment.pictures.empty() || k.payload.size() > 60));
        }
    });
    CHECK(checked_streams >= 40u);
}
