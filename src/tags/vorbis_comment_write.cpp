// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/vorbis_comment_write.hpp"

#include "abi/guard.hpp"
#include "tags/fields_write.hpp"
#include "tags/flac_picture.hpp"
#include "tags/r128_gain.hpp"
#include "text/base64.hpp"
#include "text/nocase.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

constexpr uint64_t kMaxBody = 0xFFFFFF;   // the 24-bit size of a FLAC block

void put_le32(Bytes& b, uint64_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

Bytes field_bytes(const std::string& name, const std::string& value) {
    Bytes b;
    put_le32(b, name.size() + 1 + value.size());
    for (const char c : name) b.push_back(static_cast<std::byte>(c));
    b.push_back(static_cast<std::byte>('='));
    for (const char c : value) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

struct Entry {
    std::vector<uint64_t> ids;   // the IDs it is reached by: the item ID of the model and the targets of the SetText calls that made or found it
    std::string name;    // as stored, decoded (compared without case)
    std::string name_raw;   // the name bytes as stored: what a changed or appended field is written under
    Bytes raw;           // the 4-byte length and the field
    std::string value;   // the value as text, as the read model has it (what a field call takes as the old value)
    ItemKind kind = ItemKind::Text;
    bool dropped = false;   // a field change of this set dropped it (P4)
};

// One group of names that the read map treats as one field, and what to do with it.
struct Op {
    std::vector<std::string> names;       // canonical first
    std::optional<std::string> value;     // nullopt: remove every field of the set
    std::string first_edit_field;         // for the messages
    bool distinct = false;                // the names mean different things: a value goes to the one the field reads, the others stay
};

// COMMENT and DESCRIPTION, and the settings, the person and the program of an encoding, are no spellings of one thing as DATE and YEAR are.
bool distinct_names(Field f) { return f == Field::Comment || f == Field::Encoder; }

bool in_set(const std::vector<std::string>& names, const std::string& name) {
    return std::any_of(names.begin(), names.end(), [&](const std::string& n) { return equal_nocase(n, name); });
}

}  // namespace

std::vector<std::string> vorbis_names(Field field, bool opus) {
    if (opus && field == Field::ReplayGainTrack) return {"R128_TRACK_GAIN", "REPLAYGAIN_TRACK_GAIN"};   // RFC 7845, 5.2.1: an Opus stream should not have the latter
    if (opus && field == Field::ReplayGainAlbum) return {"R128_ALBUM_GAIN", "REPLAYGAIN_ALBUM_GAIN"};
    switch (field) {
        case Field::Title: return {"TITLE"};
        case Field::Artist: return {"ARTIST"};
        case Field::Album: return {"ALBUM"};
        case Field::AlbumArtist: return {"ALBUMARTIST", "ALBUM ARTIST"};
        case Field::Composer: return {"COMPOSER"};
        case Field::Genre: return {"GENRE"};
        case Field::Year:
        case Field::Date: return {"DATE", "YEAR"};
        case Field::Track: return {"TRACKNUMBER"};
        case Field::TrackTotal: return {"TRACKTOTAL", "TOTALTRACKS"};
        case Field::Disc: return {"DISCNUMBER"};
        case Field::DiscTotal: return {"DISCTOTAL", "TOTALDISCS"};
        case Field::Comment: return {"COMMENT", "DESCRIPTION"};
        case Field::Lyrics: return {"LYRICS"};
        case Field::Copyright: return {"COPYRIGHT"};
        case Field::Encoder: return {"ENCODERSETTINGS", "ENCODEDBY", "ENCODER"};
        case Field::Bpm: return {"BPM"};
        case Field::Isrc: return {"ISRC"};
        case Field::Compilation: return {"COMPILATION"};
        case Field::ReplayGainTrack: return {"REPLAYGAIN_TRACK_GAIN"};
        case Field::ReplayGainAlbum: return {"REPLAYGAIN_ALBUM_GAIN"};
        case Field::Rating: return {"RATING"};
        case Field::None: break;
    }
    return {};
}

namespace {

// The operations of the edit set, in the order of the first edit of each set.  Year and Date are one set (Date wins, when the set holds both: a batch per
// tag holds only one of them, D1), Track/TrackTotal and
// Disc/DiscTotal are computed together from the old and the edited parts (the Vorbis counterpart of the ID3v2 "n/total" rule).
std::vector<Op> operations(const std::function<std::string(const std::vector<std::string>&)>& first_value, const EditSet& edits, bool opus) {
    std::vector<Op> ops;
    bool done_track = false, done_disc = false, done_date = false;
    const auto pair = [&](Field number_field, Field total_field, const std::vector<std::string>& number_names, const std::vector<std::string>& total_names) {
        std::string old_number = first_value(number_names), old_total;
        const size_t slash = old_number.find('/');
        if (slash != std::string::npos) {
            old_total = old_number.substr(slash + 1);
            old_number = old_number.substr(0, slash);
        }
        const std::string separate = first_value(total_names);
        if (!separate.empty()) old_total = separate;
        std::string n = old_number, t = old_total;
        if (const FieldEdit* number = edits.find(number_field)) {
            const std::string v = number->value.value_or(std::string());
            const size_t s = v.find('/');
            n = v.substr(0, s);
            if (s != std::string::npos) t = v.substr(s + 1);
        }
        if (const FieldEdit* total = edits.find(total_field)) t = total->value.value_or(std::string());
        ops.push_back(Op{number_names, n.empty() ? std::nullopt : std::optional<std::string>(n), field_name(number_field), false});
        ops.push_back(Op{total_names, t.empty() ? std::nullopt : std::optional<std::string>(t), field_name(total_field), false});
    };
    for (const FieldEdit& e : edits.edits()) {
        switch (e.field) {
            case Field::Track:
            case Field::TrackTotal:
                if (!std::exchange(done_track, true)) pair(Field::Track, Field::TrackTotal, vorbis_names(Field::Track), vorbis_names(Field::TrackTotal));
                break;
            case Field::Disc:
            case Field::DiscTotal:
                if (!std::exchange(done_disc, true)) pair(Field::Disc, Field::DiscTotal, vorbis_names(Field::Disc), vorbis_names(Field::DiscTotal));
                break;
            case Field::Year:
            case Field::Date:
                if (!std::exchange(done_date, true)) {
                    const FieldEdit* own = edits.find(Field::Date) ? edits.find(Field::Date) : edits.find(Field::Year);
                    ops.push_back(Op{vorbis_names(Field::Date), own->value, field_name(own->field), false});
                }
                break;
            default: {
                const bool gain = opus && e.value && (e.field == Field::ReplayGainTrack || e.field == Field::ReplayGainAlbum);
                ops.push_back(Op{vorbis_names(e.field, opus), gain ? std::optional<std::string>(r128_of_replaygain(*e.value)) : e.value, field_name(e.field), distinct_names(e.field)});
                break;
            }
        }
    }
    return ops;
}

}  // namespace


namespace {

struct State {
    Bytes vendor;                 // the 4-byte length and the vendor string
    uint64_t vendor_id = 0;       // the item ID of the vendor in the model (0: none)
    std::vector<Entry> entries;   // in comment order, with the entries a field change dropped (flagged)
    Bytes original_vendor;
    std::vector<Bytes> original;  // the raw fields as they were read, to tell whether the changes left them as they were
    std::vector<std::pair<uint64_t, uint64_t>> cover_mime;   // the item IDs of a COVERART field and of the COVERARTMIME of the same rank, as the reader pairs them
    VorbisPlace place = VorbisPlace::FlacBlock;
    bool opus = false;
    bool with_bytes = false;      // the writer; the replay needs no value of an added picture
    std::vector<uint64_t> removed;   // every ID of the entries a removal by ID took
    VorbisCommentBuilt out;
};

Bytes vendor_bytes(std::string_view text) {
    Bytes b;
    put_le32(b, text.size());
    for (const char c : text) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

bool has_id(const Entry& e, uint64_t id) { return std::find(e.ids.begin(), e.ids.end(), id) != e.ids.end(); }

Entry* find_live(State& s, uint64_t id) {
    if (id == 0) return nullptr;
    for (Entry& e : s.entries)
        if (!e.dropped && has_id(e, id)) return &e;
    return nullptr;
}

bool was_dropped(const State& s, uint64_t id) {
    return id != 0 && std::any_of(s.entries.begin(), s.entries.end(), [&](const Entry& e) { return e.dropped && has_id(e, id); });
}

// An entry that is reached by the ID of a call too: no dropped entry keeps it (the ID is reached live from here on).
void take_id(State& s, Entry& e, uint64_t id) {
    for (Entry& other : s.entries)
        if (&other != &e && other.dropped) std::erase(other.ids, id);
    if (!has_id(e, id)) e.ids.push_back(id);
}

Entry make_entry(std::vector<uint64_t> ids, std::string name, std::string name_raw, const std::string& value) {
    Bytes raw = field_bytes(name_raw, value);
    return Entry{std::move(ids), std::move(name), std::move(name_raw), std::move(raw), value, ItemKind::Text, false};
}

[[noreturn]] void refuse_dropped(const Entry& e) {
    throw Failure(AG4_UNSUPPORTED, "the field " + e.name + " was removed by a field change in this set of changes: a text call cannot change it");
}

// A field without "=" has no value to change; a picture field is a text like any other (A7).
void require_text(const Entry& e) {
    if (e.kind == ItemKind::Opaque) throw Failure(AG4_UNSUPPORTED, "the field " + e.name + " of the Vorbis comment is kept as it is: a text call cannot change it");
}

// The entry a text call by ID names: live, else a failure (P4 for a dropped one, Internal for an ID that names nothing).
Entry& require_id(State& s, uint64_t id) {
    if (Entry* e = find_live(s, id)) return *e;
    for (const Entry& e : s.entries)
        if (id != 0 && e.dropped && has_id(e, id)) refuse_dropped(e);
    throw Failure(AG4_INTERNAL, "the change names an item that the Vorbis comment does not hold");
}

void set_value(Entry& e, const std::string& value) {
    Bytes raw = field_bytes(e.name_raw, value);   // the stored name bytes, the UTF-8 bytes of the request
    if (raw == e.raw) return;                       // the entry is as the request wants it, byte for byte: it stays
    e.raw = std::move(raw);
    e.value = value;
    if (e.kind == ItemKind::Picture) e.kind = ItemKind::Text;   // whether the new value is a picture is seen from the value (vorbis_picture_items)
}

// The two sets of rules of a run of field changes: per tag (D1: Year and Date are one slot, the later call wins; an Opaque field is neither found nor dropped),
// or the field path (Date wins, and a stored field without "=" counts as a field of its name), which stays as it was.
enum class BatchRules { PerTag, FieldPath };

// A batch of field changes: the operations of the edit set, the old values from the entries as they stand.
void apply_batch(State& s, const EditSet& edits, BatchRules rules) {
    for (const FieldEdit& e : edits.edits()) {
        if (e.field == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
        if (vorbis_names(e.field).empty())
            throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(e.field) + " cannot be written to a Vorbis comment yet");
        if (e.value && (e.field == Field::TrackTotal || e.field == Field::DiscTotal) && e.value->find('/') != std::string::npos)
            throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(e.field) + " must not contain a slash");
        if (e.value && (e.field == Field::Track || e.field == Field::Disc) && std::count(e.value->begin(), e.value->end(), '/') > 1)
            throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(e.field) + " has more than one slash");
    }
    // the first non-empty value of the first of `names` that has one, as the read map takes it
    const auto old_value = [&](const std::vector<std::string>& names) {
        for (const std::string& n : names)
            for (const Entry& e : s.entries)
                if (!e.dropped && !e.value.empty() && equal_nocase(e.name, n)) return e.value;
        return std::string();
    };
    for (Op op : operations(old_value, edits, s.opus)) {
        std::vector<Entry>& entries = s.entries;
        const auto named = [&](const Entry& e) { return !e.dropped && in_set(op.names, e.name) && (rules == BatchRules::FieldPath || e.kind == ItemKind::Text); };
        if (op.distinct && op.value) {
            // the name the field reads: the first one with a value, else the first one there, else the canonical one
            const auto holds = [&](const std::string& n, bool with_value) {
                return std::any_of(entries.begin(), entries.end(), [&](const Entry& e) { return named(e) && equal_nocase(e.name, n) && (!with_value || !e.value.empty()); });
            };
            auto own = std::find_if(op.names.begin(), op.names.end(), [&](const std::string& n) { return holds(n, true); });
            if (own == op.names.end()) own = std::find_if(op.names.begin(), op.names.end(), [&](const std::string& n) { return holds(n, false); });
            op.names = {own == op.names.end() ? op.names.front() : *own};
        } else if (op.distinct) {
            for (const std::string& n : op.names)
                if (n != op.names.front() && std::any_of(entries.begin(), entries.end(), [&](const Entry& e) { return named(e) && equal_nocase(e.name, n); }))
                    s.out.infos.push_back("the field " + n + " was removed: " + op.first_edit_field + " reads it too");
        }
        size_t first = entries.size();
        for (size_t i = 0; i < entries.size(); ++i)
            if (named(entries[i])) {
                first = i;
                break;
            }
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i == first || !named(entries[i])) continue;
            entries[i].dropped = true;
        }
        if (first < entries.size()) {
            if (op.value) {
                if (!equal_nocase(entries[first].name, op.names.front()) && entries[first].name != op.names.front()) {
                    s.out.infos.push_back("the field " + entries[first].name + " was replaced by " + op.names.front());
                }
                entries[first] = make_entry(entries[first].ids, op.names.front(), op.names.front(), *op.value);
            } else {
                entries[first].dropped = true;
            }
        } else if (op.value) {
            entries.push_back(make_entry({}, op.names.front(), op.names.front(), *op.value));
        }
    }
}

// A mapped or named field: one field of the name stays, with the text, or none.
void apply_entry(State& s, const ItemChange& c) {
    Entry* kept = nullptr;
    for (Entry& e : s.entries) {
        if (e.dropped || e.kind != ItemKind::Text || !equal_nocase(e.name, c.key)) continue;
        if (c.op == ItemOp::SetEntry && !kept) kept = &e;
        else e.dropped = true;
    }
    if (c.op == ItemOp::RemoveEntry) return;
    if (kept) set_value(*kept, c.text);
    else s.entries.push_back(make_entry({}, c.key, c.key, c.text));
}

void apply_item(State& s, const ItemChange& c) {
    const bool vendor = c.target != 0 && c.target == s.vendor_id;
    switch (c.op) {
        case ItemOp::SetText: {
            if (!vorbis_valid_key(c.key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + c.key + "\" is not a valid field name of a Vorbis comment");
            if (vendor) throw Failure(AG4_UNSUPPORTED, "the vendor string is changed by its replace call");
            if (Entry* e = find_live(s, c.target)) {
                require_text(*e);
                set_value(*e, c.text);
                return;
            }
            Entry* chosen = nullptr;
            size_t others = 0;
            for (Entry& e : s.entries) {
                if (e.dropped || e.kind == ItemKind::Opaque || !equal_nocase(e.name, c.key)) continue;
                if (!chosen) chosen = &e;
                else ++others;
            }
            if (chosen) {
                if (others > 0)
                    s.out.warnings.push_back("the Vorbis comment holds " + std::to_string(others) + " further fields " + chosen->name +
                                             ": only the first was changed");
                if (c.target != 0) take_id(s, *chosen, c.target);   // a later call by this ID reaches it, whatever ID it had
                set_value(*chosen, c.text);
                return;
            }
            s.entries.push_back(make_entry({}, c.key, c.key, c.text));
            if (c.target != 0) take_id(s, s.entries.back(), c.target);
            return;
        }
        case ItemOp::AppendText: {
            if (vendor) throw Failure(AG4_UNSUPPORTED, "text cannot be appended to the vendor string");
            Entry& target = require_id(s, c.target);
            require_text(target);
            size_t last = 0;
            for (size_t i = 0; i < s.entries.size(); ++i)
                if (!s.entries[i].dropped && equal_nocase(s.entries[i].name, target.name)) last = i;
            Entry added = make_entry({}, target.name, target.name_raw, c.text);   // the stored name bytes, as the target has them
            s.entries.insert(s.entries.begin() + static_cast<std::ptrdiff_t>(last) + 1, std::move(added));
            return;
        }
        case ItemOp::ReplaceText: {
            if (vendor) {
                s.vendor = vendor_bytes(c.text);
                return;
            }
            Entry& e = require_id(s, c.target);
            require_text(e);
            set_value(e, c.text);
            return;
        }
        case ItemOp::SetEntry:
        case ItemOp::RemoveEntry: apply_entry(s, c); return;
        case ItemOp::Remove: {
            if (vendor) throw Failure(AG4_UNSUPPORTED, "the vendor string cannot be removed: a Vorbis comment has one");
            if (Entry* e = find_live(s, c.target)) {
                s.removed.insert(s.removed.end(), e->ids.begin(), e->ids.end());
                s.entries.erase(s.entries.begin() + (e - s.entries.data()));   // that field alone (B1)
                return;
            }
            if (was_dropped(s, c.target)) return;   // a field change of this set took it already: nothing is left to remove
            throw Failure(AG4_INTERNAL, "the change names an item that the Vorbis comment does not hold");
        }
        case ItemOp::SetBytes: throw Failure(AG4_UNSUPPORTED, "a Vorbis comment holds text fields only");
        case ItemOp::AddPicture: {   // in an Ogg file alone: the call layer refuses it for a FLAC file, whose pictures are blocks
            if (c.withdrawn) return;   // added and removed again in this set: nothing
            if (s.with_bytes && s.place == VorbisPlace::FlacBlock) throw Failure(AG4_INTERNAL, "a picture cannot be written into this tag");   // P4, P18
            const std::string value = s.with_bytes ? base64_encode(build_flac_picture(c.picture, c.description, bytes_of(c), s.place != VorbisPlace::Packet)) : std::string();
            Entry e = make_entry({}, c.key, c.key, value);
            e.kind = ItemKind::Picture;
            s.entries.push_back(std::move(e));
            take_id(s, s.entries.back(), c.target);
            return;
        }
    }
    throw Failure(AG4_INTERNAL, "an unknown item operation");
}

}  // namespace

bool vorbis_valid_key(std::string_view key) {
    return !key.empty() && std::all_of(key.begin(), key.end(), [](char c) {
        const auto b = static_cast<unsigned char>(c);
        return b >= 0x20 && b <= 0x7D && b != '=';
    });
}

namespace {

// The reader gives a COVERART picture the COVERARTMIME of the same rank.  A COVERARTMIME that the caller leaves behind a removed COVERART stays (B1); the
// consequence for the pairs is an info, once for the save.
void note_stayed_cover_mime(State& s) {
    for (const auto& [cover, mime] : s.cover_mime) {
        if (std::find(s.removed.begin(), s.removed.end(), cover) == s.removed.end()) continue;
        if (const Entry* m = find_live(s, mime)) {
            s.out.infos.push_back("the field " + m->name +
                                  " of the same rank as the removed COVERART stays: readers pair the two by their rank, so that a later COVERART may be read with another media type");
            return;
        }
    }
}

// The state of the comment after the changes, in call order.  With a source the entries hold their stored bytes (the writer); with `src` null they hold
// only IDs, names, kinds and values from the model (the replay of vorbis_live_entries: no I/O, and the same drops, merges and removals).  The rules are per
// batch (step 6, P2): a run of FieldEdit follows `rules`, a batch of the resolver (ResolvedBatch) the field path's, whatever the changes around it; a batch never
// merges with a run of FieldEdit.
State apply_changes(const TagInstance* tag, const ByteSource* src, const std::vector<TagChange>& changes, BatchRules rules, VorbisPlace place = VorbisPlace::FlacBlock, bool opus = false) {
    State s;
    s.place = place;
    s.opus = opus;
    s.with_bytes = src != nullptr;
    if (tag) {
        if (tag->damaged) throw Failure(AG4_UNSUPPORTED, "the Vorbis comment is damaged: it can be removed, not changed");
        for (size_t i = 0; i < tag->items.size(); ++i) {
            const Item& item = tag->items[i];
            Bytes raw;
            if (src) {
                const Chunk c = read_chunk(*src, item.raw.offset, static_cast<size_t>(item.raw.length));
                if (c.data.size() != item.raw.length) throw Failure(AG4_INTERNAL, "a field of the Vorbis comment lies behind the end of the source", static_cast<int64_t>(item.raw.offset));
                raw.assign(c.data.begin(), c.data.end());
            }
            if (i == 0 && item.key.empty()) {
                s.vendor = std::move(raw);
                s.vendor_id = item.id;
            } else {
                // the name bytes as stored: up to the first '=' of the raw field (behind its 4-byte length)
                std::string name_raw;
                if (src) {
                    for (size_t k = 4; k < raw.size() && raw[k] != std::byte{'='}; ++k) name_raw.push_back(static_cast<char>(raw[k]));
                } else {
                    name_raw = item.key;
                }
                std::vector<uint64_t> ids;
                if (item.id != 0) ids.push_back(item.id);
                s.entries.push_back(Entry{std::move(ids), item.key, std::move(name_raw), std::move(raw), item.texts.empty() ? std::string() : item.texts.front(), item.kind, false});
                s.original.push_back(s.entries.back().raw);
            }
        }
        if (src && s.vendor.empty()) throw Failure(AG4_INTERNAL, "the Vorbis comment of the model has no vendor item");
        s.original_vendor = s.vendor;
        // the pairs of COVERART and COVERARTMIME by rank, as src/tags/vorbis_comment.cpp gives a COVERART picture its media type
        std::vector<uint64_t> covers, mimes;
        for (size_t i = 0; i < tag->items.size(); ++i) {
            const Item& item = tag->items[i];
            if ((i == 0 && item.key.empty()) || item.kind == ItemKind::Opaque) continue;   // the vendor, and a field without "=": the reader ranks neither
            if (equal_nocase(item.key, "COVERART")) covers.push_back(item.id);
            else if (equal_nocase(item.key, "COVERARTMIME")) mimes.push_back(item.id);
        }
        for (size_t r = 0; r < covers.size() && r < mimes.size(); ++r) s.cover_mime.emplace_back(covers[r], mimes[r]);
    } else {
        const int32_t v = ag4_version();
        s.vendor = vendor_bytes("AudioGenie4 " + std::to_string(v / 10000) + "." + std::to_string(v / 100 % 100) + "." + std::to_string(v % 100));
    }

    for (size_t i = 0; i < changes.size();) {
        if (std::holds_alternative<FieldEdit>(changes[i])) {
            EditSet batch;   // a run of field changes is one batch: a later one of a field replaces the earlier
            for (; i < changes.size() && std::holds_alternative<FieldEdit>(changes[i]); ++i) {
                const FieldEdit& e = std::get<FieldEdit>(changes[i]);
                const Field field = rules == BatchRules::PerTag && e.field == Field::Year ? Field::Date : e.field;   // D1: one slot, the later call replaces the earlier
                if (e.value) batch.set(field, *e.value);
                else batch.remove(field);
            }
            apply_batch(s, batch, rules);
        } else if (const ResolvedBatch* b = std::get_if<ResolvedBatch>(&changes[i])) {
            apply_batch(s, b->edits, BatchRules::FieldPath);   // Date wins, a stored field without "=" counts as its name (the field path, decisions 1 to 5)
            ++i;
        } else {
            apply_item(s, std::get<ItemChange>(changes[i]));
            ++i;
        }
    }
    note_stayed_cover_mime(s);
    return s;
}

}  // namespace

std::vector<VorbisLiveEntry> vorbis_live_entries(const TagInstance* tag, const std::vector<TagChange>& changes, bool opus) {
    const State s = apply_changes(tag, nullptr, changes, BatchRules::PerTag, VorbisPlace::FlacBlock, opus);
    std::vector<VorbisLiveEntry> out;
    for (const Entry& e : s.entries)
        if (!e.dropped) out.push_back(VorbisLiveEntry{e.ids, e.name, e.kind});
    return out;
}

std::vector<uint64_t> vorbis_picture_items(const TagInstance* tag, const std::vector<TagChange>& changes, const Limits& limits) {
    const auto readable = [&](const Entry& e) {
        const bool block = equal_nocase(e.name, "METADATA_BLOCK_PICTURE");
        if (e.kind != ItemKind::Text || (!block && !equal_nocase(e.name, "COVERART"))) return false;
        const std::span<const std::byte> text = std::as_bytes(std::span(e.value));
        if (base64_decoded_size(text).value_or(0) == 0) return false;
        if (!block) return true;
        try {
            Budget budget(limits);
            (void)read_flac_picture(*base64_decode(text), 0, limits, budget);
        } catch (const Failure& f) {
            return f.status() != AG4_INVALID_STRUCTURE;
        }
        return true;
    };
    const State s = apply_changes(tag, nullptr, changes, BatchRules::PerTag);
    std::vector<uint64_t> out;
    for (const Entry& e : s.entries)
        if (!e.dropped && (e.kind == ItemKind::Picture || readable(e))) out.push_back(e.ids.empty() ? 0 : e.ids.front());
    return out;
}

namespace {

VorbisCommentBuilt build_comment(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits, BatchRules rules, VorbisPlace place, bool opus = false) {
    State s = apply_changes(tag, &src, changes, rules, place, opus);
    uint64_t count = 0, total = s.vendor.size() + 4;
    bool same = tag && s.vendor == s.original_vendor;
    for (const Entry& e : s.entries)
        if (!e.dropped) {
            same = same && count < s.original.size() && e.raw == s.original[static_cast<size_t>(count)];   // count < original.size() here
            ++count;
            total += e.raw.size();
        }
    s.out.unchanged = same && count == s.original.size();
    if (s.out.unchanged) {
        s.out.warnings.clear();
        s.out.infos.clear();
    }
    require_within(count, limits.max_items_per_tag, "the number of fields of the Vorbis comment");
    if (place != VorbisPlace::Packet && total > kMaxBody) throw Failure(AG4_LIMIT_EXCEEDED, "the Vorbis comment of " + std::to_string(total) + " bytes does not fit the 24-bit size of a FLAC block");
    require_within(total, limits.max_tag_size, "the Vorbis comment");
    s.out.body = std::move(s.vendor);
    put_le32(s.out.body, count);
    for (const Entry& e : s.entries)
        if (!e.dropped) s.out.body.insert(s.out.body.end(), e.raw.begin(), e.raw.end());
    return std::move(s.out);
}

}  // namespace

VorbisCommentBuilt build_vorbis_comment_changes(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits, VorbisPlace place, bool opus) {
    return build_comment(tag, src, changes, limits, BatchRules::PerTag, place, opus);
}

VorbisCommentBuilt build_vorbis_comment(const TagInstance* tag, const ByteSource& src, const EditSet& edits) {
    std::vector<TagChange> changes;
    for (const FieldEdit& e : edits.edits()) changes.emplace_back(e);
    Limits limits;   // nothing limits but the 24 bits of a FLAC block
    limits.max_items_per_tag = UINT32_MAX;
    limits.max_tag_size = UINT64_MAX;
    return build_comment(tag, src, changes, limits, BatchRules::FieldPath, VorbisPlace::FlacBlock);
}

}  // namespace ag4
