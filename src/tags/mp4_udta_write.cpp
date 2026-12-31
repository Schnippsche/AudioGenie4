// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/mp4_udta_write.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/mp4_box.hpp"
#include "formats/mp4_movie.hpp"
#include "tags/fields_write.hpp"
#include "tags/mp4_data_atom.hpp"
#include "tags/mp4_udta.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <utility>
#include <variant>

namespace ag4 {
namespace {

using namespace mp4w;

constexpr uint16_t kUnd = 0x55C4;           // "und"
constexpr uint16_t kMacUnspecified = 0x7FFF;
constexpr size_t kMaxText = 0xFFFF, kMaxKeyword = 254, kMaxKeywords = 255;

constexpr uint32_t kAlbm = mp4_type("albm"), kRtng = mp4_type("rtng"), kClsf = mp4_type("clsf"), kLoci = mp4_type("loci"), kKywd = mp4_type("kywd"), kYrrc = mp4_type("yrrc"),
                   kUrat = mp4_type("urat"), kThmb = mp4_type("thmb");

bool is_qt(TagType t) { return t == TagType::Mp4Udta; }
const char* name_of(TagType t) { return is_qt(t) ? "the QuickTime user data" : "the 3GPP boxes"; }

// ---- keys and languages

std::optional<uint32_t> user_type(TagType type, std::string_view key) {
    const std::optional<uint32_t> t = type_of_key(key);
    if (!t || mp4_user_kind(*t) != (is_qt(type) ? Mp4UserKind::QtText : Mp4UserKind::Asset)) return std::nullopt;
    return t;
}
uint32_t require_key(TagType type, const std::string& key) {
    if (const std::optional<uint32_t> t = user_type(type, key)) return *t;
    throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" is no key of " + (is_qt(type) ? "QuickTime user data: \xC2\xA9 and three characters" : "the 3GPP boxes: titl, dscp, cprt, perf, auth, gnre, coll, rtng, clsf, kywd, loci, albm, yrrc, urat or thmb"));
}

// Where the language stands in the body of a 3GPP box; nothing for a box without one.
std::optional<size_t> language_at(uint32_t type) {
    if (type == kYrrc || type == kUrat || type == kThmb) return std::nullopt;
    return type == kRtng ? 8 : type == kClsf ? 6 : 0;
}

bool is_mac(uint16_t code) { return code < 0x400 || code == kMacUnspecified; }

std::string shown_language(TagType type, uint16_t code) {   // as the readers show it
    const Mp4Language l = mp4_language(code);
    if (l.kind == Mp4LanguageKind::Iso) return l.code;
    if (!is_qt(type)) return {};
    if (l.kind == Mp4LanguageKind::Macintosh) return "mac:" + std::to_string(l.mac);
    return l.kind == Mp4LanguageKind::Unspecified ? "mac:unspecified" : "";
}

// The code of a language named in a call; nothing for "".
std::optional<uint16_t> parse_language(TagType type, uint32_t box, const std::string& language) {
    if (language.empty()) return std::nullopt;
    if (!is_qt(type) && !language_at(box)) throw Failure(AG4_INVALID_ARGUMENT, "the box " + mp4_type_name(box) + " has no language");
    if (language.size() == 3 && std::all_of(language.begin(), language.end(), [](char c) { return c >= 'a' && c <= 'z'; })) {
        unsigned code = 0;
        for (const char c : language) code = code << 5 | static_cast<unsigned>(c - 0x60);
        return static_cast<uint16_t>(code);
    }
    if (is_qt(type) && language == "mac:unspecified") return kMacUnspecified;
    if (is_qt(type) && language.starts_with("mac:")) {
        const std::string_view digits = std::string_view(language).substr(4);
        unsigned code = 0;
        if (all_digits(digits) && digits.size() <= 4 && (digits.size() == 1 || digits[0] != '0')) {
            for (const char c : digits) code = code * 10 + static_cast<unsigned>(c - '0');
            if (code < 0x400) return static_cast<uint16_t>(code);
        }
    }
    throw Failure(AG4_INVALID_ARGUMENT, "\"" + language + "\" is no language: three small letters" + (is_qt(type) ? ", mac:<number> or mac:unspecified" : ""));
}

// ---- the tag

struct Entry {   // a record of a QuickTime text item, or the content of a 3GPP box
    std::vector<uint64_t> ids;
    ItemKind kind = ItemKind::Text;
    uint16_t code = 0;   // the language as stored
    Bytes body;          // the text of the record; the body behind version and flags
};

struct Box {
    uint32_t type = 0;
    std::string key;
    uint64_t header = 8;
    std::vector<Entry> entries;
    Bytes tail;   // of a QuickTime text item: up to 3 bytes behind the last record
    Bytes raw;    // as it is stored; empty once it was changed
};

struct Dropped {
    uint64_t id = 0;
    std::string key;
};

struct State {
    TagType type = TagType::Mp4Udta;
    std::vector<Box> boxes;
    std::vector<Dropped> dropped;     // the IDs a field change of this set took
    std::vector<uint64_t> withdrawn;  // the IDs of the pictures added and removed again in this set
    Bytes original;
    Mp4UserDataBuilt out;
};

bool has_id(const std::vector<uint64_t>& ids, uint64_t id) { return id != 0 && std::find(ids.begin(), ids.end(), id) != ids.end(); }

struct Place {
    size_t box = 0, entry = 0;
};

std::optional<Place> find_live(const State& s, uint64_t id) {
    for (size_t b = 0; b < s.boxes.size(); ++b)
        for (size_t e = 0; e < s.boxes[b].entries.size(); ++e)
            if (has_id(s.boxes[b].entries[e].ids, id)) return Place{b, e};
    return std::nullopt;
}

const Dropped* find_dropped(const State& s, uint64_t id) {
    for (const Dropped& d : s.dropped)
        if (id != 0 && d.id == id) return &d;
    return nullptr;
}

Place require_id(const State& s, uint64_t id) {
    if (const std::optional<Place> p = find_live(s, id)) return *p;
    if (const Dropped* d = find_dropped(s, id)) throw Failure(AG4_UNSUPPORTED, "the item " + d->key + " was removed by a field change in this set of changes: a text call cannot change it");
    throw Failure(AG4_INTERNAL, "the change names an item that the user data do not hold");
}

// The first item of the key, or the first one in this language.
std::optional<Place> find_item(const State& s, uint32_t type, std::optional<uint16_t> code) {
    for (size_t b = 0; b < s.boxes.size(); ++b)
        for (size_t e = 0; s.boxes[b].type == type && e < s.boxes[b].entries.size(); ++e)
            if (!code || (s.boxes[b].entries[e].kind != ItemKind::Opaque && s.boxes[b].entries[e].code == *code)) return Place{b, e};
    return std::nullopt;
}

void take_id(State& s, Entry& e, uint64_t id) {
    if (id == 0) return;
    std::erase_if(s.dropped, [&](const Dropped& d) { return d.id == id; });
    if (!has_id(e.ids, id)) e.ids.push_back(id);
}

// ---- values

void check_length(const std::string& key, size_t size) {
    if (size > kMaxText) throw Failure(AG4_VALUE_TOO_LARGE, "the text of " + key + " has " + std::to_string(size) + " bytes: a record holds " + std::to_string(kMaxText) + " at most");
}
void check_terminable(const std::string& key, std::string_view text) {
    if (text.find('\0') != std::string_view::npos) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the box " + key + " cannot hold a zero byte in its text, which ends there");
}
void check_keyword(std::string_view text) {
    if (text.size() > kMaxKeyword) throw Failure(AG4_VALUE_TOO_LARGE, "a keyword of kywd has " + std::to_string(kMaxKeyword) + " bytes at most");
}
Bytes keyword(std::string_view text) {
    check_keyword(text);
    Bytes b;
    put_be(b, text.size() + 1, 1);
    put(b, text_bytes(text));
    b.push_back(std::byte{0});
    return b;
}
[[noreturn]] void needs_bytes(const std::string& key) {
    throw Failure(AG4_UNSUPPORTED, "a new box " + key + " has further fields that a text does not give: ag4_set_item_bytes makes it");
}
[[noreturn]] void too_short(const std::string& key) { throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the bytes are too short for the fields of " + key + ": they would read as a damaged box"); }

// Where the string at `at` ends, its terminator included, as the reader takes it.
size_t string_end(std::span<const std::byte> b, size_t at) {
    const bool wide = b.size() - at >= 2 && (be(b, at, 2) == 0xFEFF || be(b, at, 2) == 0xFFFE);
    for (size_t p = at; p + (wide ? 2 : 1) <= b.size(); p += wide ? 2 : 1)
        if (be(b, p, wide ? 2 : 1) == 0) return p + (wide ? 2 : 1);
    return b.size();
}

// S25: the bytes of a 3GPP box as the reader needs them.
void check_body(uint32_t type, const std::string& key, std::span<const std::byte> b) {
    const size_t least = type == kRtng ? 10 : type == kClsf ? 8 : type == kKywd ? 3 : type == kUrat ? 4 : type == kThmb ? 5 : 2;
    if (b.size() < least) too_short(key);
    if (type == kLoci && b.size() - string_end(b, 2) < 13) too_short(key);
    if (type != kKywd) return;
    size_t at = 3;
    for (uint64_t n = be(b, 2, 1); n > 0; --n) {
        if (at >= b.size() || be(b, at, 1) > b.size() - at - 1) too_short(key);
        at += 1 + static_cast<size_t>(be(b, at, 1));
    }
}

ItemKind kind_of(TagType type, uint32_t box, uint16_t code) {
    if (is_qt(type)) return is_mac(code) && !mp4_mac_roman_language(code) ? ItemKind::Binary : ItemKind::Text;
    return box == kThmb ? ItemKind::Picture : box == kYrrc || box == kUrat ? ItemKind::Number : ItemKind::Text;
}

Entry entry_of_bytes(TagType type, uint32_t box, const std::string& key, const Bytes& bytes) {
    Entry e;
    if (is_qt(type)) {
        if (bytes.size() < 2) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the bytes of " + key + " begin with the 2 bytes of the language code");
        check_length(key, bytes.size() - 2);
        e.code = static_cast<uint16_t>(be(bytes, 0, 2));
        e.body.assign(bytes.begin() + 2, bytes.end());
    } else {
        check_body(box, key, bytes);
        if (const std::optional<size_t> at = language_at(box)) e.code = static_cast<uint16_t>(be(bytes, *at, 2));
        e.body = bytes;
    }
    e.kind = kind_of(type, box, e.code);
    return e;
}

// A record of a QuickTime text item (S22).  `code`: the language the caller named.  `became_und`: the text did not fit the old language.
Entry qt_text(const std::string& key, const Entry* old, std::optional<uint16_t> code, const std::string& text, bool& became_und) {
    Entry e;
    e.code = code ? *code : old ? old->code : kUnd;
    if (is_mac(e.code)) {
        std::optional<Bytes> mac = mp4_mac_roman_language(e.code) ? encode_mac_roman(text) : std::nullopt;
        if (!mac && code)
            throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the item " + key + " cannot hold the text in the language " + shown_language(TagType::Mp4Udta, e.code) + ": " +
                                                           (mp4_mac_roman_language(e.code) ? "Mac OS Roman lacks one of its characters" : "only the Macintosh languages in Mac OS Roman are written from a text"));
        if (mac) {
            check_length(key, mac->size());
            e.body = *std::move(mac);
            return e;
        }
        e.code = kUnd;
        became_und = true;
    }
    check_length(key, text.size());
    e.body = text_bytes(text);
    return e;
}

// The body of a 3GPP box with another text (S24).
Entry asset_text(uint32_t box, const std::string& key, const Entry* old, std::optional<uint16_t> code, const std::string& text) {
    if (old && old->kind == ItemKind::Opaque) old = nullptr;
    Entry e;
    e.kind = kind_of(TagType::Asset3gpp, box, 0);
    if (box == kThmb) throw Failure(AG4_UNSUPPORTED, "the box thmb holds a picture, not text");
    if (box == kYrrc || box == kUrat) {
        if (box == kUrat) put_be(e.body, 0, 3);
        put(e.body, integer(key, text, false, box == kYrrc ? 2 : 1));
        return e;
    }
    check_terminable(key, text);
    const size_t fixed = *language_at(box) + 2;
    if (!old && (box == kRtng || box == kClsf || box == kLoci)) needs_bytes(key);
    if (old) e.body.assign(old->body.begin(), old->body.begin() + static_cast<std::ptrdiff_t>(fixed));
    else put_be(e.body, code.value_or(kUnd), 2);
    e.code = static_cast<uint16_t>(be(e.body, fixed - 2, 2));
    if (box == kKywd) {
        put_be(e.body, 1, 1);
        put(e.body, keyword(text));
        return e;
    }
    put(e.body, text_bytes(text));
    e.body.push_back(std::byte{0});
    if (old && (box == kAlbm || box == kLoci)) put(e.body, std::span<const std::byte>(old->body).subspan(string_end(old->body, fixed)));
    return e;
}

Entry encode(State& s, uint32_t box, const std::string& key, const Entry* old, std::optional<uint16_t> code, const std::string& text, bool& became_und) {
    return is_qt(s.type) ? qt_text(key, old, code, text, became_und) : asset_text(box, key, old, code, text);
}

// ---- changes

void set_entry(State& s, Place p, Entry now) {
    Box& b = s.boxes[p.box];
    Entry& e = b.entries[p.entry];
    now.ids = std::move(e.ids);
    if (e.kind == ItemKind::Opaque || now.code != e.code || now.body != e.body) b.raw.clear();   // else as the request wants it already
    e = std::move(now);
}

// A new item: a record in the box of the key, or a box at the end of the run.
Place add_entry(State& s, uint32_t type, const std::string& key, Entry e) {
    if (is_qt(s.type))
        for (size_t b = 0; b < s.boxes.size(); ++b)
            if (s.boxes[b].type == type) {
                s.boxes[b].raw.clear();
                s.boxes[b].entries.push_back(std::move(e));
                return Place{b, s.boxes[b].entries.size() - 1};
            }
    Box b;
    b.type = type;
    b.key = key;
    b.entries.push_back(std::move(e));
    s.boxes.push_back(std::move(b));
    return Place{s.boxes.size() - 1, 0};
}

void tell_und(State& s, const std::string& key, std::string was) {
    s.out.infos.push_back("the text of " + key + " cannot be written in the language " + std::move(was) + ": the record is UTF-8 of the language und now");
}

// A text over an item that is there.  A record must not become a second one of the language und (`alone`: the others go).
void replace_text(State& s, Place p, std::optional<uint16_t> code, const std::string& text, bool alone) {
    const Box& b = s.boxes[p.box];
    const Entry& old = b.entries[p.entry];
    bool became_und = false;
    Entry now = encode(s, b.type, b.key, &old, code, text, became_und);
    if (became_und) {
        for (const Box& other : s.boxes)
            for (const Entry& e : other.entries)
                if (!alone && other.type == b.type && &e != &old && e.code == kUnd)
                    not_representable(b.key, text, "it does not fit the language " + shown_language(s.type, old.code) + ", and a text of the language und is there already");
        tell_und(s, b.key, shown_language(s.type, old.code));
    }
    set_entry(s, p, std::move(now));
}

// Others of the same key and language stay as they are.
void tell_further(State& s, Place p) {
    const Box& b = s.boxes[p.box];
    const Entry& chosen = b.entries[p.entry];
    for (const Box& other : s.boxes)
        for (const Entry& e : other.entries)
            if (&e != &chosen && other.type == b.type && e.code == chosen.code && (e.kind == ItemKind::Opaque) == (chosen.kind == ItemKind::Opaque)) {
                s.out.warnings.push_back("further values of " + b.key + " in the same language stay: other programs may show one of them");
                return;
            }
}

void set_by_key(State& s, const ItemChange& c) {
    const uint32_t type = require_key(s.type, c.key);
    const std::string key = mp4_type_name(type);
    std::optional<Place> p = find_live(s, c.target);
    const bool by_key = !p;
    if (c.op == ItemOp::SetBytes) {
        Entry e = entry_of_bytes(s.type, type, key, bytes_of(c));
        const bool one_alone = !is_qt(s.type) && !language_at(type);   // the key alone names it, also one that is not read
        if (!p) p = find_item(s, type, one_alone ? std::nullopt : std::optional<uint16_t>(e.code));
        if (p && by_key) tell_further(s, *p);
        if (p) set_entry(s, *p, std::move(e));
        else p = add_entry(s, type, key, std::move(e));
    } else {
        const std::optional<uint16_t> code = parse_language(s.type, type, c.language);
        if (!p) p = find_item(s, type, code);
        if (p && by_key) tell_further(s, *p);
        bool became_und = false;
        if (p) replace_text(s, *p, code, c.text, false);
        else p = add_entry(s, type, key, encode(s, type, key, nullptr, code, c.text, became_und));
    }
    take_id(s, s.boxes[p->box].entries[p->entry], c.target);
}

// A mapped field: one record of the key stays, with the text and in its language, or none.
void apply_entry(State& s, const ItemChange& c) {
    bool keep = c.op == ItemOp::SetEntry;
    for (Box& b : s.boxes) {
        if (b.key != c.key) continue;
        std::vector<Entry> entries;
        for (Entry& e : b.entries) {
            if (e.kind != ItemKind::Opaque && !keep) {
                for (const uint64_t id : e.ids) s.dropped.push_back(Dropped{id, b.key});
                b.raw.clear();
                continue;
            }
            if (e.kind != ItemKind::Opaque) keep = false;
            entries.push_back(std::move(e));
        }
        b.entries = std::move(entries);
    }
    std::erase_if(s.boxes, [&](const Box& b) { return b.key == c.key && b.entries.empty() && b.raw.empty(); });   // the last record takes the box with it
    if (c.op == ItemOp::RemoveEntry) return;
    ItemChange set = c;   // of the one record that is left, or a new one
    set.op = ItemOp::SetText;
    set_by_key(s, set);
}

void apply_item(State& s, const ItemChange& c) {
    if (c.op != ItemOp::AddPicture && std::find(s.withdrawn.begin(), s.withdrawn.end(), c.target) != s.withdrawn.end()) return;
    switch (c.op) {
        case ItemOp::SetText:
        case ItemOp::SetBytes: set_by_key(s, c); return;
        case ItemOp::AppendText: {
            const Place p = require_id(s, c.target);
            Box& b = s.boxes[p.box];
            Entry& e = b.entries[p.entry];
            if (b.type != kKywd || e.kind != ItemKind::Text)
                throw Failure(AG4_UNSUPPORTED, "the item " + b.key + " has one text per language: only the keywords of kywd take a further value");
            check_terminable(b.key, c.text);
            const uint64_t count = be(e.body, 2, 1);
            if (count == kMaxKeywords) throw Failure(AG4_VALUE_TOO_LARGE, "the box kywd holds " + std::to_string(kMaxKeywords) + " keywords, which is the most it can");
            const Bytes more = keyword(c.text);
            size_t end = 3;   // behind the last keyword: what follows is no part of the list
            for (uint64_t n = count; n > 0; --n) end += 1 + static_cast<size_t>(be(e.body, end, 1));
            e.body.resize(end);
            put(e.body, more);
            e.body[2] = static_cast<std::byte>(count + 1);
            b.raw.clear();
            return;
        }
        case ItemOp::ReplaceText: replace_text(s, require_id(s, c.target), std::nullopt, c.text, false); return;
        case ItemOp::SetEntry:
        case ItemOp::RemoveEntry: apply_entry(s, c); return;
        case ItemOp::Remove: {
            const std::optional<Place> p = find_live(s, c.target);
            if (!p) {
                if (find_dropped(s, c.target)) return;   // a field change of this set took it already
                throw Failure(AG4_INTERNAL, "the change names an item that the user data do not hold");
            }
            Box& b = s.boxes[p->box];
            b.entries.erase(b.entries.begin() + static_cast<std::ptrdiff_t>(p->entry));
            b.raw.clear();
            if (b.entries.empty()) s.boxes.erase(s.boxes.begin() + static_cast<std::ptrdiff_t>(p->box));   // the last record takes the box with it
            return;
        }
        case ItemOp::AddPicture: {
            if (c.withdrawn) {
                s.withdrawn.push_back(c.target);
                return;
            }
            if (is_qt(s.type) || c.key != "thmb" || bytes_of(c).empty() || c.picture.format != ImageFormat::Jpeg || c.picture.type != PictureType::Other || !c.description.empty())
                throw Failure(AG4_INTERNAL, "a picture change without its image, or with what thmb cannot hold");
            Entry e;
            e.kind = ItemKind::Picture;
            put_be(e.body, mp4_type("jpeg"), 4);
            put(e.body, bytes_of(c));
            const Place p = add_entry(s, kThmb, "thmb", std::move(e));
            take_id(s, s.boxes[p.box].entries[p.entry], c.target);
            return;
        }
    }
    throw Failure(AG4_INTERNAL, "an unknown item operation");
}

// Every box of the type goes, but `keep`.  Whether one was there with an item.
bool drop_type(State& s, uint32_t type, std::optional<size_t> keep = std::nullopt) {
    bool any = false;
    std::vector<Box> rest;
    for (size_t i = 0; i < s.boxes.size(); ++i) {
        Box& b = s.boxes[i];
        if (b.type != type || i == keep) {
            rest.push_back(std::move(b));
            continue;
        }
        any = any || !b.entries.empty();
        for (const Entry& e : b.entries)
            for (const uint64_t id : e.ids) s.dropped.push_back(Dropped{id, b.key});
    }
    s.boxes = std::move(rest);
    return any;
}

// The optional byte behind the title of an album box (TS 26.244, 8.2): the track number.
std::optional<uint8_t> album_track(const Entry& e) {
    if (e.kind == ItemKind::Opaque) return std::nullopt;
    const size_t at = string_end(e.body, 2);
    return at < e.body.size() ? std::optional<uint8_t>(std::to_integer<uint8_t>(e.body[at])) : std::nullopt;
}

std::optional<uint8_t> album_track(const State& s) {   // that of the first box which has one, as the reader takes it
    for (const Box& b : s.boxes)
        for (const Entry& e : b.entries)
            if (b.type == kAlbm)
                if (const std::optional<uint8_t> n = album_track(e)) return n;
    return std::nullopt;
}

void set_album_track(Box& b, std::optional<uint8_t> number) {
    Entry& e = b.entries.front();
    if (e.kind == ItemKind::Opaque || album_track(e) == number) return;
    const size_t at = string_end(e.body, 2);
    b.raw.clear();
    if (!number) {
        e.body.resize(at);
        return;
    }
    if (at < e.body.size()) {
        e.body[at] = static_cast<std::byte>(*number);
        return;
    }
    const size_t unit = e.body.size() >= 4 && (be(e.body, 2, 2) == 0xFEFF || be(e.body, 2, 2) == 0xFFFE) ? 2 : 1;
    if (unit == 2 && e.body.size() % 2 != 0) e.body.pop_back();   // half a character
    if (e.body.size() < 2 + unit || be(e.body, e.body.size() - unit, static_cast<int>(unit)) != 0) e.body.resize(e.body.size() + unit);   // the title had no terminator
    e.body.push_back(static_cast<std::byte>(*number));
}

// The track number is the same in every language: every album box has it.  Without one a box with an empty title holds it, which reads as no album.
void apply_album_track(State& s, const std::optional<std::string>& value) {
    const std::optional<uint8_t> number = value ? std::optional<uint8_t>(std::to_integer<uint8_t>(integer("albm", *value, false, 1).front())) : std::nullopt;
    const auto readable = [](const Box& b) { return b.type == kAlbm && b.entries.front().kind != ItemKind::Opaque; };
    if (number && std::none_of(s.boxes.begin(), s.boxes.end(), readable)) {
        if (const std::optional<Place> p = find_item(s, kAlbm, std::nullopt)) {
            replace_text(s, *p, std::nullopt, {}, true);
        } else {
            bool became_und = false;
            add_entry(s, kAlbm, "albm", encode(s, kAlbm, "albm", nullptr, std::nullopt, {}, became_und));
        }
    }
    std::vector<Box> rest;
    for (Box& b : s.boxes) {
        const bool had = readable(b) && album_track(b.entries.front()).has_value();
        if (readable(b)) set_album_track(b, number);
        const Bytes& body = b.entries.front().body;
        const bool empty = had && !number && (body.size() <= 3 || (body.size() == 6 && be(body, 4, 2) == 0));   // neither a title (a byte order mark alone is none) nor a number
        if (!empty) {
            rest.push_back(std::move(b));
            continue;
        }
        for (const uint64_t id : b.entries.front().ids) s.dropped.push_back(Dropped{id, b.key});
    }
    s.boxes = std::move(rest);
}

// S35: one text in the first item of the field that is there, or in a new one of its first key; its other items go, the further languages too.
void apply_field(State& s, Field field, const std::optional<std::string>& wanted) {
    mp4_check_user_field(s.type, field, wanted ? &*wanted : nullptr);
    if (!is_qt(s.type) && field == Field::Track) {
        apply_album_track(s, wanted);
        return;
    }
    // the track number stands in the album box: it stays when the title changes or goes
    const std::optional<uint8_t> number = !is_qt(s.type) && field == Field::Album ? album_track(s) : std::nullopt;
    const std::optional<std::string> value = !wanted && number ? std::optional<std::string>(std::string()) : wanted;
    std::vector<uint32_t> types;
    for (const std::string& key : mp4_user_field_keys(s.type, field)) types.push_back(require_key(s.type, key));
    std::optional<Place> p;
    for (const uint32_t t : types)
        if (!p) p = find_item(s, t, std::nullopt);
    const uint32_t kept = p ? s.boxes[p->box].type : types.front();
    const std::string key = mp4_type_name(kept);
    for (const uint32_t t : types) {
        if (t == kept || !drop_type(s, t) || !value) continue;
        s.out.infos.push_back("the item " + mp4_type_name(t) + " was removed: it holds the field " + field_name(field) + " beside " + key);
    }
    if (!value) {
        drop_type(s, kept);
        return;
    }
    p = find_item(s, kept, std::nullopt);
    bool became_und = false;
    if (p) replace_text(s, *p, std::nullopt, *value, true);
    else p = add_entry(s, kept, key, encode(s, kept, key, nullptr, std::nullopt, *value, became_und));
    Box& b = s.boxes[p->box];
    bool further = b.entries.size() > 1;
    if (further) {
        for (size_t e = 0; e < b.entries.size(); ++e)
            if (e != p->entry)
                for (const uint64_t id : b.entries[e].ids) s.dropped.push_back(Dropped{id, key});
        Entry only = std::move(b.entries[p->entry]);
        b.entries.clear();
        b.entries.push_back(std::move(only));
        b.raw.clear();
    }
    if (number) set_album_track(b, number);
    further = drop_type(s, kept, p->box) || further;
    if (further) s.out.infos.push_back("the further texts of " + key + " were removed: the field " + field_name(field) + " is all of them");
}

// ---- the boxes of the file

void load(State& s, const TagInstance& tag, const ByteSource& src, const Limits& limits) {
    if (tag.damaged) throw Failure(AG4_UNSUPPORTED, std::string(name_of(s.type)) + " are damaged: they can be removed, not changed");
    require_within(tag.range.length, limits.max_tag_size, "the user data");
    const Chunk chunk = read_chunk(src, tag.range.offset, static_cast<size_t>(tag.range.length));
    const std::span<const std::byte> d = chunk.data;
    const auto wrong = [&] { return Failure(AG4_INTERNAL, "the items of the model are not those of the user data", static_cast<int64_t>(tag.range.offset)); };
    if (d.size() != tag.range.length) throw wrong();
    s.original.assign(d.begin(), d.end());
    const std::vector<Item>& items = tag.items;
    size_t next = 0, at = 0;
    for (const RawBox& r : raw_boxes(d, 0, d.size())) {
        at = r.end;
        Box b;
        b.type = r.type;
        b.key = mp4_type_name(r.type);
        b.header = r.header;
        b.raw.assign(d.begin() + static_cast<std::ptrdiff_t>(r.at), d.begin() + static_cast<std::ptrdiff_t>(r.end));
        const std::span<const std::byte> payload = d.subspan(r.at + r.header, r.end - r.at - r.header);
        const auto item = [&]() -> const Item& {
            if (next == items.size() || items[next].raw.offset != tag.range.offset + r.at) throw wrong();
            return items[next++];
        };
        const auto push = [&](const Item& i, uint16_t code, std::span<const std::byte> body) {
            Entry e;
            if (i.id != 0) e.ids.push_back(i.id);
            e.kind = i.kind;
            e.code = code;
            e.body.assign(body.begin(), body.end());
            b.entries.push_back(std::move(e));
        };
        if (is_qt(s.type)) {
            size_t p = 0;
            while (payload.size() - p >= 4) {
                const size_t size = static_cast<size_t>(be(payload, p, 2));
                if (size > payload.size() - p - 4) throw wrong();
                push(item(), static_cast<uint16_t>(be(payload, p + 2, 2)), payload.subspan(p + 4, size));
                p += 4 + size;
            }
            b.tail.assign(payload.begin() + static_cast<std::ptrdiff_t>(p), payload.end());
        } else {
            const Item& i = item();
            if (i.kind != ItemKind::Opaque && payload.size() < 6) throw wrong();
            const std::span<const std::byte> body = payload.subspan(std::min<size_t>(payload.size(), 4));
            const std::optional<size_t> language = i.kind == ItemKind::Opaque ? std::nullopt : language_at(r.type);
            push(i, language ? static_cast<uint16_t>(be(body, *language, 2)) : uint16_t{0}, body);
        }
        s.boxes.push_back(std::move(b));
    }
    if (next != items.size() || at != d.size()) throw wrong();
}

Bytes box_of(TagType type, const Box& b) {
    if (!b.raw.empty()) return b.raw;
    Bytes payload;
    if (is_qt(type)) {
        for (const Entry& e : b.entries) {
            put_be(payload, e.body.size(), 2);
            put_be(payload, e.code, 2);
            put(payload, e.body);
        }
        put(payload, b.tail);
    } else {
        payload.resize(4);
        put(payload, b.entries.front().body);
    }
    return box_bytes(b.type, payload, b.header);
}

State apply_changes(TagType type, const TagInstance* tag, const Mp4SourceOf& source, const std::vector<TagChange>& changes, const Limits& limits) {
    if (type != TagType::Mp4Udta && type != TagType::Asset3gpp) throw Failure(AG4_INTERNAL, "a tag type this codec does not write");
    State s;
    s.type = type;
    if (tag) load(s, *tag, source(), limits);
    for (const TagChange& change : changes) {
        if (const FieldEdit* f = std::get_if<FieldEdit>(&change)) apply_field(s, f->field, f->value);
        else if (const ItemChange* c = std::get_if<ItemChange>(&change)) apply_item(s, *c);
        else throw Failure(AG4_INTERNAL, "general fields are not resolved into user data");
    }
    return s;
}

// The boxes as built are read again: a run that reads as damaged or with another number of items is a fault of this code and never written.
void check_built(const State& s, uint64_t count, const Limits& limits) {
    const MemorySource src(s.out.boxes);
    Budget budget(limits);
    const Mp4Walk walk = walk_boxes(src, {0, src.size()}, 0, 0, limits, budget);
    Mp4Box all;
    all.range = all.payload = {0, src.size()};
    Diagnostics ignored;
    const TagRead r = is_qt(s.type) ? read_qt_udta(src, all, walk.boxes, limits, budget, ignored) : read_3gpp_assets(src, all, walk.boxes, limits, budget, ignored);
    if (r.tag.damaged || r.tag.items.size() != count || walk.boxes.size() != s.boxes.size()) throw Failure(AG4_INTERNAL, "the new user data do not read back as they were planned");
}

}  // namespace

bool mp4_valid_user_key(TagType type, std::string_view key) { return user_type(type, key).has_value(); }

void mp4_check_user_data_item(TagType type, const std::string& key, const std::string& language, const std::string* text) {
    const uint32_t box = require_key(type, key);
    const std::optional<uint16_t> code = parse_language(type, box, language);
    if (!text) return;
    bool became_und = false;
    if (is_qt(type)) (void)qt_text(key, nullptr, code, *text, became_und);
    else if (box != kRtng && box != kClsf && box != kLoci) (void)asset_text(box, key, nullptr, code, *text);   // these need the box that is there: seen with the live items
    else check_terminable(key, *text);
}

void mp4_check_user_data_bytes(TagType type, const std::string& key, const std::vector<std::byte>& bytes) { (void)entry_of_bytes(type, require_key(type, key), key, bytes); }

std::vector<std::string> mp4_user_field_keys(TagType type, Field field) {
    const bool qt = is_qt(type);
    const auto keys = [](std::vector<std::string> v) { return v; };
    switch (field) {
        case Field::Title: return qt ? keys({"\xC2\xA9nam"}) : keys({"titl"});
        case Field::Artist: return qt ? keys({"\xC2\xA9" "ART", "\xC2\xA9prf"}) : keys({"perf"});
        case Field::Album: return qt ? keys({"\xC2\xA9" "alb"}) : keys({"albm"});
        case Field::Track: return qt ? keys({}) : keys({"albm"});   // behind the title of the album
        case Field::Genre: return qt ? keys({"\xC2\xA9gen"}) : keys({"gnre"});
        case Field::Composer: return qt ? keys({"\xC2\xA9" "com"}) : keys({});
        case Field::Year:
        case Field::Date: return qt ? keys({"\xC2\xA9" "day"}) : keys({"yrrc"});
        case Field::Comment: return qt ? keys({"\xC2\xA9" "cmt", "\xC2\xA9inf"}) : keys({"dscp"});
        case Field::Copyright: return qt ? keys({"\xC2\xA9" "cpy"}) : keys({"cprt"});
        case Field::Encoder: return qt ? keys({"\xC2\xA9swr"}) : keys({});
        case Field::Isrc: return qt ? keys({"\xC2\xA9isr"}) : keys({});
        default: return {};
    }
}

void mp4_check_user_field(TagType type, Field field, const std::string* value) {
    if (field == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
    const std::vector<std::string> keys = mp4_user_field_keys(type, field);
    if (keys.empty()) throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(field) + " has no item in " + name_of(type));
    if (value && field == Field::Track) (void)integer(keys.front(), *value, false, 1);   // one byte, and no total
    else if (value) mp4_check_user_data_item(type, keys.front(), {}, value);
}

std::vector<Mp4LiveItem> mp4_live_user_data(TagType type, const TagInstance* tag, const std::vector<TagChange>& changes, const Mp4SourceOf& source, const Limits& limits) {
    const State s = apply_changes(type, tag, source, changes, limits);
    std::vector<Mp4LiveItem> out;
    for (const Box& b : s.boxes)
        for (const Entry& e : b.entries)
            out.push_back(Mp4LiveItem{e.ids, b.key, e.kind, e.kind == ItemKind::Opaque || (!is_qt(type) && !language_at(b.type)) ? std::string() : shown_language(type, e.code)});
    return out;
}

Mp4UserDataBuilt build_mp4_user_data(TagType type, const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits) {
    State s = apply_changes(type, tag, [&]() -> const ByteSource& { return src; }, changes, limits);
    uint64_t count = 0;
    for (const Box& b : s.boxes) {
        count += b.entries.size();
        const Bytes bytes = box_of(type, b);
        require_within(s.out.boxes.size() + bytes.size(), limits.max_tag_size, "the user data");
        put(s.out.boxes, bytes);
    }
    require_within(count, limits.max_items_per_tag, "the number of items of the user data");
    s.out.unchanged = tag && s.out.boxes == s.original;
    if (s.out.unchanged) {
        s.out.infos.clear();
        s.out.warnings.clear();
    } else if (!s.out.boxes.empty()) {   // also boxes without an item, which stay when the last one goes
        check_built(s, count, limits);
    }
    return std::move(s.out);
}

}  // namespace ag4
