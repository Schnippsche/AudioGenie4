// SPDX-License-Identifier: LGPL-2.1-or-later
#include "text/encoding.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <utility>

namespace ag4 {
namespace {

// Code page 1252, bytes 0x80 to 0x9F (unicode.org/Public/MAPPINGS/VENDORS/MICSFT/WINDOWS/CP1252.TXT); 0 marks the five undefined bytes.
constexpr std::array<uint16_t, 32> kCp1252High = {
    0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
    0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};

// Mac OS Roman, bytes 0x80 to 0xFF (generated from Unicode's ROMAN.TXT by tools/check/gen_mac_roman.py); the bytes below 0x80 are their own
// code points, the control characters included.
constexpr std::array<uint16_t, 128> kMacRomanHigh = {
#include "text/mac_roman.inc"
};

constexpr uint32_t kReplacement = 0xFFFD;

void append_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

unsigned u8(std::byte b) { return static_cast<unsigned>(b); }

// The two sinks of the decoders: one appends the UTF-8 of each code point, the other adds up its length.  Both are driven by the same
// decoding loops, so decoded_text_size cannot drift from decode_text.
struct AppendSink {
    std::string utf8;
    void put(uint32_t cp) { append_utf8(utf8, cp); }
    void ascii(const std::byte* b, size_t n) { utf8.append(reinterpret_cast<const char*>(b), n); }
};

struct CountSink {
    uint64_t size = 0;
    void ascii(const std::byte*, size_t n) { size += n; }
    void put(uint32_t cp) { size += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4; }
};

template <class Sink>
class Decoder {
public:
    explicit Decoder(bool strict) : strict_(strict) {}

    void put(uint32_t cp) { sink_.put(cp); }

    void invalid(const char* what) {
        if (strict_) throw Failure(AG4_INVALID_STRUCTURE, std::string("invalid text: ") + what);
        put(kReplacement);
        replaced_ = true;
    }

    Sink& sink() { return sink_; }
    bool replaced() const { return replaced_; }

private:
    bool strict_;
    bool replaced_ = false;
    Sink sink_;
};

// The number of bytes below 0x80 at the start of `b`.
size_t ascii_run(std::span<const std::byte> b) {
    size_t i = 0;
    uint64_t word = 0;
    for (; b.size() - i >= sizeof word; i += sizeof word) {
        std::memcpy(&word, b.data() + i, sizeof word);
        if ((word & 0x8080808080808080u) != 0) break;
    }
    while (i < b.size() && u8(b[i]) < 0x80) ++i;
    return i;
}

template <class D>
void single_byte(std::span<const std::byte> b, bool windows1252, D& d) {
    const size_t n = ascii_run(b);
    d.sink().ascii(b.data(), n);
    for (std::byte x : b.subspan(n)) {
        const unsigned v = u8(x);
        if (windows1252 && v >= 0x80 && v <= 0x9F) {
            const uint16_t cp = kCp1252High[v - 0x80];
            if (cp == 0) d.invalid("a byte that code page 1252 does not define");
            else d.put(cp);
        } else {
            d.put(v);
        }
    }
}

template <class D>
void mac_roman(std::span<const std::byte> b, D& d) {
    for (std::byte x : b) {
        const unsigned v = u8(x);
        d.put(v < 0x80 ? v : kMacRomanHigh[v - 0x80]);
    }
}

template <class D>
void utf16(std::span<const std::byte> b, bool big_endian, D& d) {
    size_t i = 0;
    auto unit = [&](size_t at) -> uint32_t {
        return big_endian ? (u8(b[at]) << 8) | u8(b[at + 1]) : u8(b[at]) | (u8(b[at + 1]) << 8);
    };
    while (i + 2 <= b.size()) {
        const uint32_t u = unit(i);
        i += 2;
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 2 <= b.size()) {
                const uint32_t low = unit(i);
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    i += 2;
                    d.put(0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00));
                    continue;
                }
            }
            d.invalid("a high surrogate without a low surrogate");
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            d.invalid("a low surrogate without a high surrogate");
        } else {
            d.put(u);
        }
    }
    if (i < b.size()) d.invalid("an odd number of bytes in UTF-16");
}

template <class D>
void utf8(std::span<const std::byte> b, D& d) {
    size_t i = 0;
    if (b.size() >= 3 && u8(b[0]) == 0xEF && u8(b[1]) == 0xBB && u8(b[2]) == 0xBF) i = 3;
    while (i < b.size()) {
        const unsigned lead = u8(b[i]);
        if (lead < 0x80) {
            const size_t n = ascii_run(b.subspan(i));
            d.sink().ascii(b.data() + i, n);
            i += n;
            continue;
        }
        size_t length = 0;
        uint32_t cp = 0;
        uint32_t min = 0;
        if (lead >= 0xC2 && lead <= 0xDF) { length = 2; cp = lead & 0x1F; min = 0x80; }
        else if (lead >= 0xE0 && lead <= 0xEF) { length = 3; cp = lead & 0x0F; min = 0x800; }
        else if (lead >= 0xF0 && lead <= 0xF4) { length = 4; cp = lead & 0x07; min = 0x10000; }
        bool ok = length != 0 && i + length <= b.size();
        for (size_t k = 1; ok && k < length; ++k) {
            const unsigned c = u8(b[i + k]);
            if ((c & 0xC0) != 0x80) ok = false;
            cp = (cp << 6) | (c & 0x3F);
        }
        if (ok && (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))) ok = false;   // overlong, too large, a surrogate
        if (!ok) {
            d.invalid("an invalid UTF-8 sequence");
            ++i;   // continue behind the lead byte
            while (i < b.size() && (u8(b[i]) & 0xC0) == 0x80) ++i;
            continue;
        }
        d.put(cp);
        i += length;
    }
}

// The code point loop of decode_text and decoded_text_size.
template <class D>
void decode_into(std::span<const std::byte> bytes, Encoding encoding, TextFallback fallback, D& d) {
    if (encoding == Encoding::Fallback) {
        switch (fallback) {
            case TextFallback::Windows1252: encoding = Encoding::Windows1252; break;
            case TextFallback::Latin1: encoding = Encoding::Latin1; break;
            case TextFallback::Utf8Strict: encoding = Encoding::Utf8; break;
        }
    }
    switch (encoding) {
        case Encoding::Latin1: single_byte(bytes, false, d); break;
        case Encoding::Windows1252: single_byte(bytes, true, d); break;
        case Encoding::Utf16Be: utf16(bytes, true, d); break;
        case Encoding::Utf16Bom: {
            bool big = false;
            if (bytes.size() >= 2 && u8(bytes[0]) == 0xFE && u8(bytes[1]) == 0xFF) { big = true; bytes = bytes.subspan(2); }
            else if (bytes.size() >= 2 && u8(bytes[0]) == 0xFF && u8(bytes[1]) == 0xFE) { bytes = bytes.subspan(2); }
            utf16(bytes, big, d);
            break;
        }
        case Encoding::Utf8: utf8(bytes, d); break;
        case Encoding::MacRoman: mac_roman(bytes, d); break;
        case Encoding::Fallback: break;
    }
}

}  // namespace

namespace {

// decode_text with the size of the text reserved first (the charged forms know it): the string does not grow by steps while it is decoded.
DecodedText decode_reserved(std::span<const std::byte> bytes, Encoding encoding, TextFallback fallback, uint64_t size) {
    Decoder<AppendSink> d(fallback == TextFallback::Utf8Strict);
    d.sink().utf8.reserve(narrow<size_t>(size, "a decoded text"));
    decode_into(bytes, encoding, fallback, d);
    DecodedText result;
    result.utf8 = std::move(d.sink().utf8);
    result.replaced = d.replaced();
    return result;
}

// Whether the bytes are valid UTF-8 (nothing would be replaced), and the size of their text as UTF-8; nothing is allocated.
std::pair<bool, uint64_t> utf8_check(std::span<const std::byte> bytes) {
    Decoder<CountSink> d(false);
    decode_into(bytes, Encoding::Utf8, TextFallback::Latin1, d);
    return {!d.replaced(), d.sink().size};
}

}  // namespace

DecodedText decode_text(std::span<const std::byte> bytes, Encoding encoding, TextFallback fallback) {
    Decoder<AppendSink> d(fallback == TextFallback::Utf8Strict);
    decode_into(bytes, encoding, fallback, d);
    DecodedText result;
    result.utf8 = std::move(d.sink().utf8);
    result.replaced = d.replaced();
    return result;
}

uint64_t decoded_text_size(std::span<const std::byte> bytes, Encoding encoding, TextFallback fallback) {
    Decoder<CountSink> d(fallback == TextFallback::Utf8Strict);
    decode_into(bytes, encoding, fallback, d);
    return d.sink().size;
}

DecodedText decode_text_charged(std::span<const std::byte> bytes, Encoding encoding, TextFallback fallback, Budget& budget) {
    const uint64_t size = decoded_text_size(bytes, encoding, fallback);
    budget.memory.add(size);
    return decode_reserved(bytes, encoding, fallback, size);
}

// The validity is checked without allocating, so a text that is no UTF-8 is decoded once, with the fallback, and not first as UTF-8 with U+FFFD.
DecodedText decode_utf8_or_fallback(std::span<const std::byte> bytes, TextFallback fallback) {
    const auto [valid, size] = utf8_check(bytes);
    if (valid || fallback == TextFallback::Utf8Strict) {
        DecodedText d = decode_reserved(bytes, Encoding::Utf8, TextFallback::Latin1, size);
        return d;
    }
    DecodedText f = decode_text(bytes, Encoding::Fallback, fallback);
    f.replaced = true;
    return f;
}

uint64_t decoded_utf8_or_fallback_size(std::span<const std::byte> bytes, TextFallback fallback) {
    const auto [valid, size] = utf8_check(bytes);
    if (valid || fallback == TextFallback::Utf8Strict) return size;
    return decoded_text_size(bytes, Encoding::Fallback, fallback);
}

DecodedText decode_utf8_or_fallback_charged(std::span<const std::byte> bytes, TextFallback fallback, Budget& budget) {
    const auto [valid, size] = utf8_check(bytes);
    const bool as_utf8 = valid || fallback == TextFallback::Utf8Strict;
    const uint64_t charged = as_utf8 ? size : decoded_text_size(bytes, Encoding::Fallback, fallback);
    budget.memory.add(charged);
    DecodedText d = decode_reserved(bytes, as_utf8 ? Encoding::Utf8 : Encoding::Fallback, as_utf8 ? TextFallback::Latin1 : fallback, charged);
    if (!as_utf8) d.replaced = true;
    return d;
}

bool reads_as_utf8(std::span<const std::byte> bytes) {
    return std::any_of(bytes.begin(), bytes.end(), [](std::byte b) { return b >= std::byte{0x80}; }) && utf8_check(bytes).first;
}

UndeclaredText decode_undeclared_charged(std::span<const std::byte> bytes, Encoding otherwise, TextFallback fallback, bool cut, Budget& budget) {
    if (reads_as_utf8(bytes)) return {decode_text_charged(bytes, Encoding::Utf8, TextFallback::Latin1, budget).utf8, Encoding::Utf8};
    // the beginning of a character at the end: a lead byte of n bytes with fewer than n behind and including it
    for (size_t n = 1; cut && n <= 3 && n < bytes.size(); ++n) {
        const std::byte lead = bytes[bytes.size() - n];
        if ((lead & std::byte{0xC0}) == std::byte{0x80}) continue;   // a byte inside a character
        const size_t whole = lead >= std::byte{0xF0} ? 4 : lead >= std::byte{0xE0} ? 3 : lead >= std::byte{0xC0} ? 2 : 1;
        if (whole > n && reads_as_utf8(bytes.first(bytes.size() - n)))
            return {decode_text_charged(bytes.first(bytes.size() - n), Encoding::Utf8, TextFallback::Latin1, budget).utf8, Encoding::Utf8};
        break;
    }
    return {decode_text_charged(bytes, otherwise, fallback, budget).utf8, otherwise};
}

const char* text_fallback_name(TextFallback fallback) noexcept {
    switch (fallback) {
        case TextFallback::Windows1252: return "Windows-1252";
        case TextFallback::Latin1: return "ISO 8859-1";
        case TextFallback::Utf8Strict: break;
    }
    return "UTF-8";
}

std::optional<Encoding> code_page_encoding(uint16_t code_page) noexcept {
    switch (code_page) {
        case 0:
        case 28591: return Encoding::Latin1;
        case 1252: return Encoding::Windows1252;
        case 65001: return Encoding::Utf8;
        default: return std::nullopt;
    }
}

std::vector<std::span<const std::byte>> split_values(std::span<const std::byte> bytes, Encoding encoding, size_t max_values) {
    std::vector<std::span<const std::byte>> values;
    auto add = [&](std::span<const std::byte> v) {
        if (values.size() >= max_values) throw Failure(AG4_LIMIT_EXCEEDED, "more than " + std::to_string(max_values) + " values");
        values.push_back(v);
    };
    const bool wide = encoding == Encoding::Utf16Bom || encoding == Encoding::Utf16Be;
    const size_t step = wide ? 2 : 1;
    auto terminator_at = [&](size_t at) { return wide ? (u8(bytes[at]) == 0 && u8(bytes[at + 1]) == 0) : u8(bytes[at]) == 0; };
    size_t end = bytes.size();
    if (!wide || end % 2 == 0)   // UTF-16 of an odd length ends with a byte that is no terminator
        while (end >= step && terminator_at(end - step)) end -= step;
    size_t start = 0;
    size_t i = 0;
    while (i + step <= end) {
        if (terminator_at(i)) {
            add(bytes.subspan(start, i - start));
            start = i + step;
        }
        i += step;
    }
    if (start < end) add(bytes.subspan(start, end - start));
    return values;
}

// The code points of a UTF-8 text (RFC 3629: no overlong form, no surrogate, nothing above U+10FFFF); Failure(ValueNotRepresentable) otherwise.
std::vector<char32_t> utf8_code_points(const std::string& s, const char* what) {
    std::vector<char32_t> out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned c = static_cast<unsigned char>(s[i]);
        unsigned n = 0;
        char32_t cp = 0;
        char32_t least = 0;
        if (c < 0x80) { cp = c; }
        else if (c >= 0xC2 && c <= 0xDF) { n = 1; cp = c & 0x1F; least = 0x80; }
        else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; least = 0x800; }
        else if (c >= 0xF0 && c <= 0xF4) { n = 3; cp = c & 0x07; least = 0x10000; }
        else throw Failure(AG4_VALUE_NOT_REPRESENTABLE, std::string("the ") + what + " is not valid UTF-8");
        if (n > s.size() - i - 1) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, std::string("the ") + what + " is not valid UTF-8");
        for (unsigned k = 1; k <= n; ++k) {
            const unsigned cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, std::string("the ") + what + " is not valid UTF-8");
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (cp < least || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            throw Failure(AG4_VALUE_NOT_REPRESENTABLE, std::string("the ") + what + " is not valid UTF-8");
        if (cp == 0) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, std::string("the ") + what + " contains a NUL character");
        out.push_back(cp);
        i += n + 1;
    }
    return out;
}

std::optional<uint8_t> encode_single_byte(char32_t cp, TextFallback fallback) noexcept {
    if (fallback == TextFallback::Utf8Strict) return std::nullopt;
    if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF)) return static_cast<uint8_t>(cp);
    if (fallback == TextFallback::Latin1) return cp >= 0x80 && cp <= 0x9F ? std::optional<uint8_t>(static_cast<uint8_t>(cp)) : std::nullopt;
    for (size_t i = 0; i < kCp1252High.size(); ++i)
        if (kCp1252High[i] == cp) return static_cast<uint8_t>(0x80 + i);
    return std::nullopt;
}

std::optional<std::vector<std::byte>> encode_mac_roman(const std::string& utf8) {
    std::vector<std::byte> out;
    for (const char32_t cp : utf8_code_points(utf8, "the text")) {
        if (cp < 0x80) {
            out.push_back(static_cast<std::byte>(cp));
            continue;
        }
        const auto at = std::find(kMacRomanHigh.begin(), kMacRomanHigh.end(), cp);
        if (at == kMacRomanHigh.end()) return std::nullopt;
        out.push_back(static_cast<std::byte>(0x80 + (at - kMacRomanHigh.begin())));
    }
    return out;
}

std::string encode_utf8(char32_t cp) {
    std::string s;
    append_utf8(s, cp);
    return s;
}

}  // namespace ag4
