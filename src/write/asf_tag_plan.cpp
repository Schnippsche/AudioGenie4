// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/asf_tag_plan.hpp"

#include "abi/guard.hpp"
#include "formats/asf_reader.hpp"
#include "formats/tag_extents.hpp"
#include "tags/asf_attributes_write.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"
#include "write/around_audio_plan.hpp"
#include "write/asf_layout.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ag4 {
namespace {

uint64_t length_of(const std::vector<Step>& steps) {
    uint64_t n = 0;
    for (const Step& s : steps) n += new_length(s);
    return n;
}

// The new objects of the set.  `gone`: the tags that are removed, or empty after the changes.
std::vector<AsfObjectChange> object_changes(WritePlan& plan, const FileModel& model, const ByteSource& src, const TagEdits& edits, AsfHeaderMap& map, const Limits& limits, std::vector<uint64_t>& gone) {
    std::vector<AsfObjectChange> changes;
    const size_t stored_languages = map.languages.names.size();
    const auto say = [&](AsfBuilt& b) {
        std::move(b.infos.begin(), b.infos.end(), std::back_inserter(plan.infos));
        std::move(b.warnings.begin(), b.warnings.end(), std::back_inserter(plan.warnings));
    };
    for (const TagInstance& t : model.tags) {
        const std::optional<AsfAttributeObject> which = asf_attribute_object(t.type);
        if (!which) continue;
        const TagEdit* e = edits.find(t.id);
        if (!e || (!e->removed && only_withdrawn(*e))) continue;
        plan.named_objects.push_back(t.range);
        if (e->removed) {
            changes.push_back({t.range, false, {}});
            gone.push_back(t.id);
            continue;
        }
        AsfBuilt b = build_asf_attributes(*which, &t, src, e->changes, map.languages, limits);
        say(b);
        if (b.unchanged) {
            plan.infos.push_back(std::string("the changes leave the attributes of the ") + asf_object_name(*which) + " Object as they are: it was copied");
            continue;
        }
        if (b.object.empty()) {
            plan.infos.push_back(std::string("the ") + asf_object_name(*which) + " Object holds no attribute after the changes: it was removed");
            gone.push_back(t.id);
        }
        changes.push_back({t.range, false, std::move(b.object)});
    }
    for (const TagType type : {TagType::AsfContent, TagType::AsfExtended, TagType::AsfMetadata, TagType::AsfMetadataLibrary})
        for (const TagEdit& e : edits.tags()) {
            if (e.new_type != type) continue;
            const std::optional<AsfAttributeObject> which = asf_attribute_object(type);
            if (!which) continue;
            AsfBuilt b = build_asf_attributes(*which, nullptr, src, e.changes, map.languages, limits);
            say(b);
            if (b.object.empty()) {
                plan.infos.push_back(std::string("the new ") + asf_object_name(*which) + " Object holds no attribute: it was not written");
                continue;
            }
            changes.push_back({std::nullopt, type == TagType::AsfMetadata || type == TagType::AsfMetadataLibrary, std::move(b.object)});
        }
    if (map.languages.names.size() > stored_languages) changes.push_back({map.language_list, false, grown_language_list(src, map)});
    return changes;
}

// G7: a field was written into a tag, and one that the reader asks before it holds the field too.
void tell_read_first(WritePlan& plan, const FileModel& model, const ByteSource& src, const TagEdits& edits, const std::vector<uint64_t>& gone) {
    struct Written {
        Field field;
        TagType type;
        size_t place;   // among the tags of its type in the new file
    };
    std::vector<Written> written;
    for (const TagEdit& e : edits.tags()) {
        const auto tag = std::find_if(model.tags.begin(), model.tags.end(), [&](const TagInstance& t) { return t.id == e.tag_id; });
        const TagType type = tag != model.tags.end() ? tag->type : e.new_type;
        if (e.removed || !asf_attribute_object(type)) continue;
        const auto place = static_cast<size_t>(std::count_if(model.tags.begin(), tag, [&](const TagInstance& t) { return t.type == type && std::find(gone.begin(), gone.end(), t.id) == gone.end(); }));
        for (const TagChange& c : e.changes)
            if (const auto* f = std::get_if<FieldEdit>(&c); f && f->value) written.push_back({f->field, type, place});
    }
    if (written.empty()) return;
    const std::unique_ptr<ByteSource> file = planned_file(plan, src);
    FileModel now;
    try {
        now = read_asf(*file, ReaderOptions());
    } catch (const Failure&) {
        return;   // the save goes on: it reads the file with the limits of the handle
    }
    std::vector<Field> told;
    for (const auto& [field, type, place] : written) {
        const TagInstance* first = field_source(now, field);
        if (!first || std::find(told.begin(), told.end(), field) != told.end()) continue;
        const auto place_of = [&](const TagInstance* t) {
            size_t n = 0;
            for (const TagInstance& x : now.tags) {
                if (&x == t) break;
                n += x.type == t->type ? 1u : 0u;
            }
            return n;
        };
        const size_t first_place = place_of(first);
        const std::optional<AsfAttributeObject> which = asf_attribute_object(first->type);
        if (!which || std::any_of(written.begin(), written.end(), [&, f = field](const Written& w) { return w.field == f && w.type == first->type && w.place == first_place; })) continue;
        told.push_back(field);
        plan.infos.push_back(std::string(first->type == type ? "another " : "the ") + asf_object_name(*which) + " Object holds the field " + field_name(field) + " too, and is read first");
    }
}

}  // namespace

WritePlan plan_asf_tags(const FileModel& model, const ByteSource& src, const TagEdits& caller, const ConfigValues& config) {
    if (model.format.container != Container::Asf) throw Failure(AG4_INTERNAL, "a container this planner does not write");
    if (!caller.segments().empty()) throw Failure(AG4_INTERNAL, "general fields in a set of an ASF file");
    for (const TagEdit& e : caller.tags())
        if (e.new_type != TagType::None && !asf_attribute_object(e.new_type) && e.new_type != TagType::Id3v1 && !is_id3v2(e.new_type) && !is_ape(e.new_type))
            throw Failure(AG4_UNSUPPORTED, "a new tag of this type cannot be written in an ASF file");
    const ResolvedEdits edits(caller);
    const Limits limits = config.limits();
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    WritePlan plan;
    plan.old_size = src.size();
    const std::vector<LayoutNode>& regions = regions_of(model, plan.old_size);
    AsfHeaderMap map = map_asf_header(src, model, limits);
    std::vector<uint64_t> gone;
    std::vector<AsfObjectChange> changes = object_changes(plan, model, src, caller, map, limits, gone);

    // the tags in front of the header, the objects behind it, the tags behind those
    WritePlan front, back;
    front.old_size = back.old_size = plan.old_size;
    EdgeTagState state;
    new_front_tag_steps(front, src, edits, config);
    if (std::any_of(front.steps.begin(), front.steps.end(), [](const Step& s) { return s.kind == StepKind::Emit; }))
        front.warnings.push_back("many programs do not open an ASF file with an ID3v2 tag in front of its header");   // G14
    const uint64_t end = std::find_if(regions.rbegin(), regions.rend(), [](const LayoutNode& n) { return !is_tag_node(n); })->range.end();   // of the objects
    std::optional<std::vector<std::byte>> new_ape = new_ape_tag(back, model, src, edits, config);
    const uint64_t ape_at = std::max(new_ape_offset(regions, plan.old_size), end);
    const bool ape_comes = new_ape.has_value();
    const auto ape_step = [&] {
        back.steps.push_back(emit_step({ape_at, 0}, RangeKind::Tag, std::move(*new_ape)));
        new_ape.reset();
    };
    for (const LayoutNode& n : regions) {
        if (n.range.offset == map.begin()) continue;
        if (new_ape && n.range.offset == ape_at) ape_step();
        WritePlan& p = n.range.offset < map.begin() ? front : back;
        const RangeKind kind = kind_of(model, n);
        if (!edge_tag_steps(p, model, src, n, edits, config, kind, state)) p.steps.push_back(copy_step(n.range, kind));
    }
    if (new_ape) ape_step();
    const bool id3v1_comes = new_id3v1_steps(back, edits, config);
    finish_edge_tags(back, state, id3v1_comes);
    if (ape_comes || id3v1_comes) {
        const auto data = std::find_if(regions.begin(), regions.end(), [](const LayoutNode& n) { return n.name == "Data Object"; });
        std::array<std::byte, 8> declared{};
        uint64_t size = 0;
        if (data != regions.end()) {
            read_exact(src, data->range.offset + 16, declared);
            for (size_t i = 8; i-- > 0;) size = (size << 8) | std::to_integer<uint64_t>(declared[i]);
        }
        if (data != regions.end() && size != data->range.length)
            throw Failure(AG4_UNSUPPORTED, "the Data Object has no end by its size (an unfinished recording, or a file that was cut): a tag behind it would become a part of it");
        back.infos.push_back("other programs may not find a tag behind the objects of an ASF file");
    }
    for (WritePlan* p : {&front, &back}) {
        std::move(p->warnings.begin(), p->warnings.end(), std::back_inserter(plan.warnings));
        std::move(p->infos.begin(), p->infos.end(), std::back_inserter(plan.infos));
    }

    std::vector<Step> header = lay_out_asf_header(src, map, std::move(changes), length_of(front.steps) + length_of(back.steps), config);
    if (map.is_signed && std::any_of(header.begin(), header.end(), [](const Step& s) { return s.kind != StepKind::Copy; }))
        plan.warnings.push_back("the file carries a digital signature over its header: it stays, and no longer matches");   // O1; also when only the File Size follows
    for (std::vector<Step>* steps : {&front.steps, &header, &back.steps}) std::move(steps->begin(), steps->end(), std::back_inserter(plan.steps));

    // the tags behind the objects read back: the reader looks for them where its walk over the objects ends (check B)
    if (end != plan.old_size || ape_comes || id3v1_comes) {
        const bool unfinished = asf_unfinished(src, map.end(), map.broadcast);
        const uint64_t scan = asf_tag_scan_start(src, map.end(), unfinished, limits);
        const std::unique_ptr<ByteSource> file = planned_file(plan, src);
        const uint64_t moved = plan.new_size() - plan.old_size;   // modulo 2^64
        uint64_t tail_moved = moved;                                // what the changes behind the objects add
        for (const Step& s : plan.steps)
            if (s.source.offset >= end) tail_moved -= new_length(s) - s.source.length;
        if (scan > end || asf_tag_scan_start(*file, map.end() + tail_moved, unfinished, limits) != scan + tail_moved)
            throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the tag behind the objects would be read as a further object, or as a part of one that was cut: it would not be found");
        check_tags_at_end(plan, model, src, limits, scan);
    }
    tell_read_first(plan, model, src, caller, gone);

    plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() ? PlanMode::InPlace : PlanMode::Rebuild;
    if (strategy == WriteStrategy::InPlaceOnly && plan.mode != PlanMode::InPlace)
        throw Failure(AG4_UNSUPPORTED, "the changes cannot be written in place (WriteStrategy InPlaceOnly)");
    return plan;
}

}  // namespace ag4
