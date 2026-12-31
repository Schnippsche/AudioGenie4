// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/riff_bwf.hpp"

#include "text/encoding.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace ag4 {
namespace {

// The bytes of a field that the chunk reaches: all of them, fewer for a field cut by the end, none behind it.
std::span<const std::byte> reach(std::span<const std::byte> p, size_t at, size_t length) {
    if (at >= p.size()) return {};
    return p.subspan(at, std::min(length, p.size() - at));
}

uint64_t le(std::span<const std::byte> p, size_t at, size_t n) {
    uint64_t v = 0;
    for (size_t k = n; k > 0; --k) v = (v << 8) | static_cast<uint64_t>(p[at + k - 1]);
    return v;
}

TagInstance start(TagType type, std::span<const std::byte> payload, uint64_t offset) {
    TagInstance t;
    t.type = type;
    t.position = TagPosition::Inside;
    t.range = {offset, payload.size()};
    return t;
}

// An ASCII field: the text up to the first NUL; no item for an empty text or a field the chunk does not reach.
void text_field(TagInstance& t, Budget& budget, const char* key, std::span<const std::byte> p, uint64_t offset, size_t at, size_t length) {
    const std::span<const std::byte> f = reach(p, at, length);
    size_t n = 0;
    while (n < f.size() && f[n] != std::byte{0}) ++n;
    if (n == 0) return;
    Item i;
    budget.memory.add(std::strlen(key));   // the key
    i.key = key;
    i.kind = ItemKind::Text;
    i.raw = {offset + at, f.size()};
    UndeclaredText text = decode_undeclared_charged(f.first(n), Encoding::Latin1, TextFallback::Latin1, n == f.size(), budget);
    i.encoding = text.encoding;
    i.texts.push_back(std::move(text.utf8));
    t.items.push_back(std::move(i));
}

// A little-endian number of `width` bytes; absent if the chunk does not reach all of them.  `sign_extend`: a signed 16-bit value.
void number_field(TagInstance& t, Budget& budget, const char* key, std::span<const std::byte> p, uint64_t offset, size_t at, size_t width, bool sign_extend) {
    if (p.size() < at || p.size() - at < width) return;
    Item i;
    budget.memory.add(std::strlen(key));   // the key
    i.key = key;
    i.kind = ItemKind::Number;
    i.raw = {offset + at, width};
    uint64_t v = le(p, at, width);
    if (sign_extend) v = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(static_cast<uint16_t>(v))));
    i.numbers.push_back(v);
    t.items.push_back(std::move(i));
}

}  // namespace

TagInstance read_bext(std::span<const std::byte> p, uint64_t offset, Budget& budget) {
    TagInstance t = start(TagType::RiffBext, p, offset);
    text_field(t, budget, "Description", p, offset, 0, 256);
    text_field(t, budget, "Originator", p, offset, 256, 32);
    text_field(t, budget, "OriginatorReference", p, offset, 288, 32);
    text_field(t, budget, "OriginationDate", p, offset, 320, 10);
    text_field(t, budget, "OriginationTime", p, offset, 330, 8);
    if (p.size() >= 346) {   // the two dwords together: a time reference of 64 bits
        Item i;
        budget.memory.add(13);   // the key
        i.key = "TimeReference";
        i.kind = ItemKind::Number;
        i.raw = {offset + 338, 8};
        i.numbers.push_back(le(p, 338, 8));
        t.items.push_back(std::move(i));
    }
    number_field(t, budget, "Version", p, offset, 346, 2, false);
    const uint64_t version = p.size() >= 348 ? le(p, 346, 2) : 0;
    if (version >= 1) {
        const std::span<const std::byte> umid = reach(p, 348, 64);
        if (!umid.empty()) {
            Item i;
            budget.memory.add(4);   // the key
            i.key = "UMID";
            i.kind = ItemKind::Binary;
            i.raw = {offset + 348, umid.size()};
            i.payload = i.raw;
            i.value_size = umid.size();
            t.items.push_back(std::move(i));
        }
    }
    if (version >= 2) {
        number_field(t, budget, "LoudnessValue", p, offset, 412, 2, true);
        number_field(t, budget, "LoudnessRange", p, offset, 414, 2, true);
        number_field(t, budget, "MaxTruePeakLevel", p, offset, 416, 2, true);
        number_field(t, budget, "MaxMomentaryLoudness", p, offset, 418, 2, true);
        number_field(t, budget, "MaxShortTermLoudness", p, offset, 420, 2, true);
    }
    text_field(t, budget, "CodingHistory", p, offset, 602, p.size() > 602 ? p.size() - 602 : 0);
    return t;
}

TagInstance read_cart(std::span<const std::byte> p, uint64_t offset, Budget& budget) {
    TagInstance t = start(TagType::RiffCart, p, offset);
    text_field(t, budget, "Version", p, offset, 0, 4);
    text_field(t, budget, "Title", p, offset, 4, 64);
    text_field(t, budget, "Artist", p, offset, 68, 64);
    text_field(t, budget, "CutID", p, offset, 132, 64);
    text_field(t, budget, "ClientID", p, offset, 196, 64);
    text_field(t, budget, "Category", p, offset, 260, 64);
    text_field(t, budget, "Classification", p, offset, 324, 64);
    text_field(t, budget, "OutCue", p, offset, 388, 64);
    text_field(t, budget, "StartDate", p, offset, 452, 10);
    text_field(t, budget, "StartTime", p, offset, 462, 8);
    text_field(t, budget, "EndDate", p, offset, 470, 10);
    text_field(t, budget, "EndTime", p, offset, 480, 8);
    text_field(t, budget, "ProducerAppID", p, offset, 488, 64);
    text_field(t, budget, "ProducerAppVersion", p, offset, 552, 64);
    text_field(t, budget, "UserDef", p, offset, 616, 64);
    number_field(t, budget, "LevelReference", p, offset, 680, 4, false);
    // PostTimer (684, 8 x (FOURCC + DWORD) = 64 bytes) and Reserved (748, 276 bytes) make no items
    text_field(t, budget, "URL", p, offset, 1024, 1024);
    text_field(t, budget, "TagText", p, offset, 2048, p.size() > 2048 ? p.size() - 2048 : 0);
    return t;
}

TagInstance read_disp(std::span<const std::byte> p, uint64_t offset, Budget& budget) {
    TagInstance t = start(TagType::RiffDisp, p, offset);
    Item i;
    budget.memory.add(4);   // the key
    i.key = "DISP";
    i.raw = {offset, p.size()};
    if (p.size() >= 4 && le(p, 0, 4) == 1) {   // CF_TEXT
        i.kind = ItemKind::Text;
        size_t n = 0;
        while (4 + n < p.size() && p[4 + n] != std::byte{0}) ++n;
        UndeclaredText text = decode_undeclared_charged(p.subspan(4, n), Encoding::Latin1, TextFallback::Latin1, false, budget);
        i.encoding = text.encoding;
        i.texts.push_back(std::move(text.utf8));
    } else {
        i.kind = ItemKind::Opaque;
        size_t data_at = 0;
        if (p.size() >= 4) {
            i.numbers.push_back(le(p, 0, 4));
            data_at = 4;
        }
        i.payload = ByteRange{offset + data_at, p.size() - data_at};
        i.value_size = p.size() - data_at;
    }
    t.items.push_back(std::move(i));
    return t;
}

}  // namespace ag4
