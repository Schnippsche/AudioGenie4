// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/id3v1.hpp"

#include "abi/guard.hpp"
#include "tags/genres.hpp"
#include "text/encoding.hpp"

#include <cstring>
#include <string>

namespace ag4 {
namespace {

constexpr size_t kTag = 128;
constexpr size_t kEnhanced = 227;

bool starts_with(std::span<const std::byte> b, const char* s) {
    const size_t n = std::strlen(s);
    return b.size() >= n && std::memcmp(b.data(), s, n) == 0;
}

// The text of a field: up to the first NUL, trailing blanks removed.
std::span<const std::byte> field_bytes(std::span<const std::byte> f) {
    size_t n = 0;
    while (n < f.size() && f[n] != std::byte{0}) ++n;
    while (n > 0 && f[n - 1] == std::byte{' '}) --n;
    return f.first(n);
}

bool full(std::span<const std::byte> f) {
    for (std::byte b : f)
        if (b == std::byte{0}) return false;
    return true;
}

// The text of a field, charged to budget.memory with its UTF-8 size before it is allocated.
std::string decode(std::span<const std::byte> f, TextFallback fallback, Budget& budget) {
    const std::span<const std::byte> text = field_bytes(f);
    return decode_undeclared_charged(text, Encoding::Fallback, fallback, text.size() == f.size(), budget).utf8;
}

// The decimal text of a number (SPEED, TRACK), charged.
std::string number_text(unsigned n, Budget& budget) {
    std::string s = std::to_string(n);
    budget.memory.add(s.size());
    return s;
}

// `value` is charged already (decode, number_text); the key is charged here.
void add(TagInstance& t, Budget& budget, const char* key, ItemKind kind, uint64_t offset, size_t length, std::string value) {
    if (value.empty()) return;
    Item i;
    budget.memory.add(std::strlen(key));
    i.key = key;
    i.kind = kind;
    i.raw = {offset, length};
    i.encoding = Encoding::Fallback;
    i.texts.push_back(std::move(value));
    t.items.push_back(std::move(i));
}

}  // namespace

TagInstance read_id3v1(std::span<const std::byte> bytes, uint64_t offset, TextFallback fallback, Budget& budget) {
    const bool enhanced = bytes.size() == kTag + kEnhanced;
    if ((bytes.size() != kTag && !enhanced) || (enhanced && !starts_with(bytes, "TAG+")))
        throw Failure(AG4_INVALID_STRUCTURE, "not an ID3v1 tag (the bytes have the wrong length or no TAG+)");
    const std::span<const std::byte> plus = enhanced ? bytes.first(kEnhanced) : std::span<const std::byte>{};
    const std::span<const std::byte> v1 = bytes.last(kTag);
    if (!starts_with(v1, "TAG")) throw Failure(AG4_INVALID_STRUCTURE, "not an ID3v1 tag (no TAG)");
    const uint64_t v1_offset = offset + (enhanced ? kEnhanced : 0);

    TagInstance t;
    t.type = TagType::Id3v1;
    t.position = TagPosition::End;
    t.range = {offset, bytes.size()};
    t.version_major = 1;

    if (enhanced) {   // the enhanced fields come first in the file
        add(t, budget, "TAG+ TITLE", ItemKind::Text, offset + 4, 60, decode(plus.subspan(4, 60), fallback, budget));
        add(t, budget, "TAG+ ARTIST", ItemKind::Text, offset + 64, 60, decode(plus.subspan(64, 60), fallback, budget));
        add(t, budget, "TAG+ ALBUM", ItemKind::Text, offset + 124, 60, decode(plus.subspan(124, 60), fallback, budget));
        const unsigned speed = static_cast<unsigned>(plus[184]);
        if (speed != 0) add(t, budget, "SPEED", ItemKind::Number, offset + 184, 1, number_text(speed, budget));
        add(t, budget, "TAG+ GENRE", ItemKind::Text, offset + 185, 30, decode(plus.subspan(185, 30), fallback, budget));
        add(t, budget, "START TIME", ItemKind::Text, offset + 215, 6, decode(plus.subspan(215, 6), fallback, budget));
        add(t, budget, "END TIME", ItemKind::Text, offset + 221, 6, decode(plus.subspan(221, 6), fallback, budget));
    }

    // a full v1 field continues in the enhanced field of the same name
    auto with_continuation = [&](size_t at, size_t plus_at) {
        std::string s = decode(v1.subspan(at, 30), fallback, budget);
        if (enhanced && full(v1.subspan(at, 30))) s += decode(plus.subspan(plus_at, 60), fallback, budget);
        return s;
    };
    add(t, budget, "TITLE", ItemKind::Text, v1_offset + 3, 30, with_continuation(3, 4));
    add(t, budget, "ARTIST", ItemKind::Text, v1_offset + 33, 30, with_continuation(33, 64));
    add(t, budget, "ALBUM", ItemKind::Text, v1_offset + 63, 30, with_continuation(63, 124));
    add(t, budget, "YEAR", ItemKind::Text, v1_offset + 93, 4, decode(v1.subspan(93, 4), fallback, budget));

    // v1.1: byte 28 of the comment is $00 and byte 29 is not: byte 29 is the track number
    const bool v11 = v1[125] == std::byte{0} && v1[126] != std::byte{0};
    t.version_minor = v11 ? 1 : 0;
    add(t, budget, "COMMENT", ItemKind::Comment, v1_offset + 97, v11 ? 28 : 30, decode(v1.subspan(97, v11 ? 28 : 30), fallback, budget));
    if (v11) add(t, budget, "TRACK", ItemKind::Number, v1_offset + 126, 1, number_text(static_cast<unsigned>(v1[126]), budget));

    const unsigned genre = static_cast<unsigned>(v1[127]);
    if (genre != 255) {
        Item g;
        budget.memory.add(5);
        g.key = "GENRE";
        g.kind = ItemKind::Number;
        g.raw = {v1_offset + 127, 1};
        if (const std::string_view name = genre_name(genre); !name.empty()) {
            budget.memory.add(name.size());
            g.texts.emplace_back(name);
        }
        t.items.push_back(std::move(g));
    }
    return t;
}

}  // namespace ag4
