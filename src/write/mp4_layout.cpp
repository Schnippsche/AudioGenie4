// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/mp4_layout.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "core/enums.hpp"
#include "formats/mp4_box.hpp"
#include "tags/mp4_udta.hpp"
#include "write/iff_plan.hpp"
#include "write/mp4_fragment_positions.hpp"

#include <algorithm>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

constexpr uint32_t kMoov = mp4_type("moov"), kTrak = mp4_type("trak"), kMdia = mp4_type("mdia"), kMinf = mp4_type("minf"), kStbl = mp4_type("stbl"), kUdta = mp4_type("udta"),
                   kMeta = mp4_type("meta"), kEdts = mp4_type("edts"), kDinf = mp4_type("dinf"), kMvex = mp4_type("mvex"), kIlst = mp4_type("ilst"), kHdlr = mp4_type("hdlr"),
                   kFree = mp4_type("free"), kSkip = mp4_type("skip"), kWide = mp4_type("wide"), kMdat = mp4_type("mdat"), kStco = mp4_type("stco"), kCo64 = mp4_type("co64"),
                   kSaio = mp4_type("saio"), kIloc = mp4_type("iloc"), kDref = mp4_type("dref"), kStsd = mp4_type("stsd"), kStsc = mp4_type("stsc"), kMeco = mp4_type("meco"),
                   kKeys = mp4_type("keys"), kId32 = mp4_type("ID32"), kMdir = mp4_type("mdir"), kMdta = mp4_type("mdta");
constexpr uint64_t kBoxHeader = 8, kMax32 = 0xFFFFFFFF;
constexpr uint64_t kBigFree = 1 << 20;   // of a `free` box with a larger payload only the header is written, and zeros over the old boxes

[[noreturn]] void refuse(const std::string& what) { throw Failure(AG4_UNSUPPORTED, what); }

void put(Bytes& out, uint64_t v, unsigned width) {
    for (unsigned i = width; i-- > 0;) out.push_back(static_cast<std::byte>(v >> (8 * i) & 0xFF));
}
void put_at(Bytes& out, size_t at, uint64_t v, unsigned width) {
    for (unsigned i = 0; i < width; ++i) out[at + i] = static_cast<std::byte>(v >> (8 * (width - 1 - i)) & 0xFF);
}
uint64_t get(const Bytes& b, uint64_t at, unsigned width) {
    uint64_t v = 0;
    for (unsigned i = 0; i < width; ++i) v = v << 8 | static_cast<uint8_t>(b[static_cast<size_t>(at) + i]);
    return v;
}
bool fits_field(uint64_t v, unsigned width) { return width >= 8 || v >> (8 * width) == 0; }

Bytes box_of(uint32_t type, const Bytes& payload) {
    if (payload.size() > kMax32 - kBoxHeader) refuse("a new '" + mp4_type_name(type) + "' box above 4 GiB");
    Bytes b(static_cast<size_t>(kBoxHeader) + payload.size());   // not by reserve and push_back: gcc 14 at -O3 warns there without a reason (-Wfree-nonheap-object)
    put_at(b, 0, b.size(), 4);
    put_at(b, 4, type, 4);
    std::copy(payload.begin(), payload.end(), b.begin() + static_cast<std::ptrdiff_t>(kBoxHeader));
    return b;
}
// A `free` box of `total` bytes: 0 (none) or at least 8.
void append_free(Bytes& out, uint64_t total) {
    if (total == 0) return;
    const Bytes b = box_of(kFree, Bytes(static_cast<size_t>(total - kBoxHeader)));
    out.insert(out.end(), b.begin(), b.end());
}
// What a new `meta` begins with: version and flags (not in the QuickTime form of `mdta`, S32) and a `hdlr` of 33 bytes, for iTunes metadata as FFmpeg writes it.
Bytes meta_lead(uint32_t handler) {
    Bytes p(8);
    put(p, handler, 4);
    put(p, handler == kMdir ? mp4_type("appl") : 0, 4);
    p.resize(p.size() + 9);
    Bytes lead(handler == kMdta ? 0 : 4);
    const Bytes hdlr = box_of(kHdlr, p);
    lead.insert(lead.end(), hdlr.begin(), hdlr.end());
    return lead;
}
// A new box around new content.
struct Shell {
    uint32_t type = 0;
    Bytes before;   // stands in front of the box
    Bytes lead;     // stands in the box in front of the content
};
// The content in its shells, the outermost first.  `beyond`: bytes that follow it and belong to all of them.
Bytes wrapped(Bytes content, const std::vector<Shell>& shells, uint64_t beyond = 0) {
    for (size_t i = shells.size(); i-- > 0;) {
        const Shell& s = shells[i];
        const uint64_t payload = s.lead.size() + content.size();
        if (payload + beyond > kMax32 - kBoxHeader) refuse("a new '" + mp4_type_name(s.type) + "' box above 4 GiB");
        Bytes b;
        b.reserve(s.before.size() + kBoxHeader + static_cast<size_t>(payload));
        b.insert(b.end(), s.before.begin(), s.before.end());
        put(b, kBoxHeader + payload + beyond, 4);
        put(b, s.type, 4);
        b.insert(b.end(), s.lead.begin(), s.lead.end());
        b.insert(b.end(), content.begin(), content.end());
        content = std::move(b);
    }
    return content;
}

// ---- the boxes that matter here, as a tree

struct Node {
    const Mp4Box* box = nullptr;   // nullptr: the file
    Node* parent = nullptr;
    uint32_t type = 0;
    uint64_t start = 0, payload = 0, body = 0, end = 0;   // body: where the children start (a `meta`: behind version and flags)
    uint64_t tail = 0;                                    // where the bytes that form no box begin
    uint32_t tail_type = 0;                               // damaged: what the type field there says
    bool damaged = false;                                 // `tail` is more than a terminator of zeros, or the form of a `meta` is unknown
    std::vector<std::unique_ptr<Node>> kids;

    std::string path() const {
        if (parent == nullptr) return "";
        const std::string up = parent->path();
        return (up.empty() ? up : up + "/") + mp4_type_name(type);
    }
    const Node* child(uint32_t t) const {
        for (const auto& k : kids)
            if (k->type == t) return k.get();
        return nullptr;
    }
};

bool is_tree_container(uint32_t t) {
    return t == kMoov || t == kTrak || t == kMdia || t == kMinf || t == kStbl || t == kUdta || t == kMeta || t == kEdts || t == kDinf || t == kMvex || t == kMeco;
}

bool bad_extent(Mp4Problem p) {
    switch (p) {
        case Mp4Problem::TrailingZeros: case Mp4Problem::TrailingBytes: case Mp4Problem::TruncatedHeader: case Mp4Problem::SizeTooSmall:
        case Mp4Problem::ExtendedSizeTooSmall: case Mp4Problem::SizeZeroNested: case Mp4Problem::PastParent: case Mp4Problem::PastFile: return true;
        default: return false;
    }
}

bool all_zero(const ByteSource& src, uint64_t from, uint64_t to) {
    Bytes block;
    while (from < to) {
        block.resize(static_cast<size_t>(std::min<uint64_t>(to - from, uint64_t{64} * 1024)));
        read_exact(src, from, block);
        if (std::any_of(block.begin(), block.end(), [](std::byte b) { return b != std::byte{0}; })) return false;
        from += block.size();
    }
    return true;
}

void add_kids(Node& n, const std::vector<Mp4Box>& boxes, const ByteSource& src) {
    n.tail = n.end;
    for (const Mp4Box& b : boxes) {
        if (bad_extent(b.problem)) {   // always the last one: the walk ends there
            n.tail = b.range.offset;
            n.damaged = n.end - n.tail >= kBoxHeader && !all_zero(src, n.tail, n.end);
            if (n.damaged) n.tail_type = b.type;
            break;
        }
        auto k = std::make_unique<Node>();
        k->box = &b;
        k->parent = &n;
        k->type = b.type;
        k->start = b.range.offset;
        k->payload = b.range.offset + b.header_size;
        k->body = k->payload;
        k->end = k->tail = b.range.end();
        if (is_tree_container(b.type)) {
            if (b.container) {
                k->body = b.body.offset;
                add_kids(*k, b.children, src);
            } else {
                k->damaged = true;
            }
        }
        n.kids.push_back(std::move(k));
    }
}

template <typename F>
void each(const Node& n, const F& f) {
    for (const auto& k : n.kids) {
        f(*k);
        each(*k, f);
    }
}

// ---- the tables of positions (S11)

struct IlocField {
    uint64_t offset_at = 0, base_at = 0, base = 0, offset = 0;
};

struct PosTable {
    const Node* node = nullptr;
    Bytes body;                       // the payload of the box
    MemoryHold hold;
    uint64_t at = 8;                  // where the entries begin
    unsigned width = 4;
    uint64_t count = 0;
    std::vector<bool> external;       // empty: none
    std::vector<IlocField> fields;    // iloc: one per entry
    unsigned offset_size = 0, base_size = 0;
    bool wide = false;                // the stco becomes a co64

    std::string path() const { return node->path(); }
    uint64_t entry(uint64_t i) const { return node->type == kIloc ? fields[static_cast<size_t>(i)].base + fields[static_cast<size_t>(i)].offset : get(body, at + width * i, width); }
    bool elsewhere(uint64_t i) const { return !external.empty() && external[static_cast<size_t>(i)]; }
    uint64_t new_length() const { return node->end - node->start + (wide ? 4 * count : 0); }
};

Bytes load(const ByteSource& src, const Node& n, Budget& budget, MemoryHold& hold) {
    hold = MemoryHold(budget.memory, n.end - n.payload);
    Bytes b(static_cast<size_t>(n.end - n.payload));
    read_exact(src, n.payload, b);
    return b;
}

// Per entry of the dref: whether the data are in this file.  Flag 1 says so; an entry without it that names nothing (no byte behind the flags; for `url ` and `urn `
// an empty string) names no other file either, and every program reads the data from this one.
std::vector<bool> dref_selves(const ByteSource& src, const Node* dinf, Budget& budget) {
    std::vector<bool> out;
    const Node* dref = dinf != nullptr ? dinf->child(kDref) : nullptr;
    if (dref == nullptr) return out;
    MemoryHold hold;
    const Bytes d = load(src, *dref, budget, hold);
    for (uint64_t p = 8; p + 12 <= d.size();) {
        const uint64_t size = get(d, p, 4), type = get(d, p + 4, 4);
        if (type == mp4_type("imdt") || type == mp4_type("snim")) refuse(dref->path() + ": the data lie in an 'imda' box, and it is not known from where their positions count");   // S45a
        if (size < 12 || size > d.size() - p) refuse(dref->path() + ": an entry of a wrong size, so it is not known in which file the data lie");
        const bool named = size > 12 && !((type == mp4_type("url ") || type == mp4_type("urn ")) && get(d, p + 12, 1) == 0);
        out.push_back((get(d, p + 8, 4) & 1) != 0 || !named);
        p += size;
    }
    return out;
}

// What says in which file the data of a table lie, read once for all tables of an `stbl`: a file may hold thousands of them.
class References {
public:
    References(const ByteSource& src, Budget& budget) : src_(src), budget_(budget) {}

    // The references of the `dinf` beside: in the `minf` or the `meta`.
    const std::vector<bool>& selves(const Node* parent) {
        const auto [it, fresh] = selves_.try_emplace(parent);
        if (fresh && parent != nullptr) it->second = dref_selves(src_, parent->child(kDinf), budget_);
        return it->second;
    }

    // Per sample description of a track, whether its data lie in another file; empty: none.
    const std::vector<bool>& external_of(const Node& stbl) {
        const auto [it, fresh] = tracks_.try_emplace(&stbl);
        if (fresh) describe(it->second, stbl);
        return it->second.external;
    }

    // Which entries of a table of a track lie in another file.
    void find_external(PosTable& t) {
        const Node* stbl = t.node->parent;
        const auto [it, fresh] = tracks_.try_emplace(stbl);
        Track& k = it->second;
        if (fresh) describe(k, *stbl);
        else budget_.scan_bytes.add(k.stsc.size());   // one table is the rule: the runs are walked again for each further one
        if (std::find(k.external.begin(), k.external.end(), true) == k.external.end()) return;
        budget_.memory.add(t.count / 8);
        if (t.node->type == kSaio) {
            t.external.assign(static_cast<size_t>(t.count), std::find(k.external.begin(), k.external.end(), false) == k.external.end());
            return;
        }
        t.external.resize(static_cast<size_t>(t.count));
        const Bytes& s = k.stsc;
        const uint64_t runs = s.size() >= 8 ? std::min<uint64_t>(get(s, 4, 4), (s.size() - 8) / 12) : 0;
        uint64_t next = 0, index = 1;
        for (uint64_t chunk = 1; chunk <= t.count; ++chunk) {
            for (; next < runs && get(s, 8 + 12 * next, 4) <= chunk; ++next) index = get(s, 8 + 12 * next + 8, 4);
            t.external[static_cast<size_t>(chunk - 1)] = index != 0 && index <= k.external.size() && k.external[static_cast<size_t>(index - 1)];
        }
    }

private:
    struct Track {
        std::vector<bool> external;   // per sample description
        Bytes stsc;                   // read when one of them is external
        MemoryHold hold;
    };
    void describe(Track& k, const Node& stbl) {
        const std::vector<bool>& self = selves(stbl.parent);
        const Node* stsd = stbl.child(kStsd);
        if (stsd == nullptr || std::find(self.begin(), self.end(), false) == self.end()) return;
        MemoryHold hold;
        const Bytes d = load(src_, *stsd, budget_, hold);
        for (uint64_t p = 8; p + 16 <= d.size();) {
            const uint64_t size = get(d, p, 4), ref = get(d, p + 14, 2);
            k.external.push_back(ref != 0 && ref <= self.size() && !self[static_cast<size_t>(ref - 1)]);
            if (size < 8) break;
            p += size;
        }
        if (std::find(k.external.begin(), k.external.end(), true) == k.external.end()) return;
        if (const Node* stsc = stbl.child(kStsc)) k.stsc = load(src_, *stsc, budget_, k.hold);
    }
    const ByteSource& src_;
    Budget& budget_;
    std::unordered_map<const Node*, std::vector<bool>> selves_;
    std::unordered_map<const Node*, Track> tracks_;
};

void read_iloc(PosTable& t, References& references, Budget& budget) {
    const Bytes& d = t.body;
    const unsigned version = static_cast<unsigned>(get(d, 0, 1));
    if (version > 2) refuse(t.path() + ": version " + std::to_string(version) + " is not known, so its positions cannot follow");
    uint64_t p = 4;
    const auto take = [&](unsigned width) {
        if (width > d.size() || p > d.size() - width) refuse(t.path() + ": the table of positions cannot be read");
        const uint64_t v = get(d, p, width);
        p += width;
        return v;
    };
    const uint64_t widths = take(2);
    const unsigned length_size = widths >> 8 & 15, index_size = version != 0 ? widths & 15 : 0;
    t.offset_size = widths >> 12 & 15;
    t.base_size = widths >> 4 & 15;
    for (const unsigned n : {t.offset_size, length_size, t.base_size, index_size})
        if (n != 0 && n != 4 && n != 8) refuse(t.path() + ": a field width of " + std::to_string(n));
    const unsigned id_size = version < 2 ? 2 : 4;
    const std::vector<bool>& selves = references.selves(t.node->parent);
    for (uint64_t items = take(id_size); items > 0; --items) {
        take(id_size);
        const uint64_t method = version != 0 ? take(2) & 15 : 0;
        const uint64_t ref = take(2);
        const uint64_t base_at = p, base = take(t.base_size);
        for (uint64_t extents = take(2); extents > 0; --extents) {
            take(index_size);
            const uint64_t offset_at = p, offset = take(t.offset_size);
            take(length_size);
            if (method != 0) continue;
            uint64_t sum = 0;
            if (!checked_add(base, offset, sum)) refuse(t.path() + ": a position above 64 bits");
            budget.memory.add(sizeof(IlocField));
            t.fields.push_back({offset_at, base_at, base, offset});
            t.external.push_back(ref != 0 && !(ref <= selves.size() && selves[static_cast<size_t>(ref - 1)]));
        }
    }
    t.count = t.fields.size();
}

PosTable read_table(const Node& n, const ByteSource& src, References& references, Budget& budget) {
    PosTable t;
    t.node = &n;
    t.body = load(src, n, budget, t.hold);
    if (t.body.size() < 8) refuse(n.path() + ": the table of positions cannot be read");
    if (n.type == kIloc) {
        read_iloc(t, references, budget);
        return t;
    }
    uint64_t count_at = 4;
    if (n.type == kSaio) {
        if (get(t.body, 0, 1) > 1) refuse(n.path() + ": version " + std::to_string(get(t.body, 0, 1)) + " is not known, so its positions cannot follow");
        if (get(t.body, 1, 3) & 1) count_at += 8;
    }
    t.width = n.type == kCo64 || (n.type == kSaio && get(t.body, 0, 1) == 1) ? 8 : 4;
    t.at = count_at + 4;
    if (t.at <= t.body.size()) t.count = get(t.body, count_at, 4);
    if (t.at > t.body.size() || t.count > (t.body.size() - t.at) / t.width) refuse(n.path() + ": the table of positions cannot be read");
    references.find_external(t);
    return t;
}

// Every table that can be read.  `unreadable`: why the first other one cannot, which stops a save that moves bytes and no other.
// The tables inside a `moov`, `meta` or `meco`, wherever that stands: also a `meta` in a `udta` of the top level names bytes of the file.
bool names_the_file(const Node& table) {
    for (const Node* n = table.parent; n != nullptr; n = n->parent)
        if (n->type == kMoov || n->type == kMeta || n->type == kMeco) return true;
    return false;
}

std::vector<PosTable> tables_of(const Node& root, const ByteSource& src, Budget& budget, std::exception_ptr& unreadable) {
    std::vector<PosTable> out;
    References references(src, budget);
    for (const auto& top : root.kids) {
        each(*top, [&](const Node& n) {
            if (n.type != kStco && n.type != kCo64 && n.type != kSaio && n.type != kIloc) return;
            if (!names_the_file(n)) return;
            try {
                out.push_back(read_table(n, src, references, budget));
            } catch (const Failure& f) {
                if (f.status() != AG4_UNSUPPORTED) throw;
                if (!unreadable) unreadable = std::current_exception();
            }
        });
    }
    return out;
}

// The `free`, `skip` and `wide` boxes with data in them: a chunk of a track or an item of a `meta` begins there.  They are no room.
using InUse = std::unordered_set<const Node*>;

std::vector<const Node*> rooms_of(const Node& root) {   // in file order
    std::vector<const Node*> rooms;
    each(root, [&](const Node& n) {
        if (n.type == kFree || n.type == kSkip || n.type == kWide) rooms.push_back(&n);
    });
    return rooms;
}

// `all`: S37a, nobody knows where all data lie, so every room may hold some.
InUse rooms_in_use(const Node& root, const std::vector<PosTable>& tables, std::vector<ByteRange> fragments, bool all) {
    const std::vector<const Node*> rooms = rooms_of(root);
    if (all) return InUse(rooms.begin(), rooms.end());
    InUse used;
    if (rooms.empty()) return used;
    for (const PosTable& t : tables)
        for (uint64_t i = 0; i < t.count; ++i) {
            if (t.elsewhere(i)) continue;
            const uint64_t p = t.entry(i);
            const auto it = std::upper_bound(rooms.begin(), rooms.end(), p, [](uint64_t x, const Node* n) { return x < n->start; });
            if (it != rooms.begin() && p < (*(it - 1))->end) used.insert(*(it - 1));
        }
    // both in file order, so each room is looked at once: a file may hold many of both
    std::sort(fragments.begin(), fragments.end(), [](const ByteRange& a, const ByteRange& b) { return a.offset < b.offset; });
    uint64_t covered = 0;   // the furthest end of the ranges that begin in front of the end of the room
    size_t next = 0;
    for (const Node* n : rooms) {
        for (; next < fragments.size() && fragments[next].offset < n->end; ++next) covered = std::max(covered, fragments[next].end());
        if (covered > n->start) used.insert(n);
    }
    return used;
}

// ---- the changes

// The bytes [start, stop) of the file, which begin at the child of `parent` that starts there (or behind its last one), become `content`, which stands inside
// `parent`.  In the second way `stop` lies behind the end of `parent`: the boxes in between go.
struct Piece {
    Bytes bytes;
    ByteRange kept;   // bytes of the file that stay where they are, instead: the inside of a large `free`
};
struct Splice {
    const Node* parent = nullptr;
    uint64_t start = 0, stop = 0;
    std::vector<Piece> content;
    std::string what;
};

struct Room {
    const Node* parent = nullptr;
    uint64_t start = 0, stop = 0;
    const Node* front = nullptr;     // the `free` directly in front
    ByteRange old;                   // the boxes that go
    std::vector<Shell> shells;       // new boxes around the content
    bool apart = false;              // S18: a box of the same kind stands behind the room: a `free` stays between
    bool parts = false;              // S18: without these boxes two runs of one kind would touch
    std::string what = "boxes";
};

bool is_room(const Node& n) { return n.type == kFree || n.type == kSkip; }

uint64_t room_behind(const Node& parent, size_t index, uint64_t none, const InUse& used, bool top = false) {
    uint64_t end = none;
    for (; index < parent.kids.size(); ++index) {
        const Node& k = *parent.kids[index];
        if ((!is_room(k) && !(top && k.type == kWide)) || used.count(&k) != 0) break;
        end = k.end;
    }
    return end;
}

// The box whose children `run` covers, from `first` to in front of `last`.  Its last bytes may form no box: a tag that ends in a box of a wrong size reaches to the
// end of its parent.
bool find_run(const Node& n, ByteRange run, const Node*& parent, size_t& first, size_t& last) {
    const auto it = std::lower_bound(n.kids.begin(), n.kids.end(), run.offset, [](const std::unique_ptr<Node>& k, uint64_t at) { return k->end <= at; });
    first = static_cast<size_t>(it - n.kids.begin());
    if (n.parent != nullptr && n.tail < n.end && run.end() == n.end && run.offset <= n.tail && (it == n.kids.end() ? n.tail : n.kids[first]->start) == run.offset) {
        parent = &n;
        last = n.kids.size();
        return true;
    }
    if (it == n.kids.end()) return false;
    if (n.kids[first]->start == run.offset)
        for (last = first; last < n.kids.size() && n.kids[last]->end <= run.end();)
            if (n.kids[last++]->end == run.end()) {
                parent = &n;
                return true;
            }
    return find_run(*n.kids[first], run, parent, first, last);
}

// What the damaged last box of `n` is for the reader, which lists it as a tag or as the end of one.
Mp4UserKind tail_kind(const Node& n) { return n.type == kUdta && n.damaged ? mp4_user_kind(n.tail_type) : Mp4UserKind::Other; }
// Whether one of the runs takes the bytes of `n` that form no box.
bool takes_tail(const std::vector<ByteRange>& runs, const Node& n) {
    return n.tail < n.end && std::any_of(runs.begin(), runs.end(), [&](const ByteRange& r) { return r.offset <= n.tail && r.end() == n.end; });
}

// `gone`: the runs that this save removes.
Room room_of(const Node& root, ByteRange run, const InUse& used, const std::vector<ByteRange>& gone = {}) {
    Room r;
    size_t first = 0, last = 0;
    if (run.length == 0 || !find_run(root, run, r.parent, first, last)) refuse("no whole boxes from " + std::to_string(run.offset) + " to " + std::to_string(run.end()));
    const auto& kids = r.parent->kids;
    const auto kind = [&](size_t i) { return i < kids.size() ? mp4_user_kind(kids[i]->type) : i == kids.size() ? tail_kind(*r.parent) : Mp4UserKind::Other; };
    const Mp4UserKind own = kind(first);
    const bool to_end = takes_tail({run}, *r.parent);   // the run takes the damaged last box: nothing stands behind it
    r.old = run;
    r.start = run.offset;
    r.stop = room_behind(*r.parent, last, run.end(), used);
    if (last - first == 1) r.what = "'" + mp4_type_name(kids[first]->type) + "'";
    if (first > 0 && kids[first - 1]->type == kFree && used.count(kids[first - 1].get()) == 0 && (own == Mp4UserKind::Other || first < 2 || kind(first - 2) != own)) r.front = kids[first - 1].get();
    size_t next = last;
    while (next < kids.size() && kids[next]->end <= r.stop) ++next;
    r.apart = !to_end && own != Mp4UserKind::Other && kind(next) == own;
    size_t before = first, behind = last;
    const auto passes = [&](const Node& n) {
        return is_room(n) || std::any_of(gone.begin(), gone.end(), [&](const ByteRange& g) { return n.start >= g.offset && n.end <= g.end(); });
    };
    while (before > 0 && passes(*kids[before - 1])) --before;
    while (behind < kids.size() && passes(*kids[behind])) ++behind;
    r.parts = before > 0 && kind(before - 1) != Mp4UserKind::Other && kind(before - 1) == kind(behind) && !to_end && !(behind == kids.size() && takes_tail(gone, *r.parent));
    return r;
}

// Room for new boxes: at the end of `parent`, in new boxes of their own.
Room room_at_end(const Node& parent, std::vector<Shell> shells) {
    Room r;
    r.parent = &parent;
    r.start = r.stop = parent.tail;
    r.shells = std::move(shells);
    return r;
}

// Room for new boxes in a `udta`.  A damaged last box that is a tag, or the end of one, stays the last: they go in front of that run.  `rewritten`: the runs of this save.
Room room_in_user_data(const Node& udta, std::vector<Shell> shells, bool alone, const InUse& used, const std::vector<ByteRange>& rewritten) {
    Room r = room_at_end(udta, std::move(shells));
    if (takes_tail(rewritten, udta)) {
        r.start = r.stop = udta.end;
        return r;
    }
    size_t behind = udta.kids.size();
    if (const Mp4UserKind kind = tail_kind(udta); kind != Mp4UserKind::Other)
        while (behind > 0 && mp4_user_kind(udta.kids[behind - 1]->type) == kind) {
            --behind;
            r.start = r.stop = udta.kids[behind]->start;
        }
    for (; alone && behind > 0 && is_room(*udta.kids[behind - 1]) && used.count(udta.kids[behind - 1].get()) == 0; --behind) r.start = udta.kids[behind - 1]->start;
    return r;
}

// The handler of a `meta` and the place behind its `hdlr`; index 0: it has none.
struct Handler {
    uint32_t type = 0;
    size_t index = 0;
};
Handler handler_of(const Node& meta, const ByteSource& src) {
    for (size_t i = 0; i < meta.kids.size(); ++i) {
        const Node& k = *meta.kids[i];
        if (k.type != kHdlr) continue;
        Bytes type(4);
        if (k.end - k.payload >= 12) read_exact(src, k.payload + 8, type);
        return {static_cast<uint32_t>(get(type, 0, 4)), i + 1};
    }
    return {};
}
Room room_behind_handler(const Node& meta, size_t index, const InUse& used) {
    Room r;
    r.parent = &meta;
    r.start = index == 0 ? meta.body : meta.kids[index - 1]->end;
    r.stop = room_behind(meta, index, r.start, used);
    return r;
}
// An `ilst` without an item is no tag of the model: a new one takes its place.
bool hollow(const Node& ilst) {
    return std::all_of(ilst.kids.begin(), ilst.kids.end(), [](const auto& k) { return is_room(*k); }) && (!ilst.kids.empty() || ilst.end == ilst.payload);
}

// A new `ilst` in the `meta` of moov/udta.
Room room_for_ilst(const Node& root, const Node& meta, const ByteSource& src, const InUse& used) {
    if (!meta.box->container) refuse("moov/udta/meta has an unknown form: a new 'ilst' has no place in it");
    const Handler h = handler_of(meta, src);
    if (h.index != 0 && h.type != kMdir)
        refuse("moov/udta holds a 'meta' of another handler ('" + mp4_type_name(h.type) + "'): iTunes metadata would need a second 'meta', which is not allowed there");
    if (const Node* held = meta.child(kIlst)) {   // behind the check of the handler: a `meta` of `mdta` holds an `ilst` too
        if (!hollow(*held)) refuse("moov/udta/meta holds an 'ilst' that is no tag of the file: it is not replaced");
        return room_of(root, {held->start, held->end - held->start}, used);
    }
    if (h.index == 0 && meta.damaged) refuse("moov/udta/meta is damaged in front of its handler: a new 'ilst' has no place in it");
    return room_behind_handler(meta, h.index, used);
}

// `keys` and an `ilst` without an item (S31): the place of the next `mdta` tag.
bool awaits_mdta(const Node& meta, const ByteSource& src) {
    if (!meta.box->container || meta.child(kKeys) == nullptr) return false;
    const Node* ilst = meta.child(kIlst);
    return ilst != nullptr && hollow(*ilst) && handler_of(meta, src).type == kMdta;
}

// The new content of the `meta` of moov, which is there (S32, S34), or of one that awaits it.
Room room_in_movie_meta(const Node& root, const Node& meta, uint32_t handler, Bytes& content, const ByteSource& src, const InUse& used) {
    if (!meta.box->container) refuse("moov/meta has an unknown form: new metadata have no place in it");
    const Handler h = handler_of(meta, src);
    if (h.index == 0) refuse("moov holds a 'meta' without a handler: new metadata would need a second 'meta', which is not allowed there");
    if (h.type != handler) refuse("moov holds a 'meta' of another handler ('" + mp4_type_name(h.type) + "'): these metadata would need a second 'meta', which is not allowed there");
    if (handler == kId32) {
        if (meta.child(kId32) != nullptr) refuse("moov/meta holds an 'ID32' that is no tag of the file: it is not replaced");
        return room_behind_handler(meta, h.index, used);
    }
    const Node *keys = meta.child(kKeys), *ilst = meta.child(kIlst);
    if (keys == nullptr && ilst == nullptr) return room_behind_handler(meta, h.index, used);
    if (keys == nullptr || ilst == nullptr || !hollow(*ilst))
        refuse("moov/meta holds 'keys' or an 'ilst' that are no tag of the file: they are not replaced");
    // the entries of that `keys` name nothing; what stands between the two boxes stays between them
    const Node &one = keys->start < ilst->start ? *keys : *ilst, &two = keys->start < ilst->start ? *ilst : *keys;
    if (content.size() >= kBoxHeader) {
        Bytes between(static_cast<size_t>(two.start - one.end));
        read_exact(src, one.end, between);
        content.insert(content.begin() + static_cast<std::ptrdiff_t>(get(content, 0, 4)), between.begin(), between.end());
    }
    return room_of(root, {one.start, two.end - one.start}, used);
}

// Whether a new tag of the handler finds its place in the `meta` as it is.
bool takes(const Node& meta, uint32_t handler, const ByteSource& src) {
    const Handler h = handler_of(meta, src);
    if (handler == kMdir) {
        const Node* list = meta.child(kIlst);
        return (h.index == 0 || h.type == kMdir) && (list == nullptr || hollow(*list));
    }
    if (h.index == 0 || h.type != handler) return false;
    if (handler == kId32) return meta.child(kId32) == nullptr;
    return awaits_mdta(meta, src) || (meta.child(kKeys) == nullptr && meta.child(kIlst) == nullptr);
}

// Whether nothing would be lost with the `meta`: it holds its handler, `keys`, room and an `ilst` without an item, or tags that this save removes.  A new tag of
// another handler may replace it then.
bool spent(const Node& meta, const InUse& used, const std::vector<ByteRange>& removed) {
    if (!meta.box->container || meta.damaged || meta.tail != meta.end) return false;
    return std::all_of(meta.kids.begin(), meta.kids.end(), [&](const auto& k) {
        if (is_room(*k)) return used.count(k.get()) == 0;
        if (k->type == kHdlr || k->type == kKeys || (k->type == kIlst && !k->damaged && hollow(*k))) return true;
        return (k->type == kIlst || k->type == kId32) && std::any_of(removed.begin(), removed.end(), [&](const ByteRange& r) { return k->start >= r.offset && k->end <= r.end(); });
    });
}

// The place of a `meta` that is replaced as a whole.
Room room_of_meta(const Node& root, const Node& meta, uint32_t handler, const InUse& used) {
    Room r = room_of(root, {meta.start, meta.end - meta.start}, used);
    r.shells = {Shell{kMeta, {}, meta_lead(handler)}};
    return r;
}

struct Job {
    Room room;
    Bytes box;
};
// The new things of one save (S19): nothing where there is none.
struct NewBoxes {
    std::optional<Bytes> ilst, user_data, meta;
    uint32_t handler = 0;
};

// What a save does to the tags that are there.
struct OldRuns {
    std::vector<ByteRange> rewritten;   // all of them
    std::vector<ByteRange> gone;        // those that leave nothing
    std::vector<ByteRange> removed;     // the tags the caller removes, without a new one in their place
};

// The `meta` boxes that are replaced: what happens inside them has no place any more.
using Replaced = std::vector<const Node*>;

Replaced place_new(std::vector<Job>& jobs, const Node& root, NewBoxes n, const ByteSource& src, const InUse& used, const OldRuns& old) {
    Replaced replaced;
    if (!n.ilst && !n.user_data && !n.meta) return replaced;
    const Node* moov = root.child(kMoov);
    if (moov == nullptr) refuse("the file has no 'moov' box");
    const Node* udta = nullptr;   // the first with a `meta`, else the first
    for (const auto& k : moov->kids)
        if (k->type == kUdta && (udta == nullptr || (udta->child(kMeta) == nullptr && k->child(kMeta) != nullptr))) udta = k.get();
    if (const Node* meta = udta != nullptr ? udta->child(kMeta) : nullptr; meta != nullptr && n.ilst) {
        const bool instead = !takes(*meta, kMdir, src) && spent(*meta, used, old.removed);
        jobs.push_back({instead ? room_of_meta(root, *meta, kMdir, used) : room_for_ilst(root, *meta, src, used), std::move(*n.ilst)});
        if (instead) replaced.push_back(meta);
        n.ilst.reset();
    }
    const Node* meta_of_moov = moov->child(kMeta);
    if (n.meta && n.handler == kMdta && (meta_of_moov == nullptr || !awaits_mdta(*meta_of_moov, src)))
        for (const auto& k : moov->kids)   // FFmpeg's place: it would not look behind an emptied one there
            if (const Node* meta = k->type == kUdta ? k->child(kMeta) : nullptr; meta != nullptr && awaits_mdta(*meta, src) && std::find(replaced.begin(), replaced.end(), meta) == replaced.end()) {
                meta_of_moov = meta;
                break;
            }
    if (const Node* meta = meta_of_moov; meta != nullptr && n.meta) {
        const bool instead = !takes(*meta, n.handler, src) && spent(*meta, used, old.removed);
        const Room room = instead ? room_of_meta(root, *meta, n.handler, used) : room_in_movie_meta(root, *meta, n.handler, *n.meta, src, used);
        jobs.push_back({room, std::move(*n.meta)});
        if (instead) replaced.push_back(meta);
        n.meta.reset();
    }
    // what stands in `udta`: the user data, then the `meta` with the `ilst`
    if (n.ilst || n.user_data) {
        std::vector<Shell> shells;
        Bytes content = n.user_data ? std::move(*n.user_data) : Bytes();
        const bool alone = !n.ilst;
        if (n.ilst) {
            shells.push_back({kMeta, std::move(content), meta_lead(kMdir)});
            content = std::move(*n.ilst);
        }
        if (udta != nullptr) {
            jobs.push_back({room_in_user_data(*udta, std::move(shells), alone, used, old.rewritten), std::move(content)});
        } else {
            Bytes before;
            if (n.meta) before = wrapped(std::move(*n.meta), {Shell{kMeta, {}, meta_lead(n.handler)}});
            n.meta.reset();
            shells.insert(shells.begin(), Shell{kUdta, std::move(before), {}});
            jobs.push_back({room_at_end(*moov, std::move(shells)), std::move(content)});
        }
    }
    if (n.meta) jobs.push_back({room_at_end(*moov, {Shell{kMeta, {}, meta_lead(n.handler)}}), std::move(*n.meta)});
    return replaced;
}

void add_new(NewBoxes& n, Mp4Rewrite& r) {
    const auto put_into = [&](std::optional<Bytes>& to) {
        if (to) to->insert(to->end(), r.box.begin(), r.box.end());
        else to = std::move(r.box);
    };
    switch (r.place.create) {
        case Mp4New::MovieIlst: put_into(n.ilst); break;
        case Mp4New::MovieUserData: put_into(n.user_data); break;
        case Mp4New::MovieMeta: put_into(n.meta); n.handler = r.place.handler; break;
        case Mp4New::None: break;
    }
}

// Why the file can be written in place only (S12), or "".
std::string in_place_reason(const Node& root) {
    const auto moovs = std::count_if(root.kids.begin(), root.kids.end(), [](const std::unique_ptr<Node>& k) { return k->type == kMoov; });
    return moovs > 1 ? "the file has several 'moov' boxes" : "";
}

class Layout {
public:
    Layout(WritePlan& plan, const ByteSource& src, const ConfigValues& config, ByteRange boxes)
        : plan_(plan), src_(src), budget_(config.limits()),
          walk_(walk_boxes(src, boxes, 0, 0, config.limits(), budget_)),
          padding_(static_cast<uint64_t>(config.get_int(AG4_OPT_PADDING_MP4))), max_padding_(static_cast<uint64_t>(config.get_int(AG4_OPT_MAX_PADDING))),
          strategy_(config.get_enum<WriteStrategy>(AG4_OPT_WRITE)) {
        root_.start = root_.payload = root_.body = boxes.offset;
        root_.end = boxes.end();
        add_kids(root_, walk_.boxes, src);
        reason_ = in_place_reason(root_);
    }

    const std::string& reason() const noexcept { return reason_; }
    void check_new(const std::vector<Mp4Place>& places, std::vector<ByteRange> removed) {
        const std::vector<PosTable> tables = tables_of(root_, src_, budget_, unreadable_);   // the save tells what cannot be read, if it matters there
        const Mp4FragmentPositions fragments = this->fragments();
        used_ = rooms_in_use(root_, tables, fragments.used(), data_unknown(fragments));
        NewBoxes n;
        for (const Mp4Place& place : places) {
            Mp4Rewrite r{place, {}};
            add_new(n, r);
        }
        std::vector<Job> jobs;
        OldRuns old;
        old.removed = std::move(removed);
        place_new(jobs, root_, std::move(n), src_, used_, old);
    }

    bool movie_meta_awaits() const {
        const Node* moov = root_.child(kMoov);
        const Node* meta = moov != nullptr ? moov->child(kMeta) : nullptr;
        return meta != nullptr && awaits_mdta(*meta, src_);
    }

    void run(std::vector<Mp4Rewrite> rewrites, Mp4Around around) {
        tables_ = tables_of(root_, src_, budget_, unreadable_);
        Mp4FragmentPositions fragments = this->fragments();
        const bool unknown = data_unknown(fragments);
        used_ = rooms_in_use(root_, tables_, fragments.used(), unknown);
        std::vector<Job> jobs;
        NewBoxes fresh;
        OldRuns old;
        for (const Mp4Rewrite& r : rewrites)
            if (r.place.create == Mp4New::None) {
                old.rewritten.push_back(r.place.boxes);
                if (r.box.empty()) old.gone.push_back(r.place.boxes);
                if (r.removed) old.removed.push_back(r.place.boxes);
            }
        for (Mp4Rewrite& r : rewrites)
            if (r.place.create != Mp4New::None) add_new(fresh, r);
            else {
                Room room = room_of(root_, r.place.boxes, used_, old.gone);
                jobs.push_back({std::move(room), std::move(r.box)});
            }
        const Replaced replaced = place_new(jobs, root_, std::move(fresh), src_, used_, old);
        std::erase_if(jobs, [&](const Job& j) { return std::find(replaced.begin(), replaced.end(), j.room.parent) != replaced.end(); });
        std::stable_sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.room.start < b.room.start; });
        for (Job& j : jobs) choose(j, &j == &jobs.back());
        std::sort(splices_.begin(), splices_.end(), [](const Splice& a, const Splice& b) { return a.start < b.start; });
        uint64_t front = 0;
        for (const Step& s : around.front) front += new_length(s);
        const bool moves = rebuilt_ || front != root_.start;
        if (moves && !reason_.empty()) refuse(reason_ + ": it can only be written in place, and this change moves its boxes");
        if (moves) {
            each(root_, [&](const Node& n) {
                if (n.damaged && n.type != kUdta && n.type != kMeta) refuse(n.path() + ": the box is damaged, so not every position in it can be found and corrected");
                if (n.damaged && n.type == kMeta && !n.box->container) refuse(n.path() + ": a 'meta' of unknown form, so not every position in it can be found and corrected");
            });
            if (unreadable_) std::rethrow_exception(unreadable_);
        }
        mark(moves);
        std::vector<Step> steps;
        for (;;) {
            steps = around.front;
            emits_.clear();
            laid_ = 0;
            layout(root_, steps);
            if (laid_ != splices_.size()) throw Failure(AG4_INTERNAL, "a planned change found no place among the boxes");
            Mp4FragmentMove move;
            if (moves && fragments.any()) move = move_fragments(fragments, steps);   // before the tags behind the boxes, which no index of the fragments names
            const size_t boxes_end = steps.size();
            steps.insert(steps.end(), around.back.begin(), around.back.end());
            if (!moves) {
                check_positions(steps);
                check_runs(steps, fragments.used(), true);
                if (unknown) check_rooms(steps);
                break;
            }
            if (map_positions(steps) || !reserve(move)) continue;   // a table got wide: again; tables only grow, so this ends
            if (fragments.has_sidx()) plan_.infos.push_back("a streaming manifest that names byte ranges of this file has to be made again");
            write_fragments(steps, boxes_end, std::move(move));
            check_runs(steps, fragments.used(), false);
            check_entries(steps);
            break;
        }
        const size_t first = around.front.size(), last = steps.size() - around.back.size();
        for (size_t i = 0; i < steps.size(); ++i) {   // copies of boxes that follow each other are one; each tag around them keeps its step
            Step& s = steps[i];
            if (i > first && i < last && s.kind == StepKind::Copy) copy(plan_.steps, s.source.offset, s.source.end(), s.range);
            else plan_.steps.push_back(std::move(s));
        }
        iff::decide_mode(plan_, strategy_);
    }

private:
    // S37a: what names data cannot be read, in a table, a fragment or a damaged box, so the data may lie in any `free` box.
    bool data_unknown(const Mp4FragmentPositions& fragments) const {
        bool damaged = false;
        each(root_, [&](const Node& n) { damaged = damaged || (n.damaged && n.type != kUdta && (n.type != kMeta || !n.box->container)); });
        return damaged || unreadable_ || fragments.data_unknown();
    }
    bool allowed(uint64_t rest) const { return rest == 0 || (rest >= kBoxHeader && rest <= kMax32 && (rest - kBoxHeader <= max_padding_ || !reason_.empty())); }
    bool fits(uint64_t window, uint64_t length) const { return window >= length && allowed(window - length); }
    // AlwaysRebuild asks for the layout of a rebuild; a file that can only be written in place keeps its layout and is written through a temporary file.
    bool may_fill() const { return strategy_ != WriteStrategy::AlwaysRebuild || !reason_.empty(); }

    // The bytes that fill [start, stop): the content in its new boxes and one `free`.
    static std::vector<Piece> filled(Bytes content, const Room& room, uint64_t start, uint64_t stop) {
        const uint64_t rest = stop - start - wrapped(content, room.shells).size();
        std::vector<Piece> out;
        if (rest <= kBoxHeader + kBigFree) {
            append_free(content, rest);
            out.push_back({wrapped(std::move(content), room.shells), {}});
            return out;
        }
        put(content, rest, 4);
        put(content, kFree, 4);
        Bytes head = wrapped(std::move(content), room.shells, rest - kBoxHeader);
        uint64_t at = start + head.size();
        out.push_back({std::move(head), {}});
        if (room.old.length != 0 && room.old.end() > at) {   // nothing of the old boxes stays readable
            const uint64_t zeros = std::max(at, room.old.offset);
            if (zeros > at) out.push_back({{}, {at, zeros - at}});
            out.push_back({Bytes(static_cast<size_t>(room.old.end() - zeros)), {}});
            at = room.old.end();
        }
        if (at < stop) out.push_back({{}, {at, stop - at}});
        return out;
    }
    static std::vector<Piece> whole(Bytes b) {
        std::vector<Piece> out;
        if (!b.empty()) out.push_back({std::move(b), {}});
        return out;
    }

    // `last`: no other change follows.  The room behind the movie goes to the last one alone, because the others may stand in the same boxes.
    void choose(Job& job, bool last) {
        Room& room = job.room;
        Bytes& box = job.box;
        if (box.empty()) {   // S6
            const uint64_t length = room.old.length;
            Bytes gone;
            if (may_fill() && allowed(length)) {
                append_free(gone, length);
            } else {
                rebuilt_ = true;
                if (room.parts) append_free(gone, kBoxHeader);   // S18
            }
            taken_ = room.old.end();
            splices_.push_back({room.parent, room.start, taken_, whole(std::move(gone)), room.what});
            return;
        }
        room.start = std::max(room.start, std::min(taken_, room.stop));   // new user data behind a run that took the same `free`
        const uint64_t length = box.size(), all = wrapped(box, room.shells).size();
        const auto fits_here = [&](uint64_t window) { return fits(window, all) && (!room.apart || window != all); };
        std::vector<uint64_t> starts{room.start};
        if (room.front != nullptr && room.front->start >= taken_) starts.push_back(room.front->start);
        const auto fill = [&](uint64_t start, uint64_t stop) {
            taken_ = stop;
            splices_.push_back({room.parent, start, stop, filled(std::move(box), room, start, stop), room.what});
        };
        if (may_fill()) {
            for (const uint64_t start : starts)   // S8
                if ((room.shells.empty() || room.old.length != 0) && fits_here(room.stop - start)) return fill(start, room.stop);
            const Node* top = room.parent;        // S9, also for a new `meta` or `udta`
            bool ends_all = last;
            for (const Node* n = room.parent; n != &root_; n = n->parent) {
                ends_all = ends_all && n->end == room.stop;
                top = n;
            }
            if (ends_all && top->type == kMoov) {
                size_t i = 0;
                while (root_.kids[i].get() != top) ++i;
                const uint64_t trail = room_behind(root_, i + 1, 0, used_, true);
                bool headers = trail != 0;
                for (const Node* n = room.parent; headers && n != &root_; n = n->parent) headers = n->box->large || n->end - n->start + (trail - room.stop) <= kMax32;
                if (headers)
                    for (const uint64_t start : starts)
                        if (fits_here(trail - start)) return fill(start, trail);
            }
        }
        const bool at_end = !room.shells.empty() && room.old.length == 0;
        const uint64_t free_bytes = at_end ? 0 : room.stop - starts.back();
        const std::string need = (room.what == "boxes" ? "the new boxes have " : "the new " + room.what + " has ") + std::to_string(at_end ? length : all) + " bytes, " + std::to_string(free_bytes) + " are free in its place";
        if (!reason_.empty()) refuse(reason_ + ": it can only be written in place, and " + need);
        if (strategy_ == WriteStrategy::InPlaceOnly) refuse("the changes cannot be written in place (WriteStrategy InPlaceOnly): " + need);
        rebuilt_ = true;   // S10
        if (padding_ != 0 || room.apart) append_free(box, kBoxHeader + padding_);
        taken_ = room.stop;
        splices_.push_back({room.parent, room.start, room.stop, whole(wrapped(std::move(box), room.shells)), room.what});
    }

    // The boxes with a change inside: the others are copied whole.
    void mark(bool moves) {
        const auto up = [&](const Node* n) {
            for (; n != nullptr && touched_.insert(n).second; n = n->parent) {}
        };
        for (size_t i = 0; moves && i < tables_.size(); ++i) {
            table_of_[tables_[i].node] = i;
            up(tables_[i].node);
        }
        for (const Splice& s : splices_) up(s.parent);
    }

    static void copy(std::vector<Step>& steps, uint64_t from, uint64_t to, RangeKind kind) {
        if (from == to) return;
        if (!steps.empty() && steps.back().kind == StepKind::Copy && steps.back().range == kind && steps.back().source.end() == from) steps.back().source.length += to - from;
        else steps.push_back(copy_step({from, to - from}, kind));
    }

    // The steps of the content of `n` or, for a box, of the whole of it.  Returns the new length.
    uint64_t layout(const Node& n, std::vector<Step>& steps) {
        if (const auto t = table_of_.find(&n); t != table_of_.end()) {
            const uint64_t length = tables_[t->second].new_length();
            emits_.push_back({steps.size(), t->second});
            steps.push_back(emit_step({n.start, n.end - n.start}, RangeKind::ContainerMeta, Bytes(static_cast<size_t>(length))));
            return length;
        }
        if (const auto r = resized_.find(n.start); r != resized_.end() && n.parent == &root_) {
            steps.push_back(emit_step({n.start, n.end - n.start}, RangeKind::ContainerMeta, Bytes(static_cast<size_t>(r->second))));
            return r->second;
        }
        if (n.parent != nullptr && touched_.count(&n) == 0) {
            copy(steps, n.start, n.end, n.type == kMdat ? RangeKind::Audio : RangeKind::Opaque);
            return n.end - n.start;
        }
        const size_t header = steps.size();
        if (n.parent != nullptr) steps.push_back(emit_step({n.start, n.payload - n.start}, RangeKind::ContainerMeta, Bytes(static_cast<size_t>(n.payload - n.start))));
        copy(steps, n.payload, n.body, RangeKind::Opaque);
        uint64_t length = n.body - n.start, at = n.body;
        const auto splice = [&](uint64_t up_to, bool last) {
            for (const Splice& s : splices_) {
                if (s.parent != &n || s.start < at || (last ? s.start > up_to : s.start >= up_to)) continue;
                ++laid_;
                copy(steps, at, s.start, RangeKind::Opaque);
                length += s.start - at;
                if (s.content.empty() && s.stop != s.start) steps.push_back(removed_step({s.start, s.stop - s.start}, RangeKind::Tag, s.what == "boxes" ? "the boxes are removed" : "the " + s.what + " is removed"));
                at = s.start;
                for (size_t i = 0; i < s.content.size(); ++i) {
                    const Piece& p = s.content[i];
                    if (p.kept.length != 0) {
                        copy(steps, p.kept.offset, p.kept.end(), RangeKind::Opaque);
                        length += p.kept.length;
                        at = p.kept.end();
                        continue;
                    }
                    const uint64_t to = i + 1 == s.content.size() ? s.stop : s.content[i + 1].kept.length != 0 ? s.content[i + 1].kept.offset : at + p.bytes.size();
                    steps.push_back(emit_step({at, to - at}, RangeKind::Tag, p.bytes));
                    length += p.bytes.size();
                    at = to;
                }
                at = s.stop;
            }
        };
        for (const auto& k : n.kids) {
            splice(k->end, false);
            for (const Splice& s : splices_)   // the second way: these boxes went into the `moov`
                if (s.parent != &n && s.start <= at && s.stop > at) at = std::min(s.stop, n.end);
            if (k->start < at) continue;
            length += layout(*k, steps);
            at = k->end;
        }
        splice(n.end, true);
        if (at < n.end) {
            copy(steps, at, n.end, RangeKind::Opaque);
            length += n.end - at;
        }
        if (n.parent != nullptr) {
            if (length == n.end - n.start) steps[header] = copy_step({n.start, n.payload - n.start}, RangeKind::Opaque);
            else write_header(n, steps[header], length);
        }
        return length;
    }

    static void write_header(const Node& n, Step& step, uint64_t length) {
        Bytes& b = step.bytes;
        put_at(b, 4, n.type, 4);
        if (n.box->large) {
            put_at(b, 0, 1, 4);
            put_at(b, 8, length, 8);
        } else if (!n.box->to_end) {
            if (length > kMax32) refuse(n.path() + ": the box grows above 4 GiB, and its header has only 32 bits for the size");
            put_at(b, 0, length, 4);
        }
    }

    struct Run {
        ByteRange source;
        uint64_t at;
    };
    static std::vector<Run> copies(const std::vector<Step>& steps) {
        std::vector<Run> runs;
        uint64_t at = 0;
        for (const Step& s : steps) {
            if (s.kind == StepKind::Copy) runs.push_back({s.source, at});
            at += new_length(s);
        }
        return runs;
    }
    static std::optional<uint64_t> placed_in(const std::vector<Run>& runs, uint64_t p) {
        auto it = std::upper_bound(runs.begin(), runs.end(), p, [](uint64_t x, const Run& r) { return x < r.source.offset; });
        if (it != runs.begin()) --it;
        if (it == runs.end() || p < it->source.offset || p >= it->source.end()) return std::nullopt;
        return it->at + (p - it->source.offset);
    }
    static uint64_t moved_in(const std::vector<Run>& runs, uint64_t p, const PosTable& t) {
        const std::optional<uint64_t> to = placed_in(runs, p);
        if (!to) refuse(t.path() + ": the position " + std::to_string(p) + " points at bytes this save changes, or behind the end of the file: it cannot follow");
        return *to;
    }

    // ---- the fragments

    Mp4FragmentPositions fragments() {
        Mp4ExternalDescriptions external;
        References references(src_, budget_);
        if (root_.child(mp4_type("moof")) != nullptr)
            each(root_, [&](const Node& stbl) {   // every `stbl` of a track of a `moov`, as the check of the plan does
                if (stbl.type != kStbl) return;
                const Node* trak = &stbl;
                for (const uint32_t type : {kMinf, kMdia, kTrak, kMoov}) {
                    if (trak->parent == nullptr || trak->parent->type != type) return;
                    if (type != kMoov) trak = trak->parent;
                }
                if (trak->parent->parent != &root_) return;
                const std::vector<bool>* found = nullptr;
                try {
                    found = &references.external_of(stbl);
                } catch (const Failure& f) {
                    if (f.status() != AG4_UNSUPPORTED) throw;
                    if (!unreadable_) unreadable_ = std::current_exception();
                    return;
                }
                const Node* tkhd = trak->child(mp4_type("tkhd"));
                if (tkhd == nullptr || tkhd->end - tkhd->payload < 24) return;
                MemoryHold hold;
                const Bytes b = load(src_, *tkhd, budget_, hold);
                budget_.memory.add(sizeof(uint32_t) + sizeof(std::vector<bool>));
                const auto [it, fresh] = external.emplace(static_cast<uint32_t>(get(b, get(b, 0, 1) == 1 ? 20 : 12, 4)), *found);
                if (!fresh && it->second != *found && !unreadable_)
                    unreadable_ = std::make_exception_ptr(Failure(AG4_UNSUPPORTED, trak->path() + ": two tracks have one ID, and the data of one of them lie in another file"));
            });
        return Mp4FragmentPositions(src_, walk_.boxes, external, budget_);
    }

    // `steps`: the new file up to the end of the boxes.
    static Mp4FragmentMove move_fragments(Mp4FragmentPositions& fragments, const std::vector<Step>& steps) {
        const std::vector<Run> runs = copies(steps);
        std::vector<uint64_t> at;   // of each step in the new file, and of the end
        uint64_t end = 0;
        for (const Step& s : steps) {
            at.push_back(end);
            end += new_length(s);
        }
        const uint64_t old_end = steps.empty() ? 0 : steps.back().source.end();
        Mp4Moves to;
        to.place = [&](uint64_t p) { return placed_in(runs, p); };
        to.boundary = [&](uint64_t p) -> Mp4Boundary {
            if (p >= old_end) return {end + (p - old_end), true};
            // the first step that stands for bytes at or behind p: what is inserted there belongs to the box in front
            size_t i = static_cast<size_t>(std::partition_point(steps.begin(), steps.end(), [&](const Step& s) { return s.source.end() <= p; }) - steps.begin());
            const Step& s = steps[i];
            if (s.source.offset == p || new_length(s) == s.source.length) return {at[i] + (p - s.source.offset), true};
            while (i > 0 && (steps[i - 1].source.length == 0 || new_length(steps[i - 1]) != steps[i - 1].source.length)) --i;
            return {at[i], false};
        };
        return fragments.move(to);
    }

    // The boxes that get another length keep their place in the next layout.  False: it has to be made again.
    bool reserve(const Mp4FragmentMove& move) {
        bool done = true;
        for (const Mp4BoxPatch& b : move.boxes) {
            uint64_t& length = resized_[b.box.offset];
            done = done && length == b.bytes.size();
            length = b.bytes.size();
        }
        return done;
    }

    // The new fields go into the copies in front of `end`.
    void write_fragments(std::vector<Step>& steps, size_t end, Mp4FragmentMove move) {
        if (move.wrong_index) plan_.infos.push_back("the index of the fragments (tfra or sidx) was wrong before and stays so");
        if (move.fields.empty() && move.boxes.empty()) return;
        std::vector<Step> out;
        out.reserve(steps.size() + 2 * move.fields.size());
        size_t next = 0;
        for (size_t i = 0; i < steps.size(); ++i) {
            Step& s = steps[i];
            if (i < end && s.kind == StepKind::Emit)
                for (Mp4BoxPatch& b : move.boxes)
                    if (b.box.offset == s.source.offset && b.box.length == s.source.length) s.bytes = std::move(b.bytes);
            if (i >= end || s.kind != StepKind::Copy) {
                out.push_back(std::move(s));
                continue;
            }
            uint64_t from = s.source.offset;
            for (; next < move.fields.size() && move.fields[next].at < s.source.end(); ++next) {
                Mp4FieldPatch& f = move.fields[next];
                const uint64_t behind = f.at + f.bytes.size();
                if (f.at < from || behind > s.source.end()) throw Failure(AG4_INTERNAL, "a position of a fragment stands in bytes that change");
                if (f.at != from) out.push_back(copy_step({from, f.at - from}, s.range));
                out.push_back(emit_step({f.at, behind - f.at}, RangeKind::ContainerMeta, std::move(f.bytes)));
                from = behind;
            }
            if (from != s.source.end()) out.push_back(copy_step({from, s.source.end() - from}, s.range));
        }
        if (next != move.fields.size()) throw Failure(AG4_INTERNAL, "a position of a fragment found no place");
        steps = std::move(out);
    }

    // The samples of a run are copied in one piece, every byte: a damaged run can name bytes in which this save writes a position (found by fuzz_write).
    void check_runs(const std::vector<Step>& steps, const std::vector<ByteRange>& fragments, bool in_place) const {
        std::vector<Run> runs;
        for (const Run& r : copies(steps)) {
            if (r.source.length == 0) continue;
            if (!runs.empty() && runs.back().source.end() == r.source.offset && runs.back().at + runs.back().source.length == r.at) runs.back().source.length += r.source.length;
            else runs.push_back(r);
        }
        for (const ByteRange& r : fragments) {
            if (r.offset >= src_.size()) continue;
            const uint64_t last = std::min(r.end(), src_.size()) - 1;
            const std::optional<uint64_t> to = placed_in(runs, r.offset);
            auto it = std::upper_bound(runs.begin(), runs.end(), r.offset, [](uint64_t x, const Run& k) { return x < k.source.offset; });
            if (!to || last >= std::prev(it)->source.end() || (in_place && *to != r.offset))
                refuse("moof: the position " + std::to_string(r.offset) + " points at bytes this save changes: it cannot follow");
        }
    }

    // The same for the entries of the tables, one byte each.
    void check_entries(const std::vector<Step>& steps) const {
        const std::vector<Run> runs = copies(steps);
        for (const PosTable& t : tables_)
            for (uint64_t i = 0; i < t.count; ++i)
                if (!t.elsewhere(i)) (void)moved_in(runs, t.entry(i), t);
    }
    void check_rooms(const std::vector<Step>& steps) const {
        const std::vector<Run> runs = copies(steps);
        for (const Node* n : rooms_of(root_))
            if (placed_in(runs, n->start) != n->start || placed_in(runs, n->end - 1) != n->end - 1)
                refuse(n->path() + ": the box may hold data of a track, because what names them cannot be read, and this change needs its bytes");
    }

    // A save that leaves the boxes where they are leaves the tables as they are, so the bytes they name must stay in their place too, those of every track; a tag
    // behind the boxes may move.  What lies behind the end of the file is nothing.
    void check_positions(const std::vector<Step>& steps) const {
        const std::vector<Run> runs = copies(steps);
        for (const PosTable& t : tables_)
            for (uint64_t i = 0; i < t.count; ++i)
                if (!t.elsewhere(i) && t.entry(i) < src_.size() && moved_in(runs, t.entry(i), t) != t.entry(i))
                    refuse(t.path() + ": the position " + std::to_string(t.entry(i)) + " points into a tag behind the boxes, which this save moves: it cannot follow");
    }

    // Fills the tables of `steps`.  True: a table has to get wide, and the layout starts again.
    bool map_positions(std::vector<Step>& steps) {
        const std::vector<Run> runs = copies(steps);
        const auto moved = [&](uint64_t p, const PosTable& t) { return moved_in(runs, p, t); };
        bool again = false;
        for (PosTable& t : tables_)
            if (t.node->type == kStco && !t.wide)
                for (uint64_t i = 0; i < t.count && !t.wide; ++i)
                    if (!t.elsewhere(i) && moved(t.entry(i), t) > kMax32) t.wide = again = true;
        if (again) return true;
        for (const auto& [step, index] : emits_) {
            const PosTable& t = tables_[index];
            const Node& n = *t.node;
            Bytes& out = steps[step].bytes;
            const size_t header = static_cast<size_t>(n.payload - n.start);
            Bytes body = t.body;
            uint32_t type = n.type;
            if (n.type == kIloc) {
                move_iloc(t, body, moved);
            } else {
                const unsigned width = t.wide ? 8 : t.width;
                if (t.wide) {
                    type = kCo64;
                    body.resize(static_cast<size_t>(t.at));
                    body.resize(static_cast<size_t>(t.at + 8 * t.count));
                    body.insert(body.end(), t.body.begin() + static_cast<std::ptrdiff_t>(t.at + 4 * t.count), t.body.end());
                }
                for (uint64_t i = 0; i < t.count; ++i) {
                    const uint64_t v = t.elsewhere(i) ? t.entry(i) : moved(t.entry(i), t);
                    if (!fits_field(v, width)) refuse(t.path() + ": the position " + std::to_string(v) + " does not fit its 32 bits");
                    put_at(body, static_cast<size_t>(t.at + width * i), v, width);
                }
            }
            write_header(n, steps[step], out.size());
            put_at(out, 4, type, 4);
            std::copy(body.begin(), body.end(), out.begin() + static_cast<std::ptrdiff_t>(header));
        }
        return false;
    }

    template <typename F>
    static void move_iloc(const PosTable& t, Bytes& body, const F& moved) {
        for (uint64_t i = 0; i < t.count; ++i) {
            const IlocField& f = t.fields[static_cast<size_t>(i)];
            const uint64_t old = f.base + f.offset, now = t.elsewhere(i) ? old : moved(old, t);
            const uint64_t stored = t.base_size != 0 ? get(body, f.base_at, t.base_size) : 0;
            if (t.offset_size != 0) {   // the extent offset takes the change, the base stays
                if (now == old) continue;
                if (now < f.base || !fits_field(now - f.base, t.offset_size)) refuse(t.path() + ": the position " + std::to_string(now) + " does not fit its field");
                put_at(body, static_cast<size_t>(f.offset_at), now - f.base, t.offset_size);
            } else if (now != stored) {
                if (stored != f.base) refuse(t.path() + ": two extents share one base offset and move apart");
                if (now == old) continue;
                if (t.base_size == 0 || !fits_field(now, t.base_size)) refuse(t.path() + ": the position " + std::to_string(now) + " does not fit its field");
                put_at(body, static_cast<size_t>(f.base_at), now, t.base_size);
            }
        }
    }

    WritePlan& plan_;
    const ByteSource& src_;
    Budget budget_;
    Mp4Walk walk_;
    uint64_t padding_, max_padding_;
    WriteStrategy strategy_;
    Node root_;
    std::string reason_;
    std::vector<Splice> splices_;
    size_t laid_ = 0;   // how many of them the layout holds
    std::vector<PosTable> tables_;
    std::exception_ptr unreadable_;   // why a table or a reference cannot be read, which stops a save that moves bytes
    InUse used_;
    std::vector<std::pair<size_t, size_t>> emits_;   // the step and the table
    std::unordered_set<const Node*> touched_;
    std::unordered_map<const Node*, size_t> table_of_;
    std::unordered_map<uint64_t, uint64_t> resized_;   // the boxes of the fragments with another length: start and new length
    uint64_t taken_ = 0;     // where the room the last rewrite took ends
    bool rebuilt_ = false;
};

}  // namespace

void lay_out_mp4(WritePlan& plan, const ByteSource& src, std::vector<Mp4Rewrite> rewrites, Mp4Around around, const ConfigValues& config) {
    if (around.boxes.length == 0) around.boxes = {0, src.size()};
    Layout(plan, src, config, around.boxes).run(std::move(rewrites), std::move(around));
}

void check_new_mp4_boxes(const ByteSource& src, ByteRange boxes, const std::vector<Mp4Place>& places, std::vector<ByteRange> removed, const ConfigValues& config) {
    WritePlan none;
    Layout(none, src, config, boxes).check_new(places, std::move(removed));
}

bool mp4_movie_meta_awaits_mdta(const ByteSource& src, ByteRange boxes, const ConfigValues& config) {
    WritePlan none;
    return Layout(none, src, config, boxes).movie_meta_awaits();
}

std::string mp4_in_place_reason(const ByteSource& src, ByteRange boxes, const ConfigValues& config) {
    WritePlan none;
    return Layout(none, src, config, boxes).reason();
}

}  // namespace ag4
