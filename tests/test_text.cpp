// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/limits.hpp"
#include "text/encoding.hpp"

#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace ag4;

namespace {

// Every byte of Windows-1252 with the code point of Python's cp1252 codec (tools/check/gen_cp1252_cases.py), -1 for the undefined bytes.
struct Cp1252Case {
    int byte;
    int code_point;
};
const Cp1252Case kCp1252[] = {
#include "cp1252_reference.inc"
};

std::vector<std::byte> bytes(std::initializer_list<int> v) {
    std::vector<std::byte> b;
    for (int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

std::vector<std::byte> bytes(std::string_view s) {
    std::vector<std::byte> b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}

// The UTF-8 bytes of one code point, written out by hand from RFC 3629 (not by the library).
std::string utf8_of(uint32_t cp) {
    std::string s;
    if (cp < 0x80) {
        s += static_cast<char>(cp);
    } else if (cp < 0x800) {
        s += static_cast<char>(0xC0 | (cp >> 6));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return s;
}

const std::string kReplacement = "\xEF\xBF\xBD";   // U+FFFD

}  // namespace

TEST_CASE("text: Windows-1252, every byte against Python's cp1252") {
    for (const Cp1252Case& c : kCp1252) {
        INFO("byte " << c.byte);
        const DecodedText d = decode_text(bytes({c.byte}), Encoding::Windows1252, TextFallback::Windows1252);
        if (c.code_point < 0) {
            CHECK(d.utf8 == kReplacement);   // the five undefined bytes
            CHECK(d.replaced);
        } else {
            CHECK(d.utf8 == utf8_of(static_cast<uint32_t>(c.code_point)));
            CHECK_FALSE(d.replaced);
        }
    }
    // the published values of the two ends of the range that differs from ISO-8859-1
    CHECK(decode_text(bytes({0x80}), Encoding::Windows1252, TextFallback::Windows1252).utf8 == "\xE2\x82\xAC");   // U+20AC EURO SIGN
    CHECK(decode_text(bytes({0x9F}), Encoding::Windows1252, TextFallback::Windows1252).utf8 == "\xC5\xB8");       // U+0178
}

TEST_CASE("text: Mac OS Roman, values of Unicode's ROMAN.TXT") {
    auto mac = [](std::initializer_list<int> v) { return decode_text(bytes(v), Encoding::MacRoman, TextFallback::Windows1252); };
    // the bytes below 0x80 are their own code points, the control characters included (ROMAN.TXT header)
    CHECK(mac({0x00}).utf8 == std::string(1, '\0'));
    CHECK(mac({0x20}).utf8 == " ");
    CHECK(mac({0x41, 0x7E}).utf8 == "A~");
    CHECK(mac({0x7F}).utf8 == "\x7F");
    CHECK(mac({0x80}).utf8 == utf8_of(0x00C4));   // A DIAERESIS
    CHECK(mac({0xA0}).utf8 == utf8_of(0x2020));   // DAGGER (not the no-break space of Latin-1)
    CHECK(mac({0xA9}).utf8 == utf8_of(0x00A9));   // COPYRIGHT SIGN
    CHECK(mac({0xBD}).utf8 == utf8_of(0x03A9));   // GREEK CAPITAL LETTER OMEGA (not U+2126 since version n04)
    CHECK(mac({0xCA}).utf8 == utf8_of(0x00A0));   // NO-BREAK SPACE
    CHECK(mac({0xDB}).utf8 == utf8_of(0x20AC));   // EURO SIGN since Mac OS 8.5 (before: U+00A4 CURRENCY SIGN)
    CHECK(mac({0xF0}).utf8 == utf8_of(0xF8FF));   // Apple logo, private use area
    CHECK(mac({0xFF}).utf8 == utf8_of(0x02C7));   // CARON
    // a word: "M" + u diaeresis + "ller" is 4D 9F 6C 6C 65 72
    const DecodedText word = mac({0x4D, 0x9F, 0x6C, 0x6C, 0x65, 0x72});
    CHECK(word.utf8 == "M\xC3\xBC" "ller");
    CHECK_FALSE(word.replaced);
    // no byte is undefined: nothing is replaced, whatever the fallback
    for (int b = 0; b < 256; ++b) {
        INFO("byte " << b);
        const DecodedText d = decode_text(bytes({b}), Encoding::MacRoman, TextFallback::Utf8Strict);
        CHECK_FALSE(d.replaced);
    }
    CHECK(decode_text(std::span<const std::byte>{}, Encoding::MacRoman, TextFallback::Windows1252).utf8.empty());
}

TEST_CASE("text: ISO-8859-1 maps every byte to the code point of the same number") {
    CHECK(decode_text(bytes({0x80}), Encoding::Latin1, TextFallback::Windows1252).utf8 == "\xC2\x80");
    CHECK(decode_text(bytes({0xE4, 0x41}), Encoding::Latin1, TextFallback::Windows1252).utf8 == "\xC3\xA4" "A");
    CHECK(decode_text(bytes({0xFF}), Encoding::Latin1, TextFallback::Windows1252).utf8 == "\xC3\xBF");
}

TEST_CASE("text: the fallback for tags that declare no encoding") {
    const auto b = bytes({0x80, 0xE4});
    CHECK(decode_text(b, Encoding::Fallback, TextFallback::Windows1252).utf8 == "\xE2\x82\xAC" "\xC3\xA4");
    CHECK(decode_text(b, Encoding::Fallback, TextFallback::Latin1).utf8 == "\xC2\x80" "\xC3\xA4");
    // Utf8Strict: the bytes must be valid UTF-8
    CHECK(decode_text(bytes("\xC3\xA4"), Encoding::Fallback, TextFallback::Utf8Strict).utf8 == "\xC3\xA4");
    try {
        (void)decode_text(b, Encoding::Fallback, TextFallback::Utf8Strict);
        FAIL("expected InvalidStructure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INVALID_STRUCTURE);
    }
}

TEST_CASE("text: UTF-16 with and without a byte order mark") {
    CHECK(decode_text(bytes({0xFF, 0xFE, 0x41, 0x00, 0xE4, 0x00}), Encoding::Utf16Bom, TextFallback::Windows1252).utf8 == "A\xC3\xA4");
    CHECK(decode_text(bytes({0xFE, 0xFF, 0x00, 0x41, 0x00, 0xE4}), Encoding::Utf16Bom, TextFallback::Windows1252).utf8 == "A\xC3\xA4");
    // without a BOM (some v2.3 writers): little-endian, as AG3 and mutagen read it
    CHECK(decode_text(bytes({0x41, 0x00, 0xE4, 0x00}), Encoding::Utf16Bom, TextFallback::Windows1252).utf8 == "A\xC3\xA4");
    // UTF-16BE of v2.4 (no BOM)
    CHECK(decode_text(bytes({0x00, 0x41, 0x20, 0xAC}), Encoding::Utf16Be, TextFallback::Windows1252).utf8 == "A\xE2\x82\xAC");
    // a surrogate pair: U+1F3B5 MUSICAL NOTE = D83C DFB5
    CHECK(decode_text(bytes({0xFF, 0xFE, 0x3C, 0xD8, 0xB5, 0xDF}), Encoding::Utf16Bom, TextFallback::Windows1252).utf8 == utf8_of(0x1F3B5));
    // an unpaired surrogate and an odd last byte become U+FFFD
    const DecodedText lone = decode_text(bytes({0xFF, 0xFE, 0x3C, 0xD8, 0x41, 0x00}), Encoding::Utf16Bom, TextFallback::Windows1252);
    CHECK(lone.utf8 == kReplacement + "A");
    CHECK(lone.replaced);
    const DecodedText odd = decode_text(bytes({0xFF, 0xFE, 0x41, 0x00, 0x42}), Encoding::Utf16Bom, TextFallback::Windows1252);
    CHECK(odd.utf8 == "A" + kReplacement);
    // with Utf8Strict an invalid sequence is an error for the item
    try {
        (void)decode_text(bytes({0xFF, 0xFE, 0x3C, 0xD8}), Encoding::Utf16Bom, TextFallback::Utf8Strict);
        FAIL("expected InvalidStructure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INVALID_STRUCTURE);
    }
}

TEST_CASE("text: UTF-8, with a byte order mark and with invalid sequences") {
    CHECK(decode_text(bytes("\xEF\xBB\xBF" "abc"), Encoding::Utf8, TextFallback::Windows1252).utf8 == "abc");
    CHECK(decode_text(bytes("\xF0\x9F\x8E\xB5"), Encoding::Utf8, TextFallback::Windows1252).utf8 == utf8_of(0x1F3B5));
    // an overlong form, a surrogate encoded in UTF-8, a truncated sequence, a value above U+10FFFF
    // the overlong forms of '/' in two, three and four bytes (the two-byte one fails at its lead byte already; the others reach the range check)
    for (std::string_view bad : {std::string_view("\xC0\xAF"), std::string_view("\xE0\x80\xAF"), std::string_view("\xF0\x80\x80\xAF"),
                                 std::string_view("\xED\xA0\x80"), std::string_view("\xE2\x82"), std::string_view("\xF4\x90\x80\x80")}) {
        const DecodedText d = decode_text(bytes(bad), Encoding::Utf8, TextFallback::Windows1252);
        CHECK(d.replaced);
        CHECK(d.utf8.find(kReplacement) != std::string::npos);
    }
    CHECK_FALSE(decode_text(bytes("plain"), Encoding::Utf8, TextFallback::Windows1252).replaced);
}

TEST_CASE("text: split_values on the terminators of each encoding") {
    auto texts = [](std::string_view raw, Encoding e) {
        std::vector<std::string> out;
        const std::vector<std::byte> data = bytes(raw);   // the spans of split_values point into it: it must outlive them
        for (auto v : split_values(data, e, 100)) out.push_back(decode_text(v, e, TextFallback::Windows1252).utf8);
        return out;
    };
    CHECK(texts(std::string_view("a\0b\0", 4), Encoding::Latin1) == std::vector<std::string>{"a", "b"});   // a trailing terminator adds nothing
    CHECK(texts(std::string_view("a\0\0b", 4), Encoding::Latin1) == std::vector<std::string>{"a", "", "b"});
    CHECK(texts(std::string_view("", 0), Encoding::Latin1).empty());
    CHECK(texts(std::string_view("single", 6), Encoding::Utf8) == std::vector<std::string>{"single"});
    // UTF-16: the terminator is 00 00 at an even position; "A" = 41 00 must not be split at its zero byte
    CHECK(texts(std::string_view("\xFF\xFE" "A\0\0\0\xFF\xFE" "B\0", 10), Encoding::Utf16Bom) == std::vector<std::string>{"A", "B"});
    CHECK(texts(std::string_view("\0A\0\0\0B", 6), Encoding::Utf16Be) == std::vector<std::string>{"A", "B"});
    // 00 00 at an odd position is no terminator: 41 00 00 42 are the two characters U+0041 and U+4200
    CHECK(texts(std::string_view("A\0\0B", 4), Encoding::Utf16Bom).size() == 1);
    // a run of terminators at the end pads the field: no empty values (mutagen reads such TXXX values the same way, corpus of M2.3)
    CHECK(texts(std::string_view("a\0\0\0", 4), Encoding::Latin1) == std::vector<std::string>{"a"});
    CHECK(texts(std::string_view("\0\0\0", 3), Encoding::Latin1).empty());
    CHECK(texts(std::string_view("\xFF\xFE" "A\0\0\0\0\0", 8), Encoding::Utf16Bom) == std::vector<std::string>{"A"});
    // an odd last byte of UTF-16 is no terminator
    CHECK(texts(std::string_view("\0A\0\0\0", 5), Encoding::Utf16Be).size() == 2);
}

TEST_CASE("text: split_values refuses more values than allowed") {
    const std::vector<std::byte> data = bytes(std::string_view("a\0b\0c\0", 6));
    CHECK(split_values(data, Encoding::Latin1, 3).size() == 3);
    CHECK_THROWS_AS(split_values(data, Encoding::Latin1, 2), Failure);
    const std::vector<std::byte> unterminated = bytes(std::string_view("a\0b\0c", 5));
    CHECK_THROWS_AS(split_values(unterminated, Encoding::Latin1, 2), Failure);
    try {
        std::vector<std::byte> many;
        for (int k = 0; k < 1000; ++k) many.insert(many.end(), {std::byte{'x'}, std::byte{0}});
        (void)split_values(many, Encoding::Latin1, 999);
        FAIL("expected LimitExceeded");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
}

namespace {

constexpr std::array<Encoding, 7> kAllEncodings = {Encoding::Latin1, Encoding::Windows1252, Encoding::Utf16Bom, Encoding::Utf16Be,
                                                   Encoding::Utf8,   Encoding::Fallback,    Encoding::MacRoman};
constexpr std::array<TextFallback, 3> kAllFallbacks = {TextFallback::Windows1252, TextFallback::Latin1, TextFallback::Utf8Strict};

// decoded_text_size must give the size of decode_text's result, and where decode_text throws (Utf8Strict) the very same Failure.
void check_size_agrees(const std::vector<std::byte>& b, Encoding encoding, TextFallback fallback) {
    bool decode_threw = false;
    ag4_status decode_status = AG4_OK;
    std::string decode_what;
    uint64_t expected = 0;
    try {
        expected = decode_text(b, encoding, fallback).utf8.size();
    } catch (const Failure& f) {
        decode_threw = true;
        decode_status = f.status();
        decode_what = f.what();
    }
    try {
        const uint64_t size = decoded_text_size(b, encoding, fallback);
        REQUIRE_FALSE(decode_threw);
        REQUIRE(size == expected);
    } catch (const Failure& f) {
        REQUIRE(decode_threw);
        CHECK(f.status() == decode_status);
        CHECK(std::string(f.what()) == decode_what);
    }
}

void check_size_agrees_everywhere(const std::vector<std::byte>& b) {
    for (Encoding e : kAllEncodings)
        for (TextFallback fb : kAllFallbacks) check_size_agrees(b, e, fb);
}

std::vector<std::byte> bytes_of(const std::vector<int>& v) {
    std::vector<std::byte> b;
    for (int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

}  // namespace

TEST_CASE("text: decoded_text_size is the size of decode_text for the published examples") {
    // every single byte (the Windows-1252 table with its undefined bytes, Mac OS Roman, ISO 8859-1, UTF-8 leads)
    for (int v = 0; v < 256; ++v) check_size_agrees_everywhere(bytes({v}));
    for (const Cp1252Case& c : kCp1252) check_size_agrees_everywhere(bytes({c.byte, c.byte}));
    // the boundaries of the UTF-8 lengths, as UTF-8 and as UTF-16 (little- and big-endian, with and without a surrogate pair)
    for (uint32_t cp : {0x7Fu, 0x80u, 0x7FFu, 0x800u, 0xFFFFu, 0x10000u, 0x10FFFFu}) {
        check_size_agrees_everywhere(bytes(utf8_of(cp)));
        std::vector<int> le{0xFF, 0xFE};
        std::vector<int> be{0xFE, 0xFF};
        if (cp < 0x10000) {
            le.insert(le.end(), {int(cp & 0xFF), int(cp >> 8)});
            be.insert(be.end(), {int(cp >> 8), int(cp & 0xFF)});
        } else {
            const uint32_t v = cp - 0x10000;
            const uint32_t hi = 0xD800 + (v >> 10);
            const uint32_t lo = 0xDC00 + (v & 0x3FF);
            le.insert(le.end(), {int(hi & 0xFF), int(hi >> 8), int(lo & 0xFF), int(lo >> 8)});
            be.insert(be.end(), {int(hi >> 8), int(hi & 0xFF), int(lo >> 8), int(lo & 0xFF)});
        }
        check_size_agrees_everywhere(bytes_of(le));
        check_size_agrees_everywhere(bytes_of(be));
    }
    // the examples of the tests above: a BOM, invalid UTF-8, an odd UTF-16 length
    check_size_agrees_everywhere(bytes("\xEF\xBB\xBF" "abc"));
    for (std::string_view bad : {std::string_view("\xC0\xAF"), std::string_view("\xE0\x80\xAF"), std::string_view("\xF0\x80\x80\xAF"),
                                 std::string_view("\xED\xA0\x80"), std::string_view("\xE2\x82"), std::string_view("\xF4\x90\x80\x80")})
        check_size_agrees_everywhere(bytes(bad));
    check_size_agrees_everywhere(bytes({0xFF, 0xFE, 0x41, 0x00, 0x42}));
    check_size_agrees_everywhere(std::vector<std::byte>{});
}

TEST_CASE("text: runs of ASCII of every length around a byte that is none") {
    for (size_t before = 0; before < 20; ++before) {
        for (size_t behind = 0; behind < 20; ++behind) {
            std::string a, b;
            for (size_t i = 0; i < before; ++i) a += static_cast<char>((i * 37 + 1) % 128);   // the control characters and NUL are ASCII, too
            for (size_t i = 0; i < behind; ++i) b += static_cast<char>((i * 53) % 128);
            INFO(before << " " << behind);
            CHECK(decode_text(bytes(a + b), Encoding::Utf8, TextFallback::Windows1252).utf8 == a + b);
            CHECK(decode_text(bytes(a + "\xC3\xA9" + b), Encoding::Utf8, TextFallback::Windows1252).utf8 == a + utf8_of(0xE9) + b);
            CHECK(decode_text(bytes(a + "\xFF" + b), Encoding::Utf8, TextFallback::Windows1252).utf8 == a + kReplacement + b);
            CHECK(decode_text(bytes(a + "\xE9" + b), Encoding::Latin1, TextFallback::Windows1252).utf8 == a + utf8_of(0xE9) + b);
            CHECK(decode_text(bytes(a + "\x80" + b), Encoding::Windows1252, TextFallback::Windows1252).utf8 == a + utf8_of(0x20AC) + b);
            check_size_agrees_everywhere(bytes(a + "\xC3\xA9" + b));
        }
    }
}

TEST_CASE("text: decoded_text_size is the size of decode_text for random byte strings") {
    std::mt19937 rng(0xA64);
    // uniform bytes, and bytes drawn from the values that matter to the decoders (UTF-8 leads and continuations, surrogate halves, ASCII)
    const std::array<int, 16> interesting = {0x00, 0x41, 0x7F, 0x80, 0x9D, 0xBF, 0xC2, 0xDF, 0xE0, 0xEF, 0xF0, 0xF4, 0xF5, 0xD8, 0xDC, 0xFF};
    for (int round = 0; round < 2000; ++round) {
        const size_t length = rng() % 65;
        std::vector<std::byte> b(length);
        for (std::byte& x : b) x = static_cast<std::byte>(round % 2 == 0 ? rng() & 0xFF : interesting[rng() % interesting.size()]);
        check_size_agrees_everywhere(b);
    }
}

TEST_CASE("text: decoded_text_size of 1000 bytes of 0xE9 in each fallback") {
    const std::vector<std::byte> e9(1000, std::byte{0xE9});
    CHECK(decoded_text_size(e9, Encoding::Fallback, TextFallback::Windows1252) == 2000);
    CHECK(decoded_text_size(e9, Encoding::Fallback, TextFallback::Latin1) == 2000);
    CHECK(decoded_text_size(e9, Encoding::Windows1252, TextFallback::Utf8Strict) == 2000);
    CHECK(decoded_text_size(e9, Encoding::Latin1, TextFallback::Utf8Strict) == 2000);
    // as UTF-8 every 0xE9 is a lead byte without its continuation bytes: U+FFFD, 3 bytes each
    CHECK(decoded_text_size(e9, Encoding::Utf8, TextFallback::Windows1252) == 3000);
    CHECK(decode_text(e9, Encoding::Utf8, TextFallback::Windows1252).utf8.size() == 3000);
    check_size_agrees_everywhere(e9);
}

TEST_CASE("text: decoded_text_size of a lone UTF-16 surrogate counts the 3 bytes of U+FFFD") {
    CHECK(decoded_text_size(bytes({0xFF, 0xFE, 0x3C, 0xD8}), Encoding::Utf16Bom, TextFallback::Windows1252) == 3);   // a high surrogate
    CHECK(decoded_text_size(bytes({0x3C, 0xD8, 0x41, 0x00}), Encoding::Utf16Bom, TextFallback::Latin1) == 4);       // ... before a letter
    CHECK(decoded_text_size(bytes({0xDC, 0xB5}), Encoding::Utf16Be, TextFallback::Windows1252) == 3);                // a low surrogate
    CHECK(decoded_text_size(bytes({0x41, 0x00, 0x42}), Encoding::Utf16Bom, TextFallback::Windows1252) == 4);         // an odd last byte
}

TEST_CASE("text: with Utf8Strict decoded_text_size throws what decode_text throws") {
    const auto bad = bytes({0x80, 0xE4});
    for (Encoding e : {Encoding::Fallback, Encoding::Utf8}) {
        std::string expected_what;
        try {
            (void)decode_text(bad, e, TextFallback::Utf8Strict);
            FAIL("decode_text did not throw");
        } catch (const Failure& f) {
            expected_what = f.what();
        }
        try {
            (void)decoded_text_size(bad, e, TextFallback::Utf8Strict);
            FAIL("decoded_text_size did not throw");
        } catch (const Failure& f) {
            CHECK(f.status() == AG4_INVALID_STRUCTURE);
            CHECK(std::string(f.what()) == expected_what);
        }
    }
    CHECK_THROWS_AS(decoded_text_size(bytes({0xFF, 0xFE, 0x3C, 0xD8}), Encoding::Utf16Bom, TextFallback::Utf8Strict), Failure);
}

TEST_CASE("text: decode_text_charged charges the exact size before it decodes, and keeps the charge") {
    Limits limits;
    limits.max_memory_per_handle = 20;
    Budget budget(limits);
    const auto e9 = bytes({0xE9, 0xE9, 0xE9});
    const DecodedText d = decode_text_charged(e9, Encoding::Fallback, TextFallback::Windows1252, budget);
    CHECK(d.utf8 == "\xC3\xA9\xC3\xA9\xC3\xA9");
    CHECK(budget.memory.used() == 6);

    // a text above the limit is refused with LimitExceeded and charges nothing
    const std::vector<std::byte> eight(8, std::byte{0xE9});   // 16 bytes would bring the count to 22
    try {
        (void)decode_text_charged(eight, Encoding::Fallback, TextFallback::Windows1252, budget);
        FAIL("expected LimitExceeded");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
    CHECK(budget.memory.used() == 6);
    // exactly up to the limit
    const std::vector<std::byte> seven(7, std::byte{0xE9});   // 14 bytes: 20 in all
    CHECK(decode_text_charged(seven, Encoding::Fallback, TextFallback::Windows1252, budget).utf8.size() == 14);
    CHECK(budget.memory.used() == 20);
    // invalid input with Utf8Strict: the Failure of the decoder, nothing charged
    Budget strict(limits);
    CHECK_THROWS_AS(decode_text_charged(e9, Encoding::Utf8, TextFallback::Utf8Strict, strict), Failure);
    CHECK(strict.memory.used() == 0);
}

TEST_CASE("text: decode_utf8_or_fallback_charged charges the size of the text it returns") {
    Limits limits;
    limits.max_memory_per_handle = 100;
    for (TextFallback fb : kAllFallbacks) {
        for (const std::vector<std::byte>& b :
             {bytes("plain"), bytes("\xC3\xA4\xF0\x9F\x8E\xB5"), bytes({0xE4, 0x80, 0xE9}), std::vector<std::byte>{}}) {
            Budget budget(limits);
            const DecodedText expected = decode_utf8_or_fallback(b, fb);
            const DecodedText d = decode_utf8_or_fallback_charged(b, fb, budget);
            CHECK(d.utf8 == expected.utf8);
            CHECK(d.replaced == expected.replaced);
            CHECK(budget.memory.used() == expected.utf8.size());
        }
    }
    // 0xE9 x 30 is no UTF-8: the Windows-1252 text is 60 bytes, the U+FFFD text of Utf8Strict 90
    const std::vector<std::byte> e9(30, std::byte{0xE9});
    Budget a(limits);
    CHECK(decode_utf8_or_fallback_charged(e9, TextFallback::Windows1252, a).utf8.size() == 60);
    CHECK(a.memory.used() == 60);
    Budget b(limits);
    CHECK(decode_utf8_or_fallback_charged(e9, TextFallback::Utf8Strict, b).utf8.size() == 90);
    CHECK(b.memory.used() == 90);
    limits.max_memory_per_handle = 59;
    Budget c(limits);
    CHECK_THROWS_AS(decode_utf8_or_fallback_charged(e9, TextFallback::Windows1252, c), Failure);
    CHECK(c.memory.used() == 0);
}
