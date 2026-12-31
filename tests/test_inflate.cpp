// SPDX-License-Identifier: LGPL-2.1-or-later
// zlib streams for the compressed ID3v2 frames.  The reference values are independent of AG4: the Adler-32 of "Wikipedia" is the published
// example (en.wikipedia.org/wiki/Adler-32), the other checksums and the compressed streams come from Python's zlib module (zlib 1.3,
// zlib.adler32 and zlib.compress(data, 9)); the stored-block stream is built by hand from RFC 1950 and RFC 1951.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "tags/inflate.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}

Bytes hex(const std::string& h) {
    Bytes b;
    for (size_t i = 0; i + 1 < h.size(); i += 2) b.push_back(static_cast<std::byte>(std::stoul(h.substr(i, 2), nullptr, 16)));
    return b;
}

Bytes counting(size_t repeats) {
    Bytes b;
    for (size_t r = 0; r < repeats; ++r)
        for (int i = 0; i < 256; ++i) b.push_back(static_cast<std::byte>(i));
    return b;
}

// zlib.compress(bytes(range(256)) * 4, 9): 286 bytes, dynamic Huffman codes and back references.
const char* const kCountingStream =
    "78da6360646266616563e7e0e4e2e6e1e5e3171014121611151397909492969195935750545256515553d7d0d4d2d6d1d5d33730343236313533b7b0b4b2b6b1b5b3"
    "7770747276717573f7f0f4f2f6f1f5f30f080c0a0e090d0b8f888c8a8e898d8b4f484c4a4e494d4bcfc8cccacec9cdcb2f282c2a2e292d2bafa8acaaaea9adab6f68"
    "6c6a6e696d6befe8eceaeee9edeb9f3071d2e42953a74d9f3173d6ec3973e7cd5fb070d1e2254b972d5fb172d5ea356bd7addfb071d3e62d5bb76ddfb173d7ee3d7b"
    "f7ed3f70f0d0e123478f1d3f71f2d4e93367cf9dbf70f1d2e52b57af5dbf71f3d6ed3b77efdd7ff0f0d1e3274f9f3d7ff1f2d5eb376fdfbdfff0f1d3e72f5fbf7dff"
    "f1f3d7ef3f7ffffd6718f5ffa8ff47b0ff01e4c9fe10";

// zlib.compress(bytes(70000), 9): 91 bytes for 70,000 zero bytes; Adler-32 0x117F0001.
const char* const kZerosStream =
    "78daedc13101000000c2a0f54f6d094fa000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000080b701117f0001";

// A zlib stream with one stored block (RFC 1951 3.2.4): header 78 01, BFINAL=1 BTYPE=00, LEN and NLEN little-endian, the bytes, the Adler-32
// big-endian.
Bytes stored(const Bytes& data, uint32_t adler) {
    Bytes b = hex("7801");
    b.push_back(std::byte{0x01});
    const auto len = static_cast<uint16_t>(data.size());
    const auto nlen = static_cast<uint16_t>(~len);
    b.push_back(static_cast<std::byte>(len & 0xFF));
    b.push_back(static_cast<std::byte>(len >> 8));
    b.push_back(static_cast<std::byte>(nlen & 0xFF));
    b.push_back(static_cast<std::byte>(nlen >> 8));
    b.insert(b.end(), data.begin(), data.end());
    for (int shift = 24; shift >= 0; shift -= 8) b.push_back(static_cast<std::byte>((adler >> shift) & 0xFF));
    return b;
}

// The first `length` bytes of `bytes` in an allocation of exactly that size, so that a read beyond them is a heap overflow for ASan.
ag4_status failure_of_exact(const Bytes& bytes, size_t length, uint64_t limit);

ag4_status failure_of(const Bytes& stream, uint64_t limit) {
    try {
        (void)inflate_zlib(stream, limit);
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

}  // namespace

namespace {

ag4_status failure_of_exact(const Bytes& bytes, size_t length, uint64_t limit) {
    const auto exact = std::make_unique<std::byte[]>(length);
    std::copy_n(bytes.begin(), length, exact.get());
    try {
        (void)inflate_zlib(std::span<const std::byte>(exact.get(), length), limit);
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

}  // namespace

TEST_CASE("adler32 matches the published and the zlib reference values") {
    CHECK(adler32(text("Wikipedia")) == 0x11E60398u);
    CHECK(adler32({}) == 0x00000001u);
    CHECK(adler32(text("hello hello hello hello")) == 0x680308B1u);
    CHECK(adler32(counting(4)) == 0xE4C9FE10u);
    CHECK(adler32(Bytes(70000)) == 0x117F0001u);
    // continued over two parts it is the checksum of the whole
    const Bytes all = counting(4);
    const uint32_t first = adler32(std::span(all).first(300));
    CHECK(adler32(std::span(all).subspan(300), first) == 0xE4C9FE10u);
}

TEST_CASE("inflate_zlib decodes the streams of zlib") {
    CHECK(inflate_zlib(hex("78dacb48cdc9c957c8402701680308b1"), 1000) == text("hello hello hello hello"));
    CHECK(inflate_zlib(hex(kCountingStream), 1024) == counting(4));
    CHECK(inflate_zlib(hex(kZerosStream), 70000) == Bytes(70000));
    CHECK(inflate_zlib(hex("78da030000000001"), 0).empty());
}

TEST_CASE("inflate_zlib decodes a stored block built from the RFCs") {
    CHECK(inflate_zlib(stored(text("Wikipedia"), 0x11E60398u), 9) == text("Wikipedia"));
    // bytes after the Adler-32 (padding of the frame) are allowed
    Bytes padded = stored(text("Wikipedia"), 0x11E60398u);
    padded.push_back(std::byte{0});
    CHECK(inflate_zlib(padded, 9) == text("Wikipedia"));
}

TEST_CASE("inflate_zlib refuses output beyond the limit") {
    CHECK(failure_of(hex(kZerosStream), 69999) == AG4_LIMIT_EXCEEDED);
    CHECK(failure_of(hex(kCountingStream), 1023) == AG4_LIMIT_EXCEEDED);
    CHECK(failure_of(stored(text("Wikipedia"), 0x11E60398u), 8) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("inflate_zlib refuses a wrong Adler-32") {
    Bytes s = hex("78dacb48cdc9c957c8402701680308b1");
    s.back() ^= std::byte{0x01};
    CHECK(failure_of(s, 1000) == AG4_INVALID_STRUCTURE);
    s = hex("78dacb48cdc9c957c8402701680308b1");
    s[s.size() - 4] ^= std::byte{0x80};
    CHECK(failure_of(s, 1000) == AG4_INVALID_STRUCTURE);
    CHECK(failure_of(stored(text("Wikipedia"), 0x11E60399u), 9) == AG4_INVALID_STRUCTURE);
}

TEST_CASE("inflate_zlib refuses headers that are not zlib's") {
    const Bytes good = hex("78dacb48cdc9c957c8402701680308b1");
    Bytes s = good;
    s[0] = std::byte{0x77};  // method 7 with valid check bits: 0x7709 = 30473 = 31 * 983
    s[1] = std::byte{0x09};
    CHECK(failure_of(s, 1000) == AG4_INVALID_STRUCTURE);
    s = good;
    s[0] = std::byte{0x88};  // window 2^16, method 8; 0x88DA is not a multiple of 31 either, so fix the check bits
    s[1] = std::byte{0x1C};  // 0x881C = 34844 = 31 * 1124
    CHECK(failure_of(s, 1000) == AG4_INVALID_STRUCTURE);
    s = good;
    s[1] = std::byte{0xDB};  // check bits wrong
    CHECK(failure_of(s, 1000) == AG4_INVALID_STRUCTURE);
    s = good;
    s[1] = std::byte{0xBB};  // FDICT set: 0x78BB = 30907 = 31 * 997
    CHECK(failure_of(s, 1000) == AG4_INVALID_STRUCTURE);
}

TEST_CASE("inflate_zlib refuses damaged and short streams") {
    CHECK(failure_of({}, 100) == AG4_INVALID_STRUCTURE);
    CHECK(failure_of_exact(hex("78da030000000001"), 1, 100) == AG4_INVALID_STRUCTURE);  // half a header
    CHECK(failure_of_exact(hex("78da030000000001"), 2, 100) == AG4_INVALID_STRUCTURE);  // only the header
    // the empty stream without the last byte of its Adler-32: the byte after the span would make it valid
    const Bytes empty = hex("78da030000000001");
    CHECK(inflate_zlib(empty, 0).empty());
    CHECK(failure_of(Bytes(empty.begin(), empty.end() - 1), 100) == AG4_INVALID_STRUCTURE);
    CHECK(failure_of_exact(empty, 7, 100) == AG4_INVALID_STRUCTURE);
    CHECK_THROWS_AS(inflate_zlib(std::span(empty).first(7), 100), Failure);
    CHECK(failure_of(hex("78da0300000000"), 100) == AG4_INVALID_STRUCTURE);  // 7 bytes, one short of the Adler-32
    CHECK(failure_of(hex("78da030000"), 100) == AG4_INVALID_STRUCTURE);  // 5 bytes, shorter than header and Adler-32
    Bytes s = hex(kCountingStream);
    s.resize(s.size() - 30);  // the DEFLATE data end early
    CHECK(failure_of(s, 2000) == AG4_INVALID_STRUCTURE);
    // a data error after 200 bytes of output (puff then reports the output so far): damaged, not over the limit of 100
    Bytes reserved = hex("7801");
    reserved.push_back(std::byte{0x00});  // BFINAL=0, BTYPE=00
    for (int v : {0xC8, 0x00, 0x37, 0xFF}) reserved.push_back(static_cast<std::byte>(v));  // LEN 200, NLEN
    reserved.insert(reserved.end(), 200, std::byte{0x41});
    reserved.push_back(std::byte{0x07});  // BFINAL=1, BTYPE=11 (reserved)
    reserved.insert(reserved.end(), 4, std::byte{0});
    CHECK(failure_of(reserved, 100) == AG4_INVALID_STRUCTURE);
    CHECK(failure_of(reserved, 1000) == AG4_INVALID_STRUCTURE);
    Bytes bad = hex("78dacb48cdc9c957c8402701680308b1");
    bad[2] = std::byte{0xFF};  // BTYPE 11 is reserved
    CHECK(failure_of(bad, 1000) == AG4_INVALID_STRUCTURE);
    // a stored block whose NLEN is not the complement of LEN
    Bytes nlen = stored(text("Wikipedia"), 0x11E60398u);
    nlen[5] ^= std::byte{0x01};
    CHECK(failure_of(nlen, 9) == AG4_INVALID_STRUCTURE);
}

TEST_CASE("inflate_zlib refuses streams whose output count could overflow puff's unsigned long") {
    // DEFLATE expands at most 1032-fold; where unsigned long has 32 bits, a larger stream could wrap the count
    if constexpr (sizeof(unsigned long) == 4) {
        Bytes big = hex("78da");
        big.resize(0xFFFFFFFFull / 1032 + 1);
        CHECK(failure_of(big, 1000) == AG4_LIMIT_EXCEEDED);
        big.resize(0xFFFFFFFFull / 1032);
        CHECK(failure_of(big, 1000) == AG4_INVALID_STRUCTURE);  // in range: decoded, and the zero bytes are a damaged stream
    }
}
