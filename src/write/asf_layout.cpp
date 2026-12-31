// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/asf_layout.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

constexpr uint64_t kExtensionFixed = 46;   // the header of a Header Extension Object: 24 bytes, a reserved GUID, a reserved number, the size of its objects

uint64_t le(std::span<const std::byte> b, size_t at, size_t n) {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | std::to_integer<uint64_t>(b[at + i]);
    return v;
}
Bytes le_bytes(uint64_t v, size_t n) {
    Bytes b(n);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
    return b;
}
uint64_t read_le(const ByteSource& src, uint64_t at, size_t n) {
    std::array<std::byte, 8> b{};
    read_exact(src, at, std::span<std::byte>(b.data(), n));
    return le(b, 0, n);
}
void put(Bytes& to, const Bytes& more) { to.insert(to.end(), more.begin(), more.end()); }

Bytes object_of(const AsfGuid& id, const Bytes& payload) {
    Bytes b(id.begin(), id.end());
    put(b, le_bytes(kAsfObjectHeader + payload.size(), 8));
    put(b, payload);
    return b;
}

bool is_tag(const AsfGuid& g) { return g == asf_id::kContentDescription || g == asf_id::kExtendedContentDescription || g == asf_id::kMetadata || g == asf_id::kMetadataLibrary; }

AsfRun run_of(const ByteSource& src, uint64_t owner, uint64_t begin, uint64_t end, const Limits& limits, Budget& budget) {
    AsfObjectWalk walk = walk_asf_objects(src, begin, end, limits.max_items_per_tag, budget);
    if (!walk.complete) walk.objects.pop_back();   // the last one is what does not fit
    return AsfRun{owner, {begin, end - begin}, std::move(walk.objects), walk.complete};
}

// The names of a Language List Object, and whether its entries end where the object ends.
AsfLanguages languages_of(const ByteSource& src, const AsfObject& o, const Limits& limits, Budget& budget) {
    require_within(o.payload.length, limits.max_tag_size, "the Language List Object");
    Bytes payload(static_cast<size_t>(o.payload.length));
    read_exact(src, o.payload.offset, payload);
    AsfLanguages l;
    l.names = parse_asf_language_list(payload, budget);
    if (payload.size() < 2) return l;
    const uint64_t count = le(payload, 0, 2);
    size_t at = 2;
    for (uint64_t i = 0; i < count && at < payload.size(); ++i) at += 1 + std::to_integer<size_t>(payload[at]);
    l.can_grow = l.names.size() == count && at == payload.size();
    return l;
}

// Whether something names a language at `count` or behind: an attribute of a Metadata Library Object (4.8) or a stream (4.1).  A new entry of the list would become its language.
bool names_language_from(const ByteSource& src, const AsfObject& o, uint64_t count) {
    if (o.guid == asf_id::kExtendedStreamProperties) return o.payload.length >= 52 && read_le(src, o.payload.offset + 50, 2) >= count;
    if (o.guid != asf_id::kMetadataLibrary || o.payload.length < 2) return false;
    uint64_t at = o.payload.offset + 2;
    for (uint64_t n = read_le(src, o.payload.offset, 2); n > 0 && o.payload.end() - at >= 12; --n) {
        const uint64_t length = 12 + read_le(src, at + 4, 2) + read_le(src, at + 8, 4);
        if (length > o.payload.end() - at) break;
        if (read_le(src, at, 2) >= count) return true;
        at += length;
    }
    return false;
}

// Bytes of the header that change: a window, or a field.
struct Piece {
    ByteRange old;
    int level = 0;   // 0 inside a Header Extension Object, 1 in the header
    Bytes bytes;
    RangeKind kind = RangeKind::ContainerMeta;
};

struct Window {
    ByteRange old;
    Bytes objects;           // the new ones, without the room
    size_t run = 0;
    int64_t more = 0;        // how many objects more than before, without the room
};

}  // namespace

AsfHeaderMap map_asf_header(const ByteSource& src, const FileModel& model, const Limits& limits) {
    const auto node = std::find_if(model.layout.children.begin(), model.layout.children.end(), [](const LayoutNode& n) { return n.name == "Header Object"; });
    if (node == model.layout.children.end()) throw Failure(AG4_INTERNAL, "the model has no Header Object");
    const uint64_t begin = node->range.offset;
    Budget budget(limits);
    AsfHeaderMap m;
    m.size = read_le(src, begin + 16, 8);
    m.count = static_cast<uint32_t>(read_le(src, begin + 24, 4));
    if (m.size != node->range.length || m.size < kAsfHeaderFixed || node->range.end() > src.size()) throw Failure(AG4_INTERNAL, "the Header Object is not that of the model", static_cast<int64_t>(begin));
    m.runs.push_back(run_of(src, begin, begin + kAsfHeaderFixed, begin + m.size, limits, budget));

    std::optional<AsfLanguages> languages;
    const auto look = [&](const AsfObject& o) {
        if (o.guid == asf_id::kFileProperties && !m.file_properties && o.payload.length >= kAsfFilePropertiesPayload) {
            m.file_properties = o.range.offset;
            m.broadcast = (read_le(src, o.range.offset + 88, 4) & 1) != 0;
        }
        m.is_signed = m.is_signed || o.guid == asf_id::kDigitalSignature;
    };
    for (size_t i = 0; i < m.runs.front().objects.size(); ++i) {
        const AsfObject o = m.runs.front().objects[i];
        look(o);
        if (o.guid != asf_id::kHeaderExtension || o.range.length < kExtensionFixed) continue;
        const uint64_t length = std::min(read_le(src, o.range.offset + 42, 4), o.range.length - kExtensionFixed);
        m.runs.push_back(run_of(src, o.range.offset, o.range.offset + kExtensionFixed, o.range.offset + kExtensionFixed + length, limits, budget));
        for (const AsfObject& c : m.runs.back().objects) {
            look(c);
            if (c.guid != asf_id::kLanguageList || (languages && !languages->names.empty())) continue;   // as the reader: the first list that names a language
            AsfLanguages l = languages_of(src, c, limits, budget);
            if (languages && l.names.empty()) continue;
            languages = std::move(l);
            m.language_list = c.range;
        }
    }
    if (languages) m.languages = std::move(*languages);
    for (const AsfRun& r : m.runs)
        for (const AsfObject& o : r.objects) m.languages.can_grow = m.languages.can_grow && !names_language_from(src, o, m.languages.names.size());
    return m;
}

std::vector<std::byte> grown_language_list(const ByteSource& src, const AsfHeaderMap& map) {
    if (!map.language_list || !map.languages.can_grow) throw Failure(AG4_INTERNAL, "a language for a list that cannot take one");
    Bytes payload(static_cast<size_t>(map.language_list->length - kAsfObjectHeader));
    read_exact(src, map.language_list->offset + kAsfObjectHeader, payload);
    const std::vector<std::string>& names = map.languages.names;
    for (size_t i = static_cast<size_t>(le(payload, 0, 2)); i < names.size(); ++i) {
        const Bytes name = asf_text_bytes("language", names[i]);
        payload.push_back(static_cast<std::byte>(name.size()));   // at most 255: index_of
        put(payload, name);
    }
    const Bytes count = le_bytes(names.size(), 2);
    std::copy(count.begin(), count.end(), payload.begin());
    return object_of(asf_id::kLanguageList, payload);
}

std::vector<Step> lay_out_asf_header(const ByteSource& src, const AsfHeaderMap& map, std::vector<AsfObjectChange> changes, uint64_t behind, const ConfigValues& config) {
    // the new objects by the run whose end they go to; without a Header Extension Object one is made around them
    std::vector<Bytes> fresh(map.runs.size());
    std::vector<int64_t> fresh_count(map.runs.size(), 0);
    Bytes lonely;
    for (const AsfObjectChange& c : changes) {
        if (c.old || c.bytes.empty()) continue;
        const size_t run = c.in_extension ? 1 : 0;
        if (run >= map.runs.size()) {
            put(lonely, c.bytes);
            continue;
        }
        put(fresh[run], c.bytes);
        ++fresh_count[run];
    }
    if (!lonely.empty()) {
        if (lonely.size() > UINT32_MAX) throw Failure(AG4_LIMIT_EXCEEDED, "the objects of a Header Extension Object have at most 4,294,967,295 bytes");
        Bytes payload(asf_id::kReserved1.begin(), asf_id::kReserved1.end());
        put(payload, le_bytes(6, 2));
        put(payload, le_bytes(lonely.size(), 4));
        put(payload, lonely);
        put(fresh[0], object_of(asf_id::kHeaderExtension, payload));
        ++fresh_count[0];
    }

    std::vector<Window> windows;
    size_t matched = 0;
    for (size_t run = 0; run < map.runs.size(); ++run) {
        const AsfRun& r = map.runs[run];
        if (!fresh[run].empty() && !r.whole)
            throw Failure(AG4_UNSUPPORTED, std::string("the objects of the ") + (run == 0 ? "Header Object" : "Header Extension Object") + " do not fill it: a new one behind them would not be found",
                          static_cast<int64_t>(r.range.offset));
        const auto change_of = [&](const AsfObject& o) {
            const auto at = std::find_if(changes.begin(), changes.end(), [&](const AsfObjectChange& c) { return c.old && c.old->offset == o.range.offset; });
            return at == changes.end() ? nullptr : &*at;
        };
        const auto free = [&](const AsfObject& o) { return is_tag(o.guid) || o.guid == asf_id::kPadding || change_of(o) != nullptr; };
        const auto window = [&](size_t first, size_t last) {
            const uint64_t begin = first < r.objects.size() ? r.objects[first].range.offset : r.range.end();
            const uint64_t end = first == last ? begin : r.objects[last - 1].range.end();
            Window w{{begin, end - begin}, {}, run, 0};
            for (size_t i = first; i < last; ++i) {
                const AsfObject& o = r.objects[i];
                --w.more;
                const AsfObjectChange* c = change_of(o);
                if (c != nullptr) ++matched;
                if (o.guid == asf_id::kPadding || (c != nullptr && c->bytes.empty())) continue;
                ++w.more;
                if (c != nullptr) {
                    put(w.objects, c->bytes);
                    continue;
                }
                Bytes kept(static_cast<size_t>(o.range.length));
                read_exact(src, o.range.offset, kept);
                put(w.objects, kept);
            }
            if (last == r.objects.size() && !fresh[run].empty()) {
                put(w.objects, fresh[run]);
                w.more += fresh_count[run];
                fresh[run].clear();
            }
            windows.push_back(std::move(w));
        };
        for (size_t i = 0; i < r.objects.size();) {
            const size_t first = i;
            size_t last = i;
            while (last < r.objects.size() && free(r.objects[last])) ++last;
            const bool changed = std::any_of(r.objects.begin() + static_cast<std::ptrdiff_t>(first), r.objects.begin() + static_cast<std::ptrdiff_t>(last), [&](const AsfObject& o) { return change_of(o) != nullptr; });
            if (first != last && (changed || (last == r.objects.size() && !fresh[run].empty()))) window(first, last);
            i = std::max(last, i + 1);
        }
        if (!fresh[run].empty()) window(r.objects.size(), r.objects.size());
    }
    if (matched != static_cast<size_t>(std::count_if(changes.begin(), changes.end(), [](const AsfObjectChange& c) { return c.old.has_value(); })))
        throw Failure(AG4_INTERNAL, "a changed object is none of the header");

    const uint64_t most = kAsfObjectHeader + static_cast<uint64_t>(config.get_int(AG4_OPT_MAX_PADDING));
    const auto fits = [&](const Window& w) {
        if (w.objects.size() > w.old.length) return false;
        const uint64_t rest = w.old.length - w.objects.size();
        return rest == 0 || (rest >= kAsfObjectHeader && rest <= most);
    };
    const bool in_place = config.get_enum<WriteStrategy>(AG4_OPT_WRITE) != WriteStrategy::AlwaysRebuild && std::all_of(windows.begin(), windows.end(), fits);
    const uint64_t padding = static_cast<uint64_t>(config.get_int(AG4_OPT_PADDING_ASF));
    std::vector<Piece> pieces;
    std::vector<int64_t> grown(map.runs.size(), 0);   // of each run
    int64_t more_objects = 0, longer = 0;
    for (Window& w : windows) {
        const uint64_t room = in_place ? w.old.length - w.objects.size() : padding == 0 ? 0 : kAsfObjectHeader + padding;
        if (room != 0) {
            put(w.objects, object_of(asf_id::kPadding, Bytes(static_cast<size_t>(room - kAsfObjectHeader))));
            ++w.more;
        }
        const int64_t delta = static_cast<int64_t>(w.objects.size()) - static_cast<int64_t>(w.old.length);
        grown[w.run] += delta;
        longer += delta;
        if (w.run == 0) more_objects += w.more;
        pieces.push_back({w.old, w.run == 0 ? 1 : 0, std::move(w.objects), RangeKind::Tag});
    }
    const uint64_t new_size = map.size + static_cast<uint64_t>(longer);
    if (longer != 0) pieces.push_back({{map.begin() + 16, 8}, 1, le_bytes(new_size, 8)});
    const int64_t count = std::clamp<int64_t>(static_cast<int64_t>(map.count) + more_objects, 0, UINT32_MAX);
    if (static_cast<uint32_t>(count) != map.count) pieces.push_back({{map.begin() + 24, 4}, 1, le_bytes(static_cast<uint64_t>(count), 4)});
    for (size_t run = 1; run < map.runs.size(); ++run) {
        if (grown[run] == 0) continue;
        const uint64_t at = map.runs[run].owner, inside = read_le(src, at + 42, 4) + static_cast<uint64_t>(grown[run]);
        if (inside > UINT32_MAX) throw Failure(AG4_LIMIT_EXCEEDED, "the objects of the Header Extension Object have at most 4,294,967,295 bytes", static_cast<int64_t>(at));
        pieces.push_back({{at + 16, 8}, 0, le_bytes(read_le(src, at + 16, 8) + static_cast<uint64_t>(grown[run]), 8)});
        pieces.push_back({{at + 42, 4}, 0, le_bytes(inside, 4)});
    }
    if (map.file_properties && !map.broadcast && new_size + behind != src.size()) pieces.push_back({{*map.file_properties + 40, 8}, 1, le_bytes(new_size + behind, 8)});
    // an insertion at the end of an extension stands in front of a window that begins there, and of an insertion behind the extension
    std::sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return std::tuple(a.old.offset, a.old.length, a.level) < std::tuple(b.old.offset, b.old.length, b.level); });

    std::vector<Step> steps;
    uint64_t at = map.begin();
    for (Piece& p : pieces) {
        if (p.old.offset > at) steps.push_back(copy_step({at, p.old.offset - at}, RangeKind::ContainerMeta));
        at = p.old.end();
        if (p.bytes.empty()) steps.push_back(removed_step(p.old, p.kind, "ag4_remove_tag"));
        else steps.push_back(emit_step(p.old, p.kind, std::move(p.bytes)));
    }
    if (at < map.end()) steps.push_back(copy_step({at, map.end() - at}, RangeKind::ContainerMeta));
    return steps;
}

}  // namespace ag4
