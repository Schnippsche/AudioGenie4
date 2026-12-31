// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/mp4_chapters.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

unsigned u8(std::byte b) { return static_cast<unsigned>(b); }

uint64_t be_n(const std::byte* p, size_t n) {
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v = (v << 8) | u8(p[i]);
    return v;
}

// ticks of `timescale` per second -> ms, rounded down; nullopt if it does not fit 64 bits.
std::optional<uint64_t> ticks_to_ms(uint64_t ticks, uint32_t timescale) {
    uint64_t whole = 0;
    if (!checked_mul<uint64_t>(ticks / timescale, 1000, whole)) return std::nullopt;
    uint64_t sum = 0;
    if (!checked_add<uint64_t>(whole, (ticks % timescale) * 1000 / timescale, sum)) return std::nullopt;
    return sum;
}

void charge(Budget& budget, const Limits& limits, size_t items) {
    budget.chapter_nodes.add(1);
    require_within(items + 1, limits.max_items_per_tag, "the number of items of the tag");
}

// The ends: each chapter ends where the next one starts (an end before the start is raised to the start and reported), the last at `last_end`.
void set_ends(TagInstance& tag, uint64_t last_end, const char* path, Diagnostics& diagnostics) {
    for (size_t k = 0; k < tag.items.size(); ++k) {
        Item& c = tag.items[k];
        uint64_t end = k + 1 < tag.items.size() ? tag.items[k + 1].numbers[0] : last_end;
        if (end < c.numbers[0]) {
            if (k + 1 < tag.items.size())
                diagnostics.add(Severity::Warning, c.raw.offset, path, "the chapter starts are not ascending: the chapter ends where it starts");
            end = c.numbers[0];
        }
        c.numbers[1] = end;
    }
}

}  // namespace

TagInstance read_chpl(const ByteSource& src, const Mp4Box& chpl, uint64_t movie_duration_ms, const Limits& limits, Budget& budget,
                      Diagnostics& diagnostics) {
    constexpr const char* kPath = "chpl";
    TagInstance tag;
    tag.type = TagType::Mp4Chapters;
    tag.position = TagPosition::Inside;
    tag.range = chpl.range;
    const auto damaged = [&](uint64_t at, const std::string& text) {
        tag.damaged = true;
        diagnostics.add(Severity::Warning, at, kPath, text);
    };

    // Version, flags, 4 reserved bytes, the count and 255 entries of at most 9 + 255 bytes fit 68 KiB; more is not part of the structure.
    const uint64_t read_length = std::min<uint64_t>(chpl.payload.length, 70000);
    const Chunk c = read_chunk(src, chpl.payload.offset, static_cast<size_t>(read_length));
    const std::vector<std::byte>& d = c.data;
    if (d.size() < 5) {
        damaged(chpl.range.offset, "the chpl box is shorter than its version, flags and count");
        return tag;
    }
    // Decision 13: the four reserved bytes belong to the versions other than 0.  Decision 9 (owner, 2026-10-15): when the chapters do not fill
    // the box exactly in that layout but do in the other one (version 0 with the reserved bytes, as mutagen reads them; version 1 without), the
    // other one is read.
    const auto fills_box = [&](bool reserved) {
        if (d.size() != chpl.payload.length) return false;
        size_t q = reserved ? 8 : 4;
        if (d.size() < q + 1) return false;
        const unsigned n = u8(d[q]);
        ++q;
        for (unsigned k = 0; k < n; ++k) {
            if (d.size() - q < 9 || u8(d[q + 8]) > d.size() - q - 9) return false;
            q += 9 + u8(d[q + 8]);
        }
        return q == d.size();
    };
    bool reserved = u8(d[0]) != 0;
    if (!fills_box(reserved) && fills_box(!reserved)) {
        reserved = !reserved;
        diagnostics.add(Severity::Info, chpl.range.offset, kPath,
                        std::string("the chapters fill the chpl box of version ") + std::to_string(u8(d[0])) + (reserved ? " only with" : " only without") +
                            " the four reserved bytes: read so");
    }
    size_t p = 4;
    if (reserved) {
        p += 4;
        if (d.size() < p + 1) {
            damaged(chpl.range.offset, "the chpl box is shorter than its version, flags, reserved bytes and count");
            return tag;
        }
    }
    const unsigned count = u8(d[p]);
    ++p;
    for (unsigned k = 0; k < count; ++k) {
        if (d.size() - p < 9) {
            damaged(chpl.payload.offset + p, "the chpl box holds " + std::to_string(k) + " of the " + std::to_string(count) + " chapters it announces");
            break;
        }
        const uint64_t start = be_n(d.data() + p, 8);
        const size_t length = u8(d[p + 8]);
        if (length > d.size() - p - 9) {
            damaged(chpl.payload.offset + p, "a chapter title runs past the end of the chpl box");
            break;
        }
        charge(budget, limits, tag.items.size());
        Item i;
        budget.memory.add(4);   // the key
        i.key = "chpl";
        i.kind = ItemKind::Chapter;
        i.raw = ByteRange{chpl.payload.offset + p, 9 + length};
        i.encoding = Encoding::Utf8;
        DecodedText t = decode_text_charged(std::span<const std::byte>(d.data() + p + 9, length), Encoding::Utf8, TextFallback::Latin1, budget);
        if (t.replaced) diagnostics.add(Severity::Warning, i.raw.offset, kPath, "a chapter title is not valid UTF-8: invalid bytes are replaced by U+FFFD");
        i.texts.push_back(std::move(t.utf8));
        i.numbers = {start / 10000, 0};
        tag.items.push_back(std::move(i));
        p += 9 + length;
    }
    if (!tag.damaged && p < d.size())
        diagnostics.add(Severity::Info, chpl.payload.offset + p, kPath, std::to_string(chpl.payload.length - p) + " bytes behind the last chapter of the chpl box");
    set_ends(tag, movie_duration_ms, kPath, diagnostics);
    return tag;
}

TagInstance read_chapter_track(const ByteSource& src, std::span<const Mp4Sample> samples, uint32_t timescale, uint64_t media_duration,
                               const Limits& limits, Budget& budget, Diagnostics& diagnostics) {
    constexpr const char* kPath = "chap";
    TagInstance tag;
    tag.type = TagType::Mp4Chapters;
    tag.position = TagPosition::Inside;
    if (timescale == 0) {
        tag.damaged = true;
        diagnostics.add(Severity::Warning, 0, kPath, "the timescale of the chapter track is 0: no chapter times can be computed");
        return tag;
    }
    const uint64_t file_size = src.size();
    const auto fits = [&](const Mp4Sample& s) { return range_within(s.offset, s.size, file_size); };

    // the range of the tag: the hull of the samples that lie in the file
    uint64_t first = UINT64_MAX, last = 0;
    for (const Mp4Sample& s : samples) {
        if (!fits(s)) continue;
        first = std::min(first, s.offset);
        last = std::max(last, s.offset + s.size);
    }
    tag.range = first == UINT64_MAX ? ByteRange{} : ByteRange{first, last - first};

    uint64_t ticks = 0;
    for (const Mp4Sample& s : samples) {
        charge(budget, limits, tag.items.size());
        Item i;
        budget.memory.add(4);   // the key
        i.key = "chap";
        i.kind = ItemKind::Chapter;
        const std::optional<uint64_t> start = ticks_to_ms(ticks, timescale);
        i.numbers = {start.value_or(UINT64_MAX), 0};
        ticks += s.duration;
        const auto fail = [&](const std::string& text) {
            tag.damaged = true;
            diagnostics.add(Severity::Warning, s.offset, kPath, text);
        };
        if (!fits(s)) {
            i.raw = ByteRange{tag.range.offset, 0};
            fail("a chapter sample lies outside the file: the chapter has no title");
        } else if (s.size < 2) {
            i.raw = ByteRange{s.offset, s.size};
            fail("a chapter sample is shorter than its length field: the chapter has no title");
        } else {
            i.raw = ByteRange{s.offset, s.size};
            std::array<std::byte, 2> head{};
            read_exact(src, s.offset, head);
            const size_t length = static_cast<size_t>(be_n(head.data(), 2));
            if (length > s.size - 2) {
                fail("the text of a chapter sample is longer than the sample: the chapter has no title");
            } else {
                const MemoryHold text_hold(budget.memory, length);   // before the buffer is allocated, for as long as it lives
                std::vector<std::byte> text(length);
                if (length != 0) read_exact(src, s.offset + 2, text);
                const bool wide = length >= 2 && ((u8(text[0]) == 0xFE && u8(text[1]) == 0xFF) || (u8(text[0]) == 0xFF && u8(text[1]) == 0xFE));
                i.encoding = wide ? Encoding::Utf16Bom : Encoding::Utf8;
                DecodedText t = decode_text_charged(text, i.encoding, TextFallback::Latin1, budget);
                if (t.replaced)
                    diagnostics.add(Severity::Warning, s.offset, kPath, "a chapter title is not valid in its encoding: invalid sequences are replaced by U+FFFD");
                i.texts.push_back(std::move(t.utf8));
            }
        }
        tag.items.push_back(std::move(i));
    }
    // the end of the last chapter: the duration of the track, else the end of the last sample
    uint64_t last_end = 0;
    if (!tag.items.empty()) {
        const std::optional<uint64_t> d = media_duration != 0 ? ticks_to_ms(media_duration, timescale) : std::nullopt;
        const std::optional<uint64_t> sampled = ticks_to_ms(ticks, timescale);
        last_end = d && *d >= tag.items.back().numbers[0] ? *d : sampled.value_or(tag.items.back().numbers[0]);
    }
    set_ends(tag, last_end, kPath, diagnostics);
    return tag;
}

}  // namespace ag4
