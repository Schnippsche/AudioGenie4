// SPDX-License-Identifier: LGPL-2.1-or-later
// The chunk walker of RIFF/RIFX/RF64/BW64/FORM and the 80-bit extended sample rate.  Expected offsets come from the sizes the builder put in,
// never from the walker; the ext80 values are the published byte patterns of the AIFF documentation and exact integer arithmetic.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/riff.hpp"
#include "io/source.hpp"
#include "support/riff_builder.hpp"

#include <array>
#include <cstring>
#include <string>

namespace rb = testsupport::riffb;
using ag4::ChunkAlphabet;
using ag4::ChunkOrder;

namespace {

rb::Bytes bytes_of(std::initializer_list<unsigned> v) {
    rb::Bytes b;
    for (unsigned x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

rb::Chunk plain(const std::string& id, size_t n) { return rb::Chunk{id, rb::Bytes(n, std::byte{0x11}), {}}; }

std::string id_of(const ag4::RiffChunk& c) { return std::string(c.id.data(), 4); }

bool valid(const char (&s)[5], ChunkAlphabet a) {
    std::array<std::byte, 4> id;
    std::memcpy(id.data(), s, 4);
    return ag4::valid_chunk_id(std::span<const std::byte, 4>(id), a);
}

std::optional<uint32_t> ext(const rb::Bytes& b) {
    REQUIRE(b.size() == 10);
    return ag4::ext80_sample_rate(std::span<const std::byte, 10>(b.data(), 10));
}

std::optional<uint32_t> ext(const std::array<uint8_t, 10>& a) {
    std::array<std::byte, 10> b;
    for (size_t i = 0; i < 10; ++i) b[i] = static_cast<std::byte>(a[i]);
    return ag4::ext80_sample_rate(std::span<const std::byte, 10>(b));
}

constexpr uint32_t kMax = 65536;

// The budgets of one walk, with the default limits (no test here comes near them).
struct Fresh {
    ag4::Budget budget{ag4::Limits{}};
    operator ag4::Budget&() { return budget; }
};

}  // namespace

TEST_CASE("riff walk: the chunks of a plain WAV in order with their ranges", "[riff]") {
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(rb::Bytes(100, std::byte{1}))});
    const ag4::MemorySource src(f);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w.chunks.size() == 2);
    CHECK(id_of(w.chunks[0]) == "fmt ");
    CHECK(w.chunks[0].header.offset == 12);
    CHECK(w.chunks[0].header.length == 8);
    CHECK(w.chunks[0].payload.offset == 20);
    CHECK(w.chunks[0].payload.length == 16);
    CHECK(w.chunks[0].declared == 16);
    CHECK_FALSE(w.chunks[0].clamped);
    CHECK(id_of(w.chunks[1]) == "data");
    CHECK(w.chunks[1].header.offset == 36);
    CHECK(w.chunks[1].payload.offset == 44);
    CHECK(w.chunks[1].payload.length == 100);
    CHECK(w.end == f.size());
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("riff walk: the pad byte behind an odd chunk", "[riff]") {
    // fmt 16 bytes at 20, "odd " with 3 bytes at 36+8=44 (pad at 47), data header at 48.
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), plain("odd ", 3), rb::data(rb::Bytes(10, std::byte{2}))});
    const ag4::MemorySource src(f);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w.chunks.size() == 3);
    CHECK(w.chunks[1].payload.offset == 44);
    CHECK(w.chunks[1].payload.length == 3);
    CHECK(id_of(w.chunks[2]) == "data");
    CHECK(w.chunks[2].header.offset == 48);
    CHECK(w.chunks[2].payload.offset == 56);
    CHECK(w.chunks[2].payload.length == 10);
    CHECK(w.end == f.size());
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("riff walk: the pad byte counts from the chunk, not from the file offset (an odd prefix)", "[riff]") {
    // An ID3v2 tag of odd size (here 3 bytes of prefix) in front of the RIFF chunk: the RIFF chunk starts at an odd file offset, so every
    // chunk lies on an odd file offset where the form is word-aligned.
    rb::Bytes f = bytes_of({0xAA, 0xBB, 0xCC});
    const rb::Bytes riff = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), plain("odd ", 3), plain("odd2", 5), rb::data(rb::Bytes(7, std::byte{2}))});
    f.insert(f.end(), riff.begin(), riff.end());
    const ag4::MemorySource src(f);
    const auto w = ag4::walk_chunks(src, 3 + 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w.chunks.size() == 4);
    CHECK(id_of(w.chunks[0]) == "fmt ");
    CHECK(id_of(w.chunks[1]) == "odd ");
    CHECK(id_of(w.chunks[2]) == "odd2");
    CHECK(id_of(w.chunks[3]) == "data");
    CHECK(w.chunks[0].payload.offset == 3 + 20);
    CHECK(w.chunks[1].payload.offset == 3 + 44);
    CHECK(w.chunks[2].payload.offset == 3 + 44 + 3 + 1 + 8);
    CHECK(w.chunks[3].payload.offset == 3 + 44 + 4 + 8 + 6 + 8);
    CHECK(w.chunks[3].payload.length == 7);
    CHECK(w.end == f.size());
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("riff walk: big endian sizes (RIFX)", "[riff]") {
    const rb::Bytes f = rb::file(rb::Form::Rifx, {rb::fmt_pcm(2, 44100, 16, 1, true), plain("odd ", 5), rb::data(rb::Bytes(300, std::byte{3}))});
    const ag4::MemorySource src(f);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Big, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w.chunks.size() == 3);
    CHECK(w.chunks[0].payload.length == 16);
    CHECK(w.chunks[1].payload.offset == 44);
    CHECK(w.chunks[1].payload.length == 5);
    CHECK(id_of(w.chunks[2]) == "data");
    CHECK(w.chunks[2].header.offset == 12 + 24 + 14);
    CHECK(w.chunks[2].payload.length == 300);   // 300 = 0x012C: a little endian reading would give 0x2C010000
    CHECK(w.end == f.size());
}

TEST_CASE("riff walk: a big endian FORM/AIFF with the IFF alphabet", "[riff]") {
    const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::comm(2, 10, 16, 44100), rb::text("(c) ", "Me"), rb::text("NAME", "Odd"),
                                                  rb::ssnd(rb::Bytes(40, std::byte{4}))});
    const ag4::MemorySource src(f);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Big, ChunkAlphabet::Iff, kMax, Fresh{});
    REQUIRE(w.chunks.size() == 4);
    CHECK(id_of(w.chunks[0]) == "COMM");
    CHECK(w.chunks[0].payload.offset == 20);
    CHECK(w.chunks[0].payload.length == 18);
    CHECK(id_of(w.chunks[1]) == "(c) ");
    CHECK(w.chunks[1].header.offset == 38);
    CHECK(w.chunks[1].payload.length == 2);
    CHECK(id_of(w.chunks[2]) == "NAME");
    CHECK(w.chunks[2].header.offset == 48);
    CHECK(w.chunks[2].payload.length == 3);
    CHECK(id_of(w.chunks[3]) == "SSND");
    CHECK(w.chunks[3].header.offset == 48 + 8 + 4);
    CHECK(w.chunks[3].payload.length == 8 + 40);
    CHECK(w.end == f.size());
    CHECK_FALSE(w.stopped_early);
    // The same bytes under the RIFF alphabet: "(c) " has parentheses, so the walk ends in front of it.
    const auto r = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Big, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(r.chunks.size() == 1);
    CHECK(r.stopped_early);
    CHECK(r.end == 38);
}

TEST_CASE("riff walk: inside a LIST, behind its 4-byte type", "[riff]") {
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8),
                                                  rb::list("INFO", {rb::zstr("INAM", "abc"), rb::zstr("IART", "ab"), rb::zstr("ICMT", "x")}),
                                                  rb::data(rb::Bytes(4, std::byte{5}))});
    const ag4::MemorySource src(f);
    const auto top = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(top.chunks.size() == 3);
    REQUIRE(id_of(top.chunks[1]) == "LIST");
    // INAM: 4 bytes, IART: 3 bytes (+pad), ICMT: 2 bytes.
    const auto& l = top.chunks[1].payload;
    const auto w = ag4::walk_chunks(src, l.offset + 4, l.end(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w.chunks.size() == 3);
    CHECK(id_of(w.chunks[0]) == "INAM");
    CHECK(w.chunks[0].header.offset == l.offset + 4);
    CHECK(w.chunks[0].payload.length == 4);
    CHECK(id_of(w.chunks[1]) == "IART");
    CHECK(w.chunks[1].header.offset == l.offset + 4 + 12);
    CHECK(w.chunks[1].payload.length == 3);
    CHECK(id_of(w.chunks[2]) == "ICMT");
    CHECK(w.chunks[2].header.offset == l.offset + 4 + 12 + 12);
    CHECK(w.chunks[2].payload.length == 2);
    CHECK(w.end == l.end());
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("riff walk: the ID alphabets", "[riff]") {
    for (ChunkAlphabet a : {ChunkAlphabet::Riff, ChunkAlphabet::Iff}) {
        CHECK(valid("fmt ", a));
        CHECK(valid("LIST", a));
        CHECK(valid("id3 ", a));
        CHECK(valid("ID3 ", a));
        CHECK(valid("ab  ", a));
        CHECK(valid("a1b2", a));
        CHECK_FALSE(valid("a b ", a));    // a blank followed by a non-blank
        CHECK_FALSE(valid(" abc", a));    // a leading blank
        CHECK_FALSE(valid("    ", a));    // no character at all
        CHECK_FALSE(valid("\0\0\0\0", a));
        CHECK_FALSE(valid("abc\x7F", a));
        CHECK_FALSE(valid("ab\x80z", a));
        CHECK_FALSE(valid("ab\tz", a));
    }
    CHECK(valid("(c) ", ChunkAlphabet::Iff));
    CHECK_FALSE(valid("(c) ", ChunkAlphabet::Riff));
    CHECK(valid("a~b!", ChunkAlphabet::Iff));
    CHECK_FALSE(valid("a~b!", ChunkAlphabet::Riff));
}

TEST_CASE("riff walk: a size past the end is clamped and ends the walk", "[riff]") {
    rb::Chunk big = rb::data(rb::Bytes(10, std::byte{6}));
    big.declared_size = 1000;
    rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), big, plain("zzzz", 4)});
    const ag4::MemorySource src(f);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w.chunks.size() == 2);
    CHECK(id_of(w.chunks[1]) == "data");
    CHECK(w.chunks[1].declared == 1000);
    CHECK(w.chunks[1].clamped);
    CHECK(w.chunks[1].payload.offset == 44);
    CHECK(w.chunks[1].payload.length == f.size() - 44);   // the rest of the file, including the bytes of the following chunk
    CHECK(w.end == f.size());
    CHECK_FALSE(w.stopped_early);   // the clamped chunk accounts for every byte up to `end`
    // The container ends earlier than the file: the clamp is to the container's `end`.
    const auto w2 = ag4::walk_chunks(src, 12, 50, ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w2.chunks.size() == 2);
    CHECK(w2.chunks[1].clamped);
    CHECK(w2.chunks[1].payload.length == 6);
    CHECK(w2.end == 50);
}

TEST_CASE("riff walk: zeros behind the chunks end the walk at their first byte", "[riff]") {
    rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), rb::data(rb::Bytes(10, std::byte{7}))});
    const size_t real = f.size();
    f.insert(f.end(), 64, std::byte{0});
    const ag4::MemorySource src(f);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    CHECK(w.chunks.size() == 2);
    CHECK(w.end == real);
    CHECK(w.stopped_early);
}

TEST_CASE("riff walk: fewer than 8 bytes for a header end the walk, exactly none end it normally", "[riff]") {
    rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8)});
    const size_t real = f.size();
    {
        const ag4::MemorySource src(f);
        const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
        CHECK(w.chunks.size() == 1);
        CHECK(w.end == real);
        CHECK_FALSE(w.stopped_early);
    }
    f.insert(f.end(), 7, std::byte{'a'});
    {
        const ag4::MemorySource src(f);
        const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
        CHECK(w.chunks.size() == 1);
        CHECK(w.end == real);
        CHECK(w.stopped_early);
    }
    f.push_back(std::byte{'a'});   // 8 bytes "aaaaaaaa": a complete header, but a size of 0x61616161 -> clamped (an ID of letters is valid)
    {
        const ag4::MemorySource src(f);
        const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
        REQUIRE(w.chunks.size() == 2);
        CHECK(w.chunks[1].clamped);
        CHECK(w.chunks[1].payload.length == 0);
        CHECK(w.chunks[1].payload.offset == f.size());
    }
}

TEST_CASE("riff walk: an odd last chunk without its pad byte is not an error", "[riff]") {
    rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), rb::data(rb::Bytes(5, std::byte{8}))});
    f.pop_back();   // the pad byte
    const ag4::MemorySource src(f);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w.chunks.size() == 2);
    CHECK_FALSE(w.chunks[1].clamped);
    CHECK(w.chunks[1].payload.length == 5);
    CHECK(w.end == f.size());
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("riff walk: more than max_chunks chunks is LimitExceeded", "[riff]") {
    std::vector<rb::Chunk> many(100000, rb::Chunk{"abcd", {}, {}});
    const rb::Bytes f = rb::file(rb::Form::Riff, many);
    const ag4::MemorySource src(f);
    try {
        (void)ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, 65536, Fresh{});
        FAIL("expected a Failure");
    } catch (const ag4::Failure& e) {
        CHECK(e.status() == AG4_LIMIT_EXCEEDED);
    }
    // Exactly max_chunks is fine.
    const auto w = ag4::walk_chunks(src, 12, 12 + 8ull * 65536, ChunkOrder::Little, ChunkAlphabet::Riff, 65536, Fresh{});
    CHECK(w.chunks.size() == 65536);
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("riff walk: 1 MB of zeros cost one read of 8 bytes", "[riff]") {
    const rb::Bytes zeros(1 << 20, std::byte{0});
    const ag4::MemorySource mem(zeros);
    const ag4::CountingSource src(mem);
    const auto w = ag4::walk_chunks(src, 0, zeros.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    CHECK(w.chunks.empty());
    CHECK(w.end == 0);
    CHECK(w.stopped_early);
    CHECK(src.calls() == 1);
    CHECK(src.bytes() == 8);
}

TEST_CASE("riff walk: exactly 8 bytes are read per chunk", "[riff]") {
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), plain("odd ", 3), rb::data(rb::Bytes(1 << 16, std::byte{9}))});
    const ag4::MemorySource mem(f);
    const ag4::CountingSource src(mem);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    CHECK(w.chunks.size() == 3);
    CHECK(src.calls() == 3);
    CHECK(src.bytes() == 24);
}

TEST_CASE("riff walk: size_of replaces 0xFFFFFFFF (RF64)", "[riff]") {
    rb::Chunk d = rb::data(rb::Bytes(10, std::byte{1}));
    d.declared_size = 0xFFFFFFFFu;
    const rb::Bytes f = rb::file(rb::Form::Rf64, {rb::ds64(0, 10, 5), rb::fmt_pcm(1, 8000, 16), d, plain("tail", 4)});
    const ag4::MemorySource src(f);
    // data is 10 bytes here, followed by "tail"; the ds64 value says 10.
    const auto size_of = [](const std::array<char, 4>& id, uint32_t declared) -> uint64_t {
        if (declared == 0xFFFFFFFFu && std::memcmp(id.data(), "data", 4) == 0) return 10;
        return declared;
    };
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{}, size_of);
    REQUIRE(w.chunks.size() == 4);
    CHECK(id_of(w.chunks[0]) == "ds64");
    CHECK(w.chunks[0].declared == 28);
    CHECK(id_of(w.chunks[2]) == "data");
    CHECK(w.chunks[2].declared == 10);
    CHECK(w.chunks[2].payload.length == 10);
    CHECK_FALSE(w.chunks[2].clamped);
    CHECK(id_of(w.chunks[3]) == "tail");
    CHECK(w.chunks[3].payload.offset == w.chunks[2].payload.end() + 8);
    // Without size_of the 0xFFFFFFFF size is clamped to the end of the file.
    const auto w2 = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{});
    REQUIRE(w2.chunks.size() == 3);
    CHECK(w2.chunks[2].clamped);
    CHECK(w2.chunks[2].declared == 0xFFFFFFFFu);
    // A ds64 size larger than the rest of the file is clamped as well, and keeps its declared value.
    const auto huge = [](const std::array<char, 4>&, uint32_t declared) -> uint64_t { return declared == 0xFFFFFFFFu ? 5'000'000'000ull : declared; };
    const auto w3 = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{}, huge);
    REQUIRE(w3.chunks.size() == 3);
    CHECK(w3.chunks[2].clamped);
    CHECK(w3.chunks[2].declared == 5'000'000'000ull);
    CHECK(w3.chunks[2].payload.end() == f.size());
}

TEST_CASE("riff walk: a 64-bit size cannot overflow a position", "[riff]") {
    rb::Chunk d = rb::data(rb::Bytes(2, std::byte{1}));
    d.declared_size = 0xFFFFFFFFu;
    const rb::Bytes f = rb::file(rb::Form::Rf64, {d});
    const ag4::MemorySource src(f);
    const auto huge = [](const std::array<char, 4>&, uint32_t) -> uint64_t { return UINT64_MAX; };
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Riff, kMax, Fresh{}, huge);
    REQUIRE(w.chunks.size() == 1);
    CHECK(w.chunks[0].clamped);
    CHECK(w.chunks[0].payload.end() == f.size());
    CHECK(w.end == f.size());
}

TEST_CASE("ext80: the published byte patterns", "[riff][ext80]") {
    CHECK(ext(bytes_of({0x40, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0})) == 44100u);
    CHECK(ext(bytes_of({0x40, 0x0E, 0xBB, 0x80, 0, 0, 0, 0, 0, 0})) == 48000u);
    CHECK(ext(bytes_of({0x40, 0x0B, 0xFA, 0x00, 0, 0, 0, 0, 0, 0})) == 8000u);
    CHECK(ext(bytes_of({0x40, 0x0D, 0xAC, 0x44, 0, 0, 0, 0, 0, 0})) == 22050u);
    CHECK(ext(bytes_of({0x40, 0x0F, 0xBB, 0x80, 0, 0, 0, 0, 0, 0})) == 96000u);
    // 11,025 = 0x2B11: top bit 13, exponent 16383 + 13 = 0x400C, mantissa 0x2B11 << 50 = 0xAC44 << 48.
    CHECK(ext(bytes_of({0x40, 0x0C, 0xAC, 0x44, 0, 0, 0, 0, 0, 0})) == 11025u);
}

TEST_CASE("ext80: rounding to the nearest integer", "[riff][ext80]") {
    auto make = [](uint16_t exp, uint64_t mantissa) {
        rb::Bytes b{static_cast<std::byte>(exp >> 8), static_cast<std::byte>(exp & 0xFF)};
        for (int i = 7; i >= 0; --i) b.push_back(static_cast<std::byte>((mantissa >> (8 * i)) & 0xFF));
        return b;
    };
    // 44100.5 = 88201 / 2: exponent 0x400E, mantissa 88201 << 47.
    CHECK(ext(make(0x400E, 88201ull << 47)) == 44101u);
    // 44100.25 = 176401 / 4 -> 44100 ; 44100.75 = 176403 / 4 -> 44101.
    CHECK(ext(make(0x400E, 176401ull << 46)) == 44100u);
    CHECK(ext(make(0x400E, 176403ull << 46)) == 44101u);
    // A tiny fraction in the last mantissa bit stays below one half.
    CHECK(ext(make(0x400E, (44100ull << 48) | 1)) == 44100u);
}

TEST_CASE("ext80: values that are no sample rate", "[riff][ext80]") {
    CHECK_FALSE(ext(bytes_of({0, 0, 0, 0, 0, 0, 0, 0, 0, 0})).has_value());                              // zero
    CHECK_FALSE(ext(bytes_of({0xC0, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0})).has_value());                 // negative
    CHECK_FALSE(ext(bytes_of({0x7F, 0xFF, 0x80, 0, 0, 0, 0, 0, 0, 0})).has_value());                    // infinity
    CHECK_FALSE(ext(bytes_of({0x7F, 0xFF, 0xC0, 0, 0, 0, 0, 0, 0, 0})).has_value());                    // NaN
    CHECK_FALSE(ext(bytes_of({0x40, 0x0E, 0x2C, 0x44, 0, 0, 0, 0, 0, 0})).has_value());                 // an unnormal: the integer bit is 0
    CHECK_FALSE(ext(bytes_of({0x00, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0x01})).has_value());                 // a denormal
    CHECK_FALSE(ext(bytes_of({0x3F, 0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0})).has_value());                    // 0.5 Hz
    CHECK_FALSE(ext(bytes_of({0x40, 0x1F, 0x80, 0, 0, 0, 0, 0, 0, 0})).has_value());                    // 2^32
    CHECK_FALSE(ext(bytes_of({0x40, 0x20, 0x80, 0, 0, 0, 0, 0, 0, 0})).has_value());                    // 2^33
    CHECK_FALSE(ext(bytes_of({0x7F, 0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0})).has_value());                    // 2^16383
    CHECK(ext(bytes_of({0x3F, 0xFF, 0x80, 0, 0, 0, 0, 0, 0, 0})) == 1u);                                // 1 Hz
}

TEST_CASE("ext80: the builder's encoding round-trips for 1..200000, 2^31 and 2^32-1", "[riff][ext80]") {
    for (uint32_t r = 1; r <= 200000; ++r) {
        const auto v = ext(rb::ext80(r));
        if (!v || *v != r) {
            FAIL("rate " << r << " does not round-trip");
        }
    }
    CHECK(ext(rb::ext80(0x80000000u)) == 0x80000000u);
    CHECK(ext(rb::ext80(0xFFFFFFFFu)) == 0xFFFFFFFFu);
    CHECK_FALSE(ext(rb::ext80(0)).has_value());
}

TEST_CASE("riff walk: each chunk header is charged to the scan budget and each chunk kept to the memory budget, up to the limits exactly", "[riff]") {
    // 10 chunks and 3 zero bytes: 10 headers read and kept; the zeros are fewer than 8 bytes and read no header
    std::vector<rb::Chunk> ten(10, rb::Chunk{"abcd", {}, {}});
    rb::Bytes f = rb::file(rb::Form::Riff, ten);
    f.insert(f.end(), 3, std::byte{0});
    const ag4::MemorySource src(f);
    ag4::Limits limits;
    limits.max_memory_per_handle = 10 * ag4::memory_bytes<ag4::RiffChunk>();
    limits.max_scan_bytes_per_analysis = 10 * 8;
    ag4::Budget budget(limits);
    const auto w = ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Iff, kMax, budget);
    CHECK(w.chunks.size() == 10);
    CHECK(w.stopped_early);
    CHECK(budget.memory.used() == limits.max_memory_per_handle);
    CHECK(budget.scan_bytes.used() == 80);
    CHECK(budget.unstructured.used() == 0);   // a chunk header is a structure
    const auto status = [&](const ag4::Limits& l) {
        ag4::Budget b(l);
        try {
            (void)ag4::walk_chunks(src, 12, f.size(), ChunkOrder::Little, ChunkAlphabet::Iff, kMax, b);
        } catch (const ag4::Failure& e) {
            return static_cast<int>(e.status());
        }
        return 0;
    };
    ag4::Limits less_memory = limits;
    less_memory.max_memory_per_handle -= 1;
    CHECK(status(less_memory) == AG4_LIMIT_EXCEEDED);
    ag4::Limits less_scan = limits;
    less_scan.max_scan_bytes_per_analysis -= 1;
    CHECK(status(less_scan) == AG4_WORK_BUDGET_EXCEEDED);
    // an ID outside the alphabet: its header is read (charged) but not kept
    rb::Bytes bad = rb::file(rb::Form::Riff, ten);
    bad.insert(bad.end(), 8, std::byte{0});
    const ag4::MemorySource bad_src(bad);
    ag4::Budget b(ag4::Limits{});
    CHECK(ag4::walk_chunks(bad_src, 12, bad.size(), ChunkOrder::Little, ChunkAlphabet::Iff, kMax, b).stopped_early);
    CHECK(b.scan_bytes.used() == 88);
    CHECK(b.memory.used() == 10 * ag4::memory_bytes<ag4::RiffChunk>());
}

TEST_CASE("riff: the alphabet of an AIFF form takes the filler ID of IFF 85, the others refuse it (A1)", "[riff]") {
    CHECK(valid("    ", ChunkAlphabet::Aiff));
    CHECK_FALSE(valid("    ", ChunkAlphabet::Iff));
    CHECK_FALSE(valid("    ", ChunkAlphabet::Riff));
    CHECK(valid("(c) ", ChunkAlphabet::Aiff));
    CHECK_FALSE(valid(" abc", ChunkAlphabet::Aiff));
    CHECK_FALSE(valid("a b ", ChunkAlphabet::Aiff));
}
