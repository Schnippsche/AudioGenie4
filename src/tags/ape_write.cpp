// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/ape_write.hpp"

#include "images/image_info.hpp"
#include "tags/fields.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <variant>

namespace ag4 {
namespace {

constexpr uint64_t kBlock = 32;                  // header and footer
constexpr uint32_t kHasHeader = 0x80000000u;     // bit 31 of the tag flags: the tag has a header
constexpr uint32_t kIsHeader = 0x20000000u;      // bit 29: this block is the header
constexpr uint32_t kTagUndefined = 0x1FFFFFF8u;  // bits 28 to 3 of the flags of a header or footer (A6)
constexpr uint32_t kItemTypeBits = 6u;           // bits 2-1 of the flags of an item: 0 text, 1 binary, 2 locator, 3 reserved
constexpr uint32_t kDefinedItemBits = 7u;        // bit 0 (read only) and the type

char fold(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }   // ASCII only: std::tolower goes by the locale

bool equal_nocase(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return fold(x) == fold(y); });
}

uint32_t le32(const std::byte* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

void put32(std::vector<std::byte>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

std::vector<std::byte> bytes_of(std::string_view s) {
    std::vector<std::byte> b(s.size());
    if (!s.empty()) std::memcpy(b.data(), s.data(), s.size());
    return b;
}

bool high_byte(std::string_view s) {
    return std::any_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) > 0x7E; });
}

// The key as messages name it (they reach the ABI as UTF-8): the stored key bytes may hold bytes above 0x7E (the reader accepts them).
std::string shown(std::string_view key) { return ape_printable_key(key); }

// One item of the tag as it is built: its stored key bytes, its flags and its value.
struct Entry {
    uint64_t id = 0;                 // the ID of the item in the model, or the one a call gave a new item (0: none)
    std::string key;                 // the key bytes as they are stored
    uint32_t flags = 0;
    std::vector<std::byte> value;
    bool opaque = false;             // the reader keeps it as it is (ItemKind::Opaque): a forbidden key, a type 3 item, too many values
    bool cleared = false;            // the flags were cleared and reported
    bool touched = false;            // new, or its value was changed: the reader's split of its values is checked (P6)
    unsigned type() const { return (flags >> 1) & 3; }
    bool text_like() const { return !opaque && (type() == 0 || type() == 2); }
    bool has_value() const {
        return std::any_of(value.begin(), value.end(), [](std::byte b) { return b != std::byte{0}; });   // the reader keeps non-empty values only
    }
    uint64_t size() const { return 8 + uint64_t{key.size()} + 1 + value.size(); }
};

// The first value of an item as text (up to the first NUL): the one Track and Disc split.
std::string first_value(const Entry& e) {
    std::string s;
    for (std::byte b : e.value) {
        if (b == std::byte{0}) break;
        s.push_back(static_cast<char>(b));
    }
    return s;
}

struct State {
    std::vector<Entry> entries;
    ApeBuilt out;
    std::vector<Entry> original;   // the items as they were read, to tell whether the changes left them as they were
    std::vector<uint64_t> erased;  // the IDs of the items a field removal of this set erased
};

Entry read_entry(const Item& item, const ByteSource& src, uint64_t tag_length) {
    if (item.raw.length < 9 || item.raw.length > tag_length) throw Failure(AG4_INTERNAL, "an item of the APE tag has no valid range");
    std::vector<std::byte> raw(static_cast<size_t>(item.raw.length));
    read_exact(src, item.raw.offset, raw);
    const uint32_t value_size = le32(raw.data());
    Entry e;
    e.id = item.id;
    e.flags = le32(raw.data() + 4);
    size_t nul = 8;
    while (nul < raw.size() && raw[nul] != std::byte{0}) ++nul;
    if (nul >= raw.size() || raw.size() - nul - 1 != value_size) throw Failure(AG4_INTERNAL, "an item of the APE tag does not match its range");
    e.key.assign(reinterpret_cast<const char*>(raw.data() + 8), nul - 8);
    e.value.assign(raw.begin() + static_cast<std::ptrdiff_t>(nul) + 1, raw.end());
    e.opaque = item.kind == ItemKind::Opaque;
    return e;
}

// P1: the flags of a changed item are its type bits only; a cleared read-only bit is told, other bits are a warning.
void clear_flags(Entry& e, ApeBuilt& out) {
    if (e.cleared) return;
    e.cleared = true;
    if (e.flags & 1u) out.infos.push_back("the item " + shown(e.key) + " of the APE tag was read only: the flag was cleared");
    if (e.flags & ~kDefinedItemBits) out.warnings.push_back("the item " + shown(e.key) + " of the APE tag had undefined flag bits: they were cleared");
    e.flags &= kItemTypeBits;
}

// Gives an item a value; an item that already has this value is not changed.
void set_value(State& s, Entry& e, std::vector<std::byte> value) {
    if (value == e.value) return;
    clear_flags(e, s.out);
    e.value = std::move(value);
    e.touched = true;
}

Entry* find_id(State& s, uint64_t id) {
    if (id == 0) return nullptr;
    for (Entry& e : s.entries)
        if (e.id == id) return &e;
    return nullptr;
}

bool was_erased(const State& s, uint64_t id) { return id != 0 && std::find(s.erased.begin(), s.erased.end(), id) != s.erased.end(); }

// The item a text change names.  An item a field removal of this set erased cannot take a text (I1: refused, never written elsewhere); an ID
// that names no item at all is a bug of the caller.
Entry& require_id(State& s, uint64_t id) {
    Entry* e = find_id(s, id);
    if (!e && was_erased(s, id)) throw Failure(AG4_UNSUPPORTED, "the item was removed by a field removal in this set of changes: a text call cannot change it");
    if (!e) throw Failure(AG4_INTERNAL, "the change names an item that the APE tag does not hold");
    return *e;
}

// A new item, behind the existing ones; its ID is no longer one a field removal erased.
void add_entry(State& s, Entry n) {
    n.touched = true;
    std::erase(s.erased, n.id);
    s.entries.push_back(std::move(n));
}

[[noreturn]] void refuse_item(const Entry& e, const char* what) {
    throw Failure(AG4_UNSUPPORTED, "the item " + shown(e.key) + " of the APE tag is " + what + ": a text call cannot change it");
}

void require_text_like(const Entry& e) {
    if (e.opaque) refuse_item(e, "kept as it is");
    if (!e.text_like()) refuse_item(e, "a binary item");
}

// The item a field is read from (and changed in): the first key of the field with an item of type 0 or 2 that has a value, else the first item of
// any of its keys.  nullptr: none.
Entry* find_field_entry(State& s, std::span<const std::string_view> keys) {
    for (std::string_view key : keys)
        for (Entry& e : s.entries)
            if (equal_nocase(e.key, key) && e.text_like() && e.has_value()) return &e;
    for (std::string_view key : keys)
        for (Entry& e : s.entries)
            if (!e.opaque && equal_nocase(e.key, key)) return &e;   // an opaque item is no item of the field for the reader either
    return nullptr;
}

bool is_part_field(Field f) { return f == Field::Track || f == Field::TrackTotal || f == Field::Disc || f == Field::DiscTotal; }
bool is_total_field(Field f) { return f == Field::TrackTotal || f == Field::DiscTotal; }

void split_parts(const std::string& v, std::string& number, std::string& total) {
    const size_t slash = v.find('/');
    number = v.substr(0, slash);
    total = slash == std::string::npos ? std::string() : v.substr(slash + 1);
}

void erase_entry(State& s, size_t i) {
    if (s.entries[i].id != 0) s.erased.push_back(s.entries[i].id);
    s.entries.erase(s.entries.begin() + static_cast<std::ptrdiff_t>(i));
}

void set_field(State& s, Field f, const std::string& value) {
    ape_check_field_value(f, &value, s.out.version);
    Entry* e = find_field_entry(s, ape_field_keys(f));
    if (e && (e->opaque || !e->text_like()))
        throw Failure(AG4_UNSUPPORTED, "the item " + shown(e->key) + " of the APE tag is " + (e->opaque ? "kept as it is" : "a binary item") +
                                           ": the field cannot be written into it");
    std::string text = value;
    if (is_part_field(f)) {
        std::string number, total;
        if (e) split_parts(first_value(*e), number, total);
        if (is_total_field(f)) text = value.empty() ? number : number + "/" + value;   // an empty part is no part
        else if (value.find('/') == std::string::npos) text = total.empty() ? value : value + "/" + total;   // a number with a slash sets both parts
        if (text.empty()) {   // neither part is left: no item, as in a Vorbis comment (R6)
            if (e) erase_entry(s, static_cast<size_t>(e - s.entries.data()));
            return;
        }
    }
    if (e) {
        set_value(s, *e, bytes_of(text));
    } else {
        Entry n;
        n.key = std::string(ape_write_key(f));
        n.value = bytes_of(text);
        add_entry(s, std::move(n));
    }
}

// The items the reader takes the field from go (of Track and Disc: the part of the value).
void remove_items_of(State& s, Field f) {
    const std::span<const std::string_view> keys = ape_field_keys(f);
    const auto of_field = [&](const Entry& e) {
        return e.text_like() &&
               std::any_of(keys.begin(), keys.end(), [&](std::string_view k) { return equal_nocase(e.key, k); });
    };
    if (!is_part_field(f)) {
        for (size_t i = 0; i < s.entries.size();) {
            if (of_field(s.entries[i])) erase_entry(s, i);
            else ++i;
        }
        return;
    }
    // Track and Disc: the other part of the value stays; an item with neither part left goes
    for (size_t i = 0; i < s.entries.size();) {
        Entry& e = s.entries[i];
        if (!of_field(e)) {
            ++i;
            continue;
        }
        if (is_total_field(f) && first_value(e).find('/') == std::string::npos) {   // no total to remove: the item stays, also an empty one
            ++i;
            continue;
        }
        std::string number, total;
        split_parts(first_value(e), number, total);
        const std::string keep = is_total_field(f) ? number : (total.empty() ? std::string() : "/" + total);
        if (keep.empty()) {
            erase_entry(s, i);
            continue;
        }
        set_value(s, e, bytes_of(keep));
        ++i;
    }
}

void remove_field(State& s, Field f) {
    ape_check_field_value(f, nullptr, s.out.version);
    remove_items_of(s, f);
}

// A batch of the general fields (step 7a): the calls per tag in the order of the set, except that Date decides over Year, a removal of Date too (Q4, as in
// the INFO list).
void apply_batch(State& s, const EditSet& edits) {
    const bool date = edits.find(Field::Date) != nullptr;
    for (const FieldEdit& e : edits.edits()) {
        if (e.field == Field::Year && date) continue;
        if (e.value && e.value->empty()) {   // the rule of ag4_set_field, which a call per tag has no more (A8)
            ape_check_field_value(e.field, &*e.value, s.out.version);
            throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "an APE item cannot be empty: it would read back as no value");
        }
        if (e.value) set_field(s, e.field, *e.value);
        else remove_field(s, e.field);
    }
}

// SetText and SetBytes: the item of the target, else the first item of the key (A7: a warning names the others that differ only in case).  An item
// found by its key that has no ID yet (a field of this set made it) takes the ID of the change, so that a later change by that ID reaches it (I1,
// as the ID3v2 codec does for a frame a field wrote).
Entry* find_for_set(State& s, const ItemChange& c) {
    if (Entry* e = find_id(s, c.target)) return e;
    Entry* chosen = nullptr;
    for (Entry& e : s.entries)
        if (equal_nocase(e.key, c.key)) {
            chosen = &e;
            break;
        }
    if (!chosen) return nullptr;
    if (chosen->id == 0 && c.target != 0) {
        chosen->id = c.target;
        std::erase(s.erased, c.target);
    }
    std::string others;
    for (const Entry& e : s.entries)
        if (&e != chosen && equal_nocase(e.key, chosen->key) && e.key != chosen->key) others += (others.empty() ? "" : ", ") + shown(e.key);
    if (!others.empty())
        s.out.warnings.push_back("the APE tag has several items whose keys differ only in case: the item " + shown(chosen->key) + " was changed, " + others +
                                 " left as it is");
    return chosen;
}

// A mapped or named field: one item of the key stays, with the text, or none.  A binary item is no value of a field: it stays, and a set refuses it.
void apply_entry(State& s, const ItemChange& c) {
    Entry* kept = nullptr;
    std::vector<Entry> entries;
    entries.reserve(s.entries.size() + 1);
    for (Entry& e : s.entries) {
        const bool named = equal_nocase(e.key, c.key) && !e.opaque && e.text_like();
        if (named && (c.op == ItemOp::RemoveEntry || kept)) {
            if (e.id != 0) s.erased.push_back(e.id);
            continue;
        }
        entries.push_back(std::move(e));
        if (named) kept = &entries.back();   // the vector does not grow past its reserve
    }
    s.entries = std::move(entries);
    if (c.op == ItemOp::RemoveEntry) return;
    ape_check_text(c.text, s.out.version);
    if (kept) {
        set_value(s, *kept, bytes_of(c.text));
        return;
    }
    if (const auto binary = std::find_if(s.entries.begin(), s.entries.end(), [&](const Entry& e) { return equal_nocase(e.key, c.key); }); binary != s.entries.end()) require_text_like(*binary);
    Entry n;
    n.key = c.key;
    n.value = bytes_of(c.text);
    add_entry(s, std::move(n));
}

void apply_item(State& s, const ItemChange& c) {
    switch (c.op) {
        case ItemOp::SetText: {
            if (!ape_valid_key(c.key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + shown(c.key) + "\" is not a valid key of an APE item");
            ape_check_text(c.text, s.out.version);
            Entry* e = find_for_set(s, c);
            if (e) {
                require_text_like(*e);
                set_value(s, *e, bytes_of(c.text));
            } else {
                Entry n;
                n.id = c.target;
                n.key = c.key;
                n.value = bytes_of(c.text);
                add_entry(s, std::move(n));
            }
            return;
        }
        case ItemOp::SetBytes: {
            if (!ape_valid_key(c.key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + shown(c.key) + "\" is not a valid key of an APE item");
            if (s.out.version < 2000) throw Failure(AG4_UNSUPPORTED, "an APE v1 tag knows no binary items");
            Entry* e = find_for_set(s, c);
            if (e) {
                if (e->opaque || e->type() != 1) refuse_item(*e, e->opaque ? "kept as it is" : "a text or locator item");
                set_value(s, *e, bytes_of(c));
            } else {
                Entry n;
                n.id = c.target;
                n.key = c.key;
                n.flags = 2;   // type 1: binary
                n.value = bytes_of(c);
                add_entry(s, std::move(n));
            }
            return;
        }
        case ItemOp::AppendText: {
            ape_check_append(c.text, s.out.version);
            Entry& e = require_id(s, c.target);
            require_text_like(e);
            std::vector<std::byte> v = e.value;
            v.push_back(std::byte{0});   // behind an empty value too: it is the first of two then
            const std::vector<std::byte> add = bytes_of(c.text);
            v.insert(v.end(), add.begin(), add.end());
            set_value(s, e, std::move(v));
            return;
        }
        case ItemOp::ReplaceText: {
            ape_check_text(c.text, s.out.version);
            Entry& e = require_id(s, c.target);
            require_text_like(e);
            set_value(s, e, bytes_of(c.text));
            return;
        }
        case ItemOp::AddPicture: {
            if (c.withdrawn) return;   // added and removed again in this set (P3): no item
            if (s.out.version < 2000) throw Failure(AG4_UNSUPPORTED, "an APE v1 tag knows no binary items: a picture cannot be written into it");
            if (bytes_of(c).empty() || static_cast<unsigned>(c.picture.type) > 20 || c.key != ape_cover_key(c.picture.type))
                throw Failure(AG4_INTERNAL, "a picture change without its image or with a key that is no cover key of its type");
            if (c.description.find('\0') != std::string::npos) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the description has a NUL: a NUL ends the file name of a cover item");
            for (const Entry& e : s.entries)
                if (equal_nocase(e.key, c.key)) throw Failure(AG4_INTERNAL, "the APE tag already holds an item with the key " + shown(c.key) + ": the call refuses the picture");
            // the value: the file name in UTF-8 (the description; without one cover.<extension of the format>, or cover for a format that is not known, O4), a zero byte, the image
            const std::string extension(image_extension(c.picture.format, c.picture.mime == "image/heic"));   // empty for a format AG4 does not know
            const std::string name = !c.description.empty() ? c.description : extension.empty() ? "cover" : "cover." + extension;
            Entry n;
            n.id = c.target;
            n.key = c.key;
            n.flags = 2;   // type 1: binary
            n.value = bytes_of(name);
            n.value.push_back(std::byte{0});
            n.value.insert(n.value.end(), bytes_of(c).begin(), bytes_of(c).end());
            add_entry(s, std::move(n));
            return;
        }
        case ItemOp::SetEntry:
        case ItemOp::RemoveEntry: apply_entry(s, c); return;
        case ItemOp::Remove: {
            Entry* e = find_id(s, c.target);
            if (!e && was_erased(s, c.target)) return;   // a field removal of this set took it already: nothing is left to remove
            if (!e) throw Failure(AG4_INTERNAL, "the change names an item that the APE tag does not hold");
            s.entries.erase(s.entries.begin() + (e - s.entries.data()));
            return;
        }
    }
    throw Failure(AG4_INTERNAL, "an unknown item operation");
}

void put_block(std::vector<std::byte>& out, uint32_t version, uint32_t size, uint32_t count, uint32_t flags) {
    static constexpr std::array<char, 8> kPreamble = {'A', 'P', 'E', 'T', 'A', 'G', 'E', 'X'};
    for (char c : kPreamble) out.push_back(static_cast<std::byte>(c));
    put32(out, version);
    put32(out, size);
    put32(out, count);
    put32(out, flags);
    out.resize(out.size() + 8, std::byte{0});
}

}  // namespace

bool ape_valid_key(std::string_view key) {
    if (key.size() < 2 || key.size() > 255) return false;
    if (std::any_of(key.begin(), key.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E; }))
        return false;
    return key != "ID3" && key != "TAG" && key != "OggS" && key != "MP+";
}

std::string ape_printable_key(std::string_view key) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(key.size());
    for (const char c : key) {
        const auto b = static_cast<unsigned char>(c);
        if (b >= 0x20 && b <= 0x7E) {
            out.push_back(c);
        } else {
            out += "\\x";
            out.push_back(kHex[b >> 4]);
            out.push_back(kHex[b & 0xF]);
        }
    }
    return out;
}

std::string ape_cover_key(PictureType type) {
    // the names between "Cover Art (" and ")" in the order of the picture types 0 to 20 (the key recommendations, the saved wiki page "APE key" of 2026-11-06)
    static constexpr std::array<std::string_view, 21> kNames = {
        "Other",       "Icon",       "Other Icon",       "Front",             "Back",    "Leaflet",    "Media",
        "Lead Artist", "Artist",     "Conductor",        "Band",              "Composer", "Lyricist",  "Recording Location",
        "During Recording", "During Performance", "Video Capture", "Fish", "Illustration", "Band Logotype", "Publisher Logotype"};
    const auto i = static_cast<size_t>(type);
    if (i >= kNames.size()) return {};
    return "Cover Art (" + std::string(kNames[i]) + ")";
}

std::string_view ape_write_key(Field f) {
    const std::span<const std::string_view> keys = ape_field_keys(f);
    return keys.empty() ? std::string_view() : keys.front();
}

void ape_check_tag(const TagInstance& tag) {
    if (tag.damaged) throw Failure(AG4_UNSUPPORTED, "the APE tag is damaged: it can be removed, not changed");
    // the reader finds a tag at the start by its header (version 2) and takes the version from the footer: written as version 1, without a header, it would be lost
    if (tag.position == TagPosition::Start && tag.type == TagType::Ape1)
        throw Failure(AG4_UNSUPPORTED, "the header of the APE tag at the start says version 2, its footer version 1: it can be removed, not changed");
}

void ape_check_field_value(Field f, const std::string* value, uint32_t version) {
    if (f == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
    if (!value) return;
    if (value->find('\0') != std::string::npos) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the value has a NUL: a NUL separates the values of an APE item");
    if (version < 2000 && high_byte(*value)) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "an APE v1 tag declares no encoding: the value must be ASCII");
    const size_t slashes = static_cast<size_t>(std::count(value->begin(), value->end(), '/'));
    if (is_total_field(f) && slashes > 0) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "a total holds no slash");
    if ((f == Field::Track || f == Field::Disc) && slashes > 1) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "a number holds one slash at most");
}

void ape_check_text(const std::string& value, uint32_t version) {
    if (value.find('\0') != std::string::npos) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the text has a NUL: a NUL separates the values of an APE item");
    if (version < 2000 && high_byte(value)) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "an APE v1 tag declares no encoding: the text must be ASCII");
}

void ape_check_append(const std::string& value, uint32_t version) {
    if (value.empty()) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "an empty value cannot be appended: a zero byte at the end of an APE item ends no value");
    ape_check_text(value, version);
}

namespace {

// Whether a byte of [at, end) is not zero.
bool any_byte_set(const ByteSource& src, uint64_t at, uint64_t end) {
    std::vector<std::byte> part(static_cast<size_t>(std::min<uint64_t>(end - at, 65536)));
    for (; at < end; at += part.size()) {
        part.resize(static_cast<size_t>(std::min<uint64_t>(end - at, part.size())));
        read_exact(src, at, part);
        if (std::any_of(part.begin(), part.end(), [](std::byte b) { return b != std::byte{0}; })) return true;
    }
    return false;
}

}  // namespace

ApeBuilt build_ape_changes(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits, uint32_t new_version) {
    State s;
    s.out.version = new_version;
    s.out.header = new_version >= 2000;   // APE 1.0 has no header
    if (tag) {
        bool footer_there = true;   // a tag at the start may have its header alone (bit 30 of the flags); it is written with both
        ape_check_tag(*tag);
        require_within(tag->range.length, limits.max_tag_size, "the APE tag");
        s.out.version = tag->type == TagType::Ape1 ? 1000 : 2000;
        s.out.header = false;
        if (s.out.version >= 2000) {
            // the form of the tag as it stands (A6), and the flag bits the rewriting clears
            if (tag->range.length < kBlock) throw Failure(AG4_INTERNAL, "the APE tag is shorter than its footer");
            std::array<std::byte, kBlock> footer{};
            read_exact(src, tag->range.offset + tag->range.length - kBlock, footer);
            if (std::memcmp(footer.data(), "APETAGEX", 8) != 0) footer_there = false;
            uint32_t flags = footer_there ? le32(footer.data() + 20) : 0;
            if (tag->range.length >= 2 * kBlock || !footer_there) {
                std::array<std::byte, kBlock> header{};
                read_exact(src, tag->range.offset, header);
                const uint32_t header_flags = le32(header.data() + 20);
                if (std::memcmp(header.data(), "APETAGEX", 8) == 0 && (header_flags & kIsHeader)) {
                    s.out.header = true;
                    if (tag->range.length < 2 * kBlock) footer_there = false;   // one block that is the header
                    flags |= header_flags & ~kIsHeader & ~kHasHeader;   // the undefined and the read-only bits of both blocks
                }
            }
            if (!footer_there && !s.out.header) throw Failure(AG4_INTERNAL, "the APE tag has neither a header nor a footer");
            if (!footer_there) s.out.infos.push_back("the APE tag had no footer: it was written with one");
            if (flags & 1u) s.out.infos.push_back("the APE tag was read only: the flag was cleared");
            if (flags & kTagUndefined) s.out.warnings.push_back("the APE tag had undefined flag bits: they were cleared");
        }
        for (const Item& item : tag->items) s.entries.push_back(read_entry(item, src, tag->range.length));
        s.original = s.entries;
        // bytes behind the last item the footer counts: only zeros are nothing (the reader stops at the count; a tag whose items are broken off is damaged)
        const uint64_t behind = tag->items.empty() ? tag->range.offset + (s.out.header ? kBlock : 0) : tag->items.back().raw.end();
        const uint64_t end = tag->range.end() - (footer_there ? kBlock : 0);
        if (behind < end && any_byte_set(src, behind, end))
            s.out.warnings.push_back("APE tag: " + std::to_string(end - behind) + " bytes behind the last item (from offset " + std::to_string(behind) + ") were dropped");
    }
    for (const TagChange& change : changes) {
        if (const FieldEdit* f = std::get_if<FieldEdit>(&change)) {
            if (f->value) set_field(s, f->field, *f->value);
            else remove_field(s, f->field);
        } else if (const ItemChange* c = std::get_if<ItemChange>(&change)) {
            apply_item(s, *c);
        } else {
            apply_batch(s, std::get<ResolvedBatch>(change).edits);
        }
    }
    s.out.unchanged = tag && s.entries.size() == s.original.size() &&
                      std::equal(s.entries.begin(), s.entries.end(), s.original.begin(), [](const Entry& a, const Entry& b) {
                          return a.key == b.key && a.flags == b.flags && a.value == b.value;
                      });
    if (s.out.unchanged) {
        s.out.warnings.clear();
        s.out.infos.clear();
    }

    if (!tag) {
        std::stable_sort(s.entries.begin(), s.entries.end(), [](const Entry& a, const Entry& b) { return a.size() < b.size(); });   // N14
    }
    uint64_t total = 0;
    for (const Entry& e : s.entries) {
        if (e.value.size() > UINT32_MAX) throw Failure(AG4_LIMIT_EXCEEDED, "the value of the APE item " + shown(e.key) + " exceeds the 2^32 - 1 bytes of its size field");
        total += e.size();
    }
    // a changed text or locator with more values than MaxItemsPerTag would read back opaque (src/tags/ape.cpp): counted by the reader's own split
    for (const Entry& e : s.entries) {
        if (!e.touched || !e.text_like()) continue;
        try {
            (void)split_values(e.value, Encoding::Utf8, limits.max_items_per_tag);
        } catch (const Failure& f) {
            if (f.status() != AG4_LIMIT_EXCEEDED) throw;
            throw Failure(AG4_LIMIT_EXCEEDED, "the APE item " + shown(e.key) + " would hold more than " + std::to_string(limits.max_items_per_tag) +
                                                  " values (MaxItemsPerTag): the reader would not read it back");
        }
    }
    require_within(s.entries.size(), limits.max_items_per_tag, "the number of items of the APE tag");
    if (total + kBlock > UINT32_MAX) throw Failure(AG4_LIMIT_EXCEEDED, "the APE tag exceeds the 2^32 - 1 bytes of its size field");
    require_within(total + kBlock * (s.out.header && s.out.version >= 2000 ? 2 : 1), limits.max_tag_size, "the APE tag");

    s.out.items.reserve(static_cast<size_t>(total));
    for (const Entry& e : s.entries) {
        put32(s.out.items, static_cast<uint32_t>(e.value.size()));
        put32(s.out.items, e.flags);
        const std::vector<std::byte> key = bytes_of(e.key);
        s.out.items.insert(s.out.items.end(), key.begin(), key.end());
        s.out.items.push_back(std::byte{0});
        s.out.items.insert(s.out.items.end(), e.value.begin(), e.value.end());
    }
    s.out.count = static_cast<uint32_t>(s.entries.size());
    return std::move(s.out);
}

std::vector<std::byte> finish_ape_tag(const ApeBuilt& built) {
    const uint64_t size = uint64_t{built.items.size()} + kBlock;   // items and footer, not the header
    if (size > UINT32_MAX) throw Failure(AG4_LIMIT_EXCEEDED, "the APE tag exceeds the 2^32 - 1 bytes of its size field");
    const bool v2 = built.version >= 2000;
    const bool header = v2 && built.header;
    const uint32_t flags = header ? kHasHeader : 0;   // bit 30 never: the footer is always written (the reader reads a tag by it, also at the start); APE 1.0 uses no flags
    std::vector<std::byte> out;
    out.reserve(static_cast<size_t>(size + (header ? kBlock : 0)));
    if (header) put_block(out, built.version, static_cast<uint32_t>(size), built.count, flags | kIsHeader);
    out.insert(out.end(), built.items.begin(), built.items.end());
    put_block(out, built.version, static_cast<uint32_t>(size), built.count, flags);
    return out;
}

}  // namespace ag4
