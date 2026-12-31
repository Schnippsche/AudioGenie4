// SPDX-License-Identifier: LGPL-2.1-or-later
// The block codec of WavPack against the digest docs/formats/wavpack-sources.md: the 32-byte header with its 40-bit fields and flags, the walk over the
// sub-blocks, and the decoders of the channel info, the custom rate, the DSD shift and the MD5.  Blocks come from the builder
// (tests/support/wavpack_builder.hpp, checked against the Python reference, ffprobe and mutagen); the expected values are the values given to the
// builder or byte arrays written by hand from the digest, never a recomputation of the codec's logic.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/wavpack.hpp"
#include "support/wavpack_builder.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace wvb = testsupport::wvb;
using namespace ag4;

namespace {

using Bytes = wvb::Bytes;

std::span<const std::byte> sp(const Bytes& b) { return std::span<const std::byte>(b); }

Bytes bytes_of(std::initializer_list<unsigned> v) {
    Bytes b;
    for (const unsigned x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

Bytes head_of(const Bytes& block) { return Bytes(block.begin(), block.begin() + 32); }
Bytes payload_of(const Bytes& block) { return Bytes(block.begin() + 32, block.end()); }

void put(Bytes& b, size_t at, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b[at + static_cast<size_t>(i)] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
}

WavpackBlockHeader header_of(const wvb::BlockSpec& s) { return parse_wavpack_block_header(sp(wvb::build_block(s))); }

struct Seen {
    uint8_t id;
    bool optional;
    uint64_t offset;
    Bytes data;
};

struct WalkResult {
    std::vector<Seen> seen;
    int status = 0;          // 0: the walk completed
    int64_t position = -1;   // of the Failure
    uint64_t returned = 0;
};

WalkResult walk(const Bytes& payload) {
    WalkResult r;
    try {
        r.returned = walk_wavpack_subblocks(sp(payload), [&](const WavpackSubBlock& s) {
            r.seen.push_back({s.id, s.optional, s.offset, Bytes(s.data.begin(), s.data.end())});
        });
    } catch (const Failure& e) {
        r.status = e.status();
        r.position = e.position();
    }
    return r;
}

int status_of(auto&& f) {
    try {
        f();
    } catch (const Failure& e) {
        return e.status();
    }
    return 0;
}

}  // namespace

TEST_CASE("wavpack header: a block written by hand from the digest", "[wavpack]") {
    // ckSize 256, version 0x410, block_index upper byte 3, total_samples upper byte 5, total_samples low 0x11223344, block_index low 0x55667788,
    // 1000 samples, flags = 3 bytes per sample (2), initial + final, shift 5, magnitude 23, rate index 10, checksum bit; crc 0xEFBEADDE
    const Bytes h = bytes_of({'w', 'v', 'p', 'k', 0x00, 0x01, 0x00, 0x00, 0x10, 0x04, 0x03, 0x05, 0x44, 0x33, 0x22, 0x11, 0x88, 0x77, 0x66, 0x55,
                              0xE8, 0x03, 0x00, 0x00, 0x02, 0xB8, 0x5C, 0x15, 0xDE, 0xAD, 0xBE, 0xEF});
    REQUIRE(h.size() == 32);
    const WavpackBlockHeader p = parse_wavpack_block_header(sp(h));
    CHECK(p.ck_size == 256);
    CHECK(p.block_length == 264);
    CHECK(p.version == 0x410);
    CHECK(p.version_supported);
    CHECK(p.block_index == 0x0355667788ull);
    CHECK(p.total_samples == 0x0511223344ull);
    CHECK_FALSE(p.total_samples_unknown);
    CHECK(p.block_samples == 1000);
    CHECK(p.flags == 0x155CB802u);
    CHECK(p.crc == 0xEFBEADDEu);
    CHECK(p.bytes_per_sample == 3);
    CHECK_FALSE(p.mono);
    CHECK_FALSE(p.hybrid);
    CHECK(p.initial_block);
    CHECK(p.final_block);
    CHECK(p.shift == 5);
    CHECK(p.magnitude == 23);
    CHECK(p.rate_index == 10);
    CHECK(wavpack_standard_sample_rate(p.rate_index) == 48000);
    CHECK(p.has_checksum);
    CHECK_FALSE(p.reserved_bit_27);
    CHECK_FALSE(p.iir_shaping);
    CHECK_FALSE(p.false_stereo);
    CHECK_FALSE(p.dsd);
}

TEST_CASE("wavpack header: the builder's fields round trip", "[wavpack]") {
    wvb::BlockSpec s;
    s.version = 0x407;
    s.block_index = 0x12345678ull;
    s.total_samples = 0x2468ACEull;
    s.block_samples = 4321;
    s.crc = 0x01020304u;
    s.flags.bytes_per_sample = 4;
    s.flags.shift = 17;
    s.flags.magnitude = 29;
    s.flags.rate = 3;
    const WavpackBlockHeader p = header_of(s);
    CHECK(p.version == 0x407);
    CHECK(p.block_index == 0x12345678ull);
    CHECK(p.total_samples == 0x2468ACEull);
    CHECK(p.block_samples == 4321);
    CHECK(p.crc == 0x01020304u);
    CHECK(p.bytes_per_sample == 4);
    CHECK(p.shift == 17);
    CHECK(p.magnitude == 29);
    CHECK(p.rate_index == 3);
    CHECK(wavpack_standard_sample_rate(3) == 11025);
}

TEST_CASE("wavpack header: every flag bit alone", "[wavpack]") {
    struct One {
        unsigned bit;
        bool WavpackBlockHeader::*field;
    };
    const One ones[] = {{2, &WavpackBlockHeader::mono},
                        {3, &WavpackBlockHeader::hybrid},
                        {4, &WavpackBlockHeader::joint_stereo},
                        {5, &WavpackBlockHeader::cross_decorrelation},
                        {6, &WavpackBlockHeader::hybrid_shaping},
                        {7, &WavpackBlockHeader::float_data},
                        {8, &WavpackBlockHeader::extended_ints},
                        {9, &WavpackBlockHeader::hybrid_bitrate},
                        {10, &WavpackBlockHeader::hybrid_balance},
                        {11, &WavpackBlockHeader::initial_block},
                        {12, &WavpackBlockHeader::final_block},
                        {27, &WavpackBlockHeader::reserved_bit_27},
                        {28, &WavpackBlockHeader::has_checksum},
                        {29, &WavpackBlockHeader::iir_shaping},
                        {30, &WavpackBlockHeader::false_stereo},
                        {31, &WavpackBlockHeader::dsd}};
    wvb::BlockSpec base;
    Bytes block = wvb::build_block(base);
    for (const One& one : ones) {
        CAPTURE(one.bit);
        Bytes b = block;
        put(b, 24, 1ull << one.bit, 4);
        const WavpackBlockHeader p = parse_wavpack_block_header(sp(b));
        for (const One& other : ones) CHECK((p.*(other.field)) == (other.bit == one.bit));
        CHECK(p.bytes_per_sample == 1);
        CHECK(p.shift == 0);
        CHECK(p.magnitude == 0);
        CHECK(p.rate_index == 0);
    }
}

TEST_CASE("wavpack header: the multi-bit flag fields", "[wavpack]") {
    Bytes block = wvb::build_block(wvb::BlockSpec{});
    for (uint32_t v = 0; v < 4; ++v) {
        Bytes b = block;
        put(b, 24, v, 4);
        CHECK(parse_wavpack_block_header(sp(b)).bytes_per_sample == v + 1);
    }
    for (uint32_t v = 0; v < 32; ++v) {
        Bytes b = block;
        put(b, 24, static_cast<uint64_t>(v) << 13, 4);
        const WavpackBlockHeader p = parse_wavpack_block_header(sp(b));
        CHECK(p.shift == v);
        CHECK(p.magnitude == 0);
        CHECK(p.rate_index == 0);
        CHECK_FALSE(p.final_block);
        b = block;
        put(b, 24, static_cast<uint64_t>(v) << 18, 4);
        const WavpackBlockHeader q = parse_wavpack_block_header(sp(b));
        CHECK(q.magnitude == v);
        CHECK(q.shift == 0);
        CHECK(q.rate_index == 0);
    }
    for (uint32_t v = 0; v < 16; ++v) {
        Bytes b = block;
        put(b, 24, static_cast<uint64_t>(v) << 23, 4);
        const WavpackBlockHeader p = parse_wavpack_block_header(sp(b));
        CHECK(p.rate_index == v);
        CHECK(p.magnitude == 0);
        CHECK_FALSE(p.reserved_bit_27);
    }
    // all ones
    Bytes b = block;
    put(b, 24, 0xFFFFFFFFu, 4);
    const WavpackBlockHeader p = parse_wavpack_block_header(sp(b));
    CHECK(p.bytes_per_sample == 4);
    CHECK(p.shift == 31);
    CHECK(p.magnitude == 31);
    CHECK(p.rate_index == 15);
    CHECK(p.dsd);
}

TEST_CASE("wavpack: the standard sample rates", "[wavpack]") {
    const uint32_t expected[15] = {6000, 8000, 9600, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 192000};
    for (uint32_t i = 0; i < 15; ++i) {
        CHECK(wavpack_standard_sample_rate(i) == expected[i]);
        CHECK(wavpack_standard_sample_rate(i) == wvb::kRates[i]);
    }
    CHECK(wavpack_standard_sample_rate(15) == 0);
    CHECK(wavpack_standard_sample_rate(16) == 0);
    CHECK(wavpack_standard_sample_rate(0xFFFFFFFFu) == 0);
}

TEST_CASE("wavpack header: the 40-bit block index and total samples", "[wavpack]") {
    wvb::BlockSpec s;
    s.block_index = 0xAB00000001ull;
    s.total_samples = 0xCD00000002ull;
    WavpackBlockHeader p = header_of(s);
    CHECK(p.block_index == 0xAB00000001ull);
    CHECK(p.total_samples == 0xCD00000002ull);
    CHECK_FALSE(p.total_samples_unknown);

    // each upper byte on its own, at its own offset
    Bytes b = wvb::build_block(wvb::BlockSpec{});
    put(b, 10, 0x7F, 1);
    p = parse_wavpack_block_header(sp(b));
    CHECK(p.block_index == 0x7F00000000ull);
    CHECK(p.total_samples == 0);
    b = wvb::build_block(wvb::BlockSpec{});
    put(b, 11, 0x7F, 1);
    p = parse_wavpack_block_header(sp(b));
    CHECK(p.block_index == 0);
    CHECK(p.total_samples == 0x7F00000000ull);
}

TEST_CASE("wavpack header: an unknown total is the low 32 bits all ones", "[wavpack]") {
    wvb::BlockSpec s;
    s.total_samples = wvb::kUnknown32;
    CHECK(header_of(s).total_samples_unknown);
    // whatever the upper byte says
    s.total_samples = 0x37ull << 32 | wvb::kUnknown32;
    WavpackBlockHeader p = header_of(s);
    CHECK(p.total_samples_unknown);
    CHECK(p.total_samples == (0x37ull << 32 | 0xFFFFFFFFull));
    // one less is a known total
    s.total_samples = 0xFFFFFFFEull;
    CHECK_FALSE(header_of(s).total_samples_unknown);
    // all ones in the upper byte and the rest known
    s.total_samples = 0xFFull << 32 | 0x12345678ull;
    CHECK_FALSE(header_of(s).total_samples_unknown);
    // a zero upper part with an unknown low part is unknown, too
    s.total_samples = 0xFFFFFFFFull;
    CHECK(header_of(s).total_samples_unknown);
}

TEST_CASE("wavpack header: the version bounds", "[wavpack]") {
    struct V {
        uint32_t version;
        bool supported;
    };
    for (const V v : {V{0x400, false}, V{0x401, false}, V{0x402, true}, V{0x407, true}, V{0x410, true}, V{0x411, false}, V{0x500, false}, V{0xFFFF, false}, V{0, false}}) {
        CAPTURE(v.version);
        wvb::BlockSpec s;
        s.version = v.version;
        const WavpackBlockHeader p = header_of(s);
        CHECK(p.version == v.version);
        CHECK(p.version_supported == v.supported);
    }
}

TEST_CASE("wavpack header: ckSize and the block length", "[wavpack]") {
    Bytes b = wvb::build_block(wvb::BlockSpec{});
    put(b, 4, 23, 4);
    CHECK(status_of([&] { (void)parse_wavpack_block_header(sp(b)); }) == AG4_INVALID_STRUCTURE);
    put(b, 4, 0, 4);
    CHECK(status_of([&] { (void)parse_wavpack_block_header(sp(b)); }) == AG4_INVALID_STRUCTURE);
    put(b, 4, 24, 4);
    WavpackBlockHeader p = parse_wavpack_block_header(sp(b));
    CHECK(p.ck_size == 24);
    CHECK(p.block_length == 32);
    put(b, 4, 25, 4);
    CHECK(parse_wavpack_block_header(sp(b)).block_length == 33);
    put(b, 4, 0xFFFFFFFFu, 4);
    p = parse_wavpack_block_header(sp(b));
    CHECK(p.ck_size == 0xFFFFFFFFu);
    CHECK(p.block_length == 0x100000007ull);   // no wrap in 32 bits
    put(b, 4, 0x80000000u, 4);
    CHECK(parse_wavpack_block_header(sp(b)).block_length == 0x80000008ull);

    // the block the builder wrote: ckSize + 8 is its length
    wvb::BlockSpec s;
    const Bytes block = wvb::build_block(s);
    CHECK(header_of(s).block_length == block.size());
}

TEST_CASE("wavpack header: every truncation point and the magic", "[wavpack]") {
    const Bytes block = wvb::build_block(wvb::BlockSpec{});
    for (size_t n = 0; n < 32; ++n) {
        CAPTURE(n);
        const Bytes cut(block.begin(), block.begin() + static_cast<std::ptrdiff_t>(n));
        CHECK(status_of([&] { (void)parse_wavpack_block_header(sp(cut)); }) == AG4_TRUNCATED);
    }
    CHECK(status_of([&] { (void)parse_wavpack_block_header(sp(head_of(block))); }) == 0);
    for (size_t i = 0; i < 4; ++i) {
        Bytes b = block;
        b[i] ^= std::byte{0x20};
        CAPTURE(i);
        CHECK(status_of([&] { (void)parse_wavpack_block_header(sp(b)); }) == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("wavpack sub-blocks: the walk of a hand-written payload", "[wavpack]") {
    // small: id 0x0a, 2 words (4 bytes); odd: id 0x0d|0x40, 2 words, 3 bytes of data; optional unknown: id 0x3e, 1 word;
    // large: id 0x21|0x80, 3 size bytes (2 words), 4 data bytes
    const Bytes p = bytes_of({0x0a, 0x02, 1, 2, 3, 4,    //
                              0x4d, 0x02, 9, 8, 7, 0,    //
                              0x3e, 0x01, 0xAA, 0xBB,    //
                              0xA1, 0x02, 0x00, 0x00, 5, 6, 7, 8});
    const WalkResult r = walk(p);
    REQUIRE(r.status == 0);
    CHECK(r.returned == p.size());
    REQUIRE(r.seen.size() == 4);
    CHECK(r.seen[0].id == 0x0a);
    CHECK_FALSE(r.seen[0].optional);
    CHECK(r.seen[0].offset == 0);
    CHECK(r.seen[0].data == bytes_of({1, 2, 3, 4}));
    CHECK(r.seen[1].id == 0x0d);
    CHECK(r.seen[1].offset == 6);
    CHECK(r.seen[1].data == bytes_of({9, 8, 7}));
    CHECK(r.seen[2].id == 0x3e);
    CHECK(r.seen[2].optional);
    CHECK(r.seen[2].offset == 12);
    CHECK(r.seen[2].data == bytes_of({0xAA, 0xBB}));
    CHECK(r.seen[3].id == 0x21);
    CHECK(r.seen[3].optional);
    CHECK(r.seen[3].offset == 16);
    CHECK(r.seen[3].data == bytes_of({5, 6, 7, 8}));
}

TEST_CASE("wavpack sub-blocks: the walk of a built block", "[wavpack]") {
    wvb::BlockSpec s;
    s.bitstream_bytes = 301;   // odd; 151 words fit the small form
    s.channel_info = wvb::ChannelInfo{2, 1, 3, 3};
    s.custom_rate = 44101;
    s.checksum_bytes = 4;
    const WalkResult r = walk(payload_of(wvb::build_block(s)));
    REQUIRE(r.status == 0);
    REQUIRE(r.seen.size() == 4);
    CHECK(r.seen[0].id == wvb::kIdChannelInfo);
    CHECK(r.seen[0].data.size() == 3);
    CHECK(r.seen[1].id == wvb::kIdSampleRate);
    CHECK(r.seen[1].data.size() == 3);
    CHECK(r.seen[2].id == wvb::kIdBitstream);
    CHECK(r.seen[2].data.size() == 301);
    CHECK(r.seen[3].id == wvb::kIdChecksum);
    CHECK(r.seen[3].data.size() == 4);
}

TEST_CASE("wavpack sub-blocks: forms and sizes", "[wavpack]") {
    // the large form for a small size, and for 2000 bytes
    for (const size_t n : {size_t{0}, size_t{1}, size_t{2}, size_t{254}, size_t{255}, size_t{510}, size_t{511}, size_t{512}, size_t{2000}, size_t{70001}, size_t{140001}}) {   // 140001 bytes are 70001 words: the third size byte counts
        for (const bool large : {false, true}) {
            CAPTURE(n, large);
            const Bytes data = wvb::detail::filler(static_cast<uint32_t>(n), n);
            const Bytes enc = wvb::encode_subblock({wvb::kIdDummy, data, large, std::nullopt});
            const WalkResult r = walk(enc);
            REQUIRE(r.status == 0);
            REQUIRE(r.seen.size() == 1);
            CHECK(r.seen[0].data == data);
            CHECK(r.returned == enc.size());
            CHECK(enc.size() % 2 == 0);
        }
    }
}

TEST_CASE("wavpack sub-blocks: every truncation point of each form", "[wavpack]") {
    struct Form {
        size_t n;
        bool large;
    };
    for (const Form f : {Form{8, false}, Form{7, false}, Form{0, false}, Form{8, true}, Form{7, true}, Form{600, false}}) {
        const Bytes enc = wvb::encode_subblock({wvb::kIdBitstream, wvb::detail::filler(1, f.n), f.large, std::nullopt});
        CAPTURE(f.n, f.large, enc.size());
        for (size_t cut = 1; cut < enc.size(); ++cut) {
            CAPTURE(cut);
            const WalkResult r = walk(Bytes(enc.begin(), enc.begin() + static_cast<std::ptrdiff_t>(cut)));
            CHECK(r.status == AG4_TRUNCATED);
            CHECK(r.position == 0);
            CHECK(r.seen.empty());
        }
        CHECK(walk(enc).status == 0);
    }
    CHECK(walk(Bytes{}).status == 0);
    CHECK(walk(Bytes{}).returned == 0);
}

TEST_CASE("wavpack sub-blocks: a failure says how far the walk got", "[wavpack]") {
    Bytes p = wvb::encode_subblock({wvb::kIdBitstream, Bytes(6, std::byte{1}), false, std::nullopt});
    const size_t good = p.size();
    wvb::detail::append(p, wvb::encode_subblock({wvb::kIdBitstream, Bytes(10, std::byte{2}), false, std::nullopt}));
    p.pop_back();   // the second sub-block overruns the payload by one byte
    const WalkResult r = walk(p);
    CHECK(r.status == AG4_TRUNCATED);
    CHECK(r.position == static_cast<int64_t>(good));
    CHECK(r.seen.size() == 1);

    // by a whole word
    Bytes q = wvb::encode_subblock({wvb::kIdBitstream, Bytes(6, std::byte{1}), false, std::nullopt});
    q.pop_back();
    q.pop_back();
    CHECK(walk(q).status == AG4_TRUNCATED);

    // a size field that claims far more than the block holds (small and large form)
    CHECK(walk(bytes_of({0x0a, 0xFF, 1, 2})).status == AG4_TRUNCATED);
    CHECK(walk(bytes_of({0x8a, 0xFF, 0xFF, 0xFF, 1, 2})).status == AG4_TRUNCATED);
    CHECK(walk(bytes_of({0x8a, 0x01, 0x00, 0x00, 1, 2})).status == 0);   // one word, and it is there
    CHECK(walk(bytes_of({0x8a, 0x02, 0x00, 0x00, 1, 2})).status == AG4_TRUNCATED);   // two words, one is there
}

TEST_CASE("wavpack sub-blocks: the odd bit", "[wavpack]") {
    // the odd bit with zero words is an error, in both forms
    WalkResult r = walk(bytes_of({0x4a, 0x00}));
    CHECK(r.status == AG4_INVALID_STRUCTURE);
    CHECK(r.position == 0);
    r = walk(bytes_of({0xca, 0x00, 0x00, 0x00}));
    CHECK(r.status == AG4_INVALID_STRUCTURE);
    r = walk(bytes_of({0x0a, 0x01, 1, 2, 0x4a, 0x00}));
    CHECK(r.status == AG4_INVALID_STRUCTURE);
    CHECK(r.position == 4);
    CHECK(r.seen.size() == 1);
    // one word and the odd bit: one byte of data, padded
    r = walk(bytes_of({0x4a, 0x01, 0x55, 0x00}));
    REQUIRE(r.status == 0);
    REQUIRE(r.seen.size() == 1);
    CHECK(r.seen[0].data == bytes_of({0x55}));
    CHECK(r.returned == 4);
}

TEST_CASE("wavpack sub-blocks: a zero-word sub-block and a large form of size 0", "[wavpack]") {
    WalkResult r = walk(bytes_of({0x00, 0x00, 0x80, 0x00, 0x00, 0x00}));
    REQUIRE(r.status == 0);
    REQUIRE(r.seen.size() == 2);
    CHECK(r.seen[0].data.empty());
    CHECK(r.seen[1].data.empty());
    CHECK(r.seen[1].offset == 2);
}

TEST_CASE("wavpack sub-blocks: many 2-byte sub-blocks are walked linearly", "[wavpack]") {
    Bytes p;
    const size_t count = 400000;
    for (size_t i = 0; i < count; ++i) {
        p.push_back(std::byte{wvb::kIdDummy});
        p.push_back(std::byte{0});
    }
    size_t n = 0;
    uint64_t last = 0;
    bool all_empty = true;
    const uint64_t ret = walk_wavpack_subblocks(sp(p), [&](const WavpackSubBlock& s) {
        all_empty = all_empty && s.data.empty() && s.offset == 2 * n;
        ++n;
        last = s.offset;
    });
    CHECK(all_empty);
    CHECK(n == count);
    CHECK(last == 2 * (count - 1));
    CHECK(ret == p.size());
}

TEST_CASE("wavpack channel info: both forms with every size", "[wavpack]") {
    // the old form, by hand: count 6, mask 0x3F in size-1 bytes
    {
        const WavpackChannelInfo c = decode_wavpack_channel_info(sp(bytes_of({6})));
        CHECK(c.channels == 6);
        CHECK(c.mask == 0);
        CHECK(c.streams == 0);
    }
    {
        const WavpackChannelInfo c = decode_wavpack_channel_info(sp(bytes_of({6, 0x3F})));
        CHECK(c.channels == 6);
        CHECK(c.mask == 0x3F);
        CHECK(c.streams == 0);
    }
    {
        const WavpackChannelInfo c = decode_wavpack_channel_info(sp(bytes_of({255, 0x11, 0x22})));
        CHECK(c.channels == 255);   // stored as is
        CHECK(c.mask == 0x2211);
    }
    {
        const WavpackChannelInfo c = decode_wavpack_channel_info(sp(bytes_of({8, 0x11, 0x22, 0x33})));
        CHECK(c.mask == 0x332211);
    }
    {
        const WavpackChannelInfo c = decode_wavpack_channel_info(sp(bytes_of({8, 0x11, 0x22, 0x33, 0x44})));
        CHECK(c.channels == 8);
        CHECK(c.mask == 0x44332211u);
        CHECK(c.streams == 0);
    }
    // the new form by hand: count-1 = 0x2A5 (b0 = 0xA5, low nibble of b2 = 2), streams-1 = 0x3C1 (b1 = 0xC1, high nibble of b2 = 3), mask 0x040302
    {
        const WavpackChannelInfo c = decode_wavpack_channel_info(sp(bytes_of({0xA5, 0xC1, 0x32, 0x02, 0x03, 0x04})));
        CHECK(c.channels == 0x2A5 + 1);
        CHECK(c.streams == 0x3C1 + 1);
        CHECK(c.mask == 0x040302);
    }
    {
        const WavpackChannelInfo c = decode_wavpack_channel_info(sp(bytes_of({0x05, 0x02, 0x00, 0x3F, 0x00, 0x00, 0x80})));
        CHECK(c.channels == 6);
        CHECK(c.streams == 3);
        CHECK(c.mask == 0x8000003Fu);   // byte 6 is bits 24-31
    }
    // the builder, all sizes, several counts
    for (const int size : {1, 2, 3, 4, 5, 6, 7}) {
        for (const uint32_t channels : {1u, 2u, 6u, 8u, 18u, 255u, 256u, 1000u, 4096u}) {
            if (size <= 5 && channels > 255) continue;
            wvb::ChannelInfo ci;
            ci.channels = channels;
            ci.streams = channels / 2 + (channels % 2);
            ci.mask = 0xA1B2C3D4u;
            ci.size = size;
            CAPTURE(size, channels);
            const WavpackChannelInfo c = decode_wavpack_channel_info(sp(wvb::encode_channel_info(ci)));
            CHECK(c.channels == wvb::stored_channels(ci));
            CHECK(c.mask == wvb::stored_mask(ci));
            CHECK(c.streams == (size >= 6 ? ci.streams : 0u));
        }
    }
    // the largest values of the new form
    {
        wvb::ChannelInfo ci;
        ci.channels = 4096;
        ci.streams = 4096;
        ci.size = 7;
        ci.mask = 0xFFFFFFFFu;
        const WavpackChannelInfo c = decode_wavpack_channel_info(sp(wvb::encode_channel_info(ci)));
        CHECK(c.channels == 4096);
        CHECK(c.streams == 4096);
        CHECK(c.mask == 0xFFFFFFFFu);
    }
}

TEST_CASE("wavpack channel info: sizes 0 and 8 and more are invalid", "[wavpack]") {
    for (const size_t n : {size_t{0}, size_t{8}, size_t{9}, size_t{100}}) {
        CAPTURE(n);
        const Bytes d(n, std::byte{1});
        CHECK(status_of([&] { (void)decode_wavpack_channel_info(sp(d)); }) == AG4_INVALID_STRUCTURE);
    }
    for (size_t n = 1; n <= 7; ++n) {
        const Bytes d(n, std::byte{1});
        CHECK(status_of([&] { (void)decode_wavpack_channel_info(sp(d)); }) == 0);
    }
}

TEST_CASE("wavpack custom sample rate", "[wavpack]") {
    CHECK(decode_wavpack_custom_rate(sp(bytes_of({0x45, 0xAC, 0x00}))) == 44101);   // 0xAC45
    CHECK(decode_wavpack_custom_rate(sp(bytes_of({0x01, 0x02, 0x03}))) == 0x030201);
    CHECK(decode_wavpack_custom_rate(sp(bytes_of({0xFF, 0xFF, 0xFF}))) == 0xFFFFFF);
    CHECK(decode_wavpack_custom_rate(sp(bytes_of({0x01, 0x02, 0x03, 0x00}))) == 0x030201);
    CHECK(decode_wavpack_custom_rate(sp(bytes_of({0x01, 0x02, 0x03, 0x04}))) == 0x04030201u);   // the fourth byte: bits 24-31
    for (const uint32_t rate : {1u, 44101u, 384000u, 705600u, 16777215u}) {
        wvb::BlockSpec s;
        s.custom_rate = rate;
        const WalkResult r = walk(payload_of(wvb::build_block(s)));
        REQUIRE(r.status == 0);
        REQUIRE(r.seen.size() == 2);
        REQUIRE(r.seen[0].id == wvb::kIdSampleRate);
        CHECK(decode_wavpack_custom_rate(sp(r.seen[0].data)) == rate);
    }
    for (const size_t n : {size_t{0}, size_t{1}, size_t{2}, size_t{5}, size_t{6}}) {
        const Bytes d(n, std::byte{1});
        CAPTURE(n);
        CHECK(status_of([&] { (void)decode_wavpack_custom_rate(sp(d)); }) == AG4_INVALID_STRUCTURE);
    }
}

TEST_CASE("wavpack DSD sub-block: the shift is a raw fact", "[wavpack]") {
    for (const unsigned shift : {0u, 1u, 3u, 30u, 31u}) {
        CAPTURE(shift);
        wvb::BlockSpec s;
        s.dsd_shift = static_cast<uint8_t>(shift);
        const WalkResult r = walk(payload_of(wvb::build_block(s)));
        REQUIRE(r.status == 0);
        REQUIRE(r.seen[0].id == wvb::kIdDsd);
        CHECK(r.seen[0].data.size() == 16);
        CHECK(decode_wavpack_dsd_shift(sp(r.seen[0].data)) == shift);
    }
    CHECK(decode_wavpack_dsd_shift(sp(bytes_of({0}))) == 0);
    CHECK(decode_wavpack_dsd_shift(sp(bytes_of({31, 0xFF, 0xFF}))) == 31);
    CHECK(status_of([&] { (void)decode_wavpack_dsd_shift(sp(bytes_of({32}))); }) == AG4_INVALID_STRUCTURE);
    CHECK(status_of([&] { (void)decode_wavpack_dsd_shift(sp(bytes_of({0xFF}))); }) == AG4_INVALID_STRUCTURE);
    CHECK(status_of([&] { (void)decode_wavpack_dsd_shift(sp(Bytes{})); }) == AG4_INVALID_STRUCTURE);
}

TEST_CASE("wavpack MD5 sub-block", "[wavpack]") {
    Bytes d;
    for (unsigned i = 0; i < 16; ++i) d.push_back(static_cast<std::byte>(0xF0 - i));
    const std::array<uint8_t, 16> m = decode_wavpack_md5(sp(d));
    for (unsigned i = 0; i < 16; ++i) CHECK(m[i] == 0xF0 - i);
    for (const size_t n : {size_t{0}, size_t{15}, size_t{17}}) {
        const Bytes bad(n, std::byte{1});
        CHECK(status_of([&] { (void)decode_wavpack_md5(sp(bad)); }) == AG4_INVALID_STRUCTURE);
    }
    wvb::Params p;
    p.md5 = true;
    const wvb::Built b = wvb::build(p);
    const WalkResult r = walk(payload_of(Bytes(b.bytes.begin() + static_cast<std::ptrdiff_t>(b.block_offsets[0]),
                                               b.bytes.begin() + static_cast<std::ptrdiff_t>(b.block_offsets[0] + b.block_sizes[0]))));
    REQUIRE(r.status == 0);
    REQUIRE(r.seen[0].id == wvb::kIdMd5);
    CHECK(r.seen[0].optional);
    CHECK(decode_wavpack_md5(sp(r.seen[0].data))[0] == static_cast<uint8_t>(r.seen[0].data[0]));
}

TEST_CASE("wavpack: a whole built file, block by block", "[wavpack]") {
    wvb::Params p;
    p.channels = 6;
    p.channel_info_auto = true;
    p.info_size = 7;
    p.channel_mask = 0x3F;
    p.sample_rate = 44101;
    p.md5 = true;
    p.checksum_bytes = 4;
    p.sequences = 2;
    const wvb::Built b = wvb::build(p);
    REQUIRE(b.block_offsets.size() == 6);
    for (size_t i = 0; i < b.block_offsets.size(); ++i) {
        const Bytes block(b.bytes.begin() + static_cast<std::ptrdiff_t>(b.block_offsets[i]),
                          b.bytes.begin() + static_cast<std::ptrdiff_t>(b.block_offsets[i] + b.block_sizes[i]));
        const WavpackBlockHeader h = parse_wavpack_block_header(sp(block));
        CHECK(h.block_length == b.block_sizes[i]);
        CHECK(h.initial_block == (i % 3 == 0));
        CHECK(h.final_block == (i % 3 == 2));
        CHECK_FALSE(h.mono);   // six channels: three stereo blocks
        CHECK(h.has_checksum);
        CHECK(h.rate_index == 15);
        const WalkResult r = walk(payload_of(block));
        CHECK(r.status == 0);
        CHECK(r.returned == block.size() - 32);
        if (i % 3 == 0) {
            const Seen* info = nullptr;
            for (const Seen& s : r.seen)
                if (s.id == wvb::kIdChannelInfo) info = &s;
            REQUIRE(info != nullptr);
            const WavpackChannelInfo c = decode_wavpack_channel_info(sp(info->data));
            CHECK(c.channels == 6);
            CHECK(c.streams == 3);
            CHECK(c.mask == 0x3F);
        }
    }
}
