// SPDX-License-Identifier: LGPL-2.1-or-later
// The FLAC frame unit against RFC 9639: the check values of the two CRCs (section 9.1.8 and 9.3, Appendix D), every row of the tables 14-17
// (9.1.1-9.1.4), the coded number of 9.1.5 at every length, the forbidden patterns of Table 1, and the search for the last frame header on
// streams from the builder (tests/support/flac_builder.hpp, which is itself checked against ffprobe and libFLAC).  The expected values come from
// the RFC and from the parameters given to the builder, never from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/flac_frame.hpp"
#include "io/source.hpp"
#include "support/flac_builder.hpp"

#include <initializer_list>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace fb = testsupport::flacb;
using ag4::FlacFrameHeader;
using ag4::FlacStreamValues;

namespace {

fb::Bytes bytes_of(std::initializer_list<unsigned> values) {
    fb::Bytes b;
    for (unsigned v : values) b.push_back(static_cast<std::byte>(v));
    return b;
}

fb::Bytes text_bytes(const std::string& s) {
    fb::Bytes b;
    fb::detail::put_text(b, s);
    return b;
}

// A frame header: the sync code, the blocking strategy, the bytes 2 and 3 and `rest` (coded number and uncommon values), then the CRC-8 (from the
// builder's bitwise function).
fb::Bytes header(bool variable, unsigned byte2, unsigned byte3, const fb::Bytes& rest) {
    fb::Bytes h = bytes_of({0xFF, variable ? 0xF9u : 0xF8u, byte2, byte3});
    fb::detail::append(h, rest);
    h.push_back(static_cast<std::byte>(fb::crc8(h)));
    return h;
}

// 44.1 kHz, independent stereo, 16 bits: a header with the given block size code (byte 2 = code << 4 | 9) and extra bytes behind the number 0.
fb::Bytes with_block_code(unsigned code, const fb::Bytes& uncommon = {}) {
    fb::Bytes rest = bytes_of({0x00});
    fb::detail::append(rest, uncommon);
    return header(false, (code << 4) | 9u, 0x18, rest);
}
// 4096 samples per block, independent stereo, 16 bits, the given sample rate code (byte 2 = 0xC0 | code), frame number 0.
fb::Bytes with_rate_code(unsigned code, const fb::Bytes& uncommon = {}) {
    fb::Bytes rest = bytes_of({0x00});
    fb::detail::append(rest, uncommon);
    return header(false, 0xC0u | code, 0x18, rest);
}
fb::Bytes with_channel_code(unsigned code) { return header(false, 0xC9, (code << 4) | 0x08u, bytes_of({0x00})); }
fb::Bytes with_depth_code(unsigned code) { return header(false, 0xC9, 0x10u | (code << 1), bytes_of({0x00})); }

FlacStreamValues values_of(const fb::StreamInfo& si) {
    FlacStreamValues v;
    v.sample_rate = si.rate;
    v.bits = static_cast<uint8_t>(si.bits);
    v.channels = static_cast<uint8_t>(si.channels);
    v.min_block = static_cast<uint16_t>(si.min_block);
    v.max_block = static_cast<uint16_t>(si.max_block);
    return v;
}

ag4::Budget make_budget() { return ag4::Budget(ag4::Limits{}); }

const FlacStreamValues kNone{};

std::optional<FlacFrameHeader> parse(const fb::Bytes& b, const FlacStreamValues& s = kNone) { return ag4::parse_flac_frame_header(b, s); }

// A mono 16-bit fixed block stream of `frames` frames of 16 samples (frame numbers 0.., coded number up to two bytes).
fb::Audio mono_audio(size_t frames) {
    fb::StreamSpec spec;
    spec.channels = 1;
    spec.bits = 16;
    spec.block_size = 16;
    spec.total_samples = 16 * frames;
    return fb::audio(spec);
}

}  // namespace

// ---- the checksums

TEST_CASE("the CRCs give the published check values", "[flac-frame]") {
    const fb::Bytes nine = text_bytes("123456789");
    CHECK(ag4::flac_crc8(nine) == 0xF4);      // CRC-8/SMBUS: poly 0x07, init 0, no reflection
    CHECK(ag4::flac_crc16(nine) == 0xFEE8);   // CRC-16/UMTS: poly 0x8005, init 0, no reflection
    CHECK(ag4::flac_crc8({}) == 0);
    CHECK(ag4::flac_crc16({}) == 0);
    // the continuation over pieces
    const uint16_t part = ag4::flac_crc16(std::span<const std::byte>(nine).first(4));
    CHECK(ag4::flac_crc16_update(part, std::span<const std::byte>(nine).subspan(4)) == 0xFEE8);
}

TEST_CASE("the table driven CRCs equal the bitwise ones of the builder", "[flac-frame]") {
    std::mt19937 rng(20261010);
    for (int i = 0; i < 1000; ++i) {
        fb::Bytes data(rng() % 300);
        for (std::byte& b : data) b = static_cast<std::byte>(rng() & 0xFF);
        CAPTURE(i, data.size());
        CHECK(ag4::flac_crc8(data) == fb::crc8(data));
        CHECK(ag4::flac_crc16(data) == fb::crc16(data));
        const size_t cut = data.empty() ? 0 : rng() % data.size();
        const uint16_t head = ag4::flac_crc16(std::span<const std::byte>(data).first(cut));
        CHECK(ag4::flac_crc16_update(head, std::span<const std::byte>(data).subspan(cut)) == fb::crc16(data));
    }
}

// ---- the examples of RFC 9639 Appendix D

TEST_CASE("the frame headers of the RFC 9639 examples", "[flac-frame]") {
    // D.1: "fff8 6918 00 00 bf": block size code 6 with the value 0 (one sample), 44.1 kHz, stereo, 16 bits, frame number 0
    auto h = parse(bytes_of({0xFF, 0xF8, 0x69, 0x18, 0x00, 0x00, 0xBF}));
    REQUIRE(h);
    CHECK(h->block_size == 1);
    CHECK(h->sample_rate == 44100);
    CHECK(h->channels == 2);
    CHECK(h->channel_code == 1);
    CHECK(h->bits == 16);
    CHECK(h->number == 0);
    CHECK(h->length == 7);
    CHECK_FALSE(h->variable);
    // D.2 frame 1: block size 16, side-right, frame number 0
    h = parse(bytes_of({0xFF, 0xF8, 0x69, 0x98, 0x00, 0x0F, 0x99}));
    REQUIRE(h);
    CHECK(h->block_size == 16);
    CHECK(h->channel_code == 9);
    CHECK(h->channels == 2);
    CHECK(h->first_sample == 0);
    // D.2 frame 2: block size 3, independent stereo, frame number 1
    h = parse(bytes_of({0xFF, 0xF8, 0x69, 0x18, 0x01, 0x02, 0xA4}));
    REQUIRE(h);
    CHECK(h->block_size == 3);
    CHECK(h->number == 1);
    CHECK(h->first_sample == 3);   // no STREAMINFO values: the frame's own block size
    // D.3: 24 samples, 32 kHz, mono, 8 bits
    h = parse(bytes_of({0xFF, 0xF8, 0x68, 0x02, 0x00, 0x17, 0xE9}));
    REQUIRE(h);
    CHECK(h->block_size == 24);
    CHECK(h->sample_rate == 32000);
    CHECK(h->channels == 1);
    CHECK(h->bits == 8);
    // the CRC-8 of each is checked: a changed last byte is refused
    CHECK_FALSE(parse(bytes_of({0xFF, 0xF8, 0x68, 0x02, 0x00, 0x17, 0xE8})));
}

// ---- table 14: block size

TEST_CASE("table 14: every block size code", "[flac-frame]") {
    const std::pair<unsigned, uint32_t> rows[] = {{1, 192},  {2, 576},  {3, 1152}, {4, 2304},  {5, 4608},   {8, 256},
                                                  {9, 512},  {10, 1024}, {11, 2048}, {12, 4096}, {13, 8192}, {14, 16384}, {15, 32768}};
    for (auto [code, size] : rows) {
        CAPTURE(code);
        const auto h = parse(with_block_code(code));
        REQUIRE(h);
        CHECK(h->block_size == size);
        CHECK(h->length == 6);
    }
    CHECK_FALSE(parse(with_block_code(0)));   // reserved
}

TEST_CASE("table 14: the uncommon block sizes are the stored value plus one", "[flac-frame]") {
    const std::pair<unsigned, uint32_t> eight[] = {{0, 1}, {1, 2}, {15, 16}, {16, 17}, {254, 255}, {255, 256}};
    for (auto [stored, size] : eight) {
        CAPTURE(stored);
        const auto h = parse(with_block_code(6, bytes_of({stored})));
        REQUIRE(h);
        CHECK(h->block_size == size);
        CHECK(h->length == 7);
    }
    const std::pair<unsigned, uint32_t> sixteen[] = {{0, 1}, {255, 256}, {256, 257}, {999, 1000}, {4095, 4096}, {65534, 65535}};
    for (auto [stored, size] : sixteen) {
        CAPTURE(stored);
        const auto h = parse(with_block_code(7, bytes_of({stored >> 8, stored & 0xFF})));
        REQUIRE(h);
        CHECK(h->block_size == size);
        CHECK(h->length == 8);
    }
    // 9.1.6: the stored value 65535 (a block size of 65536) is forbidden
    CHECK_FALSE(parse(with_block_code(7, bytes_of({0xFF, 0xFF}))));
}

// ---- table 15: sample rate

TEST_CASE("table 15: every sample rate code", "[flac-frame]") {
    const std::pair<unsigned, uint32_t> rows[] = {{1, 88200}, {2, 176400}, {3, 192000}, {4, 8000},  {5, 16000},  {6, 22050},
                                                  {7, 24000}, {8, 32000},  {9, 44100},  {10, 48000}, {11, 96000}};
    for (auto [code, rate] : rows) {
        CAPTURE(code);
        const auto h = parse(with_rate_code(code));
        REQUIRE(h);
        CHECK(h->sample_rate == rate);
        CHECK(h->length == 6);
    }
    CHECK_FALSE(parse(with_rate_code(15)));   // forbidden
}

TEST_CASE("table 15: the 8-bit kHz, 16-bit Hz and 16-bit Hz/10 forms", "[flac-frame]") {
    const std::pair<unsigned, uint32_t> khz[] = {{0, 0}, {1, 1000}, {44, 44000}, {255, 255000}};
    for (auto [stored, rate] : khz) {
        const auto h = parse(with_rate_code(12, bytes_of({stored})));
        REQUIRE(h);
        CHECK(h->sample_rate == rate);
        CHECK(h->length == 7);
    }
    const std::pair<unsigned, uint32_t> hz[] = {{1, 1}, {7350, 7350}, {11025, 11025}, {65535, 65535}};
    for (auto [stored, rate] : hz) {
        const auto h = parse(with_rate_code(13, bytes_of({stored >> 8, stored & 0xFF})));
        REQUIRE(h);
        CHECK(h->sample_rate == rate);
        CHECK(h->length == 8);
    }
    const std::pair<unsigned, uint32_t> tens[] = {{1, 10}, {7001, 70010}, {65535, 655350}};
    for (auto [stored, rate] : tens) {
        const auto h = parse(with_rate_code(14, bytes_of({stored >> 8, stored & 0xFF})));
        REQUIRE(h);
        CHECK(h->sample_rate == rate);
        CHECK(h->length == 8);
    }
}

TEST_CASE("table 15: code 0b0000 takes the sample rate from STREAMINFO, or the header is refused", "[flac-frame]") {
    FlacStreamValues s;
    s.sample_rate = 123456;
    const auto h = parse(with_rate_code(0), s);
    REQUIRE(h);
    CHECK(h->sample_rate == 123456);
    CHECK(h->length == 6);
    CHECK_FALSE(parse(with_rate_code(0)));
    CHECK_FALSE(parse(with_rate_code(0), FlacStreamValues{.bits = 16}));
}

// ---- table 16: channel assignment

TEST_CASE("table 16: every channel assignment code", "[flac-frame]") {
    for (unsigned code = 0; code <= 7; ++code) {
        const auto h = parse(with_channel_code(code));
        REQUIRE(h);
        CHECK(h->channels == code + 1);
        CHECK(h->channel_code == code);
    }
    for (unsigned code = 8; code <= 10; ++code) {   // left/side, side/right, mid/side
        const auto h = parse(with_channel_code(code));
        REQUIRE(h);
        CHECK(h->channels == 2);
        CHECK(h->channel_code == code);
    }
    for (unsigned code = 11; code <= 15; ++code) {
        CAPTURE(code);
        CHECK_FALSE(parse(with_channel_code(code)));   // reserved
    }
}

// ---- table 17: bit depth

TEST_CASE("table 17: every bit depth code", "[flac-frame]") {
    const std::pair<unsigned, unsigned> rows[] = {{1, 8}, {2, 12}, {4, 16}, {5, 20}, {6, 24}, {7, 32}};
    for (auto [code, bits] : rows) {
        CAPTURE(code);
        const auto h = parse(with_depth_code(code));
        REQUIRE(h);
        CHECK(h->bits == bits);
    }
    CHECK_FALSE(parse(with_depth_code(3)));   // reserved
    FlacStreamValues s;
    s.bits = 18;
    const auto h = parse(with_depth_code(0), s);
    REQUIRE(h);
    CHECK(h->bits == 18);
    CHECK_FALSE(parse(with_depth_code(0)));
    CHECK_FALSE(parse(with_depth_code(0), FlacStreamValues{.sample_rate = 44100}));
}

// ---- the other forbidden patterns of Table 1

TEST_CASE("the sync code, the reserved bit and short input", "[flac-frame]") {
    const fb::Bytes good = header(false, 0xC9, 0x18, bytes_of({0x00}));
    REQUIRE(parse(good));
    for (unsigned b0 : {0x00u, 0xFEu, 0x7Fu}) {
        fb::Bytes b = good;
        b[0] = static_cast<std::byte>(b0);
        CHECK_FALSE(parse(b));
    }
    for (unsigned b1 : {0xF0u, 0xF6u, 0xFAu, 0xFCu, 0xFEu, 0xFFu, 0x78u}) {
        fb::Bytes b = good;
        b[1] = static_cast<std::byte>(b1);
        b.back() = static_cast<std::byte>(fb::crc8(b, 0, b.size() - 1));
        CAPTURE(b1);
        CHECK_FALSE(parse(b));
    }
    // the reserved bit (the last bit of byte 3) set, with a CRC-8 that matches
    CHECK_FALSE(parse(header(false, 0xC9, 0x19, bytes_of({0x00}))));
    // every prefix is refused
    for (size_t n = 0; n < good.size(); ++n) {
        CAPTURE(n);
        CHECK_FALSE(ag4::parse_flac_frame_header(std::span<const std::byte>(good).first(n), kNone));
    }
    // every wrong CRC-8
    for (unsigned crc = 0; crc < 256; ++crc) {
        fb::Bytes b = good;
        b.back() = static_cast<std::byte>(crc);
        CHECK(parse(b).has_value() == (crc == fb::crc8(good, 0, good.size() - 1)));
    }
    // bytes after the header do not matter
    fb::Bytes longer = good;
    longer.insert(longer.end(), 40, std::byte{0xFF});
    const auto h = parse(longer);
    REQUIRE(h);
    CHECK(h->length == good.size());
}

// ---- 9.1.5: the coded number

TEST_CASE("the coded number: every length and boundary", "[flac-frame]") {
    struct Row {
        uint64_t value;
        unsigned length;
    };
    const Row rows[] = {{0, 1},          {0x7F, 1},       {0x80, 2},       {0x7FF, 2},       {0x800, 3},         {0xFFFF, 3},        {0x10000, 4},
                        {0x1FFFFF, 4},   {0x200000, 5},   {0x3FFFFFF, 5},  {0x4000000, 6},   {0x7FFFFFFF, 6},    {0x80000000ull, 7}, {51000000000ull, 7},
                        {0xFFFFFFFFFull, 7}};
    for (const Row& r : rows) {
        CAPTURE(r.value);
        // a variable block size stream: the number is a sample number, up to 36 bits
        const auto v = parse(header(true, 0xC9, 0x18, fb::encode_number(r.value)));
        REQUIRE(v);
        CHECK(v->number == r.value);
        CHECK(v->first_sample == r.value);
        CHECK(v->length == 4 + r.length + 1);
        CHECK(v->variable);
        // a fixed block size stream: a frame number, up to 31 bits (a 7-byte form is always 2^31 or more)
        const auto f = parse(header(false, 0xC9, 0x18, fb::encode_number(r.value)));
        CHECK(f.has_value() == (r.value <= 0x7FFFFFFF));
        if (f) CHECK(f->number == r.value);
    }
    // the example of 9.1.5
    const auto e = parse(header(true, 0xC9, 0x18, bytes_of({0xFE, 0xAF, 0x9F, 0xB5, 0xA3, 0xB8, 0x80})));
    REQUIRE(e);
    CHECK(e->number == 51000000000ull);
}

TEST_CASE("the coded number: invalid forms are refused", "[flac-frame]") {
    const std::vector<fb::Bytes> bad = {
        bytes_of({0x80}),                                     // a continuation byte as the first byte
        bytes_of({0xBF}),
        bytes_of({0xFF}),                                     // the first byte 0xFF is forbidden
        bytes_of({0xC2, 0x00}),                               // a wrong continuation
        bytes_of({0xC2, 0xC0}),
        bytes_of({0xE0, 0xA0, 0x00}),
        bytes_of({0xE0, 0x00, 0x80}),
        bytes_of({0xFE, 0x82, 0x80, 0x80, 0x80, 0x80, 0x40}),
        bytes_of({0xFE, 0xC2, 0x80, 0x80, 0x80, 0x80, 0x80}),
    };
    for (size_t i = 0; i < bad.size(); ++i) {
        CAPTURE(i);
        CHECK_FALSE(parse(header(true, 0xC9, 0x18, bad[i])));
        CHECK_FALSE(parse(header(false, 0xC9, 0x18, bad[i])));
    }
    // bytes that end inside the coded number
    for (size_t keep = 1; keep < 7; ++keep) {
        const fb::Bytes number = fb::encode_number(0xFFFFFFFFFull);
        fb::Bytes h = bytes_of({0xFF, 0xF9, 0xC9, 0x18});
        h.reserve(h.size() + keep);   // GCC 15 -O3 -Warray-bounds false positive with insert on a small vector
        h.insert(h.end(), number.begin(), number.begin() + static_cast<std::ptrdiff_t>(keep));
        CHECK_FALSE(parse(h));
    }
    // overlong forms are refused (RFC 9639 9.1.5 follows RFC 3629 section 3), even with a matching CRC-8: the smallest value of each length
    // is accepted, the largest value of the next shorter length written in the longer form is not
    CHECK_FALSE(parse(header(true, 0xC9, 0x18, bytes_of({0xC0, 0x80}))));                               // 0 in two bytes
    CHECK(parse(header(true, 0xC9, 0x18, bytes_of({0xC2, 0x80}))));                                     // 0x80, the smallest two-byte value
    CHECK_FALSE(parse(header(true, 0xC9, 0x18, bytes_of({0xE0, 0x9F, 0xBF}))));                         // 0x7FF in three bytes
    CHECK_FALSE(parse(header(true, 0xC9, 0x18, bytes_of({0xF0, 0x8F, 0xBF, 0xBF}))));                   // 0xFFFF in four bytes
    CHECK_FALSE(parse(header(true, 0xC9, 0x18, bytes_of({0xF8, 0x87, 0xBF, 0xBF, 0xBF}))));             // 0x1FFFFF in five bytes
    CHECK_FALSE(parse(header(true, 0xC9, 0x18, bytes_of({0xFC, 0x83, 0xBF, 0xBF, 0xBF, 0xBF}))));       // 0x3FFFFFF in six bytes
    CHECK_FALSE(parse(header(true, 0xC9, 0x18, bytes_of({0xFE, 0x81, 0xBF, 0xBF, 0xBF, 0xBF, 0xBF}))));  // 0x7FFFFFFF in seven bytes
    CHECK(parse(header(true, 0xC9, 0x18, bytes_of({0xFE, 0x82, 0x80, 0x80, 0x80, 0x80, 0x80}))));        // 0x80000000, the smallest seven-byte value
}

TEST_CASE("the order of the header fields and the first sample", "[flac-frame]") {
    // number 300 (two bytes C4 AC), block size 1000 (16-bit form), sample rate 11025 (16-bit Hz form): RFC 9.1.5-9.1.7 order, as the builder writes it
    const auto h = parse(header(false, 0x7D, 0x02, bytes_of({0xC4, 0xAC, 0x03, 0xE7, 0x2B, 0x11})));
    REQUIRE(h);
    CHECK(h->number == 300);
    CHECK(h->block_size == 1000);
    CHECK(h->sample_rate == 11025);
    CHECK(h->channels == 1);
    CHECK(h->bits == 8);
    CHECK(h->length == 11);
    // first_sample: fixed block size, the frame number times the fixed block size of STREAMINFO ...
    FlacStreamValues s;
    s.min_block = s.max_block = 4096;
    CHECK(h->first_sample == 300 * 1000);   // the default: no STREAMINFO values
    const auto fixed = parse(header(false, 0x7D, 0x02, bytes_of({0xC4, 0xAC, 0x03, 0xE7, 0x2B, 0x11})), s);
    REQUIRE(fixed);
    CHECK(fixed->first_sample == 300 * 4096);
    // ... but only when the minimum equals the maximum
    s.min_block = 1000;
    s.max_block = 4096;
    CHECK(parse(header(false, 0x7D, 0x02, bytes_of({0xC4, 0xAC, 0x03, 0xE7, 0x2B, 0x11})), s)->first_sample == 300 * 1000);
    // a variable block size stream: the sample number
    s.min_block = s.max_block = 4096;
    CHECK(parse(header(true, 0xC9, 0x18, fb::encode_number(123456)), s)->first_sample == 123456);
}

// ---- find_last_flac_frame

TEST_CASE("find_last_flac_frame finds the last frame of fixed and variable streams of 300 frames", "[flac-frame]") {
    for (bool variable : {false, true}) {
        CAPTURE(variable);
        fb::Audio a;
        if (variable) {
            fb::StreamSpec spec;
            spec.channels = 1;
            spec.bits = 16;
            for (unsigned i = 0; i < 300; ++i) spec.block_sizes.push_back(16 + (i * 7) % 50);
            a = fb::audio(spec);
        } else {
            a = mono_audio(300);
        }
        REQUIRE(a.frame_offsets.size() == 300);
        const fb::Bytes file = fb::stream_of(a, {fb::padding(5)});
        const uint64_t base = file.size() - a.frames.size();
        const FlacStreamValues s = values_of(a.info);
        const ag4::MemorySource mem(file);
        const ag4::CountingSource src(mem);
        const auto first = ag4::parse_flac_frame_header(std::span<const std::byte>(file).subspan(static_cast<size_t>(base)), s);
        REQUIRE(first);
        auto budget = make_budget();
        const auto last = ag4::find_last_flac_frame(src, base, file.size(), *first, s, 1 << 20, budget);
        REQUIRE(last);
        CHECK(last->offset == base + a.frame_offsets.back());
        CHECK(last->header.variable == variable);
        CHECK(last->header.length > 0);
        const uint64_t samples_before = a.samples[0].size() - last->header.block_size;   // the last frame holds the final block
        CHECK(last->header.first_sample == samples_before);
        CHECK(last->header.number == (variable ? samples_before : 299));
        CHECK(src.calls() <= 2);   // blocks, not bytes
    }
}

TEST_CASE("find_last_flac_frame: a single frame is its own last frame", "[flac-frame]") {
    const fb::Audio a = mono_audio(1);
    const fb::Bytes file = fb::stream_of(a);
    const uint64_t base = file.size() - a.frames.size();
    const FlacStreamValues s = values_of(a.info);
    const ag4::MemorySource src(file);
    const auto first = ag4::parse_flac_frame_header(std::span<const std::byte>(file).subspan(static_cast<size_t>(base)), s);
    REQUIRE(first);
    auto budget = make_budget();
    const auto last = ag4::find_last_flac_frame(src, base, file.size(), *first, s, 1 << 20, budget);
    REQUIRE(last);
    CHECK(last->offset == base);
    // nothing after the range begins
    CHECK_FALSE(ag4::find_last_flac_frame(src, base + 1, file.size(), *first, s, 1 << 20, budget));
    CHECK_FALSE(ag4::find_last_flac_frame(src, file.size(), file.size(), *first, s, 1 << 20, budget));
}

TEST_CASE("find_last_flac_frame ignores a false sync whose CRC-8 fails, takes one whose CRC-8 holds", "[flac-frame]") {
    // The last frame is a mono 16-bit VERBATIM frame of 16 samples; its first three samples are 0xFFF8, 0x9908 and (0x00 << 8 | crc), so that
    // the data contain FF F8 99 08 00 <crc>: a header of block size 512, 44.1 kHz, mono, 16 bits, frame number 0 inside the frame.
    auto build = [](bool good_crc) {
        fb::Audio a = mono_audio(3);
        fb::Bytes fake = bytes_of({0xFF, 0xF8, 0x99, 0x08, 0x00});
        const unsigned crc = fb::crc8(fake) ^ (good_crc ? 0u : 1u);
        fb::FrameSpec f;
        f.number = 2;
        f.channels_code = 0;
        f.bits = 16;
        f.samples = fb::pcm_samples(1, 16, 16, 32);
        f.samples[0][0] = static_cast<int16_t>(0xFFF8);
        f.samples[0][1] = static_cast<int16_t>(0x9908);
        f.samples[0][2] = static_cast<int32_t>(crc);
        const fb::Bytes last = fb::frame(f);
        a.frames.resize(a.frame_offsets.back());
        fb::detail::append(a.frames, last);
        return a;
    };
    for (bool good_crc : {false, true}) {
        CAPTURE(good_crc);
        const fb::Audio a = build(good_crc);
        const fb::Bytes file = fb::stream_of(a);
        const uint64_t base = file.size() - a.frames.size();
        const FlacStreamValues s = values_of(a.info);
        const ag4::MemorySource src(file);
        const auto first = ag4::parse_flac_frame_header(std::span<const std::byte>(file).subspan(static_cast<size_t>(base)), s);
        REQUIRE(first);
        // where the fake sync lies
        size_t fake_at = 0;
        for (size_t i = static_cast<size_t>(base + a.frame_offsets.back()) + 1; i + 1 < file.size(); ++i)
            if (file[i] == std::byte{0xFF} && file[i + 1] == std::byte{0xF8}) {
                fake_at = i;
                break;
            }
        REQUIRE(fake_at != 0);
        auto budget = make_budget();
        const auto last = ag4::find_last_flac_frame(src, base, file.size(), *first, s, 1 << 20, budget);
        REQUIRE(last);
        if (good_crc) {
            CHECK(last->offset == fake_at);   // a valid header inside the frame is, by the header alone, indistinguishable
            CHECK(last->header.block_size == 512);
        } else {
            CHECK(last->offset == base + a.frame_offsets.back());
            CHECK(last->header.number == 2);
        }
    }
}

TEST_CASE("find_last_flac_frame: trailing bytes, the scan limit and a changed stream", "[flac-frame]") {
    fb::Audio a = mono_audio(40);
    const uint64_t last_length = a.frames.size() - a.frame_offsets.back();
    fb::Bytes file = fb::stream_of(a);
    const uint64_t base = file.size() - a.frames.size();
    const uint64_t last_at = base + a.frame_offsets.back();
    // a tag behind the audio: "TAG" and zeros
    fb::detail::append(file, text_bytes("TAG"));
    file.insert(file.end(), 125, std::byte{0});
    const FlacStreamValues s = values_of(a.info);
    const ag4::MemorySource src(file);
    const auto first = ag4::parse_flac_frame_header(std::span<const std::byte>(file).subspan(static_cast<size_t>(base)), s);
    REQUIRE(first);
    auto budget = make_budget();
    const auto last = ag4::find_last_flac_frame(src, base, file.size(), *first, s, 1 << 20, budget);
    REQUIRE(last);
    CHECK(last->offset == last_at);
    // the limit counts from the end: the header lies (file.size() - last_at) bytes from the end
    const uint64_t distance = file.size() - last_at;
    CHECK(ag4::find_last_flac_frame(src, base, file.size(), *first, s, distance, budget));
    CHECK_FALSE(ag4::find_last_flac_frame(src, base, file.size(), *first, s, distance - 1, budget));
    CHECK_FALSE(ag4::find_last_flac_frame(src, base, file.size(), *first, s, 0, budget));
    CHECK(distance > last_length);
    // an end behind the source is clamped
    const auto clamped = ag4::find_last_flac_frame(src, base, file.size() + 1000, *first, s, 1 << 20, budget);
    REQUIRE(clamped);
    CHECK(clamped->offset == last_at);
    // a first frame of another blocking strategy matches no header (RFC 9639 9.1: it "MUST NOT change during the audio stream")
    FlacFrameHeader other = *first;
    other.variable = true;
    CHECK_FALSE(ag4::find_last_flac_frame(src, base, file.size(), other, s, 1 << 20, budget));
    // another channel count, rate or depth of the first frame does not matter: they may change (deviation 9)
    other = *first;
    other.channels = 2;
    other.sample_rate = 8000;
    other.bits = 24;
    const auto changed = ag4::find_last_flac_frame(src, base, file.size(), other, s, 1 << 20, budget);
    REQUIRE(changed);
    CHECK(changed->offset == last_at);
}

TEST_CASE("find_last_flac_frame: the last frame may differ from the first in channels, rate and bit depth", "[flac-frame]") {
    // RFC 9639 9: the frame header carries sample rate, channels and bit depth, which "allows these properties to change mid-stream"; the
    // backward search requires the blocking strategy only (deviation 9 of M2.6b, owner 2026-10-11).  A stream of three frames: stereo
    // mid-side 44.1 kHz 16 bits, then mono 48 kHz 24 bits, then five channels 8 kHz 8 bits.
    fb::StreamInfo si;
    si.min_block = si.max_block = 64;
    si.rate = 44100;
    si.channels = 2;
    si.bits = 16;
    struct F {
        unsigned code, channels;
        uint32_t rate;
        unsigned bits;
    };
    fb::Bytes frames;
    std::vector<size_t> offsets;
    uint64_t number = 0;
    for (const F f : {F{10, 2, 44100, 16}, F{0, 1, 48000, 24}, F{4, 5, 8000, 8}}) {
        fb::FrameSpec spec;
        spec.number = number++;
        spec.rate = f.rate;
        spec.channels_code = f.code;
        spec.bits = f.bits;
        spec.samples = fb::pcm_samples(f.channels, 64, f.bits);
        offsets.push_back(frames.size());
        fb::detail::append(frames, fb::frame(spec));
    }
    const fb::Bytes file = fb::stream({fb::streaminfo_block(si)}, frames);
    const uint64_t base = file.size() - frames.size();
    const FlacStreamValues s = values_of(si);
    const ag4::MemorySource src(file);
    const auto first = ag4::parse_flac_frame_header(std::span<const std::byte>(file).subspan(static_cast<size_t>(base)), s);
    REQUIRE(first);
    CHECK(first->channels == 2);
    auto budget = make_budget();
    const auto last = ag4::find_last_flac_frame(src, base, file.size(), *first, s, 1 << 20, budget);
    REQUIRE(last);
    CHECK(last->offset == base + offsets.back());
    CHECK(last->header.channels == 5);
    CHECK(last->header.sample_rate == 8000);
    CHECK(last->header.bits == 8);
    CHECK(last->header.number == 2);
    // the end of the last frame comes from its own header (5 channels of 8 bits), not from STREAMINFO
    CHECK(ag4::flac_frame_end(src, last->offset, last->header, file.size(), budget) == file.size());
    // the end of the middle frame from its header (mono, 24 bits)
    const auto middle = ag4::parse_flac_frame_header(std::span<const std::byte>(file).subspan(static_cast<size_t>(base + offsets[1])), s);
    REQUIRE(middle);
    CHECK(ag4::flac_frame_end(src, base + offsets[1], *middle, file.size(), budget) == base + offsets[2]);
}

TEST_CASE("find_last_flac_frame reads in blocks and counts the scan against the budget", "[flac-frame]") {
    const fb::Audio a = mono_audio(3);
    const FlacStreamValues s = values_of(a.info);
    const auto first = ag4::parse_flac_frame_header(a.frames, s);
    REQUIRE(first);
    const uint64_t size = 1ull << 33;
    // the last frame at the end of a source of 8 GiB: one read
    {
        const fb::SparseSource sparse(size, {{size - a.frames.size(), a.frames}});
        const ag4::CountingSource src(sparse);
        auto budget = make_budget();
        const auto last = ag4::find_last_flac_frame(src, 0, size, *first, s, 1 << 20, budget);
        REQUIRE(last);
        CHECK(last->offset == size - a.frames.size() + a.frame_offsets.back());
        CHECK(src.calls() == 1);
        CHECK(src.bytes() <= 64 * 1024 + 16);
        CHECK(budget.scan_bytes.used() <= 64 * 1024);
    }
    // nothing within 512 KiB of zeros: eight block reads, no byte-wise reads
    {
        const fb::SparseSource sparse(size, {});
        const ag4::CountingSource src(sparse);
        auto budget = make_budget();
        CHECK_FALSE(ag4::find_last_flac_frame(src, 0, size, *first, s, 512 * 1024, budget));
        CHECK(src.calls() == 8);
        CHECK(src.bytes() <= 8 * (64 * 1024 + 16));
        CHECK(budget.scan_bytes.used() == 512 * 1024);
    }
    // a scan of 4 MiB without a structure ends with the work budget (1 MiB without a structure)
    {
        const fb::SparseSource sparse(size, {});
        auto budget = make_budget();
        try {
            ag4::find_last_flac_frame(sparse, 0, size, *first, s, 4 << 20, budget);
            FAIL("expected the work budget to end the scan");
        } catch (const ag4::Failure& f) {
            CHECK(f.status() == AG4_WORK_BUDGET_EXCEEDED);
        }
    }
}

TEST_CASE("find_last_flac_frame: a header that starts just before a block boundary is found", "[flac-frame]") {
    // for every distance of the header from the end around the 64 KiB block size
    const fb::Audio a = mono_audio(2);
    const FlacStreamValues s = values_of(a.info);
    const auto first = ag4::parse_flac_frame_header(a.frames, s);
    REQUIRE(first);
    const fb::Bytes last_frame(a.frames.begin() + static_cast<std::ptrdiff_t>(a.frame_offsets.back()), a.frames.end());
    for (uint64_t pad = 0; pad < 40; ++pad) {
        const uint64_t distance = 64 * 1024 - 20 + pad;   // from the end to the start of the last header
        const uint64_t size = 1ull << 20;
        const uint64_t at = size - distance;
        const fb::SparseSource src(size, {{at, last_frame}});
        // the frame is longer than the distance would allow only if distance < size of frame; keep the frame inside the source
        if (at + last_frame.size() > size) continue;
        auto budget = make_budget();
        const auto found = ag4::find_last_flac_frame(src, 0, size, *first, s, 1 << 20, budget);
        CAPTURE(distance);
        REQUIRE(found);
        CHECK(found->offset == at);
    }
}

// ---- flac_frame_ends_at

TEST_CASE("flac_frame_ends_at checks the CRC-16 of a frame", "[flac-frame]") {
    const fb::Audio a = mono_audio(5);
    fb::Bytes file = fb::stream_of(a);
    const uint64_t base = file.size() - a.frames.size();
    const uint64_t start = base + a.frame_offsets.back();
    const uint64_t end = file.size();
    fb::detail::append(file, text_bytes("TAG"));   // something behind the frame
    const ag4::MemorySource src(file);
    auto budget = make_budget();
    CHECK(ag4::flac_frame_ends_at(src, start, end, budget));
    CHECK_FALSE(ag4::flac_frame_ends_at(src, start, end - 1, budget));   // one byte short
    CHECK_FALSE(ag4::flac_frame_ends_at(src, start, end + 1, budget));   // one byte long
    CHECK_FALSE(ag4::flac_frame_ends_at(src, start, file.size() + 1, budget));   // behind the source
    CHECK_FALSE(ag4::flac_frame_ends_at(src, end, start, budget));
    CHECK_FALSE(ag4::flac_frame_ends_at(src, start, start + 3, budget));
    // the frame in front of it
    const uint64_t prev = base + a.frame_offsets[3];
    CHECK(ag4::flac_frame_ends_at(src, prev, start, budget));
    CHECK_FALSE(ag4::flac_frame_ends_at(src, prev + 1, start, budget));
    // a flipped byte anywhere in the frame (a single bit error is always found by the CRC-16, a changed sync code by the sync check)
    for (uint64_t i = start; i < end; ++i) {
        fb::Bytes damaged = file;
        damaged[static_cast<size_t>(i)] ^= std::byte{0x01};
        const ag4::MemorySource d(damaged);
        CAPTURE(i - start);
        CHECK_FALSE(ag4::flac_frame_ends_at(d, start, end, budget));
    }
}

TEST_CASE("flac_frame_ends_at reads a frame of more than one block", "[flac-frame]") {
    // 16384 stereo 16-bit samples VERBATIM: a frame of 64 KiB + a few bytes
    fb::StreamSpec spec;
    spec.channels = 2;
    spec.block_size = 16384;
    spec.total_samples = 16384;
    const fb::Audio a = fb::audio(spec);
    REQUIRE(a.frames.size() > 64 * 1024);
    fb::Bytes file = a.frames;
    const uint64_t end = file.size();
    file.insert(file.end(), 10, std::byte{0});
    const ag4::MemorySource mem(file);
    const ag4::CountingSource src(mem);
    auto budget = make_budget();
    CHECK(ag4::flac_frame_ends_at(src, 0, end, budget));
    CHECK(src.calls() >= 2);
    CHECK(src.calls() <= 4);
    for (uint64_t i : {uint64_t{65535}, uint64_t{65536}, uint64_t{65537}, end - 3, end - 2, end - 1}) {
        fb::Bytes damaged = file;
        damaged[static_cast<size_t>(i)] ^= std::byte{0x10};
        const ag4::MemorySource d(damaged);
        CAPTURE(i);
        CHECK_FALSE(ag4::flac_frame_ends_at(d, 0, end, budget));
    }
}

// ---- the end of a frame from its subframes (Decision 5 of M2.6b)

namespace {

// A frame spec of the builder with `n` samples per channel from pcm_samples (CONSTANT: the first value n times).
fb::FrameSpec frame_spec(fb::FrameSpec::Kind kind, unsigned channels_code, unsigned bits, uint32_t n, unsigned order = 0) {
    fb::FrameSpec f;
    f.kind = kind;
    f.channels_code = channels_code;
    f.bits = bits;
    f.order = order;
    f.samples = fb::pcm_samples(fb::frame_channels(channels_code), n, bits);
    if (kind == fb::FrameSpec::Constant)
        for (auto& c : f.samples) {
            const int32_t first = c[0];
            c.assign(n, first);
        }
    return f;
}

// flac_frame_end over `frame` followed by `behind`, the limit at the end of the bytes.
std::optional<uint64_t> end_of(const fb::Bytes& frame, const fb::Bytes& behind = {}, uint64_t* scanned = nullptr) {
    fb::Bytes b = frame;
    b.insert(b.end(), behind.begin(), behind.end());
    const auto h = ag4::parse_flac_frame_header(b, FlacStreamValues{});
    REQUIRE(h);
    const ag4::MemorySource src(b);
    ag4::Budget budget = make_budget();
    const auto end = ag4::flac_frame_end(src, 0, *h, b.size(), budget);
    if (scanned) *scanned = budget.scan_bytes.used();
    return end;
}

size_t header_length(const fb::Bytes& f) { return ag4::parse_flac_frame_header(f, FlacStreamValues{})->length; }

// The end is the frame's size, with nothing, 100 zero bytes or 100 other bytes behind it.
void check_end(const fb::FrameSpec& spec) {
    const fb::Bytes f = fb::frame(spec);
    CHECK(end_of(f) == f.size());
    CHECK(end_of(f, fb::Bytes(100, std::byte{0})) == f.size());
    CHECK(end_of(f, fb::Bytes(100, std::byte{0x55})) == f.size());
}

}  // namespace

TEST_CASE("flac_frame_end: CONSTANT, VERBATIM, FIXED orders 0-4 and LPC orders 1-32", "[flac-frame]") {
    check_end(frame_spec(fb::FrameSpec::Constant, 1, 16, 4096));
    check_end(frame_spec(fb::FrameSpec::Verbatim, 1, 16, 4096));
    check_end(frame_spec(fb::FrameSpec::Verbatim, 0, 8, 1));
    for (unsigned order = 0; order <= 4; ++order) {
        CAPTURE(order);
        check_end(frame_spec(fb::FrameSpec::Fixed, 1, 16, 4096, order));
        check_end(frame_spec(fb::FrameSpec::Fixed, 0, 24, 1152, order));
    }
    for (unsigned order : {1u, 2u, 8u, 31u, 32u}) {
        CAPTURE(order);
        fb::FrameSpec s = frame_spec(fb::FrameSpec::Lpc, 0, 16, 4096, order);
        s.lpc_precision = 7;
        s.lpc_shift = 3;
        for (unsigned j = 0; j < order; ++j) s.lpc_coefficients.push_back(static_cast<int32_t>(j % 7) - 3);
        check_end(s);
        s.lpc_precision = 15;
        s.lpc_shift = 15;
        check_end(s);
    }
}

TEST_CASE("flac_frame_end: the residual forms of RFC 9639 9.2.7", "[flac-frame]") {
    for (unsigned p = 0; p <= 8; ++p) {
        CAPTURE(p);
        fb::FrameSpec s = frame_spec(fb::FrameSpec::Fixed, 1, 16, 4096, 2);
        s.partition_order = p;
        check_end(s);
        s.rice5 = true;
        check_end(s);
        s.rice = {fb::kRiceEscape, 3};   // every second partition escaped
        check_end(s);
        s.rice5 = false;
        check_end(s);
    }
    fb::FrameSpec s = frame_spec(fb::FrameSpec::Fixed, 0, 8, 4096, 2);
    for (int k : {0, 1, 14}) {
        CAPTURE(k);
        s.rice = {k};
        check_end(s);
    }
    s.rice5 = true;
    for (int k : {0, 15, 30}) {   // 15: a parameter with 5 bits, the escape code with 4
        CAPTURE(k);
        s.rice = {k};
        check_end(s);
    }
    s.rice = {fb::kRiceEscape};
    check_end(s);
    // a constant signal: residual 0, escaped with the width 1 (the builder never writes 0)
    fb::FrameSpec c = frame_spec(fb::FrameSpec::Constant, 0, 16, 64);
    c.kind = fb::FrameSpec::Fixed;
    c.order = 1;
    c.rice = {fb::kRiceEscape};
    check_end(c);
}

TEST_CASE("flac_frame_end: the side channels have one bit more, wasted bits fewer", "[flac-frame]") {
    for (unsigned code : {1u, 8u, 9u, 10u}) {
        CAPTURE(code);
        check_end(frame_spec(fb::FrameSpec::Verbatim, code, 16, 1000));
        check_end(frame_spec(fb::FrameSpec::Constant, code, 32, 1000));
        check_end(frame_spec(fb::FrameSpec::Fixed, code, 24, 1000, 3));
        fb::FrameSpec l = frame_spec(fb::FrameSpec::Lpc, code, 16, 1000, 2);
        l.lpc_precision = 3;
        l.lpc_coefficients = {2, -1};
        check_end(l);
    }
    for (fb::FrameSpec::Kind kind : {fb::FrameSpec::Constant, fb::FrameSpec::Verbatim, fb::FrameSpec::Fixed}) {
        CAPTURE(static_cast<int>(kind));
        fb::FrameSpec w = frame_spec(kind, 1, 16, 1000, kind == fb::FrameSpec::Fixed ? 2 : 0);
        w.wasted = {3, 5};
        for (auto& c : w.samples)
            for (int32_t& v : c) v = v / 32 * 32;
        check_end(w);
    }
}

TEST_CASE("flac_frame_end: a footer whose low byte is 0x00 ends the frame", "[flac-frame]") {
    // vary the first sample until the CRC-16 of the frame ends in 0x00: the CRC register is 0 behind the footer's high byte already
    fb::FrameSpec s = frame_spec(fb::FrameSpec::Verbatim, 1, 16, 64);
    fb::Bytes f;
    for (int32_t v = 0; v < 100000; ++v) {
        s.samples[0][0] = v;
        f = fb::frame(s);
        if (f.back() == std::byte{0}) break;
    }
    REQUIRE(f.back() == std::byte{0});
    CHECK(end_of(f) == f.size());
    CHECK(end_of(f, fb::Bytes(100, std::byte{0})) == f.size());
}

TEST_CASE("flac_frame_end: damaged frames give nothing", "[flac-frame]") {
    fb::FrameSpec s = frame_spec(fb::FrameSpec::Fixed, 1, 16, 4096, 2);
    s.partition_order = 3;
    const fb::Bytes f = fb::frame(s);
    const size_t head = header_length(f);
    SECTION("a flipped bit anywhere in the subframes or the footer") {
        for (size_t i = head; i < f.size(); i += 37) {
            for (unsigned bit : {0u, 3u, 7u}) {
                fb::Bytes d = f;
                d[i] ^= static_cast<std::byte>(1u << bit);
                CAPTURE(i, bit);
                CHECK_FALSE(end_of(d).has_value());
            }
        }
    }
    SECTION("a bad CRC-16") {
        fb::FrameSpec b = s;
        b.bad_crc16 = true;
        CHECK_FALSE(end_of(fb::frame(b)).has_value());
    }
    SECTION("cut short") {
        for (size_t cut : {size_t{1}, size_t{2}, size_t{3}, f.size() / 2, f.size() - head - 1}) {
            CAPTURE(cut);
            CHECK_FALSE(end_of(fb::Bytes(f.begin(), f.end() - static_cast<std::ptrdiff_t>(cut))).has_value());
        }
    }
    SECTION("an unterminated unary code runs to the end of the source and no further") {
        // FIXED order 0 (no warm-up): the subframe header byte, then the method and the partition order (6 bits) and Rice parameter 0, then
        // nothing but zero bits: the first residual never ends
        fb::FrameSpec z = frame_spec(fb::FrameSpec::Fixed, 0, 16, 4096, 0);
        z.rice = {0};
        const fb::Bytes g = fb::frame(z);
        const size_t h = header_length(g);
        fb::Bytes cut(g.begin(), g.begin() + static_cast<std::ptrdiff_t>(h + 1));
        uint64_t scanned = 0;
        CHECK_FALSE(end_of(cut, fb::Bytes(200000, std::byte{0}), &scanned).has_value());
        CHECK(scanned <= cut.size() + 200000);
    }
}

TEST_CASE("flac_frame_end: the forbidden values of the subframes", "[flac-frame]") {
    // each frame has a valid CRC-16 and the lengths its fields say: only the rule refuses it
    fb::FrameSpec l = frame_spec(fb::FrameSpec::Lpc, 0, 16, 1024, 2);
    l.lpc_coefficients = {2, -1};
    l.lpc_precision = 4;
    check_end(l);
    l.lpc_precision = 16;   // the code 0b1111
    CHECK_FALSE(end_of(fb::frame(l)).has_value());
    l.lpc_precision = 4;
    l.lpc_shift = -1;
    CHECK_FALSE(end_of(fb::frame(l)).has_value());
    fb::FrameSpec p = frame_spec(fb::FrameSpec::Fixed, 0, 16, 1000, 1);   // 1000 is not divisible by 2^4
    p.partition_order = 4;
    p.forbidden_partitions = true;
    CHECK_FALSE(end_of(fb::frame(p)).has_value());
    p.partition_order = 3;   // 1000 = 8 x 125
    check_end(p);
    // (block size >> partition order) MUST be larger than the predictor order (9.2.7): 16 >> 3 = 2 equals FIXED order 2 and is refused,
    // 16 >> 2 = 4 is larger and accepted
    fb::FrameSpec e = frame_spec(fb::FrameSpec::Fixed, 0, 16, 16, 2);
    e.partition_order = 3;
    e.forbidden_partitions = true;
    CHECK_FALSE(end_of(fb::frame(e)).has_value());
    e.partition_order = 2;
    e.forbidden_partitions = false;
    check_end(e);
    fb::FrameSpec w = frame_spec(fb::FrameSpec::Verbatim, 0, 8, 64);   // 8 wasted bits of 8: no bit of the sample is left
    for (int32_t& v : w.samples[0]) v = 0;
    w.wasted = {8};
    CHECK_FALSE(end_of(fb::frame(w)).has_value());
    w.wasted = {7};
    check_end(w);
    // a reserved subframe type (0b000010), the zero bit set, a reserved coding method (0b10): the CRC-16 written again
    const auto rewrite = [](fb::Bytes f, size_t at, unsigned mask, unsigned value) {
        f[at] = static_cast<std::byte>((std::to_integer<unsigned>(f[at]) & ~mask) | value);
        const uint16_t crc = fb::crc16(f, 0, f.size() - 2);
        f[f.size() - 2] = static_cast<std::byte>(crc >> 8);
        f[f.size() - 1] = static_cast<std::byte>(crc & 0xFF);
        return f;
    };
    const fb::Bytes v = fb::frame(frame_spec(fb::FrameSpec::Verbatim, 0, 16, 64));
    const size_t hv = header_length(v);
    CHECK(end_of(rewrite(v, hv, 0, 0)) == v.size());
    CHECK_FALSE(end_of(rewrite(v, hv, 0x7E, 0x04)).has_value());   // the type 0b000010
    CHECK_FALSE(end_of(rewrite(v, hv, 0x80, 0x80)).has_value());   // the zero bit set
    const fb::Bytes x = fb::frame(frame_spec(fb::FrameSpec::Fixed, 0, 16, 64, 0));
    const size_t hx = header_length(x);
    CHECK(end_of(rewrite(x, hx + 1, 0, 0)) == x.size());
    CHECK_FALSE(end_of(rewrite(x, hx + 1, 0xC0, 0x80)).has_value());   // the coding method 0b10
}
