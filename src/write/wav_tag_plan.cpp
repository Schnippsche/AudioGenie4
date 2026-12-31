// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/wav_tag_plan.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "tags/fields_write.hpp"
#include "tags/id3v2_write.hpp"
#include "tags/riff_info_write.hpp"
#include "write/around_audio_plan.hpp"
#include "write/iff_plan.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/wav_layout.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

using namespace iff;

// The chunk of the form that holds the range (the tag of an INFO list is its LIST chunk, that of an `id3 ` chunk and of `bext`, `cart`, `DISP` lies in the
// payload), or kNone for a range outside the form.
size_t chunk_holding(const WavForm& form, const ByteRange& r) {
    if (r.offset < form.node->range.offset || r.end() > form.node->range.end()) return kNone;
    for (size_t i = 0; i < form.chunks.size(); ++i)
        if (r.offset >= form.chunks[i].whole.offset && r.end() <= form.chunks[i].whole.end()) return i;
    return kNone;
}

// The new tags of the set: the INFO list and the `id3 ` chunk of P10, at most one of each.  Every other type is refused by the API before.
struct NewTags {
    const TagEdit* info = nullptr;
    const TagEdit* id3 = nullptr;
};

// The caller's new tags (with the batches the resolver placed in them); the tags the resolver makes are the seam's.
NewTags new_tags(const ResolvedEdits& edits) {
    NewTags out;
    for (const TagEdit* tag : edits.tags()) {
        const TagEdit& e = *tag;
        if (e.new_type == TagType::None || edits.seam(e)) continue;
        if (e.new_type == TagType::Id3v1 || is_ape(e.new_type)) continue;   // behind the form (A2): around_audio_plan.hpp
        const bool is_info = e.new_type == TagType::RiffInfo;
        if (!is_info && e.new_type != TagType::Id3v2_3 && e.new_type != TagType::Id3v2_4 && e.new_type != TagType::Id3v2InContainer)
            throw Failure(AG4_INTERNAL, "a new tag of this type cannot be created in a WAV file");
        const TagEdit*& slot = is_info ? out.info : out.id3;
        if (slot) throw Failure(AG4_INTERNAL, is_info ? "more than one new INFO list" : "more than one new id3 chunk");
        slot = &e;
    }
    return out;
}

// The tags of the seam (step 6c, P2): the tags only the resolver changes, built by the field path's codecs and laid out by its rules.
struct SeamTag {
    const TagEdit* edit = nullptr;          // nullptr: none
    const TagInstance* tag = nullptr;       // nullptr: a tag the resolver makes
    size_t index = kNone;                   // the chunk of the form
    bool dropped = false;                   // SecondaryTags Remove: the field path's removal (wav_drop_window)
};

// The tag at the end of the file or in front of the form that a region of the layout is, by its range.
bool is_edge_tag(const std::vector<LayoutNode>& regions, const WavForm& form, const TagInstance& t) {
    return std::any_of(regions.begin(), regions.end(), [&](const LayoutNode& n) { return &n != form.node && is_tag_node(n) && n.range.offset == t.range.offset && n.range.length == t.range.length; });
}

}  // namespace

WritePlan plan_wav_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    return plan_wav_tags(model, src, resolve_wav(model, src, edits, config), config);
}

WritePlan plan_wav_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config) {
    WritePlan plan;
    plan.old_size = src.size();
    const std::vector<LayoutNode>& regions = regions_of(model, plan.old_size);
    const WavForm form = read_wav_form(regions, src);
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const Limits limits = config.limits();
    const uint64_t max_padding = static_cast<uint64_t>(config.get_int(AG4_OPT_MAX_PADDING));
    const uint64_t option_padding = static_cast<uint64_t>(config.get_int(AG4_OPT_PADDING_RIFF));
    const Id3v2WriteOptions field_options = id3_write_options(config);   // the field path's: not strict
    Id3v2WriteOptions id3_options = field_options;
    id3_options.strict = true;   // rule 2: what would be cut is refused
    const InfoEncoding choice = wav_info_encoding(form, src);
    const bool per_tag = edits.per_tag();   // P8: without a change per tag the set is one of general fields alone, with the field path's checks and mode
    plan.warnings = edits.warnings;   // P3: the resolver's messages come first
    plan.infos = edits.infos;
    if (!per_tag && !edits.has_batches() && edits.drops.empty() && !edits.copy_form && !edits.caller().segments().empty()) {
        // general fields that write nothing: the field path copies the file (the tags around the form too)
        for (const LayoutNode& n : regions) plan.steps.push_back(copy_step(n.range, kind_of(model, n)));
        decide_mode(plan, strategy);
        return plan;
    }
    const bool copy_form = edits.copy_form && !per_tag;

    // ---- the seam (P2): the tags only the resolver changes, in the field path's order: the primary, the INFO list, the id3 chunk.  A tag with a change per
    // tag is replayed below by the rules per tag.
    SeamTag front_s, info_s, id3_s;
    for (const TagInstance& t : model.tags) {
        const TagEdit* e = edits.find(t.id);
        const bool dropped = edits.dropped(t.id);
        if (!dropped && !(e && edits.seam(*e))) continue;
        const size_t index = chunk_holding(form, t.range);
        SeamTag s{e, &t, index, dropped};
        if (t.type == TagType::RiffInfo && index != kNone) info_s = s;
        else if (t.type == TagType::Id3v2InContainer && index != kNone) id3_s = s;
        else if (is_id3v2(t.type) && t.position == TagPosition::Start && index == kNone && !dropped) front_s = s;
        // the ID3v1 tag behind the form: edge_tag_steps
    }
    for (const TagEdit* tag : edits.tags())
        if (tag->new_type != TagType::None && edits.seam(*tag)) {
            if (tag->new_type == TagType::RiffInfo) info_s = SeamTag{tag, nullptr, kNone, false};
            else id3_s = SeamTag{tag, nullptr, kNone, false};
        }
    std::vector<Window> seam_windows;   // in the order INFO, id3: InPlaceOnly names the reason of the last one that has no in-place layout
    std::vector<Step> info_inserts, id3_inserts;
    const uint64_t wave_offset = form.chunks[form.wave_data].whole.offset;
    const auto insert_info = [&](const InfoBuilt& b) {
        if (b.chunk.empty()) return;
        for (Step& s : emit_pieces({wave_offset, 0}, {Piece{with_room(b.chunk, option_padding, form.order), RangeKind::Tag}})) info_inserts.push_back(std::move(s));
    };
    // the front primary: built first (its InPlaceOnly refusal comes before the secondaries, as in the field path), laid out at its region
    std::optional<Bytes> front_bytes;
    if (front_s.edit) {
        const ResolvedBatch& b = seam_batch(*front_s.edit);
        const Id3v2Built built = build_taken_id3v2(front_s.tag, src, b.taken, b.edits, field_options);
        plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        front_bytes = finish_front_tag(built, front_s.tag->range.length, field_options.padding, max_padding, strategy);
    }
    // the id3 chunk as the primary: built before the INFO list, laid out behind it
    std::optional<Id3v2Built> id3_primary;
    if (id3_s.edit && seam_batch(*id3_s.edit).role == BatchRole::Primary) {
        const ResolvedBatch& b = seam_batch(*id3_s.edit);
        id3_primary = build_taken_id3v2(id3_s.tag, src, b.taken, b.edits, field_options);
        plan.warnings.insert(plan.warnings.end(), id3_primary->warnings.begin(), id3_primary->warnings.end());
    }
    // the INFO list: the window of the list as read after `b` (none when the bytes do not change; a list without a subchunk is dropped, P2), or a new list
    if (info_s.dropped) {
        seam_windows.push_back(wav_drop_window(form, info_s.index, "INFO list", "SecondaryTagPolicy::Remove"));
    } else if (info_s.edit) {
        const ResolvedBatch& b = seam_batch(*info_s.edit);
        const bool primary = b.role == BatchRole::Primary;
        InfoBuilt built;
        if (primary) {
            built = build_riff_info(info_s.tag, src, b.taken, choice.encoding, form.order, false);
        } else {   // a sync: a value the list cannot hold stays, with a warning; an unsupported code page takes the removals alone
            built = build_riff_info(info_s.tag, src, choice.supported ? b.edits : removals_of(b.edits), choice.encoding, form.order, true);
        }
        if (!info_s.tag) {   // a new list (both new: its warnings are not told, as in the field path)
            if (primary) plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
            insert_info(built);
        } else {
            plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
            if (!primary && !choice.supported)
                for (const FieldEdit& e : b.edits.edits())
                    if (e.value && info_id(e.field))
                        plan.warnings.push_back(std::string("the INFO list keeps its old ") + field_name(e.field) + ": the code page of its CSET chunk is not supported");
            const IffChunk& c = form.chunks[info_s.index];
            if (built.chunk.empty()) {   // P2: the JUNK behind a removed list stays
                Window w = wav_drop_window(form, info_s.index, "INFO list", "the INFO list lost its last subchunk");
                w.why = "an INFO list that loses its last subchunk is removed: it cannot be written in place";
                seam_windows.push_back(std::move(w));
            } else if (!(built.chunk.size() == kChunkHeader + c.size && read_exact(src, c.offset, built.chunk.size()) == built.chunk)) {
                seam_windows.push_back(wav_replace_window(form, info_s.index, built.chunk, max_padding, option_padding, "the new INFO list"));
            }
        }
    }
    // the id3 chunk: always rewritten (E4 for the bytes behind its tag); a new one that would hold no frame is not made (M-b)
    if (id3_s.dropped) {
        seam_windows.push_back(wav_drop_window(form, id3_s.index, "id3 chunk", "SecondaryTagPolicy::Remove"));
    } else if (id3_s.edit) {
        Id3v2Built built;
        if (id3_primary) {
            built = std::move(*id3_primary);
        } else {   // the sync of a secondary chunk next to a front primary
            built = build_id3v2_frames(id3_s.tag, src, seam_batch(*id3_s.edit).edits, field_options);
            plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        }
        if (id3_s.tag) {
            info_bytes_behind_tag(plan, src, form.chunks[id3_s.index], *id3_s.tag);
            seam_windows.push_back(wav_id3_window(form, id3_s.index, built, max_padding, field_options.padding));
        } else if (!built.frames.empty()) {
            uint64_t total = 0;
            if (!checked_add(id3v2_min_size(built), field_options.padding, total)) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag with its padding is too large");
            for (Step& s : emit_pieces({wave_offset, 0}, id3_chunk_pieces("id3 ", finish_id3v2_tag(built, total), form.order))) id3_inserts.push_back(std::move(s));
        }
    }

    const NewTags fresh = new_tags(edits);

    const auto build_info = [&](const TagInstance* old, const TagEdit& e) {
        InfoChangesBuilt built = build_riff_info_changes(old, src, e.changes, choice.encoding, choice.supported, form.order, limits);
        plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        plan.infos.insert(plan.infos.end(), built.infos.begin(), built.infos.end());
        return built;
    };
    const auto build_id3 = [&](const TagInstance* old, const TagEdit& e) {
        Id3v2WriteOptions o = id3_options;
        if (e.new_type == TagType::Id3v2_3) o.version = 3;
        if (e.new_type == TagType::Id3v2_4) o.version = 4;
        Id3v2Built built = build_id3v2_changes(old, src, e.changes, o);
        plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        return built;
    };

    // ---- the new tags are built first: a removal of the same type in the same set takes them into its window (P8)
    std::optional<InfoChangesBuilt> new_info;
    std::optional<Id3v2Built> new_id3;
    if (fresh.info) {
        InfoChangesBuilt built = build_info(nullptr, *fresh.info);
        if (built.chunk.empty())
            plan.infos.push_back("the new INFO list holds no subchunk: it was not written");
        else
            new_info = std::move(built);
    }
    if (fresh.id3) {
        // a chunk without a readable tag cannot be told from the tag the caller would create (C2): the field path refuses it in every save
        const size_t readable = static_cast<size_t>(std::count_if(model.tags.begin(), model.tags.end(), [](const TagInstance& t) { return t.type == TagType::Id3v2InContainer; }));
        if (form.id3_chunks > readable) {
            // the first id3 chunk that no tag of the model lies in
            for (const IffChunk& c : form.chunks) {
                if (c.id != "id3 " && c.id != "ID3 ") continue;
                const bool holds_tag = std::any_of(model.tags.begin(), model.tags.end(), [&](const TagInstance& t) { return t.type == TagType::Id3v2InContainer && t.range.offset == c.offset + kChunkHeader; });
                if (!holds_tag) throw Failure(AG4_UNSUPPORTED, "the " + c.id + " chunk holds no readable ID3v2 tag: it is not rewritten", static_cast<int64_t>(c.offset));
            }
            throw Failure(AG4_INTERNAL, "the id3 chunks and the id3 tags of the model do not agree");
        }
        Id3v2Built built = build_id3(nullptr, *fresh.id3);
        if (built.frames.empty())
            plan.infos.push_back("the new ID3v2 tag holds no frame: it was not written");
        else
            new_id3 = std::move(built);
    }

    // ---- the tags inside the form: one window each (P6), or an insertion
    std::vector<Window> windows;
    bool info_placed = !new_info, id3_placed = !new_id3;   // a new tag that stays empty is placed already
    bool info_removed = false, id3_removed = false;
    size_t info_stays = 0;
    for (const TagInstance& t : model.tags) {
        const TagEdit* e = edits.find(t.id);
        const size_t index = chunk_holding(form, t.range);
        if (index == kNone) {
            if (e && !is_edge_tag(regions, form, t)) throw Failure(AG4_INTERNAL, "an edit names a tag that lies neither in the form nor around it");
            continue;
        }
        const bool is_info = t.type == TagType::RiffInfo, is_id3 = t.type == TagType::Id3v2InContainer;
        const bool is_payload = t.type == TagType::RiffBext || t.type == TagType::RiffCart || t.type == TagType::RiffDisp;
        if (edits.dropped(t.id)) continue;   // the seam's (above)
        if (e && edits.seam(*e)) {
            info_stays += is_info ? 1 : 0;
            continue;
        }
        if (!is_info && !is_id3 && !is_payload) {
            if (e && (e->removed || !e->changes.empty())) throw Failure(AG4_INTERNAL, "a change of a tag of the form this planner does not write");
            continue;
        }
        if (!e) {
            info_stays += is_info ? 1 : 0;
            continue;
        }
        if (e->removed) {
            if (is_info && !info_removed) {   // P8: the new list takes the place of the first one that goes
                info_removed = true;
                if (!info_placed) {
                    windows.push_back(wav_replace_window(form, index, new_info->chunk, max_padding, option_padding, "the new INFO list"));
                    info_placed = true;
                    continue;
                }
            } else if (is_id3 && !id3_removed) {
                id3_removed = true;
                if (!id3_placed) {
                    windows.push_back(wav_id3_window(form, index, *new_id3, max_padding, id3_options.padding));
                    id3_placed = true;
                    continue;
                }
            }
            windows.push_back(wav_removal_window(form, index, max_padding, "ag4_remove_tag"));
            if (t.type == TagType::RiffBext) plan.warnings.push_back("the file is no Broadcast Wave file any more");
            continue;
        }
        if (e->changes.empty()) {   // an entry without changes copies the tag
            info_stays += is_info ? 1 : 0;
            continue;
        }
        if (is_payload) throw Failure(AG4_INTERNAL, "a change of a tag of the form this planner does not write");   // the API refuses it before (P11)
        if (is_info) {
            ++info_stays;
            if (t.damaged) throw Failure(AG4_UNSUPPORTED, "the INFO list is damaged: it is not rewritten", static_cast<int64_t>(t.range.offset));
            InfoChangesBuilt built = build_info(&t, *e);
            if (built.unchanged) {
                plan.infos.push_back("the changes leave the subchunks of the INFO list as they are: the list was copied");
            } else if (built.chunk.empty()) {   // N2
                --info_stays;
                windows.push_back(wav_removal_window(form, index, max_padding, "the INFO list holds no subchunk after the changes"));
                plan.infos.push_back("the INFO list holds no subchunk after the changes: it was removed");
            } else {
                windows.push_back(wav_replace_window(form, index, built.chunk, max_padding, option_padding, "the new INFO list"));
            }
        } else {
            if (t.damaged) throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag in the " + form.chunks[index].id + " chunk is damaged: it is not rewritten", static_cast<int64_t>(t.range.offset));
            const Id3v2Built built = build_id3(&t, *e);
            if (built.unchanged) {   // rule 13
                plan.infos.push_back("the changes leave the frames of the ID3v2 tag as they are: the tag was copied");
            } else if (built.frames.empty()) {   // N2
                windows.push_back(wav_removal_window(form, index, max_padding, "the ID3v2 tag holds no frame after the changes"));
                plan.infos.push_back("the ID3v2 tag holds no frame after the changes: the chunk was removed");
            } else {
                info_bytes_behind_tag(plan, src, form.chunks[index], t);   // E4
                windows.push_back(wav_id3_window(form, index, built, max_padding, id3_options.padding));
            }
        }
    }
    // a new list or chunk beside one that stays is the API's refusal (P8, Q8)
    if (new_info && !info_placed && info_stays > 0) throw Failure(AG4_INTERNAL, "a new INFO list beside one that stays");
    if (new_id3 && !id3_placed && std::any_of(model.tags.begin(), model.tags.end(), [](const TagInstance& t) { return t.type == TagType::Id3v2InContainer; }))
        throw Failure(AG4_INTERNAL, "a new id3 chunk beside one that stays");

    // the insertions in front of the wave data (P9): INFO first, then the `id3 ` chunk
    std::vector<Step> inserts = std::move(info_inserts);
    if (new_info && !info_placed)
        for (Step& s : emit_pieces({wave_offset, 0}, {Piece{with_room(new_info->chunk, option_padding, form.order), RangeKind::Tag}})) inserts.push_back(std::move(s));
    for (Step& s : id3_inserts) inserts.push_back(std::move(s));
    if (new_id3 && !id3_placed) {
        uint64_t total = 0;
        if (!checked_add(id3v2_min_size(*new_id3), id3_options.padding, total)) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag with its padding is too large");
        for (Step& s : emit_pieces({wave_offset, 0}, id3_chunk_pieces("id3 ", finish_id3v2_tag(*new_id3, total), form.order))) inserts.push_back(std::move(s));
    }

    // the windows: InPlaceOnly names the reason of the last one that has no in-place layout.  A set of general fields alone passes those of the seam in the field
    // path's order (INFO, id3); a set with changes per tag all of them in file order.
    if (per_tag) {
        for (Window& w : seam_windows) windows.push_back(std::move(w));
        std::sort(windows.begin(), windows.end(), [](const Window& a, const Window& b) { return a.first < b.first; });
    } else {
        for (Window& w : windows) seam_windows.push_back(std::move(w));
        windows = std::move(seam_windows);
    }
    if (!copy_form) plan.warnings.insert(plan.warnings.end(), edits.late_warnings.begin(), edits.late_warnings.end());   // E3, F3, G2 (P3)

    // ---- the steps in file order: the form from the layout, the tags around it from the planner of step 4a
    std::optional<Bytes> new_ape = new_ape_tag(plan, model, src, edits, config);
    const uint64_t ape_at = new_ape_offset(regions, plan.old_size);
    EdgeTagState state;
    bool rebuild = false;
    for (const LayoutNode& n : regions) {
        if (new_ape && n.range.offset == ape_at) {
            plan.steps.push_back(emit_step({ape_at, 0}, RangeKind::Tag, std::move(*new_ape)));
            new_ape.reset();
        }
        if (&n == form.node) {
            if (copy_form) {   // the field path writes nothing into the form
                plan.steps.push_back(copy_step(n.range, kind_of(model, n)));
                continue;
            }
            WavFormSteps laid = lay_out_wav(model, src, form, windows, inserts, plan.steps.size(), strategy);
            rebuild = laid.rebuild;
            for (Step& s : laid.steps) plan.steps.push_back(std::move(s));
            for (PatchField& p : laid.patches) plan.patches.push_back(std::move(p));
            continue;
        }
        const RangeKind kind = kind_of(model, n);
        if (front_bytes && front_s.tag && n.range.offset == front_s.tag->range.offset && n.range.length == front_s.tag->range.length)
            plan.steps.push_back(emit_step(n.range, RangeKind::Tag, std::move(*front_bytes)));   // the primary of the seam (K1b)
        else if (!edge_tag_steps(plan, model, src, n, edits, config, kind, state))
            plan.steps.push_back(copy_step(n.range, kind));
        if (is_tag_node(n)) tell_region(plan, edits, n.range.offset);
    }
    if (new_ape) plan.steps.push_back(emit_step({plan.old_size, 0}, RangeKind::Tag, std::move(*new_ape)));
    const bool id3v1_comes = new_id3v1_steps(plan, edits, config);
    finish_edge_tags(plan, state, id3v1_comes);
    if (copy_form) plan.warnings.insert(plan.warnings.end(), edits.late_warnings.begin(), edits.late_warnings.end());

    if (!per_tag) {   // P8: a set of general fields alone keeps the field path's mode and its checks (no check B)
        decide_mode(plan, strategy);
        return plan;
    }
    check_tags_at_end(plan, model, src, limits, form.node->range.end());   // check B from the end of the form (P13)
    warn_still_read(plan, model, src, edits.removed_fields, config);
    plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() && !rebuild ? PlanMode::InPlace : PlanMode::Rebuild;
    if (strategy == WriteStrategy::InPlaceOnly && plan.mode != PlanMode::InPlace)
        throw Failure(AG4_UNSUPPORTED, "the changes cannot be written in place (WriteStrategy InPlaceOnly)");
    return plan;
}

}  // namespace ag4
