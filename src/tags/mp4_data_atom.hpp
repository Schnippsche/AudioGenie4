// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What the writers of MP4 metadata share (mp4_ilst_write.*, mp4_mdta_write.*, mp4_udta_write.*): the bytes of boxes, the four characters of a key, and the
// integers of `data` atoms by the well-known types of docs/formats/mp4-sources.md 6.4.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ag4::mp4w {

using Bytes = std::vector<std::byte>;

void put_be(Bytes& b, uint64_t v, int n);
inline void put(Bytes& b, std::span<const std::byte> more) { b.insert(b.end(), more.begin(), more.end()); }
uint64_t be(std::span<const std::byte> b, size_t at, int n);
Bytes text_bytes(std::string_view s);
// `header`: 8, or 16 for the form with a 64-bit size, which a box keeps.
Bytes box_bytes(uint32_t type, std::span<const std::byte> payload, uint64_t header = 8);

struct RawBox {
    uint32_t type = 0;
    size_t at = 0, header = 8, end = 0;
};
// The boxes of [at, end); the bytes behind the last whole one begin at the end of the last entry.
std::vector<RawBox> raw_boxes(std::span<const std::byte> d, size_t at, size_t end);

// Four characters from 0x20 to 0x7E or the (c) sign (the byte 0xA9), or "0x" and eight hexadecimal digits.
std::optional<uint32_t> type_of_key(std::string_view key);

[[noreturn]] void not_representable(const std::string& key, std::string_view value, const std::string& why);

struct IntType {
    bool is_signed = false;
    unsigned widths = 0;   // bit n: n bytes are allowed
};
std::optional<IntType> int_type(uint32_t type);
bool width_fits(uint32_t type, size_t width);
bool all_digits(std::string_view s);
// The bytes of a whole number; Failure(ValueNotRepresentable) for a text that is none or does not fit.
Bytes integer(const std::string& key, std::string_view text, bool is_signed, size_t width);

// The shortest decimal text that gives the same float (`single`) or double again.  Always with a point, whatever the locale of the program.
std::string real_text(double value, bool single);
// The bytes of a float of 4 or 8 bytes; Failure(ValueNotRepresentable) for a text that is no decimal number, or not the one that reads back.
Bytes real(const std::string& key, std::string_view text, size_t width);

}  // namespace ag4::mp4w
