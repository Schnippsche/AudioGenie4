// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/lyrics3.hpp"

#include "abi/guard.hpp"
#include "text/encoding.hpp"

#include <cstring>
#include <string_view>

namespace ag4 {
namespace {

constexpr size_t kBegin = 11;   // "LYRICSBEGIN"

bool is(std::span<const std::byte> b, size_t at, std::string_view s) {
    return at + s.size() <= b.size() && std::memcmp(b.data() + at, s.data(), s.size()) == 0;
}

std::string_view text_of(std::span<const std::byte> b) {
    return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
}

ItemKind kind_of(std::string_view id) {
    if (id == "LYR") return ItemKind::Lyrics;
    if (id == "IND" || id == "INF" || id == "AUT" || id == "EAL" || id == "EAR" || id == "ETT" || id == "IMG") return ItemKind::Text;
    return ItemKind::Opaque;
}

}  // namespace

TagInstance read_lyrics3(std::span<const std::byte> bytes, uint64_t offset, bool v2, TextFallback fallback, Budget& budget) {
    const std::string_view end_marker = v2 ? "LYRICS200" : "LYRICSEND";
    const size_t trailer = v2 ? 15 : 9;
    if (bytes.size() < kBegin + trailer || !is(bytes, 0, "LYRICSBEGIN") || !is(bytes, bytes.size() - 9, end_marker))
        throw Failure(AG4_INVALID_STRUCTURE, "not a Lyrics3 tag");

    TagInstance t;
    t.type = v2 ? TagType::Lyrics3v2 : TagType::Lyrics3v1;
    t.position = TagPosition::End;
    t.range = {offset, bytes.size()};
    t.version_major = v2 ? 2 : 1;
    const std::span<const std::byte> body = bytes.subspan(kBegin, bytes.size() - kBegin - trailer);

    if (!v2) {
        Item i;
        budget.memory.add(3);
        i.key = "LYR";
        i.kind = ItemKind::Lyrics;
        i.raw = {offset + kBegin, body.size()};
        UndeclaredText text = decode_undeclared_charged(body, Encoding::Fallback, fallback, false, budget);
        i.encoding = text.encoding;
        i.texts.push_back(std::move(text.utf8));
        t.items.push_back(std::move(i));
        return t;
    }

    size_t p = 0;
    while (p < body.size()) {
        if (body.size() - p < 8) {   // not even an ID and a length
            t.damaged = true;
            break;
        }
        const std::string_view id = text_of(body.subspan(p, 3));
        bool valid = true;
        for (char c : id) valid = valid && c >= 'A' && c <= 'Z';
        size_t length = 0;
        for (char c : text_of(body.subspan(p + 3, 5))) {
            valid = valid && c >= '0' && c <= '9';
            length = length * 10 + static_cast<size_t>(c - '0');
        }
        if (!valid || length > body.size() - p - 8) {
            t.damaged = true;
            break;
        }
        const std::span<const std::byte> data = body.subspan(p + 8, length);
        Item i;
        budget.memory.add(id.size());
        i.key = std::string(id);
        i.kind = kind_of(id);
        i.raw = {offset + kBegin + p, 8 + length};
        i.encoding = Encoding::Fallback;
        if (i.kind != ItemKind::Opaque) {
            UndeclaredText text = decode_undeclared_charged(data, Encoding::Fallback, fallback, false, budget);
            i.encoding = text.encoding;
            i.texts.push_back(std::move(text.utf8));
        }
        t.items.push_back(std::move(i));
        p += 8 + length;
    }
    return t;
}

}  // namespace ag4
