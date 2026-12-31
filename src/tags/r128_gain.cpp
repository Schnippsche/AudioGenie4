// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/r128_gain.hpp"

#include "abi/guard.hpp"
#include "text/nocase.hpp"

#include <ag4/ag4.h>

#include <cstdint>

namespace ag4 {
namespace {

constexpr int64_t kReference = int64_t{5} * 256;   // -18 LUFS against -23 LUFS, in 1/256 dB
constexpr int64_t kMicro = 1000000;

bool is_digit(char c) { return c >= '0' && c <= '9'; }
int64_t nearest(int64_t n, int64_t d) { return n >= 0 ? (n + d / 2) / d : -((-n + d / 2) / d); }

bool take_sign(std::string_view& s) {   // whether it is negative
    if (s.empty() || (s[0] != '-' && s[0] != '+')) return false;
    const bool negative = s[0] == '-';
    s.remove_prefix(1);
    return negative;
}

// The gain in 1/1000000 dB; further decimals are cut off.
std::optional<int64_t> micro_db(std::string_view s) {
    const bool negative = take_sign(s);
    int64_t v = 0;
    size_t whole = 0;
    for (; !s.empty() && is_digit(s[0]); s.remove_prefix(1), ++whole) {
        if (v > 9999) return std::nullopt;
        v = v * 10 + (s[0] - '0');
    }
    if (whole == 0) return std::nullopt;
    v *= kMicro;
    if (!s.empty() && s[0] == '.') {
        s.remove_prefix(1);
        if (s.empty() || !is_digit(s[0])) return std::nullopt;
        for (int64_t place = kMicro / 10; !s.empty() && is_digit(s[0]); s.remove_prefix(1), place /= 10) v += (s[0] - '0') * place;
    }
    while (!s.empty() && s[0] == ' ') s.remove_prefix(1);
    if (!s.empty() && !equal_nocase(s, "dB")) return std::nullopt;
    return negative ? -v : v;
}

}  // namespace

std::optional<std::string> replaygain_of_r128(std::string_view value) {
    const bool negative = take_sign(value);
    if (value.empty()) return std::nullopt;
    int64_t v = 0;
    for (const char c : value) {
        if (!is_digit(c)) return std::nullopt;
        v = v * 10 + (c - '0');
        if (v > 32768) return std::nullopt;
    }
    if (negative) v = -v;
    if (v > 32767) return std::nullopt;
    const int64_t hundredths = nearest((v + kReference) * 100, 256);
    const int64_t size = hundredths < 0 ? -hundredths : hundredths;
    const std::string part = std::to_string(size % 100);
    return (hundredths < 0 ? "-" : "") + std::to_string(size / 100) + (part.size() < 2 ? ".0" : ".") + part + " dB";
}

std::string r128_of_replaygain(std::string_view gain) {
    const std::optional<int64_t> v = micro_db(gain);
    if (!v) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "\"" + std::string(gain) + "\" is no gain: it is a number of dB, as \"-6.50 dB\"");
    const int64_t r = nearest(*v * 256, kMicro) - kReference;
    if (r < -32768 || r > 32767) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the gain \"" + std::string(gain) + "\" does not fit the 16 bits of the gain of an Opus stream");
    return std::to_string(r);
}

}  // namespace ag4
