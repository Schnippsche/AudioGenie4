// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/riff_info_write.hpp"

#include "abi/guard.hpp"
#include "tags/fields_write.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <span>
#include <variant>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

void put32(Bytes& out, uint64_t v, ChunkOrder order) {
    if (v > 0xFFFFFFFFull) throw Failure(AG4_LIMIT_EXCEEDED, "an INFO chunk does not fit the 32-bit size of a RIFF chunk");
    for (int i = 0; i < 4; ++i) {
        const int shift = 8 * (order == ChunkOrder::Little ? i : 3 - i);
        out.push_back(static_cast<std::byte>((v >> shift) & 0xFF));
    }
}

void put_id(Bytes& out, const std::string& id) {
    for (size_t i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>(i < id.size() ? static_cast<unsigned char>(id[i]) : ' '));
}

// One subchunk: ID, size, the ZSTR, a pad byte for an odd size.
void put_subchunk(Bytes& out, const std::string& id, const Bytes& text, ChunkOrder order) {
    put_id(out, id);
    put32(out, uint64_t{text.size()} + 1, order);
    out.insert(out.end(), text.begin(), text.end());
    out.push_back(std::byte{0});
    if ((text.size() + 1) % 2 != 0) out.push_back(std::byte{0});
}

// The track number: "n" or "n/total" in one subchunk, IPRT (as FFmpeg and TagLib write it) or ITRK.
bool is_track(Field f) { return f == Field::Track || f == Field::TrackTotal; }

void check_track(const FieldEdit& e) {
    if (!e.value) return;
    if (e.field == Field::TrackTotal && e.value->find('/') != std::string::npos)
        throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(e.field) + " must not contain a slash");
    if (e.field == Field::Track && std::count(e.value->begin(), e.value->end(), '/') > 1)
        throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(e.field) + " has more than one slash");
}

// The value after the edits of the number and of the total (nullptr: not edited): a part that is not edited stays, a number with a slash sets both, as in TRCK.
std::optional<std::string> track_value(const std::string& old, const FieldEdit* number, const FieldEdit* total) {
    const auto split = [](const std::string& v, std::string& n, std::string& t) {
        const size_t slash = v.find('/');
        n = v.substr(0, slash);
        if (slash != std::string::npos) t = v.substr(slash + 1);
    };
    std::string n, t;
    split(old, n, t);
    if (number) split(number->value.value_or(std::string()), n, t);
    if (total) t = total->value.value_or(std::string());
    if (!t.empty()) n += "/" + t;
    const bool set = (number && number->value) || (total && total->value);
    return n.empty() && !set ? std::nullopt : std::optional<std::string>(n);
}

// Of IPRT and ITRK the one the field reads: the first with a text (`text_of` gives it, nullopt without the subchunk), else the first there, else IPRT.
struct TrackPlace {
    std::string id = "IPRT";
    std::string other = "ITRK";
    std::string text;
};
template <class TextOf>
TrackPlace track_place(const TextOf& text_of) {
    const std::optional<std::string> iprt = text_of("IPRT"), itrk = text_of("ITRK");
    if (itrk && (!iprt || (iprt->empty() && !itrk->empty()))) return {"ITRK", "IPRT", *itrk};
    return {"IPRT", "ITRK", iprt.value_or(std::string())};
}

bool four_digits(const std::string& s) {
    return s.size() >= 4 && std::all_of(s.begin(), s.begin() + 4, [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

std::optional<std::string> info_id(Field f) {
    switch (f) {
        case Field::Title: return "INAM";
        case Field::Artist: return "IART";
        case Field::Album: return "IPRD";
        case Field::Year:
        case Field::Date: return "ICRD";
        case Field::Genre: return "IGNR";
        case Field::Comment: return "ICMT";
        case Field::Copyright: return "ICOP";
        case Field::Encoder: return "ISFT";
        case Field::Track:
        case Field::TrackTotal: return "IPRT";
        default: return std::nullopt;
    }
}

std::optional<Bytes> encode_info_text(const std::string& utf8, Encoding encoding) {
    if (encoding == Encoding::Utf8) {
        (void)utf8_code_points(utf8, "the INFO value");   // valid UTF-8 without NUL, or Failure(ValueNotRepresentable)
        Bytes out;
        for (char c : utf8) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
        return out;
    }
    if (encoding == Encoding::Fallback) {   // no CSET: ISO 8859-1 where the reader reads the same text from it, else UTF-8
        std::optional<Bytes> single = encode_info_text(utf8, Encoding::Latin1);
        return single && !reads_as_utf8(*single) ? single : encode_info_text(utf8, Encoding::Utf8);
    }
    if (encoding != Encoding::Latin1 && encoding != Encoding::Windows1252) return std::nullopt;
    const TextFallback single = encoding == Encoding::Windows1252 ? TextFallback::Windows1252 : TextFallback::Latin1;
    Bytes out;
    for (char32_t cp : utf8_code_points(utf8, "the INFO value")) {
        const std::optional<uint8_t> byte = encode_single_byte(cp, single);
        if (!byte) return std::nullopt;
        out.push_back(static_cast<std::byte>(*byte));
    }
    return out;
}

InfoBuilt build_riff_info(const TagInstance* tag, const ByteSource& src, const EditSet& edits, Encoding encoding, ChunkOrder order, bool skip_unrepresentable) {
    InfoBuilt built;
    // The value of each edited INFO ID: no text = removed; an ID that is not listed is unchanged.
    struct Target {
        std::string id;
        std::optional<Bytes> text;
        bool done = false;
    };
    std::vector<Target> targets;
    auto target_of = [&](const std::string& id) -> Target* {
        for (Target& t : targets)
            if (t.id == id) return &t;
        return nullptr;
    };
    const FieldEdit* date = edits.find(Field::Date);
    std::string old_icrd;
    if (tag)
        for (const Item& i : tag->items)
            if (i.key == "ICRD" && !i.texts.empty()) {
                old_icrd = i.texts[0];
                break;
            }
    const TrackPlace track = track_place([&](const char* id) {
        std::optional<std::string> text;
        if (tag)
            for (const Item& i : tag->items)
                if (i.key == id && !i.texts.empty() && (!text || text->empty())) text = i.texts[0];
        return text;
    });
    for (const FieldEdit& e : edits.edits()) {
        std::optional<std::string> id = info_id(e.field);
        if (!id) continue;
        if (is_track(e.field)) {
            check_track(e);
            if (target_of(track.id)) continue;   // the pair is one value
            id = track.id;
        }
        if (e.field == Field::Year && date) continue;   // Date wins when both are edited
        std::optional<std::string> value = e.value;
        // a year in front of a date that begins with a year replaces only the year
        if (e.field == Field::Year && value && four_digits(old_icrd) && value->size() == 4 && four_digits(*value)) value = *value + old_icrd.substr(4);
        if (is_track(e.field)) value = track_value(track.text, edits.find(Field::Track), edits.find(Field::TrackTotal));
        Target t{*id, std::nullopt, false};
        if (value) {
            std::optional<Bytes> text = encode_info_text(*value, encoding);
            if (!text) {
                if (!skip_unrepresentable)
                    throw Failure(AG4_VALUE_NOT_REPRESENTABLE, std::string("the value of ") + field_name(e.field) + " cannot be written in the text encoding of the INFO list");
                built.warnings.push_back(std::string("the INFO list keeps its old ") + field_name(e.field) + ": the new value cannot be written in its text encoding");
                continue;
            }
            t.text = std::move(text);
        }
        if (Target* old = target_of(*id))
            *old = std::move(t);
        else
            targets.push_back(std::move(t));
        if (is_track(e.field)) targets.push_back(Target{track.other, std::nullopt, false});
    }

    Bytes body;
    if (tag)
        for (const Item& i : tag->items) {
            Target* t = target_of(i.key);
            if (!t) {   // unchanged: the stored bytes and the pad byte
                const Chunk raw = read_chunk(src, i.raw.offset, static_cast<size_t>(i.raw.length));
                if (raw.data.size() != i.raw.length) throw Failure(AG4_INTERNAL, "an INFO subchunk cannot be read again");
                body.insert(body.end(), raw.data.begin(), raw.data.end());
                if (i.raw.length % 2 != 0) body.push_back(std::byte{0});
                continue;
            }
            if (t->done || !t->text) continue;   // a later subchunk of an edited ID, or a removed one
            put_subchunk(body, t->id, *t->text, order);
            t->done = true;
        }
    for (Target& t : targets)
        if (!t.done && t.text) put_subchunk(body, t.id, *t.text, order);
    if (body.empty()) return built;   // no subchunk left (P2: the planner removes the list)
    put_id(built.chunk, "LIST");
    put32(built.chunk, 4 + uint64_t{body.size()}, order);
    put_id(built.chunk, "INFO");
    built.chunk.insert(built.chunk.end(), body.begin(), body.end());
    return built;
}

// ---- writing per tag

namespace {

struct InfoEntry {
    std::string id;               // the four bytes of the subchunk ID
    std::vector<uint64_t> ids;    // every item ID that reaches it: the model's, the targets of the calls that made or found it
    Bytes raw;                    // the stored subchunk, header and payload without the pad byte (with a source)
    Bytes value;                  // the text as stored or as set, without the NUL (with a source)
    bool changed = false;         // written as a new ZSTR of `value`; else its raw bytes
    bool dropped = false;         // a field change of the set took it away
    Bytes original;               // the text as read (with a source, for an entry of the file): a value that is set back to it leaves the stored bytes
    bool in_file = false;         // an entry of the list as read
    uint64_t serial = 0;          // names the entry for the warnings of the final state: entries move when others are removed
    // Step 6 (6c.1): the text of the entry as the field path's Year rule reads it (build_riff_info: the first ICRD item with a text): the reader's text of an
    // entry as read, else the UTF-8 value it was set to.  `has_text`: the entry has one (an item the reader gave no text has none).
    std::string text{};
    bool has_text = false;
};

struct InfoState {
    std::vector<InfoEntry> entries;
    InfoChangesBuilt out;
    uint64_t next_serial = 1;
    std::vector<uint64_t> by_key;   // the entries a set by key found among several of their ID: "only the first was changed" is told of them at the end
};

// What the replay needs: with `src` null (the live entries of the calls) no value is read or encoded.
struct InfoContext {
    const ByteSource* src = nullptr;
    Encoding encoding = Encoding::Fallback;
    bool supported = true;
};

bool has_id(const InfoEntry& e, uint64_t id) { return std::find(e.ids.begin(), e.ids.end(), id) != e.ids.end(); }

InfoEntry* find_live(InfoState& s, uint64_t id) {
    if (id == 0) return nullptr;
    for (InfoEntry& e : s.entries)
        if (!e.dropped && has_id(e, id)) return &e;
    return nullptr;
}

void take_id(InfoState& s, InfoEntry& e, uint64_t id) {
    for (InfoEntry& other : s.entries)
        if (&other != &e && other.dropped) std::erase(other.ids, id);
    if (!has_id(e, id)) e.ids.push_back(id);
}

// The text as bytes of the list's encoding (P4): a refusal for a code page without an encoding, ValueNotRepresentable for what it cannot hold.
Bytes encode_value(const InfoContext& c, const std::string& utf8, const std::string& what) {
    if (!c.src) return {};
    if (!c.supported) throw Failure(AG4_UNSUPPORTED, "the INFO list is written in a code page the library has no encoding for");
    std::optional<Bytes> text = encode_info_text(utf8, c.encoding);
    if (!text) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the value of " + what + " cannot be written in the text encoding of the INFO list");
    return std::move(*text);
}

// A value that is no change leaves the subchunk as it is, byte for byte.
// A value that is set back to the text as read does too: the subchunk is its stored bytes again.
void set_value(InfoEntry& e, Bytes value, bool with_source) {
    if (with_source && e.in_file && value == e.original) {
        e.value = std::move(value);
        e.changed = false;
        return;
    }
    e.value = std::move(value);
    e.changed = true;
}

InfoEntry& add_entry(InfoState& s, InfoEntry e) {
    e.serial = s.next_serial++;
    s.entries.push_back(std::move(e));
    return s.entries.back();
}

bool ascii_digits(const Bytes& v, size_t n) {
    return v.size() >= n && std::all_of(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n), [](std::byte b) { return b >= std::byte{'0'} && b <= std::byte{'9'}; });
}

[[noreturn]] void refuse_dropped(const InfoEntry& e) {
    throw Failure(AG4_UNSUPPORTED, "the subchunk " + e.id + " was removed by a field change in this set of changes: a text call cannot change it");
}

InfoEntry& require_id(InfoState& s, uint64_t id) {
    if (InfoEntry* e = find_live(s, id)) return *e;
    for (const InfoEntry& e : s.entries)
        if (id != 0 && e.dropped && has_id(e, id)) refuse_dropped(e);
    throw Failure(AG4_INTERNAL, "the change names an item that the INFO list does not hold");
}

TrackPlace entry_track(const InfoState& s) {
    return track_place([&](const char* id) {
        std::optional<std::string> text;
        for (const InfoEntry& e : s.entries)
            if (!e.dropped && e.id == id && e.has_text && (!text || text->empty())) text = e.text;
        return text;
    });
}

void apply_value(InfoState& s, const InfoContext& c, const std::string& id, const FieldEdit& e);

void apply_field(InfoState& s, const InfoContext& c, const FieldEdit& e) {
    if (e.field == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
    std::optional<std::string> id = info_id(e.field);
    if (!id) throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(e.field) + " cannot be written to an INFO list");
    if (is_track(e.field)) {
        check_track(e);
        const TrackPlace track = entry_track(s);
        const std::optional<std::string> value = track_value(track.text, e.field == Field::Track ? &e : nullptr, e.field == Field::TrackTotal ? &e : nullptr);
        for (InfoEntry& entry : s.entries)
            if (entry.id == track.other) entry.dropped = true;
        apply_value(s, c, track.id, FieldEdit{Field::Track, value});
        return;
    }
    apply_value(s, c, *id, e);
}

void apply_value(InfoState& s, const InfoContext& c, const std::string& id, const FieldEdit& e) {
    InfoEntry* first = nullptr;
    for (InfoEntry& entry : s.entries)
        if (!entry.dropped && entry.id == id) {
            first = &entry;
            break;
        }
    if (!e.value) {   // every subchunk of the ID goes
        for (InfoEntry& entry : s.entries)
            if (!entry.dropped && entry.id == id) entry.dropped = true;
        return;
    }
    Bytes value = encode_value(c, *e.value, field_name(e.field));
    std::string text = *e.value;
    // P1: a year in front of a value that begins with a year replaces only the year
    if (c.src && e.field == Field::Year && first && value.size() == 4 && ascii_digits(value, 4) && ascii_digits(first->value, 4)) {
        value.insert(value.end(), first->value.begin() + 4, first->value.end());
        if (first->text.size() >= 4) text += first->text.substr(4);
    }
    if (first) {
        set_value(*first, std::move(value), c.src != nullptr);
        first->text = std::move(text);
        first->has_text = true;
        for (InfoEntry& entry : s.entries)
            if (&entry != first && !entry.dropped && entry.id == id) entry.dropped = true;
    } else {
        InfoEntry& made = add_entry(s, InfoEntry{id, {}, {}, std::move(value), true, false, {}});
        made.text = std::move(text);
        made.has_text = true;
    }
}

// Step 6 (6c.1, P2): a batch of the resolver, with the rules of the field path's build_riff_info, so that a batch alone on the list as read writes its bytes:
//   - the fields without an INFO ID are left out; of Year and Date, Date wins in the batch (Year is not written when Date is edited);
//   - a Year of four digits in front of an ICRD that begins with four digits replaces only the year (the ICRD: the first one that has a text, as the field
//     path reads it from the tag);
//   - a set replaces the first subchunk of its ID where it stands and drops the others, a removal drops every subchunk of its ID, a missing ID goes to the
//     end in the order of the batch; every subchunk the batch sets is written anew (no set-back rule: build_riff_info writes every edited ID);
//   - the values: `taken` (the edits and the values the resolver moved, E1).  Role Primary: a value the encoding cannot hold is
//     Failure(ValueNotRepresentable); otherwise (a secondary list, the sync) it is left out with a warning, and with a code page the library has no
//     encoding for only the removals are written, with a warning for each value set.
void apply_batch(InfoState& s, const InfoContext& c, const ResolvedBatch& b) {
    const bool skip = b.role != BatchRole::Primary;
    const EditSet& set = b.taken;
    struct Target {
        std::string id;
        std::optional<Bytes> value;   // nullopt: removed
        std::string text;
    };
    std::vector<Target> targets;
    const FieldEdit* date = set.find(Field::Date);
    std::string old_icrd;
    for (const InfoEntry& e : s.entries)
        if (!e.dropped && e.id == "ICRD" && e.has_text) {
            old_icrd = e.text;
            break;
        }
    const TrackPlace track = entry_track(s);
    for (const FieldEdit& e : set.edits()) {
        std::optional<std::string> id = info_id(e.field);
        if (!id) continue;
        if (is_track(e.field)) {
            check_track(e);
            if (std::any_of(targets.begin(), targets.end(), [&](const Target& x) { return x.id == track.id; })) continue;   // the pair is one value
            id = track.id;
        }
        if (e.field == Field::Year && date) continue;   // Date wins when both are edited
        if (e.value && c.src && !c.supported) continue;   // an unsupported code page: the removals alone (the warnings below)
        std::optional<std::string> value = e.value;
        if (e.field == Field::Year && value && four_digits(old_icrd) && value->size() == 4 && four_digits(*value)) value = *value + old_icrd.substr(4);
        if (is_track(e.field)) {
            value = track_value(track.text, set.find(Field::Track), set.find(Field::TrackTotal));
            if (value && c.src && !c.supported) continue;
        }
        Target t{*id, std::nullopt, value ? *value : std::string()};
        if (value) {
            if (c.src) {
                std::optional<Bytes> text = encode_info_text(*value, c.encoding);
                if (!text) {
                    if (!skip) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, std::string("the value of ") + field_name(e.field) + " cannot be written in the text encoding of the INFO list");
                    s.out.warnings.push_back(std::string("the INFO list keeps its old ") + field_name(e.field) + ": the new value cannot be written in its text encoding");
                    continue;
                }
                t.value = std::move(*text);
            } else {
                t.value = Bytes{};
            }
        }
        const auto old = std::find_if(targets.begin(), targets.end(), [&](const Target& x) { return x.id == *id; });
        if (old != targets.end()) *old = std::move(t);
        else targets.push_back(std::move(t));
        if (is_track(e.field)) targets.push_back(Target{track.other, std::nullopt, {}});
    }
    if (c.src && !c.supported)
        for (const FieldEdit& e : b.edits.edits())
            if (e.value && info_id(e.field))
                s.out.warnings.push_back(std::string("the INFO list keeps its old ") + field_name(e.field) + ": the code page of its CSET chunk is not supported");
    for (Target& t : targets) {
        InfoEntry* first = nullptr;
        for (InfoEntry& entry : s.entries) {
            if (entry.dropped || entry.id != t.id) continue;
            if (!first && t.value) first = &entry;
            else entry.dropped = true;
        }
        if (!t.value) continue;
        if (first) {
            first->value = std::move(*t.value);
            first->changed = true;
            first->text = std::move(t.text);
            first->has_text = true;
        } else {
            InfoEntry& made = add_entry(s, InfoEntry{t.id, {}, {}, std::move(*t.value), true, false, {}});
            made.text = std::move(t.text);
            made.has_text = true;
        }
    }
}

void apply_item(InfoState& s, const InfoContext& c, const ItemChange& ch);

// A mapped field: one subchunk of the ID stays, with the text, or none.
void apply_entry(InfoState& s, const InfoContext& c, const ItemChange& ch) {
    bool keep = ch.op == ItemOp::SetEntry;
    for (InfoEntry& e : s.entries) {
        if (e.dropped || e.id != ch.key) continue;
        if (!std::exchange(keep, false)) e.dropped = true;
    }
    if (ch.op == ItemOp::RemoveEntry) return;
    ItemChange set = ch;   // of the one subchunk that is left, or a new one
    set.op = ItemOp::SetText;
    apply_item(s, c, set);
}

void apply_item(InfoState& s, const InfoContext& c, const ItemChange& ch) {
    switch (ch.op) {
        case ItemOp::SetText: {
            if (!info_valid_id(ch.key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + ch.key + "\" is no INFO subchunk ID: four characters from 0x20 to 0x7E, blanks only at the end");
            if (!ch.description.empty() || !ch.language.empty()) throw Failure(AG4_INVALID_ARGUMENT, "an INFO subchunk has neither a description nor a language");
            Bytes value = encode_value(c, ch.text, "the subchunk " + ch.key);
            const auto texted = [&](InfoEntry& e) {
                e.text = ch.text;
                e.has_text = true;
            };
            if (InfoEntry* e = find_live(s, ch.target)) {
                set_value(*e, std::move(value), c.src != nullptr);
                texted(*e);
                return;
            }
            InfoEntry* chosen = nullptr;
            size_t others = 0;
            for (InfoEntry& e : s.entries) {
                if (e.dropped || e.id != ch.key) continue;
                if (!chosen) chosen = &e;
                else ++others;
            }
            if (chosen) {
                if (others > 0 && std::find(s.by_key.begin(), s.by_key.end(), chosen->serial) == s.by_key.end()) s.by_key.push_back(chosen->serial);
                if (ch.target != 0) take_id(s, *chosen, ch.target);
                set_value(*chosen, std::move(value), c.src != nullptr);
                texted(*chosen);
                return;
            }
            if (!info_new_id(ch.key))
                throw Failure(AG4_INVALID_ARGUMENT, "\"" + ch.key + "\" cannot be the ID of a new INFO subchunk: RIFF 1.0 takes ASCII letters and digits, blanks only at the end");
            InfoEntry& made = add_entry(s, InfoEntry{ch.key, {}, {}, std::move(value), true, false, {}});
            texted(made);
            if (ch.target != 0) take_id(s, made, ch.target);
            return;
        }
        case ItemOp::ReplaceText: {
            InfoEntry& e = require_id(s, ch.target);
            set_value(e, encode_value(c, ch.text, "the subchunk " + e.id), c.src != nullptr);
            e.text = ch.text;
            e.has_text = true;
            return;
        }
        case ItemOp::SetEntry:
        case ItemOp::RemoveEntry: apply_entry(s, c, ch); return;
        case ItemOp::Remove: {
            if (InfoEntry* e = find_live(s, ch.target)) {
                s.entries.erase(s.entries.begin() + (e - s.entries.data()));
                return;
            }
            if (ch.target != 0 && std::any_of(s.entries.begin(), s.entries.end(), [&](const InfoEntry& e) { return e.dropped && has_id(e, ch.target); })) return;
            throw Failure(AG4_INTERNAL, "the change names an item that the INFO list does not hold");
        }
        case ItemOp::AppendText: throw Failure(AG4_UNSUPPORTED, "an INFO subchunk holds one value: text cannot be appended");
        case ItemOp::SetBytes: throw Failure(AG4_UNSUPPORTED, "an INFO subchunk holds text only");
        case ItemOp::AddPicture:
            if (ch.withdrawn) return;   // added and removed again in this set: nothing
            throw Failure(AG4_INTERNAL, "a picture cannot be written into this tag");   // the call layer excludes it (P4, P18)
    }
    throw Failure(AG4_INTERNAL, "an unknown item operation");
}

InfoState replay(const TagInstance* tag, const InfoContext& c, const std::vector<TagChange>& changes) {
    InfoState s;
    if (tag) {
        if (tag->damaged) throw Failure(AG4_UNSUPPORTED, "the INFO list is damaged: it can be removed, not changed");
        for (const Item& item : tag->items) {
            InfoEntry e;
            e.id = item.key;
            e.in_file = true;
            e.has_text = !item.texts.empty();
            if (e.has_text) e.text = item.texts[0];
            if (item.id != 0) e.ids.push_back(item.id);
            if (c.src) {
                const Chunk raw = read_chunk(*c.src, item.raw.offset, static_cast<size_t>(item.raw.length));
                if (raw.data.size() != item.raw.length || raw.data.size() < 8) throw Failure(AG4_INTERNAL, "an INFO subchunk cannot be read again");
                e.raw = raw.data;
                for (size_t k = 8; k < e.raw.size() && e.raw[k] != std::byte{0}; ++k) e.value.push_back(e.raw[k]);
                e.original = e.value;
            }
            add_entry(s, std::move(e));
        }
    }
    for (const TagChange& change : changes) {
        if (std::holds_alternative<FieldEdit>(change))
            apply_field(s, c, std::get<FieldEdit>(change));
        else if (std::holds_alternative<ItemChange>(change))
            apply_item(s, c, std::get<ItemChange>(change));
        else
            apply_batch(s, c, std::get<ResolvedBatch>(change));   // step 6c: the field path's rules
    }
    return s;
}

}  // namespace

bool info_valid_id(std::string_view id) {
    if (id.size() != 4) return false;
    std::array<std::byte, 4> b{};
    for (size_t i = 0; i < 4; ++i) b[i] = static_cast<std::byte>(static_cast<unsigned char>(id[i]));
    return valid_chunk_id(std::span<const std::byte, 4>(b), ChunkAlphabet::Iff);
}

bool info_new_id(std::string_view id) {
    if (id.size() != 4) return false;
    bool blank = false;
    for (size_t i = 0; i < 4; ++i) {
        const char ch = id[i];
        if (ch == ' ') {
            if (i == 0) return false;
            blank = true;
            continue;
        }
        const bool alnum = (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
        if (blank || !alnum) return false;
    }
    return true;
}

bool info_registered_id(std::string_view id) {
    static constexpr std::string_view kIds[] = {"IARL", "IART", "ICMS", "ICMT", "ICOP", "ICRD", "ICRP", "IDIM", "IDPI", "IENG", "IGNR", "IKEY",
                                                "ILGT", "IMED", "INAM", "IPLT", "IPRD", "ISBJ", "ISFT", "ISHP", "ISRC", "ISRF", "ITCH", "ISMP", "IDIT"};   // RIFF 1.0 and the 1994 additions (wav.md)
    return std::find(std::begin(kIds), std::end(kIds), id) != std::end(kIds);
}

std::vector<InfoLiveEntry> info_live_entries(const TagInstance* tag, const std::vector<TagChange>& changes) {
    const InfoState s = replay(tag, InfoContext{}, changes);
    std::vector<InfoLiveEntry> out;
    for (const InfoEntry& e : s.entries)
        if (!e.dropped || !e.ids.empty()) out.push_back(InfoLiveEntry{e.id, e.ids, e.dropped});
    return out;
}

InfoChangesBuilt build_riff_info_changes(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, Encoding encoding, bool supported,
                                         ChunkOrder order, const Limits& limits) {
    InfoContext c;
    c.src = &src;
    c.encoding = encoding;
    c.supported = supported;
    InfoState s = replay(tag, c, changes);

    // The warnings tell the final state: what a later change of the same save took back is not told.
    for (const uint64_t serial : s.by_key) {
        const auto chosen = std::find_if(s.entries.begin(), s.entries.end(), [&](const InfoEntry& e) { return e.serial == serial && !e.dropped; });
        if (chosen == s.entries.end()) continue;
        const auto others = std::count_if(s.entries.begin(), s.entries.end(), [&](const InfoEntry& e) { return !e.dropped && e.serial != serial && e.id == chosen->id; });
        if (others > 0) s.out.warnings.push_back("the INFO list holds " + std::to_string(others) + " further subchunks " + chosen->id + ": only the first was changed");
    }
    for (const InfoEntry& e : s.entries)
        if (!e.dropped && !e.in_file && !info_registered_id(e.id) && e.id != "IPRT" && e.id != "ITRK") s.out.warnings.push_back("the INFO ID " + e.id + " is not registered in RIFF 1.0");

    uint64_t count = 0, body_size = 0;
    for (const InfoEntry& e : s.entries) {
        if (e.dropped) continue;
        ++count;
        const uint64_t size = e.changed ? 8 + uint64_t{e.value.size()} + 1 : uint64_t{e.raw.size()};
        body_size += size + size % 2;
    }
    require_within(count, limits.max_items_per_tag, "the number of subchunks of the INFO list");
    if (count == 0) return std::move(s.out);   // no subchunk left: the planner removes the list
    require_within(12 + body_size, limits.max_tag_size, "the INFO list");

    Bytes body;
    body.reserve(static_cast<size_t>(body_size));
    for (const InfoEntry& e : s.entries) {
        if (e.dropped) continue;
        if (e.changed) {
            put_subchunk(body, e.id, e.value, order);
        } else {
            body.insert(body.end(), e.raw.begin(), e.raw.end());
            if (e.raw.size() % 2 != 0) body.push_back(std::byte{0});
        }
    }
    InfoChangesBuilt out = std::move(s.out);
    put_id(out.chunk, "LIST");
    put32(out.chunk, 4 + body_size, order);
    put_id(out.chunk, "INFO");
    out.chunk.insert(out.chunk.end(), body.begin(), body.end());
    // unchanged: every subchunk of the file is still there as stored.  Decided from the replay, not from the bytes: the rebuilt list pads every subchunk, the
    // old range does not hold the pad byte behind a LIST of odd declared size.
    out.unchanged = tag && s.entries.size() == tag->items.size() &&
                    std::none_of(s.entries.begin(), s.entries.end(), [](const InfoEntry& e) { return e.changed || e.dropped || !e.in_file; });
    if (out.unchanged) {
        out.warnings.clear();
        out.infos.clear();
    }
    return out;
}

}  // namespace ag4
