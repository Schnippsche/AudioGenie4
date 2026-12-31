// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/verify_mp4.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "formats/tag_extents.hpp"
#include "session/analyze.hpp"
#include "write/plan_regions.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

[[noreturn]] void bug(const std::string& what) { throw Failure(AG4_INTERNAL, "MP4 plan verifier: " + what); }

constexpr uint32_t cc(const char (&s)[5]) noexcept {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v = v << 8 | static_cast<unsigned char>(s[i]);
    return v;
}

// Big-endian numbers of a source, read through one window: 64 KiB for the tables, 4 KiB for the headers of the boxes (which may lie far apart).
class Window {
public:
    Window(const ByteSource& src, uint64_t block) : src_(src), block_(block) {}
    uint64_t number(uint64_t at, unsigned width) {
        if (width == 0) return 0;
        if (at < begin_ || at + width > begin_ + data_.size()) {
            const uint64_t left = at < src_.size() ? src_.size() - at : 0;
            if (left < width) bug("a read behind the end of the file at " + std::to_string(at));
            data_.resize(static_cast<size_t>(std::min(left, block_)));
            read_exact(src_, at, data_);
            begin_ = at;
        }
        uint64_t v = 0;
        for (unsigned i = 0; i < width; ++i) v = v << 8 | static_cast<uint8_t>(data_[static_cast<size_t>(at - begin_) + i]);
        return v;
    }
    uint32_t u32(uint64_t at) { return static_cast<uint32_t>(number(at, 4)); }

private:
    const ByteSource& src_;
    uint64_t block_;
    uint64_t begin_ = 0;
    std::vector<std::byte> data_;
};

struct Span {
    uint64_t begin = 0, end = 0;   // end 0: none
    explicit operator bool() const { return end != 0; }
};

struct Table {
    uint32_t kind = 0;
    Span body;
    Span stsc, stsd, dref;   // what says in which file the data of an entry lie
    std::string path;
    std::optional<uint32_t> track;   // of a `stsd`: the ID in the `tkhd` of its `trak`, which may stand behind it
};

struct Boxes {
    std::vector<ByteRange> mdats;           // whole boxes
    std::vector<uint64_t> mdat_headers;
    std::vector<uint64_t> tracks;           // the track IDs, in file order
    std::vector<Table> tables;
    std::vector<Table> descriptions;        // one per `stsd`, with its `dref`
    std::vector<ByteRange> leftovers;       // the bytes that form no box, in order
    std::vector<ByteRange> rooms;           // the `free`, `skip` and `wide` boxes
    std::vector<uint64_t> in_user_data;     // where those of a `udta` begin: only there a tag can end in them
    bool fragments = false;                 // `moof`, `sidx` or `mfra`
    bool moof = false;
    uint64_t begin = 0, walked = 0;         // where the first box begins, and where the last one ends
    uint64_t end = 0;                       // behind the last box and what follows it that is no tag
};

struct Header {
    uint32_t type = 0;
    uint64_t header = 0, size = 0;
};

// The box at `at` inside [.., end), or nothing when it does not fit.
std::optional<Header> header_at(Window& w, uint64_t at, uint64_t end, bool top) {
    if (end - at < 8) return std::nullopt;
    Header h{w.u32(at + 4), 8, w.u32(at)};
    if (h.size == 1) {
        if (end - at < 16) return std::nullopt;
        h.header = 16;
        h.size = w.number(at + 8, 8);
    } else if (h.size == 0 && top) {
        h.size = end - at;
    }
    if (h.size < h.header || h.size > end - at) return std::nullopt;
    return h;
}

bool boxes_fill(Window& w, uint64_t at, uint64_t end) {
    while (at < end) {
        const std::optional<Header> h = header_at(w, at, end, false);
        if (!h) return false;
        at += h->size;
    }
    return true;
}

// Where the children of a `meta` begin: at its payload (QuickTime) or behind version and flags (ISO); nothing when neither form is certain.
std::optional<uint64_t> meta_children(Window& w, uint64_t begin, uint64_t end) {
    if (end - begin >= 8 && w.u32(begin + 4) == cc("hdlr")) return begin;
    if (end - begin >= 12 && w.u32(begin) == 0 && w.u32(begin + 8) == cc("hdlr")) return begin + 4;
    const bool plain = boxes_fill(w, begin, end);
    const bool iso = end - begin >= 4 && boxes_fill(w, begin + 4, end);
    if (plain == iso) return std::nullopt;
    return iso ? begin + 4 : begin;
}

class Walk {
public:
    Walk(Window& w, const Limits& limits, Boxes& out) : w_(w), limits_(limits), out_(out) {}

    // `in_scope`: inside a `moov` or a `meta` of the top level.  The end of the last box.
    uint64_t children(uint64_t at, uint64_t end, const std::string& path, uint32_t depth, bool in_scope) {
        const bool top = depth == 0;
        const size_t first_table = out_.tables.size(), first_description = out_.descriptions.size();
        Span stsc, stsd, dref, dinf_dref;   // the first of each
        bool dinf = false;
        while (at < end) {
            const std::optional<Header> h = header_at(w_, at, end, top);
            if (!h) break;
            const uint64_t body = at + h->header, stop = at + h->size;
            const std::string name = path.empty() ? std::string() : path + "/";
            switch (h->type) {
                case cc("mdat"):
                    if (top) {
                        out_.mdats.push_back({at, h->size});
                        out_.mdat_headers.push_back(h->header);
                    }
                    break;
                case cc("moof"): case cc("sidx"): case cc("mfra"):
                    if (top) out_.fragments = true;
                    if (top && h->type == cc("moof")) out_.moof = true;
                    break;
                case cc("moov"): enter(body, stop, name + "moov", depth, true); break;
                case cc("trak"): {
                    const size_t track = out_.tracks.size(), description = out_.descriptions.size();
                    enter(body, stop, name + "trak", depth, in_scope);
                    if (out_.tracks.size() > track)
                        for (size_t i = description; i < out_.descriptions.size(); ++i) out_.descriptions[i].track = static_cast<uint32_t>(out_.tracks[track]);
                    break;
                }
                case cc("free"): case cc("skip"): case cc("wide"): out_.rooms.push_back({at, h->size}); break;
                case cc("mdia"): enter(body, stop, name + "mdia", depth, in_scope); break;
                case cc("minf"): enter(body, stop, name + "minf", depth, in_scope); break;
                case cc("stbl"): enter(body, stop, name + "stbl", depth, in_scope); break;
                case cc("udta"): enter(body, stop, name + "udta", depth, in_scope); break;
                case cc("meco"): enter(body, stop, name + "meco", depth, true); break;
                case cc("dinf"):
                    last_dref_ = {};
                    enter(body, stop, name + "dinf", depth, in_scope);
                    if (!std::exchange(dinf, true)) dinf_dref = last_dref_;
                    break;
                case cc("meta"):
                    if (const std::optional<uint64_t> kids = meta_children(w_, body, stop)) enter(*kids, stop, name + "meta", depth, true);
                    break;
                case cc("dref"):
                    if (!dref) dref = {body, stop};
                    break;
                case cc("tkhd"):
                    if (stop - body >= 24) out_.tracks.push_back(w_.u32(body + (w_.number(body, 1) == 1 ? 20 : 12)));
                    break;
                case cc("stsc"):
                    if (!stsc) stsc = {body, stop};
                    break;
                case cc("stsd"):
                    if (!stsd) {
                        stsd = {body, stop};
                        out_.descriptions.push_back(Table{h->type, {body, stop}, {}, {}, {}, path, {}});
                    }
                    break;
                case cc("stco"): case cc("co64"): case cc("saio"): case cc("iloc"):
                    if (in_scope) out_.tables.push_back(Table{h->type, {body, stop}, {}, {}, {}, path, {}});
                    break;
                default: break;
            }
            at = stop;
        }
        if (!top && at < end) {
            out_.leftovers.push_back({at, end - at});
            if (path.ends_with("udta")) out_.in_user_data.push_back(at);
        }
        // stsc and stsd stand in the same stbl, dref in the dinf of the minf around that stbl; for an iloc in the dinf beside it
        const auto complete = [&](std::vector<Table>& tables, size_t first) {
            for (size_t i = first; i < tables.size(); ++i) {
                Table& t = tables[i];
                if (t.path == path && !t.stsc) t.stsc = stsc;
                if (t.path == path && !t.stsd) t.stsd = stsd;
                const size_t up = t.path.rfind('/');
                if (t.kind == cc("iloc") ? t.path == path : up != std::string::npos && t.path.compare(0, up, path) == 0) t.dref = dinf_dref;
            }
        };
        complete(out_.tables, first_table);
        complete(out_.descriptions, first_description);
        last_dref_ = dref;
        return at;
    }

private:
    void enter(uint64_t begin, uint64_t end, const std::string& path, uint32_t depth, bool in_scope) {
        if (depth < limits_.max_nesting_depth) (void)children(begin, end, path, depth + 1, in_scope);
    }
    Window& w_;
    const Limits& limits_;
    Boxes& out_;
    Span last_dref_;
};

Boxes boxes_of(const ByteSource& src, const Limits& limits) {
    Boxes out;
    Window w(src, 4096);
    Diagnostics ignored;
    const TagExtents front = find_leading_tags(src, limits, ignored);
    Walk walk(w, limits, out);
    const uint64_t end = walk.children(front.audio_start, src.size(), "", 0, false);
    const uint64_t tags = end == src.size() ? end : find_trailing_tags(src, end, limits, front.leading.size()).audio_end;
    out.leftovers.push_back({end, tags - end});
    out.end = tags;
    out.begin = front.audio_start;
    out.walked = end;
    return out;
}

// Where a byte of the original stands in the planned file.  Only what stands in front of `boxes_end` moves the boxes: no position names a tag behind them.
class PlanMap {
public:
    PlanMap(const WritePlan& plan, uint64_t boxes_end) {
        uint64_t at = 0;
        for (const Step& s : plan.steps) {
            if (s.kind == StepKind::Copy && s.source.length != 0) {
                if (s.source.offset != at && s.source.offset < boxes_end) moves_ = true;
                if (!runs_.empty() && runs_.back().source.end() == s.source.offset && runs_.back().at + runs_.back().source.length == at) runs_.back().source.length += s.source.length;
                else runs_.push_back({s.source, at});
            }
            at += new_length(s);
        }
    }
    bool moves() const noexcept { return moves_; }
    std::optional<uint64_t> of(uint64_t p, uint64_t length = 1) const {
        auto it = std::upper_bound(runs_.begin(), runs_.end(), p, [](uint64_t x, const Run& r) { return x < r.source.offset; });
        if (it == runs_.begin()) return std::nullopt;
        --it;
        if (p >= it->source.end() || length > it->source.end() - p) return std::nullopt;
        return it->at + (p - it->source.offset);
    }

private:
    struct Run {
        ByteRange source;
        uint64_t at;
    };
    std::vector<Run> runs_;
    bool moves_ = false;
};

// Whether the data of every entry of a dref lie in this file: flag 1, or an entry that names no other one.
std::vector<bool> selves(Window& w, Span dref) {
    std::vector<bool> out;
    if (!dref) return out;
    for (uint64_t p = dref.begin + 8; p < dref.end && dref.end - p >= 12;) {
        const uint32_t size = w.u32(p);
        bool names_a_file = size > 12 && dref.end - p > 12;
        if (names_a_file && (w.u32(p + 4) == cc("url ") || w.u32(p + 4) == cc("urn "))) names_a_file = w.number(p + 12, 1) != 0;
        out.push_back((w.u32(p + 8) & 1) != 0 || !names_a_file);
        if (size < 8) break;
        p += size;
    }
    return out;
}

// Whether an entry of a dref does not say where the data are: it names an `imda` box, and it is not known from where the positions count then, or its size is wrong.
bool names_unknown(Window& w, Span dref) {
    if (!dref) return false;
    for (uint64_t p = dref.begin + 8; p < dref.end && dref.end - p >= 12;) {
        const uint32_t size = w.u32(p), type = w.u32(p + 4);
        if (type == cc("imdt") || type == cc("snim") || size < 12 || size > dref.end - p) return true;
        p += size;
    }
    return false;
}

// Which entries of a table of a track point into another file.
class External {
public:
    External(Window& w, const Table& t, std::vector<bool> self) : w_(w), stsc_(t.stsc), self_(std::move(self)) {
        if (t.kind == cc("iloc") || !t.stsd || self_.empty()) return;
        for (uint64_t p = t.stsd.begin + 8; p < t.stsd.end && t.stsd.end - p >= 16;) {
            const uint32_t size = w.u32(p);
            const uint64_t ref = w.number(p + 14, 2);
            descriptions_.push_back(ref != 0 && ref <= self_.size() && !self_[static_cast<size_t>(ref - 1)]);
            if (size < 8) break;
            p += size;
        }
        any_ = std::find(descriptions_.begin(), descriptions_.end(), true) != descriptions_.end();
        all_ = any_ && std::find(descriptions_.begin(), descriptions_.end(), false) == descriptions_.end();
        if (stsc_ && stsc_.end - stsc_.begin >= 8) runs_ = std::min<uint64_t>(w.u32(stsc_.begin + 4), (stsc_.end - stsc_.begin - 8) / 12);
    }
    bool any() const noexcept { return any_; }
    bool all() const noexcept { return all_; }
    bool description(uint32_t n) const { return n != 0 && n <= descriptions_.size() && descriptions_[n - 1]; }
    void restart() noexcept { next_ = 0, description_ = 1; }
    // Asked for the chunks from 1 in ascending order.
    bool chunk(uint64_t n) {
        if (!any_) return false;
        while (next_ < runs_ && w_.u32(stsc_.begin + 8 + 12 * next_) <= n) {
            description_ = w_.u32(stsc_.begin + 8 + 12 * next_ + 8);
            ++next_;
        }
        return description_ != 0 && description_ <= descriptions_.size() && descriptions_[description_ - 1];
    }
    bool reference(uint64_t ref) const { return ref != 0 && !(ref <= self_.size() && self_[static_cast<size_t>(ref - 1)]); }

private:
    Window& w_;
    Span stsc_;
    std::vector<bool> self_, descriptions_;
    bool any_ = false, all_ = false;
    uint64_t runs_ = 0, next_ = 0;
    uint32_t description_ = 1;
};

// The positions of one table, one after the other.
class Entries {
public:
    Entries(Window& w, const Table& t) : w_(w), kind_(t.kind), at_(t.body.begin), end_(t.body.end) {
        if (end_ - at_ < 8) return;
        version_ = static_cast<unsigned>(w.number(at_, 1));
        const uint64_t flags = w.number(at_ + 1, 3);
        at_ += 4;
        if (kind_ == cc("iloc")) {
            const uint64_t widths = w.number(at_, 2);
            offset_ = widths >> 12 & 15, length_ = widths >> 8 & 15, base_ = widths >> 4 & 15, index_ = version_ != 0 ? widths & 15 : 0;
            at_ += 2;
            for (const uint64_t n : {offset_, length_, base_, index_})
                if (n != 0 && n != 4 && n != 8) return;
            if (version_ > 2 || !take(version_ < 2 ? 2 : 4, items_)) return;
            ok_ = true;
            return;
        }
        if (kind_ == cc("saio")) {
            if (version_ > 1) return;
            if (flags & 1) at_ += 8;
        }
        width_ = kind_ == cc("co64") || (kind_ == cc("saio") && version_ == 1) ? 8 : 4;
        ok_ = take(4, left_) && left_ <= (end_ - at_) / width_;
    }
    bool ok() const noexcept { return ok_; }
    uint64_t reference() const noexcept { return reference_; }

    bool next(uint64_t& value) {
        if (!ok_) return false;
        if (kind_ != cc("iloc")) {
            if (left_ == 0) return false;
            --left_;
            return take(static_cast<unsigned>(width_), value) || fail();
        }
        for (;;) {
            if (extents_ != 0) {
                --extents_;
                uint64_t ignored = 0, offset = 0;
                if (!take(static_cast<unsigned>(index_), ignored) || !take(static_cast<unsigned>(offset_), offset) || !take(static_cast<unsigned>(length_), ignored)) return fail();
                if (method_ != 0) continue;
                value = base_value_ + offset;
                return true;
            }
            if (items_ == 0) return false;
            --items_;
            uint64_t id = 0;
            method_ = 0;
            if (!take(version_ < 2 ? 2 : 4, id) || (version_ != 0 && !take(2, method_)) || !take(2, reference_) || !take(static_cast<unsigned>(base_), base_value_) || !take(2, extents_))
                return fail();
            method_ &= 15;
        }
    }

private:
    bool take(unsigned width, uint64_t& v) {
        if (at_ > end_ || end_ - at_ < width) return false;
        v = w_.number(at_, width);
        at_ += width;
        return true;
    }
    bool fail() {
        ok_ = false;
        return false;
    }
    Window& w_;
    uint32_t kind_;
    uint64_t at_, end_;
    unsigned version_ = 0;
    uint64_t width_ = 4, left_ = 0;
    uint64_t offset_ = 0, length_ = 0, base_ = 0, index_ = 0, items_ = 0, extents_ = 0, method_ = 0, reference_ = 0, base_value_ = 0;
    bool ok_ = false;
};

// Whether the bytes that form no box are the same ones after the save.  Damaged ones, which begin like a box (8 bytes or more), may be gone when the plan
// copies none of them and they stand in a `udta`: a tag that ends in a box of a wrong size was removed.  Those behind the last box may be fewer when the boxes end where they did: a new tag
// behind them can make them a part of the tags ("TAG+", the extended tag in front of an ID3v1 tag).
bool same_leftovers(const WritePlan& plan, const PlanMap& map, const Boxes& before, Boxes after) {
    const ByteRange& old_last = before.leftovers.back();   // boxes_of puts the bytes behind the last box there, an empty range where there are none
    ByteRange& new_last = after.leftovers.back();
    if (new_last.length < old_last.length && map.of(old_last.offset) == new_last.offset) new_last.length = old_last.length;
    const auto same_length = [](const ByteRange& a, const ByteRange& b) { return a.length == b.length; };
    if (std::equal(before.leftovers.begin(), before.leftovers.end(), after.leftovers.begin(), after.leftovers.end(), same_length)) return true;
    std::vector<ByteRange> kept;
    for (const ByteRange& r : before.leftovers) {
        const bool copied = std::any_of(plan.steps.begin(), plan.steps.end(), [&](const Step& s) { return s.kind == StepKind::Copy && s.source.offset < r.end() && r.offset < s.source.end(); });
        const bool of_tag = std::find(before.in_user_data.begin(), before.in_user_data.end(), r.offset) != before.in_user_data.end();
        if (copied || !of_tag || r.length < 8) kept.push_back(r);
    }
    return std::equal(kept.begin(), kept.end(), after.leftovers.begin(), after.leftovers.end(), same_length);
}

// ---- the positions in the fragments (plan 2026-12-26-mp4-write-8c.md, S39 to S45), read apart from the planner.  What is compared are the targets.

struct FragmentRun {
    uint64_t box = 0, first = 0, length = 0;
    bool external = false;
    uint32_t offset = 0;     // of a `trun`: its data_offset as it is stored; 0 when it has none
};
struct FragmentIndexEntry {
    uint64_t time = 0, moof = 0, numbers = 0;
};
struct FragmentIndex {      // a `tfra`
    std::vector<FragmentIndexEntry> entries;
};
struct SegmentIndex {       // a `sidx`
    ByteRange box;
    uint64_t first_offset = 0;
    std::vector<uint32_t> references;
};
struct Fragments {
    struct Whole {          // a `moof` or a `sidx`: what is not one of its position fields has to stay
        ByteRange box;
        std::vector<ByteRange> fields;
    };
    std::vector<uint64_t> starts;            // the boxes of the top level
    std::vector<uint64_t> moofs;
    std::vector<FragmentRun> runs, aux;      // aux: an entry of a `saio`, a position without a length
    std::vector<FragmentRun> idle;           // the explicit base of a `traf` without samples; box: its `moof`
    std::vector<Whole> whole;
    std::vector<ByteRange> mfras;
    std::vector<FragmentIndex> tfras;
    std::vector<std::pair<uint64_t, uint64_t>> mfros;   // what it says, and the size of the `mfra`
    std::vector<SegmentIndex> sidxs;
    bool ssix = false;
    bool data_unknown = false;               // a `moof` cannot be read: its samples may lie anywhere
    std::string bad;                         // the first box that cannot be read
};

class FragmentReader {
public:
    FragmentReader(const ByteSource& src, Window& w, const Boxes& boxes) : w_(w), side_(src, 4096), boxes_(boxes) {
        for (const Table& t : boxes.descriptions) {
            External e(side_, t, selves(side_, t.dref));
            if (t.track && t.path == "moov/trak/mdia/minf/stbl" && e.any()) external_.emplace(*t.track, std::move(e));
        }
    }

    Fragments read(uint64_t begin) {
        each(begin, boxes_.walked, true, [&](uint32_t type, uint64_t start, uint64_t body, uint64_t stop) {
            out_.starts.push_back(start);
            if (type == cc("moov") && !std::exchange(movie_, true)) defaults(body, stop);
        });
        each(begin, boxes_.walked, true, [&](uint32_t type, uint64_t start, uint64_t body, uint64_t stop) {
            if (type == cc("moof")) moof(start, body, stop);
            else if (type == cc("mfra")) mfra(start, body, stop);
            else if (type == cc("sidx")) sidx(start, body, stop);
            else if (type == cc("ssix")) out_.ssix = true;
        });
        return std::move(out_);
    }

private:
    template <typename F>
    bool each(uint64_t at, uint64_t end, bool top, const F& f) {
        while (at < end) {
            const std::optional<Header> h = header_at(w_, at, end, top);
            if (!h) return end - at < 8 && w_.number(at, static_cast<unsigned>(end - at)) == 0;   // the zeros that may end a list
            const uint64_t size = h->size;
            f(h->type, at, at + h->header, at + size);
            at += size;
        }
        return true;
    }
    void lost(const char* what, uint64_t at) {
        out_.data_unknown = true;
        bad(what, at);
    }
    void bad(const char* what, uint64_t at) {
        if (out_.bad.empty()) out_.bad = std::string(what) + " at " + std::to_string(at);
    }

    // It is not known from where the positions of an `iloc` in a fragment count.
    void meta(uint64_t at, uint64_t body, uint64_t stop) {
        const std::optional<uint64_t> kids = meta_children(w_, body, stop);
        bool found = !kids;
        if (kids) each(*kids, stop, false, [&](uint32_t type, uint64_t, uint64_t, uint64_t) { found = found || type == cc("iloc"); });
        if (found) lost("the 'meta' of a fragment", at);
    }

    void defaults(uint64_t body, uint64_t stop) {
        bool one = false;
        each(body, stop, false, [&](uint32_t type, uint64_t, uint64_t b, uint64_t e) {
            if (type != cc("mvex") || std::exchange(one, true)) return;
            each(b, e, false, [&](uint32_t t, uint64_t, uint64_t p, uint64_t q) {
                if (t == cc("trex") && q - p >= 24) defaults_.emplace(w_.u32(p + 4), std::pair{w_.u32(p + 8), w_.u32(p + 16)});
            });
        });
    }

    void moof(uint64_t start, uint64_t body, uint64_t stop) {
        out_.moofs.push_back(start);
        Fragments::Whole whole{{start, stop - start}, {}};
        uint64_t previous = start;
        const bool sound = each(body, stop, false, [&](uint32_t type, uint64_t at, uint64_t b, uint64_t e) {
            if (type == cc("meta")) meta(at, b, e);
            if (type == cc("traf")) traf(start, b, e, previous, whole);
        });
        if (!sound) lost("a 'moof'", start);
        out_.whole.push_back(std::move(whole));
    }

    void traf(uint64_t moof, uint64_t body, uint64_t stop, uint64_t& previous, Fragments::Whole& whole) {
        bool found = false, positions = false;
        uint32_t track = 0, description = 1, flags = 0;
        uint64_t base = 0;
        std::optional<uint64_t> size;
        const bool sound = each(body, stop, false, [&](uint32_t type, uint64_t at, uint64_t b, uint64_t e) {
            positions = positions || type == cc("trun") || type == cc("saio");
            if (type == cc("meta")) meta(at, b, e);
            if (type != cc("tfhd") || found) return;
            const uint64_t have = e - b;
            if (have < 8 || w_.number(b, 1) != 0) return;
            flags = w_.u32(b) & 0xFFFFFF;
            uint64_t need = 8;
            for (const uint32_t bit : {0x1U, 0x2U, 0x8U, 0x10U, 0x20U})
                if (flags & bit) need += bit == 1 ? 8 : 4;
            if (have < need) return;
            found = true;
            track = w_.u32(b + 4);
            if (const auto d = defaults_.find(track); d != defaults_.end()) description = d->second.first, size = d->second.second;
            uint64_t p = b + 8;
            base = flags & 0x20000 ? moof : previous;
            if (flags & 0x1) {
                base = w_.number(p, 8);
                whole.fields.push_back({p, 8});
                p += 8;
            }
            if (flags & 0x2) description = w_.u32(p), p += 4;
            if (flags & 0x8) p += 4;
            if (flags & 0x10) size = w_.u32(p);
        });
        if (!sound) lost("a 'traf'", body);
        if (!found) {
            if (positions) lost("a 'tfhd'", body);
            return;
        }
        const auto e = external_.find(track);
        const bool elsewhere = e != external_.end() && e->second.description(description);
        uint64_t end = base;
        bool any = false, samples = false;
        each(body, stop, false, [&](uint32_t type, uint64_t at, uint64_t b, uint64_t q) {
            if (type != cc("trun")) return;
            const std::optional<uint64_t> length = trun(b, q, size, base, end, whole);
            if (!length) return lost("a 'trun'", at);
            any = true;
            samples = samples || *length != 0;
            out_.runs.push_back({at, end, *length, elsewhere, (w_.u32(b) & 0x1) != 0 ? w_.u32(b + 8) : 0});
            end += *length;
        });
        if (any) previous = end;
        if ((flags & 0x1) != 0 && !samples) out_.idle.push_back({moof, base, 0, elsewhere});
        each(body, stop, false, [&](uint32_t type, uint64_t at, uint64_t b, uint64_t q) {
            if (type != cc("saio")) return;
            const uint64_t have = q - b;
            const uint64_t version = have >= 8 ? w_.number(b, 1) : 2, count_at = have >= 8 && (w_.u32(b) & 1) != 0 ? 12 : 4;
            if (version > 1 || have < count_at + 4) return lost("a 'saio'", at);
            const uint64_t count = w_.u32(b + count_at), width = version == 1 ? 8 : 4, first = b + count_at + 4;
            if (count > (q - first) / width) return lost("a 'saio'", at);
            if (count != 0) whole.fields.push_back({first, count * width});
            for (uint64_t i = 0; i < count; ++i) out_.aux.push_back({at, base + w_.number(first + i * width, static_cast<unsigned>(width)), 0, elsewhere});
        });
    }

    // The bytes of the samples; `at` becomes the place of the first one.  A run that cannot be read leaves it, as the planner does: a run behind it without a distance counts from there.
    std::optional<uint64_t> trun(uint64_t b, uint64_t e, const std::optional<uint64_t>& size, uint64_t base, uint64_t& at, Fragments::Whole& whole) {
        if (e - b < 8 || w_.number(b, 1) > 1) return std::nullopt;
        const uint32_t flags = w_.u32(b) & 0xFFFFFF;
        const uint64_t count = w_.u32(b + 4);
        uint64_t p = b + 8, entry = 0, before = 0;
        const uint64_t head = (flags & 0x1 ? 4U : 0U) + (flags & 0x4 ? 4U : 0U);
        if (e - p < head) return std::nullopt;
        uint64_t first = at;
        if (flags & 0x1) {
            first = base + static_cast<uint64_t>(int64_t{static_cast<int32_t>(w_.u32(p))});
            whole.fields.push_back({p, 4});
        }
        p += head;
        for (const uint32_t bit : {0x100U, 0x200U, 0x400U, 0x800U})
            if (flags & bit) entry += 4;
        if (flags & 0x100) before = 4;
        if (entry != 0 && count > (e - p) / entry) return std::nullopt;
        if (!(flags & 0x200) && count != 0 && !size) return std::nullopt;
        at = first;
        if (!(flags & 0x200)) return count * size.value_or(0);
        uint64_t sum = 0;
        for (uint64_t i = 0; i < count; ++i) sum += w_.u32(p + i * entry + before);
        return sum;
    }

    void mfra(uint64_t start, uint64_t body, uint64_t stop) {
        out_.mfras.push_back({start, stop - start});
        const bool sound = each(body, stop, false, [&](uint32_t type, uint64_t at, uint64_t b, uint64_t e) {
            if (type == cc("mfro") && e - b >= 8) out_.mfros.push_back({w_.u32(b + 4), stop - start});
            if (type != cc("tfra")) return;
            if (e - b < 16 || w_.number(b, 1) > 1) return bad("a 'tfra'", at);
            const unsigned width = w_.number(b, 1) == 1 ? 8 : 4;
            const uint32_t sizes = w_.u32(b + 8);
            const unsigned numbers = (sizes >> 4 & 3) + (sizes >> 2 & 3) + (sizes & 3) + 3;
            const uint64_t count = w_.u32(b + 12), entry = 2 * width + numbers;
            if (count > (e - b - 16) / entry) return bad("a 'tfra'", at);
            FragmentIndex index;
            for (uint64_t i = 0, p = b + 16; i < count; ++i, p += entry) {
                uint64_t sum = 0;   // up to 12 bytes: a sum in which every byte has its own weight
                for (unsigned k = 0; k < numbers; ++k) sum = sum * 257 + w_.number(p + uint64_t{2} * width + k, 1) + 1;
                index.entries.push_back({w_.number(p, width), w_.number(p + width, width), sum});
            }
            out_.tfras.push_back(std::move(index));
        });
        if (!sound) bad("an 'mfra'", start);
    }

    void sidx(uint64_t start, uint64_t body, uint64_t stop) {
        const uint64_t have = stop - body;
        const uint64_t version = have >= 24 ? w_.number(body, 1) : 2;
        const unsigned width = version == 1 ? 8 : 4;
        const uint64_t first_at = body + 12 + width, references_at = first_at + width + 4;
        if (version > 1 || references_at > stop) return bad("a 'sidx'", start);
        SegmentIndex s{{start, stop - start}, w_.number(first_at, width), {}};
        const uint64_t count = w_.number(references_at - 2, 2);
        if (count > (stop - references_at) / 12) return bad("a 'sidx'", start);
        Fragments::Whole whole{s.box, {{first_at, width}}};
        for (uint64_t i = 0; i < count; ++i) {
            s.references.push_back(w_.u32(references_at + 12 * i));
            whole.fields.push_back({references_at + 12 * i, 4});
        }
        out_.sidxs.push_back(std::move(s));
        out_.whole.push_back(std::move(whole));
    }

    Window& w_;
    Window side_;
    const Boxes& boxes_;
    Fragments out_;
    bool movie_ = false;
    std::unordered_map<uint32_t, External> external_;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> defaults_;   // of `trex`: the sample description and the size
};

// The same bytes but for the fields.
bool same_but_fields(Window& a, Window& b, const Fragments::Whole& x, const Fragments::Whole& y) {
    if (x.box.length != y.box.length || x.fields.size() != y.fields.size()) return false;
    std::vector<ByteRange> fields = x.fields;
    std::sort(fields.begin(), fields.end(), [](const ByteRange& p, const ByteRange& q) { return p.offset < q.offset; });
    size_t next = 0;
    for (uint64_t at = 0; at < x.box.length; ++at) {
        while (next < fields.size() && fields[next].end() <= x.box.offset + at) ++next;
        if (next < fields.size() && fields[next].offset <= x.box.offset + at) continue;
        if (a.number(x.box.offset + at, 1) != b.number(y.box.offset + at, 1)) return false;
    }
    return true;
}

// Where the point in front of a byte lies in the planned file; inside bytes that something of another length replaces, the end of what is kept in front of them.
// `old_end` and `new_end`: the ends of the last boxes; what follows them keeps its distance.
class Points {
public:
    Points(const WritePlan& plan, uint64_t old_end, uint64_t new_end) : old_end_(old_end), new_end_(new_end) {
        uint64_t at = 0, reached = 0, kept = 0;
        for (const Step& s : plan.steps) {
            reached = std::max(reached, s.source.end());
            const bool same = s.source.length != 0 && new_length(s) == s.source.length;
            steps_.push_back({reached, s.source.offset, at, kept, same});
            at += new_length(s);
            if (same) kept = at;
        }
    }
    uint64_t of(uint64_t p) const {
        if (p >= old_end_) return new_end_ + (p - old_end_);
        const auto it = std::partition_point(steps_.begin(), steps_.end(), [&](const One& s) { return s.reached <= p; });
        if (it == steps_.end()) return p;
        return it->same || p == it->begin ? it->at + (p - it->begin) : it->kept;
    }

private:
    struct One {
        uint64_t reached, begin, at, kept;   // the furthest end of the original up to here; the new end of what is kept in front of the step
        bool same;
    };
    std::vector<One> steps_;
    uint64_t old_end_, new_end_;
};

void verify_fragments(const WritePlan& plan, const PlanMap& map, const Fragments& a, const Fragments& b, Window& old_window, Window& new_window, uint64_t old_end, uint64_t new_end,
                      uint64_t old_size, uint64_t declared_end, uint64_t tags_at) {
    const bool moves = map.moves();
    const Points points_of(plan, old_end, new_end);
    if (moves && !a.bad.empty()) bug("the plan moves bytes, but " + a.bad + " cannot be read");
    if (a.bad.empty() != b.bad.empty()) bug("the fragments can be read in one of the two files only");
    if (a.moofs.size() != b.moofs.size() || a.runs.size() != b.runs.size() || a.aux.size() != b.aux.size() || a.tfras.size() != b.tfras.size() || a.sidxs.size() != b.sidxs.size() ||
        a.whole.size() != b.whole.size() || a.mfras.size() != b.mfras.size() || a.mfros.size() != b.mfros.size() || a.idle.size() != b.idle.size())
        bug("the fragments or their indexes differ in number");
    for (size_t i = 0; i < a.whole.size(); ++i)
        if (!same_but_fields(old_window, new_window, a.whole[i], b.whole[i])) bug("the box of a fragment at " + std::to_string(a.whole[i].box.offset) + " differs in more than its positions");
    for (size_t i = 0; i < a.moofs.size(); ++i)
        if (map.of(a.moofs[i], 8) != b.moofs[i]) bug("the 'moof' at " + std::to_string(a.moofs[i]) + " is not found where the plan puts it");
    const auto target = [&](const char* what, const FragmentRun& x, const FragmentRun& y, uint64_t length) {
        const std::string name = std::string(what) + " at " + std::to_string(x.box);
        if (x.length != y.length) bug(name + ": the length of the samples differs");
        if (x.external != y.external) bug(name + ": the samples lie in this file in one of the two files only");
        std::optional<uint64_t> want = x.first;
        if (!x.external && x.first < old_size) want = map.of(x.first, std::min(length, old_size - x.first));   // of a run that broke off with the file, what there is
        else if (!x.external && moves && x.first >= old_end) want = new_end + (x.first - old_end);            // bytes that never came keep their distance to the last whole box
        if (!want) bug(name + " points at " + std::to_string(x.first) + ", which the plan does not copy whole");
        if (*want != y.first) bug(name + " points at " + std::to_string(y.first) + ", its target stands at " + std::to_string(*want));
    };
    for (size_t i = 0; i < a.runs.size(); ++i) {
        const FragmentRun &x = a.runs[i], &y = b.runs[i];
        if (x.length != 0 || y.length != 0) {
            target("the 'trun'", x, y, x.length);
            continue;
        }
        // without a byte it names nothing: its distance stays, or gets 0 where it would lead in front of the file
        if (y.offset != x.offset && y.offset != 0) bug("the 'trun' at " + std::to_string(x.box) + " without data gets another distance");
        if (y.first > INT64_MAX && x.first <= INT64_MAX) bug("the 'trun' at " + std::to_string(x.box) + " without data points in front of the file");
    }
    for (size_t i = 0; i < a.aux.size(); ++i) target("the 'saio'", a.aux[i], b.aux[i], 1);
    for (size_t i = 0; i < a.idle.size(); ++i) {
        const FragmentRun& x = a.idle[i];
        uint64_t want = x.external || (x.first >= tags_at && x.first < old_size) ? x.first : map.of(x.first).value_or(x.first);   // no position names a tag behind the boxes
        if (!x.external && x.first >= old_size && x.first < declared_end) want = new_end + (x.first - old_end);   // in the part of the last box that never came
        if (b.idle[i].first != want) bug("the base of a 'traf' without samples in the 'moof' at " + std::to_string(x.box) + " is " + std::to_string(b.idle[i].first) + ", not " + std::to_string(want));
    }
    for (size_t i = 0; i < a.tfras.size(); ++i) {
        const std::vector<FragmentIndexEntry>&x = a.tfras[i].entries, &y = b.tfras[i].entries;
        const std::string name = "the 'tfra' " + std::to_string(i);
        if (x.size() != y.size()) bug(name + ": the numbers of entries differ");
        for (size_t k = 0; k < x.size(); ++k) {
            if (x[k].time != y[k].time || x[k].numbers != y[k].numbers) bug(name + ": entry " + std::to_string(k + 1) + " differs in more than its position");
            const uint64_t want = std::binary_search(a.moofs.begin(), a.moofs.end(), x[k].moof) ? map.of(x[k].moof).value_or(0) : x[k].moof;
            if (y[k].moof != want) bug(name + ": entry " + std::to_string(k + 1) + " is " + std::to_string(y[k].moof) + ", its 'moof' stands at " + std::to_string(want));
        }
    }
    for (size_t i = 0; i < a.mfros.size(); ++i) {
        const uint64_t want = a.mfros[i].first == a.mfros[i].second ? b.mfros[i].second : a.mfros[i].first;
        if (b.mfros[i].first != want) bug("the 'mfro' says " + std::to_string(b.mfros[i].first) + ", the size is " + std::to_string(want));
    }
    for (size_t i = 0; i < a.sidxs.size(); ++i) {
        const SegmentIndex &x = a.sidxs[i], &y = b.sidxs[i];
        const std::string name = "the 'sidx' at " + std::to_string(x.box.offset);
        const uint64_t first = x.box.end() + x.first_offset;
        const bool unchanged = y.first_offset == x.first_offset && y.references == x.references;
        if (first < x.box.end() || (first != old_end && !std::binary_search(a.starts.begin(), a.starts.end(), first))) {   // it was wrong before
            if (!unchanged) bug(name + ": an index that points at no box changes");
            continue;
        }
        if (unchanged && !moves && old_end == new_end) continue;   // a save in place
        std::vector<uint64_t> points;
        uint64_t p = first;
        for (size_t k = 0; k <= x.references.size(); ++k) {
            points.push_back(points_of.of(p));
            if (k < x.references.size()) p += x.references[k] & 0x7FFFFFFF;
        }
        p = y.box.end() + y.first_offset;
        for (size_t k = 0; k <= y.references.size(); ++k) {
            if (p != points[k]) bug(name + ": reference " + std::to_string(k + 1) + " begins at " + std::to_string(p) + ", its target stands at " + std::to_string(points[k]));
            if (k == y.references.size()) break;
            if ((x.references[k] ^ y.references[k]) >> 31 != 0) bug(name + ": the type of reference " + std::to_string(k + 1) + " differs");
            if (a.ssix && x.references[k] != y.references[k]) bug(name + ": the size of a reference changes in a file with an 'ssix'");
            p += y.references[k] & 0x7FFFFFFF;
        }
    }
}

uint32_t family(uint32_t kind) { return kind == cc("co64") ? cc("stco") : kind; }

std::string kind_name(uint32_t kind) {
    std::string s;
    for (int i = 3; i >= 0; --i) s += static_cast<char>(kind >> (8 * i) & 0xFF);
    return s;
}

}  // namespace

void verify_mp4_positions(const WritePlan& plan, const ByteSource& src, const Limits& limits) {
    WritePlan storage;
    const WritePlan& patched = with_patches_applied(plan, storage);
    const std::unique_ptr<ByteSource> planned = planned_file(patched, src);
    constexpr uint64_t kWindow = uint64_t{64} * 1024;
    Window old_window(src, kWindow), old_side(src, kWindow), new_window(*planned, kWindow);
    const Boxes before = boxes_of(src, limits);
    const Boxes after = boxes_of(*planned, limits);
    const PlanMap map(patched, before.end);

    // the boxes: `leftovers` holds what is no box, the empty ones dropped except at the top level
    if (!same_leftovers(patched, map, before, after)) bug("the boxes do not fill their parents or the file as before");
    if (before.fragments != after.fragments) bug("one of the two files alone has fragments");
    bool data_unknown = false;
    if (before.fragments) {
        const Fragments a = FragmentReader(src, old_window, before).read(before.begin), b = FragmentReader(*planned, new_window, after).read(after.begin);
        uint64_t declared_end = src.size();   // of a last box that broke off with the file
        if (const uint64_t at = before.walked; before.end - at >= 8) {
            const uint64_t size = old_window.u32(at) != 1 ? old_window.u32(at) : before.end - at >= 16 ? old_window.number(at + 8, 8) : 0;
            if (size <= UINT64_MAX - at) declared_end = std::max(declared_end, at + size);
        }
        verify_fragments(patched, map, a, b, old_window, new_window, before.walked, after.walked, src.size(), declared_end, before.end);
        data_unknown = a.data_unknown;
    }
    if (before.mdats.size() != after.mdats.size()) bug("the original has " + std::to_string(before.mdats.size()) + " 'mdat' boxes, the planned file " + std::to_string(after.mdats.size()));
    for (size_t i = 0; i < before.mdats.size(); ++i) {
        const ByteRange& m = before.mdats[i];
        const std::optional<uint64_t> to = map.of(m.offset, m.length);
        if (!to) bug("the 'mdat' at " + std::to_string(m.offset) + " is not copied whole");
        if (after.mdats[i].offset != *to || after.mdats[i].length != m.length) bug("the 'mdat' at " + std::to_string(m.offset) + " is not found where the plan puts it");
    }
    if (before.tracks != after.tracks) bug("the tracks or their order differ");
    if (before.tables.size() != after.tables.size())
        bug("the original has " + std::to_string(before.tables.size()) + " tables of positions, the planned file " + std::to_string(after.tables.size()));

    for (const std::vector<Table>* tables : {&before.tables, &before.descriptions}) {
        uint64_t seen = 0;   // tables of one track stand together and share their dref
        for (const Table& t : *tables) {
            if (tables == &before.descriptions && (!before.moof || t.path != "moov/trak/mdia/minf/stbl")) continue;   // they matter for the runs of the fragments alone
            if (t.dref.begin == seen) continue;
            seen = t.dref.begin;
            if (!names_unknown(old_side, t.dref)) continue;
            if (map.moves()) bug(t.path + ": the plan moves bytes, but it is not known where the data lie");
            data_unknown = true;
        }
    }

    // what the tables of one track share is read once
    std::optional<External> external;
    std::vector<bool> self;
    const Table* shared = nullptr;
    const auto same = [](const Span& x, const Span& y) { return x.begin == y.begin && x.end == y.end; };
    for (size_t i = 0; i < before.tables.size(); ++i) {
        const Table& a = before.tables[i];
        const Table& b = after.tables[i];
        const std::string name = a.path + "/" + kind_name(a.kind) + " (table " + std::to_string(i) + ")";
        if (a.path != b.path || family(a.kind) != family(b.kind)) bug(name + ": the order of the tables differs");
        Entries x(old_window, a), y(new_window, b);
        if (!x.ok() && map.moves()) bug(name + ": the plan moves bytes, but the table cannot be read");
        if (x.ok() != y.ok()) bug(name + ": the table can be read in one of the two files only");
        if (shared == nullptr || !same(shared->dref, a.dref)) self = selves(old_side, a.dref);
        if (shared == nullptr || !same(shared->dref, a.dref) || !same(shared->stsd, a.stsd) || !same(shared->stsc, a.stsc) || (shared->kind == cc("iloc")) != (a.kind == cc("iloc")))
            external.emplace(old_side, a, self);
        external->restart();
        shared = &a;
        uint64_t p = 0, q = 0;
        for (uint64_t n = 1;; ++n) {
            const bool more = x.next(p);
            if (more != y.next(q)) bug(name + ": the numbers of entries differ");
            if (!more) break;
            const bool elsewhere = a.kind == cc("iloc") ? external->reference(x.reference()) : a.kind == cc("saio") ? external->all() : external->chunk(n);
            std::optional<uint64_t> want = p;
            if (!elsewhere && (map.moves() || p < src.size())) want = map.of(p);
            if (!want) bug(name + ": entry " + std::to_string(n) + " points at " + std::to_string(p) + ", which the plan does not copy");
            if (*want != q) bug(name + ": entry " + std::to_string(n) + " is " + std::to_string(q) + ", its target stands at " + std::to_string(*want));
        }
        if (!x.ok() && map.moves()) bug(name + ": the plan moves bytes, but the table cannot be read");
        data_unknown = data_unknown || !x.ok();
    }
    if (data_unknown)   // the data that something unreadable names may lie in any of these boxes
        for (const ByteRange& r : before.rooms)
            if (map.of(r.offset, r.length) != r.offset) bug("the box at " + std::to_string(r.offset) + " may hold data that something unreadable names, and the plan writes into it");
}

AudioRanges ranges_to_protect(const ByteSource& src, const FileModel& model, const Limits& limits) {
    AudioRanges r = compute_exact_audio_ranges(src, model, limits);
    if (model.format.container != Container::Mp4 || !r.ranges.empty()) return r;
    const Boxes boxes = boxes_of(src, limits);
    for (size_t i = 0; i < boxes.mdats.size(); ++i)
        if (boxes.mdats[i].length > boxes.mdat_headers[i]) r.ranges.push_back({boxes.mdats[i].offset + boxes.mdat_headers[i], boxes.mdats[i].length - boxes.mdat_headers[i]});
    r.exact = true;
    r.in_sample_order = false;
    return r;
}

}  // namespace ag4
