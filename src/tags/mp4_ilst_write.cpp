// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/mp4_ilst_write.hpp"

#include "abi/guard.hpp"
#include "formats/mp4_box.hpp"
#include "tags/fields_write.hpp"
#include "tags/mapped_fields.hpp"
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

constexpr const char* kSmpbKey = "----:com.apple.iTunes:iTunSMPB";
constexpr uint32_t kData = mp4_type("data"), kFree = mp4_type("free"), kSkip = mp4_type("skip"), kFreeform = mp4_type("----"), kTrkn = mp4_type("trkn"),
                   kDisk = mp4_type("disk"), kGnre = mp4_type("gnre"), kCovr = mp4_type("covr");

// ---- keys

struct ParsedKey {
    uint32_t type = 0;
    std::string mean, name;   // of a freeform item
};

std::optional<ParsedKey> parse_key(std::string_view key) {
    ParsedKey k;
    if (key.starts_with("----:")) {
        const std::string_view rest = key.substr(5);
        const size_t colon = rest.find(':');
        if (colon == std::string_view::npos || colon == 0 || colon + 1 == rest.size()) return std::nullopt;
        k.type = kFreeform;
        k.mean = rest.substr(0, colon);
        k.name = rest.substr(colon + 1);
        return k;
    }
    const std::optional<uint32_t> type = type_of_key(key);
    if (!type) return std::nullopt;
    k.type = *type;
    if (k.type == kFreeform || k.type == kFree || k.type == kSkip) return std::nullopt;
    return k;
}

ParsedKey require_key(std::string_view key) {
    std::optional<ParsedKey> k = parse_key(key);
    if (!k) throw Failure(AG4_INVALID_ARGUMENT, "\"" + std::string(key) + "\" is not a key of iTunes metadata (four characters, 0x and eight digits, or ----:<mean>:<name>)");
    return *std::move(k);
}

// ---- numbers

// S3: the width of a new integer item; 0 for a key that is no integer item.
size_t int_width(uint32_t type) { return mp4_int_item_width(type); }

// One half of trkn or disk: nothing for "", else 0 to 65535.
std::optional<uint16_t> pair_part(const std::string& key, std::string_view text) {
    if (text.empty()) return std::nullopt;
    if (!all_digits(text)) not_representable(key, text, "it holds whole numbers");
    uint32_t v = 0;
    for (const char c : text) {
        v = v * 10 + static_cast<uint32_t>(c - '0');
        if (v > 0xFFFF) not_representable(key, text, "a number and a total have 16 bits, 65535 at most");
    }
    return static_cast<uint16_t>(v);
}

using Parts = std::pair<std::optional<uint16_t>, std::optional<uint16_t>>;

Bytes pair_value(uint32_t type, const Parts& p) {
    Bytes b;
    put_be(b, 0, 2);
    put_be(b, p.first.value_or(0), 2);
    put_be(b, p.second.value_or(0), 2);
    if (type == kTrkn) put_be(b, 0, 2);
    return b;
}

// "n" or "n/total" given as the text of the whole item.
Parts pair_text(const std::string& key, std::string_view text) {
    const size_t slash = text.find('/');
    if (slash != std::string_view::npos && text.find('/', slash + 1) != std::string_view::npos)
        throw Failure(AG4_INVALID_ARGUMENT, "the value of " + key + " has more than one slash");
    Parts p{pair_part(key, text.substr(0, slash)), slash == std::string_view::npos ? std::nullopt : pair_part(key, text.substr(slash + 1))};
    if (!p.first || (slash != std::string_view::npos && !p.second)) not_representable(key, text, "it takes \"n\" or \"n/total\"");
    return p;
}

// ---- the list

struct Stored {   // where the replay finds the value of an atom: the item box and the rank among its `data` atoms
    ByteRange item;
    size_t rank = 0;
};

struct Atom {   // a `data` atom
    std::vector<uint64_t> ids;
    ItemKind kind = ItemKind::Text;
    uint32_t type = 0, locale = 0;   // the type with its indicator byte
    Bytes value;
    uint64_t header = 8;
    Bytes raw;                       // the atom as it is stored; empty once it was changed
    std::optional<Stored> stored;    // the replay: the value is read when a change needs it
};

struct Kid {   // a child of an item box: a `data` atom, or the bytes of any other
    std::optional<Atom> atom;
    Bytes raw;
};

struct Box {
    bool item = true;            // false: `free` and `skip`, `raw` alone
    std::string key;             // as the reader shows it
    uint32_t type = 0;
    uint64_t header = 8;
    std::vector<Kid> kids;
    Bytes tail;                  // up to 7 zeros behind the last child: they stay last, because a box behind them would not be found
    std::vector<uint64_t> ids;   // an item without a value (opaque in the model)
    Bytes raw;

    size_t atom_count() const {
        return static_cast<size_t>(std::count_if(kids.begin(), kids.end(), [](const Kid& k) { return k.atom.has_value(); }));
    }
    Atom* first_atom() {
        for (Kid& k : kids)
            if (k.atom) return &*k.atom;
        return nullptr;
    }
};

Bytes atom_bytes(const Atom& a) {
    if (!a.raw.empty()) return a.raw;
    Bytes payload;
    payload.reserve(8 + a.value.size());
    put_be(payload, a.type, 4);
    put_be(payload, a.locale, 4);
    put(payload, a.value);
    return box_bytes(kData, payload, a.header);
}

Bytes item_bytes(const Box& b) {
    if (!b.item) return b.raw;
    Bytes payload;
    for (const Kid& k : b.kids) put(payload, k.atom ? atom_bytes(*k.atom) : k.raw);
    put(payload, b.tail);
    return box_bytes(b.type, payload, b.header);
}

struct Dropped {
    uint64_t id = 0;
    std::string key;
};

struct State {
    const Mp4SourceOf* source = nullptr;   // the replay: the values stay in the file until one is needed
    std::vector<Box> boxes;
    Bytes tail;                            // as that of a Box, of the list
    std::vector<Dropped> dropped;   // the IDs a field change of this set took
    std::vector<uint64_t> withdrawn;   // the IDs of the pictures added and removed again in this set: what was written over them goes with them
    uint64_t header = 8;
    Bytes original;                 // the list as it was read
    std::vector<Bytes> original_gapless;
    Mp4IlstBuilt out;
};

bool has_id(const std::vector<uint64_t>& ids, uint64_t id) { return id != 0 && std::find(ids.begin(), ids.end(), id) != ids.end(); }

// The value of an atom as the list stands now; of one that a call of the replay needs at most the first 64 KiB, which is more than any number has.
struct Now {
    uint64_t size = 0;
    Bytes bytes;
};
Now value_now(const State& s, const Atom& a) {
    if (!a.stored) return {a.value.size(), a.value};
    const ByteSource& src = (*s.source)();
    uint64_t at = a.stored->item.offset;
    const uint64_t end = a.stored->item.end();
    size_t rank = a.stored->rank;
    for (bool inside = false; end - at >= 8; inside = true) {
        std::array<std::byte, 16> head{};
        const std::span<std::byte> span(head.data(), static_cast<size_t>(std::min<uint64_t>(end - at, 16)));
        read_exact(src, at, span);
        uint64_t size = be(head, 0, 4), header = 8;
        if (size == 1) size = be(head, 8, 8), header = 16;
        if (size < header || size > end - at) break;
        if (!inside) {   // the item itself
            at += header;
            continue;
        }
        if (be(head, 4, 4) == kData) {
            if (rank == 0) {
                if (size < header + 8) break;
                Now n{size - header - 8, Bytes(static_cast<size_t>(std::min<uint64_t>(size - header - 8, uint64_t{64} * 1024)))};
                read_exact(src, at + header + 8, n.bytes);
                return n;
            }
            --rank;
        }
        at += size;
    }
    throw Failure(AG4_INTERNAL, "the items of the model are not those of the ilst", static_cast<int64_t>(a.stored->item.offset));
}

struct Place {   // of an atom, or of an item without one (kid == npos)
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

void take_id(State& s, Atom& a, uint64_t id) {
    if (id == 0) return;
    std::erase_if(s.dropped, [&](const Dropped& d) { return d.id == id; });
    if (!has_id(a.ids, id)) a.ids.push_back(id);
}

void drop_ids(State& s, const std::string& key, const std::vector<uint64_t>& ids) {
    for (const uint64_t id : ids) s.dropped.push_back(Dropped{id, key});
}

// Every box of the key goes, but `keep`.
bool drop_key(State& s, const std::string& key, const Box* keep = nullptr) {
    bool any = false;
    for (const Box& b : s.boxes) {
        if (!b.item || b.key != key || &b == keep) continue;
        any = true;
        drop_ids(s, key, b.ids);
        for (const Kid& k : b.kids)
            if (k.atom) drop_ids(s, key, k.atom->ids);
    }
    const size_t kept = keep ? static_cast<size_t>(keep - s.boxes.data()) : s.boxes.size();
    std::vector<Box> rest;
    rest.reserve(s.boxes.size());
    for (size_t i = 0; i < s.boxes.size(); ++i)
        if (i == kept || !s.boxes[i].item || s.boxes[i].key != key) rest.push_back(std::move(s.boxes[i]));
    s.boxes = std::move(rest);
    return any;
}

struct Value {
    uint32_t type = 1;
    Bytes bytes;
    std::optional<ItemKind> kind{};   // where it is known from the call: in the replay the stored width of a number is not
};

// What the reader finds in a value of this type under this key.
ItemKind kind_of_value(uint32_t key_type, uint32_t type, const Bytes& value) {
    if (key_type == kCovr) return value.empty() ? ItemKind::Binary : ItemKind::Picture;
    if (type == 1 || type == 2 || type == 4 || type == 5) return ItemKind::Text;
    if (type == 13 || type == 14 || type == 27) return value.empty() ? ItemKind::Binary : ItemKind::Picture;
    if (width_fits(type, value.size()) || (type == 23 && value.size() == 4) || (type == 24 && value.size() == 8)) return ItemKind::Number;
    if (type != 0) return ItemKind::Binary;
    if (((key_type == kTrkn || key_type == kDisk) && (value.size() == 6 || value.size() == 8)) || (key_type == kGnre && value.size() == 2))
        return ItemKind::Number;
    if (key_type != kGnre && int_width(key_type) != 0 && width_fits(21, value.size())) return ItemKind::Number;   // as the reader (mp4_meta.cpp)
    if (key_type == kFreeform) {
        const bool nul = std::find(value.begin(), value.end(), std::byte{0}) != value.end();
        return !nul && !decode_text(value, Encoding::Utf8, TextFallback::Latin1).replaced ? ItemKind::Text : ItemKind::Binary;
    }
    return mp4_is_text_item(key_type) ? ItemKind::Text : ItemKind::Binary;
}

void set_value(Atom& a, uint32_t key_type, Value v) {
    a.kind = v.kind ? *v.kind : kind_of_value(key_type, v.type & 0xFFFFFF, v.bytes);
    a.stored.reset();
    if (v.type == a.type && v.bytes == a.value && !a.raw.empty()) return;   // as the request wants it already
    a.type = v.type;
    a.value = std::move(v.bytes);
    a.raw.clear();
}

// S2, S3: a text given for the item of `key`; `old`: the atom it replaces.
Value encode_text(const State& s, const std::string& key, uint32_t type, std::string_view text, const Atom* old) {
    if (type == kTrkn || type == kDisk) return Value{0, pair_value(type, pair_text(key, text))};
    const size_t width = int_width(type);
    const size_t stored = old && (old->type == 0 || int_type(old->type)) && (width != 0 || old->type != 0) ? static_cast<size_t>(std::min<uint64_t>(value_now(s, *old).size, 9)) : 0;
    if (old && width_fits(old->type, stored)) return Value{old->type, integer(key, text, int_type(old->type)->is_signed, stored), ItemKind::Number};
    if (type == kGnre) return Value{0, integer(key, text, false, 2)};
    if (width != 0) {
        // Type 0 states no type, so that readers take the value for binary data: 21, in the stored width
        const bool keep = old && old->type == 0 && width_fits(21, stored);
        return Value{21, integer(key, text, true, keep ? stored : width), ItemKind::Number};
    }
    return Value{1, text_bytes(text)};
}

Atom new_atom(uint32_t key_type, Value v) {
    Atom a;
    a.kind = v.kind ? *v.kind : kind_of_value(key_type, v.type, v.bytes);
    a.type = v.type;
    a.value = std::move(v.bytes);
    return a;
}

// The first value of the key changes where it stands; without one the item is made at the end of the list.  `encode` gets the atom it replaces, or null.
// An item without a `data` atom gets a value: it is written anew, because programs that expect the atom first read nothing behind other boxes.  The mean and the
// name of a freeform item are its key and stay.
void clear_hollow(State& s, Box& b) {
    if (b.type == kFreeform || (b.kids.empty() && b.tail.empty())) return;
    b.kids.clear();
    b.tail.clear();
    s.out.infos.push_back("the item " + b.key + " held no value: it was written anew");
}

template <class Encode>
Place set_first(State& s, const std::string& shown, const ParsedKey& key, const Encode& encode) {
    size_t empty_box = s.boxes.size();
    for (size_t b = 0; b < s.boxes.size(); ++b) {
        if (!s.boxes[b].item || s.boxes[b].key != shown) continue;
        for (size_t k = 0; k < s.boxes[b].kids.size(); ++k)
            if (s.boxes[b].kids[k].atom) {
                Atom& a = *s.boxes[b].kids[k].atom;
                set_value(a, key.type, encode(&a));
                return Place{b, k};
            }
        if (empty_box == s.boxes.size()) empty_box = b;
    }
    Atom a = new_atom(key.type, encode(nullptr));
    if (empty_box < s.boxes.size()) {   // an item without a value gets one
        Box& b = s.boxes[empty_box];
        a.ids = std::exchange(b.ids, {});
        clear_hollow(s, b);
        b.kids.push_back(Kid{std::move(a), {}});
        return Place{empty_box, b.kids.size() - 1};
    }
    Box b;
    b.key = shown;
    b.type = key.type;
    if (key.type == kFreeform) {
        const auto full = [](uint32_t type, const std::string& text) {
            Bytes payload(4);
            put(payload, text_bytes(text));
            return box_bytes(type, payload);
        };
        b.kids.push_back(Kid{std::nullopt, full(mp4_type("mean"), key.mean)});
        b.kids.push_back(Kid{std::nullopt, full(mp4_type("name"), key.name)});
    }
    b.kids.push_back(Kid{std::move(a), {}});
    s.boxes.push_back(std::move(b));
    return Place{s.boxes.size() - 1, s.boxes.back().kids.size() - 1};
}

// A field holds one value: the other values and boxes of the key go.
void keep_only(State& s, const std::string& key, Place p) {
    Box& b = s.boxes[p.box];
    std::vector<Kid> kids;
    for (size_t k = 0; k < b.kids.size(); ++k) {
        if (b.kids[k].atom && k != p.kid) drop_ids(s, key, b.kids[k].atom->ids);
        else kids.push_back(std::move(b.kids[k]));
    }
    b.kids = std::move(kids);
    drop_key(s, key, &b);
}

// ---- fields

bool is_pair(Field f) { return f == Field::Track || f == Field::TrackTotal || f == Field::Disc || f == Field::DiscTotal; }

void check_slashes(Field field, const std::string* value) {
    if (!value) return;
    if ((field == Field::TrackTotal || field == Field::DiscTotal) && value->find('/') != std::string::npos)
        throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(field) + " must not contain a slash");
    if ((field == Field::Track || field == Field::Disc) && std::count(value->begin(), value->end(), '/') > 1)
        throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(field) + " has more than one slash");
}

void require_field(Field field) {
    if (field == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
    if (mp4_field_keys(field).empty())
        throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(field) + " has no item in iTunes metadata (rtng is the content advisory, not a rating)");
}

// The halves of a stored trkn or disk, a stored 0 as an empty one: the numbers of type 0, the text "n" or "n/total", an integer.  Nothing for a value that is no pair.
std::optional<Parts> stored_pair(const State& s, const Atom& a) {
    const Now now = value_now(s, a);
    const Bytes& v = now.bytes;
    const auto half = [](uint64_t n) { return n == 0 ? std::nullopt : std::optional<uint16_t>(static_cast<uint16_t>(n)); };
    if (a.type == 0) {
        if (v.size() < 6) return std::nullopt;
        return Parts{half(be(v, 2, 2)), half(be(v, 4, 2))};
    }
    if (a.type == 1) {
        std::string text;
        for (const std::byte b : v) text += static_cast<char>(std::to_integer<unsigned char>(b));
        while (!text.empty() && text.back() == '\0') text.pop_back();
        const size_t slash = text.find('/');
        const auto number = [&](std::string_view t) -> std::optional<uint64_t> {
            if (!all_digits(t) || t.size() > 5) return std::nullopt;
            uint64_t n = 0;
            for (const char c : t) n = n * 10 + static_cast<uint64_t>(c - '0');
            return n <= 0xFFFF ? std::optional<uint64_t>(n) : std::nullopt;
        };
        const std::optional<uint64_t> first = number(std::string_view(text).substr(0, slash));
        const std::optional<uint64_t> second = slash == std::string::npos ? uint64_t{0} : number(std::string_view(text).substr(slash + 1));
        if (!first || !second) return std::nullopt;
        return Parts{half(*first), half(*second)};
    }
    if (!width_fits(a.type, static_cast<size_t>(std::min<uint64_t>(now.size, 9)))) return std::nullopt;
    const uint64_t n = be(v, 0, static_cast<int>(v.size()));   // a negative one has its highest bit set
    const bool negative = int_type(a.type)->is_signed && (std::to_integer<unsigned>(v[0]) & 0x80) != 0;
    if (negative || n > 0xFFFF) return std::nullopt;
    return Parts{half(n), std::nullopt};
}

// An edited number "5/12" sets both halves, "5/" empties the total and "5" keeps it; an edited total wins over the part behind the slash.  A stored 0 is an
// empty half; with neither half left there is no item.
void apply_pair(State& s, const EditSet& edits, Field number_field, Field total_field) {
    const std::string key = mp4_field_keys(number_field).front();
    const ParsedKey parsed = require_key(key);
    Parts old;
    bool unreadable = false;
    for (Box& b : s.boxes)
        if (b.item && b.key == key)
            if (const Atom* a = b.first_atom()) {
                const std::optional<Parts> held = stored_pair(s, *a);
                unreadable = !held;
                old = held.value_or(Parts{});
                break;
            }
    Parts now = old;
    if (const FieldEdit* number = edits.find(number_field)) {
        const std::string v = number->value.value_or(std::string());
        const size_t slash = v.find('/');
        now.first = pair_part(key, std::string_view(v).substr(0, slash));
        if (slash != std::string::npos) now.second = pair_part(key, std::string_view(v).substr(slash + 1));
    }
    const FieldEdit* number_edit = edits.find(number_field);
    const bool both = number_edit && (edits.find(total_field) || number_edit->value.value_or(std::string()).find('/') != std::string::npos);
    if (unreadable && !both) s.out.warnings.push_back("the item " + key + " held a value that is no pair of numbers: the half that this change does not name is empty now");
    if (const FieldEdit* total = edits.find(total_field)) now.second = pair_part(key, total->value.value_or(std::string()));
    if (!now.first && !now.second) {
        drop_key(s, key);
        return;
    }
    const Place p = set_first(s, key, parsed, [&](const Atom* a) {
        return now == old && a && !unreadable ? Value{a->type, value_now(s, *a).bytes, a->kind} : Value{0, pair_value(parsed.type, now)};
    });
    keep_only(s, key, p);
}

// The keys of the field in this list: the name of a freeform item is one in any case (iTunes, foobar2000 and mp3tag differ in it), so that every spelling that
// is there belongs to the field; the first one is kept and changed.
std::vector<std::string> field_keys_here(const State& s, Field field) {
    std::vector<std::string> keys = mp4_field_keys(field);
    if (!keys.front().starts_with("----:")) return keys;
    std::vector<std::string> here;
    for (const Box& b : s.boxes)
        if (b.item && equal_nocase(b.key, keys.front()) && std::find(here.begin(), here.end(), b.key) == here.end()) here.push_back(b.key);
    return here.empty() ? keys : here;
}

void apply_batch(State& s, const EditSet& edits) {
    for (const FieldEdit& e : edits.edits()) {
        require_field(e.field);
        check_slashes(e.field, e.value ? &*e.value : nullptr);
    }
    bool track = false, disc = false;
    for (const FieldEdit& e : edits.edits()) {
        if (e.field == Field::Track || e.field == Field::TrackTotal) {
            if (!std::exchange(track, true)) apply_pair(s, edits, Field::Track, Field::TrackTotal);
            continue;
        }
        if (e.field == Field::Disc || e.field == Field::DiscTotal) {
            if (!std::exchange(disc, true)) apply_pair(s, edits, Field::Disc, Field::DiscTotal);
            continue;
        }
        const std::vector<std::string> keys = field_keys_here(s, e.field);
        for (size_t i = 1; i < keys.size(); ++i)
            if (drop_key(s, keys[i])) s.out.infos.push_back("the item " + keys[i] + " was removed: it holds the field " + field_name(e.field) + " beside " + keys.front());
        if (!e.value) {
            drop_key(s, keys.front());
            continue;
        }
        if (e.field == Field::Compilation && *e.value != "0" && *e.value != "1") not_representable(keys.front(), *e.value, "it is 0 or 1");
        const ParsedKey key = require_key(keys.front());
        keep_only(s, keys.front(), set_first(s, keys.front(), key, [&](const Atom* old) { return encode_text(s, keys.front(), key.type, *e.value, old); }));
    }
}

// ---- items

[[noreturn]] void refuse_dropped(const std::string& key) {
    throw Failure(AG4_UNSUPPORTED, "the item " + key + " was removed by a field change in this set of changes: a text call cannot change it");
}

Place require_id(const State& s, uint64_t id) {
    if (const std::optional<Place> p = find_live(s, id)) return *p;
    if (const Dropped* d = find_dropped(s, id)) refuse_dropped(d->key);
    throw Failure(AG4_INTERNAL, "the change names an item that the ilst does not hold");
}

// A change by key reaches the first value alone.
void warn_further_values(State& s, const std::string& shown) {
    size_t values = 0;
    for (const Box& b : s.boxes)
        if (b.item && b.key == shown) values += b.atom_count();
    if (values < 2) return;
    std::string warning = "the ilst holds " + std::to_string(values - 1) + " further values of " + shown + ": only the first was changed";
    if (std::find(s.out.warnings.begin(), s.out.warnings.end(), warning) == s.out.warnings.end()) s.out.warnings.push_back(std::move(warning));
}

// covr has no field for a type or a description: a picture is a `data` atom, its type number that of its bytes (13 JPEG, 14 PNG, 27 BMP, else none).  The
// first picture makes the item, a further one stands behind the last one of the last covr that has one.
void add_picture(State& s, const ItemChange& c) {
    if (c.key != "covr" || bytes_of(c).empty() || c.picture.type != PictureType::FrontCover || !c.description.empty())
        throw Failure(AG4_INTERNAL, "a picture change without its image, or with what covr cannot hold");
    const uint32_t type = c.picture.format == ImageFormat::Jpeg ? 13u : c.picture.format == ImageFormat::Png ? 14u : c.picture.format == ImageFormat::Bmp ? 27u : 0u;
    Atom a = new_atom(kCovr, Value{type, bytes_of(c), ItemKind::Picture});
    take_id(s, a, c.target);
    Box* holder = nullptr;
    for (Box& b : s.boxes)
        if (b.item && b.key == c.key && b.atom_count() > 0) holder = &b;
    if (holder) {
        size_t last = 0;
        for (size_t k = 0; k < holder->kids.size(); ++k)
            if (holder->kids[k].atom) last = k;
        holder->kids.insert(holder->kids.begin() + static_cast<std::ptrdiff_t>(last) + 1, Kid{std::move(a), {}});
        return;
    }
    const auto empty = std::find_if(s.boxes.begin(), s.boxes.end(), [&](const Box& b) { return b.item && b.key == c.key; });
    if (empty != s.boxes.end()) {   // an item without a value gets one, as with a set by key
        a.ids.insert(a.ids.end(), empty->ids.begin(), empty->ids.end());
        empty->ids.clear();
        clear_hollow(s, *empty);
        empty->kids.push_back(Kid{std::move(a), {}});
        return;
    }
    Box b;
    b.key = c.key;
    b.type = kCovr;
    b.kids.push_back(Kid{std::move(a), {}});
    s.boxes.push_back(std::move(b));
}

void set_by_key(State& s, const ItemChange& c) {
    const ParsedKey key = require_key(c.key);
    const std::string shown = mp4_shown_key(c.key);
    if (key.type == kCovr && c.op == ItemOp::SetText) throw Failure(AG4_UNSUPPORTED, "the item covr holds pictures, not text");
    const auto encode = [&](const Atom* old) {
        if (c.op == ItemOp::SetBytes) return Value{old ? old->type : 0, bytes_of(c)};
        return encode_text(s, shown, key.type, c.text, old);
    };
    if (const std::optional<Place> p = find_live(s, c.target); p && p->kid != kNoKid) {   // a call made or found it before
        if (key.type == kCovr) warn_further_values(s, shown);   // the call names the cover by its ID, and stays a change by key
        Atom& a = *s.boxes[p->box].kids[p->kid].atom;
        set_value(a, key.type, encode(&a));
        return;
    }
    warn_further_values(s, shown);
    const Place p = set_first(s, shown, key, encode);
    take_id(s, *s.boxes[p.box].kids[p.kid].atom, c.target);
}

// A mapped or named field: one value of the key stays, with the text, or none.
void apply_entry(State& s, const ItemChange& c) {
    std::string key = c.key;
    bool keep = c.op == ItemOp::SetEntry;
    for (Box& b : s.boxes) {
        if (!b.item || !entry_matches(TagType::Mp4Ilst, b.key, {}, MapEntry{false, c.key, {}})) continue;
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
    std::erase_if(s.boxes, [&](const Box& b) { return !(!b.item || !entry_matches(TagType::Mp4Ilst, b.key, {}, MapEntry{false, c.key, {}})) && b.ids.empty() && b.atom_count() == 0; });   // the last value takes the item with it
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
            size_t last = p.kid;
            for (size_t k = 0; k < b.kids.size(); ++k)
                if (b.kids[k].atom) last = k;
            b.kids.insert(b.kids.begin() + static_cast<std::ptrdiff_t>(last) + 1, Kid{new_atom(b.type, Value{1, text_bytes(c.text)}), {}});
            return;
        }
        case ItemOp::ReplaceText: {
            const Place p = require_id(s, c.target);
            Box& b = s.boxes[p.box];
            if (p.kid == kNoKid) throw Failure(AG4_UNSUPPORTED, "the item " + b.key + " has no value: a text call by its ID cannot change it");
            Atom& a = *b.kids[p.kid].atom;
            if (b.type == kCovr) throw Failure(AG4_UNSUPPORTED, "the item covr holds pictures, not text");
            set_value(a, b.type, encode_text(s, b.key, b.type, c.text, &a));
            return;
        }
        case ItemOp::SetEntry:
        case ItemOp::RemoveEntry: apply_entry(s, c); return;
        case ItemOp::Remove: {
            const std::optional<Place> p = find_live(s, c.target);
            if (!p) {
                if (find_dropped(s, c.target)) return;   // a field change of this set took it already
                throw Failure(AG4_INTERNAL, "the change names an item that the ilst does not hold");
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

// ---- reading the list back

Atom model_atom(const Item& item) {
    Atom a;
    if (item.id != 0) a.ids.push_back(item.id);
    a.kind = item.kind;
    a.type = item.numbers.empty() ? 0 : static_cast<uint32_t>(item.numbers[0]);
    return a;
}

void load(State& s, const TagInstance& tag, const ByteSource* src, const Limits& limits) {
    if (tag.damaged) throw Failure(AG4_UNSUPPORTED, "the ilst is damaged: it can be removed, not changed");
    const std::vector<Item>& items = tag.items;
    if (!src) {
        for (size_t i = 0; i < items.size(); ++i) {
            const bool same = i > 0 && items[i].raw.offset == items[i - 1].raw.offset;
            if (!same) {
                Box b;
                b.key = items[i].key;
                if (const std::optional<ParsedKey> k = parse_key(b.key)) b.type = k->type;
                s.boxes.push_back(std::move(b));
            }
            if (items[i].kind == ItemKind::Opaque) s.boxes.back().ids.push_back(items[i].id);
            else {
                Atom a = model_atom(items[i]);
                a.stored = Stored{items[i].raw, s.boxes.back().kids.size()};
                s.boxes.back().kids.push_back(Kid{std::move(a), {}});
            }
        }
        return;
    }
    require_within(tag.range.length, limits.max_tag_size, "the ilst");
    const Chunk chunk = read_chunk(*src, tag.range.offset, static_cast<size_t>(tag.range.length));
    if (chunk.data.size() != tag.range.length) throw Failure(AG4_INTERNAL, "the ilst lies behind the end of the source", static_cast<int64_t>(tag.range.offset));
    const std::span<const std::byte> d = chunk.data;
    const auto slice = [&](size_t from, size_t to) { return Bytes(d.begin() + static_cast<std::ptrdiff_t>(from), d.begin() + static_cast<std::ptrdiff_t>(to)); };
    s.original = slice(0, d.size());
    const std::vector<RawBox> outer = raw_boxes(d, 0, d.size());
    if (outer.size() != 1 || outer[0].type != mp4_type("ilst") || outer[0].end != d.size()) throw Failure(AG4_INTERNAL, "the ilst of the model is no ilst box");
    s.header = outer[0].header;
    size_t next = 0, at = outer[0].header;
    for (const RawBox& r : raw_boxes(d, at, d.size())) {
        at = r.end;
        Box b;
        b.type = r.type;
        b.header = r.header;
        const size_t first = next;
        while (next < items.size() && items[next].raw.offset == tag.range.offset + r.at) ++next;
        if (next == first) {   // free, skip
            b.item = false;
            b.raw = slice(r.at, r.end);
            s.boxes.push_back(std::move(b));
            continue;
        }
        b.key = items[first].key;
        const bool opaque = items[first].kind == ItemKind::Opaque;
        if (opaque) b.ids.push_back(items[first].id);
        size_t rank = first, kid_at = r.at + r.header;
        for (const RawBox& k : raw_boxes(d, kid_at, r.end)) {
            kid_at = k.end;
            if (opaque || k.type != kData) {
                b.kids.push_back(Kid{std::nullopt, slice(k.at, k.end)});
                continue;
            }
            const size_t body = k.at + k.header;
            if (rank == next || k.end - body < 8) throw Failure(AG4_INTERNAL, "the items of the model are not those of the ilst", static_cast<int64_t>(tag.range.offset + k.at));
            Atom a = model_atom(items[rank++]);
            a.type = static_cast<uint32_t>(be(d, body, 4));
            a.locale = static_cast<uint32_t>(be(d, body + 4, 4));
            a.value = slice(body + 8, k.end);
            a.header = k.header;
            a.raw = slice(k.at, k.end);
            b.kids.push_back(Kid{std::move(a), {}});
        }
        if (!opaque && rank != next) throw Failure(AG4_INTERNAL, "the items of the model are not those of the ilst", static_cast<int64_t>(tag.range.offset + r.at));
        if (kid_at < r.end) b.tail = slice(kid_at, r.end);
        s.boxes.push_back(std::move(b));
    }
    if (next != items.size()) throw Failure(AG4_INTERNAL, "the items of the model are not those of the ilst", static_cast<int64_t>(tag.range.offset));
    s.tail = slice(at, d.size());
}

std::vector<Bytes> gapless_items(const State& s) {
    std::vector<Bytes> out;
    for (const Box& b : s.boxes)
        if (b.item && b.key == kSmpbKey) out.push_back(item_bytes(b));
    return out;
}

// `src` null: the replay, which reads through `source` what it needs.
State apply_changes(const TagInstance* tag, const ByteSource* src, const std::vector<TagChange>& changes, const Limits& limits, const Mp4SourceOf* source = nullptr) {
    State s;
    s.source = source;
    if (tag) load(s, *tag, src, limits);
    if (src) s.original_gapless = gapless_items(s);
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
            throw Failure(AG4_INTERNAL, "general fields are not resolved into an ilst");
        }
    }
    return s;
}

// The list as built is read again: a list that cannot be read back, or with other values than planned, is a fault of this code and never written.
void check_built(const State& s) {
    const Bytes& d = s.out.box;
    const std::vector<RawBox> boxes = raw_boxes(d, static_cast<size_t>(s.header), d.size());
    bool right = boxes.size() == s.boxes.size() && (boxes.empty() ? s.header : boxes.back().end) + s.tail.size() == d.size();
    for (size_t i = 0; right && i < boxes.size(); ++i) {
        const size_t planned = s.boxes[i].atom_count();
        if (planned == 0) continue;
        const std::vector<RawBox> kids = raw_boxes(d, boxes[i].at + boxes[i].header, boxes[i].end);
        right = static_cast<size_t>(std::count_if(kids.begin(), kids.end(), [](const RawBox& k) { return k.type == kData; })) == planned;
    }
    if (!right) throw Failure(AG4_INTERNAL, "the new ilst does not read back as it was planned");
}

}  // namespace

bool mp4_valid_key(std::string_view key) { return parse_key(key).has_value(); }

std::string mp4_shown_key(std::string_view key) {
    const ParsedKey k = require_key(key);
    return k.type == kFreeform ? std::string(key) : mp4_type_name(k.type);
}

std::vector<std::string> mp4_field_keys(Field field) {
    switch (field) {
        case Field::Title: return {"\xC2\xA9nam"};
        case Field::Artist: return {"\xC2\xA9" "ART"};
        case Field::Album: return {"\xC2\xA9" "alb"};
        case Field::AlbumArtist: return {"aART"};
        case Field::Composer: return {"\xC2\xA9wrt", "\xC2\xA9" "com"};
        case Field::Genre: return {"\xC2\xA9gen", "gnre"};
        case Field::Year:
        case Field::Date: return {"\xC2\xA9" "day"};
        case Field::Track:
        case Field::TrackTotal: return {"trkn"};
        case Field::Disc:
        case Field::DiscTotal: return {"disk"};
        case Field::Comment: return {"\xC2\xA9" "cmt"};
        case Field::Lyrics: return {"\xC2\xA9lyr"};
        case Field::Copyright: return {"cprt"};
        case Field::Encoder: return {"\xC2\xA9too", "\xC2\xA9" "enc"};
        case Field::Bpm: return {"tmpo"};
        case Field::Isrc: return {"----:com.apple.iTunes:ISRC"};
        case Field::Compilation: return {"cpil"};
        case Field::ReplayGainTrack: return {"----:com.apple.iTunes:replaygain_track_gain"};
        case Field::ReplayGainAlbum: return {"----:com.apple.iTunes:replaygain_album_gain"};
        case Field::Rating:
        case Field::None: break;
    }
    return {};
}

void mp4_check_text(std::string_view key, std::string_view value) {
    const ParsedKey k = require_key(key);
    const std::string shown = mp4_shown_key(key);
    if (k.type == kTrkn || k.type == kDisk) (void)pair_text(shown, value);
    else if (int_width(k.type) != 0) (void)integer(shown, value, k.type != kGnre, 8);
}

void mp4_check_field(Field field, const std::string* value) {
    require_field(field);
    check_slashes(field, value);
    if (!value) return;
    const std::string key = mp4_field_keys(field).front();
    if (is_pair(field)) {
        const size_t slash = value->find('/');
        (void)pair_part(key, std::string_view(*value).substr(0, slash));
        if (slash != std::string::npos) (void)pair_part(key, std::string_view(*value).substr(slash + 1));
    } else if (field == Field::Compilation && *value != "0" && *value != "1") {
        not_representable(key, *value, "it is 0 or 1");
    } else {
        mp4_check_text(key, *value);
    }
}

bool mp4_holds_gapless(const TagInstance& tag) {
    return std::any_of(tag.items.begin(), tag.items.end(), [](const Item& i) { return i.key == kSmpbKey; });
}

const char* mp4_gapless_warning() { return "this save changes iTunSMPB, where the encoder delay and the padding for gapless playback stand"; }

std::vector<Mp4LiveItem> mp4_live_items(const TagInstance* tag, const std::vector<TagChange>& changes, const Mp4SourceOf& source) {
    const State s = apply_changes(tag, nullptr, changes, Limits{}, &source);
    std::vector<Mp4LiveItem> out;
    for (const Box& b : s.boxes) {
        if (b.atom_count() == 0) out.push_back(Mp4LiveItem{b.ids, b.key, ItemKind::Opaque});
        for (const Kid& k : b.kids)
            if (k.atom) out.push_back(Mp4LiveItem{k.atom->ids, b.key, k.atom->kind});
    }
    return out;
}

Mp4IlstBuilt build_mp4_ilst(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits) {
    State s = apply_changes(tag, &src, changes, limits);
    uint64_t count = 0, size = 0;
    Bytes payload;
    for (const Box& b : s.boxes) {
        if (b.item) count += std::max<size_t>(b.atom_count(), 1);
        const Bytes bytes = item_bytes(b);
        size += bytes.size();
        require_within(size, limits.max_tag_size, "the ilst");
        put(payload, bytes);
    }
    require_within(count, limits.max_items_per_tag, "the number of items of the ilst");
    s.out.gapless_changed = gapless_items(s) != s.original_gapless;
    put(payload, s.tail);
    if (count > 0) {
        s.out.box = box_bytes(mp4_type("ilst"), payload, s.header);
        check_built(s);
    }
    s.out.unchanged = tag && s.out.box == s.original;
    if (s.out.unchanged) {
        s.out.infos.clear();
        s.out.warnings.clear();
    }
    if (s.out.gapless_changed) s.out.warnings.push_back(mp4_gapless_warning());
    return std::move(s.out);
}

}  // namespace ag4
