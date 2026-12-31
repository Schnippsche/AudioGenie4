// SPDX-License-Identifier: LGPL-2.1-or-later
#include "text/base64.hpp"

#include <algorithm>
#include <array>

namespace ag4 {
namespace {

constexpr uint8_t kInvalid = 0xFF;
constexpr uint8_t kPad = 0xFE;

// RFC 4648 table 1: the value of each character of the alphabet; "=" is the pad, everything else invalid.
constexpr std::array<uint8_t, 256> make_table() {
    std::array<uint8_t, 256> t{};
    for (auto& v : t) v = kInvalid;
    for (int i = 0; i < 26; ++i) {
        t[static_cast<size_t>('A' + i)] = static_cast<uint8_t>(i);
        t[static_cast<size_t>('a' + i)] = static_cast<uint8_t>(26 + i);
    }
    for (int i = 0; i < 10; ++i) t[static_cast<size_t>('0' + i)] = static_cast<uint8_t>(52 + i);
    t[static_cast<size_t>('+')] = 62;
    t[static_cast<size_t>('/')] = 63;
    t[static_cast<size_t>('=')] = kPad;
    return t;
}

constexpr auto kTable = make_table();

uint8_t value_of(std::byte c) noexcept { return kTable[std::to_integer<size_t>(c)]; }

// The number of pad characters (0, 1, 2) if `text` is strict base64, else -1.
int check(std::span<const std::byte> text) noexcept {
    const size_t n = text.size();
    if (n % 4 != 0) return -1;
    if (n == 0) return 0;
    int pads = 0;
    if (value_of(text[n - 1]) == kPad) {
        pads = 1;
        if (value_of(text[n - 2]) == kPad) pads = 2;
    }
    for (size_t i = 0; i < n - static_cast<size_t>(pads); ++i)
        if (value_of(text[i]) >= 64) return -1;   // outside the alphabet, or a pad character that is not at the end
    // the pad bits (RFC 4648 3.5): with two pads the last data character carries 4 unused bits, with one pad 2
    if (pads == 2 && (value_of(text[n - 3]) & 0x0F) != 0) return -1;
    if (pads == 1 && (value_of(text[n - 2]) & 0x03) != 0) return -1;
    return pads;
}

}  // namespace

std::optional<uint64_t> base64_decoded_size(std::span<const std::byte> text) noexcept {
    const int pads = check(text);
    if (pads < 0) return std::nullopt;
    return uint64_t{text.size()} / 4 * 3 - static_cast<uint64_t>(pads);
}

std::optional<std::vector<std::byte>> base64_decode(std::span<const std::byte> text) {
    const std::optional<uint64_t> size = base64_decoded_size(text);
    if (!size) return std::nullopt;
    std::vector<std::byte> out;
    out.reserve(static_cast<size_t>(*size));
    for (size_t i = 0; i < text.size(); i += 4) {
        uint32_t quantum = 0;
        for (size_t k = 0; k < 4; ++k) {
            const uint8_t v = value_of(text[i + k]);
            quantum = (quantum << 6) | (v == kPad ? 0u : v);
        }
        out.push_back(static_cast<std::byte>(quantum >> 16));
        out.push_back(static_cast<std::byte>((quantum >> 8) & 0xFF));
        out.push_back(static_cast<std::byte>(quantum & 0xFF));
    }
    out.resize(static_cast<size_t>(*size));
    return out;
}

std::string base64_encode(std::span<const std::byte> bytes) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const size_t n = std::min<size_t>(3, bytes.size() - i);
        uint32_t v = 0;
        for (size_t k = 0; k < 3; ++k) v = v << 8 | (k < n ? std::to_integer<uint32_t>(bytes[i + k]) : 0u);
        for (size_t k = 0; k < 4; ++k) out.push_back(k <= n ? kAlphabet[v >> (18 - 6 * k) & 63] : '=');
    }
    return out;
}

}  // namespace ag4
