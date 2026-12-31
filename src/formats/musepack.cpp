// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/musepack.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "formats/tta.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ag4 {
namespace {

constexpr std::array<uint32_t, 4> kRates = {44100, 48000, 37800, 32000};
constexpr uint32_t kSynthesisDelay = 481;       // samples of the filter bank, in a stream that is not gapless
constexpr uint32_t kMaxWalk = uint32_t{1} << 24;

unsigned u8(std::byte b) { return static_cast<unsigned>(b); }
uint16_t le16(std::span<const std::byte> b, size_t at) { return static_cast<uint16_t>(u8(b[at]) | u8(b[at + 1]) << 8); }
uint32_t le32(std::span<const std::byte> b, size_t at) { return uint32_t{le16(b, at)} | uint32_t{le16(b, at + 2)} << 16; }
uint32_t be32(std::span<const std::byte> b, size_t at) { return u8(b[at]) << 24 | u8(b[at + 1]) << 16 | u8(b[at + 2]) << 8 | u8(b[at + 3]); }

std::string digits(uint64_t v, size_t width) {
    std::string s = std::to_string(v);
    return s.size() < width ? std::string(width - s.size(), '0') + s : s;
}

// numerator / denominator hundredths of a dB, to the nearest, half away from zero; no printf: its decimal point follows the locale.
std::string decibels(int64_t numerator, int64_t denominator) {
    const int64_t size = (2 * (numerator < 0 ? -numerator : numerator) + denominator) / (2 * denominator);
    return (numerator < 0 && size != 0 ? "-" : "") + std::to_string(size / 100) + "." + digits(static_cast<uint64_t>(size % 100), 2) + " dB";
}

std::string millionths(uint64_t v) { return std::to_string(v / 1000000) + "." + digits(v % 1000000, 6); }

}  // namespace

std::string sv8_gain_text(uint16_t value) { return decibels(int64_t{6482} * 256 - int64_t{100} * value, 256); }
std::string sv8_peak_text(uint16_t value) { return millionths(static_cast<uint64_t>(std::llround(std::pow(10.0, value / 5120.0) / 32768.0 * 1e6))); }   // at most 1.9e14
std::string sv7_gain_text(int16_t value) { return decibels(value, 1); }
std::string sv7_peak_text(uint16_t value) { return millionths((uint64_t{value} * 1000000 + 16384) / 32768); }

uint64_t Sv7Header::samples() const noexcept {
    if (frames == 0) return 0;
    const uint64_t all = uint64_t{frames} * kMpcFrameSamples;
    if (!gapless) return all - kSynthesisDelay;
    return last_samples == 0 || last_samples > kMpcFrameSamples ? all : all - (kMpcFrameSamples - last_samples);
}

Sv7Header parse_sv7_header(std::span<const std::byte> data) {
    if (data.size() < 4 || std::memcmp(data.data(), "MP+", 3) != 0) throw Failure(AG4_UNSUPPORTED_FORMAT, "no Musepack header behind the tags at the start", 0, "header");
    const unsigned version = u8(data[3]) & 0x0Fu;   // the high bits: 1 for a sound with noise substitution
    if (version != 7)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "a Musepack file of stream version " + std::to_string(version) + " with the signature \"MP+\": only 7 is read, and 8 with \"MPCK\"", 0, "header");
    if (data.size() < kSv7HeaderSize)
        throw Failure(AG4_TRUNCATED, "the header of a Musepack file has 28 bytes, the file only " + std::to_string(data.size()), 0, "header");
    Sv7Header h;
    h.frames = le32(data, 4);
    const uint32_t flags = le32(data, 8), last = le32(data, 20);
    h.rate = kRates[flags >> 16 & 3u];
    h.profile = static_cast<uint8_t>(flags >> 20 & 15u);
    h.gain = {le16(data, 14), le16(data, 12), le16(data, 18), le16(data, 16)};
    h.gapless = (last >> 31) != 0;
    h.last_samples = static_cast<uint16_t>(last >> 20 & 0x7FFu);
    return h;
}

bool sv7_frames_end_at(const ByteSource& src, uint64_t start, uint32_t frames, uint64_t end) {
    if (frames > kMaxWalk || end <= start || end - start < kSv7HeaderSize || end - start > UINT64_MAX / 16) return false;
    const uint64_t limit = (end - start) * 8;
    constexpr size_t kWindow = size_t{64} * 1024;
    Chunk window;
    uint64_t bit = 6 * 32 + 8;   // the first frame, behind the encoder version
    for (uint32_t n = 0; n < frames; ++n) {
        if (limit - bit < 20) return false;
        const uint64_t at = start + bit / 32 * 4;
        std::array<std::byte, 8> two{};
        const size_t want = static_cast<size_t>(std::min<uint64_t>(8, end - at));
        if (at < window.offset || window.data.size() < want || at - window.offset > window.data.size() - want) {
            window = read_chunk(src, at, kWindow);
            if (window.data.size() < want) return false;   // the source gives fewer bytes than its size
        }
        std::memcpy(two.data(), window.data.data() + static_cast<size_t>(at - window.offset), want);
        const uint64_t words = uint64_t{le32(two, 0)} << 32 | le32(two, 4);
        const uint64_t length = words >> (64 - 20 - bit % 32) & 0xFFFFFu;
        bit += 20;
        if (limit - bit < length) return false;
        bit += length;
    }
    // the stream is filled up to a word; behind the last frame stand 11 bits that repeat its length
    const auto words_of = [](uint64_t bits) { return (bits + 31) / 32 * 32; };
    return words_of(bit) == limit || words_of(bit + 11) == limit;
}

std::optional<std::pair<uint64_t, size_t>> sv8_number(std::span<const std::byte> data) noexcept {
    uint64_t v = 0;
    for (size_t i = 0; i < std::min<size_t>(9, data.size()); ++i) {
        v = v << 7 | (u8(data[i]) & 0x7Fu);
        if ((u8(data[i]) & 0x80u) == 0) return std::pair<uint64_t, size_t>{v, i + 1};
    }
    return std::nullopt;
}

Sv8Step read_sv8_packet(const ByteSource& src, uint64_t at, Sv8Packet& out) {
    constexpr size_t kLongest = 11;   // the key and a size of 9 bytes
    if (at >= src.size()) return Sv8Step::Cut;
    const Chunk c = read_chunk(src, at, kLongest);
    const std::span<const std::byte> d(c.data);
    for (size_t i = 0; i < std::min<size_t>(2, d.size()); ++i)
        if (u8(d[i]) < 'A' || u8(d[i]) > 'Z') return Sv8Step::Bad;
    const auto size = d.size() > 2 ? sv8_number(d.subspan(2)) : std::nullopt;
    if (!size) return d.size() < kLongest ? Sv8Step::Cut : Sv8Step::Bad;
    if (size->first < 2 + size->second) return Sv8Step::Bad;
    out.key = {static_cast<char>(d[0]), static_cast<char>(d[1])};
    out.at = at;
    out.payload = at + 2 + size->second;
    if (!checked_add(at, size->first, out.end) || out.end > src.size()) return Sv8Step::Cut;
    return Sv8Step::Packet;
}

Sv8Header parse_sv8_header(std::span<const std::byte> payload) {
    const auto shorter = [] { return Failure(AG4_INVALID_STRUCTURE, "the stream header (SH) of the Musepack file is too short", 0, "SH"); };
    if (payload.size() < 5) throw shorter();
    if (payload[4] != std::byte{8})
        throw Failure(AG4_UNSUPPORTED_FORMAT, "a Musepack file of stream version " + std::to_string(u8(payload[4])) + ": only 7 and 8 are read", 0, "SH");
    std::span<const std::byte> rest = payload.subspan(5);
    const auto samples = sv8_number(rest);
    if (!samples) throw shorter();
    rest = rest.subspan(samples->second);
    const auto silence = sv8_number(rest);
    if (!silence || rest.size() - silence->second < 2) throw shorter();
    rest = rest.subspan(silence->second);
    Sv8Header h;
    h.crc_ok = be32(payload, 0) == crc32_of(payload.subspan(4));
    h.samples = samples->first;
    h.silence = silence->first;
    h.rate_code = static_cast<uint8_t>(u8(rest[0]) >> 5);
    h.rate = h.rate_code < kRates.size() ? kRates[h.rate_code] : 0;
    h.channels = static_cast<uint8_t>((u8(rest[1]) >> 4) + 1);
    return h;
}

}  // namespace ag4
