// SPDX-License-Identifier: LGPL-2.1-or-later
// The page layer of Ogg against the digest docs/formats/ogg-sources.md: the CRC (against the check value of the independent reference, pages FFmpeg's
// muxer wrote and the builder's bit-by-bit CRC), the header fields, reading one page, the forward and backward page search with resynchronisation and a
// bounded scan, and the assembly of packets across pages.  Files come from the builder (tests/support/ogg_builder.hpp, checked against the Python
// reference, ffprobe and mutagen); the expected values are the values given to the builder or bytes written by hand, never a recomputation of the code.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/ogg_page.hpp"
#include "support/ogg_builder.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ob = testsupport::oggb;
using namespace ag4;

namespace {

using Bytes = ob::Bytes;

std::span<const std::byte> sp(const Bytes& b) { return std::span<const std::byte>(b); }

Bytes text(const std::string& t) { return ob::detail::bytes_of_text(t); }

Bytes from_hex(const std::string& hex) {
    Bytes b;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) b.push_back(static_cast<std::byte>(digit(hex[i]) * 16 + digit(hex[i + 1])));
    return b;
}

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes b;
    for (const Bytes& p : parts) b.insert(b.end(), p.begin(), p.end());
    return b;
}

Bytes junk(size_t n) { return Bytes(n, std::byte{'x'}); }   // contains no capture pattern

// A page with `body` bytes in the lacing of one packet.
Bytes simple_page(uint32_t serial, uint32_t sequence, size_t body, uint8_t flags = 0, int64_t granule = 0, std::optional<uint32_t> crc = std::nullopt) {
    ob::PageSpec s;
    s.serial = serial;
    s.sequence = sequence;
    s.flags = flags;
    s.granule = granule;
    s.lacing = ob::lacing_of(body);
    s.body = ob::detail::filler(sequence + 1, body);
    s.crc_override = crc;
    return ob::build_page(s);
}

// A page of 255 segments of 255 bytes (65 307 bytes in all) with a given checksum
Bytes full_page(uint32_t sequence, std::optional<uint32_t> crc) {
    ob::PageSpec s;
    s.sequence = sequence;
    s.lacing.assign(255, 255);
    s.body = ob::detail::filler(sequence + 100, 255 * 255);
    s.crc_override = crc;
    return ob::build_page(s);
}

// Headers of 255 segments of 255 bytes back to back (282 bytes each, every one a candidate whose check reads 65 307 bytes and fails): many candidates in
// one block, so the budget has to be checked per candidate, not only per block.
Bytes dense_candidates(size_t headers, size_t total) {
    ob::PageSpec s;
    s.lacing.assign(255, 255);
    s.body = Bytes(255 * 255, std::byte{0});
    s.crc_override = 0x0BADC0DE;   // not a valid page wherever it is cut
    const Bytes page = ob::build_page(s);
    Bytes b;
    for (size_t i = 0; i < headers; ++i) b.insert(b.end(), page.begin(), page.begin() + 282);
    b.resize(total, std::byte{0});
    return b;
}

OggPage page_at(const Bytes& f, uint64_t off) {
    OggPage p;
    REQUIRE(parse_ogg_page_header(sp(f).subspan(static_cast<size_t>(off)), off, p) == OggPageFault::None);
    return p;
}

Bytes packet_bytes(const Bytes& f, const OggPacket& p) {
    Bytes b;
    for (const OggPiece& pc : p.pieces)
        b.insert(b.end(), f.begin() + static_cast<std::ptrdiff_t>(pc.offset), f.begin() + static_cast<std::ptrdiff_t>(pc.offset + pc.length));
    return b;
}

MemorySource src_of(const Bytes& b) { return MemorySource(sp(b)); }

// Runs the assembler over every page of a file of ONE stream.
struct Assembled {
    Limits limits;
    Budget budget;
    std::vector<OggPacket> packets;
    std::vector<OggPageAssembly> pages;
    bool open_at_end = false;
    Assembled() : budget(limits) {}
};

void assemble_all(Assembled& a, const Bytes& f) {
    OggPacketAssembler as(a.budget);
    uint64_t pos = 0;
    while (pos < f.size()) {
        const OggPage p = page_at(f, pos);
        a.pages.push_back(as.add_page(p, [&](OggPacket&& k) { a.packets.push_back(std::move(k)); }));
        pos = p.end();
    }
    a.open_at_end = as.open();
}

}  // namespace

// ---- the CRC

TEST_CASE("ogg page: the CRC is libogg's (polynomial 0x04c11db7, register 0, MSB first, no final XOR), not zlib's", "[ogg-page]") {
    // the check value of the independent reference (tools/check/ogg_reference.py): crc('123456789') = 0x89A1897F; zlib's CRC-32 gives 0xCBF43926
    const Bytes nine = text("123456789");
    CHECK(ogg_crc_update(0, sp(nine)) == 0x89A1897Fu);
    CHECK(ogg_crc_update(0, sp(nine)) != 0xCBF43926u);
    CHECK(ogg_crc_update(0, std::span<const std::byte>()) == 0u);
    CHECK(ogg_crc_update(0, sp(Bytes(8, std::byte{0}))) == 0u);   // the register starts at 0, so zero bytes keep it there
    CHECK(ogg_crc_update(0x12345678u, std::span<const std::byte>()) == 0x12345678u);
    // the builder's bit-by-bit definition on buffers of several sizes
    for (const size_t n : {size_t{1}, size_t{3}, size_t{255}, size_t{256}, size_t{70000}}) {
        const Bytes b = ob::detail::filler(static_cast<uint32_t>(n), n);
        CHECK(ogg_crc_update(0, sp(b)) == ob::crc(b));
    }
}

TEST_CASE("ogg page: the CRC can be fed in pieces", "[ogg-page]") {
    const Bytes b = ob::detail::filler(3, 1000);
    const uint32_t whole = ogg_crc_update(0, sp(b));
    for (const size_t cut : {size_t{0}, size_t{1}, size_t{4}, size_t{500}, size_t{999}, size_t{1000}}) {
        const uint32_t part = ogg_crc_update(0, sp(b).first(cut));
        CHECK(ogg_crc_update(part, sp(b).subspan(cut)) == whole);
    }
}

TEST_CASE("ogg page: the pages FFmpeg's muxer wrote have the checksum the code computes", "[ogg-page]") {
    // ffmpeg 8.1 -bitexact, libopus and libvorbis: the first page of each file (the same bytes as in test_ogg_builder.cpp)
    const Bytes opus = from_hex("4f6767530002000000000000000000000000000000001cd5c5f701134f707573486561640102380180bb0000000000");
    const Bytes vorbis = from_hex("4f6767530002000000000000000000000000000000006bb9d95a011e01766f72626973000000000280bb00000000000080b5010000000000b801");
    CHECK(ogg_page_crc(sp(opus)) == 0xF7C5D51Cu);   // the stored bytes 1c d5 c5 f7, little endian
    CHECK(ogg_page_crc(sp(vorbis)) == 0x5AD9B96Bu);
    CHECK(ogg_page_crc_ok(sp(opus)));
    CHECK(ogg_page_crc_ok(sp(vorbis)));
    for (const Bytes* page : {&opus, &vorbis}) {   // one flipped bit anywhere in the page breaks it
        for (size_t i = 0; i < page->size(); ++i) {
            Bytes bad = *page;
            bad[i] ^= std::byte{0x10};
            CHECK_FALSE(ogg_page_crc_ok(sp(bad)));
        }
    }
    CHECK_FALSE(ogg_page_crc_ok(sp(opus).first(opus.size() - 1)));   // the page is cut
    CHECK(ogg_page_crc_ok(sp(cat({opus, junk(10)}))));               // bytes behind the page are not part of it
}

TEST_CASE("ogg page: the checksum field counts as zero, also in a span that ends inside it", "[ogg-page]") {
    const Bytes page = simple_page(1, 0, 40);
    for (size_t n = 0; n <= 60; ++n) {
        Bytes zeroed(page.begin(), page.begin() + static_cast<std::ptrdiff_t>(n));
        for (size_t i = 22; i < std::min<size_t>(n, 26); ++i) zeroed[i] = std::byte{0};
        CHECK(ogg_page_crc(sp(page).first(n)) == ob::crc(zeroed));
    }
}

// ---- the header

TEST_CASE("ogg page: every header field", "[ogg-page]") {
    ob::PageSpec s;
    s.flags = ob::kContinued | ob::kBos | ob::kEos;
    s.granule = -2;
    s.serial = 0xDEADBEEF;
    s.sequence = 0xFFFFFFFE;
    s.lacing = {255, 255, 10, 0, 7};
    s.body = ob::detail::filler(1, 255 + 255 + 10 + 0 + 7);
    const Bytes b = ob::build_page(s);
    OggPage p;
    REQUIRE(parse_ogg_page_header(sp(b), 1234, p) == OggPageFault::None);
    CHECK(p.offset == 1234);
    CHECK(p.flags == 7);
    CHECK(p.continued);
    CHECK(p.bos);
    CHECK(p.eos);
    CHECK(p.granule == -2);
    CHECK(p.serial == 0xDEADBEEFu);
    CHECK(p.sequence == 0xFFFFFFFEu);
    CHECK(p.crc == ob::crc(cat({Bytes(b.begin(), b.begin() + 22), Bytes(4, std::byte{0}), Bytes(b.begin() + 26, b.end())})));
    CHECK(p.segment_count == 5);
    CHECK(p.header_size == 32);
    CHECK(p.body_size == 527);
    CHECK(p.page_size == 559);
    CHECK(p.page_size == b.size());
    CHECK(std::vector<uint8_t>(p.lacing.begin(), p.lacing.begin() + 5) == std::vector<uint8_t>{255, 255, 10, 0, 7});
    CHECK(p.body_offset() == 1234 + 32);
    CHECK(p.end() == 1234 + 559);
}

TEST_CASE("ogg page: the flags are read one by one", "[ogg-page]") {
    for (uint8_t f = 0; f < 8; ++f) {
        const Bytes b = simple_page(1, 0, 3, f);
        const OggPage p = page_at(b, 0);
        CHECK(p.continued == ((f & 1) != 0));
        CHECK(p.bos == ((f & 2) != 0));
        CHECK(p.eos == ((f & 4) != 0));
        CHECK(p.flags == f);
    }
}

TEST_CASE("ogg page: the empty page, the largest page, zero lacing values", "[ogg-page]") {
    ob::PageSpec s;   // no segments: 27 bytes
    const OggPage empty = page_at(ob::build_page(s), 0);
    CHECK(empty.segment_count == 0);
    CHECK(empty.page_size == 27);
    CHECK(empty.body_size == 0);
    const OggPage full = page_at(full_page(0, std::nullopt), 0);
    CHECK(full.segment_count == 255);
    CHECK(full.header_size == 282);
    CHECK(full.body_size == 65025);
    CHECK(full.page_size == 65307);
    CHECK(full.page_size == kOggMaxPageSize);
    s.lacing = {0, 0, 0};
    const OggPage zeros = page_at(ob::build_page(s), 0);
    CHECK(zeros.body_size == 0);
    CHECK(zeros.page_size == 30);
}

TEST_CASE("ogg page: header faults", "[ogg-page]") {
    const Bytes good = simple_page(1, 0, 300);   // lacing 255, 45
    OggPage unchanged;
    unchanged.serial = 77;
    OggPage out = unchanged;
    CHECK(parse_ogg_page_header(sp(good), 0, out) == OggPageFault::None);
    // a bad capture pattern, whatever its length
    out = unchanged;
    CHECK(parse_ogg_page_header(sp(cat({text("OggT"), Bytes(good.begin() + 4, good.end())})), 0, out) == OggPageFault::BadCapture);
    CHECK(parse_ogg_page_header(sp(text("Ox")), 0, out) == OggPageFault::BadCapture);
    CHECK(out.serial == 77);
    // too short: nothing, a prefix of the pattern, 26 bytes, the segment table cut
    CHECK(parse_ogg_page_header(std::span<const std::byte>(), 0, out) == OggPageFault::Truncated);
    CHECK(parse_ogg_page_header(sp(text("Og")), 0, out) == OggPageFault::Truncated);
    CHECK(parse_ogg_page_header(sp(good).first(26), 0, out) == OggPageFault::Truncated);
    CHECK(parse_ogg_page_header(sp(good).first(28), 0, out) == OggPageFault::Truncated);   // 2 segments need 29
    CHECK(parse_ogg_page_header(sp(good).first(29), 0, out) == OggPageFault::None);       // the body is not part of the header
    CHECK(out.page_size == 27 + 2 + 300);
    // the version
    ob::PageSpec s;
    s.version = 1;
    out = unchanged;
    CHECK(parse_ogg_page_header(sp(ob::build_page(s)), 0, out) == OggPageFault::BadVersion);
    CHECK(out.serial == 77);
    s.version = 0xFF;
    CHECK(parse_ogg_page_header(sp(ob::build_page(s)), 0, out) == OggPageFault::BadVersion);
    for (const OggPageFault f : {OggPageFault::None, OggPageFault::Truncated, OggPageFault::BadCapture, OggPageFault::BadVersion, OggPageFault::BadCrc})
        CHECK(std::string(ogg_page_fault_text(f)).size() > 3);
}

// ---- reading one page

TEST_CASE("ogg page: read_ogg_page checks the size against the file and the CRC", "[ogg-page]") {
    const Bytes page = simple_page(5, 3, 700, ob::kBos, 1234);
    const Bytes f = cat({junk(50), page, junk(9)});
    const MemorySource src = src_of(f);
    OggPageRead r = read_ogg_page(src, 50, f.size());
    CHECK(r.fault == OggPageFault::None);
    CHECK(r.header_ok);
    CHECK(r.page.offset == 50);
    CHECK(r.page.serial == 5);
    CHECK(r.page.granule == 1234);
    CHECK(r.page.page_size == page.size());
    CHECK(r.bytes_read >= page.size());
    CHECK(r.bytes_read <= page.size() + 282);
    // the end of the region cuts the page: Truncated, but the header is known
    r = read_ogg_page(src, 50, 50 + page.size() - 1);
    CHECK(r.fault == OggPageFault::Truncated);
    CHECK(r.header_ok);
    CHECK(r.page.page_size == page.size());
    // an end beyond the source is the source's size
    r = read_ogg_page(src, 50, f.size() + 1000000);
    CHECK(r.fault == OggPageFault::None);
    // the file ends inside the page
    const Bytes cut(f.begin(), f.begin() + 50 + 600);
    const MemorySource cutsrc = src_of(cut);
    r = read_ogg_page(cutsrc, 50, 1000000);
    CHECK(r.fault == OggPageFault::Truncated);
    CHECK(r.header_ok);
    // nothing to read, or not a page
    CHECK(read_ogg_page(src, f.size(), f.size() + 5).fault == OggPageFault::Truncated);
    CHECK_FALSE(read_ogg_page(src, f.size(), f.size() + 5).header_ok);
    r = read_ogg_page(src, 0, f.size());
    CHECK(r.fault == OggPageFault::BadCapture);
    CHECK_FALSE(r.header_ok);
    CHECK(read_ogg_page(src, 50, 60).fault == OggPageFault::Truncated);   // the end leaves less than a header
    CHECK_FALSE(read_ogg_page(src, 50, 60).header_ok);
}

TEST_CASE("ogg page: read_ogg_page finds a wrong checksum wherever the damage is", "[ogg-page]") {
    const Bytes page = simple_page(5, 3, 20000);   // more than one slice of the CRC loop
    for (const size_t at : {size_t{5}, size_t{6}, size_t{14}, size_t{18}, size_t{22}, size_t{25}, size_t{27}, size_t{300}, size_t{9000}, page.size() - 1}) {
        Bytes bad = page;
        bad[at] ^= std::byte{0x01};
        const MemorySource src = src_of(bad);
        const OggPageRead r = read_ogg_page(src, 0, bad.size());
        CHECK(r.fault == OggPageFault::BadCrc);
        CHECK(r.header_ok);
    }
    const Bytes wrong = simple_page(5, 3, 40, 0, 0, 0xDEADBEEF);
    const MemorySource src = src_of(wrong);
    const OggPageRead r = read_ogg_page(src, 0, wrong.size());
    CHECK(r.fault == OggPageFault::BadCrc);
    CHECK(r.page.crc == 0xDEADBEEFu);
    // the largest page
    const Bytes full = full_page(0, std::nullopt);
    const MemorySource fsrc = src_of(full);
    CHECK(read_ogg_page(fsrc, 0, full.size()).fault == OggPageFault::None);
    // a page of only a header
    const Bytes empty = ob::build_page(ob::PageSpec{});
    const MemorySource esrc = src_of(empty);
    CHECK(read_ogg_page(esrc, 0, empty.size()).fault == OggPageFault::None);
}

// ---- the forward search

TEST_CASE("ogg page: find_ogg_page skips junk before, between and after pages", "[ogg-page]") {
    const Bytes p0 = simple_page(1, 0, 100, ob::kBos);
    const Bytes p1 = simple_page(1, 1, 50);
    const Bytes p2 = simple_page(1, 2, 10, ob::kEos);
    const Bytes f = cat({junk(13), p0, p1, junk(7), p2, junk(30)});
    const MemorySource src = src_of(f);
    OggPageSearch r = find_ogg_page(src, 0, f.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.offset == 13);
    CHECK(r.page.sequence == 0);
    CHECK(r.skipped == 13);
    CHECK_FALSE(r.exhausted);
    r = find_ogg_page(src, r.page.end(), f.size(), 1 << 20);   // directly behind
    REQUIRE(r.found);
    CHECK(r.page.sequence == 1);
    CHECK(r.skipped == 0);
    r = find_ogg_page(src, r.page.end(), f.size(), 1 << 20);   // behind 7 junk bytes
    REQUIRE(r.found);
    CHECK(r.page.sequence == 2);
    CHECK(r.skipped == 7);
    CHECK(r.page.offset == 13 + p0.size() + p1.size() + 7);
    r = find_ogg_page(src, r.page.end(), f.size(), 1 << 20);   // only junk behind
    CHECK_FALSE(r.found);
    CHECK_FALSE(r.exhausted);
    CHECK(r.scanned >= 30);
    // from the middle of a page: the next page is found, the rest of the page is skipped
    r = find_ogg_page(src, 14, f.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.sequence == 1);
    CHECK(r.skipped == p0.size() - 1);
}

TEST_CASE("ogg page: find_ogg_page moves on one byte after a bad capture pattern or a bad checksum", "[ogg-page]") {
    const Bytes good = simple_page(1, 5, 60, 0, 99);
    // decoys: the pattern alone, the pattern with a version 1 header, a header with a wrong checksum, a header that reaches past the end
    Bytes version1 = simple_page(1, 0, 10);
    version1[4] = std::byte{1};
    const Bytes decoys = cat({text("OggS"), text("OggSOggS"), version1, simple_page(1, 1, 30, 0, 0, 0x12345678), junk(3)});
    const Bytes f = cat({decoys, good});
    const MemorySource src = src_of(f);
    const OggPageSearch r = find_ogg_page(src, 0, f.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.sequence == 5);
    CHECK(r.page.granule == 99);
    CHECK(r.skipped == decoys.size());
    CHECK(r.rejected >= 4);
    // a page with a wrong checksum that holds a valid page in its body: the valid page is found one byte later, as libogg does
    const Bytes inner = simple_page(2, 0, 20, ob::kBos);
    ob::PageSpec outer;
    outer.lacing = ob::lacing_of(inner.size() + 5);
    outer.body = cat({inner, junk(5)});
    outer.crc_override = 0;
    const Bytes g = cat({ob::build_page(outer)});
    const MemorySource gsrc = src_of(g);
    const OggPageSearch s = find_ogg_page(gsrc, 0, g.size(), 1 << 20);
    REQUIRE(s.found);
    CHECK(s.page.serial == 2);
    CHECK(s.page.offset == 27 + outer.lacing.size());
    CHECK(s.rejected == 1);
}

TEST_CASE("ogg page: find_ogg_page respects the end of the region and the end of the file", "[ogg-page]") {
    const Bytes p0 = simple_page(1, 0, 100);
    const Bytes p1 = simple_page(1, 1, 100);
    const Bytes f = cat({p0, p1});
    const MemorySource src = src_of(f);
    CHECK(find_ogg_page(src, 0, p0.size(), 1 << 20).found);
    CHECK_FALSE(find_ogg_page(src, 1, p0.size(), 1 << 20).found);   // the second page is behind the end
    CHECK_FALSE(find_ogg_page(src, p0.size(), p0.size() + p1.size() - 1, 1 << 20).found);   // the second page is cut by the end
    const Bytes cut(f.begin(), f.end() - 1);
    const MemorySource cutsrc = src_of(cut);
    CHECK(find_ogg_page(cutsrc, 0, 1 << 20, 1 << 20).found);
    CHECK_FALSE(find_ogg_page(cutsrc, p0.size(), 1 << 20, 1 << 20).found);   // the file ends inside the second page
    CHECK_FALSE(find_ogg_page(src, f.size(), f.size(), 1 << 20).found);
    CHECK_FALSE(find_ogg_page(src, f.size() + 10, f.size() + 20, 1 << 20).found);
    const Bytes none;
    const MemorySource empty = src_of(none);
    CHECK_FALSE(find_ogg_page(empty, 0, 100, 1 << 20).found);
}

TEST_CASE("ogg page: find_ogg_page sees a capture pattern that straddles the end of a block", "[ogg-page]") {
    const Bytes page = simple_page(1, 0, 30);
    for (size_t n = 16370; n <= 16400; ++n) {   // the page starts around the 16 KiB block boundary
        const Bytes f = cat({junk(n), page});
        const MemorySource src = src_of(f);
        const OggPageSearch r = find_ogg_page(src, 0, f.size(), 1 << 20);
        INFO("junk " << n);
        REQUIRE(r.found);
        CHECK(r.page.offset == n);
        CHECK(r.skipped == n);
    }
    for (size_t n = 2 * 16384 - 20; n <= 2 * 16384 + 20; ++n) {   // the second boundary (the blocks advance by 16381)
        const Bytes f = cat({junk(n), page});
        const MemorySource src = src_of(f);
        const OggPageSearch r = find_ogg_page(src, 0, f.size(), 1 << 20);
        INFO("junk " << n);
        REQUIRE(r.found);
        CHECK(r.page.offset == n);
    }
}

TEST_CASE("ogg page: find_ogg_page is bounded by max_scan whatever the input", "[ogg-page]") {
    const Bytes page = simple_page(1, 0, 30);
    // plain junk: the work is the junk, and a budget below it stops the search
    const Bytes f = cat({junk(100000), page});
    const MemorySource src = src_of(f);
    OggPageSearch r = find_ogg_page(src, 0, f.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.scanned >= 100000);
    CHECK(r.scanned <= 100000 + 3 * (100000 / 16380 + 1) + 400);   // the 3 bytes of overlap per block and the check of the page
    r = find_ogg_page(src, 0, f.size(), 20000);
    CHECK_FALSE(r.found);
    CHECK(r.exhausted);
    CHECK(r.scanned <= 20000);   // plain junk has no candidates: the blocks are cut to the budget
    r = find_ogg_page(src, 0, f.size(), 0);
    CHECK_FALSE(r.found);
    CHECK(r.exhausted);
    CHECK(r.scanned == 0);

    // adversarial: ten full-size pages with wrong checksums, each a candidate whose check reads 65 307 bytes
    Bytes bad;
    for (uint32_t i = 0; i < 10; ++i) bad = cat({bad, full_page(i, 0)});
    const MemorySource bsrc = src_of(bad);
    r = find_ogg_page(bsrc, 0, bad.size(), 200000);
    CHECK_FALSE(r.found);
    CHECK(r.exhausted);
    CHECK(r.scanned >= 200000);
    CHECK(r.scanned <= 200000 + kOggMaxPageSize);
    CHECK(r.rejected < 10);
    r = find_ogg_page(bsrc, 0, bad.size(), 1 << 30);   // with room, all ten are checked and refused
    CHECK_FALSE(r.found);
    CHECK_FALSE(r.exhausted);
    CHECK(r.rejected == 10);
    CHECK(r.scanned >= bad.size());
    CHECK(r.scanned <= 2 * bad.size() + 10 * 400);
}

TEST_CASE("ogg page: find_ogg_page checks the budget per candidate", "[ogg-page]") {
    const Bytes f = dense_candidates(100, 100 * 282 + 70000);
    const MemorySource src = src_of(f);
    const OggPageSearch r = find_ogg_page(src, 0, f.size(), 200000);
    CHECK_FALSE(r.found);
    CHECK(r.exhausted);
    CHECK(r.scanned <= 200000 + kOggMaxPageSize);
    CHECK(r.rejected >= 1);
}

// ---- the backward search

TEST_CASE("ogg page: find_last_ogg_page finds the last page and the junk behind it", "[ogg-page]") {
    const Bytes p0 = simple_page(1, 0, 100, ob::kBos);
    const Bytes p1 = simple_page(1, 1, 3000);
    const Bytes p2 = simple_page(1, 2, 10, ob::kEos, 777);
    const Bytes tags = cat({text("TAG"), junk(125)});   // an ID3v1-sized tail
    const Bytes f = cat({junk(20), p0, p1, p2, tags});
    const MemorySource src = src_of(f);
    OggPageSearch r = find_last_ogg_page(src, 0, f.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.sequence == 2);
    CHECK(r.page.granule == 777);
    CHECK(r.page.offset == 20 + p0.size() + p1.size());
    CHECK(r.skipped == tags.size());
    // without junk behind
    r = find_last_ogg_page(src, 0, 20 + p0.size() + p1.size() + p2.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.skipped == 0);
    CHECK(r.page.sequence == 2);
    // a smaller region: the page before
    r = find_last_ogg_page(src, 0, 20 + p0.size() + p1.size() + p2.size() - 1, 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.sequence == 1);   // the last page is cut by `end`
    CHECK(r.skipped == p2.size() - 1);
    // one page only, a region that starts in it
    r = find_last_ogg_page(src, 20 + p0.size(), 20 + p0.size() + p1.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.sequence == 1);
    r = find_last_ogg_page(src, 20 + p0.size() + 1, 20 + p0.size() + p1.size(), 1 << 20);   // `begin` is behind the start of that page
    CHECK_FALSE(r.found);
    // no page
    const Bytes j = junk(1000);
    const MemorySource jsrc = src_of(j);
    r = find_last_ogg_page(jsrc, 0, j.size(), 1 << 20);
    CHECK_FALSE(r.found);
    CHECK_FALSE(r.exhausted);
    const Bytes none;
    const MemorySource nsrc = src_of(none);
    CHECK_FALSE(find_last_ogg_page(nsrc, 0, 0, 1 << 20).found);
    CHECK_FALSE(find_last_ogg_page(src, 5, 5, 1 << 20).found);
}

TEST_CASE("ogg page: find_last_ogg_page skips a corrupted or cut last page", "[ogg-page]") {
    const Bytes p0 = simple_page(1, 0, 100, ob::kBos);
    const Bytes p1 = simple_page(1, 1, 500, 0, 5);
    const Bytes p2 = simple_page(1, 2, 400, ob::kEos, 9);
    Bytes damaged = p2;
    damaged[damaged.size() - 3] ^= std::byte{0x40};
    const Bytes f = cat({p0, p1, damaged});
    const MemorySource src = src_of(f);
    OggPageSearch r = find_last_ogg_page(src, 0, f.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.sequence == 1);
    CHECK(r.skipped == damaged.size());
    CHECK(r.rejected >= 1);
    // the file is cut inside the last page
    const Bytes cut(f.begin(), f.end() - 100);
    const MemorySource csrc = src_of(cut);
    r = find_last_ogg_page(csrc, 0, cut.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.sequence == 1);
    CHECK(r.skipped == p2.size() - 100);
    // every page damaged
    Bytes d0 = p0, d1 = p1;
    d0[30] ^= std::byte{1};
    d1[30] ^= std::byte{1};
    const Bytes all = cat({d0, d1, damaged});
    const MemorySource asrc = src_of(all);
    r = find_last_ogg_page(asrc, 0, all.size(), 1 << 20);
    CHECK_FALSE(r.found);
    CHECK_FALSE(r.exhausted);
    CHECK(r.rejected >= 3);
    // a page with a wrong checksum that holds a valid page in its body: the inner page is the last valid one
    const Bytes inner = simple_page(2, 0, 20, ob::kBos);
    ob::PageSpec outer;
    outer.lacing = ob::lacing_of(inner.size() + 5);
    outer.body = cat({inner, junk(5)});
    outer.crc_override = 0;
    const Bytes g = cat({p0, ob::build_page(outer)});
    const MemorySource gsrc = src_of(g);
    r = find_last_ogg_page(gsrc, 0, g.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.page.serial == 2);
    CHECK(r.skipped == 5);
}

TEST_CASE("ogg page: find_last_ogg_page sees a capture pattern that straddles the start of a block", "[ogg-page]") {
    const Bytes page = simple_page(1, 0, 150);
    for (int k = -4; k <= 6; ++k) {   // the page starts a few bytes before or behind the start of the first block from the end
        const size_t behind = static_cast<size_t>(16384 + k) - page.size();
        const Bytes f = cat({junk(50), page, junk(behind)});
        const MemorySource src = src_of(f);
        const OggPageSearch r = find_last_ogg_page(src, 0, f.size(), 1 << 20);
        INFO("k " << k);
        REQUIRE(r.found);
        CHECK(r.page.offset == 50);
        CHECK(r.skipped == behind);
    }
    for (int k = -4; k <= 6; ++k) {   // and the second block
        const size_t behind = static_cast<size_t>(2 * 16384 - 3 + k) - page.size();
        const Bytes f = cat({junk(50), page, junk(behind)});
        const MemorySource src = src_of(f);
        const OggPageSearch r = find_last_ogg_page(src, 0, f.size(), 1 << 20);
        INFO("k2 " << k);
        REQUIRE(r.found);
        CHECK(r.page.offset == 50);
    }
}

TEST_CASE("ogg page: find_last_ogg_page is bounded by max_scan whatever the input", "[ogg-page]") {
    const Bytes page = simple_page(1, 0, 30);
    const Bytes f = cat({page, junk(100000)});
    const MemorySource src = src_of(f);
    OggPageSearch r = find_last_ogg_page(src, 0, f.size(), 1 << 20);
    REQUIRE(r.found);
    CHECK(r.skipped == 100000);
    CHECK(r.scanned >= 100000);
    CHECK(r.scanned <= 100000 + 3 * (100000 / 16380 + 2) + 16384);
    r = find_last_ogg_page(src, 0, f.size(), 20000);
    CHECK_FALSE(r.found);
    CHECK(r.exhausted);
    CHECK(r.scanned <= 20000);
    r = find_last_ogg_page(src, 0, f.size(), 0);
    CHECK(r.exhausted);
    CHECK(r.scanned == 0);

    Bytes bad;   // adversarial: pages with wrong checksums that each cost a full read
    for (uint32_t i = 0; i < 10; ++i) bad = cat({bad, full_page(i, 0)});
    const MemorySource bsrc = src_of(bad);
    r = find_last_ogg_page(bsrc, 0, bad.size(), 200000);
    CHECK_FALSE(r.found);
    CHECK(r.exhausted);
    CHECK(r.scanned <= 200000 + kOggMaxPageSize);
    r = find_last_ogg_page(bsrc, 0, bad.size(), 1 << 30);
    CHECK_FALSE(r.found);
    CHECK_FALSE(r.exhausted);
    CHECK(r.rejected == 10);
}

TEST_CASE("ogg page: find_last_ogg_page checks the budget per candidate", "[ogg-page]") {
    const Bytes f = dense_candidates(100, 100 * 282 + 70000);
    const MemorySource src = src_of(f);
    const OggPageSearch r = find_last_ogg_page(src, 0, f.size(), 200000);
    CHECK_FALSE(r.found);
    CHECK(r.exhausted);
    CHECK(r.scanned <= 200000 + kOggMaxPageSize);
}

// ---- packets

TEST_CASE("ogg page: packets of one page, and the zero-length packet", "[ogg-page]") {
    ob::Packet a, b, c;
    a.data = ob::detail::filler(1, 100);
    b.data = Bytes();
    c.data = ob::detail::filler(3, 7);
    c.granule = 700;
    ob::PageOptions o;
    o.bos = false;   // no page of its own for the first packet
    const ob::Paged pg = ob::paginate({a, b, c}, o);
    REQUIRE(pg.pages.size() == 1);
    const Bytes f = pg.pages[0];
    Assembled as;
    assemble_all(as, f);
    REQUIRE(as.packets.size() == 3);
    CHECK(packet_bytes(f, as.packets[0]) == a.data);
    CHECK(as.packets[1].size == 0);
    CHECK(as.packets[1].pieces.empty());
    CHECK(packet_bytes(f, as.packets[2]) == c.data);
    CHECK(as.pages[0].packets == 3);
    // the granule belongs to the last packet that finishes on the page
    CHECK_FALSE(as.packets[0].has_granule);
    CHECK_FALSE(as.packets[1].has_granule);
    CHECK(as.packets[2].has_granule);
    CHECK(as.packets[2].granule == 700);
    CHECK(as.packets[2].end_page_offset == 0);
    CHECK_FALSE(as.open_at_end);
}

TEST_CASE("ogg page: a packet over two and three pages, and the lacing at 255", "[ogg-page]") {
    for (const size_t max_segments : {size_t{255}, size_t{100}, size_t{3}, size_t{1}}) {
        for (const size_t n : {size_t{0}, size_t{1}, size_t{254}, size_t{255}, size_t{256}, size_t{509}, size_t{510}, size_t{511}, size_t{765}, size_t{70000},
                               size_t{200000}}) {
            ob::Packet a, b;
            a.data = ob::detail::filler(static_cast<uint32_t>(n), n);
            a.granule = 10;
            b.data = ob::detail::filler(9, 5);
            b.granule = 20;
            ob::PageOptions o;
            o.max_segments = max_segments;
            const ob::Paged pg = ob::paginate({a, b}, o);
            Bytes f;
            for (const Bytes& p : pg.pages) f.insert(f.end(), p.begin(), p.end());
            Assembled as;
            assemble_all(as, f);
            INFO("max_segments " << max_segments << " size " << n << " pages " << pg.pages.size());
            REQUIRE(as.packets.size() == 2);
            CHECK(packet_bytes(f, as.packets[0]) == a.data);
            CHECK(as.packets[0].size == n);
            CHECK(packet_bytes(f, as.packets[1]) == b.data);
            CHECK_FALSE(as.open_at_end);
            // one piece per page the packet touches (empty parts are no piece)
            size_t touched = 0;
            for (const ob::PageInfo& info : pg.info)
                for (const ob::Piece& pc : info.pieces)
                    if (pc.packet == 0) ++touched;
            CHECK(as.packets[0].pieces.size() == touched);
            for (const OggPiece& pc : as.packets[0].pieces) CHECK(pc.length >= 1);
            // a page entirely spanned by one packet has the granule -1; the packet that ends later carries the granule of that page
            CHECK(as.packets[1].has_granule);
            CHECK(as.packets[1].granule == 20);
        }
    }
    // three pages, by hand: 255 | 255 | 10 (lacing 255 at the end of the first two pages)
    ob::PageSpec s;
    s.lacing = {255};
    s.body = ob::detail::filler(1, 255);
    s.granule = -1;
    const Bytes p0 = ob::build_page(s);
    s.flags = ob::kContinued;
    s.sequence = 1;
    s.body = ob::detail::filler(2, 255);
    const Bytes p1 = ob::build_page(s);
    s.sequence = 2;
    s.lacing = {10};
    s.body = ob::detail::filler(3, 10);
    s.granule = 4242;
    const Bytes p2 = ob::build_page(s);
    const Bytes f = cat({p0, p1, p2});
    Assembled as;
    assemble_all(as, f);
    REQUIRE(as.packets.size() == 1);
    CHECK(as.packets[0].pieces.size() == 3);
    CHECK(as.packets[0].size == 520);
    CHECK(as.packets[0].end_page_offset == p0.size() + p1.size());
    CHECK(as.packets[0].granule == 4242);
    CHECK(as.pages[0].ends_open);
    CHECK(as.pages[1].ends_open);
    CHECK_FALSE(as.pages[2].ends_open);
    CHECK(as.pages[0].packets == 0);
    CHECK(as.pages[2].packets == 1);
    CHECK_FALSE(as.pages[0].granule_without_packet);   // granule -1 and nothing finished: consistent
}

TEST_CASE("ogg page: a packet of 255 bytes ends with a lacing value of 0 on the next page", "[ogg-page]") {
    ob::Packet a, b;
    a.data = ob::detail::filler(1, 255);
    b.data = ob::detail::filler(2, 4);
    ob::PageOptions o;
    o.max_segments = 1;
    const ob::Paged pg = ob::paginate({a, b}, o);
    REQUIRE(pg.pages.size() == 3);   // 255 | 0 (continued) | 4
    Bytes f;
    for (const Bytes& p : pg.pages) f.insert(f.end(), p.begin(), p.end());
    Assembled as;
    assemble_all(as, f);
    REQUIRE(as.packets.size() == 2);
    CHECK(as.packets[0].size == 255);
    CHECK(as.packets[0].pieces.size() == 1);   // the second page adds no bytes
    CHECK(as.pages[0].ends_open);
    CHECK(as.pages[1].packets == 1);
    CHECK_FALSE(as.pages[1].ends_open);
    CHECK_FALSE(as.pages[1].continued_without_open);
}

TEST_CASE("ogg page: a granule other than -1 on a page where no packet finishes is reported", "[ogg-page]") {
    ob::PageSpec s;
    s.lacing = {255};
    s.body = ob::detail::filler(1, 255);
    s.granule = 7;
    Assembled as;
    assemble_all(as, ob::build_page(s));
    CHECK(as.pages[0].granule_without_packet);
    CHECK(as.pages[0].ends_open);
    CHECK(as.packets.empty());
    s.granule = -1;
    Assembled as2;
    assemble_all(as2, ob::build_page(s));
    CHECK_FALSE(as2.pages[0].granule_without_packet);
    // granule -1 on a page where packets finish: they carry no granule
    s.lacing = {10, 20};
    s.body = ob::detail::filler(1, 30);
    Assembled as3;
    assemble_all(as3, ob::build_page(s));
    REQUIRE(as3.packets.size() == 2);
    CHECK_FALSE(as3.packets[0].has_granule);
    CHECK_FALSE(as3.packets[1].has_granule);
    // the granule 0 is a granule
    s.granule = 0;
    Assembled as4;
    assemble_all(as4, ob::build_page(s));
    CHECK_FALSE(as4.packets[0].has_granule);
    CHECK(as4.packets[1].has_granule);
    CHECK(as4.packets[1].granule == 0);
}

TEST_CASE("ogg page: continuation flags that do not fit the lacing", "[ogg-page]") {
    // a continued flag on the first page: the first packet piece (up to its end) is dropped, the next packet is kept
    ob::PageSpec s;
    s.flags = ob::kContinued;
    s.lacing = {10, 20};
    s.body = ob::detail::filler(1, 30);
    Bytes f = ob::build_page(s);
    Assembled a;
    assemble_all(a, f);
    CHECK(a.pages[0].continued_without_open);
    REQUIRE(a.packets.size() == 1);
    CHECK(a.packets[0].size == 20);
    CHECK(a.packets[0].pieces[0].offset == 27 + 2 + 10);
    CHECK(a.pages[0].packets == 1);

    // a continued page behind a page that did not end with 255
    ob::PageSpec s0;
    s0.lacing = {40};
    s0.body = ob::detail::filler(1, 40);
    ob::PageSpec s1 = s;
    s1.sequence = 1;
    f = cat({ob::build_page(s0), ob::build_page(s1)});
    Assembled b;
    assemble_all(b, f);
    CHECK_FALSE(b.pages[0].continued_without_open);
    CHECK(b.pages[1].continued_without_open);
    CHECK(b.packets.size() == 2);   // the 40 bytes and the 20

    // a page without the continued flag behind a page that ended with 255: the open packet is dropped
    s0.lacing = {255};
    s0.body = ob::detail::filler(1, 255);
    s1.flags = 0;
    s1.lacing = {5};
    s1.body = ob::detail::filler(2, 5);
    f = cat({ob::build_page(s0), ob::build_page(s1)});
    Assembled c;
    assemble_all(c, f);
    CHECK(c.pages[0].ends_open);
    CHECK(c.pages[1].open_packet_dropped);
    REQUIRE(c.packets.size() == 1);
    CHECK(c.packets[0].size == 5);
    CHECK(c.packets[0].pieces.size() == 1);

    // a continued page whose only segment is 255: the dropped packet goes on, nothing is open
    s.lacing = {255};
    s.body = ob::detail::filler(1, 255);
    Assembled d;
    assemble_all(d, ob::build_page(s));
    CHECK(d.pages[0].continued_without_open);
    CHECK(d.pages[0].ends_open);
    CHECK_FALSE(d.open_at_end);
    CHECK(d.packets.empty());
}

TEST_CASE("ogg page: a page without segments inside a packet leaves it open", "[ogg-page]") {
    // RFC 3533 6: a lacing value below 255 ends a packet, and a page without segments has none
    ob::PageSpec s0, empty, s2;
    s0.lacing = {255};
    s0.body = ob::detail::filler(1, 255);
    empty.flags = ob::kContinued;
    empty.granule = -1;
    empty.sequence = 1;
    s2.flags = ob::kContinued;
    s2.sequence = 2;
    s2.lacing = {5, 7};
    s2.body = ob::detail::filler(2, 12);
    Assembled a;
    assemble_all(a, cat({ob::build_page(s0), ob::build_page(empty), ob::build_page(s2)}));
    CHECK_FALSE(a.pages[2].continued_without_open);
    REQUIRE(a.packets.size() == 2);
    CHECK(a.packets[0].size == 260);
    CHECK(a.packets[0].pieces.size() == 2);
    CHECK(a.packets[1].size == 7);

    // the packet is dropped where it does not go on, and nothing of it gets into the next one
    s2.flags = 0;
    Assembled b;
    assemble_all(b, cat({ob::build_page(s0), ob::build_page(empty), ob::build_page(s2)}));
    CHECK(b.pages[2].open_packet_dropped);
    REQUIRE(b.packets.size() == 2);
    CHECK(b.packets[0].size == 5);
    CHECK(b.packets[0].pieces.size() == 1);

    // at the end of the stream it is not finished
    Assembled c;
    assemble_all(c, cat({ob::build_page(s0), ob::build_page(empty)}));
    CHECK(c.open_at_end);
}

TEST_CASE("ogg page: sequence gaps, wrapping and pages after the eos page", "[ogg-page]") {
    const Bytes p0 = simple_page(1, 0, 10, ob::kBos);
    const Bytes p1 = simple_page(1, 1, 10);
    const Bytes p5 = simple_page(1, 5, 10);
    Assembled a;
    assemble_all(a, cat({p0, p1, p5, simple_page(1, 6, 10)}));
    CHECK_FALSE(a.pages[0].sequence_gap);
    CHECK_FALSE(a.pages[1].sequence_gap);
    CHECK(a.pages[2].sequence_gap);
    CHECK_FALSE(a.pages[3].sequence_gap);
    Assembled w;   // the sequence number wraps
    assemble_all(w, cat({simple_page(1, 0xFFFFFFFFu, 10), simple_page(1, 0, 10), simple_page(1, 0, 10)}));
    CHECK_FALSE(w.pages[1].sequence_gap);
    CHECK(w.pages[2].sequence_gap);   // a repeated number
    Assembled e;
    assemble_all(e, cat({p0, simple_page(1, 1, 10, ob::kEos), simple_page(1, 2, 10), simple_page(1, 3, 10)}));
    CHECK_FALSE(e.pages[1].after_eos);
    CHECK(e.pages[2].after_eos);
    CHECK(e.pages[3].after_eos);
    CHECK(e.packets.size() == 4);   // read on
}

TEST_CASE("ogg page: finish reports the packet that is not finished", "[ogg-page]") {
    ob::PageSpec s;
    s.lacing = {255, 255};
    s.body = ob::detail::filler(1, 510);
    const Bytes f = ob::build_page(s);
    Limits limits;
    Budget budget(limits);
    OggPacketAssembler as(budget);
    const auto sink = [](OggPacket&&) { FAIL("no packet is finished"); };
    (void)as.add_page(page_at(f, 0), sink);
    CHECK(as.open());
    CHECK(budget.memory.used() > 0);   // the piece of the open packet is charged
    CHECK(as.finish());
    CHECK_FALSE(as.open());
    CHECK(budget.memory.used() == 0);
    CHECK_FALSE(as.finish());
}

TEST_CASE("ogg page: the pieces of a packet are charged to the memory budget before they are stored", "[ogg-page]") {
    ob::Packet big;
    big.data = ob::detail::filler(1, 100000);
    ob::PageOptions o;
    o.max_segments = 1;   // 393 pages for one packet
    const ob::Paged pg = ob::paginate({big}, o);
    Bytes f;
    for (const Bytes& p : pg.pages) f.insert(f.end(), p.begin(), p.end());
    {
        Assembled ok;
        assemble_all(ok, f);
        REQUIRE(ok.packets.size() == 1);
        CHECK(ok.packets[0].pieces.size() == pg.pages.size());
        CHECK(ok.budget.memory.used() == ok.packets[0].hold.bytes());   // the packet keeps its charge while it lives
        CHECK(ok.packets[0].hold.bytes() >= pg.pages.size() * sizeof(OggPiece));
    }
    Limits tight;
    tight.max_memory_per_handle = 1000;
    Budget budget(tight);
    OggPacketAssembler as(budget);
    bool refused = false;
    uint64_t pos = 0;
    try {
        while (pos < f.size()) {
            const OggPage p = page_at(f, pos);
            (void)as.add_page(p, [](OggPacket&&) {});
            pos = p.end();
        }
    } catch (const Failure& x) {
        refused = true;
        CHECK(x.status() == AG4_LIMIT_EXCEEDED);
    }
    CHECK(refused);
    CHECK(budget.memory.used() <= 1000);
    CHECK(pos < f.size());   // it stopped before the end
}

TEST_CASE("ogg page: read_ogg_packet copies under the limits", "[ogg-page]") {
    ob::Packet a;
    a.data = ob::detail::filler(1, 2000);
    ob::PageOptions o;
    o.max_segments = 3;
    const ob::Paged pg = ob::paginate({a}, o);
    Bytes f;
    for (const Bytes& p : pg.pages) f.insert(f.end(), p.begin(), p.end());
    Assembled as;
    assemble_all(as, f);
    REQUIRE(as.packets.size() == 1);
    const MemorySource src = src_of(f);
    {
        HeldPacket h = read_ogg_packet(src, as.packets[0], "the test packet", 5000, as.budget);
        CHECK(h.data == a.data);
        CHECK(h.hold.bytes() == 2000);
        CHECK(as.budget.memory.used() == as.packets[0].hold.bytes() + 2000);
    }
    CHECK(as.budget.memory.used() == as.packets[0].hold.bytes());   // the hold ends with the copy
    CHECK(read_ogg_packet(src, as.packets[0], "the test packet", 2000, as.budget).data == a.data);   // the limit itself is allowed
    // the limit of the caller, before anything is allocated
    try {
        (void)read_ogg_packet(src, as.packets[0], "the test packet", 1999, as.budget);
        FAIL("expected a failure");
    } catch (const Failure& x) {
        CHECK(x.status() == AG4_LIMIT_EXCEEDED);
    }
    // the memory limit of the analysis
    Limits tight;
    tight.max_memory_per_handle = 1000;
    Budget small(tight);
    try {
        (void)read_ogg_packet(src, as.packets[0], "the test packet", 5000, small);
        FAIL("expected a failure");
    } catch (const Failure& x) {
        CHECK(x.status() == AG4_LIMIT_EXCEEDED);
    }
    CHECK(small.memory.used() == 0);
    // a piece outside the source
    const Bytes shorter(f.begin(), f.begin() + 500);
    const MemorySource ssrc = src_of(shorter);
    try {
        (void)read_ogg_packet(ssrc, as.packets[0], "the test packet", 5000, as.budget);
        FAIL("expected a failure");
    } catch (const Failure& x) {
        CHECK(x.status() == AG4_TRUNCATED);
    }
    // an empty packet
    OggPacket empty;
    const HeldPacket he = read_ogg_packet(src, empty, "empty", 10, as.budget);
    CHECK(he.data.empty());
}

// ---- every example of the builder

TEST_CASE("ogg page: the pages, the last page and the packets of every builder example", "[ogg-page]") {
    size_t examples = 0;
    ob::for_each_example([&](const std::string& name, const ob::FileSpec& spec) {
        const ob::File file = ob::build_file(spec);
        INFO(name);
        ++examples;
        const MemorySource src = src_of(file.bytes);

        // the forward walk finds every page at the builder's offset with the builder's fields
        std::vector<OggPage> pages;
        uint64_t pos = 0;
        for (;;) {
            const OggPageSearch r = find_ogg_page(src, pos, file.bytes.size(), 1 << 20);
            if (!r.found) break;
            if (pages.empty())
                CHECK(r.skipped == file.pages.front().offset);
            else
                CHECK(r.skipped == 0);
            pages.push_back(r.page);
            pos = r.page.end();
        }
        REQUIRE(pages.size() == file.pages.size());
        for (size_t i = 0; i < pages.size(); ++i) {
            const ob::PageAt& at = file.pages[i];
            const ob::PageInfo& info = file.streams[at.stream].paged.info[at.page];
            CHECK(pages[i].offset == at.offset);
            CHECK(pages[i].page_size == info.size);
            CHECK(pages[i].header_size == info.header_size);
            CHECK(pages[i].flags == info.flags);
            CHECK(pages[i].granule == info.granule);
            CHECK(pages[i].serial == info.serial);
            CHECK(pages[i].sequence == info.sequence);
        }
        // what follows the last page is the tags behind it
        CHECK(file.bytes.size() - pos == file.bytes.size() - pages.back().end());

        // the backward search finds the last page, whatever follows it
        const OggPageSearch last = find_last_ogg_page(src, 0, file.bytes.size(), 1 << 20);
        REQUIRE(last.found);
        CHECK(last.page.offset == file.pages.back().offset);
        CHECK(last.skipped == file.bytes.size() - pages.back().end());

        // the packets of every stream, in the pieces the builder laid down
        std::map<size_t, std::vector<size_t>> by_stream;   // stream -> indexes into pages
        for (size_t i = 0; i < file.pages.size(); ++i) by_stream[file.pages[i].stream].push_back(i);
        for (const auto& [si, idx] : by_stream) {
            const ob::BuiltStream& st = file.streams[si];
            Limits limits;
            Budget budget(limits);
            OggPacketAssembler as(budget);
            std::vector<OggPacket> got;
            std::vector<std::vector<ob::Range>> expected(st.packets.size());
            for (const size_t i : idx) {
                const OggPageAssembly r = as.add_page(pages[i], [&](OggPacket&& k) { got.push_back(std::move(k)); });
                CHECK_FALSE(r.continued_without_open);
                CHECK_FALSE(r.open_packet_dropped);
                CHECK_FALSE(r.sequence_gap);
                CHECK_FALSE(r.after_eos);
                CHECK_FALSE(r.granule_without_packet);
                const ob::PageAt& at = file.pages[i];
                const ob::PageInfo& info = st.paged.info[at.page];
                for (const ob::Piece& pc : info.pieces) {
                    const uint64_t b = at.offset + info.header_size + pc.offset;
                    expected[pc.packet].push_back(ob::Range{b, b + pc.size});
                }
            }
            CHECK_FALSE(as.open());
            REQUIRE(got.size() == st.packets.size());
            for (size_t k = 0; k < got.size(); ++k) {
                CHECK(packet_bytes(file.bytes, got[k]) == st.packets[k].data);
                CHECK(got[k].size == st.packets[k].data.size());
                REQUIRE(got[k].pieces.size() == expected[k].size());
                for (size_t m = 0; m < expected[k].size(); ++m) {
                    CHECK(got[k].pieces[m].offset == expected[k][m].begin);
                    CHECK(got[k].pieces[m].length == expected[k][m].end - expected[k][m].begin);
                }
            }
            // the last packet finishes on the last page and carries its granule
            if (st.paged.info.back().granule != -1) {
                CHECK(got.back().has_granule);
                CHECK(got.back().granule == st.paged.info.back().granule);
            } else {
                CHECK_FALSE(got.back().has_granule);
            }
        }
    });
    CHECK(examples == 48u);
}
