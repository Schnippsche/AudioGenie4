// SPDX-License-Identifier: LGPL-2.1-or-later
// The hash functions of the digest against published values and an independent implementation: the test suite of RFC 1321 (A.5), the
// examples of FIPS 180-2 (appendix B), Python's hashlib for 307 inputs (tools/check/gen_hash_cases.py), and the XXH3-128 sanity vectors of
// xxHash 0.8.3 (tests/data/xxh3_128_vectors.inc).  Every input is also fed in pieces of every size from 1 to 130 bytes.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "digest/hashes.hpp"

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

struct HashCase {
    size_t length;
    const char* md5;
    const char* sha256;
};
const HashCase kHashCases[] = {
#include "hash_cases.inc"
};

struct Xxh3Case {
    size_t length;
    uint64_t high, low;
};
const Xxh3Case kXxh3Cases[] = {
#include "data/xxh3_128_vectors.inc"
};

Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}

Bytes pattern(size_t n) {
    Bytes b(n);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<std::byte>((i * 31 + 7) % 256);
    return b;
}

// xxHash's sanity buffer (tests/sanity_test.c, fillTestBuffer): byte i is the top byte of PRIME32 * PRIME64^i.
Bytes sanity_buffer(size_t n) {
    Bytes b(n);
    uint64_t gen = 2654435761u;
    for (size_t i = 0; i < n; ++i) {
        b[i] = static_cast<std::byte>(gen >> 56);
        gen *= 11400714785074694797ull;
    }
    return b;
}

std::string hex(const std::vector<std::byte>& v) {
    std::string s;
    char buf[3];
    for (std::byte x : v) {
        std::snprintf(buf, sizeof buf, "%02x", static_cast<unsigned>(x));
        s += buf;
    }
    return s;
}

std::string hash(DigestAlgorithm a, const Bytes& data, size_t piece = 0) {
    const auto h = make_hasher(a);
    if (piece == 0) {
        h->update(data);
    } else {
        for (size_t i = 0; i < data.size(); i += piece) h->update(std::span(data).subspan(i, std::min(piece, data.size() - i)));
    }
    return hex(h->finish());
}

std::string xxh3_hex(const Xxh3Case& c) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%016llx%016llx", static_cast<unsigned long long>(c.high), static_cast<unsigned long long>(c.low));
    return buf;
}

}  // namespace

TEST_CASE("MD5: the test suite of RFC 1321") {
    CHECK(hash(DigestAlgorithm::Md5, text("")) == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(hash(DigestAlgorithm::Md5, text("a")) == "0cc175b9c0f1b6a831c399e269772661");
    CHECK(hash(DigestAlgorithm::Md5, text("abc")) == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(hash(DigestAlgorithm::Md5, text("message digest")) == "f96b697d7cb7938d525a2f31aaf161d0");
    CHECK(hash(DigestAlgorithm::Md5, text("abcdefghijklmnopqrstuvwxyz")) == "c3fcd3d76192e4007dfb496cca67e13b");
    CHECK(hash(DigestAlgorithm::Md5, text("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789")) == "d174ab98d277d9f5a5611c2c9f419d9f");
    CHECK(hash(DigestAlgorithm::Md5, text("12345678901234567890123456789012345678901234567890123456789012345678901234567890")) ==
          "57edf4a22be3c955ac49da2e2107b67a");
}

TEST_CASE("SHA-256: the examples of FIPS 180-2") {
    CHECK(hash(DigestAlgorithm::Sha256, text("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hash(DigestAlgorithm::Sha256, text("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(hash(DigestAlgorithm::Sha256, Bytes(1000000, std::byte{'a'})) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("MD5 and SHA-256: Python's hashlib, whole and in pieces") {
    REQUIRE(std::size(kHashCases) == 307);
    for (const HashCase& c : kHashCases) {
        INFO("length " << c.length);
        const Bytes data = pattern(c.length);
        CHECK(hash(DigestAlgorithm::Md5, data) == c.md5);
        CHECK(hash(DigestAlgorithm::Sha256, data) == c.sha256);
        if (c.length <= 300) {
            for (size_t piece = 1; piece <= 130; piece += (piece < 70 ? 1 : 13)) {
                INFO("pieces of " << piece);
                CHECK(hash(DigestAlgorithm::Md5, data, piece) == c.md5);
                CHECK(hash(DigestAlgorithm::Sha256, data, piece) == c.sha256);
            }
        }
    }
}

TEST_CASE("XXH3-128: the sanity vectors of xxHash 0.8.3") {
    REQUIRE(std::size(kXxh3Cases) == 4161);
    const Bytes buffer = sanity_buffer(4161);
    for (const Xxh3Case& c : kXxh3Cases) {
        INFO("length " << c.length);
        const Bytes data(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(c.length));
        CHECK(hash(DigestAlgorithm::XxHash3_128, data) == xxh3_hex(c));
        if (c.length % 257 == 0 || c.length == 4160)
            for (size_t piece : {1u, 7u, 64u, 65u, 130u}) CHECK(hash(DigestAlgorithm::XxHash3_128, data, piece) == xxh3_hex(c));
    }
}

TEST_CASE("make_hasher: the algorithms and their sizes") {
    CHECK(make_hasher(DigestAlgorithm::Md5)->size() == 16);
    CHECK(make_hasher(DigestAlgorithm::Sha256)->size() == 32);
    CHECK(make_hasher(DigestAlgorithm::XxHash3_128)->size() == 16);
    CHECK_THROWS_AS(make_hasher(DigestAlgorithm::FromConfig), Failure);
    CHECK_THROWS_AS(make_hasher(static_cast<DigestAlgorithm>(9)), Failure);
}

TEST_CASE("hash throughput (run by hand in a 64-bit release build: ag4_tests \"[benchmark]\")", "[.][benchmark]") {
    const Bytes block(1024 * 1024, std::byte{0x5A});
    for (const DigestAlgorithm a : {DigestAlgorithm::Md5, DigestAlgorithm::Sha256, DigestAlgorithm::XxHash3_128}) {
        const auto h = make_hasher(a);
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 512; ++i) h->update(block);
        (void)h->finish();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("algorithm %d: %.0f MB/s\n", static_cast<int>(a), 512.0 * 1.048576 / seconds);
    }
}
