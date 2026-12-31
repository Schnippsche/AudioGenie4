// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The text encodings of the tags, decoded into UTF-8 (concept chapter 9): ISO-8859-1, Windows-1252, Mac OS Roman, UTF-16 with or without a byte order mark,
// UTF-16BE and UTF-8; tags that declare no encoding use the TextFallback of the configuration.  Invalid sequences become U+FFFD, except with
// TextFallback::Utf8Strict, which refuses them (Failure(InvalidStructure)).

#include "core/budget.hpp"
#include "core/enums.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

enum class Encoding : uint8_t {
    Latin1,       // ISO-8859-1: every byte is the code point of the same number
    Windows1252,  // code page 1252
    Utf16Bom,     // UTF-16 with a byte order mark; without one, little-endian
    Utf16Be,      // UTF-16 big-endian without a byte order mark (ID3v2.4 encoding $02)
    Utf8,         // UTF-8, a leading byte order mark is removed
    Fallback,     // the tag declares none: the TextFallback of the configuration
    MacRoman      // Mac OS Roman (Unicode's ROMAN.TXT; 0xDB is the euro sign, 0xF0 U+F8FF); appended: tag_api.cpp maps AG4_ENCODING_* by position, and has no C value for it
};

struct DecodedText {
    std::string utf8;
    bool replaced = false;   // an invalid sequence was replaced by U+FFFD
};

DecodedText decode_text(std::span<const std::byte> bytes, Encoding encoding, TextFallback fallback);

// Exactly decode_text(bytes, encoding, fallback).utf8.size(), without allocating the text (the same decoding loop, counting instead of appending);
// with TextFallback::Utf8Strict it throws the Failure that decode_text throws.
uint64_t decoded_text_size(std::span<const std::byte> bytes, Encoding encoding, TextFallback fallback);

// decode_text for bytes that come from the file: the size of the text is charged to budget.memory (Failure(LimitExceeded)) before the text is
// allocated.  The charge stays: the text is kept (it is a part of the model).
DecodedText decode_text_charged(std::span<const std::byte> bytes, Encoding encoding, TextFallback fallback, Budget& budget);

// A text that a format defines as UTF-8: decoded as UTF-8 if it is valid; else decoded as a whole with the text fallback (Windows-1252 or ISO
// 8859-1), and with TextFallback::Utf8Strict as UTF-8 with U+FFFD for the invalid bytes (the text is not refused).  `replaced` is true when
// the bytes are not valid UTF-8: the caller reports it, naming text_fallback_name(fallback) (the Vorbis comment, M2.6b Decision 2a; the iTunes
// text, M2.6c Decision 10).
DecodedText decode_utf8_or_fallback(std::span<const std::byte> bytes, TextFallback fallback);
// The size of decode_utf8_or_fallback(...).utf8 without allocating it, and the same decoding with that size charged to budget.memory first
// (as decode_text_charged).
uint64_t decoded_utf8_or_fallback_size(std::span<const std::byte> bytes, TextFallback fallback);
DecodedText decode_utf8_or_fallback_charged(std::span<const std::byte> bytes, TextFallback fallback, Budget& budget);
// A text whose format declares no encoding, or one that writers do not keep to (ID3v1, Lyrics3, APE v1, the text chunks of WAV and AIFF files): UTF-8 if it holds a
// character beyond ASCII and is valid UTF-8 (a text in a single-byte encoding practically never is), else `otherwise` with `fallback`.  `cut`: the text fills a
// field of fixed size, so its last character may be the beginning of one: that is left out where a whole character in front of it says UTF-8.
struct UndeclaredText {
    std::string utf8;
    Encoding encoding = Encoding::Fallback;   // the one it was read with
};
bool reads_as_utf8(std::span<const std::byte> bytes);   // valid UTF-8 with a character beyond ASCII
UndeclaredText decode_undeclared_charged(std::span<const std::byte> bytes, Encoding otherwise, TextFallback fallback, bool cut, Budget& budget);
// "Windows-1252", "ISO 8859-1", "UTF-8" (Utf8Strict: no other encoding).
const char* text_fallback_name(TextFallback fallback) noexcept;

// The encoding of a code page of the RIFF CSET chunk (Decision 4 of M2.6a): 0 and 28591 ISO 8859-1, 1252 Windows-1252, 65001 UTF-8;
// nullopt for every other code page (the caller reads ISO 8859-1 and says so in a diagnostic).
std::optional<Encoding> code_page_encoding(uint16_t code_page) noexcept;

// The values of a list that is separated (and possibly ended) by terminators: one NUL byte, or two at an even position for UTF-16.  The
// terminators at the end (one, or a run of them that pads the field) add no empty value; an empty input has no values.  Failure(LimitExceeded) for more than max_values values (a value of
// zero bytes would otherwise become millions of empty values).
std::vector<std::span<const std::byte>> split_values(std::span<const std::byte> bytes, Encoding encoding, size_t max_values);

// The code points of a UTF-8 text (RFC 3629: no overlong form, no surrogate, nothing above U+10FFFF, no NUL); Failure(ValueNotRepresentable) otherwise,
// naming `what`.
std::vector<char32_t> utf8_code_points(const std::string& s, const char* what);

// The byte of a code point in the single-byte fallback (Windows-1252: the 0x80..0x9F block of the table above; ISO 8859-1: U+0000..U+00FF); nullopt when
// the encoding has none (and always for TextFallback::Utf8Strict).  The inverse of the single-byte decoding.
std::optional<uint8_t> encode_single_byte(char32_t cp, TextFallback fallback) noexcept;

// The Mac OS Roman bytes of a UTF-8 text; nullopt when the encoding lacks one of its characters.  The inverse of Encoding::MacRoman.
// Failure(ValueNotRepresentable) for a text that is not valid UTF-8.
std::optional<std::vector<std::byte>> encode_mac_roman(const std::string& utf8);

// The UTF-8 bytes of one code point.
std::string encode_utf8(char32_t cp);

}  // namespace ag4
