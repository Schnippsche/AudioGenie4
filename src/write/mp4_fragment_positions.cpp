// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/mp4_fragment_positions.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "formats/mp4_fragments.hpp"

#include <algorithm>
#include <utility>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

constexpr uint32_t kMoof = mp4_type("moof"), kTraf = mp4_type("traf"), kTfhd = mp4_type("tfhd"), kTrun = mp4_type("trun"), kSaio = mp4_type("saio"), kIloc = mp4_type("iloc"),
                   kMfra = mp4_type("mfra"), kTfra = mp4_type("tfra"), kMfro = mp4_type("mfro"), kSidx = mp4_type("sidx"), kSsix = mp4_type("ssix"),
                   kMoov = mp4_type("moov"), kMvex = mp4_type("mvex");
constexpr uint64_t kMax32 = 0xFFFFFFFF;
constexpr uint32_t kSizeBits = 0x7FFFFFFF;
constexpr size_t kReadAtOnce = 65536;

[[noreturn]] void refuse(const std::string& what) { throw Failure(AG4_UNSUPPORTED, what); }

uint64_t get(const Bytes& b, uint64_t at, unsigned width) {
    uint64_t v = 0;
    for (unsigned i = 0; i < width; ++i) v = v << 8 | static_cast<uint8_t>(b[static_cast<size_t>(at) + i]);
    return v;
}
void put_at(Bytes& b, uint64_t at, uint64_t v, unsigned width) {
    for (unsigned i = 0; i < width; ++i) b[static_cast<size_t>(at) + i] = static_cast<std::byte>(v >> (8 * (width - 1 - i)) & 0xFF);
}
Bytes number(uint64_t v, unsigned width) {
    Bytes b(width);
    put_at(b, 0, v, width);
    return b;
}
bool fits_field(uint64_t v, unsigned width) { return width >= 8 || v >> (8 * width) == 0; }
std::string at_text(uint64_t at) { return " (at " + std::to_string(at) + ")"; }

bool sound(const Mp4Box& b) { return b.problem == Mp4Problem::None || b.problem == Mp4Problem::TrailingZeros; }
const Mp4Box* damaged_in(const Mp4Box& b) {
    if (!sound(b)) return &b;
    for (const Mp4Box& k : b.children)
        if (const Mp4Box* d = damaged_in(k)) return d;
    return nullptr;
}
bool holds(const Mp4Box& b, uint32_t type) {
    return std::any_of(b.children.begin(), b.children.end(), [&](const Mp4Box& k) { return k.type == type || holds(k, type); });
}

}  // namespace

Mp4FragmentPositions::Mp4FragmentPositions(const ByteSource& src, const std::vector<Mp4Box>& top, const Mp4ExternalDescriptions& external, Budget& budget)
    : src_(src), top_(top), budget_(budget) {
    for (const Mp4Box& b : top_) {
        starts_.push_back(b.range.offset);
        any_ = any_ || b.type == kMoof || b.type == kSidx || b.type == kMfra;
    }
    if (!any_) return;
    if (sound(top_.back())) starts_.push_back(top_.back().range.end());   // a box that broke off stands there itself
    if (const Mp4Box& last = top_.back(); last.problem == Mp4Problem::PastFile && last.declared <= UINT64_MAX - last.range.offset)
        if (const uint64_t end = last.range.offset + last.declared; end > src_.size()) broken_ = {src_.size(), end - src_.size()};
    if (const Mp4Box* moov = find_box(top_, kMoov))
        if (const Mp4Box* mvex = find_box(moov->children, kMvex)) {
            Mp4Issues ignored;
            for (const Mp4Trex& t : read_mvex(src_, *mvex, "moov/mvex", ignored).trex) {
                default_size_.emplace(t.track_id, t.default_sample_size);
                default_description_.emplace(t.track_id, t.default_sample_description_index);
            }
        }
    for (const Mp4Box& b : top_) {
        if (b.type != kMoof && b.type != kSidx && b.type != kMfra && b.type != kSsix) continue;
        if (b.problem == Mp4Problem::PastFile) continue;   // a recording that broke off in this box: no reader takes it, and what it names was never written
        if (const Mp4Box* bad = damaged_in(b)) {
            cannot(mp4_type_name(b.type) + ": the box is damaged" + at_text(bad->range.offset) + ", so not every position in it can be found and corrected");
            data_unknown_ = data_unknown_ || b.type == kMoof;
            if (b.type != kMoof) continue;   // of a `moof` the data that can be found are protected all the same
        }
        if (b.type == kMoof) read_moof(b, external);
        if (b.type == kSidx) read_sidx(b);
        if (b.type == kMfra) read_mfra(b);
        has_ssix_ = has_ssix_ || b.type == kSsix;
    }
}

Bytes Mp4FragmentPositions::load(ByteRange r) const {
    Bytes b(static_cast<size_t>(r.length));
    read_exact(src_, r.offset, b);
    return b;
}

// The bytes of the samples of a run.
uint64_t Mp4FragmentPositions::run_length(const ByteRange& entries, uint32_t flags, uint32_t count, uint32_t entry_size, std::optional<uint32_t> size) {
    if ((flags & kTrunSampleSize) == 0) return uint64_t{count} * size.value_or(0);
    const uint64_t field = (flags & kTrunSampleDuration) != 0 ? 4 : 0, block = kReadAtOnce / entry_size;
    budget_.scan_bytes.add(entries.length);
    uint64_t sum = 0;
    for (uint64_t i = 0; i < count; i += block) {
        const uint64_t n = std::min<uint64_t>(block, count - i);
        const Bytes b = load({entries.offset + i * entry_size, n * entry_size});
        for (uint64_t k = 0; k < n; ++k) sum += get(b, k * entry_size + field, 4);
    }
    return sum;   // at most 2^32 samples of 2^32 bytes
}

void Mp4FragmentPositions::read_moof(const Mp4Box& moof, const Mp4ExternalDescriptions& external) {
    moofs_.push_back(moof.range.offset);
    budget_.memory.add(sizeof(uint64_t));
    if (holds(moof, kIloc)) cannot_find_data("moof/meta/iloc" + at_text(moof.range.offset) + ": it is not known from where the positions of a 'meta' in a fragment count");
    Mp4Issues ignored;
    uint64_t previous_end = moof.range.offset;
    bool first = true;
    for (const Mp4Box& box : moof.children) {
        if (box.type != kTraf || !sound(box)) continue;
        ignored.clear();
        const Mp4Box* tfhd = find_box(box.children, kTfhd);
        if (tfhd != nullptr && !sound(*tfhd)) tfhd = nullptr;
        const std::optional<Mp4TrackFragmentHeader> h = tfhd != nullptr ? ag4::read_tfhd(src_, *tfhd, "", ignored) : std::nullopt;
        if (!h) {
            if (tfhd != nullptr || holds(box, kTrun) || holds(box, kSaio)) cannot_find_data("moof/traf/tfhd" + at_text(box.range.offset) + ": the header of the fragment cannot be read");
            continue;
        }
        Traf t;
        t.moof = moof.range.offset;
        t.first = std::exchange(first, false);
        t.moof_base = h->default_base_is_moof;
        if (h->base_data_offset) {
            t.base_at = tfhd->payload.offset + 8;
            t.base = *h->base_data_offset;
        } else {
            t.base = t.moof_base ? t.moof : previous_end;
        }
        const auto trex_size = default_size_.find(h->track_id), trex_description = default_description_.find(h->track_id);
        const uint32_t description = h->sample_description_index ? *h->sample_description_index : trex_description != default_description_.end() ? trex_description->second : 1;
        if (const auto e = external.find(h->track_id); e != external.end()) t.external = description != 0 && description <= e->second.size() && e->second[description - 1];
        std::optional<uint32_t> size = h->default_sample_size;
        if (!size && trex_size != default_size_.end()) size = trex_size->second;
        uint64_t end = t.base;
        for (const Mp4Box& k : box.children) {
            if (k.type != kTrun || !sound(k)) continue;
            const Mp4TrackRun r = read_trun(src_, k, "", ignored);
            if (!r.usable || (r.sample_count != 0 && (r.flags & kTrunSampleSize) == 0 && !size)) {
                cannot_find_data("moof/traf/trun" + at_text(k.range.offset) + ": the run cannot be read");
                continue;
            }
            Run run;
            run.box = k.range.offset;
            run.length = run_length(r.entries, r.flags, r.sample_count, r.entry_size, size);
            run.first = end;
            if (r.data_offset) {
                run.offset_at = k.payload.offset + 8;
                run.offset = *r.data_offset;
                run.first = t.base + static_cast<uint64_t>(int64_t{run.offset});
            }
            end = run.first + run.length;
            if (run.length != 0 && !t.external) {
                if (end < run.first) cannot_find_data("moof/traf/trun" + at_text(run.box) + ": the position overflows 64 bits");
                else used_.push_back({run.first, run.length});
            }
            budget_.memory.add(sizeof(Run) + sizeof(ByteRange));
            t.runs.push_back(run);
        }
        if (!t.runs.empty()) previous_end = end;
        for (const Mp4Box& k : box.children) {
            if (k.type != kSaio || !sound(k)) continue;
            const std::string name = "moof/traf/saio" + at_text(k.range.offset);
            const Bytes b = load({k.payload.offset, std::min<uint64_t>(k.payload.length, 16)});
            if (b.size() < 8 || get(b, 0, 1) > 1) {
                cannot_find_data(name + ": the table of positions cannot be read");
                continue;
            }
            Aux a;
            a.width = get(b, 0, 1) == 1 ? 8 : 4;
            const uint64_t count_at = (get(b, 1, 3) & 1) != 0 ? 12 : 4;
            const uint64_t count = count_at + 4 <= b.size() ? get(b, count_at, 4) : 0;
            if (count_at + 4 > b.size() || count > (k.payload.length - count_at - 4) / a.width) {
                cannot_find_data(name + ": the table of positions cannot be read");
                continue;
            }
            a.at = k.payload.offset + count_at + 4;
            budget_.memory.add(sizeof(Aux) + count * (sizeof(uint64_t) + sizeof(ByteRange)));
            const Bytes entries = load({a.at, count * a.width});
            for (uint64_t i = 0; i < count; ++i) {
                a.entries.push_back(get(entries, i * a.width, a.width));
                if (!t.external) used_.push_back({t.base + a.entries.back(), 1});
            }
            t.aux.push_back(std::move(a));
        }
        budget_.memory.add(sizeof(Traf));
        trafs_.push_back(std::move(t));
    }
}

void Mp4FragmentPositions::read_mfra(const Mp4Box& box) {
    Mfra m;
    m.box = &box;
    for (const Mp4Box& k : box.children) {
        if (k.type != kTfra) continue;
        const Bytes b = load({k.payload.offset, std::min<uint64_t>(k.payload.length, 16)});
        Tfra t;
        t.box = k.range;
        const uint64_t version = b.empty() ? 2 : get(b, 0, 1);
        if (b.size() < 16 || version > 1) {
            cannot("mfra/tfra" + at_text(k.range.offset) + ": the index cannot be read");
            continue;
        }
        const uint64_t sizes = get(b, 8, 4);
        t.wide = version == 1;
        t.count = get(b, 12, 4);
        t.entry = (t.wide ? 16 : 8) + (sizes >> 4 & 3) + (sizes >> 2 & 3) + (sizes & 3) + 3;
        t.entries_at = k.header_size + 16;
        if (t.count > (k.payload.length - 16) / t.entry) {
            cannot("mfra/tfra" + at_text(k.range.offset) + ": the index cannot be read");
            continue;
        }
        m.tfra.push_back(t);
    }
    mfra_.push_back(std::move(m));
}

void Mp4FragmentPositions::read_sidx(const Mp4Box& box) {
    const std::string bad = "sidx" + at_text(box.range.offset) + ": the index cannot be read";
    const uint64_t length = std::min<uint64_t>(box.payload.length, 32 + uint64_t{12} * 0xFFFF);   // all that its fields can name
    MemoryHold hold(budget_.memory, length);
    const Bytes b = load({box.payload.offset, length});
    if (b.size() < 24 || get(b, 0, 1) > 1) return cannot(bad);
    Sidx s;
    s.box = &box;
    s.width = get(b, 0, 1) == 1 ? 8 : 4;
    const uint64_t first_at = 12 + s.width, count_at = first_at + s.width + 2;
    if (count_at + 2 > b.size()) return cannot(bad);
    s.first_at = box.payload.offset + first_at;
    s.first_offset = get(b, first_at, s.width);
    const uint64_t count = get(b, count_at, 2);
    if (count > (b.size() - count_at - 2) / 12) return cannot(bad);
    s.references_at = box.payload.offset + count_at + 2;
    budget_.memory.add(sizeof(Sidx) + 4 * count);
    for (uint64_t i = 0; i < count; ++i) s.references.push_back(static_cast<uint32_t>(get(b, count_at + 2 + 12 * i, 4)));
    sidx_.push_back(std::move(s));
}

Mp4FragmentMove Mp4FragmentPositions::move(const Mp4Moves& to) {
    if (!problem_.empty()) refuse(problem_);
    Mp4FragmentMove out;
    move_trafs(to, out);
    for (Mfra& m : mfra_) move_mfra(m, to, out);
    bool resized = false;
    for (const Sidx& s : sidx_) resized = move_sidx(s, to, out) || resized;
    if (resized && has_ssix_) refuse("ssix: the subsegments change their length, and the parts it names cannot follow");
    std::sort(out.fields.begin(), out.fields.end(), [](const Mp4FieldPatch& a, const Mp4FieldPatch& b) { return a.at < b.at; });
    return out;
}

// S39 to S41, S45.  `old_end` and `new_end`: the end of the run before in the same `moof`, from which an implicit base counts.
void Mp4FragmentPositions::move_trafs(const Mp4Moves& to, Mp4FragmentMove& out) const {
    uint64_t new_end = 0;
    for (const Traf& t : trafs_) {
        const std::optional<uint64_t> moof = to.place(t.moof);
        if (!moof) refuse("moof" + at_text(t.moof) + ": the box is not kept");   // no box of a tag
        if (t.first) new_end = *moof;
        const auto place = [&](uint64_t p) -> std::optional<uint64_t> {
            if (t.external) return p;
            if (p < broken_.offset || p >= broken_.end()) return to.place(p);
            const std::optional<uint64_t> box = to.place(top_.back().range.offset);
            return box ? std::optional<uint64_t>(*box + (p - top_.back().range.offset)) : std::nullopt;
        };   // what lies in another file stays: only a base that counts from here moves
        std::vector<uint64_t> starts;   // per run: where its data stand in the new file; of an empty run nothing
        const Run* leader = nullptr;
        for (const Run& r : t.runs) {
            starts.push_back(0);
            if (r.length == 0) continue;
            const std::optional<uint64_t> a = place(r.first), b = place(r.first + r.length - 1);
            const std::string name = "moof/traf/trun" + at_text(r.box);
            if (!a || !b) refuse(name + ": its samples at " + std::to_string(r.first) + " are bytes this save changes, or behind the end of the file: the run cannot follow");
            if (*b - *a != r.length - 1) refuse(name + ": its samples at " + std::to_string(r.first) + " would be torn apart");
            // the bytes the file still has of a run that broke off are copied as one piece too
            if (!t.external && r.first < src_.size() && r.length > src_.size() - r.first && to.place(src_.size() - 1) != *a + (src_.size() - 1 - r.first))
                refuse(name + ": its samples at " + std::to_string(r.first) + " would be torn apart");
            starts.back() = *a;
            if (leader == nullptr) leader = &r;
        }
        uint64_t base = t.moof_base ? *moof : new_end;
        if (t.base_at != 0) {
            base = t.base;
            if (leader != nullptr) {
                const uint64_t from = leader->first, at = starts[static_cast<size_t>(leader - t.runs.data())];
                if (at >= from ? t.base <= UINT64_MAX - (at - from) : t.base >= from - at) base = t.base + (at - from);   // else the offsets take it
            } else if (const std::optional<uint64_t> p = place(t.base)) {
                base = *p;
            }
            if (base != t.base) out.fields.push_back({t.base_at, number(base, 8)});
        }
        uint64_t end = base;
        for (size_t i = 0; i < t.runs.size(); ++i) {
            const Run& r = t.runs[i];
            const std::string name = "moof/traf/trun" + at_text(r.box);
            uint64_t first = r.offset_at != 0 ? base + static_cast<uint64_t>(int64_t{r.offset}) : end;
            if (r.length != 0 && first != starts[i]) {
                if (r.offset_at == 0) refuse(name + ": its samples move apart from those in front of them, and the run has no 'data_offset' to say so");
                const int64_t offset = static_cast<int64_t>(starts[i] - base);
                if (offset < INT32_MIN || offset > INT32_MAX) refuse(name + ": the distance " + std::to_string(offset) + " of its samples does not fit its 32 bits");
                out.fields.push_back({r.offset_at, number(static_cast<uint32_t>(static_cast<int32_t>(offset)), 4)});
                first = starts[i];
            }
            if (r.length == 0 && r.offset_at != 0 && r.offset < 0 && first > base && t.base + static_cast<uint64_t>(int64_t{r.offset}) <= t.base) {
                out.fields.push_back({r.offset_at, number(0, 4)});   // S40a: it names no byte, but a place in front of the file is none
                first = base;
            }
            end = first + r.length;
        }
        if (!t.runs.empty()) new_end = end;
        for (const Aux& a : t.aux) {
            Bytes changed;
            for (size_t i = 0; i < a.entries.size(); ++i) {
                const std::string name = "moof/traf/saio" + at_text(a.at);
                const uint64_t target = t.base + a.entries[i];
                const std::optional<uint64_t> p = place(target);
                if (!p) refuse(name + ": the position " + std::to_string(target) + " points at bytes this save changes, or behind the end of the file: it cannot follow");
                const uint64_t v = *p - base;
                if (*p < base || !fits_field(v, a.width)) refuse(name + ": the position " + std::to_string(*p) + " does not fit its field");
                if (v == a.entries[i]) continue;
                if (changed.empty()) {
                    changed.resize(a.entries.size() * a.width);
                    for (size_t k = 0; k < a.entries.size(); ++k) put_at(changed, k * a.width, a.entries[k], a.width);
                }
                put_at(changed, i * a.width, v, a.width);
            }
            if (!changed.empty()) out.fields.push_back({a.at, std::move(changed)});
        }
    }
}

// S42.
void Mp4FragmentPositions::move_mfra(Mfra& m, const Mp4Moves& to, Mp4FragmentMove& out) {
    bool widened = false;
    std::vector<std::pair<const Tfra*, Bytes>> written;   // the entries of each `tfra` in their new width
    for (Tfra& t : m.tfra) {
        MemoryHold hold(budget_.memory, t.box.length);
        const Bytes b = load(t.box);
        std::vector<uint64_t> moofs;
        budget_.memory.add(t.count * sizeof(uint64_t));
        const unsigned width = t.wide ? 8 : 4;
        for (uint64_t i = 0; i < t.count; ++i) {
            uint64_t v = get(b, t.entries_at + i * t.entry + width, width);
            if (std::binary_search(moofs_.begin(), moofs_.end(), v)) v = to.place(v).value_or(v);
            else out.wrong_index = true;
            t.widened = t.widened || (!t.wide && v > kMax32);
            moofs.push_back(v);
        }
        const unsigned now = t.widened ? 8 : width;
        const uint64_t numbers = t.entry - uint64_t{2} * width;
        Bytes entries;
        entries.reserve(static_cast<size_t>(t.count * (uint64_t{2} * now + numbers)));
        for (uint64_t i = 0; i < t.count; ++i) {
            const uint64_t at = t.entries_at + i * t.entry;
            const Bytes time = number(get(b, at, width), now), moof = number(moofs[static_cast<size_t>(i)], now);
            entries.insert(entries.end(), time.begin(), time.end());
            entries.insert(entries.end(), moof.begin(), moof.end());
            entries.insert(entries.end(), b.begin() + static_cast<std::ptrdiff_t>(at + uint64_t{2} * width), b.begin() + static_cast<std::ptrdiff_t>(at + t.entry));
        }
        widened = widened || t.widened;
        written.emplace_back(&t, std::move(entries));
    }
    if (!widened) {
        for (auto& [t, entries] : written) {
            const Bytes old = load({t->box.offset + t->entries_at, t->count * t->entry});
            if (entries != old) out.fields.push_back({t->box.offset + t->entries_at, std::move(entries)});
        }
        return;
    }
    // the whole `mfra`, with longer boxes in it
    const ByteRange box = m.box->range;
    Bytes b = load({box.offset, m.box->body.offset - box.offset});
    size_t next = 0;
    uint64_t size_at = 0;   // where the size in `mfro` stands, when it says that of the box
    for (const Mp4Box& k : m.box->children) {
        Bytes old = load(k.range);
        if (k.type == kTfra) {
            const auto& [t, entries] = written[next++];
            Bytes now(old.begin(), old.begin() + static_cast<std::ptrdiff_t>(t->entries_at));
            now.insert(now.end(), entries.begin(), entries.end());
            now.insert(now.end(), old.begin() + static_cast<std::ptrdiff_t>(t->entries_at + t->count * t->entry), old.end());
            if (t->widened) now[static_cast<size_t>(k.header_size)] = std::byte{1};
            if (!k.large && now.size() > kMax32) refuse("mfra/tfra" + at_text(k.range.offset) + ": the box grows above 4 GiB");
            put_at(now, k.large ? 8 : 0, now.size(), k.large ? 8 : 4);
            old = std::move(now);
        } else if (k.type == kMfro && k.payload.length >= 8 && get(old, k.header_size + 4, 4) == box.length) {
            size_at = b.size() + k.header_size + 4;
        }
        b.insert(b.end(), old.begin(), old.end());
    }
    if (b.size() > kMax32 && (!m.box->large || size_at != 0)) refuse("mfra" + at_text(box.offset) + ": the box grows above 4 GiB");
    if (m.box->large) put_at(b, 8, b.size(), 8);
    else if (!m.box->to_end) put_at(b, 0, b.size(), 4);
    if (size_at != 0) put_at(b, size_at, b.size(), 4);
    budget_.memory.add(b.size());
    out.boxes.push_back({box, std::move(b)});
}

// S43.
bool Mp4FragmentPositions::move_sidx(const Sidx& s, const Mp4Moves& to, Mp4FragmentMove& out) const {
    const std::string name = "sidx" + at_text(s.box->range.offset);
    const uint64_t anchor = s.box->range.end();
    const std::optional<uint64_t> last_byte = to.place(anchor - 1);
    if (!last_byte) refuse(name + ": the box is not kept");
    std::vector<uint64_t> points;   // the new places of the first reference and of the end of each
    uint64_t p = anchor + s.first_offset;
    if (p < anchor || !std::binary_search(starts_.begin(), starts_.end(), p)) {
        out.wrong_index = true;
        return false;
    }
    for (size_t i = 0; i <= s.references.size(); ++i) {
        const Mp4Boundary at = to.boundary(p);
        out.wrong_index = out.wrong_index || !at.exact;   // S43a: the others are right and follow
        points.push_back(at.at);
        if (i < s.references.size()) p += s.references[i] & kSizeBits;
    }
    const uint64_t distance = points[0] - (*last_byte + 1);
    if (!fits_field(distance, s.width)) refuse(name + ": the distance " + std::to_string(distance) + " to the first fragment does not fit its field");
    if (distance != s.first_offset) out.fields.push_back({s.first_at, number(distance, s.width)});
    bool resized = false;
    for (size_t i = 0; i < s.references.size(); ++i) {
        const uint64_t size = points[i + 1] - points[i];
        if (size == (s.references[i] & kSizeBits)) continue;
        if (size > kSizeBits) refuse(name + ": the size " + std::to_string(size) + " of a referenced part does not fit its 31 bits");
        out.fields.push_back({s.references_at + 12 * i, number((s.references[i] & ~kSizeBits) | static_cast<uint32_t>(size), 4)});
        resized = true;
    }
    return resized;
}

}  // namespace ag4
