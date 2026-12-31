// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/aiff_text_write.hpp"

#include "abi/guard.hpp"
#include "tags/fields_write.hpp"

#include <algorithm>
#include <variant>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

void put_be32(Bytes& out, uint64_t v) {
    if (v > 0xFFFFFFFFull) throw Failure(AG4_LIMIT_EXCEEDED, "a text chunk does not fit the 32-bit size of an AIFF chunk");
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>((v >> shift) & 0xFF));
}

void put_text(Bytes& out, const std::string& s) {
    for (char c : s) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
}

}  // namespace

std::optional<std::string> aiff_text_id(Field f) {
    switch (f) {
        case Field::Title: return "NAME";
        case Field::Artist: return "AUTH";
        case Field::Copyright: return "(c) ";
        case Field::Comment: return "ANNO";
        default: return std::nullopt;
    }
}

bool aiff_text_holds(const std::string& utf8) noexcept {
    for (char c : utf8) {
        const auto v = static_cast<unsigned char>(c);
        if (v == 0 || v > 0x7F) return false;
    }
    return true;
}

Bytes aiff_text_chunk(const std::string& id, const std::string& ascii) {
    Bytes out;
    put_text(out, id);
    put_be32(out, ascii.size());
    put_text(out, ascii);
    if (ascii.size() % 2 != 0) out.push_back(std::byte{0});
    return out;
}

uint32_t aiff_comt_comments(std::span<const std::byte> p) noexcept {
    if (p.size() < 2) return 0;
    return (static_cast<uint32_t>(p[0]) << 8) | static_cast<uint32_t>(p[1]);
}

Bytes aiff_comt_with_first(std::span<const std::byte> p, const std::string& ascii) {
    if (ascii.size() > kAiffMaxComment) throw Failure(AG4_INTERNAL, "a comment of COMT holds at most 65,535 bytes");
    if (p.size() < 10) throw Failure(AG4_UNSUPPORTED, "the COMT chunk holds no readable comment: it is not rewritten");
    const size_t count = (static_cast<size_t>(p[8]) << 8) | static_cast<size_t>(p[9]);
    if (count > p.size() - 10) throw Failure(AG4_UNSUPPORTED, "the first comment runs past the end of the COMT chunk: it is not rewritten");
    const size_t behind = std::min(p.size(), 10 + count + (count & 1u));   // a missing pad byte at the very end is no damage

    Bytes payload(p.begin(), p.begin() + 8);   // numComments, time stamp, marker
    payload.push_back(static_cast<std::byte>(ascii.size() >> 8));
    payload.push_back(static_cast<std::byte>(ascii.size() & 0xFF));
    put_text(payload, ascii);
    if (ascii.size() % 2 != 0) payload.push_back(std::byte{0});
    payload.insert(payload.end(), p.begin() + static_cast<std::ptrdiff_t>(behind), p.end());

    Bytes out;
    put_text(out, "COMT");
    put_be32(out, payload.size());
    out.insert(out.end(), payload.begin(), payload.end());
    if (payload.size() % 2 != 0) out.push_back(std::byte{0});
    return out;
}

// ---- writing per tag (step 4c)

namespace {

constexpr uint64_t kMacEpochToUnix = 2082844800;   // 1904-01-01 to 1970-01-01 in seconds (the published offset of the Macintosh epoch)

struct AComment {
    std::vector<uint64_t> ids;   // every item ID that reaches it: the model's, the targets of the calls that made or found it
    uint32_t stamp = 0;
    uint16_t marker = 0;
    Bytes raw;                   // the stored text bytes (with a source), also those behind the first NUL
    Bytes value;                 // the text as stored (up to the first NUL) or as set
    Bytes original;              // the text as read (an entry of the file): a value that is set back to it leaves the stored bytes
    bool in_file = false;
    bool changed = false;        // written as `value`; else its raw bytes
    bool dropped = false;        // a field change of the set took it away
    uint64_t serial = 0;         // names the comment for the warnings of the final state
};

struct AChunk {
    std::string id;
    std::vector<uint64_t> ids;        // text chunks; a COMT has none, its comments have
    Bytes payload;                    // the stored payload (with a source)
    Bytes value;                      // text chunks: the text as stored (up to the first NUL) or as set
    Bytes original;
    std::vector<AComment> comments;   // COMT
    Bytes trailing;                   // COMT: the bytes behind the last declared comment as stored (P2b)
    size_t n0 = 0;                    // COMT: the comments of the file
    bool in_file = false;
    bool changed = false;
    bool dropped = false;             // a field change of the set took it away
    bool removed = false;             // an item removal took it away (the last comment of a COMT goes with the chunk)
    uint64_t serial = 0;
};

struct ByKey {
    bool comment = false;   // a comment of a COMT, else an ANNO chunk
    uint64_t serial = 0;
};

struct AState {
    std::vector<AChunk> chunks;
    uint64_t next_serial = 1;
    std::vector<ByKey> by_key;   // what a set by key found among several of its kind: "only the first was changed" is told of them at the end
    uint32_t stamp = 0;
    bool with_source = false;
};

bool has_id(const std::vector<uint64_t>& ids, uint64_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }
bool live(const AChunk& e) { return !e.dropped && !e.removed; }
bool live(const AComment& c) { return !c.dropped; }

size_t live_comments(const AChunk& e) {
    return static_cast<size_t>(std::count_if(e.comments.begin(), e.comments.end(), [](const AComment& c) { return live(c); }));
}

Bytes to_bytes(const std::string& s) {
    Bytes out;
    for (char c : s) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return out;
}

Bytes up_to_nul(const Bytes& b) {
    size_t n = 0;
    while (n < b.size() && b[n] != std::byte{0}) ++n;
    return Bytes(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(n));
}

struct Found {
    AChunk* chunk = nullptr;
    AComment* comment = nullptr;   // set for an item of a COMT
};

// An item of the run that is live: a text chunk or a comment, by an ID that names it.
Found find_live(AState& s, uint64_t id) {
    if (id == 0) return {};
    for (AChunk& e : s.chunks) {
        if (!live(e)) continue;
        if (e.id != "COMT") {
            if (has_id(e.ids, id)) return Found{&e, nullptr};
            continue;
        }
        for (AComment& c : e.comments)
            if (live(c) && has_id(c.ids, id)) return Found{&e, &c};
    }
    return Found{};
}

// The chunk ID of the item that a field change of the set dropped and that `id` names (a comment: COMT).
std::optional<std::string> dropped_key(const AState& s, uint64_t id) {
    if (id == 0) return std::nullopt;
    for (const AChunk& e : s.chunks) {
        if (e.dropped && has_id(e.ids, id)) return e.id;
        for (const AComment& c : e.comments)
            if (c.dropped && has_id(c.ids, id)) return std::string("COMT");
    }
    return std::nullopt;
}

bool was_dropped(const AState& s, uint64_t id) { return dropped_key(s, id).has_value(); }

// A later call by this ID reaches the item, whatever ID it had; an ID that a dropped item held is no longer its.
void take_id(AState& s, std::vector<uint64_t>& ids, uint64_t id) {
    for (AChunk& e : s.chunks) {
        if (&e.ids != &ids && e.dropped) std::erase(e.ids, id);
        for (AComment& c : e.comments)
            if (&c.ids != &ids && c.dropped) std::erase(c.ids, id);
    }
    if (!has_id(ids, id)) ids.push_back(id);
}

// A value that is no change leaves the chunk or comment as it is, byte for byte; a value set back to the text as read does too (P2f).
template <class T>
void set_value(T& e, Bytes value, bool with_source) {
    if (with_source && e.in_file && value == e.original) {
        e.value = std::move(value);
        e.changed = false;
        return;
    }
    e.value = std::move(value);
    e.changed = true;
}

void check_text(const std::string& value, const std::string& what) {
    if (!aiff_text_holds(value))
        throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the value of " + what + " cannot be written to the AIFF text chunks: only the bytes 0x01 to 0x7F are text");
}

void check_comment(const std::string& value) {
    if (value.size() > kAiffMaxComment) throw Failure(AG4_VALUE_TOO_LARGE, "a comment of the COMT chunk holds at most 65,535 bytes");
}

AChunk& add_chunk(AState& s, std::string id, const std::string& value) {
    AChunk e;
    e.id = std::move(id);
    e.value = to_bytes(value);
    e.changed = true;
    e.serial = s.next_serial++;
    s.chunks.push_back(std::move(e));
    return s.chunks.back();
}

AComment& add_comment(AState& s, AChunk& chunk, const std::string& value) {
    AComment c;
    c.stamp = s.stamp;
    c.value = to_bytes(value);
    c.changed = true;
    c.serial = s.next_serial++;
    chunk.comments.push_back(std::move(c));
    return chunk.comments.back();
}

AChunk* first_live(AState& s, const std::string& id) {
    for (AChunk& e : s.chunks)
        if (live(e) && e.id == id) return &e;
    return nullptr;
}

void drop_chunk(AChunk& e) {
    e.dropped = true;
    for (AComment& c : e.comments) c.dropped = true;
}

[[noreturn]] void refuse_dropped(const std::string& key) {
    throw Failure(AG4_UNSUPPORTED, "the " + key + " item was removed by a field change in this set of changes: a text call cannot change it");
}

Found require_id(AState& s, uint64_t id) {
    if (const Found f = find_live(s, id); f.chunk) return f;
    if (const auto key = dropped_key(s, id)) refuse_dropped(*key);
    throw Failure(AG4_INTERNAL, "the change names an item that the AIFF text chunks do not hold");
}

// P1: Title, Artist and Copyright set the chunk of their ID where it stands, else a new one at the end of the run; the Comment sets its target (the first comment of
// the COMT, else the first ANNO that does not read empty, else a new ANNO) and drops every other comment and ANNO of the run.
void apply_field(AState& s, const FieldEdit& e) {
    if (e.field == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
    if (e.field != Field::Title && e.field != Field::Artist && e.field != Field::Copyright && e.field != Field::Comment)
        throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(e.field) + " cannot be written to the AIFF text chunks");
    if (e.value) check_text(*e.value, field_name(e.field));
    if (e.field != Field::Comment) {
        const std::string id = *aiff_text_id(e.field);
        if (!e.value) {
            for (AChunk& c : s.chunks)
                if (live(c) && c.id == id) drop_chunk(c);
            return;
        }
        if (AChunk* c = first_live(s, id))
            set_value(*c, to_bytes(*e.value), s.with_source);
        else
            add_chunk(s, id, *e.value);
        return;
    }
    if (!e.value) {   // every comment and ANNO goes, an empty COMT too
        for (AChunk& c : s.chunks)
            if (live(c) && (c.id == "COMT" || c.id == "ANNO")) drop_chunk(c);
        return;
    }
    AChunk* comt = first_live(s, "COMT");
    if (comt && live_comments(*comt) > 0) {
        check_comment(*e.value);
        bool first = true;
        for (AComment& c : comt->comments) {
            if (!live(c)) continue;
            if (first) {
                set_value(c, to_bytes(*e.value), s.with_source);
                first = false;
            } else {
                c.dropped = true;
            }
        }
        for (AChunk& c : s.chunks)
            if (live(c) && c.id == "ANNO") drop_chunk(c);
        return;
    }
    AChunk* target = nullptr;
    for (AChunk& c : s.chunks)
        if (live(c) && c.id == "ANNO" && !c.value.empty()) {
            target = &c;
            break;
        }
    for (AChunk& c : s.chunks)
        if (live(c) && c.id == "ANNO" && &c != target) drop_chunk(c);
    if (target)
        set_value(*target, to_bytes(*e.value), s.with_source);
    else
        add_chunk(s, "ANNO", *e.value);
}

// Step 6d (P2): a batch of the resolver in a run that also has changes per tag, with the field path's rules of the text (change_text of aiff_plan.cpp) on the
// run as the changes so far leave it.  The resolver gives a run only the fields that go into it (aiff_text_targets): Title, Artist and Copyright set the first
// chunk of their ID where it stands (further chunks of the ID in the run are dropped, A8) or append one; "" or a removal drops every chunk of the ID (E2; Q11
// does not apply).  A set Comment goes to the first comment of the first COMT that holds one (with its time stamp and marker; the other comments and the ANNO
// stay), else to the first ANNO that does not read empty, else a new ANNO; a further COMT of the run is dropped (A13); a removed Comment drops every COMT and ANNO
// (A7).  A value the text cannot hold, or a comment above 65,535 bytes for a COMT, leaves the field as it is: the planner tells the field path's warning (A5).
// The primary writes `taken` (its edits and the values the resolver moved, E1), a secondary its edits.
void apply_batch(AState& s, const ResolvedBatch& b) {
    const EditSet& set = b.role == BatchRole::Primary ? b.taken : b.edits;
    for (const Field f : {Field::Title, Field::Artist, Field::Copyright}) {
        const FieldEdit* e = set.find(f);
        if (!e || (e->value && !aiff_text_holds(*e->value))) continue;
        const std::string id = *aiff_text_id(f);
        const bool gone = !e->value || e->value->empty();
        bool first = true;
        for (AChunk& c : s.chunks) {
            if (!live(c) || c.id != id) continue;
            if (first && !gone) set_value(c, to_bytes(*e->value), s.with_source);
            else drop_chunk(c);
            first = false;
        }
        if (first && !gone) add_chunk(s, id, *e->value);
    }
    const FieldEdit* e = set.find(Field::Comment);
    if (!e || (e->value && !aiff_text_holds(*e->value))) return;
    if (!e->value || e->value->empty()) {
        for (AChunk& c : s.chunks)
            if (live(c) && (c.id == "COMT" || c.id == "ANNO")) drop_chunk(c);
        return;
    }
    AChunk* comt = nullptr;
    for (AChunk& c : s.chunks) {
        if (!live(c) || c.id != "COMT") continue;
        if (!comt) comt = &c;
        else drop_chunk(c);
    }
    if (comt && live_comments(*comt) > 0) {
        if (e->value->size() > kAiffMaxComment) return;
        for (AComment& c : comt->comments)
            if (live(c)) {
                set_value(c, to_bytes(*e->value), s.with_source);
                break;
            }
        return;
    }
    for (AChunk& c : s.chunks)
        if (live(c) && c.id == "ANNO" && !c.value.empty()) {
            set_value(c, to_bytes(*e->value), s.with_source);
            return;
        }
    add_chunk(s, "ANNO", *e->value);
}

void apply_item(AState& s, const ItemChange& ch);

// A mapped field: one chunk of the ID (for COMT one comment) stays, with the text, or none.
void apply_entry(AState& s, const ItemChange& ch) {
    bool keep = ch.op == ItemOp::SetEntry;
    for (AChunk& e : s.chunks) {
        if (!live(e) || e.id != ch.key) continue;
        if (!std::exchange(keep, false)) {
            drop_chunk(e);
            continue;
        }
        bool first = true;
        for (AComment& c : e.comments)
            if (live(c) && !std::exchange(first, false)) c.dropped = true;
    }
    if (ch.op == ItemOp::RemoveEntry) return;
    ItemChange set = ch;   // of the one that is left, or a new one
    set.op = ItemOp::SetText;
    apply_item(s, set);
}

void apply_item(AState& s, const ItemChange& ch) {
    switch (ch.op) {
        case ItemOp::SetText: {
            if (!aiff_text_key(ch.key))
                throw Failure(AG4_INVALID_ARGUMENT, "\"" + ch.key + "\" is no text chunk of an AIFF file: NAME, AUTH, \"(c) \", ANNO or COMT");
            if (!ch.description.empty() || !ch.language.empty()) throw Failure(AG4_INVALID_ARGUMENT, "an AIFF text chunk has neither a description nor a language");
            check_text(ch.text, "the chunk " + ch.key);
            if (const Found f = find_live(s, ch.target); f.chunk) {
                if (f.comment) {
                    check_comment(ch.text);
                    set_value(*f.comment, to_bytes(ch.text), s.with_source);
                } else {
                    set_value(*f.chunk, to_bytes(ch.text), s.with_source);
                }
                return;
            }
            if (ch.key == "COMT") {
                check_comment(ch.text);
                AChunk* comt = first_live(s, "COMT");
                if (comt && live_comments(*comt) > 0) {
                    AComment* chosen = nullptr;
                    size_t others = 0;
                    for (AComment& c : comt->comments) {
                        if (!live(c)) continue;
                        if (!chosen)
                            chosen = &c;
                        else
                            ++others;
                    }
                    const uint64_t serial = chosen->serial;
                    if (others > 0 && std::none_of(s.by_key.begin(), s.by_key.end(), [&](const ByKey& k) { return k.comment && k.serial == serial; }))
                        s.by_key.push_back(ByKey{true, serial});
                    if (ch.target != 0) take_id(s, chosen->ids, ch.target);
                    set_value(*chosen, to_bytes(ch.text), s.with_source);
                    return;
                }
                if (!comt) {   // no COMT in the run: a new one of one comment at the end
                    comt = &add_chunk(s, "COMT", "");
                    comt->value.clear();
                }
                AComment& made = add_comment(s, *comt, ch.text);   // a COMT without a comment gets it as its only comment (P2a)
                if (ch.target != 0) take_id(s, made.ids, ch.target);
                return;
            }
            AChunk* chosen = nullptr;
            size_t others = 0;
            for (AChunk& c : s.chunks) {
                if (!live(c) || c.id != ch.key) continue;
                if (!chosen)
                    chosen = &c;
                else
                    ++others;
            }
            if (chosen) {
                const uint64_t serial = chosen->serial;
                if (others > 0 && std::none_of(s.by_key.begin(), s.by_key.end(), [&](const ByKey& k) { return !k.comment && k.serial == serial; }))
                    s.by_key.push_back(ByKey{false, serial});
                if (ch.target != 0) take_id(s, chosen->ids, ch.target);
                set_value(*chosen, to_bytes(ch.text), s.with_source);
                return;
            }
            AChunk& made = add_chunk(s, ch.key, ch.text);
            if (ch.target != 0) take_id(s, made.ids, ch.target);
            return;
        }
        case ItemOp::AppendText: {
            check_text(ch.text, "the appended text");
            const Found f = require_id(s, ch.target);
            if (f.comment) {   // a new comment behind the last comment of the chunk
                check_comment(ch.text);
                (void)add_comment(s, *f.chunk, ch.text);
                return;
            }
            if (f.chunk->id != "ANNO") throw Failure(AG4_UNSUPPORTED, "the chunk " + f.chunk->id + " holds one value: text cannot be appended");
            size_t last = 0;
            for (size_t i = 0; i < s.chunks.size(); ++i)
                if (live(s.chunks[i]) && s.chunks[i].id == "ANNO") last = i;
            AChunk made;
            made.id = "ANNO";
            made.value = to_bytes(ch.text);
            made.changed = true;
            made.serial = s.next_serial++;
            s.chunks.insert(s.chunks.begin() + static_cast<std::ptrdiff_t>(last) + 1, std::move(made));
            return;
        }
        case ItemOp::ReplaceText: {
            check_text(ch.text, "the item");
            const Found f = require_id(s, ch.target);
            if (f.comment) {
                check_comment(ch.text);
                set_value(*f.comment, to_bytes(ch.text), s.with_source);
            } else {
                set_value(*f.chunk, to_bytes(ch.text), s.with_source);
            }
            return;
        }
        case ItemOp::SetEntry:
        case ItemOp::RemoveEntry: apply_entry(s, ch); return;
        case ItemOp::Remove: {
            if (const Found f = find_live(s, ch.target); f.chunk) {
                if (f.comment) {
                    f.chunk->comments.erase(f.chunk->comments.begin() + (f.comment - f.chunk->comments.data()));
                    if (live_comments(*f.chunk) == 0) f.chunk->removed = true;   // the last comment takes its chunk with it
                } else {
                    f.chunk->removed = true;
                }
                return;
            }
            if (was_dropped(s, ch.target)) return;   // a field change of this set took it already: nothing is left to remove
            throw Failure(AG4_INTERNAL, "the change names an item that the AIFF text chunks do not hold");
        }
        case ItemOp::SetBytes: throw Failure(AG4_UNSUPPORTED, "the AIFF text chunks hold text only");
        case ItemOp::AddPicture:
            if (ch.withdrawn) return;   // added and removed again in this set: nothing
            throw Failure(AG4_INTERNAL, "a picture cannot be written into this tag");   // the call layer excludes it (P4, P18)
    }
    throw Failure(AG4_INTERNAL, "an unknown item operation");
}

// The state of the run after the changes, in call order.  With a source the chunks and comments hold their stored bytes (the writer); without one only IDs,
// keys and values from the model (the replay of aiff_text_live: no I/O, and the same drops, merges and removals).
AState replay(const TagInstance* tag, const std::vector<AiffRunChunk>& chunks, const ByteSource* src, uint32_t stamp, const std::vector<TagChange>& changes) {
    AState s;
    s.stamp = stamp;
    s.with_source = src != nullptr;
    // A damaged run is refused for a change; the writer (with a source) refuses it also for none, as the stored bytes of a damaged chunk are not read; the replay
    // of the calls (without a source) only fails for a change.
    if (tag && tag->damaged && (!changes.empty() || src)) throw Failure(AG4_UNSUPPORTED, "the text chunks are damaged: they can be removed, not changed");
    const bool matched = !(tag && tag->damaged);   // an undamaged tag holds an item for every text chunk and a COMT for every comment
    for (const AiffRunChunk& k : chunks) {
        AChunk e;
        e.id = k.id;
        e.in_file = true;
        e.serial = s.next_serial++;
        if (src) {
            const Chunk raw = read_chunk(*src, k.offset + 8, static_cast<size_t>(k.size));
            if (raw.data.size() != k.size) throw Failure(AG4_INTERNAL, "a text chunk cannot be read again");
            e.payload = raw.data;
        }
        if (k.id != "COMT") {
            const Item* item = nullptr;
            if (tag)
                for (const Item& i : tag->items)
                    if (i.key != "COMT" && i.raw.offset == k.offset) {
                        item = &i;
                        break;
                    }
            if (!item && matched) throw Failure(AG4_INTERNAL, "the text chunk " + k.id + " has no item in the tag");
            if (item && item->id != 0) e.ids.push_back(item->id);
            if (src)
                e.value = up_to_nul(e.payload);
            else if (item && !item->texts.empty())
                e.value = to_bytes(item->texts.front());
            e.original = e.value;
        }
        s.chunks.push_back(std::move(e));
    }
    if (tag) {
        for (const Item& i : tag->items) {
            if (i.key != "COMT") continue;
            AChunk* owner = nullptr;   // the COMT chunk the comment lies in
            for (size_t k = 0; k < chunks.size(); ++k)
                if (chunks[k].id == "COMT" && chunks[k].offset < i.raw.offset) owner = &s.chunks[k];
            if (!owner) {
                if (matched) throw Failure(AG4_INTERNAL, "a comment of the tag lies in no COMT chunk of the run");
                continue;
            }
            AComment c;
            c.in_file = true;
            c.serial = s.next_serial++;
            if (i.id != 0) c.ids.push_back(i.id);
            if (i.numbers.size() >= 2) {
                c.stamp = static_cast<uint32_t>(i.numbers[0]);
                c.marker = static_cast<uint16_t>(i.numbers[1]);
            }
            if (src) {
                const Chunk rec = read_chunk(*src, i.raw.offset, static_cast<size_t>(i.raw.length));
                if (rec.data.size() != i.raw.length || rec.data.size() < 8) throw Failure(AG4_INTERNAL, "a comment cannot be read again");
                c.raw.assign(rec.data.begin() + 8, rec.data.end());
                c.value = up_to_nul(c.raw);
            } else if (!i.texts.empty()) {
                c.value = to_bytes(i.texts.front());
            }
            c.original = c.value;
            owner->comments.push_back(std::move(c));
        }
        for (size_t k = 0; k < chunks.size(); ++k) {
            AChunk& e = s.chunks[k];
            if (e.id != "COMT") continue;
            e.n0 = e.comments.size();
            if (!src) continue;
            // the bytes behind the last declared comment, its pad byte included (a missing one at the very end of the payload is no damage)
            size_t behind = 2;
            if (e.n0 > 0) {
                const Item* last = nullptr;
                for (const Item& i : tag->items)
                    if (i.key == "COMT" && i.raw.offset > chunks[k].offset && i.raw.offset < chunks[k].offset + 8 + chunks[k].size) last = &i;
                if (last) behind = static_cast<size_t>(last->raw.offset - (chunks[k].offset + 8) + last->raw.length + (last->raw.length & 1u));
            }
            behind = std::min(behind, e.payload.size());
            e.trailing.assign(e.payload.begin() + static_cast<std::ptrdiff_t>(behind), e.payload.end());
        }
    }
    for (const TagChange& change : changes) {
        if (std::holds_alternative<FieldEdit>(change))
            apply_field(s, std::get<FieldEdit>(change));
        else if (std::holds_alternative<ItemChange>(change))
            apply_item(s, std::get<ItemChange>(change));
        else
            apply_batch(s, std::get<ResolvedBatch>(change));   // step 6d: the field path's rules
    }
    return s;
}

bool untouched(const AChunk& e) {
    if (!e.in_file || e.dropped || e.removed) return false;
    if (e.id != "COMT") return !e.changed;
    return e.comments.size() == e.n0 &&
           std::all_of(e.comments.begin(), e.comments.end(), [](const AComment& c) { return c.in_file && !c.changed && !c.dropped; });
}

// The payload of a live chunk: as stored when nothing touched it, else rebuilt (numComments recounted, an unchanged comment as stored with a pad byte for an
// odd count, the bytes behind the last declared comment as stored: P2b, P2c).
Bytes payload_of(const AChunk& e) {
    if (untouched(e)) return e.payload;
    if (e.id != "COMT") return e.value;
    const size_t count = live_comments(e);
    if (count > 0xFFFF) throw Failure(AG4_LIMIT_EXCEEDED, "a COMT chunk holds at most 65,535 comments");
    Bytes out;
    out.push_back(static_cast<std::byte>(count >> 8));
    out.push_back(static_cast<std::byte>(count & 0xFF));
    for (const AComment& c : e.comments) {
        if (!live(c)) continue;
        const Bytes& text = c.changed || !c.in_file ? c.value : c.raw;
        if (text.size() > kAiffMaxComment) throw Failure(AG4_VALUE_TOO_LARGE, "a comment of the COMT chunk holds at most 65,535 bytes");
        for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>((c.stamp >> shift) & 0xFF));
        out.push_back(static_cast<std::byte>(c.marker >> 8));
        out.push_back(static_cast<std::byte>(c.marker & 0xFF));
        out.push_back(static_cast<std::byte>(text.size() >> 8));
        out.push_back(static_cast<std::byte>(text.size() & 0xFF));
        out.insert(out.end(), text.begin(), text.end());
        if (text.size() % 2 != 0) out.push_back(std::byte{0});
    }
    out.insert(out.end(), e.trailing.begin(), e.trailing.end());
    return out;
}

}  // namespace

bool aiff_text_key(std::string_view key) { return key == "NAME" || key == "AUTH" || key == "(c) " || key == "ANNO" || key == "COMT"; }

uint32_t aiff_time_stamp(std::chrono::system_clock::time_point when) {
    const int64_t unix_seconds = static_cast<int64_t>(std::chrono::floor<std::chrono::seconds>(when.time_since_epoch()).count());
    const int64_t seconds = unix_seconds + static_cast<int64_t>(kMacEpochToUnix);
    if (seconds < 0) return 0;
    if (seconds > 0xFFFFFFFFll) return 0xFFFFFFFFu;
    return static_cast<uint32_t>(seconds);
}

AiffTextLive aiff_text_live(const TagInstance* tag, const std::vector<AiffRunChunk>& chunks, const std::vector<TagChange>& changes) {
    const AState s = replay(tag, chunks, nullptr, 0, changes);
    AiffTextLive out;
    for (const AChunk& e : s.chunks) {
        if (e.removed) continue;
        if (live(e)) out.chunk_ids.push_back(e.id);
        if (e.id != "COMT") {
            if (!e.dropped || !e.ids.empty()) out.entries.push_back(AiffTextLiveEntry{e.id, e.ids, e.dropped, false});
            continue;
        }
        for (const AComment& c : e.comments)
            if (!c.dropped || !c.ids.empty()) out.entries.push_back(AiffTextLiveEntry{"COMT", c.ids, c.dropped, true});
    }
    return out;
}

AiffTextBuilt build_aiff_text_changes(const TagInstance* tag, const std::vector<AiffRunChunk>& chunks, const ByteSource& src, const std::vector<TagChange>& changes,
                                      uint32_t stamp, const Limits& limits) {
    const AState s = replay(tag, chunks, &src, stamp, changes);
    AiffTextBuilt out;
    uint64_t items = 0, live_chunks = 0;
    bool all_as_stored = true;
    for (const AChunk& e : s.chunks) {
        if (!live(e)) continue;
        ++live_chunks;
        items += e.id == "COMT" ? live_comments(e) : 1;
        all_as_stored = all_as_stored && untouched(e);
    }
    if (live_chunks == 0) return out;   // no chunk left: the planner removes the run (N2)
    require_within(items, limits.max_items_per_tag, "the number of items of the AIFF text");

    // The warnings tell the final state: what a later change of the same save took back is not told.
    for (const ByKey& k : s.by_key) {
        if (k.comment) {
            for (const AChunk& e : s.chunks) {
                if (!live(e)) continue;
                const auto chosen = std::find_if(e.comments.begin(), e.comments.end(), [&](const AComment& c) { return c.serial == k.serial && live(c); });
                if (chosen == e.comments.end()) continue;
                const size_t others = live_comments(e) - 1;
                if (others > 0) out.warnings.push_back("the COMT chunk holds " + std::to_string(others) + " further comments: only the first was changed");
            }
        } else {
            const auto chosen = std::find_if(s.chunks.begin(), s.chunks.end(), [&](const AChunk& e) { return e.serial == k.serial && live(e); });
            if (chosen == s.chunks.end()) continue;
            const auto others = std::count_if(s.chunks.begin(), s.chunks.end(), [&](const AChunk& e) { return live(e) && e.serial != k.serial && e.id == chosen->id; });
            if (others > 0) out.warnings.push_back("the run holds " + std::to_string(others) + " further " + chosen->id + " chunks: only the first was changed");
        }
    }

    for (const AChunk& e : s.chunks) {
        if (!live(e)) continue;
        const Bytes payload = payload_of(e);
        require_within(payload.size(), limits.max_tag_size, "the " + e.id + " chunk");
        put_text(out.run, e.id);
        put_be32(out.run, payload.size());
        out.run.insert(out.run.end(), payload.begin(), payload.end());
        if (payload.size() % 2 != 0) out.run.push_back(std::byte{0});
        out.ids.push_back(e.id);
    }
    // unchanged: every chunk and comment of the run is still there as stored.  Decided from the replay, not from the bytes: the rebuilt run pads every chunk, the
    // stored range does not hold the pad byte of an odd last chunk (D1).
    out.unchanged = tag != nullptr && !chunks.empty() && live_chunks == chunks.size() && all_as_stored;
    if (out.unchanged) out.warnings.clear();
    return out;
}

}  // namespace ag4
