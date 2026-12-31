// SPDX-License-Identifier: LGPL-2.1-or-later
// The base64 decoder against the test vectors of RFC 4648 section 10, against an encoder written here from RFC 4648 section 4 (table 1 and the
// padding rules), and the strict rules: alphabet, length, padding, the pad bits, no whitespace.
#include "catch2/catch_amalgamated.hpp"

#include "text/base64.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::vector<std::byte> bytes(std::string_view s) {
    std::vector<std::byte> b;
    for (char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

std::string text(const std::vector<std::byte>& b) {
    std::string s;
    for (std::byte x : b) s.push_back(static_cast<char>(x));
    return s;
}

// RFC 4648 section 4: 24-bit groups, four 6-bit indexes into table 1; a final group of 8 or 16 bits is filled with zero bits and "==" or "=".
std::string encode(const std::vector<std::byte>& in) {
    static constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 3 <= in.size(); i += 3) {
        const uint32_t g = (std::to_integer<uint32_t>(in[i]) << 16) | (std::to_integer<uint32_t>(in[i + 1]) << 8) | std::to_integer<uint32_t>(in[i + 2]);
        for (int k = 3; k >= 0; --k) out.push_back(kAlphabet[(g >> (6 * k)) & 63]);
    }
    if (in.size() - i == 1) {
        const uint32_t g = std::to_integer<uint32_t>(in[i]) << 16;
        out += kAlphabet[(g >> 18) & 63];
        out += kAlphabet[(g >> 12) & 63];
        out += "==";
    } else if (in.size() - i == 2) {
        const uint32_t g = (std::to_integer<uint32_t>(in[i]) << 16) | (std::to_integer<uint32_t>(in[i + 1]) << 8);
        out += kAlphabet[(g >> 18) & 63];
        out += kAlphabet[(g >> 12) & 63];
        out += kAlphabet[(g >> 6) & 63];
        out += '=';
    }
    return out;
}

bool refused(std::string_view s) { return !ag4::base64_decode(bytes(s)) && !ag4::base64_decoded_size(bytes(s)); }

}  // namespace

TEST_CASE("base64: the test vectors of RFC 4648 section 10", "[base64]") {
    const std::pair<std::string_view, std::string_view> vectors[] = {{"", ""},         {"f", "Zg=="},         {"fo", "Zm8="},     {"foo", "Zm9v"},
                                                                     {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="}, {"foobar", "Zm9vYmFy"}};
    for (const auto& [plain, coded] : vectors) {
        CAPTURE(coded);
        const auto d = ag4::base64_decode(bytes(coded));
        REQUIRE(d);
        CHECK(text(*d) == plain);
        CHECK(ag4::base64_decoded_size(bytes(coded)) == plain.size());
        CHECK(encode(bytes(plain)) == coded);   // the test's encoder agrees with the RFC too
        CHECK(ag4::base64_encode(bytes(plain)) == coded);
    }
}

TEST_CASE("base64: every byte value and every length against the encoder of the test", "[base64]") {
    std::vector<std::byte> all;
    for (int i = 0; i < 256; ++i) all.push_back(static_cast<std::byte>(255 - i));
    for (size_t n = 0; n <= all.size(); ++n) {
        const std::vector<std::byte> in(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(n));
        const auto d = ag4::base64_decode(bytes(encode(in)));
        REQUIRE(d);
        CHECK(*d == in);
        CHECK(ag4::base64_encode(in) == encode(in));
    }
    // the 62nd and 63rd characters of table 1
    CHECK(text(*ag4::base64_decode(bytes("+/+/"))) == "\xFB\xFF\xBF");
}

TEST_CASE("base64: the strict rules", "[base64]") {
    CHECK(refused("Zg"));          // no padding: the length is not a multiple of 4
    CHECK(refused("Zg="));
    CHECK(refused("Zm9vY"));
    CHECK(refused("Zg==Zg=="));    // a pad character in front of the last quantum
    CHECK(refused("Z==="));        // three pad characters
    CHECK(refused("===="));
    CHECK(refused("Z=g="));        // a pad character inside the data
    CHECK(refused("Zm9v\nYmFy"));  // a line feed (Xiph: "line feeds are not allowed")
    CHECK(refused("Zm9v YmFy"));   // a blank
    CHECK(refused("Zm9v\r\nYmFy"));
    CHECK(refused("Zm9vYmFy\n"));
    CHECK(refused("Zm9v\nYmF"));   // whitespace in inputs whose length is a multiple of 4
    CHECK(refused("Zm9v YmF"));
    CHECK(refused("\tZm9vYmF"));
    CHECK(refused("Zm9vYmF\r"));
    CHECK(refused("Zm9-YmFy"));    // the URL-safe alphabet (RFC 4648 section 5) is another encoding
    CHECK(refused("Zm9_YmFy"));
    CHECK(refused("Zh=="));        // pad bits not zero (RFC 4648 3.5): "Zg==" is the canonical form of "f"
    CHECK(refused("Zm9="));        // "Zm8=" is the canonical form of "fo"
    CHECK(refused(std::string_view("Zm9\0", 4)));
    CHECK(refused("Zm\xC3\xA4"));  // a byte above 0x7F
    CHECK(!refused("Zg=="));
    CHECK(!refused("Zm8="));
}
