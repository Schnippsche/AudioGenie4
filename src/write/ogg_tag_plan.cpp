// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/ogg_tag_plan.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/ogg_headers.hpp"
#include "formats/ogg_page.hpp"
#include "tags/flac_picture.hpp"
#include "tags/vorbis_comment.hpp"
#include "tags/vorbis_comment_write.hpp"
#include "write/around_audio_plan.hpp"
#include "write/ogg_layout.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

// The bytes of a comment packet as a source: the fields are read from the packet, where no page header lies between them.
class PacketSource final : public ByteSource {
public:
    explicit PacketSource(const Bytes& b) : b_(b) {}
    uint64_t size() const override { return b_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        if (offset >= b_.size()) return 0;
        const size_t n = std::min(dst.size(), b_.size() - static_cast<size_t>(offset));
        if (n != 0) std::memcpy(dst.data(), b_.data() + offset, n);
        return n;
    }

private:
    const Bytes& b_;
};

// The comment of the model with the ranges of its items in the packet instead of the file, and the IDs of the model.
TagInstance in_packet(const TagInstance& tag, const OggCommentBytes& comment, const ConfigValues& config) {
    const Limits limits = config.limits();
    Budget budget(limits);
    Diagnostics ignored;
    const OggCommentPacket frame = frame_ogg_comment_packet(comment.codec, comment.packet);
    VorbisCommentRead r = read_vorbis_comment(frame.payload, frame.payload_offset, config.get_enum<TextFallback>(AG4_OPT_TEXT_FALLBACK), limits, budget, ignored);
    if (r.tag.items.size() != tag.items.size()) throw Failure(AG4_INTERNAL, "the comment packet does not hold the items of the model");
    for (size_t i = 0; i < tag.items.size(); ++i) {
        Item item = tag.items[i];   // the ID, and the texts as the caller saw them
        item.raw = r.tag.items[i].raw;
        item.payload = r.tag.items[i].payload;
        r.tag.items[i] = std::move(item);
    }
    r.tag.id = tag.id;
    return std::move(r.tag);
}

// The vendor text of the old comment (none when it cannot be read) and no field.
Bytes empty_comment(const TagInstance& tag, const Bytes& packet) {
    Bytes b(4, std::byte{0});
    if (!tag.items.empty() && tag.items.front().key.empty()) {
        const ByteRange r = tag.items.front().raw;
        if (r.length >= 4 && r.end() <= packet.size()) b.assign(packet.begin() + static_cast<std::ptrdiff_t>(r.offset), packet.begin() + static_cast<std::ptrdiff_t>(r.end()));
    }
    b.resize(b.size() + 4, std::byte{0});
    return b;
}

const TagInstance* comment_of(const FileModel& model) {
    for (const TagInstance& t : model.tags)
        if (t.type == TagType::VorbisComment) return &t;
    return nullptr;
}

// The payload of the comment packet after the changes; nullopt when it stays as it is.
std::optional<Bytes> new_comment(WritePlan& plan, const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    const TagInstance* tag = comment_of(model);
    const TagEdit* fresh = nullptr;
    for (const TagEdit& e : edits.tags())
        if (e.new_type == TagType::VorbisComment) fresh = &e;
    const TagEdit* e = tag ? edits.find(tag->id) : nullptr;
    if (!fresh && (!e || only_withdrawn(*e))) return std::nullopt;
    if (!tag) throw Failure(AG4_UNSUPPORTED, "the Ogg stream has no comment packet: a comment cannot be written into it");
    if (fresh && !(e && e->removed)) throw Failure(AG4_INTERNAL, "a new Vorbis comment beside one that stays");

    const OggCommentBytes comment = read_ogg_comment(src, model, config.limits());
    const PacketSource packet(comment.packet);
    if (e->removed && !fresh) {
        plan.infos.push_back("the comment packet stays without a field: an Ogg stream has to have one");
        return empty_comment(in_packet(*tag, comment, config), comment.packet);
    }
    if (!fresh && tag->damaged) throw Failure(AG4_UNSUPPORTED, "the Vorbis comment is damaged: it can be removed, not changed", static_cast<int64_t>(tag->range.offset));
    const std::optional<TagInstance> old = fresh ? std::nullopt : std::optional<TagInstance>(in_packet(*tag, comment, config));
    VorbisCommentBuilt built = build_vorbis_comment_changes(old ? &*old : nullptr, packet, fresh ? fresh->changes : e->changes, config.limits(),
                                                            comment.codec == OggCodec::Flac ? VorbisPlace::FlacPacket : VorbisPlace::Packet, comment.codec == OggCodec::Opus);
    plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
    plan.infos.insert(plan.infos.end(), built.infos.begin(), built.infos.end());
    if (built.unchanged) {
        plan.infos.push_back("the changes leave the fields of the Vorbis comment as they are: it was copied");
        return std::nullopt;
    }
    return std::move(built.body);
}

constexpr uint8_t kPicture = 6;

// The metadata packets of a FLAC stream after the changes of its pictures (the rules of flac_tag_plan.cpp, P11 to P13); nullopt when no picture changes.
std::optional<std::vector<Bytes>> new_flac_metadata(WritePlan& plan, const FileModel& model, const ByteSource& src, const TagEdits& edits, const std::optional<Bytes>& comment, const Limits& limits) {
    const TagEdit* fresh = nullptr;
    bool any = false;
    for (const TagEdit& e : edits.tags()) {
        if (e.new_type == TagType::FlacPictures) fresh = &e;
        for (const TagInstance& t : model.tags) any = any || (t.type == TagType::FlacPictures && t.id == e.tag_id && (e.removed || !only_withdrawn(e)));
    }
    std::vector<Bytes> run;   // the new one
    const auto add_to = [](std::vector<Bytes>& to, const ItemChange& c) {
        if (!c.withdrawn) to.push_back(ogg_flac_packet(kPicture, build_flac_picture(c.picture, c.description, bytes_of(c))));
    };
    if (fresh) {
        for (const TagChange& change : fresh->changes) {
            const ItemChange* c = std::get_if<ItemChange>(&change);
            if (!c || c->op != ItemOp::AddPicture) throw Failure(AG4_INTERNAL, "a change of a new run of PICTURE blocks that is no added picture");
            add_to(run, *c);
        }
        if (run.empty()) plan.infos.push_back("the new run of PICTURE blocks holds no block: it was not written");
    }
    if (!any && run.empty()) return std::nullopt;

    std::vector<OggFlacPacket> old = read_ogg_flac_metadata(src, model, limits);
    std::vector<std::vector<Bytes>> behind(old.size() + 1);   // new packets in front of the old one with that index
    std::vector<bool> goes(old.size(), false);
    const auto inside = [&](size_t i, const ByteRange& r) { return !old[i].pieces.empty() && r.offset <= old[i].pieces.front().offset && old[i].pieces.front().offset < r.end(); };
    std::optional<size_t> first_removed;
    for (const TagInstance& t : model.tags) {
        const TagEdit* e = t.type == TagType::FlacPictures ? edits.find(t.id) : nullptr;
        if (!e || (!e->removed && only_withdrawn(*e))) continue;
        size_t first = 0;
        while (first < old.size() && !inside(first, t.range)) ++first;
        size_t end = first;
        while (end < old.size() && inside(end, t.range)) ++end;
        if (first == end) throw Failure(AG4_UNSUPPORTED, "the pictures stand on pages that are not whole: they cannot be written", static_cast<int64_t>(t.range.offset));
        if (e->removed) {
            std::fill(goes.begin() + static_cast<std::ptrdiff_t>(first), goes.begin() + static_cast<std::ptrdiff_t>(end), true);
            first_removed = std::min(first_removed.value_or(first), first);
            continue;
        }
        if (t.damaged) throw Failure(AG4_UNSUPPORTED, "the run of PICTURE blocks is damaged: it can be removed, not changed", static_cast<int64_t>(t.range.offset));
        for (const TagChange& change : e->changes) {
            const ItemChange* c = std::get_if<ItemChange>(&change);
            if (c && c->op == ItemOp::AddPicture) {
                add_to(behind[end], *c);
                continue;
            }
            const auto item = std::find_if(t.items.begin(), t.items.end(), [&](const Item& i) { return c && c->op == ItemOp::Remove && i.id == c->target; });
            if (item == t.items.end()) throw Failure(AG4_INTERNAL, "a change of the FLAC pictures");
            size_t i = first;
            while (i < end && std::none_of(old[i].pieces.begin(), old[i].pieces.end(), [&](const ByteRange& p) { return p.offset <= item->raw.offset && item->raw.offset < p.end(); })) ++i;
            if (i == end) throw Failure(AG4_INTERNAL, "a picture of the run lies in no packet of the run");
            goes[i] = true;
        }
        if (behind[end].empty() && std::all_of(goes.begin() + static_cast<std::ptrdiff_t>(first), goes.begin() + static_cast<std::ptrdiff_t>(end), [](bool b) { return b; }))
            plan.infos.push_back("the run of PICTURE blocks holds no block after the changes: it was removed");
    }
    const auto is_comment = [](const OggFlacPacket& p) { return !p.bytes.empty() && (p.bytes.front() & std::byte{0x7F}) == std::byte{4}; };
    const size_t at = static_cast<size_t>(std::find_if(old.begin(), old.end(), is_comment) - old.begin());
    if (comment) {
        if (at == old.size()) throw Failure(AG4_INTERNAL, "the comment is not among the metadata packets");
        old[at].bytes = ogg_flac_packet(4, *comment);
    }
    if (!run.empty()) {
        std::vector<Bytes>& to = behind[first_removed ? *first_removed : at == old.size() ? 0 : at + 1];
        to.insert(to.end(), std::make_move_iterator(run.begin()), std::make_move_iterator(run.end()));
        plan.infos.push_back("many programs look for the pictures of a FLAC stream in Ogg only in its Vorbis comment (METADATA_BLOCK_PICTURE), not in PICTURE blocks");
    }
    std::vector<Bytes> out;
    for (size_t i = 0; i <= old.size(); ++i) {
        for (Bytes& b : behind[i]) out.push_back(std::move(b));
        if (i < old.size() && !goes[i]) out.push_back(std::move(old[i].bytes));
    }
    return out;
}

// What the first pages and the last one say about the file: a Skeleton 4 stream, whose index holds byte positions, and further links behind the first.
struct Surroundings {
    bool index = false, further_links = false;
};

Surroundings look_around(const ByteSource& src, uint64_t begin, uint64_t end, const Limits& limits) {
    Surroundings s;
    std::vector<uint32_t> serials;
    for (uint64_t at = begin; at < end;) {
        const OggPageRead r = read_ogg_page(src, at, end);
        if (r.fault != OggPageFault::None || !r.page.bos || serials.size() == limits.max_items_per_tag) break;
        serials.push_back(r.page.serial);
        const Chunk head = read_chunk(src, r.page.body_offset(), std::min<size_t>(r.page.body_size, 10));
        s.index = s.index || (head.data.size() == 10 && std::memcmp(head.data.data(), "fishead\0\4\0", 10) == 0);
        at = r.page.end();
    }
    const OggPageSearch last = find_last_ogg_page(src, begin, end, limits.max_scan_without_structure);
    s.further_links = last.found && !serials.empty() && std::find(serials.begin(), serials.end(), last.page.serial) == serials.end();
    return s;
}

// Where the reader starts its scan of the tags at the end: behind the first page.
uint64_t behind_first_page(const ByteSource& file, uint64_t first_page) {
    const OggPageRead r = read_ogg_page(file, first_page, file.size());
    return r.fault == OggPageFault::None ? r.page.end() : first_page;
}

}  // namespace

WritePlan plan_ogg_tags(const FileModel& model, const ByteSource& src, const TagEdits& caller, const ConfigValues& config) {
    if (model.format.container != Container::Ogg || model.audio_ranges.ranges.empty()) throw Failure(AG4_INTERNAL, "a container this planner does not write");
    if (!caller.segments().empty()) throw Failure(AG4_INTERNAL, "general fields in a set of an Ogg file");
    for (const TagEdit& e : caller.tags())
        if (e.new_type != TagType::None && e.new_type != TagType::VorbisComment && e.new_type != TagType::FlacPictures && e.new_type != TagType::Id3v1 && !is_id3v2(e.new_type) && !is_ape(e.new_type))
            throw Failure(AG4_UNSUPPORTED, "a new tag of this type cannot be written in an Ogg file");
    const ResolvedEdits edits(caller);
    const Limits limits = config.limits();
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    WritePlan plan;
    plan.old_size = src.size();
    const std::vector<LayoutNode>& regions = regions_of(model, plan.old_size);
    const uint64_t begin = model.audio_ranges.ranges.front().offset, end = model.audio_ranges.limit;

    OggSteps pages;
    const std::optional<Bytes> comment = new_comment(plan, model, src, caller, config);
    std::optional<std::vector<Bytes>> metadata = new_flac_metadata(plan, model, src, caller, comment, limits);
    if (comment || metadata) {
        plan.ogg_pictures_changed = metadata.has_value();
        pages = metadata ? lay_out_ogg_flac(src, model, std::move(*metadata), config) : lay_out_ogg(src, model, *comment, config);
        const Surroundings around = look_around(src, begin, end, limits);
        if (around.further_links) plan.infos.push_back("the file holds further pieces behind the first one, each with a comment of its own: only the first was changed");   // O2
        if (around.index && !pages.in_place)   // O1
            plan.warnings.push_back("the file has an index of byte positions (Ogg Skeleton 4), which no longer fits after the save: players have to search when they seek");
    } else {
        pages.steps.push_back(copy_step({begin, end - begin}, RangeKind::Audio));
    }

    EdgeTagState state;
    new_front_tag_steps(plan, src, edits, config);
    const bool front_comes = std::any_of(plan.steps.begin(), plan.steps.end(), [](const Step& s) { return s.kind == StepKind::Emit; });
    std::optional<Bytes> new_ape = new_ape_tag(plan, model, src, edits, config);
    const bool ape_comes = new_ape.has_value();
    const uint64_t ape_at = std::max(new_ape_offset(regions, plan.old_size), end);
    bool laid_out = false;
    for (const LayoutNode& n : regions) {
        if (n.range.offset >= begin && n.range.end() <= end) {
            if (!laid_out) plan.steps.insert(plan.steps.end(), std::make_move_iterator(pages.steps.begin()), std::make_move_iterator(pages.steps.end()));
            laid_out = true;
            continue;
        }
        if (new_ape && n.range.offset == ape_at) {
            plan.steps.push_back(emit_step({ape_at, 0}, RangeKind::Tag, std::move(*new_ape)));
            new_ape.reset();
        }
        const RangeKind kind = kind_of(model, n);
        if (!edge_tag_steps(plan, model, src, n, edits, config, kind, state)) plan.steps.push_back(copy_step(n.range, kind));
    }
    if (new_ape) plan.steps.push_back(emit_step({plan.old_size, 0}, RangeKind::Tag, std::move(*new_ape)));
    const bool id3v1_comes = new_id3v1_steps(plan, edits, config);
    finish_edge_tags(plan, state, id3v1_comes);
    if (front_comes || ape_comes || id3v1_comes) plan.infos.push_back("Ogg has no place for a tag around its pages: other programs may not find it");
    const ScanInside inside{begin, behind_first_page};
    check_tags_at_end(plan, model, src, limits, std::nullopt, &inside);

    plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() ? PlanMode::InPlace : PlanMode::Rebuild;
    if (strategy == WriteStrategy::InPlaceOnly && plan.mode != PlanMode::InPlace)
        throw Failure(AG4_UNSUPPORTED, "the changes cannot be written in place (WriteStrategy InPlaceOnly)");
    return plan;
}

}  // namespace ag4
