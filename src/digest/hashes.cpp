// SPDX-License-Identifier: LGPL-2.1-or-later
// MD5 as RFC 1321 section 3 defines it; SHA-256 as FIPS 180-4 sections 5.1.1, 6.2 define it; XXH3-128 from xxHash.
#include "digest/hashes.hpp"

#include "abi/guard.hpp"

#include <bit>
#include <cstring>

namespace ag4 {
namespace {

uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
uint32_t be32(const std::byte* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

// Feeds `data` through 64-byte blocks: the rest of a partial block first, whole blocks directly, the tail into the buffer.
template <class Block>
void feed(std::span<const std::byte> data, std::array<std::byte, 64>& buffer, size_t& buffered, uint64_t& length, Block&& block) {
    length += data.size();
    size_t i = 0;
    if (buffered > 0) {
        const size_t n = std::min(data.size(), 64 - buffered);
        std::memcpy(buffer.data() + buffered, data.data(), n);
        buffered += n;
        i = n;
        if (buffered < 64) return;
        block(buffer.data());
        buffered = 0;
    }
    for (; i + 64 <= data.size(); i += 64) block(data.data() + i);
    if (i < data.size()) {
        std::memcpy(buffer.data(), data.data() + i, data.size() - i);
        buffered = data.size() - i;
    }
}

// The padding of MD5 and SHA-256: 0x80, zeros up to 56 mod 64, the length in bits (little-endian for MD5, big-endian for SHA-256).
template <class Self>
void pad(Self& self, uint64_t length, bool big_endian) {
    const uint64_t bits = length * 8;
    std::array<std::byte, 72> tail{};
    tail[0] = std::byte{0x80};
    const size_t zeros = (length % 64 < 56) ? 56 - length % 64 : 120 - length % 64;
    for (int k = 0; k < 8; ++k) tail[zeros + static_cast<size_t>(k)] = static_cast<std::byte>((bits >> (big_endian ? 56 - 8 * k : 8 * k)) & 0xFF);
    self.update(std::span<const std::byte>(tail.data(), zeros + 8));
}

// One step of RFC 1321: a = b + ((a + fn(b, c, d) + x[k] + T[i]) <<< s).  The 64 steps are written out from the RFC's tables, so every
// constant is an immediate.  Each step waits for the b of the step before; what does not need it is added first: F and I in forms with two
// operations after b ((b & c) | (~b & d) = d ^ (b & (c ^ d))), G as the sum of its two disjoint parts ((b & d) | (c & ~d) = (c & ~d) + (b & d)).
inline void step_f(uint32_t& a, uint32_t b, uint32_t c, uint32_t d, uint32_t x, uint32_t t, int s) {
    a = b + std::rotl(a + x + t + (d ^ (b & (c ^ d))), s);
}
inline void step_g(uint32_t& a, uint32_t b, uint32_t c, uint32_t d, uint32_t x, uint32_t t, int s) {
    a = b + std::rotl((a + x + t + (c & ~d)) + (b & d), s);
}
inline void step_h(uint32_t& a, uint32_t b, uint32_t c, uint32_t d, uint32_t x, uint32_t t, int s) {
    a = b + std::rotl(a + x + t + (b ^ (c ^ d)), s);
}
inline void step_i(uint32_t& a, uint32_t b, uint32_t c, uint32_t d, uint32_t x, uint32_t t, int s) {
    a = b + std::rotl(a + x + t + (c ^ (b | ~d)), s);
}

constexpr std::array<uint32_t, 64> kSha256K = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

}  // namespace

Md5::Md5() : state_{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476} {}

void Md5::block(const std::byte* p) {
    uint32_t x[16];
    if constexpr (std::endian::native == std::endian::little) {
        std::memcpy(x, p, sizeof x);   // the 16 little-endian words in one copy
    } else {
        for (int i = 0; i < 16; ++i)
            x[i] = static_cast<uint32_t>(p[4 * i]) | (static_cast<uint32_t>(p[4 * i + 1]) << 8) | (static_cast<uint32_t>(p[4 * i + 2]) << 16) |
                   (static_cast<uint32_t>(p[4 * i + 3]) << 24);
    }
    uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    step_f(a, b, c, d, x[0], 0xd76aa478, 7);
    step_f(d, a, b, c, x[1], 0xe8c7b756, 12);
    step_f(c, d, a, b, x[2], 0x242070db, 17);
    step_f(b, c, d, a, x[3], 0xc1bdceee, 22);
    step_f(a, b, c, d, x[4], 0xf57c0faf, 7);
    step_f(d, a, b, c, x[5], 0x4787c62a, 12);
    step_f(c, d, a, b, x[6], 0xa8304613, 17);
    step_f(b, c, d, a, x[7], 0xfd469501, 22);
    step_f(a, b, c, d, x[8], 0x698098d8, 7);
    step_f(d, a, b, c, x[9], 0x8b44f7af, 12);
    step_f(c, d, a, b, x[10], 0xffff5bb1, 17);
    step_f(b, c, d, a, x[11], 0x895cd7be, 22);
    step_f(a, b, c, d, x[12], 0x6b901122, 7);
    step_f(d, a, b, c, x[13], 0xfd987193, 12);
    step_f(c, d, a, b, x[14], 0xa679438e, 17);
    step_f(b, c, d, a, x[15], 0x49b40821, 22);
    step_g(a, b, c, d, x[1], 0xf61e2562, 5);
    step_g(d, a, b, c, x[6], 0xc040b340, 9);
    step_g(c, d, a, b, x[11], 0x265e5a51, 14);
    step_g(b, c, d, a, x[0], 0xe9b6c7aa, 20);
    step_g(a, b, c, d, x[5], 0xd62f105d, 5);
    step_g(d, a, b, c, x[10], 0x02441453, 9);
    step_g(c, d, a, b, x[15], 0xd8a1e681, 14);
    step_g(b, c, d, a, x[4], 0xe7d3fbc8, 20);
    step_g(a, b, c, d, x[9], 0x21e1cde6, 5);
    step_g(d, a, b, c, x[14], 0xc33707d6, 9);
    step_g(c, d, a, b, x[3], 0xf4d50d87, 14);
    step_g(b, c, d, a, x[8], 0x455a14ed, 20);
    step_g(a, b, c, d, x[13], 0xa9e3e905, 5);
    step_g(d, a, b, c, x[2], 0xfcefa3f8, 9);
    step_g(c, d, a, b, x[7], 0x676f02d9, 14);
    step_g(b, c, d, a, x[12], 0x8d2a4c8a, 20);
    step_h(a, b, c, d, x[5], 0xfffa3942, 4);
    step_h(d, a, b, c, x[8], 0x8771f681, 11);
    step_h(c, d, a, b, x[11], 0x6d9d6122, 16);
    step_h(b, c, d, a, x[14], 0xfde5380c, 23);
    step_h(a, b, c, d, x[1], 0xa4beea44, 4);
    step_h(d, a, b, c, x[4], 0x4bdecfa9, 11);
    step_h(c, d, a, b, x[7], 0xf6bb4b60, 16);
    step_h(b, c, d, a, x[10], 0xbebfbc70, 23);
    step_h(a, b, c, d, x[13], 0x289b7ec6, 4);
    step_h(d, a, b, c, x[0], 0xeaa127fa, 11);
    step_h(c, d, a, b, x[3], 0xd4ef3085, 16);
    step_h(b, c, d, a, x[6], 0x04881d05, 23);
    step_h(a, b, c, d, x[9], 0xd9d4d039, 4);
    step_h(d, a, b, c, x[12], 0xe6db99e5, 11);
    step_h(c, d, a, b, x[15], 0x1fa27cf8, 16);
    step_h(b, c, d, a, x[2], 0xc4ac5665, 23);
    step_i(a, b, c, d, x[0], 0xf4292244, 6);
    step_i(d, a, b, c, x[7], 0x432aff97, 10);
    step_i(c, d, a, b, x[14], 0xab9423a7, 15);
    step_i(b, c, d, a, x[5], 0xfc93a039, 21);
    step_i(a, b, c, d, x[12], 0x655b59c3, 6);
    step_i(d, a, b, c, x[3], 0x8f0ccc92, 10);
    step_i(c, d, a, b, x[10], 0xffeff47d, 15);
    step_i(b, c, d, a, x[1], 0x85845dd1, 21);
    step_i(a, b, c, d, x[8], 0x6fa87e4f, 6);
    step_i(d, a, b, c, x[15], 0xfe2ce6e0, 10);
    step_i(c, d, a, b, x[6], 0xa3014314, 15);
    step_i(b, c, d, a, x[13], 0x4e0811a1, 21);
    step_i(a, b, c, d, x[4], 0xf7537e82, 6);
    step_i(d, a, b, c, x[11], 0xbd3af235, 10);
    step_i(c, d, a, b, x[2], 0x2ad7d2bb, 15);
    step_i(b, c, d, a, x[9], 0xeb86d391, 21);
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
}

void Md5::update(std::span<const std::byte> data) {
    feed(data, buffer_, buffered_, length_, [this](const std::byte* p) { block(p); });
}

std::vector<std::byte> Md5::finish() {
    pad(*this, length_, false);
    std::vector<std::byte> out;
    for (uint32_t s : state_)
        for (int k = 0; k < 4; ++k) out.push_back(static_cast<std::byte>((s >> (8 * k)) & 0xFF));
    return out;
}

Sha256::Sha256() : state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19} {}

void Sha256::block(const std::byte* p) {
    uint32_t w[64];
    for (int t = 0; t < 16; ++t) w[t] = be32(p + 4 * t);
    for (int t = 16; t < 64; ++t) {
        const uint32_t s0 = rotr(w[t - 15], 7) ^ rotr(w[t - 15], 18) ^ (w[t - 15] >> 3);
        const uint32_t s1 = rotr(w[t - 2], 17) ^ rotr(w[t - 2], 19) ^ (w[t - 2] >> 10);
        w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3], e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int t = 0; t < 64; ++t) {
        const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kSha256K[static_cast<size_t>(t)] + w[t];
        const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256::update(std::span<const std::byte> data) {
    feed(data, buffer_, buffered_, length_, [this](const std::byte* p) { block(p); });
}

std::vector<std::byte> Sha256::finish() {
    pad(*this, length_, true);
    std::vector<std::byte> out;
    for (uint32_t s : state_)
        for (int k = 3; k >= 0; --k) out.push_back(static_cast<std::byte>((s >> (8 * k)) & 0xFF));
    return out;
}

std::unique_ptr<Hasher> make_hasher(DigestAlgorithm algorithm) {
    switch (algorithm) {
        case DigestAlgorithm::Md5: return std::make_unique<Md5>();
        case DigestAlgorithm::Sha256: return std::make_unique<Sha256>();
        case DigestAlgorithm::XxHash3_128: return std::make_unique<Xxh3_128>();
        case DigestAlgorithm::FromConfig: break;
    }
    throw Failure(AG4_INVALID_ARGUMENT, "the digest algorithm is not one of AG4_DIGEST_MD5, _SHA256, _XXHASH3_128");
}

}  // namespace ag4
