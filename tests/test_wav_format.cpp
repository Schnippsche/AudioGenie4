// SPDX-License-Identifier: LGPL-2.1-or-later
// The `fmt ` chunk of WAVE.  Expected values come from the parameters of the builder and from the specifications (RIFF 1991, the 1994 update,
// mmreg.h), never from the parser; the GUIDs are literals from the Windows SDK header ksmedia.h.
#include "catch2/catch_amalgamated.hpp"

#include "formats/wav_format.hpp"
#include "support/riff_builder.hpp"

#include <array>

namespace rb = testsupport::riffb;
using ag4::ChunkOrder;
using ag4::Codec;

namespace {

std::optional<ag4::WavFormat> parse(const rb::Bytes& b, ChunkOrder order = ChunkOrder::Little) {
    return ag4::parse_wav_format(std::span<const std::byte>(b.data(), b.size()), order);
}
std::optional<ag4::WavFormat> parse(const rb::Chunk& c, ChunkOrder order = ChunkOrder::Little) { return parse(c.payload, order); }

using Guid = std::array<uint8_t, 16>;

// File order of the GUIDs of Windows SDK 10.0.26100.0, Include\10.0.26100.0\shared\ksmedia.h (STATIC_KSDATAFORMAT_SUBTYPE_*, built with
// DEFINE_WAVEFORMATEX_GUID): Data1 DWORD, Data2 WORD, Data3 WORD little endian, then Data4.
//   KSDATAFORMAT_SUBTYPE_PCM        {00000001-0000-0010-8000-00aa00389b71}
//   KSDATAFORMAT_SUBTYPE_IEEE_FLOAT {00000003-0000-0010-8000-00aa00389b71}
//   KSDATAFORMAT_SUBTYPE_ALAW       {00000006-0000-0010-8000-00aa00389b71}
//   KSDATAFORMAT_SUBTYPE_MULAW      {00000007-0000-0010-8000-00aa00389b71}
constexpr Guid kPcm = {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
constexpr Guid kFloat = {0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
constexpr Guid kALaw = {0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
constexpr Guid kMuLaw = {0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

void push(rb::Bytes& b, uint64_t v, int n, bool be) { rb::detail::put(b, v, n, be); }

// A WAVEFORMATEXTENSIBLE payload by hand, in either byte order; the GUID is given as its numeric members.
rb::Bytes extensible(bool be, uint16_t channels, uint32_t rate, uint16_t bits, uint16_t valid, uint32_t mask, uint32_t d1, uint16_t d2,
                     uint16_t d3, const std::array<uint8_t, 8>& d4, uint16_t cb_size = 22) {
    rb::Bytes b;
    push(b, 0xFFFE, 2, be);
    push(b, channels, 2, be);
    push(b, rate, 4, be);
    push(b, static_cast<uint64_t>(rate) * channels * (bits / 8), 4, be);
    push(b, channels * (bits / 8), 2, be);
    push(b, bits, 2, be);
    push(b, cb_size, 2, be);
    push(b, valid, 2, be);
    push(b, mask, 4, be);
    push(b, d1, 4, be);
    push(b, d2, 2, be);
    push(b, d3, 2, be);
    for (uint8_t x : d4) b.push_back(static_cast<std::byte>(x));
    return b;
}

constexpr std::array<uint8_t, 8> kTail = {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

}  // namespace

TEST_CASE("wav format: PCM, 16 bytes", "[wav][fmt]") {
    const auto f = parse(rb::fmt_pcm(2, 44100, 16));
    REQUIRE(f);
    CHECK(f->format_tag == 1);
    CHECK(f->channels == 2);
    CHECK(f->sample_rate == 44100);
    CHECK(f->avg_bytes_per_second == 44100u * 4);
    CHECK(f->block_align == 4);
    CHECK(f->bits_per_sample == 16);
    CHECK(f->valid_bits == 16);
    CHECK(f->channel_mask == 0);
    CHECK(f->effective_tag == 1);
    CHECK(f->mpeg_head_layer == 0);
    CHECK(f->codec == Codec::Pcm);
}

TEST_CASE("wav format: WAVEFORMATEX with cbSize 0 (18 bytes)", "[wav][fmt]") {
    const rb::Chunk c = rb::fmt_ex(1, 1, 22050, 22050, 1, 8, {});
    REQUIRE(c.payload.size() == 18);
    const auto f = parse(c);
    REQUIRE(f);
    CHECK(f->bits_per_sample == 8);
    CHECK(f->valid_bits == 8);
    CHECK(f->block_align == 1);
    CHECK(f->codec == Codec::Pcm);
}

TEST_CASE("wav format: IEEE float", "[wav][fmt]") {
    const auto f = parse(rb::fmt_pcm(2, 48000, 32, 3));
    REQUIRE(f);
    CHECK(f->format_tag == 3);
    CHECK(f->effective_tag == 3);
    CHECK(f->bits_per_sample == 32);
    CHECK(f->codec == Codec::PcmFloat);
}

TEST_CASE("wav format: extensible with the four GUIDs of ksmedia.h", "[wav][fmt][guid]") {
    struct Case { Guid guid; uint16_t tag; Codec codec; };
    const Case cases[] = {{kPcm, 1, Codec::Pcm}, {kFloat, 3, Codec::PcmFloat}, {kALaw, 6, Codec::ALaw}, {kMuLaw, 7, Codec::MuLaw}};
    for (const Case& k : cases) {
        INFO("tag " << k.tag);
        const auto f = parse(rb::fmt_extensible(6, 48000, 24, 20, 0x3F, k.guid));
        REQUIRE(f);
        CHECK(f->format_tag == 0xFFFE);
        CHECK(f->channels == 6);
        CHECK(f->bits_per_sample == 24);
        CHECK(f->valid_bits == 20);
        CHECK(f->channel_mask == 0x3F);
        CHECK(f->effective_tag == k.tag);
        CHECK(f->codec == k.codec);
    }
}

TEST_CASE("wav format: the builder's GUID is the one of ksmedia.h", "[wav][fmt][guid]") {
    CHECK(rb::ks_subformat(1) == kPcm);
    CHECK(rb::ks_subformat(3) == kFloat);
    CHECK(rb::ks_subformat(6) == kALaw);
    CHECK(rb::ks_subformat(7) == kMuLaw);
}

TEST_CASE("wav format: a GUID of another family has no tag", "[wav][fmt][guid]") {
    // Not the KSDATAFORMAT tail: the Data4 differs in its last byte.
    Guid other = kPcm;
    other[15] = 0x72;
    auto f = parse(rb::fmt_extensible(2, 44100, 16, 16, 3, other));
    REQUIRE(f);
    CHECK(f->effective_tag == 0);
    CHECK(f->codec == Codec::Other);
    // Data3 differs (the version nibble of a random GUID).
    other = kPcm;
    other[7] = 0x40;
    f = parse(rb::fmt_extensible(2, 44100, 16, 16, 3, other));
    REQUIRE(f);
    CHECK(f->effective_tag == 0);
    // Data2 differs.
    other = kPcm;
    other[5] = 0x01;
    f = parse(rb::fmt_extensible(2, 44100, 16, 16, 3, other));
    REQUIRE(f);
    CHECK(f->effective_tag == 0);
    // The high word of Data1 is not 0: not a format tag.
    other = kPcm;
    other[2] = 0x01;
    f = parse(rb::fmt_extensible(2, 44100, 16, 16, 3, other));
    REQUIRE(f);
    CHECK(f->effective_tag == 0);
    CHECK(f->codec == Codec::Other);
}

TEST_CASE("wav format: the tag in the GUID is a little endian WORD", "[wav][fmt][guid]") {
    Guid g = kPcm;
    g[0] = 0x55;   // 0x0055 as the first two bytes 55 00
    g[1] = 0x00;
    auto f = parse(rb::fmt_extensible(2, 44100, 0, 0, 0, g));
    REQUIRE(f);
    CHECK(f->effective_tag == 0x0055);
    CHECK(f->codec == Codec::Mp3);
    g[0] = 0x61;   // bytes 61 01 -> 0x0161 (WMA); swapped it would be 0x6101
    g[1] = 0x01;
    f = parse(rb::fmt_extensible(2, 44100, 16, 16, 0, g));
    REQUIRE(f);
    CHECK(f->effective_tag == 0x0161);
    CHECK(f->codec == Codec::Wma);
}

TEST_CASE("wav format: extensible without a usable extension", "[wav][fmt]") {
    // cbSize 22 but only 10 bytes of the extension present: the extension is ignored, the common fields kept.
    rb::Bytes b = extensible(false, 2, 44100, 16, 16, 3, 1, 0, 0x10, kTail);
    b.resize(18 + 10);
    auto f = parse(b);
    REQUIRE(f);
    CHECK(f->format_tag == 0xFFFE);
    CHECK(f->channels == 2);
    CHECK(f->effective_tag == 0);
    CHECK(f->codec == Codec::Other);
    CHECK(f->channel_mask == 0);
    CHECK(f->valid_bits == 16);

    // cbSize 8 (too small for the extensible extension) with the 8 bytes present.
    b = extensible(false, 2, 44100, 16, 16, 3, 1, 0, 0x10, kTail, 8);
    b.resize(18 + 8);
    f = parse(b);
    REQUIRE(f);
    CHECK(f->effective_tag == 0);
    CHECK(f->codec == Codec::Other);

    // 0xFFFE with only the 16 bytes.
    rb::Bytes c = extensible(false, 2, 44100, 16, 16, 3, 1, 0, 0x10, kTail);
    c.resize(16);
    f = parse(c);
    REQUIRE(f);
    CHECK(f->effective_tag == 0);
    CHECK(f->codec == Codec::Other);
}

TEST_CASE("wav format: extensible with cbSize larger than 22", "[wav][fmt]") {
    rb::Bytes b = extensible(false, 2, 44100, 16, 16, 3, 1, 0, 0x10, kTail, 26);
    b.insert(b.end(), 4, std::byte{0x77});
    const auto f = parse(b);
    REQUIRE(f);
    CHECK(f->effective_tag == 1);
    CHECK(f->codec == Codec::Pcm);
}

TEST_CASE("wav format: MPEG1WAVEFORMAT head layer", "[wav][fmt][mpeg]") {
    struct Case { uint16_t layer; Codec codec; };
    const Case cases[] = {{1, Codec::Mp1}, {2, Codec::Mp2}, {4, Codec::Mp3}, {6, Codec::Other}, {0, Codec::Other}, {3, Codec::Other}};
    for (const Case& k : cases) {
        INFO("layer " << k.layer);
        const rb::Chunk c = rb::fmt_mpeg1(2, 44100, 16000, k.layer);
        REQUIRE(c.payload.size() == 40);
        const auto f = parse(c);
        REQUIRE(f);
        CHECK(f->format_tag == 0x0050);
        CHECK(f->effective_tag == 0x0050);
        CHECK(f->mpeg_head_layer == k.layer);
        CHECK(f->channels == 2);
        CHECK(f->sample_rate == 44100);
        CHECK(f->avg_bytes_per_second == 16000);
        CHECK(f->codec == k.codec);
    }
}

TEST_CASE("wav format: MPEG1WAVEFORMAT with a truncated extension", "[wav][fmt][mpeg]") {
    rb::Bytes b = rb::fmt_mpeg1(2, 44100, 16000, 2).payload;
    b.resize(30);   // cbSize 22 declared, 12 bytes present: ignored
    const auto f = parse(b);
    REQUIRE(f);
    CHECK(f->mpeg_head_layer == 0);
    CHECK(f->codec == Codec::Other);
}

TEST_CASE("wav format: MPEGLAYER3WAVEFORMAT", "[wav][fmt][mpeg]") {
    const rb::Chunk c = rb::fmt_mpeg3(2, 44100, 16000);
    REQUIRE(c.payload.size() == 30);
    const auto f = parse(c);
    REQUIRE(f);
    CHECK(f->format_tag == 0x0055);
    CHECK(f->mpeg_head_layer == 0);
    CHECK(f->bits_per_sample == 0);
    CHECK(f->avg_bytes_per_second == 16000);
    CHECK(f->codec == Codec::Mp3);
}

TEST_CASE("wav format: RIFX reads big endian fields", "[wav][fmt][rifx]") {
    auto f = parse(rb::fmt_pcm(2, 44100, 16, 1, true).payload, ChunkOrder::Big);
    REQUIRE(f);
    CHECK(f->channels == 2);
    CHECK(f->sample_rate == 44100);
    CHECK(f->avg_bytes_per_second == 44100u * 4);
    CHECK(f->block_align == 4);
    CHECK(f->bits_per_sample == 16);
    CHECK(f->codec == Codec::Pcm);
    // The same bytes read as little endian do not give 2 channels.
    f = parse(rb::fmt_pcm(2, 44100, 16, 1, true).payload, ChunkOrder::Little);
    CHECK((!f || f->channels != 2));
}

TEST_CASE("wav format: RIFX extensible, the GUID's integers are big endian (assumption)", "[wav][fmt][rifx][guid]") {
    // Data1 = 3, Data2 = 0, Data3 = 0x0010 as integers, each big endian in RIFX.
    const rb::Bytes b = extensible(true, 2, 48000, 32, 24, 3, 3, 0x0000, 0x0010, kTail);
    const auto f = parse(b, ChunkOrder::Big);
    REQUIRE(f);
    CHECK(f->format_tag == 0xFFFE);
    CHECK(f->valid_bits == 24);
    CHECK(f->channel_mask == 3);
    CHECK(f->effective_tag == 3);
    CHECK(f->codec == Codec::PcmFloat);
    // Data3 stored little endian (10 00) in a RIFX file is 0x1000: not the family.
    rb::Bytes le_data3 = b;
    le_data3[18 + 6 + 6] = std::byte{0x10};
    le_data3[18 + 6 + 7] = std::byte{0x00};
    const auto g = parse(le_data3, ChunkOrder::Big);
    REQUIRE(g);
    CHECK(g->effective_tag == 0);
}

TEST_CASE("wav format: too short or empty", "[wav][fmt]") {
    rb::Bytes b = rb::fmt_pcm(2, 44100, 16).payload;
    b.resize(13);
    CHECK_FALSE(parse(b));
    CHECK_FALSE(parse(rb::Bytes{}));
    CHECK_FALSE(parse(rb::fmt_pcm(0, 44100, 16)));
    CHECK_FALSE(parse(rb::fmt_pcm(2, 0, 16)));
}

TEST_CASE("wav format: 14 bytes, no bits per sample", "[wav][fmt]") {
    rb::Bytes b = rb::fmt_pcm(2, 44100, 16).payload;
    b.resize(14);
    auto f = parse(b);
    REQUIRE(f);
    CHECK(f->bits_per_sample == 0);
    CHECK(f->valid_bits == 0);
    CHECK(f->channels == 2);
    CHECK(f->codec == Codec::Pcm);
    b.resize(15);   // a half word of bits is no bits
    f = parse(b);
    REQUIRE(f);
    CHECK(f->bits_per_sample == 0);
}

TEST_CASE("wav format: cbSize past the payload keeps the common fields", "[wav][fmt]") {
    rb::Bytes b = rb::fmt_ex(0x0050, 2, 44100, 16000, 1, 0, rb::Bytes(4, std::byte{0x02})).payload;
    b[16] = std::byte{0xFF};   // cbSize 0xFFFF (little endian) instead of 4
    b[17] = std::byte{0xFF};
    const auto f = parse(b);
    REQUIRE(f);
    CHECK(f->channels == 2);
    CHECK(f->sample_rate == 44100);
    CHECK(f->mpeg_head_layer == 0);   // the extension is ignored
    CHECK(f->codec == Codec::Other);
    // cbSize 5 with 4 bytes present.
    b[16] = std::byte{5};
    b[17] = std::byte{0};
    const auto g = parse(b);
    REQUIRE(g);
    CHECK(g->mpeg_head_layer == 0);
}

TEST_CASE("wav format: unknown bytes at the end are ignored", "[wav][fmt]") {
    rb::Bytes b = rb::fmt_pcm(1, 8000, 16).payload;
    b.insert(b.end(), 7, std::byte{0x5A});   // cbSize reads as 0x5A5A: past the payload, ignored
    const auto f = parse(b);
    REQUIRE(f);
    CHECK(f->bits_per_sample == 16);
    CHECK(f->codec == Codec::Pcm);
}

TEST_CASE("wav format: codec_of", "[wav][fmt][codec]") {
    CHECK(ag4::codec_of(0x0001, 0) == Codec::Pcm);
    CHECK(ag4::codec_of(0x0003, 0) == Codec::PcmFloat);
    CHECK(ag4::codec_of(0x0006, 0) == Codec::ALaw);
    CHECK(ag4::codec_of(0x0007, 0) == Codec::MuLaw);
    CHECK(ag4::codec_of(0x0002, 0) == Codec::Adpcm);
    CHECK(ag4::codec_of(0x0011, 0) == Codec::Adpcm);
    CHECK(ag4::codec_of(0x0050, 1) == Codec::Mp1);
    CHECK(ag4::codec_of(0x0050, 2) == Codec::Mp2);
    CHECK(ag4::codec_of(0x0050, 4) == Codec::Mp3);
    CHECK(ag4::codec_of(0x0050, 0) == Codec::Other);
    CHECK(ag4::codec_of(0x0050, 6) == Codec::Other);
    CHECK(ag4::codec_of(0x0050, 8) == Codec::Other);
    CHECK(ag4::codec_of(0x0055, 0) == Codec::Mp3);
    CHECK(ag4::codec_of(0x2000, 0) == Codec::Ac3);
    CHECK(ag4::codec_of(0x0161, 0) == Codec::Wma);
    CHECK(ag4::codec_of(0x0162, 0) == Codec::WmaPro);
    CHECK(ag4::codec_of(0x0163, 0) == Codec::WmaLossless);
    CHECK(ag4::codec_of(0, 0) == Codec::Other);
    CHECK(ag4::codec_of(0x1234, 0) == Codec::Other);
    CHECK(ag4::codec_of(0x0055, 1) == Codec::Mp3);   // the head layer matters for 0x0050 only
}

TEST_CASE("wav format: is_uncompressed", "[wav][fmt][codec]") {
    for (uint16_t v = 0; v <= static_cast<uint16_t>(Codec::Musepack); ++v) {
        const Codec c = static_cast<Codec>(v);
        const bool expected = c == Codec::Pcm || c == Codec::PcmFloat || c == Codec::ALaw || c == Codec::MuLaw;
        INFO("codec " << v);
        CHECK(ag4::is_uncompressed(c) == expected);
    }
    CHECK_FALSE(ag4::is_uncompressed(Codec::Adpcm));
    CHECK_FALSE(ag4::is_uncompressed(Codec::Mp3));
    CHECK_FALSE(ag4::is_uncompressed(Codec::Unknown));
}
