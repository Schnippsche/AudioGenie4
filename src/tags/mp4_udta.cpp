// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/mp4_udta.hpp"

#include "abi/guard.hpp"
#include "formats/mp4_movie.hpp"
#include "formats/tag_extents.hpp"
#include "tags/id3v2_frames.hpp"
#include "tags/mp4_meta.hpp"
#include "text/encoding.hpp"

#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

unsigned u8(std::byte b) { return static_cast<unsigned>(b); }
uint32_t be16(const std::byte* p) { return (u8(p[0]) << 8) | u8(p[1]); }
uint32_t be32(const std::byte* p) { return (u8(p[0]) << 24) | (u8(p[1]) << 16) | (u8(p[2]) << 8) | u8(p[3]); }

using Bytes = std::span<const std::byte>;

bool starts_with_bom(Bytes b) noexcept {
    return b.size() >= 2 && ((u8(b[0]) == 0xFE && u8(b[1]) == 0xFF) || (u8(b[0]) == 0xFF && u8(b[1]) == 0xFE));
}

// UTF-16 with a byte order mark, else UTF-8 (digest 6.1, 6.6, 7).
DecodedText decode_unicode(Bytes b, Encoding& used, Budget& budget) {
    used = starts_with_bom(b) ? Encoding::Utf16Bom : Encoding::Utf8;
    return decode_text_charged(b, used, TextFallback::Latin1, budget);
}

class Base {
public:
    Base(const ByteSource& src, const Limits& limits, Budget& budget, Diagnostics& diagnostics, TagType type, const char* path, const Mp4Box& udta)
        : src_(src), limits_(limits), budget_(budget), diag_(diagnostics), path_(path) {
        out_.tag.type = type;
        out_.tag.position = TagPosition::Inside;
        out_.tag.range = udta.range;
    }
    TagRead take() { return std::move(out_); }

protected:
    void warn(uint64_t at, const std::string& sub, std::string text, Severity severity = Severity::Warning) {
        diag_.add(severity, at, sub.empty() ? std::string(path_) : std::string(path_) + "/" + sub, std::move(text));
    }
    void damaged() { out_.tag.damaged = true; }

    // false: the box does not fit and has been taken note of; the children list goes on.
    bool usable(const Mp4Box& b) {
        if (b.problem == Mp4Problem::None) return true;
        if (mp4_problem_severity(b.problem) == Severity::Warning) damaged();
        return false;
    }

    void push(Item item, std::optional<PictureInfo> picture = std::nullopt) {
        std::vector<Item>& items = out_.tag.items;
        require_within(items.size() + 1, limits_.max_items_per_tag, "the number of items of the tag");
        if (picture) {
            picture->item_index = items.size();
            out_.pictures.push_back(std::move(*picture));
        }
        items.push_back(std::move(item));
    }

    // The payload of a box, held on budget.memory for as long as the returned buffer lives.
    HeldChunk payload(const Mp4Box& b) {
        return read_held(src_, b.payload.offset, b.payload.length, "a user data box", limits_.max_tag_size, budget_);
    }

    // A string the reader makes from constants or numbers (keys, languages, the text of a number): charged when it is made.
    std::string charged(std::string s) {
        budget_.memory.add(s.size());
        return s;
    }

    // A list of one text, made without copying it (an initializer list would copy).
    static std::vector<std::string> one(std::string s) {
        std::vector<std::string> v;
        v.push_back(std::move(s));
        return v;
    }

    const ByteSource& src_;
    const Limits& limits_;
    Budget& budget_;   // the strings of the items are charged to it before they are allocated (tag_memory counts none of them again)
    Diagnostics& diag_;
    const char* path_;
    TagRead out_;
};

// ---- QuickTime user data

class QtUdta : public Base {
public:
    using Base::Base;

    void run(std::span<const Mp4Box> children) {
        for (const Mp4Box& c : children) {
            if (!usable(c)) continue;
            if ((c.type >> 24) != 0xA9 || c.container) continue;
            records(c);
        }
    }

private:
    void records(const Mp4Box& c) {
        const std::string key = mp4_type_name(c.type);
        const HeldChunk held = payload(c);
        const std::vector<std::byte>& data = held.chunk.data;
        size_t p = 0;
        while (data.size() - p >= 4) {
            const size_t size = be16(data.data() + p);   // the length of the text alone (QTFF, FFmpeg), not of the record
            const uint16_t raw = static_cast<uint16_t>(be16(data.data() + p + 2));
            if (size > data.size() - p - 4) {
                damaged();
                warn(c.payload.offset + p, key, "a text record runs past the end of its item");
                return;
            }
            record(c, key, raw, Bytes(data.data() + p + 4, size), c.payload.offset + p + 4);
            p += 4 + size;
        }
        if (p < data.size())
            warn(c.payload.offset + p, key, std::to_string(data.size() - p) + " bytes behind the last text record", Severity::Info);
    }

    void record(const Mp4Box& c, const std::string& key, uint16_t raw, Bytes text, uint64_t text_offset) {
        const Mp4Language lang = mp4_language(raw);
        Item i;
        i.key = charged(key);
        i.raw = c.range;
        i.numbers = {raw};
        switch (lang.kind) {
            case Mp4LanguageKind::Iso:
                i.language = charged(lang.code);
                break;
            case Mp4LanguageKind::Macintosh:
                i.language = charged("mac:" + std::to_string(lang.mac));
                break;
            case Mp4LanguageKind::Unspecified:
                i.language = charged("mac:unspecified");
                break;
            case Mp4LanguageKind::Invalid:
                warn(text_offset - 2, key, "the language code 0x" + hex(raw) + " is not a packed ISO 639-2/T code: the text is read as UTF-8");
                break;
        }
        const bool mac = lang.kind == Mp4LanguageKind::Macintosh || lang.kind == Mp4LanguageKind::Unspecified;
        if (mac && !mp4_mac_roman_language(raw)) {
            const char* name = lang.kind == Mp4LanguageKind::Macintosh ? mp4_mac_language_name(raw) : nullptr;
            i.kind = ItemKind::Binary;
            i.payload = ByteRange{text_offset, text.size()};
            i.value_size = text.size();
            warn(text_offset - 2, key,
                 std::string("the Macintosh language ") + std::to_string(raw) + (name != nullptr ? std::string(" (") + name + ")" : std::string()) +
                     " is not written in Mac OS Roman: the text is kept as binary data");
            push(std::move(i));
            return;
        }
        DecodedText d;
        if (mac) {
            i.encoding = Encoding::MacRoman;
            d = decode_text_charged(text, Encoding::MacRoman, TextFallback::Latin1, budget_);
        } else {
            d = decode_unicode(text, i.encoding, budget_);
        }
        if (d.replaced) warn(text_offset - 2, key, "the text is not valid in its encoding: invalid sequences are replaced by U+FFFD");
        i.kind = ItemKind::Text;
        i.texts = one(std::move(d.utf8));
        push(std::move(i));
    }

    static std::string hex(unsigned v) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%04X", v);
        return buf;
    }
};

// ---- 3GPP asset boxes

// A string read from a body: UTF-8 or UTF-16 (byte order mark), NUL terminated.
struct Str {
    std::string utf8;
    Encoding encoding = Encoding::Utf8;
    bool present = true;       // bytes were there
    bool terminated = true;
    bool replaced = false;
};

Str read_string(Bytes b, size_t& p, Budget& budget) {
    Str s;
    if (p >= b.size()) {
        s.present = false;
        s.terminated = false;
        return s;
    }
    const Bytes rest = b.subspan(p);
    const bool wide = starts_with_bom(rest);
    size_t end = 0;
    s.terminated = false;
    if (wide) {
        while (end + 2 <= rest.size()) {
            if (u8(rest[end]) == 0 && u8(rest[end + 1]) == 0) {
                s.terminated = true;
                break;
            }
            end += 2;
        }
        if (!s.terminated) end = rest.size();
    } else {
        while (end < rest.size() && u8(rest[end]) != 0) ++end;
        s.terminated = end < rest.size();
    }
    DecodedText d = decode_unicode(rest.first(end), s.encoding, budget);
    s.utf8 = std::move(d.utf8);
    s.replaced = d.replaced;
    p += end + (s.terminated ? (wide ? 2 : 1) : 0);
    return s;
}

class Assets : public Base {
public:
    using Base::Base;

    void run(std::span<const Mp4Box> children) {
        for (const Mp4Box& c : children) {
            if (!usable(c) || c.container) continue;
            switch (c.type) {
                case mp4_type("titl"): case mp4_type("dscp"): case mp4_type("cprt"): case mp4_type("perf"): case mp4_type("auth"):
                case mp4_type("gnre"): case mp4_type("coll"): case mp4_type("rtng"): case mp4_type("clsf"): case mp4_type("kywd"):
                case mp4_type("loci"): case mp4_type("albm"): case mp4_type("yrrc"): case mp4_type("urat"): case mp4_type("thmb"):
                    box(c);
                    break;
                default:
                    break;
            }
        }
    }

private:
    struct Fail {};   // thrown inside box() when the fixed fields do not fit

    void opaque(const Mp4Box& c, const std::string& key) {
        Item i;
        i.key = charged(key);
        i.kind = ItemKind::Opaque;
        i.raw = c.range;
        push(std::move(i));
    }

    // The language of a 3GPP box: the packed code, "" (reported) if it is not one.
    std::string language(uint16_t raw, uint64_t at, const std::string& key) {
        const Mp4Language l = mp4_language(raw);
        if (l.kind == Mp4LanguageKind::Iso) return charged(l.code);
        warn(at, key, "the language code 0x" + hex(raw) + " is not a packed ISO 639-2/T code", Severity::Info);
        return {};
    }
    static std::string hex(unsigned v) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%04X", v);
        return buf;
    }

    // The string at `p`: reported if it is missing, not terminated or not valid; its encoding goes to `item`.
    std::string string_of(Bytes body, size_t& p, uint64_t body_offset, const std::string& key, Item& item) {
        const size_t at = p;
        Str s = read_string(body, p, budget_);
        if (!s.present) warn(body_offset + at, key, "a string is missing", Severity::Warning);
        else if (!s.terminated) warn(body_offset + at, key, "a string has no terminator: it runs to the end of the box");
        if (s.replaced) warn(body_offset + at, key, "a string is not valid in its encoding: invalid sequences are replaced by U+FFFD");
        item.encoding = s.encoding;
        return std::move(s.utf8);
    }

    void box(const Mp4Box& c) {
        const std::string key = mp4_type_name(c.type);
        const HeldChunk held = payload(c);
        const std::vector<std::byte>& data = held.chunk.data;
        if (data.size() < 4) {
            damaged();
            warn(c.range.offset, key, "the box is shorter than its version and flags");
            opaque(c, key);
            return;
        }
        if (u8(data[0]) != 0) {
            warn(c.range.offset, key, "the version " + std::to_string(u8(data[0])) + " is not defined (0): the box is not interpreted");
            opaque(c, key);
            return;
        }
        const Bytes body(data.data() + 4, data.size() - 4);
        const uint64_t body_offset = c.payload.offset + 4;
        Item i;
        i.key = charged(key);
        i.raw = c.range;
        try {
            item(c, key, body, body_offset, i);
        } catch (const Fail&) {
            damaged();
            warn(c.range.offset, key, "the box is too short for its fields (" + std::to_string(c.payload.length) + " bytes)");
            opaque(c, key);
        }
    }

    static void need(Bytes body, size_t p, size_t n) {
        if (body.size() < p || body.size() - p < n) throw Fail{};
    }

    void item(const Mp4Box& c, const std::string& key, Bytes body, uint64_t body_offset, Item& i) {
        size_t p = 0;
        switch (c.type) {
            case mp4_type("titl"): case mp4_type("dscp"): case mp4_type("cprt"): case mp4_type("perf"): case mp4_type("auth"):
            case mp4_type("gnre"): case mp4_type("coll"): {
                need(body, 0, 2);
                const uint16_t raw = static_cast<uint16_t>(be16(body.data()));
                i.language = language(raw, body_offset, key);
                i.numbers = {raw};
                p = 2;
                i.texts = one(string_of(body, p, body_offset, key, i));
                i.kind = ItemKind::Text;
                push(std::move(i));
                return;
            }
            case mp4_type("rtng"): {
                need(body, 0, 10);
                const uint16_t raw = static_cast<uint16_t>(be16(body.data() + 8));
                i.language = language(raw, body_offset + 8, key);
                i.numbers = {raw, be32(body.data()), be32(body.data() + 4)};
                p = 10;
                i.texts = one(string_of(body, p, body_offset, key, i));
                i.kind = ItemKind::Text;
                push(std::move(i));
                return;
            }
            case mp4_type("clsf"): {
                need(body, 0, 8);
                const uint16_t raw = static_cast<uint16_t>(be16(body.data() + 6));
                i.language = language(raw, body_offset + 6, key);
                i.numbers = {raw, be32(body.data()), be16(body.data() + 4)};
                p = 8;
                i.texts = one(string_of(body, p, body_offset, key, i));
                i.kind = ItemKind::Text;
                push(std::move(i));
                return;
            }
            case mp4_type("kywd"): {
                need(body, 0, 3);
                const uint16_t raw = static_cast<uint16_t>(be16(body.data()));
                i.language = language(raw, body_offset, key);
                i.numbers = {raw};
                i.kind = ItemKind::Text;
                const unsigned count = u8(body[2]);
                p = 3;
                for (unsigned k = 0; k < count; ++k) {
                    if (p >= body.size()) {
                        damaged();
                        warn(body_offset + p, key, "the box holds " + std::to_string(k) + " of the " + std::to_string(count) + " keywords it announces");
                        break;
                    }
                    const size_t size = u8(body[p]);
                    if (size > body.size() - p - 1) {
                        damaged();
                        warn(body_offset + p, key, "a keyword runs past the end of the box");
                        break;
                    }
                    size_t q = 0;
                    const Bytes word = body.subspan(p + 1, size);
                    Item scratch;
                    i.texts.push_back(string_of(word, q, body_offset + p + 1, key, scratch));
                    p += 1 + size;
                }
                push(std::move(i));
                return;
            }
            case mp4_type("loci"): {
                need(body, 0, 2);
                const uint16_t raw = static_cast<uint16_t>(be16(body.data()));
                i.language = language(raw, body_offset, key);
                p = 2;
                std::string name = string_of(body, p, body_offset, key, i);
                need(body, p, 13);
                const unsigned role = u8(body[p]);
                const auto s32 = [&](size_t at) { return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(be32(body.data() + at)))); };
                i.numbers = {raw, role, s32(p + 1), s32(p + 5), s32(p + 9)};
                p += 13;
                std::string astronomical = string_of(body, p, body_offset, key, i);
                std::string notes = string_of(body, p, body_offset, key, i);
                i.texts.push_back(std::move(name));
                i.texts.push_back(std::move(astronomical));
                i.texts.push_back(std::move(notes));
                i.kind = ItemKind::Text;
                push(std::move(i));
                return;
            }
            case mp4_type("albm"): {
                need(body, 0, 2);
                const uint16_t raw = static_cast<uint16_t>(be16(body.data()));
                i.language = language(raw, body_offset, key);
                i.numbers = {raw};
                p = 2;
                i.texts = one(string_of(body, p, body_offset, key, i));
                if (p < body.size()) {   // the optional track number: present iff bytes remain
                    const unsigned track = u8(body[p]);
                    i.numbers.push_back(track);
                    i.texts.push_back(charged(std::to_string(track)));
                }
                i.kind = ItemKind::Text;
                push(std::move(i));
                return;
            }
            case mp4_type("yrrc"): {
                need(body, 0, 2);
                const unsigned year = be16(body.data());
                i.numbers = {year};
                i.texts = one(charged(std::to_string(year)));
                i.kind = ItemKind::Number;
                push(std::move(i));
                return;
            }
            case mp4_type("urat"): {
                need(body, 0, 4);
                const unsigned rating = u8(body[3]);
                i.numbers = {rating};
                i.texts = one(charged(std::to_string(rating)));
                i.kind = ItemKind::Number;
                push(std::move(i));
                return;
            }
            case mp4_type("thmb"): {
                need(body, 0, 5);   // the format and at least one byte of image
                const ByteRange image{body_offset + 4, body.size() - 4};
                std::string mime = be32(body.data()) == mp4_type("jpeg") ? "image/jpeg" : mp4_image_mime(src_, image);
                i.kind = ItemKind::Picture;
                budget_.memory.add(2 * mime.size());   // the copies of the item and of the PictureInfo
                i.mime = mime;
                i.payload = image;
                i.value_size = image.length;
                i.numbers = {be32(body.data())};
                PictureInfo pic;
                pic.type = PictureType::Other;
                pic.mime = std::move(mime);
                pic.data = image;
                pic.size = image.length;
                push(std::move(i), std::move(pic));
                return;
            }
            default:
                throw Fail{};
        }
    }
};

}  // namespace

bool mp4_mac_roman_language(uint16_t code) noexcept {
    if (code <= 9 || code == 13 || code == 16 || code == 34 || code == 35 || code == 36 || code == 0x7FFF) return true;
    if (code == 81 || code == 82 || code == 83 || (code >= 88 && code <= 94)) return true;
    return (code >= 128 && code <= 134) || code == 138;
}

Mp4UserKind mp4_user_kind(uint32_t type) noexcept {
    if ((type >> 24) == 0xA9) return Mp4UserKind::QtText;
    switch (type) {
        case mp4_type("titl"): case mp4_type("dscp"): case mp4_type("cprt"): case mp4_type("perf"): case mp4_type("auth"): case mp4_type("gnre"):
        case mp4_type("coll"): case mp4_type("rtng"): case mp4_type("clsf"): case mp4_type("kywd"): case mp4_type("loci"): case mp4_type("albm"):
        case mp4_type("yrrc"): case mp4_type("urat"): case mp4_type("thmb"):
            return Mp4UserKind::Asset;
        default: return Mp4UserKind::Other;
    }
}

TagRead read_qt_udta(const ByteSource& src, const Mp4Box& udta, std::span<const Mp4Box> children, const Limits& limits, Budget& budget,
                     Diagnostics& diagnostics) {
    QtUdta r(src, limits, budget, diagnostics, TagType::Mp4Udta, "udta", udta);
    r.run(children);
    return r.take();
}

TagRead read_qt_udta(const ByteSource& src, const Mp4Box& udta, const Limits& limits, Budget& budget, Diagnostics& diagnostics) {
    return read_qt_udta(src, udta, std::span<const Mp4Box>(udta.children), limits, budget, diagnostics);
}

TagRead read_3gpp_assets(const ByteSource& src, const Mp4Box& udta, std::span<const Mp4Box> children, const Limits& limits, Budget& budget,
                         Diagnostics& diagnostics) {
    Assets r(src, limits, budget, diagnostics, TagType::Asset3gpp, "3gpp", udta);
    r.run(children);
    return r.take();
}

TagRead read_3gpp_assets(const ByteSource& src, const Mp4Box& udta, const Limits& limits, Budget& budget, Diagnostics& diagnostics) {
    return read_3gpp_assets(src, udta, std::span<const Mp4Box>(udta.children), limits, budget, diagnostics);
}

Id32Read read_id32(const ByteSource& src, const Mp4Box& id32, TextFallback fallback, const Limits& limits, Budget& budget,
                   Diagnostics& diagnostics) {
    Id32Read result;
    TagInstance& t = result.read.tag;
    t.type = TagType::Id3v2InContainer;
    t.position = TagPosition::Inside;
    t.range = ByteRange{id32.payload.offset, 0};
    const auto fail = [&](uint64_t at, std::string text) {
        t.damaged = true;
        diagnostics.add(Severity::Warning, at, "ID32", std::move(text));
        return std::move(result);
    };
    if (id32.payload.length < 6) return fail(id32.range.offset, "the ID32 box is shorter than its version, flags and language");
    std::array<std::byte, 6> head{};
    read_exact(src, id32.payload.offset, head);
    if (u8(head[0]) != 0) return fail(id32.range.offset, "the version " + std::to_string(u8(head[0])) + " of the ID32 box is not defined (0)");
    result.language_raw = static_cast<uint16_t>(be16(head.data() + 4));
    const Mp4Language lang = mp4_language(result.language_raw);
    if (lang.kind == Mp4LanguageKind::Iso) result.language = lang.code;
    else diagnostics.add(Severity::Info, id32.payload.offset + 4, "ID32", "the language code is not a packed ISO 639-2/T code");

    const uint64_t tag_offset = id32.payload.offset + 6;
    const uint64_t available = id32.payload.length - 6;
    t.range = ByteRange{tag_offset, available};   // an empty tag that fails keeps the bytes of the box behind the language
    const Chunk header = read_chunk(src, tag_offset, 32);
    TagKind kind = TagKind::Ape;
    const std::optional<uint64_t> length = leading_tag_length(header.data, &kind);
    if (!length || kind != TagKind::Id3v2) return fail(tag_offset, "the ID32 box does not hold an ID3v2 tag");
    // as for the tags of a file (find_tag_extents): a tag whose declared size does not fit is not used
    if (*length > available) return fail(tag_offset, "the ID3v2 tag runs past the end of the ID32 box: it is not read");
    try {
        Id3v2Read r = read_id3v2(src, tag_offset, *length, fallback, limits, budget, diagnostics);
        result.read.tag = std::move(r.tag);
        result.read.pictures = std::move(r.pictures);
    } catch (const Failure& e) {
        if (e.status() != AG4_INVALID_STRUCTURE) throw;
        return fail(tag_offset, std::string("the ID3v2 tag cannot be read: ") + e.what());
    }
    result.read.tag.type = TagType::Id3v2InContainer;
    result.read.tag.position = TagPosition::Inside;
    return result;
}

}  // namespace ag4
