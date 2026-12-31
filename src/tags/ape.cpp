// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/ape.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "text/encoding.hpp"

#include <array>
#include <cstring>
#include <string>
#include <string_view>

namespace ag4 {
namespace {

constexpr size_t kBlock = 32;   // header and footer

bool is(std::span<const std::byte> b, size_t at, std::string_view s) {
    return at + s.size() <= b.size() && std::memcmp(b.data() + at, s.data(), s.size()) == 0;
}

uint32_t le32(std::span<const std::byte> b, size_t at) {
    return static_cast<uint32_t>(b[at]) | (static_cast<uint32_t>(b[at + 1]) << 8) | (static_cast<uint32_t>(b[at + 2]) << 16) |
           (static_cast<uint32_t>(b[at + 3]) << 24);
}

// The picture types of the APE keys "Cover Art (...)" (the list of the APE key recommendations), in the order of the ID3v2 picture types.
PictureType cover_type(std::string_view key) {
    static constexpr std::array<std::string_view, 21> kNames = {
        "Other",       "Icon",       "Other Icon",          "Front",            "Back",               "Leaflet",       "Media",
        "Lead Artist", "Artist",     "Conductor",           "Band",             "Composer",           "Lyricist",      "Recording Location",
        "During Recording", "During Performance", "Video Capture", "Fish", "Illustration", "Band Logotype", "Publisher Logotype"};
    const std::string_view inner = key.substr(11, key.size() - 12);   // between "Cover Art (" and ")"
    for (size_t i = 0; i < kNames.size(); ++i)
        if (inner == kNames[i]) return static_cast<PictureType>(i);
    return PictureType::Other;
}

// `items`: the items of a tag, `offset` their position in the file.  Text is UTF-8 from version 2000 on.
void read_items(std::span<const std::byte> items, uint64_t offset, uint32_t count, uint32_t version, TextFallback fallback, const Limits& limits, Budget& budget, ApeRead& r) {
    const Encoding text_encoding = version >= 2000 ? Encoding::Utf8 : Encoding::Fallback;
    size_t p = 0;
    for (uint32_t n = 0; n < count && p < items.size(); ++n) {
        if (items.size() - p < 9) {
            r.tag.damaged = true;
            break;
        }
        const uint32_t value_size = le32(items, p);
        const uint32_t flags = le32(items, p + 4);
        size_t key_end = p + 8;
        bool key_ok = true;
        while (key_end < items.size() && items[key_end] != std::byte{0}) {
            if (static_cast<unsigned>(items[key_end]) < 0x20) key_ok = false;
            ++key_end;
        }
        const size_t key_length = key_end - (p + 8);
        if (!key_ok || key_end >= items.size() || key_length < 2 || key_length > 255 || value_size > items.size() - key_end - 1) {
            r.tag.damaged = true;
            break;
        }
        const std::span<const std::byte> key_bytes = items.subspan(p + 8, key_length);
        const std::span<const std::byte> value = items.subspan(key_end + 1, value_size);
        const std::string raw_key(reinterpret_cast<const char*>(key_bytes.data()), key_bytes.size());
        Item i;
        i.key = decode_text_charged(key_bytes, Encoding::Fallback, fallback, budget).utf8;   // keys are ASCII; a byte above 0x7E is read as the fallback says
        i.raw = {offset + p, 8 + key_length + 1 + value_size};
        i.encoding = text_encoding;
        const unsigned type = (flags >> 1) & 3;
        const uint64_t value_offset = offset + key_end + 1;
        if (raw_key == "ID3" || raw_key == "TAG" || raw_key == "OggS" || raw_key == "MP+") {
            i.kind = ItemKind::Opaque;
        } else if (type == 0 || type == 2) {
            i.kind = type == 0 ? ItemKind::Text : ItemKind::Url;
            std::vector<std::span<const std::byte>> values;
            bool too_many = false;
            try {
                values = split_values(value, Encoding::Utf8, limits.max_items_per_tag);
            } catch (const Failure& e) {   // more values than MaxItemsPerTag: kept as it is
                if (e.status() != AG4_LIMIT_EXCEEDED) throw;
                too_many = true;
            }
            if (too_many) {
                i.kind = ItemKind::Opaque;
                i.payload = ByteRange{value_offset, value_size};
                i.value_size = value_size;
            } else {
                if (value_size == 0) i.texts.emplace_back();   // an empty item has one empty value, also as mutagen reads it (A8 of the caller decides)
                for (const auto v : values) {   // LimitExceeded of the memory goes out
                    if (version >= 2000) {
                        i.texts.push_back(decode_text_charged(v, text_encoding, fallback, budget).utf8);
                        continue;
                    }
                    UndeclaredText text = decode_undeclared_charged(v, text_encoding, fallback, false, budget);
                    i.encoding = text.encoding;
                    i.texts.push_back(std::move(text.utf8));
                }
            }
        } else if (type == 1 && ape_is_cover_key(raw_key)) {
            i.kind = ItemKind::Picture;
            size_t nul = 0;
            while (nul < value.size() && value[nul] != std::byte{0}) ++nul;
            PictureInfo pic;
            pic.type = cover_type(raw_key);
            pic.description = decode_text_charged(value.first(nul), Encoding::Utf8, fallback, budget).utf8;
            const size_t image = nul < value.size() ? nul + 1 : value.size();
            pic.data = {value_offset + image, value.size() - image};
            pic.size = pic.data.length;
            pic.item_index = r.tag.items.size();
            i.payload = pic.data;
            i.value_size = pic.size;
            r.pictures.push_back(std::move(pic));
        } else {
            i.kind = type == 1 ? ItemKind::Binary : ItemKind::Opaque;
            i.payload = ByteRange{value_offset, value_size};
            i.value_size = value_size;
        }
        r.tag.items.push_back(std::move(i));
        p = key_end + 1 + value_size;
    }
}

}  // namespace

bool ape_is_cover_key(std::string_view key) { return key.size() > 12 && key.substr(0, 11) == "Cover Art (" && key.back() == ')'; }

ApeRead read_ape(std::span<const std::byte> bytes, uint64_t offset, TagPosition position, TextFallback fallback, const Limits& limits,
                 Budget& budget) {
    // bit 30 of the flags of the header: the tag has no footer (APE tags header, a tag at the start of a file); one that is there all the same is taken
    const bool ends_with_footer = bytes.size() >= kBlock && is(bytes, bytes.size() - kBlock, "APETAGEX");
    const bool header_only = bytes.size() >= kBlock && is(bytes, 0, "APETAGEX") && (le32(bytes, 20) & 0x60000000u) == 0x60000000u && (!ends_with_footer || bytes.size() == kBlock);
    if (!ends_with_footer && !header_only) throw Failure(AG4_INVALID_STRUCTURE, "not an APE tag (no footer)");
    const std::span<const std::byte> footer = header_only ? bytes.first(kBlock) : bytes.last(kBlock);
    const uint32_t version = le32(footer, 8);
    const uint32_t count = le32(footer, 16);
    // a header only where there is room for it in front of the footer (a single block with the header flag is the footer alone; found by
    // fuzz_ape, M2.5: taken as both, the items were 32 - 32 - 32 bytes long)
    const bool has_header = header_only || (bytes.size() >= 2 * kBlock && is(bytes, 0, "APETAGEX") && (le32(bytes, 20) & 0x20000000u) != 0);
    const size_t items_begin = has_header ? kBlock : 0;
    const std::span<const std::byte> items = bytes.subspan(items_begin, bytes.size() - (header_only ? 0 : kBlock) - items_begin);
    require_within(count, limits.max_items_per_tag, "the number of items of the APE tag");

    ApeRead r;
    r.tag.type = version >= 2000 ? TagType::Ape2 : TagType::Ape1;
    r.tag.version_major = version >= 2000 ? 2 : 1;
    r.tag.position = position;
    r.tag.range = {offset, bytes.size()};
    read_items(items, offset + items_begin, count, version, fallback, limits, budget, r);
    return r;
}

ApeRead read_bare_ape(std::span<const std::byte> bytes, uint64_t offset, TextFallback fallback, const Limits& limits, Budget& budget) {
    constexpr size_t kBare = kBlock - 8;
    ApeRead r;
    r.tag.type = TagType::Ape2;
    r.tag.version_major = 2;
    r.tag.range = {offset, bytes.size()};
    if (bytes.size() < kBare) {
        r.tag.damaged = true;
        return r;
    }
    const uint32_t version = le32(bytes, 0);
    const std::span<const std::byte> items = bytes.subspan(kBare);
    uint32_t count = le32(bytes, 8);
    if (const size_t most = items.size() / 11; count > most) {   // 8 bytes, a key of two characters and its NUL
        r.tag.damaged = true;
        count = static_cast<uint32_t>(most);
    }
    require_within(count, limits.max_items_per_tag, "the number of items of the APE tag");
    read_items(items, offset + kBare, count, version, fallback, limits, budget, r);
    return r;
}

}  // namespace ag4
