// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/plan_regions.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "tags/fields_write.hpp"
#include "formats/tag_extents.hpp"
#include "tags/id3v1_write.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ag4 {

bool overlaps_audio(const FileModel& model, const ByteRange& r) {
    for (const ByteRange& a : model.audio_ranges.ranges)
        if (a.offset < r.end() && r.offset < a.end()) return true;
    return false;
}

bool is_tag_node(const LayoutNode& n) {
    return n.name == "id3v2" || n.name == "ape" || n.name == "id3v1" || n.name == "lyrics3v1" || n.name == "lyrics3v2";
}

const std::vector<LayoutNode>& regions_of(const FileModel& model, uint64_t size) {
    const LayoutNode& root = model.layout;
    if (root.range.offset != 0 || root.range.length != size)
        throw Failure(AG4_INTERNAL, "the model describes a file of " + std::to_string(root.range.length) + " bytes, the source has " + std::to_string(size));
    uint64_t at = 0;
    for (const LayoutNode& n : root.children) {
        if (n.range.offset != at || n.range.length == 0) throw Failure(AG4_INTERNAL, "the layout of the model does not cover the file", static_cast<int64_t>(at));
        at = n.range.end();
    }
    if (at != size) throw Failure(AG4_INTERNAL, "the layout of the model does not cover the file", static_cast<int64_t>(at));
    return root.children;
}

RangeKind kind_of(const FileModel& model, const LayoutNode& n) {
    if (overlaps_audio(model, n.range) || n.name == "audio") return RangeKind::Audio;
    if (is_tag_node(n)) return RangeKind::Tag;
    return RangeKind::Opaque;
}

RangeKind mpeg_kind_of(const FileModel& model, const LayoutNode& n) {
    const RangeKind kind = kind_of(model, n);
    return kind == RangeKind::Opaque && n.name == "header frame" ? RangeKind::ContainerMeta : kind;
}

namespace {

constexpr uint64_t kId3v1Size = 128;
constexpr uint64_t kEnhancedSize = 227;    // "TAG+" in front of the ID3v1 tag
constexpr uint64_t kContinuationSize = 60;

using Bytes = std::vector<std::byte>;

// Where the continuation of an ID3v1 field lies inside the 227 bytes of TAG+ (the enhanced tag: "TAG+", title 60, artist 60, album 60, ...).
uint64_t continuation_offset(const std::string& field) {
    if (field == "TITLE") return 4;
    if (field == "ARTIST") return 64;
    if (field == "ALBUM") return 124;
    throw Failure(AG4_INTERNAL, "the ID3v1 field " + field + " has no continuation in an enhanced tag");
}

}  // namespace

bool is_id3v2(TagType t) { return t == TagType::Id3v2_2 || t == TagType::Id3v2_3 || t == TagType::Id3v2_4; }
bool is_ape(TagType t) { return t == TagType::Ape1 || t == TagType::Ape2; }
bool is_lyrics3(TagType t) { return t == TagType::Lyrics3v1 || t == TagType::Lyrics3v2; }

const TagInstance* tag_at(const FileModel& model, const ByteRange& r) {
    for (const TagInstance& t : model.tags)
        if (t.range.offset == r.offset && t.range.length == r.length && t.type != TagType::None) return &t;
    return nullptr;
}

bool touches_id3v1(const EditSet& edits) {
    return std::any_of(edits.edits().begin(), edits.edits().end(), [](const FieldEdit& e) { return id3v1_field(e.field).has_value(); });
}

std::string tag_label(const TagInstance& t) {
    if (is_ape(t.type)) return "APE";
    if (is_lyrics3(t.type)) return "Lyrics3";
    if (is_id3v2(t.type)) return "second ID3v2";
    return "other";
}

std::vector<std::byte> finish_front_tag(const Id3v2Built& built, uint64_t old_length, uint64_t padding, uint64_t max_padding, WriteStrategy strategy) {
    const uint64_t min = id3v2_min_size(built);
    uint64_t rebuilt = 0;
    if (!checked_add(min, padding, rebuilt)) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag with its padding is too large");
    const bool fits = min <= old_length;
    const bool in_place = fits && old_length - min <= max_padding && strategy != WriteStrategy::AlwaysRebuild;
    if (!in_place && strategy == WriteStrategy::InPlaceOnly) {
        throw Failure(AG4_UNSUPPORTED,
                      fits ? "the new ID3v2 tag would leave " + std::to_string(old_length - min) + " bytes of padding, more than MaxPadding (" +
                                 std::to_string(max_padding) + "): it cannot be written in place"
                           : "the new ID3v2 tag needs " + std::to_string(min) + " bytes, the old one has " + std::to_string(old_length) +
                                 ": it cannot be written in place");
    }
    return finish_id3v2_tag(built, in_place ? old_length : rebuilt);
}

// The steps of an ID3v1 tag rewritten from `edits`, with TAG+ in front of it when it is an enhanced one.
void id3v1_steps(WritePlan& plan, const TagInstance& tag, const ByteSource& src, const EditSet& edits, TextFallback fallback) {
    id3v1_steps(plan, tag, src, [&](std::span<const std::byte> old) { return build_id3v1(tag, old, edits, fallback); });
}

void id3v1_steps(WritePlan& plan, const TagInstance& tag, const ByteSource& src, const std::function<Id3v1Built(std::span<const std::byte>)>& build) {
    const ByteRange r = tag.range;
    if (r.length != kId3v1Size && r.length != kEnhancedSize + kId3v1Size)
        throw Failure(AG4_INTERNAL, "the ID3v1 tag of the model has " + std::to_string(r.length) + " bytes", static_cast<int64_t>(r.offset));
    const Chunk old = read_chunk(src, r.offset, static_cast<size_t>(r.length));
    if (old.data.size() != r.length) throw Failure(AG4_INTERNAL, "the ID3v1 tag lies behind the end of the source", static_cast<int64_t>(r.offset));
    Id3v1Built built = build(old.data);
    plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());

    const uint64_t v1_at = r.end() - kId3v1Size;
    if (r.length > kId3v1Size) {   // TAG+: copied, except the continuations the new values make stale
        std::vector<uint64_t> stale;
        for (const std::string& field : built.stale_continuation) {
            stale.push_back(continuation_offset(field));
            plan.infos.push_back("the continuation of the ID3v1 field " + field + " in the enhanced tag (TAG+) was cleared: the new value fills the field");
        }
        std::sort(stale.begin(), stale.end());
        stale.erase(std::unique(stale.begin(), stale.end()), stale.end());
        uint64_t p = r.offset;
        for (const uint64_t s : stale) {
            const uint64_t at = r.offset + s;
            if (at > p) plan.steps.push_back(copy_step({p, at - p}, RangeKind::Tag));
            plan.steps.push_back(emit_step({at, kContinuationSize}, RangeKind::Tag, Bytes(kContinuationSize, std::byte{0})));
            p = at + kContinuationSize;
        }
        if (v1_at > p) plan.steps.push_back(copy_step({p, v1_at - p}, RangeKind::Tag));
    }
    plan.steps.push_back(emit_step({v1_at, kId3v1Size}, RangeKind::Tag, Bytes(built.bytes.begin(), built.bytes.end())));
}

namespace {

// The new file as a plan describes it, read through the steps: a Copy from `src`, an Emit from its bytes.
class PlannedFile final : public ByteSource {
public:
    PlannedFile(const WritePlan& plan, const ByteSource& src) : src_(src) {
        uint64_t at = 0;
        for (const Step& s : plan.steps) {
            const uint64_t n = new_length(s);
            if (n == 0) continue;
            pieces_.push_back({at, &s});
            if (!checked_add(at, n, at)) throw Failure(AG4_INTERNAL, "the new file does not fit 64 bits");
        }
        size_ = at;
    }
    uint64_t size() const override { return size_; }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        size_t done = 0;
        auto it = std::upper_bound(pieces_.begin(), pieces_.end(), offset, [](uint64_t o, const Piece& p) { return o < p.at; });
        if (it == pieces_.begin()) return 0;
        for (--it; it != pieces_.end() && done < dst.size() && offset < size_; ++it) {
            const uint64_t inside = offset - it->at;
            const uint64_t left = new_length(*it->step) - inside;
            const size_t n = static_cast<size_t>(std::min<uint64_t>(left, dst.size() - done));
            const std::span<std::byte> to = dst.subspan(done, n);
            if (it->step->kind == StepKind::Emit) {
                std::memcpy(to.data(), it->step->bytes.data() + inside, n);
            } else {
                read_exact(src_, it->step->source.offset + inside, to);
            }
            done += n;
            offset += n;
        }
        return done;
    }

private:
    struct Piece {
        uint64_t at;
        const Step* step;
    };
    const ByteSource& src_;
    std::vector<Piece> pieces_;
    uint64_t size_ = 0;
};

}  // namespace

std::unique_ptr<ByteSource> planned_file(const WritePlan& plan, const ByteSource& src) { return std::make_unique<PlannedFile>(plan, src); }

namespace {

// The kind of tag a layout node of the end names, or nullopt.
std::optional<TagKind> end_kind(const std::string& name) {
    if (name == "id3v2") return TagKind::Id3v2;   // an appended ID3v2.4 tag
    if (name == "ape") return TagKind::Ape;
    if (name == "id3v1") return TagKind::Id3v1;
    if (name == "lyrics3v1") return TagKind::Lyrics3v1;
    if (name == "lyrics3v2") return TagKind::Lyrics3v2;
    return std::nullopt;
}

bool starts_with(const std::vector<std::byte>& b, std::string_view s) {
    return b.size() >= s.size() && std::memcmp(b.data(), s.data(), s.size()) == 0;
}

// Whether the bytes of an insertion are a new APE tag: a v2 tag begins with its header; a v1 tag has none, so its footer ends the bytes and its size field
// counts all of them.
bool is_new_ape_tag(const std::vector<std::byte>& b) {
    if (starts_with(b, "APETAGEX")) return true;
    if (b.size() < 32 || std::memcmp(b.data() + b.size() - 32, "APETAGEX", 8) != 0) return false;
    const auto le32 = [&](size_t from_end) {
        uint32_t v = 0;
        for (size_t i = 0; i < 4; ++i) v |= static_cast<uint32_t>(b[b.size() - from_end + i]) << (8 * i);
        return v;
    };
    return le32(24) == 1000 && le32(20) == b.size();
}

}  // namespace

void check_tags_at_end(const WritePlan& original, const FileModel& model, const ByteSource& src, const Limits& limits, std::optional<uint64_t> scan_from,
                       const ScanInside* inside) {
    if (scan_from && inside) throw Failure(AG4_INTERNAL, "the scan of the tags at the end has two starts");
    WritePlan storage;
    const WritePlan& plan = with_patches_applied(original, storage);
    const std::vector<LayoutNode>& regions = regions_of(model, plan.old_size);
    // the tags at the start: the ID3v2 tags and an APE tag the model places there (find_leading); the run of the tags of the end behind them
    size_t leading = 0;
    if (scan_from) {   // the region the reader's scan starts at ends the leading run; the end of the file is no region
        const auto it = std::lower_bound(regions.begin(), regions.end(), *scan_from, [](const LayoutNode& n, uint64_t o) { return n.range.offset < o; });
        if (it != regions.end() ? it->range.offset != *scan_from : *scan_from != plan.old_size) throw Failure(AG4_INTERNAL, "the scan of the tags at the end starts inside a region");
        leading = static_cast<size_t>(it - regions.begin());
    } else {
        while (leading < regions.size() && is_tag_node(regions[leading])) {
            const TagInstance* t = tag_at(model, regions[leading].range);
            if (t ? t->position != TagPosition::Start : regions[leading].name != "id3v2") break;
            ++leading;
        }
    }
    size_t trailing = regions.size();
    while (trailing > leading && end_kind(regions[trailing - 1].name)) --trailing;

    // each step that puts bytes into the new file: its region (an insertion has none), its role and its offset in the new file
    enum class Role { Lead, Middle, End };
    struct Placed {
        size_t region;   // regions.size() for an insertion
        Role role;
        uint64_t at, length;
        const Step* step;
    };
    std::vector<Placed> placed;
    uint64_t at = 0;
    for (const Step& s : plan.steps) {
        if (s.kind == StepKind::Removed) continue;
        Placed p{regions.size(), Role::Middle, at, new_length(s), &s};
        if (s.source.length > 0) {
            const auto it = std::upper_bound(regions.begin(), regions.end(), s.source.offset, [](uint64_t o, const LayoutNode& n) { return o < n.range.offset; });
            p.region = static_cast<size_t>(it - regions.begin()) - 1;
            p.role = p.region < leading ? Role::Lead : p.region >= trailing ? Role::End : Role::Middle;
        } else {   // an insertion: a new ID3v2 tag at the start, a new APE or ID3v1 tag at the end, and with `scan_from` a block anywhere in the chain
            const bool end_tag = is_new_ape_tag(s.bytes) || (s.bytes.size() == 128 && starts_with(s.bytes, "TAG"));
            // in front of `scan_from` stands no tag of the end, whatever its bytes look like (a picture may end as an APE tag ends)
            const bool in_chain = scan_from && (s.source.offset < *scan_from || (s.source.offset == *scan_from && !end_tag));
            p.role = (s.source.offset == 0 && is_id3v2_tag_bytes(s.bytes)) || in_chain ? Role::Lead : Role::End;
        }
        placed.push_back(p);
        at += p.length;
    }

    // the tags the plan places at the end: the End steps behind the last other one, one tag per region (a rewritten ID3v1 tag behind TAG+ is
    // several steps of one region) and one per insertion
    std::vector<TagExtent> expected;
    size_t first_end = placed.size();
    while (first_end > 0 && placed[first_end - 1].role == Role::End) --first_end;
    for (size_t i = first_end; i < placed.size(); ++i) {
        const Placed& p = placed[i];
        if (p.length == 0) continue;
        if (p.region < regions.size() && !expected.empty() && i > first_end && placed[i - 1].region == p.region) {
            expected.back().range.length += p.length;
            continue;
        }
        std::optional<TagKind> kind;
        if (p.region < regions.size()) kind = end_kind(regions[p.region].name);
        else if (is_new_ape_tag(p.step->bytes)) kind = TagKind::Ape;
        else if (p.step->bytes.size() == 128 && starts_with(p.step->bytes, "TAG")) kind = TagKind::Id3v1;
        if (!kind) throw Failure(AG4_INTERNAL, "a tag at the end of the new file whose kind is not known");
        expected.push_back({*kind, {p.at, p.length}});
    }
    uint64_t lead_end = 0, lead_tags = 0;
    for (size_t i = 0; i < placed.size() && placed[i].role == Role::Lead; ++i) {
        if (i == 0 || placed[i].region != placed[i - 1].region || placed[i].region == regions.size()) ++lead_tags;
        lead_end = placed[i].at + placed[i].length;
    }
    if (scan_from) {   // the reader's scan starts at the first frame, and it counts the tags in front of it, not the blocks of the chain
        // ... or at a new tag that comes in there: an APE tag between a form and its ID3v1 tag
        const auto first = std::find_if(placed.begin(), placed.end(), [&](const Placed& p) { return p.region < regions.size() ? p.region >= leading : p.role == Role::End; });
        if (first != placed.end()) lead_end = first->at;
        lead_tags = 0;
        for (const Placed& p : placed) {
            if (p.role != Role::Lead || p.length == 0) continue;
            if (p.region == regions.size()) {   // a new tag; a new padding block is none
                lead_tags += p.step->range == RangeKind::Tag ? 1 : 0;
            } else if (p.step->range != RangeKind::Padding && !(p.step->kind == StepKind::Emit && p.step->range == RangeKind::ContainerMeta)) {
                // an Emit of container metadata (the new header of a rewritten chunk) names the range of the chunk but is no tag: the tag is its own Tag piece
                for (const TagInstance& t : model.tags) lead_tags += t.range.offset >= p.step->source.offset && t.range.offset < p.step->source.end() ? 1 : 0;
            }
        }
    }

    const PlannedFile file(plan, src);
    if (inside) {
        const auto audio = std::find_if(placed.begin(), placed.end(), [&](const Placed& p) { return p.step->source.length > 0 && p.step->source.offset == inside->audio_start; });
        if (audio == placed.end()) throw Failure(AG4_INTERNAL, "no step of the plan begins at the start of the audio");
        lead_end = inside->from(file, audio->at);
    }
    const TagExtents found = find_trailing_tags(file, lead_end, limits, lead_tags);
    bool same = found.trailing.size() == expected.size();
    for (size_t i = 0; same && i < expected.size(); ++i)
        same = found.trailing[i].kind == expected[i].kind && found.trailing[i].range.offset == expected[i].range.offset &&
               found.trailing[i].range.length == expected[i].range.length;
    if (!same) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the tags at the end of the file would not read back as written");
}

void OutsideRegions::step(WritePlan& plan, const LayoutNode& n, RangeKind other) {
    const TagInstance* t = is_tag_node(n) ? tag_at(model, n.range) : nullptr;
    if (primary && t == primary) {
        plan.steps.push_back(emit_step(n.range, RangeKind::Tag, std::move(primary_tag)));
        return;
    }
    if (t && t->type == TagType::Id3v1 && t->position == TagPosition::End) {
        if (policy == SecondaryTagPolicy::Remove) {
            plan.steps.push_back(removed_step(n.range, RangeKind::Tag, "SecondaryTagPolicy::Remove"));
            id3v1_removed = true;
        } else if (policy == SecondaryTagPolicy::SyncExisting && touches_id3v1(edits)) {
            id3v1_steps(plan, *t, src, edits, fallback);
        } else {
            plan.steps.push_back(copy_step(n.range, RangeKind::Tag));
        }
        return;
    }
    plan.steps.push_back(copy_step(n.range, other));
    if (t) {
        plan.infos.push_back("the " + tag_label(*t) + " tag was not changed");
        lyrics3_kept = lyrics3_kept || is_lyrics3(t->type);
    } else if (is_tag_node(n)) {
        plan.infos.push_back("the " + n.name + " tag that cannot be read was not changed");
    }
}

void OutsideRegions::finish(WritePlan& plan) const {
    if (lyrics3_kept && id3v1_removed) plan.warnings.push_back("the Lyrics3 tag stays without the ID3v1 tag behind it, where players look for it");
}

}  // namespace ag4
