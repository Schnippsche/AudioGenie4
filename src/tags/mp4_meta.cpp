// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/mp4_meta.hpp"

#include "abi/guard.hpp"
#include "images/image_info.hpp"
#include "tags/mp4_data_atom.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {

size_t mp4_int_item_width(uint32_t type) noexcept {
    switch (type) {
        case mp4_type("cpil"): case mp4_type("pgap"): case mp4_type("pcst"): case mp4_type("hdvd"): case mp4_type("shwm"): case mp4_type("stik"):
        case mp4_type("rtng"): case mp4_type("akID"):
            return 1;
        case mp4_type("tmpo"): case mp4_type("\xA9mvi"): case mp4_type("\xA9mvc"): case mp4_type("gnre"): return 2;
        case mp4_type("tvsn"): case mp4_type("tves"): case mp4_type("cnID"): case mp4_type("geID"): case mp4_type("atID"): case mp4_type("sfID"):
        case mp4_type("cmID"):
            return 4;
        case mp4_type("plID"): return 8;
        default: return 0;
    }
}

// The text items without (c) that the digest lists (6.5): a data atom of type 0 holds UTF-8 text.
bool mp4_is_text_item(uint32_t t) noexcept {
    if ((t >> 24) == 0xA9) return true;
    switch (t) {
        case mp4_type("aART"): case mp4_type("desc"): case mp4_type("ldes"): case mp4_type("grup"): case mp4_type("cprt"): case mp4_type("purd"):
        case mp4_type("purl"): case mp4_type("egid"): case mp4_type("catg"): case mp4_type("keyw"): case mp4_type("tvsh"): case mp4_type("tvnn"):
        case mp4_type("tven"): case mp4_type("soal"): case mp4_type("soar"): case mp4_type("soaa"): case mp4_type("sonm"): case mp4_type("soco"):
        case mp4_type("sosn"):
            return true;
        default:
            return false;
    }
}

namespace {

unsigned u8(std::byte b) { return static_cast<unsigned>(b); }

uint64_t be_n(const std::byte* p, size_t n) {
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v = (v << 8) | u8(p[i]);
    return v;
}

constexpr const char* kIlstPath = "ilst";
constexpr const char* kMdtaPath = "mdta";

int64_t sign_extend(uint64_t v, size_t width) {
    if (width >= 8) return static_cast<int64_t>(v);
    const uint64_t sign = uint64_t{1} << (width * 8 - 1);
    return (v & sign) != 0 ? static_cast<int64_t>(v) - static_cast<int64_t>(sign << 1) : static_cast<int64_t>(v);
}

class Reader {
public:
    Reader(const ByteSource& src, TextFallback fallback, const Limits& limits, Budget& budget, Diagnostics& diagnostics, TagType type, const char* path,
           const Mp4Box& ilst, bool mdta)
        : src_(src), fallback_(fallback), limits_(limits), budget_(budget), diag_(diagnostics), path_(path), mdta_(mdta) {
        TagInstance& t = out_.tag;
        t.type = type;
        t.position = TagPosition::Inside;
        t.range = ilst.range;
    }

    TagRead& result() { return out_; }

    void damaged() { out_.tag.damaged = true; }

    void warn(uint64_t at, const std::string& sub, std::string text, Severity severity = Severity::Warning) {
        diag_.add(severity, at, sub.empty() ? std::string(path_) : std::string(path_) + "/" + sub, std::move(text));
    }

    // One list item with its `data` atoms.  `key`: for the freeform item the caller passes "----" and the reader builds the key.
    void item(const Mp4Box& box, const std::string& given_key) {
        const Mp4Box* mean = nullptr;
        const Mp4Box* name = nullptr;
        std::vector<const Mp4Box*> datas;
        for (const Mp4Box& c : box.children) {
            if (c.problem != Mp4Problem::None) {
                if (mp4_problem_severity(c.problem) == Severity::Warning) damaged();
                continue;
            }
            if (c.type == mp4_type("data")) datas.push_back(&c);
            else if (c.type == mp4_type("mean") && mean == nullptr) mean = &c;
            else if (c.type == mp4_type("name") && name == nullptr) name = &c;
        }
        budget_.memory.add(given_key.size());   // the copy
        std::string key = given_key;
        const bool freeform = !mdta_ && box.type == mp4_type("----");
        if (freeform) {
            if (mean == nullptr || name == nullptr) {
                warn(box.range.offset, given_key, "a freeform item lacks its mean or name atom: kept as an opaque item");
                opaque(box, given_key);
                return;
            }
            const std::string mean_text = full_text(*mean, "mean");
            const std::string name_text = full_text(*name, "name");
            budget_.memory.add(5 + mean_text.size() + 1 + name_text.size());   // the key made of both
            key = "----:" + mean_text + ":" + name_text;
        }
        if (datas.empty()) {
            warn(box.range.offset, key, "the item has no data atom: kept as an opaque item");
            opaque(box, key);
            return;
        }
        for (const Mp4Box* d : datas) value(box, key, *d, freeform);
    }

    void opaque(const Mp4Box& box, const std::string& key) {
        Item i;
        budget_.memory.add(key.size());   // the copy
        i.key = key;
        i.kind = ItemKind::Opaque;
        i.raw = box.range;
        push(std::move(i), std::nullopt);
    }

private:
    // The text of a `mean` or `name` atom: version and flags, then UTF-8 filling the atom.
    std::string full_text(const Mp4Box& b, const char* what) {
        if (b.payload.length < 4) {
            warn(b.range.offset, "", std::string("the ") + what + " atom is shorter than its version and flags");
            return {};
        }
        const HeldChunk c = read_held(src_, b.payload.offset + 4, b.payload.length - 4, what, limits_.max_tag_size, budget_);   // held while it is decoded
        DecodedText d = decode_text_charged(c.chunk.data, Encoding::Utf8, TextFallback::Latin1, budget_);
        if (d.replaced) warn(b.range.offset, "", std::string("the ") + what + " atom is not valid UTF-8: invalid bytes are replaced by U+FFFD");
        return std::move(d.utf8);
    }

    // A list of one text, made without copying it (an initializer list would copy).
    static std::vector<std::string> one(std::string s) {
        std::vector<std::string> v;
        v.push_back(std::move(s));
        return v;
    }

    // The text of a number (the decimal digits, "n/total", the float): charged when it is made.
    std::string number_text(std::string s) {
        budget_.memory.add(s.size());
        return s;
    }

    void push(Item item, std::optional<PictureInfo> picture) {
        std::vector<Item>& items = out_.tag.items;
        require_within(items.size() + 1, limits_.max_items_per_tag, "the number of items of the tag");
        if (picture) {
            picture->item_index = items.size();
            out_.pictures.push_back(std::move(*picture));
        }
        items.push_back(std::move(item));
    }

    void value(const Mp4Box& box, const std::string& key, const Mp4Box& data, bool freeform) {
        const uint64_t at = data.range.offset;
        if (data.payload.length < 8) {
            damaged();
            warn(at, key, "a data atom is shorter than its type and locale fields");
            return;
        }
        std::array<std::byte, 8> head{};
        read_exact(src_, data.payload.offset, head);
        const unsigned indicator = u8(head[0]);
        const uint32_t type = static_cast<uint32_t>(be_n(head.data(), 4)) & 0xFFFFFFu;
        const uint32_t locale = static_cast<uint32_t>(be_n(head.data() + 4, 4));
        const ByteRange range{data.payload.offset + 8, data.payload.length - 8};

        Item i;
        budget_.memory.add(key.size());   // the copy of the key
        i.key = key;
        i.raw = box.range;
        i.numbers = {type, locale};

        const auto binary = [&](Severity severity, const std::string& why) {
            i.kind = ItemKind::Binary;
            i.payload = range;
            i.value_size = range.length;
            if (!why.empty()) warn(at, key, why + ": kept as binary data", severity);
            push(std::move(i), std::nullopt);
        };

        const bool cover = !mdta_ ? box.type == mp4_type("covr") : key == "com.apple.quicktime.artwork";
        if (cover) {
            picture(std::move(i), key, range, indicator == 0 ? type : 0xFFFFFFFFu, indicator, at, true);
            return;
        }
        if (indicator != 0) {
            binary(Severity::Warning, "the indicator byte of the type is " + std::to_string(indicator) + " (it must be 0)");
            return;
        }
        switch (type) {
            case 1: case 4: text(std::move(i), key, range, Encoding::Utf8, at); return;
            case 2: case 5: text(std::move(i), key, range, Encoding::Utf16Be, at); return;
            case 0: implicit(std::move(i), box, key, range, at, freeform); return;
            case 13: case 14: case 27: picture(std::move(i), key, range, type, indicator, at, false); return;
            case 21: number(std::move(i), key, range, at, true, {1, 2, 3, 4, 8}); return;
            case 22: number(std::move(i), key, range, at, false, {1, 2, 3, 4}); return;
            case 65: number(std::move(i), key, range, at, true, {1}); return;
            case 66: number(std::move(i), key, range, at, true, {2}); return;
            case 67: number(std::move(i), key, range, at, true, {4}); return;
            case 74: number(std::move(i), key, range, at, true, {8}); return;
            case 75: number(std::move(i), key, range, at, false, {1}); return;
            case 76: number(std::move(i), key, range, at, false, {2}); return;
            case 77: number(std::move(i), key, range, at, false, {4}); return;
            case 78: number(std::move(i), key, range, at, false, {8}); return;
            case 23: real(std::move(i), key, range, at, 4); return;
            case 24: real(std::move(i), key, range, at, 8); return;
            case 28: case 70: case 71: case 72: case 79:
                binary(Severity::Info, "the well-known type " + std::to_string(type) + " is not interpreted");
                return;
            case 3:
                binary(Severity::Warning, "the type 3 (Shift-JIS, deprecated) is not decoded");
                return;
            default:
                binary(Severity::Warning, "the type " + std::to_string(type) + " is not a well-known type");
                return;
        }
    }

    // Type 0: the type the item's own definition fixes (digest 6.4, 6.5).
    void implicit(Item i, const Mp4Box& box, const std::string& key, ByteRange range, uint64_t at, bool freeform) {
        if (freeform) {
            // Decision 1 (owner, 2026-10-15): a freeform value of type 0 is text when it is valid UTF-8 without a NUL byte, else binary data (all
            // its bytes, no diagnostic: iTunes writes binary values such as "Encoding Params" this way)
            bool is_text;
            {
                const HeldChunk c = read_held(src_, range.offset, range.length, "an item value", limits_.max_tag_size, budget_);   // ends before text() reads it again
                const bool nul = std::find(c.chunk.data.begin(), c.chunk.data.end(), std::byte{0}) != c.chunk.data.end();
                // the trial decoding allocates the text for a moment: held, not charged (the decoding in text() is the one that is kept)
                is_text = !nul;
                if (is_text) {
                    const MemoryHold trial(budget_.memory, decoded_text_size(c.chunk.data, Encoding::Utf8, TextFallback::Latin1));
                    is_text = !decode_text(c.chunk.data, Encoding::Utf8, TextFallback::Latin1).replaced;
                }
            }
            if (is_text) {
                text(std::move(i), key, range, Encoding::Utf8, at);
            } else {
                i.kind = ItemKind::Binary;
                i.payload = range;
                i.value_size = range.length;
                push(std::move(i), std::nullopt);
            }
            return;
        }
        // The integer items: files that state no type hold the same big-endian integers (the audit of 2026-12-26, B3); gnre has its own rule below
        if (!mdta_ && box.type != mp4_type("gnre") && mp4_int_item_width(box.type) != 0) {
            number(std::move(i), key, range, at, true, {1, 2, 3, 4, 8});
            return;
        }
        if (mdta_ || mp4_is_text_item(box.type)) {
            text(std::move(i), key, range, Encoding::Utf8, at);
            return;
        }
        const auto fixed = [&](size_t a, size_t b) { return range.length == a || range.length == b; };
        // trkn: u16 0, u16 track, u16 total, u16 0 (some programs leave the last two bytes out); disk: u16 0, u16 disc, u16 total (and two more zero bytes in older files)
        const auto pair_item = [&](Item item) {
            std::array<std::byte, 8> v{};
            read_exact(src_, range.offset, std::span<std::byte>(v.data(), static_cast<size_t>(range.length)));
            const uint64_t n = be_n(v.data() + 2, 2);
            const uint64_t total = be_n(v.data() + 4, 2);
            item.kind = ItemKind::Number;
            item.numbers.push_back(n);
            item.numbers.push_back(total);
            item.texts = one(number_text(std::to_string(n) + "/" + std::to_string(total)));
            push(std::move(item), std::nullopt);
        };
        if ((box.type == mp4_type("trkn") || box.type == mp4_type("disk")) && fixed(6, 8)) {
            pair_item(std::move(i));
            return;
        }
        if (box.type == mp4_type("gnre") && range.length == 2) {
            std::array<std::byte, 2> v{};
            read_exact(src_, range.offset, v);
            const uint64_t g = be_n(v.data(), 2);
            i.kind = ItemKind::Number;
            i.numbers.push_back(g);
            i.texts = one(number_text(std::to_string(g)));
            push(std::move(i), std::nullopt);
            return;
        }
        const bool known_shape = box.type == mp4_type("trkn") || box.type == mp4_type("disk") || box.type == mp4_type("gnre");
        i.kind = ItemKind::Binary;
        i.payload = range;
        i.value_size = range.length;
        if (known_shape) warn(at, key, "the value of the item has a size its definition does not allow (" + std::to_string(range.length) + " bytes): kept as binary data");
        else warn(at, key, "the type 0 (implicit) of an item whose definition is not known: kept as binary data", Severity::Info);
        push(std::move(i), std::nullopt);
    }

    void text(Item i, const std::string& key, ByteRange range, Encoding encoding, uint64_t at) {
        const HeldChunk c = read_held(src_, range.offset, range.length, "an item value", limits_.max_tag_size, budget_);   // held while it is decoded
        std::span<const std::byte> bytes = c.chunk.data;
        const bool bom = bytes.size() >= 2 && ((u8(bytes[0]) == 0xFE && u8(bytes[1]) == 0xFF) || (u8(bytes[0]) == 0xFF && u8(bytes[1]) == 0xFE));
        if (encoding == Encoding::Utf16Be && bom) encoding = Encoding::Utf16Bom;
        if (encoding == Encoding::Utf8 && bom) {
            // Decision 11 (owner, 2026-10-15): a UTF-16 byte order mark (never valid in UTF-8) in a UTF-8 text: read as UTF-16 by the mark
            encoding = Encoding::Utf16Bom;
            warn(at, key, "a UTF-8 value begins with a UTF-16 byte order mark: it is read as UTF-16", Severity::Info);
        }
        // Decision 3 (owner, 2026-10-15): NULs at the end of a value are no part of the text
        const size_t unit = encoding == Encoding::Utf8 ? 1 : 2;
        if (unit == 1 || bytes.size() % 2 == 0)
            while (bytes.size() >= unit && std::all_of(bytes.end() - static_cast<std::ptrdiff_t>(unit), bytes.end(), [](std::byte b) { return b == std::byte{0}; }))
                bytes = bytes.first(bytes.size() - unit);
        DecodedText d;
        if (encoding == Encoding::Utf8) {
            // Decision 10 (owner, 2026-10-15): a UTF-8 value that is not valid UTF-8 is read with the text fallback, as the Vorbis comment
            d = decode_utf8_or_fallback_charged(bytes, fallback_, budget_);
            if (d.replaced)
                warn(at, key, fallback_ == TextFallback::Utf8Strict
                                  ? std::string("the value is not valid UTF-8: invalid bytes are replaced by U+FFFD")
                                  : std::string("the value is not valid UTF-8: it is read as ") + text_fallback_name(fallback_) + " (the text fallback)");
        } else {
            d = decode_text_charged(bytes, encoding, TextFallback::Latin1, budget_);
            if (d.replaced) warn(at, key, "the value is not valid text in its encoding: invalid sequences are replaced by U+FFFD");
        }
        i.kind = ItemKind::Text;
        i.encoding = encoding;
        i.texts = one(std::move(d.utf8));
        push(std::move(i), std::nullopt);
    }

    void number(Item i, const std::string& key, ByteRange range, uint64_t at, bool is_signed, std::initializer_list<size_t> widths) {
        bool fits = false;
        for (size_t w : widths) fits = fits || range.length == w;
        if (!fits) {
            i.kind = ItemKind::Binary;
            i.payload = range;
            i.value_size = range.length;
            warn(at, key, "an integer of type " + std::to_string(i.numbers[0]) + " has " + std::to_string(range.length) +
                              " bytes, which the type does not allow: kept as binary data");
            push(std::move(i), std::nullopt);
            return;
        }
        std::array<std::byte, 8> v{};
        const size_t n = static_cast<size_t>(range.length);
        read_exact(src_, range.offset, std::span<std::byte>(v.data(), n));
        const uint64_t raw = be_n(v.data(), n);
        i.kind = ItemKind::Number;
        if (is_signed) {
            const int64_t s = sign_extend(raw, n);
            i.numbers.push_back(static_cast<uint64_t>(s));
            i.texts = one(number_text(std::to_string(s)));
        } else {
            i.numbers.push_back(raw);
            i.texts = one(number_text(std::to_string(raw)));
        }
        push(std::move(i), std::nullopt);
    }

    void real(Item i, const std::string& key, ByteRange range, uint64_t at, size_t width) {
        if (range.length != width) {
            i.kind = ItemKind::Binary;
            i.payload = range;
            i.value_size = range.length;
            warn(at, key, "a float of type " + std::to_string(i.numbers[0]) + " has " + std::to_string(range.length) + " bytes instead of " +
                              std::to_string(width) + ": kept as binary data");
            push(std::move(i), std::nullopt);
            return;
        }
        std::array<std::byte, 8> v{};
        read_exact(src_, range.offset, std::span<std::byte>(v.data(), width));
        const uint64_t bits = be_n(v.data(), width);
        double value;
        if (width == 4) {
            const uint32_t b32 = static_cast<uint32_t>(bits);
            float f;
            static_assert(sizeof f == sizeof b32);
            std::memcpy(&f, &b32, sizeof f);
            value = f;
        } else {
            std::memcpy(&value, &bits, sizeof value);
        }
        i.kind = ItemKind::Number;
        i.numbers.push_back(bits);
        i.texts = one(number_text(mp4w::real_text(value, width == 4)));
        push(std::move(i), std::nullopt);
    }

    void picture(Item i, const std::string& key, ByteRange range, uint32_t type, unsigned indicator, uint64_t at, bool front_cover) {
        if (range.length == 0) {
            i.kind = ItemKind::Binary;
            i.payload = range;
            warn(at, key, "an empty image: kept as binary data");
            push(std::move(i), std::nullopt);
            return;
        }
        std::string mime;
        if (indicator == 0 && type == 13) mime = "image/jpeg";
        else if (indicator == 0 && type == 14) mime = "image/png";
        else if (indicator == 0 && type == 27) mime = "image/bmp";
        else mime = mp4_image_mime(src_, range);
        i.kind = ItemKind::Picture;
        budget_.memory.add(2 * mime.size());   // the copies of the item and of the PictureInfo
        i.mime = mime;
        i.payload = range;
        i.value_size = range.length;
        PictureInfo p;
        p.type = front_cover ? PictureType::FrontCover : PictureType::Other;
        p.mime = std::move(mime);
        p.data = range;
        p.size = range.length;
        push(std::move(i), std::move(p));
    }

    const ByteSource& src_;
    TextFallback fallback_;
    const Limits& limits_;
    Budget& budget_;   // the strings of the items are charged to it before they are allocated (tag_memory counts none of them again)
    Diagnostics& diag_;
    const char* path_;
    bool mdta_;
    TagRead out_;
};

// The tail of walking the children of an `ilst`: boxes the walk marked as not fitting end the list and mark the tag damaged.
bool unusable(Reader& r, const Mp4Box& b) {
    if (b.type == mp4_type("free") || b.type == mp4_type("skip")) return true;
    if (b.problem != Mp4Problem::None) {
        if (mp4_problem_severity(b.problem) == Severity::Warning) r.damaged();
        return true;
    }
    return false;
}

}  // namespace

std::string mp4_mdta_key_name(std::span<const std::byte> entry) {
    const uint32_t ns = static_cast<uint32_t>(be_n(entry.data(), 4));
    const std::span<const std::byte> value = entry.subspan(4);
    if (ns == mp4_type("udta"))
        return value.size() == 4 ? mp4_type_name(static_cast<uint32_t>(be_n(value.data(), 4))) : decode_text(value, Encoding::Latin1, TextFallback::Latin1).utf8;
    std::string key = decode_text(value, Encoding::Utf8, TextFallback::Latin1).utf8;
    return ns == mp4_type("mdta") ? key : mp4_type_name(ns) + ":" + key;
}

std::string mp4_image_mime(const ByteSource& src, ByteRange image) {
    const Chunk c = read_chunk(src, image.offset, static_cast<size_t>(image.length < 64 ? image.length : 64));
    switch (image_info(c.data).format) {
        case ImageFormat::Jpeg: return "image/jpeg";
        case ImageFormat::Png: return "image/png";
        case ImageFormat::Gif: return "image/gif";
        case ImageFormat::Bmp: return "image/bmp";
        case ImageFormat::Tiff: return "image/tiff";
        case ImageFormat::WebP: return "image/webp";
        case ImageFormat::Avif: return "image/avif";
        case ImageFormat::Heif: return "image/heif";
        default: return {};
    }
}

TagRead read_mp4_ilst(const ByteSource& src, const Mp4Box& ilst, TextFallback fallback, const Limits& limits, Budget& budget, Diagnostics& diagnostics) {
    Reader r(src, fallback, limits, budget, diagnostics, TagType::Mp4Ilst, kIlstPath, ilst, false);
    for (const Mp4Box& b : ilst.children) {
        if (unusable(r, b)) continue;
        r.item(b, mp4_type_name(b.type));
    }
    return std::move(r.result());
}

TagRead read_mp4_mdta(const ByteSource& src, const Mp4Box* keys, const Mp4Box& ilst, TextFallback fallback, const Limits& limits, Budget& budget,
                      Diagnostics& diagnostics) {
    Reader r(src, fallback, limits, budget, diagnostics, TagType::Mp4Mdta, kMdtaPath, ilst, true);
    std::vector<std::string> names;   // the key of index i + 1
    if (keys != nullptr) {
        if (keys->problem != Mp4Problem::None) {
            if (mp4_problem_severity(keys->problem) == Severity::Warning) r.damaged();
        } else if (keys->payload.length < 8) {
            r.damaged();
            r.warn(keys->range.offset, "keys", "the keys box is shorter than its version, flags and entry count");
        } else {
            const HeldChunk held = read_held(src, keys->payload.offset, keys->payload.length, "the keys box", limits.max_tag_size, budget);   // held while the keys are read
            const Chunk& c = held.chunk;
            const std::byte* d = c.data.data();
            const uint64_t count = be_n(d + 4, 4);
            require_within(count, limits.max_items_per_tag, "the number of keys");
            size_t p = 8;
            while (names.size() < count) {
                if (c.data.size() - p < 8) {
                    r.damaged();
                    r.warn(keys->payload.offset + p, "keys", "the keys box holds " + std::to_string(names.size()) + " of the " + std::to_string(count) + " keys it announces");
                    break;
                }
                const uint64_t size = be_n(d + p, 4);
                if (size < 8 || size > c.data.size() - p) {
                    r.damaged();
                    r.warn(keys->payload.offset + p, "keys",
                           size < 8 ? "a key entry is smaller than its header (8 bytes)" : "a key entry runs past the keys box");
                    break;
                }
                const uint32_t ns = static_cast<uint32_t>(be_n(d + p + 4, 4));
                const std::span<const std::byte> value(d + p + 8, static_cast<size_t>(size) - 8);
                std::string key;
                if (ns == mp4_type("udta") && value.size() == 4) {
                    key = mp4_type_name(static_cast<uint32_t>(be_n(value.data(), 4)));
                    budget.memory.add(key.size());
                } else if (ns == mp4_type("udta")) {
                    key = decode_text_charged(value, Encoding::Latin1, TextFallback::Latin1, budget).utf8;
                    r.warn(keys->payload.offset + p, "keys", "a key of the namespace udta has " + std::to_string(value.size()) + " bytes instead of 4", Severity::Warning);
                } else {
                    DecodedText t = decode_text_charged(value, Encoding::Utf8, TextFallback::Latin1, budget);
                    if (t.replaced) r.warn(keys->payload.offset + p, "keys", "a key is not valid UTF-8: invalid bytes are replaced by U+FFFD");
                    if (ns == mp4_type("mdta")) {
                        key = std::move(t.utf8);
                    } else {
                        const std::string prefix = mp4_type_name(ns);
                        budget.memory.add(prefix.size() + 1 + t.utf8.size());   // the key made of both
                        key = prefix + ":" + t.utf8;
                    }
                    if (ns != mp4_type("mdta"))
                        r.warn(keys->payload.offset + p, "keys", "the key namespace " + mp4_type_name(ns) + " is not mdta or udta", Severity::Info);
                }
                budget.memory.add(memory_bytes<std::string>());   // the string object in the list
                names.push_back(std::move(key));
                p += static_cast<size_t>(size);
            }
        }
    }
    for (const Mp4Box& b : ilst.children) {
        if (unusable(r, b)) continue;
        if (b.type == 0 || b.type > names.size()) {
            const std::string key = "#" + std::to_string(b.type);
            r.warn(b.range.offset, key, b.type == 0 ? "the key index 0 is reserved: kept as an opaque item" : "the key index is past the keys box: kept as an opaque item");
            r.opaque(b, key);
            continue;
        }
        r.item(b, names[b.type - 1]);
    }
    return std::move(r.result());
}

}  // namespace ag4
