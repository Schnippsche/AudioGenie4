// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/mp4_data_atom.hpp"

#include "abi/guard.hpp"
#include "formats/mp4_box.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace ag4::mp4w {

void put_be(Bytes& b, uint64_t v, int n) {
    const size_t at = b.size();   // grown once: gcc 15 warns about the growth byte by byte
    b.resize(at + static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) b[at + static_cast<size_t>(i)] = static_cast<std::byte>((v >> (8 * (n - 1 - i))) & 0xFF);
}

uint64_t be(std::span<const std::byte> b, size_t at, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) v = v << 8 | std::to_integer<uint64_t>(b[at + static_cast<size_t>(i)]);
    return v;
}

Bytes text_bytes(std::string_view s) {
    Bytes b;
    b.reserve(s.size());
    for (const char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

Bytes box_bytes(uint32_t type, std::span<const std::byte> payload, uint64_t header) {
    Bytes b;
    b.reserve(static_cast<size_t>(header) + payload.size());
    if (header == 16) {
        put_be(b, 1, 4);
        put_be(b, type, 4);
        put_be(b, 16 + payload.size(), 8);
    } else {
        if (payload.size() > 0xFFFFFFFFull - 8) throw Failure(AG4_LIMIT_EXCEEDED, "the box " + mp4_type_name(type) + " does not fit the 32 bits of its size");
        put_be(b, 8 + payload.size(), 4);
        put_be(b, type, 4);
    }
    put(b, payload);
    return b;
}

void not_representable(const std::string& key, std::string_view value, const std::string& why) {
    throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the item " + key + " cannot hold \"" + std::string(value) + "\": " + why);
}

// The integer types of the well-known types (docs/formats/mp4-sources.md 6.4), as the reader takes them.
std::optional<IntType> int_type(uint32_t type) {
    switch (type) {
        case 21: return IntType{true, 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4 | 1u << 8};
        case 22: return IntType{false, 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4};
        case 65: return IntType{true, 1u << 1};
        case 66: return IntType{true, 1u << 2};
        case 67: return IntType{true, 1u << 4};
        case 74: return IntType{true, 1u << 8};
        case 75: return IntType{false, 1u << 1};
        case 76: return IntType{false, 1u << 2};
        case 77: return IntType{false, 1u << 4};
        case 78: return IntType{false, 1u << 8};
        default: return std::nullopt;
    }
}

bool width_fits(uint32_t type, size_t width) {
    const std::optional<IntType> t = int_type(type);
    return t && width <= 8 && (t->widths >> width & 1u) != 0;
}

bool all_digits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

Bytes integer(const std::string& key, std::string_view text, bool is_signed, size_t width) {
    const bool negative = is_signed && text.starts_with('-');
    const std::string_view digits = negative ? text.substr(1) : text;
    if (!all_digits(digits)) not_representable(key, text, "it is a whole number");
    const uint64_t all = width == 8 ? UINT64_MAX : (uint64_t{1} << (8 * width)) - 1;
    const uint64_t limit = !is_signed ? all : negative ? all / 2 + 1 : all / 2;
    uint64_t v = 0;
    for (const char c : digits) {
        const uint64_t d = static_cast<uint64_t>(c - '0');
        if (v > (limit - d) / 10 || d > limit) not_representable(key, text, "it has " + std::to_string(width) + (width == 1 ? " byte" : " bytes"));
        v = v * 10 + d;
    }
    Bytes b;
    put_be(b, negative ? uint64_t{0} - v : v, static_cast<int>(width));
    return b;
}

namespace {

// Streams with the classic locale: strtod and printf follow the locale of the program, and the floating-point from_chars is missing in older libraries.
bool parse_real(const std::string& text, bool single, double& value) {
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    if (single) {
        float f = 0;
        in >> f;
        value = f;
    } else {
        in >> value;
    }
    return !in.fail() && std::isfinite(value);
}

struct Decimal {   // digits * 10^exponent, without zeros at either end
    bool negative = false;
    std::string digits;
    long exponent = 0;
    bool operator==(const Decimal&) const = default;
};

// -?digits[.digits][e[+-]digits]
std::optional<Decimal> decimal(std::string_view s) {
    Decimal d;
    if (s.starts_with('-')) d.negative = true, s.remove_prefix(1);
    const auto digits = [&] {
        size_t n = 0;
        while (n < s.size() && s[n] >= '0' && s[n] <= '9') ++n;
        const std::string_view found = s.substr(0, n);
        s.remove_prefix(n);
        return found;
    };
    const std::string_view whole = digits();
    if (whole.empty()) return std::nullopt;
    d.digits = whole;
    if (s.starts_with('.')) {
        s.remove_prefix(1);
        const std::string_view fraction = digits();
        if (fraction.empty()) return std::nullopt;
        d.digits += fraction;
        d.exponent = -static_cast<long>(fraction.size());
    }
    if (s.starts_with('e') || s.starts_with('E')) {
        s.remove_prefix(1);
        const bool minus = s.starts_with('-');
        if (minus || s.starts_with('+')) s.remove_prefix(1);
        const std::string_view exponent = digits();
        if (exponent.empty() || exponent.size() > 6) return std::nullopt;
        long e = 0;
        for (const char c : exponent) e = e * 10 + (c - '0');
        d.exponent += minus ? -e : e;
    }
    if (!s.empty()) return std::nullopt;
    d.digits.erase(0, std::min(d.digits.find_first_not_of('0'), d.digits.size()));
    while (!d.digits.empty() && d.digits.back() == '0') d.digits.pop_back(), ++d.exponent;
    if (d.digits.empty()) d.exponent = 0;
    return d;
}

}  // namespace

std::string real_text(double value, bool single) {
    std::string text;
    for (int precision = 1; precision <= (single ? 9 : 17); ++precision) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(precision) << value;
        text = out.str();
        double again = 0;
        if (parse_real(text, single, again) && again == value) break;
    }
    return text;
}

Bytes real(const std::string& key, std::string_view text, size_t width) {
    const std::optional<Decimal> wanted = decimal(text);
    double value = 0;
    if (!wanted || !parse_real(std::string(text), width == 4, value)) not_representable(key, text, "it is a decimal number of " + std::to_string(width) + " bytes");
    if (decimal(real_text(value, width == 4)) != wanted)
        not_representable(key, text, "a number of " + std::to_string(width) + " bytes would read back as " + real_text(value, width == 4));
    Bytes b;
    if (width == 4) put_be(b, std::bit_cast<uint32_t>(static_cast<float>(value)), 4);
    else put_be(b, std::bit_cast<uint64_t>(value), 8);
    return b;
}

std::vector<RawBox> raw_boxes(std::span<const std::byte> d, size_t at, size_t end) {
    std::vector<RawBox> out;
    while (end - at >= 8) {
        uint64_t size = be(d, at, 4);
        size_t header = 8;
        if (size == 1) {
            if (end - at < 16) break;
            size = be(d, at + 8, 8);
            header = 16;
        }
        if (size < header || size > end - at) break;
        out.push_back(RawBox{static_cast<uint32_t>(be(d, at + 4, 4)), at, header, at + static_cast<size_t>(size)});
        at += static_cast<size_t>(size);
    }
    return out;
}

std::optional<uint32_t> type_of_key(std::string_view key) {
    uint32_t type = 0;
    if (key.size() == 10 && key.starts_with("0x")) {
        for (const char c : key.substr(2)) {
            const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (digit < 0) return std::nullopt;
            type = type << 4 | static_cast<uint32_t>(digit);
        }
    } else {
        int count = 0;
        for (size_t i = 0; i < key.size(); ++i, ++count) {
            unsigned c = static_cast<unsigned char>(key[i]);
            if (c == 0xC2 && i + 1 < key.size() && static_cast<unsigned char>(key[i + 1]) == 0xA9) {
                c = 0xA9;
                ++i;
            } else if (c < 0x20 || c > 0x7E) {
                return std::nullopt;
            }
            type = type << 8 | c;
        }
        if (count != 4) return std::nullopt;
    }
    return type;
}

}  // namespace ag4::mp4w
