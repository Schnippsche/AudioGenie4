// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builders of ID3v2 tags, by hand from the ID3v2 specifications (id3.org: ID3v2.2, ID3v2.3.0, ID3v2.4.0 structure), ported from AG3's
// specification tests (AudioGenie3, tests/test_id3v2_spec.cpp).

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace id3v2_builder {

using Bytes = std::vector<std::byte>;

inline Bytes b(std::initializer_list<int> v) {
    Bytes r;
    for (int x : v) r.push_back(static_cast<std::byte>(x));
    return r;
}

inline Bytes text(const std::string& s) {
    Bytes r;
    for (char c : s) r.push_back(static_cast<std::byte>(c));
    return r;
}

inline void put(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }

inline Bytes synchsafe(uint32_t v) { return b({int((v >> 21) & 0x7F), int((v >> 14) & 0x7F), int((v >> 7) & 0x7F), int(v & 0x7F)}); }
inline Bytes be32(uint32_t v) { return b({int(v >> 24), int((v >> 16) & 0xFF), int((v >> 8) & 0xFF), int(v & 0xFF)}); }

// A frame of v2.3 (plain size) or v2.4 (synchsafe size).
inline Bytes frame(const std::string& id, const Bytes& data, uint16_t flags = 0, int version = 4) {
    Bytes f = text(id);
    put(f, version == 4 ? synchsafe(static_cast<uint32_t>(data.size())) : be32(static_cast<uint32_t>(data.size())));
    f.push_back(static_cast<std::byte>(flags >> 8));
    f.push_back(static_cast<std::byte>(flags & 0xFF));
    put(f, data);
    return f;
}

inline Bytes frame22(const std::string& id, const Bytes& data) {
    Bytes f = text(id);
    const uint32_t n = static_cast<uint32_t>(data.size());
    put(f, b({int(n >> 16), int((n >> 8) & 0xFF), int(n & 0xFF)}));
    put(f, data);
    return f;
}

// header + body (extended header, frames) + padding + footer
inline Bytes tag_bytes(int version, uint8_t flags, const Bytes& body, size_t padding = 0, const Bytes& footer = {}) {
    Bytes t = text("ID3");
    t.push_back(static_cast<std::byte>(version));
    t.push_back(std::byte{0});
    t.push_back(static_cast<std::byte>(flags));
    put(t, synchsafe(static_cast<uint32_t>(body.size() + padding)));
    put(t, body);
    t.resize(t.size() + padding, std::byte{0});
    put(t, footer);
    return t;
}

// A zlib stream (RFC 1950) of one DEFLATE block with the fixed Huffman codes (RFC 1951 3.2.6) that decompresses to prefix, a zero byte and
// runs * 258 zero bytes (copies of length 258 at distance 1), with its Adler-32 (ported from AG3's test).
inline Bytes zlib_of_zeros(const Bytes& prefix, size_t runs) {
    Bytes out = b({0x78, 0x01});
    uint32_t buffer = 0;
    int bits = 0;
    auto put_bits = [&](uint32_t value, int count) {
        buffer |= value << bits;
        bits += count;
        while (bits >= 8) {
            out.push_back(static_cast<std::byte>(buffer & 0xFF));
            buffer >>= 8;
            bits -= 8;
        }
    };
    auto put_code = [&](uint32_t code, int length) {   // Huffman codes are written with the most significant bit first
        uint32_t reversed = 0;
        for (int i = 0; i < length; ++i) reversed |= ((code >> i) & 1u) << (length - 1 - i);
        put_bits(reversed, length);
    };
    put_bits(1, 1);   // the last block
    put_bits(1, 2);   // fixed Huffman codes
    Bytes plain = prefix;
    plain.push_back(std::byte{0});
    for (std::byte x : plain) {
        const unsigned v = static_cast<unsigned>(x);
        if (v < 144) put_code(0x30 + v, 8); else put_code(0x190 + v - 144, 9);
    }
    for (size_t i = 0; i < runs; ++i) {
        put_code(0xC5, 8);   // length 258 (symbol 285)
        put_code(0, 5);      // distance 1
    }
    put_code(0, 7);   // the end of the block (256)
    if (bits > 0) out.push_back(static_cast<std::byte>(buffer & 0xFF));
    uint32_t a = 1, s = 0;
    for (std::byte x : plain) {
        a = (a + static_cast<uint32_t>(x)) % 65521;
        s = (s + a) % 65521;
    }
    for (size_t i = 0; i < runs * 258; ++i) s = (s + a) % 65521;
    put(out, be32((s << 16) | a));
    return out;
}

}  // namespace id3v2_builder
