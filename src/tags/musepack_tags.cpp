// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/musepack_tags.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "tags/ape.hpp"
#include "text/nocase.hpp"

#include <string>
#include <utility>

namespace ag4 {
namespace {

// The position of a sample in ms, rounded down; the largest value when it does not fit.
uint64_t ms_of(uint64_t sample, uint32_t rate) {
    if (rate == 0) return 0;
    uint64_t whole = 0, sum = 0;
    if (!checked_mul<uint64_t>(sample / rate, 1000, whole) || !checked_add<uint64_t>(whole, sample % rate * 1000 / rate, sum)) return UINT64_MAX;
    return sum;
}

}  // namespace

TagInstance musepack_gain_tag(const MpcGain& gain, unsigned stream_version, ByteRange range, const std::array<uint64_t, 4>& at, Budget& budget) {
    TagInstance tag;
    tag.type = TagType::MusepackGain;
    tag.position = TagPosition::Inside;
    tag.version_major = static_cast<uint8_t>(stream_version);
    tag.range = range;
    const auto add = [&](const char* key, uint16_t value, uint64_t offset, std::string text) {
        if (value == 0) return;
        Item i;
        i.key = key;
        i.kind = ItemKind::Text;
        i.raw = {offset, 2};
        i.encoding = Encoding::Utf8;
        budget.memory.add(i.key.size() + text.size());
        i.texts.push_back(std::move(text));
        tag.items.push_back(std::move(i));
    };
    const bool old = stream_version < 8;
    add("REPLAYGAIN_TRACK_GAIN", gain.title_gain, at[0], old ? sv7_gain_text(static_cast<int16_t>(gain.title_gain)) : sv8_gain_text(gain.title_gain));
    add("REPLAYGAIN_TRACK_PEAK", gain.title_peak, at[1], old ? sv7_peak_text(gain.title_peak) : sv8_peak_text(gain.title_peak));
    add("REPLAYGAIN_ALBUM_GAIN", gain.album_gain, at[2], old ? sv7_gain_text(static_cast<int16_t>(gain.album_gain)) : sv8_gain_text(gain.album_gain));
    add("REPLAYGAIN_ALBUM_PEAK", gain.album_peak, at[3], old ? sv7_peak_text(gain.album_peak) : sv8_peak_text(gain.album_peak));
    return tag;
}

MusepackChapters read_musepack_chapters(const ByteSource& src, std::span<const Sv8Packet> packets, const AudioProperties& audio, TextFallback fallback, const Limits& limits, Budget& budget,
                                        Diagnostics& diagnostics) {
    MusepackChapters out;
    TagInstance& tag = out.tag;
    tag.type = TagType::MusepackChapters;
    tag.position = TagPosition::Inside;
    tag.version_major = 8;
    tag.range = {packets.front().at, packets.back().end - packets.front().at};
    size_t items = 0;   // counted depth-first, as PictureInfo::item_index is
    const auto damaged = [&](uint64_t at, const std::string& text) {
        tag.damaged = true;
        diagnostics.add(Severity::Warning, at, "CT", text);
    };
    for (const Sv8Packet& p : packets) {
        budget.chapter_nodes.add(1);
        const HeldChunk held = read_held(src, p.payload, p.end - p.payload, "a chapter of the Musepack stream", limits.max_tag_size, budget);
        const std::span<const std::byte> body(held.chunk.data);
        const auto sample = sv8_number(body);
        if (!sample || body.size() - sample->second < 4) {
            damaged(p.at, "a chapter is shorter than its position, gain and peak: it is left out");
            continue;
        }
        const std::span<const std::byte> ape = body.subspan(sample->second + 4);
        Item chapter;
        budget.memory.add(2);   // the key
        chapter.key = "CT";
        chapter.kind = ItemKind::Chapter;
        chapter.raw = {p.at, p.end - p.at};
        chapter.encoding = Encoding::Utf8;
        chapter.numbers = {ms_of(sample->first, audio.sample_rate), 0};
        size_t next = items + 1;
        if (!ape.empty()) {
            ApeRead read = read_bare_ape(ape, p.end - ape.size(), fallback, limits, budget);
            if (read.tag.damaged) damaged(p.end - ape.size(), "the tag of a chapter is damaged: its items are read as far as they go");
            for (PictureInfo& picture : read.pictures) {
                picture.item_index += items + 1;
                out.pictures.push_back(std::move(picture));
            }
            chapter.children = std::move(read.tag.items);
            next += chapter.children.size();
        }
        require_within(next, limits.max_items_per_tag, "the number of items of the chapters");
        for (const Item& i : chapter.children)
            if (chapter.texts.empty() && i.kind == ItemKind::Text && !i.texts.empty() && equal_nocase(i.key, "Title")) {
                budget.memory.add(i.texts.front().size());
                chapter.texts.push_back(i.texts.front());
            }
        items = next;
        tag.items.push_back(std::move(chapter));
    }
    const uint64_t last_end = ms_of(audio.samples, audio.sample_rate);
    for (size_t k = 0; k < tag.items.size(); ++k) {
        Item& c = tag.items[k];
        const bool last = k + 1 == tag.items.size();
        const uint64_t end = last ? last_end : tag.items[k + 1].numbers[0];
        if (end < c.numbers[0] && !last) diagnostics.add(Severity::Warning, c.raw.offset, "CT", "the chapter starts are not ascending: the chapter ends where it starts");
        c.numbers[1] = end < c.numbers[0] ? c.numbers[0] : end;
    }
    return out;
}

}  // namespace ag4
