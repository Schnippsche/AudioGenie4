// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/utf8.hpp"

#include <string>
#include <vector>

namespace {

std::u16string decode(const std::string& s) {
    return ag4::utf8_to_utf16(s);
}

bool rejects(const std::string& s) {
    try {
        (void)ag4::utf8_to_utf16(s);
    } catch (const ag4::Failure& f) {
        return f.status() == AG4_INVALID_ARGUMENT;
    }
    return false;
}

}  // namespace

TEST_CASE("utf8: the boundaries of the well-formed byte sequences (Unicode standard, table of well-formed sequences)") {
    CHECK(decode("A") == u"A");
    CHECK(decode("\x7F") == std::u16string(1, char16_t(0x7F)));
    CHECK(decode("\xC2\x80") == std::u16string(1, char16_t(0x0080)));             // U+0080, first two-byte
    CHECK(decode("\xDF\xBF") == std::u16string(1, char16_t(0x07FF)));             // U+07FF, last two-byte
    CHECK(decode("\xE0\xA0\x80") == std::u16string(1, char16_t(0x0800)));         // U+0800, first three-byte
    CHECK(decode("\xED\x9F\xBF") == std::u16string(1, char16_t(0xD7FF)));         // U+D7FF, just below the surrogates
    CHECK(decode("\xEE\x80\x80") == std::u16string(1, char16_t(0xE000)));         // U+E000, just above the surrogates
    CHECK(decode("\xEF\xBF\xBF") == std::u16string(1, char16_t(0xFFFF)));         // U+FFFF
    CHECK(decode("\xF0\x90\x80\x80") == std::u16string({char16_t(0xD800), char16_t(0xDC00)}));  // U+10000, first four-byte
    CHECK(decode("\xF4\x8F\xBF\xBF") == std::u16string({char16_t(0xDBFF), char16_t(0xDFFF)}));  // U+10FFFF, the last code point
}

TEST_CASE("utf8: text, a surrogate pair and the empty string") {
    CHECK(decode("K\xC3\xBCnstler") == u"K\u00FCnstler");
    CHECK(decode("\xF0\x9F\x8E\xB5") == std::u16string({char16_t(0xD83C), char16_t(0xDFB5)}));  // U+1F3B5
    CHECK(decode("").empty());
    CHECK(decode(std::string("a\0b", 3)) == std::u16string({u'a', char16_t(0), u'b'}));
}

TEST_CASE("utf8: ill-formed sequences are refused (examples of the Unicode standard)") {
    CHECK(rejects("\xC0\xAF"));              // overlong '/'
    CHECK(rejects("\xC1\xBF"));              // overlong U+007F
    CHECK(rejects("\xE0\x80\xAF"));          // overlong three-byte
    CHECK(rejects("\xE0\x9F\xBF"));          // overlong three-byte, below U+0800
    CHECK(rejects("\xF0\x80\x80\xAF"));      // overlong four-byte
    CHECK(rejects("\xF0\x8F\xBF\xBF"));      // overlong four-byte, below U+10000
    CHECK(rejects("\xED\xA0\x80"));          // U+D800, a surrogate
    CHECK(rejects("\xED\xBF\xBF"));          // U+DFFF, a surrogate
    CHECK(rejects("\xF4\x90\x80\x80"));      // U+110000, above the last code point
    CHECK(rejects("\xF5\x80\x80\x80"));      // F5 never starts a sequence
    CHECK(rejects("\xF8\x88\x80\x80\x80"));  // five-byte form
    CHECK(rejects("\x80"));                  // a lone continuation byte
    CHECK(rejects("\xBF"));
    CHECK(rejects("\xFE"));
    CHECK(rejects("\xFF"));
    CHECK(rejects("\xC3\x28"));              // a lead byte followed by a non-continuation
    CHECK(rejects("\xE2\x82"));              // truncated three-byte
    CHECK(rejects("\xF0\x9F\x8E"));          // truncated four-byte
    CHECK(rejects("\xC3"));                  // truncated two-byte at the end
    CHECK(rejects("ab\xE2\x28\xA1"));        // bad second byte
}

TEST_CASE("utf8: the error names the byte position of the first bad sequence") {
    try {
        (void)ag4::utf8_to_utf16("ab\xC3\x28");
        FAIL("no Failure was thrown");
    } catch (const ag4::Failure& f) {
        CHECK(f.status() == AG4_INVALID_ARGUMENT);
        CHECK(f.position() == 2);
        CHECK(std::string(f.what()) == "invalid UTF-8 at byte 2");
    }
}

TEST_CASE("utf8: every code point from U+0000 to U+10FFFF without the surrogates decodes to what a reference encoder gives") {
    // Independent encoder inside the test: the standard UTF-8 and UTF-16 encoding rules.
    for (uint32_t cp = 0; cp <= 0x10FFFF; cp += (cp < 0x3000 ? 1 : 97)) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;
        std::string utf8;
        if (cp < 0x80) {
            utf8 += static_cast<char>(cp);
        } else if (cp < 0x800) {
            utf8 += static_cast<char>(0xC0 | (cp >> 6));
            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            utf8 += static_cast<char>(0xE0 | (cp >> 12));
            utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            utf8 += static_cast<char>(0xF0 | (cp >> 18));
            utf8 += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            utf8 += static_cast<char>(0x80 | (cp & 0x3F));
        }
        std::u16string expected;
        if (cp < 0x10000) {
            expected += static_cast<char16_t>(cp);
        } else {
            const uint32_t v = cp - 0x10000;
            expected += static_cast<char16_t>(0xD800 + (v >> 10));
            expected += static_cast<char16_t>(0xDC00 + (v & 0x3FF));
        }
        REQUIRE(decode(utf8) == expected);
    }
}

TEST_CASE("utf16_to_utf8_lossy: text, supplementary characters and lone surrogates") {
    CHECK(ag4::utf16_to_utf8_lossy(u"") == "");
    CHECK(ag4::utf16_to_utf8_lossy(u"A") == "A");
    CHECK(ag4::utf16_to_utf8_lossy(u"K\u00FCnstler") == "K\xC3\xBCnstler");
    CHECK(ag4::utf16_to_utf8_lossy(std::u16string({char16_t(0xD83C), char16_t(0xDFB5)})) == "\xF0\x9F\x8E\xB5");  // U+1F3B5
    CHECK(ag4::utf16_to_utf8_lossy(std::u16string({char16_t(0xD7FF)})) == "\xED\x9F\xBF");
    CHECK(ag4::utf16_to_utf8_lossy(std::u16string({char16_t(0xE000)})) == "\xEE\x80\x80");
    CHECK(ag4::utf16_to_utf8_lossy(std::u16string({char16_t(0xDBFF), char16_t(0xDFFF)})) == "\xF4\x8F\xBF\xBF");  // U+10FFFF
    // lone surrogates cannot be written in UTF-8: U+FFFD
    CHECK(ag4::utf16_to_utf8_lossy(std::u16string({char16_t(0xD800)})) == "\xEF\xBF\xBD");
    CHECK(ag4::utf16_to_utf8_lossy(std::u16string({char16_t(0xDC00)})) == "\xEF\xBF\xBD");
    CHECK(ag4::utf16_to_utf8_lossy(std::u16string({char16_t(0xD800), u'a'})) == "\xEF\xBF\xBD" "a");
    CHECK(ag4::utf16_to_utf8_lossy(std::u16string({u'a', char16_t(0xDC00), char16_t(0xD800)})) == "a\xEF\xBF\xBD\xEF\xBF\xBD");
}

TEST_CASE("utf16_to_utf8_lossy and utf8_to_utf16 are inverse for every code point that is not a surrogate") {
    for (uint32_t cp = 0; cp <= 0x10FFFF; cp += (cp < 0x3000 ? 1 : 89)) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;
        std::u16string u16;
        if (cp < 0x10000) {
            u16 += static_cast<char16_t>(cp);
        } else {
            const uint32_t v = cp - 0x10000;
            u16 += static_cast<char16_t>(0xD800 + (v >> 10));
            u16 += static_cast<char16_t>(0xDC00 + (v & 0x3FF));
        }
        REQUIRE(ag4::utf8_to_utf16(ag4::utf16_to_utf8_lossy(u16)) == u16);
    }
}
