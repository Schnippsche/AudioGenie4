// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/mp4_mdta_write.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/mp4_box.hpp"
#include "tags/fields_write.hpp"
#include "tags/mp4_data_atom.hpp"
#include "tags/mp4_meta.hpp"
#include "text/encoding.hpp"
#include "text/nocase.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <utility>
#include <variant>

namespace ag4 {
namespace {

using namespace mp4w;

constexpr uint32_t kData = mp4_type("data"), kKeys = mp4_type("keys"), kIlst = mp4_type("ilst"), kMdtaNs = mp4_type("mdta");
constexpr std::string_view kArtwork = "com.apple.quicktime.artwork", kRating = "com.apple.quicktime.rating.user", kRole = "com.apple.quicktime.location.role";

struct Atom {   // a `data` atom
    std::vector<uint64_t> ids;
    ItemKind kind = ItemKind::Text;
    uint32_t type = 0, locale = 0;   // the type with its indicator byte
    Bytes value;
    uint64_t header = 8;
    Bytes raw;   // the atom as it is stored; empty once it was changed
};

struct Kid {   // a child of an item: a `data` atom, or the bytes of any other box
    std::optional<Atom> atom;
    Bytes raw;
};

struct Box {
    uint32_t index = 0;          // of its key, from 1
    bool item = true;            // false: `free` and `skip`
    std::string key;             // as the reader shows it
    bool keyless = false;        // "#<index>": the item can go, nothing else
    uint64_t header = 8;
    std::vector<Kid> kids;
    Bytes tail;                  // up to 7 bytes behind the last child
    std::vector<uint64_t> ids;   // of an item without a value, and of one without a key
    Bytes raw;                   // of `free`, `skip` and an item without a key

    size_t atom_count() const {
        return static_cast<size_t>(std::count_if(kids.begin(), kids.end(), [](const Kid& k) { return k.atom.has_value(); }));
    }
};

struct Dropped {
    uint64_t id = 0;
    std::string key;
};

struct State {
    // `keys`
    bool has_keys = true;
    uint64_t keys_header = 8;
    Bytes version_flags = Bytes(4), entries, keys_tail;   // the entries that the count announces; what follows them is not read
    std::vector<std::string> names;                       // the key of index i + 1
    size_t stored_names = 0;                              // those of the file
    // `ilst`
    uint64_t header = 8;
    std::vector<Box> boxes;
    Bytes tail;
    // the two together
    Bytes between, original;
    bool ilst_first = false;

    std::vector<Dropped> dropped;     // the IDs a field change of this set took
    std::vector<uint64_t> withdrawn;  // the IDs of the pictures added and removed again in this set
    Mp4MdtaBuilt out;
};

bool has_id(const std::vector<uint64_t>& ids, uint64_t id) { return id != 0 && std::find(ids.begin(), ids.end(), id) != ids.end(); }

struct Place {   // of an atom, or of an item without one (kid == kNoKid)
    size_t box = 0, kid = 0;
};
constexpr size_t kNoKid = static_cast<size_t>(-1);

std::optional<Place> find_live(const State& s, uint64_t id) {
    for (size_t b = 0; b < s.boxes.size(); ++b) {
        if (has_id(s.boxes[b].ids, id)) return Place{b, kNoKid};
        for (size_t k = 0; k < s.boxes[b].kids.size(); ++k)
            if (s.boxes[b].kids[k].atom && has_id(s.boxes[b].kids[k].atom->ids, id)) return Place{b, k};
    }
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
    throw Failure(AG4_INTERNAL, "the change names an item that the mdta metadata do not hold");
}

void take_id(State& s, Atom& a, uint64_t id) {
    if (id == 0) return;
    std::erase_if(s.dropped, [&](const Dropped& d) { return d.id == id; });
    if (!has_id(a.ids, id)) a.ids.push_back(id);
}

void drop_ids(State& s, const std::string& key, const std::vector<uint64_t>& ids) {
    for (const uint64_t id : ids) s.dropped.push_back(Dropped{id, key});
}

bool of_key(const Box& b, std::string_view key) { return b.item && !b.keyless && b.key == key; }

// Every item of the key goes, but `keep`.
bool drop_key(State& s, const std::string& key, std::optional<size_t> keep = std::nullopt) {
    bool any = false;
    std::vector<Box> rest;
    for (size_t i = 0; i < s.boxes.size(); ++i) {
        Box& b = s.boxes[i];
        if (!of_key(b, key) || i == keep) {
            rest.push_back(std::move(b));
            continue;
        }
        any = true;
        drop_ids(s, key, b.ids);
        for (const Kid& k : b.kids)
            if (k.atom) drop_ids(s, key, k.atom->ids);
    }
    s.boxes = std::move(rest);
    return any;
}

void require_key(const std::string& key) {
    if (!mp4_valid_mdta_key(key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" is no key of mdta metadata: any text but \"\" and \"#<number>\"");
}

// The index of the key; a key that `keys` lacks is appended.
uint32_t index_of(State& s, const std::string& key) {
    const auto at = std::find(s.names.begin(), s.names.end(), key);
    if (at != s.names.end()) return static_cast<uint32_t>(at - s.names.begin()) + 1;
    if (!s.has_keys) throw Failure(AG4_UNSUPPORTED, "the mdta metadata have no 'keys' box: their items have no names, and a new key would give them one");
    const uint32_t index = static_cast<uint32_t>(s.names.size()) + 1;
    for (const Box& b : s.boxes)
        if (b.keyless && b.index == index) throw Failure(AG4_UNSUPPORTED, "the new key " + key + " would become the key of the item #" + std::to_string(index) + ", which has none: remove that item first");
    put_be(s.entries, 8 + key.size(), 4);
    put_be(s.entries, kMdtaNs, 4);
    put(s.entries, text_bytes(key));
    s.names.push_back(key);
    return index;
}

// ---- values

struct Value {
    uint32_t type = 1;
    Bytes bytes;
};

size_t real_width(uint32_t type) { return type == 23 ? 4 : type == 24 ? 8 : 0; }

// What the reader finds in a value of this type under this key.
ItemKind kind_of_value(std::string_view key, uint32_t type, const Bytes& value) {
    if (key == kArtwork || type == 13 || type == 14 || type == 27) return value.empty() ? ItemKind::Binary : ItemKind::Picture;
    if (type == 0 || type == 1 || type == 2 || type == 4 || type == 5) return ItemKind::Text;
    return width_fits(type, value.size()) || (real_width(type) != 0 && value.size() == real_width(type)) ? ItemKind::Number : ItemKind::Binary;
}

// S29: a text given for the item of `key`; `old`: the atom it replaces.
Value encode_text(const std::string& key, std::string_view text, const Atom* old) {
    if (key == kArtwork) throw Failure(AG4_UNSUPPORTED, "the item " + key + " holds pictures, not text");
    if (old && old->kind == ItemKind::Number) {
        if (const std::optional<IntType> t = int_type(old->type)) return Value{old->type, integer(key, text, t->is_signed, old->value.size())};
        return Value{old->type, real(key, text, old->value.size())};
    }
    if (!old && key == kRating) return Value{23, real(key, text, 4)};
    if (!old && key == kRole) return Value{22, integer(key, text, false, 4)};
    return Value{1, text_bytes(text)};
}

void set_value(Atom& a, const std::string& key, Value v) {
    if (v.type == a.type && v.bytes == a.value && !a.raw.empty()) return;   // as the request wants it already
    a.kind = kind_of_value(key, v.type, v.bytes);
    a.type = v.type;
    a.value = std::move(v.bytes);
    a.raw.clear();
}

Atom new_atom(const std::string& key, Value v) {
    Atom a;
    a.kind = kind_of_value(key, v.type, v.bytes);
    a.type = v.type;
    a.value = std::move(v.bytes);
    return a;
}

std::optional<Place> first_atom(const State& s, std::string_view key) {
    for (size_t b = 0; b < s.boxes.size(); ++b)
        for (size_t k = 0; of_key(s.boxes[b], key) && k < s.boxes[b].kids.size(); ++k)
            if (s.boxes[b].kids[k].atom) return Place{b, k};
    return std::nullopt;
}

// A new value: in an item of the key that has none, or in a new item at the end of the list.
Place add_atom(State& s, const std::string& key, Atom a) {
    for (size_t i = 0; i < s.boxes.size(); ++i) {
        Box& b = s.boxes[i];
        if (!of_key(b, key) || b.atom_count() != 0) continue;
        a.ids.insert(a.ids.end(), b.ids.begin(), b.ids.end());
        b.ids.clear();
        b.kids.push_back(Kid{std::move(a), {}});   // behind `itif` and `name`, where QTFF has the value
        return Place{i, b.kids.size() - 1};
    }
    Box b;
    b.index = index_of(s, key);
    b.key = key;
    b.kids.push_back(Kid{std::move(a), {}});
    s.boxes.push_back(std::move(b));
    return Place{s.boxes.size() - 1, 0};
}

// The first value of the key changes where it stands; without one it is made.  `encode` gets the atom it replaces, or null.
template <class Encode>
Place set_first(State& s, const std::string& key, const Encode& encode) {
    if (const std::optional<Place> p = first_atom(s, key)) {
        Atom& a = *s.boxes[p->box].kids[p->kid].atom;
        set_value(a, key, encode(&a));
        return *p;
    }
    return add_atom(s, key, new_atom(key, encode(nullptr)));
}

// ---- fields

bool is_total(Field f) { return f == Field::TrackTotal || f == Field::DiscTotal; }
bool is_pair(Field f) { return f == Field::Track || f == Field::Disc || is_total(f); }

// A field is all of its values: the further ones go.
void keep_only(State& s, const std::string& key, Place p, Field field) {
    Box& b = s.boxes[p.box];
    bool further = false;
    std::vector<Kid> kids;
    for (size_t k = 0; k < b.kids.size(); ++k) {
        if (b.kids[k].atom && k != p.kid) {
            drop_ids(s, key, b.kids[k].atom->ids);
            further = true;
        } else {
            kids.push_back(std::move(b.kids[k]));
        }
    }
    b.kids = std::move(kids);
    further = drop_key(s, key, p.box) || further;
    if (further) s.out.infos.push_back("the further values of " + key + " were removed: the field " + field_name(field) + " is all of them");
}

// The text of a `track` or `disc`; nothing for a value that is no text and no whole number.
std::optional<std::string> pair_text(const Atom& a) {
    if (a.kind == ItemKind::Number && int_type(a.type)) {
        uint64_t v = be(a.value, 0, static_cast<int>(a.value.size()));
        if (int_type(a.type)->is_signed && (std::to_integer<unsigned>(a.value[0]) & 0x80) != 0) return std::nullopt;
        return std::to_string(v);
    }
    if (a.kind != ItemKind::Text) return std::nullopt;
    std::string text = decode_text(a.value, a.type == 2 || a.type == 5 ? Encoding::Utf16Be : Encoding::Utf8, TextFallback::Latin1).utf8;
    while (!text.empty() && text.back() == '\0') text.pop_back();
    return text;
}

// "n/total" (S35).  A number with a slash sets both halves, one without keeps the total; an edited total wins over the part behind the slash.
void apply_pair(State& s, const EditSet& edits, Field number_field, Field total_field) {
    const std::string key = mp4_mdta_field_keys(number_field).front();
    const FieldEdit *number_edit = edits.find(number_field), *total_edit = edits.find(total_field);
    const std::optional<Place> held = first_atom(s, key);
    const std::optional<std::string> stored = held ? pair_text(*s.boxes[held->box].kids[held->kid].atom) : std::string();
    std::string number, total;
    const auto split = [&](const std::string& v) {
        const size_t slash = v.find('/');
        number = v.substr(0, slash);
        if (slash != std::string::npos) total = v.substr(slash + 1);
        return slash != std::string::npos;
    };
    split(stored.value_or(std::string()));
    bool both = false;
    if (number_edit) both = split(number_edit->value.value_or(std::string()));
    if (total_edit) total = total_edit->value.value_or(std::string());
    if (!stored && !both && !(number_edit && total_edit))
        s.out.warnings.push_back("the item " + key + " held a value that is no pair of numbers: the half that this change does not name is empty now");
    if (number.empty() && total.empty()) {
        drop_key(s, key);
        return;
    }
    const std::string text = total.empty() ? number : number + "/" + total;
    keep_only(s, key, set_first(s, key, [&](const Atom* old) {
        if (old && stored == text) return Value{old->type, old->value};
        return old && old->kind == ItemKind::Number && all_digits(text) ? encode_text(key, text, old) : Value{1, text_bytes(text)};
    }), number_edit ? number_field : total_field);
}

// S35: the first name of the list that the tag holds takes the value, else the first; the others go.
void apply_field(State& s, Field field, const std::optional<std::string>& value) {
    const std::vector<std::string> keys = mp4_mdta_field_keys(field);
    const auto held = std::find_if(keys.begin(), keys.end(), [&](const std::string& k) { return first_atom(s, k).has_value(); });
    const std::string key = held != keys.end() ? *held : keys.front();
    for (const std::string& other : keys)
        if (other != key && drop_key(s, other) && value) s.out.infos.push_back("the item " + other + " was removed: it holds the field " + field_name(field) + " beside " + key);
    if (!value) drop_key(s, key);
    else keep_only(s, key, set_first(s, key, [&](const Atom* old) { return encode_text(key, *value, old); }), field);
}

void apply_batch(State& s, const EditSet& edits) {
    for (const FieldEdit& e : edits.edits()) mp4_check_mdta_field(e.field, e.value ? &*e.value : nullptr);
    bool track = false, disc = false;
    for (const FieldEdit& e : edits.edits()) {
        if (!is_pair(e.field)) apply_field(s, e.field, e.value);
        else if (e.field == Field::Track || e.field == Field::TrackTotal) {
            if (!std::exchange(track, true)) apply_pair(s, edits, Field::Track, Field::TrackTotal);
        } else if (!std::exchange(disc, true)) {
            apply_pair(s, edits, Field::Disc, Field::DiscTotal);
        }
    }
}

// ---- items

// A change by key reaches the first value alone.
void warn_further_values(State& s, const std::string& key) {
    size_t values = 0;
    for (const Box& b : s.boxes)
        if (of_key(b, key)) values += b.atom_count();
    if (values < 2) return;
    std::string warning = "the mdta metadata hold " + std::to_string(values - 1) + " further values of " + key + ": only the first was changed";
    if (std::find(s.out.warnings.begin(), s.out.warnings.end(), warning) == s.out.warnings.end()) s.out.warnings.push_back(std::move(warning));
}

void set_by_key(State& s, const ItemChange& c) {
    require_key(c.key);
    const auto encode = [&](const Atom* old) {
        if (c.op == ItemOp::SetBytes) return Value{old ? old->type : 0, bytes_of(c)};
        return encode_text(c.key, c.text, old);
    };
    if (const std::optional<Place> p = find_live(s, c.target); p && p->kid != kNoKid) {   // a call made or found it before
        Atom& a = *s.boxes[p->box].kids[p->kid].atom;
        set_value(a, c.key, encode(&a));
        return;
    }
    warn_further_values(s, c.key);
    const Place p = set_first(s, c.key, encode);
    take_id(s, *s.boxes[p.box].kids[p.kid].atom, c.target);
}

// S30: by the rules of covr.
void add_picture(State& s, const ItemChange& c) {
    if (c.key != kArtwork || bytes_of(c).empty() || c.picture.type != PictureType::FrontCover || !c.description.empty())
        throw Failure(AG4_INTERNAL, "a picture change without its image, or with what the artwork of mdta metadata cannot hold");
    const uint32_t type = c.picture.format == ImageFormat::Jpeg ? 13u : c.picture.format == ImageFormat::Png ? 14u : c.picture.format == ImageFormat::Bmp ? 27u : 0u;
    Atom a = new_atom(c.key, Value{type, bytes_of(c)});
    take_id(s, a, c.target);
    for (size_t b = s.boxes.size(); b-- > 0;) {   // behind the last picture of the last item that has one
        std::vector<Kid>& kids = s.boxes[b].kids;
        if (!of_key(s.boxes[b], c.key) || s.boxes[b].atom_count() == 0) continue;
        size_t last = kids.size();
        while (!kids[last - 1].atom) --last;
        kids.insert(kids.begin() + static_cast<std::ptrdiff_t>(last), Kid{std::move(a), {}});
        return;
    }
    add_atom(s, c.key, std::move(a));
}

// A mapped or named field: one value of the key stays, with the text, or none.
void apply_entry(State& s, const ItemChange& c) {
    std::string key = c.key;
    bool keep = c.op == ItemOp::SetEntry;
    for (Box& b : s.boxes) {
        if (!b.item || b.keyless || !equal_nocase(b.key, c.key)) continue;
        std::vector<Kid> kids;
        for (Kid& k : b.kids) {
            if (k.atom && !keep) {
                drop_ids(s, b.key, k.atom->ids);
                continue;
            }
            if (k.atom) {
                keep = false;
                key = b.key;   // as the file spells it
            }
            kids.push_back(std::move(k));
        }
        b.kids = std::move(kids);
    }
    std::erase_if(s.boxes, [&](const Box& b) { return !(!b.item || b.keyless || !equal_nocase(b.key, c.key)) && b.ids.empty() && b.atom_count() == 0; });   // the last value takes the item with it
    if (c.op == ItemOp::RemoveEntry) return;
    ItemChange set = c;   // of the one value that is left, or a new one
    set.op = ItemOp::SetText;
    set.key = key;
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
            if (p.kid == kNoKid || b.kids[p.kid].atom->kind != ItemKind::Text)
                throw Failure(AG4_UNSUPPORTED, "the item " + b.key + " holds no text: only a text item takes a further value");
            size_t last = b.kids.size();
            while (!b.kids[last - 1].atom) --last;
            b.kids.insert(b.kids.begin() + static_cast<std::ptrdiff_t>(last), Kid{new_atom(b.key, Value{1, text_bytes(c.text)}), {}});
            return;
        }
        case ItemOp::ReplaceText: {
            const Place p = require_id(s, c.target);
            Box& b = s.boxes[p.box];
            if (p.kid == kNoKid) throw Failure(AG4_UNSUPPORTED, "the item " + b.key + " has no " + (b.keyless ? "key" : "value") + ": a text call by its ID cannot change it");
            Atom& a = *b.kids[p.kid].atom;
            set_value(a, b.key, encode_text(b.key, c.text, &a));
            return;
        }
        case ItemOp::SetEntry:
        case ItemOp::RemoveEntry: apply_entry(s, c); return;
        case ItemOp::Remove: {
            const std::optional<Place> p = find_live(s, c.target);
            if (!p) {
                if (find_dropped(s, c.target)) return;   // a field change of this set took it already
                throw Failure(AG4_INTERNAL, "the change names an item that the mdta metadata do not hold");
            }
            Box& b = s.boxes[p->box];
            if (p->kid != kNoKid) b.kids.erase(b.kids.begin() + static_cast<std::ptrdiff_t>(p->kid));
            if (b.atom_count() == 0) s.boxes.erase(s.boxes.begin() + static_cast<std::ptrdiff_t>(p->box));   // the last value takes the item with it
            return;
        }
        case ItemOp::AddPicture:
            if (c.withdrawn) s.withdrawn.push_back(c.target);
            else add_picture(s, c);
            return;
    }
    throw Failure(AG4_INTERNAL, "an unknown item operation");
}

// ---- the boxes of the file

struct Head {
    uint32_t type = 0;
    uint64_t header = 8;
    ByteRange range;
};

// The box at `at` of a parent that ends at `end`; nothing if none stands there.
std::optional<Head> head_at(const ByteSource& src, uint64_t at, uint64_t end) {
    if (end - at < 8) return std::nullopt;
    std::array<std::byte, 16> b{};
    read_exact(src, at, std::span<std::byte>(b.data(), static_cast<size_t>(std::min<uint64_t>(end - at, 16))));
    Head h;
    uint64_t size = be(b, 0, 4);
    h.type = static_cast<uint32_t>(be(b, 4, 4));
    if (size == 1) size = be(b, 8, 8), h.header = 16;
    else if (size == 0) size = end - at;
    if (size < h.header || size > end - at) return std::nullopt;
    h.range = {at, size};
    return h;
}

bool size_is_zero(const ByteSource& src, uint64_t at) {
    std::array<std::byte, 4> b{};
    read_exact(src, at, b);
    return be(b, 0, 4) == 0;
}

bool fills_with_boxes(const ByteSource& src, uint64_t at, uint64_t end) {
    while (at < end) {
        const std::optional<Head> h = head_at(src, at, end);
        if (!h || size_is_zero(src, at)) return false;
        at = h->range.end();
    }
    return true;
}

// The bytes in front of the children of a `meta`, by the rule of the reader: `hdlr` says it, else the form in which the boxes fill it.
uint64_t version_of_meta(const ByteSource& src, uint64_t from, uint64_t end) {
    if (end - from < 8) return 0;
    std::array<std::byte, 12> b{};
    const size_t held = static_cast<size_t>(std::min<uint64_t>(end - from, b.size()));
    read_exact(src, from, std::span<std::byte>(b.data(), held));
    if (be(b, 4, 4) == mp4_type("hdlr")) return 0;
    if (held == b.size() && be(b, 0, 4) == 0 && be(b, 8, 4) == mp4_type("hdlr")) return 4;
    return fills_with_boxes(src, from, end) ? 0 : 4;
}

struct Pair {
    std::optional<Head> keys;
    Head ilst;
};

// `keys` and `ilst` of the `meta` that holds the ilst of the tag, found from the outside inwards by the box headers alone.
Pair find_boxes_of(const TagInstance& tag, const ByteSource& src, ByteRange boxes) {
    uint64_t from = boxes.offset, end = boxes.end();
    bool meta = false;
    for (int depth = 0; depth < 16; ++depth) {
        std::optional<Head> into;
        Pair found;
        bool here = false;
        for (uint64_t at = from + (meta ? version_of_meta(src, from, end) : 0); at < end && !into;) {
            const std::optional<Head> h = head_at(src, at, end);
            if (!h) break;
            if (h->type == kKeys && !found.keys) found.keys = h;
            if (h->range.offset == tag.range.offset && h->type == kIlst && h->range.length == tag.range.length) found.ilst = *h, here = true;
            else if (h->range.offset < tag.range.offset && tag.range.offset < h->range.end()) into = h;
            at = h->range.end();
        }
        if (here) return found;
        if (!into) break;
        from = into->range.offset + into->header;
        end = into->range.end();
        meta = into->type == mp4_type("meta");
    }
    throw Failure(AG4_INTERNAL, "the mdta metadata of the model are not in the file", static_cast<int64_t>(tag.range.offset));
}

// The two boxes and what stands between them.
void load_frame(State& s, const TagInstance& tag, const ByteSource& src, ByteRange boxes, const Limits& limits, Bytes& keys, Bytes& ilst) {
    const Pair p = find_boxes_of(tag, src, boxes);
    s.has_keys = p.keys.has_value();
    s.ilst_first = p.keys && p.ilst.range.offset < p.keys->range.offset;
    const ByteRange first = s.ilst_first || !p.keys ? p.ilst.range : p.keys->range;
    const ByteRange last = s.ilst_first ? p.keys->range : p.ilst.range;
    s.out.replaces = {first.offset, last.end() - first.offset};
    require_within(s.out.replaces.length, limits.max_tag_size, "the mdta metadata");
    s.original.resize(static_cast<size_t>(s.out.replaces.length));
    read_exact(src, first.offset, s.original);
    const auto slice = [&](uint64_t from, uint64_t to) {
        return Bytes(s.original.begin() + static_cast<std::ptrdiff_t>(from - first.offset), s.original.begin() + static_cast<std::ptrdiff_t>(to - first.offset));
    };
    if (p.keys) {
        s.between = slice(first.end(), last.offset);
        s.keys_header = p.keys->header;
        keys = slice(p.keys->range.offset + p.keys->header, p.keys->range.end());
    }
    s.header = p.ilst.header;
    ilst = slice(p.ilst.range.offset + p.ilst.header, p.ilst.range.end());
}

void load(State& s, const TagInstance& tag, const ByteSource& src, ByteRange boxes, const Limits& limits) {
    if (tag.damaged) throw Failure(AG4_UNSUPPORTED, "the mdta metadata are damaged: they can be removed, not changed");
    Bytes keys, d;
    load_frame(s, tag, src, boxes, limits, keys, d);
    const auto wrong = [&] { return Failure(AG4_INTERNAL, "the items of the model are not those of the mdta metadata", static_cast<int64_t>(tag.range.offset)); };
    size_t announced = 0;
    if (s.has_keys) {
        if (keys.size() < 8) throw wrong();
        s.version_flags.assign(keys.begin(), keys.begin() + 4);
        announced = static_cast<size_t>(be(keys, 4, 4));
        require_within(announced, limits.max_items_per_tag, "the number of keys");
        size_t at = 8;
        for (size_t i = 0; i < announced; ++i) {
            if (keys.size() - at < 8 || be(keys, at, 4) < 8 || be(keys, at, 4) > keys.size() - at) throw wrong();
            const size_t size = static_cast<size_t>(be(keys, at, 4));
            s.names.push_back(mp4_mdta_key_name(std::span<const std::byte>(keys).subspan(at + 4, size - 4)));
            at += size;
        }
        s.entries.assign(keys.begin() + 8, keys.begin() + static_cast<std::ptrdiff_t>(at));
        s.keys_tail.assign(keys.begin() + static_cast<std::ptrdiff_t>(at), keys.end());
    }
    const std::vector<Item>& items = tag.items;
    const uint64_t base = tag.range.offset + s.header;
    const auto slice = [&](size_t from, size_t to) { return Bytes(d.begin() + static_cast<std::ptrdiff_t>(from), d.begin() + static_cast<std::ptrdiff_t>(to)); };
    size_t next = 0, at = 0;
    for (const RawBox& r : raw_boxes(d, 0, d.size())) {
        at = r.end;
        Box b;
        b.index = r.type;
        b.header = r.header;
        const size_t first = next;
        while (next < items.size() && items[next].raw.offset == base + r.at) ++next;
        b.item = next != first;
        b.keyless = b.item && (r.type == 0 || r.type > announced);
        if (b.item) b.key = items[first].key;
        if (b.item && !b.keyless && b.key != s.names[r.type - 1]) throw wrong();
        if (b.item && items[first].kind == ItemKind::Opaque) b.ids.push_back(items[first].id);
        if (!b.item || b.keyless) {
            b.raw = slice(r.at, r.end);
            s.boxes.push_back(std::move(b));
            continue;
        }
        const bool opaque = items[first].kind == ItemKind::Opaque;
        size_t rank = first, kid_at = r.at + r.header;
        for (const RawBox& k : raw_boxes(d, kid_at, r.end)) {
            kid_at = k.end;
            if (opaque || k.type != kData) {
                b.kids.push_back(Kid{std::nullopt, slice(k.at, k.end)});
                continue;
            }
            const size_t body = k.at + k.header;
            if (rank == next || k.end - body < 8) throw wrong();
            Atom a;
            if (items[rank].id != 0) a.ids.push_back(items[rank].id);
            a.kind = items[rank++].kind;
            a.type = static_cast<uint32_t>(be(d, body, 4));
            a.locale = static_cast<uint32_t>(be(d, body + 4, 4));
            a.value = slice(body + 8, k.end);
            a.header = k.header;
            a.raw = slice(k.at, k.end);
            b.kids.push_back(Kid{std::move(a), {}});
        }
        if (!opaque && rank != next) throw wrong();
        if (kid_at < r.end) b.tail = slice(kid_at, r.end);
        s.boxes.push_back(std::move(b));
    }
    if (next != items.size()) throw wrong();
    s.tail = slice(at, d.size());
}

Bytes item_bytes(const Box& b) {
    if (!b.raw.empty()) return b.raw;
    Bytes payload;
    for (const Kid& k : b.kids) {
        if (!k.atom || !k.atom->raw.empty()) {
            put(payload, k.atom ? k.atom->raw : k.raw);
            continue;
        }
        Bytes atom;
        put_be(atom, k.atom->type, 4);
        put_be(atom, k.atom->locale, 4);
        put(atom, k.atom->value);
        put(payload, box_bytes(kData, atom, k.atom->header));
    }
    put(payload, b.tail);
    return box_bytes(b.index, payload, b.header);
}

// The two boxes around what stands between them.
void join(State& s, const Bytes& keys_payload, const Bytes& ilst_payload) {
    const Bytes keys = box_bytes(kKeys, keys_payload, s.keys_header), ilst = box_bytes(kIlst, ilst_payload, s.header);
    s.out.boxes = s.ilst_first ? ilst : keys;
    put(s.out.boxes, s.between);
    put(s.out.boxes, s.ilst_first ? keys : ilst);
}

void make_empty(State& s) {
    Bytes keys = s.version_flags;
    put_be(keys, 0, 4);
    join(s, keys, {});
    s.out.empty = true;
}

State apply_changes(const TagInstance* tag, const Mp4SourceOf& source, ByteRange boxes, const std::vector<TagChange>& changes, const Limits& limits) {
    State s;
    if (tag) {
        const ByteSource& src = source();
        load(s, *tag, src, boxes, limits);
        s.stored_names = s.names.size();
    }
    for (size_t i = 0; i < changes.size();) {
        if (std::holds_alternative<FieldEdit>(changes[i])) {
            EditSet batch;   // a run of field changes is one batch; Year and Date are one slot, the later call wins
            for (; i < changes.size() && std::holds_alternative<FieldEdit>(changes[i]); ++i) {
                const FieldEdit& e = std::get<FieldEdit>(changes[i]);
                const Field field = e.field == Field::Year ? Field::Date : e.field;
                if (e.value) batch.set(field, *e.value);
                else batch.remove(field);
            }
            apply_batch(s, batch);
        } else if (const ItemChange* c = std::get_if<ItemChange>(&changes[i])) {
            apply_item(s, *c);
            ++i;
        } else {
            throw Failure(AG4_INTERNAL, "general fields are not resolved into mdta metadata");
        }
    }
    return s;
}

// The boxes as built are read again: metadata that read as damaged or with another number of items are a fault of this code and never written.
void check_built(const State& s, uint64_t count, const Limits& limits) {
    const MemorySource src(s.out.boxes);
    Budget budget(limits);
    const Mp4Walk walk = walk_boxes(src, {0, src.size()}, mp4_type("meta"), 1, limits, budget);
    const auto box = [&](uint32_t type) -> const Mp4Box* {
        const auto at = std::find_if(walk.boxes.begin(), walk.boxes.end(), [&](const Mp4Box& b) { return b.type == type; });
        return at == walk.boxes.end() ? nullptr : &*at;
    };
    const Mp4Box* ilst = box(kIlst);
    Diagnostics ignored;
    if (ilst != nullptr) {
        const TagRead r = read_mp4_mdta(src, box(kKeys), *ilst, TextFallback::Latin1, limits, budget, ignored);
        if (!r.tag.damaged && r.tag.items.size() == count) return;
    }
    throw Failure(AG4_INTERNAL, "the new mdta metadata do not read back as they were planned");
}

}  // namespace

bool mp4_valid_mdta_key(std::string_view key) { return !key.empty() && !(key[0] == '#' && key.size() > 1 && all_digits(key.substr(1))); }

std::vector<std::string> mp4_mdta_field_keys(Field field) {
    switch (field) {
        case Field::Title: return {"com.apple.quicktime.title", "title"};
        case Field::Artist: return {"com.apple.quicktime.artist", "artist"};
        case Field::Album: return {"com.apple.quicktime.album", "album"};
        case Field::AlbumArtist: return {"album_artist", "com.apple.quicktime.album.artist"};
        case Field::Composer: return {"composer", "com.apple.quicktime.composer"};
        case Field::Genre: return {"com.apple.quicktime.genre", "genre"};
        case Field::Year:
        case Field::Date: return {"com.apple.quicktime.creationdate", "com.apple.quicktime.year", "date"};
        case Field::Track:
        case Field::TrackTotal: return {"track"};
        case Field::Disc:
        case Field::DiscTotal: return {"disc"};
        case Field::Comment: return {"com.apple.quicktime.comment", "comment"};
        case Field::Copyright: return {"com.apple.quicktime.copyright", "copyright"};
        case Field::Encoder: return {"com.apple.quicktime.software", "encoder"};
        default: return {};
    }
}

void mp4_check_mdta_field(Field field, const std::string* value) {
    if (field == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
    if (mp4_mdta_field_keys(field).empty()) throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(field) + " has no item in mdta metadata");
    if (!value || !is_pair(field)) return;
    const auto slashes = std::count(value->begin(), value->end(), '/');
    if (is_total(field) && slashes > 0) throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(field) + " must not contain a slash");
    if (slashes > 1) throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(field) + " has more than one slash");
}

std::vector<Mp4LiveItem> mp4_live_mdta(const TagInstance* tag, const std::vector<TagChange>& changes, const Mp4SourceOf& source, ByteRange boxes, const Limits& limits) {
    const State s = apply_changes(tag, source, boxes, changes, limits);
    std::vector<Mp4LiveItem> out;
    for (const Box& b : s.boxes) {
        if (!b.item) continue;
        if (b.atom_count() == 0) out.push_back(Mp4LiveItem{b.ids, b.key, ItemKind::Opaque});
        for (const Kid& k : b.kids)
            if (k.atom) out.push_back(Mp4LiveItem{k.atom->ids, b.key, k.atom->kind});
    }
    return out;
}

Mp4MdtaBuilt remove_mp4_mdta(const TagInstance& tag, const ByteSource& src, ByteRange boxes, const Limits& limits) {
    State s;
    Bytes keys, ilst;
    load_frame(s, tag, src, boxes, limits, keys, ilst);
    make_empty(s);
    return std::move(s.out);
}

Mp4MdtaBuilt build_mp4_mdta(const TagInstance* tag, const ByteSource& src, ByteRange boxes, const std::vector<TagChange>& changes, const Limits& limits) {
    State s = apply_changes(tag, [&]() -> const ByteSource& { return src; }, boxes, changes, limits);
    // a key of this set whose items went again
    while (s.names.size() > s.stored_names && std::none_of(s.boxes.begin(), s.boxes.end(), [&](const Box& b) { return b.index == s.names.size(); })) {
        s.entries.resize(s.entries.size() - 8 - s.names.back().size());
        s.names.pop_back();
    }
    uint64_t count = 0;
    Bytes ilst;
    for (const Box& b : s.boxes) {
        if (b.item) count += std::max<size_t>(b.atom_count(), 1);
        const Bytes bytes = item_bytes(b);
        require_within(ilst.size() + bytes.size(), limits.max_tag_size, "the mdta metadata");
        put(ilst, bytes);
    }
    require_within(count, limits.max_items_per_tag, "the number of items of the mdta metadata");
    require_within(s.names.size(), limits.max_items_per_tag, "the number of keys");
    if (count == 0) {   // S31; a new tag that holds nothing is none
        if (tag) make_empty(s);
        else s.out.empty = true;
    } else {
        Bytes keys = s.version_flags;
        put_be(keys, s.names.size(), 4);
        put(keys, s.entries);
        put(keys, s.keys_tail);
        put(ilst, s.tail);
        if (s.has_keys) join(s, keys, ilst);
        else s.out.boxes = box_bytes(kIlst, ilst, s.header);
        require_within(s.out.boxes.size(), limits.max_tag_size, "the mdta metadata");
        check_built(s, count, limits);
    }
    s.out.unchanged = tag && s.out.boxes == s.original;
    if (s.out.unchanged) {
        s.out.infos.clear();
        s.out.warnings.clear();
    }
    return std::move(s.out);
}

}  // namespace ag4
