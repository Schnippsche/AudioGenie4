// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/aiff_tag_plan.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "tags/aiff_text_write.hpp"
#include "tags/id3v2_write.hpp"
#include "write/aiff_layout.hpp"
#include "write/aiff_plan.hpp"
#include "write/around_audio_plan.hpp"
#include "write/iff_plan.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/plan_regions.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

using namespace iff;

constexpr ChunkOrder kOrder = ChunkOrder::Big;

bool is_id3_chunk(const std::string& id) { return id == "ID3 " || id == "id3 "; }

// The new tags of the set: a run and an ID3 chunk, at most one of each (P7, Q8).  Every other type is refused by the API before.
struct NewTags {
    const TagEdit* text = nullptr;
    const TagEdit* id3 = nullptr;
};

// The caller's new tags (with the batches the resolver placed in them); the tags the resolver makes are the seam's.
NewTags new_tags(const ResolvedEdits& edits) {
    NewTags out;
    for (const TagEdit* tag : edits.tags()) {
        const TagEdit& e = *tag;
        if (e.new_type == TagType::None || edits.seam(e)) continue;
        if (e.new_type == TagType::Id3v1 || is_ape(e.new_type)) continue;   // behind the form (A2): around_audio_plan.hpp
        const bool is_text = e.new_type == TagType::AiffText;
        if (!is_text && e.new_type != TagType::Id3v2_3 && e.new_type != TagType::Id3v2_4 && e.new_type != TagType::Id3v2InContainer)
            throw Failure(AG4_INTERNAL, "a new tag of this type cannot be created in an AIFF file");
        const TagEdit*& slot = is_text ? out.text : out.id3;
        if (slot) throw Failure(AG4_INTERNAL, is_text ? "more than one new run of text chunks" : "more than one new ID3 chunk");
        slot = &e;
    }
    return out;
}

// The tag at the end of the file or in front of the form that a region of the layout is, by its range.
bool is_edge_tag(const std::vector<LayoutNode>& regions, const AiffForm& form, const TagInstance& t) {
    return std::any_of(regions.begin(), regions.end(), [&](const LayoutNode& n) { return &n != form.node && is_tag_node(n) && n.range.offset == t.range.offset && n.range.length == t.range.length; });
}

bool in_form(const AiffForm& form, const TagInstance& t) { return t.range.offset >= form.node->range.offset && t.range.end() <= form.node->range.end(); }

// The ID3 chunk whose payload holds the tag, or kNone.
size_t id3_chunk_of(const AiffForm& form, const TagInstance& t) {
    for (size_t i = 0; i < form.chunks.size(); ++i) {
        const IffChunk& c = form.chunks[i];
        if (is_id3_chunk(c.id) && t.range.offset >= c.offset + kChunkHeader && t.range.end() <= c.whole.end()) return i;
    }
    return kNone;
}

// P4: one chunk of the planned form as the reader walks it.  A copied chunk keeps its offset in the file as read; a written one belongs to the tag whose
// window or insertion writes it.
struct Planned {
    std::string id;
    bool written = false;
    bool further = false;   // a copied further chunk (in no run as read)
    uint64_t offset = 0;    // a copied chunk: its offset as read
    uint64_t owner = 0;     // the tag of the run it belongs to (0: none)
};

// The windows of the form and what each writes for P4: the text chunk IDs of the new bytes and the tag they belong to.
struct PlannedWindow {
    Window window;
    std::vector<std::string> ids;
    uint64_t owner = 0;
};

// P4 on the planned form (see the header comment).  Throws the refusals; adds the warnings of Q14.
void check_once_chunks(WritePlan& plan, const AiffForm& form, const AiffTextChunks& text, const std::vector<uint64_t>& run_owner,
                       const std::vector<PlannedWindow>& windows, const std::vector<std::string>& inserted, uint64_t inserted_owner) {
    std::vector<uint64_t> owner_of(form.chunks.size(), 0);
    for (size_t r = 0; r < text.runs.size(); ++r)
        for (size_t i = text.runs[r].first; i <= text.runs[r].last; ++i) owner_of[i] = run_owner[r];
    std::vector<const PlannedWindow*> starts(form.chunks.size(), nullptr);
    for (const PlannedWindow& w : windows) starts[w.window.first] = &w;

    std::vector<Planned> planned;
    const auto put_inserted = [&] {
        for (const std::string& id : inserted) planned.push_back(Planned{id, true, false, 0, inserted_owner});
    };
    for (size_t i = 0; i < form.chunks.size(); ++i) {
        if (i == form.ssnd) put_inserted();
        if (const PlannedWindow* w = starts[i]) {
            for (const std::string& id : w->ids) planned.push_back(Planned{id, true, false, 0, w->owner});
            i = w->window.last;
            continue;
        }
        const bool further = std::find(text.further.begin(), text.further.end(), i) != text.further.end();
        planned.push_back(Planned{form.chunks[i].id, false, further, form.chunks[i].offset, owner_of[i]});
    }
    if (form.ssnd == kNone) put_inserted();

    std::map<std::string, const Planned*> first;
    for (const Planned& e : planned) {
        if (!aiff_is_once_id(e.id)) continue;
        const std::string shown = aiff_shown_id(e.id);
        const auto found = first.find(e.id);
        if (found == first.end()) {
            first.emplace(e.id, &e);
            if (e.further)   // Q14: the layout keeps it apart as a run of its own (lay_out_aiff with keep_runs_apart)
                plan.warnings.push_back("the further " + shown + " chunk at offset " + std::to_string(e.offset) + " in the file as read will be read as a run of its own");
            continue;
        }
        const Planned& f = *found->second;
        if (!e.written && e.further) continue;   // a further chunk stays a further chunk, as in the file
        if (e.written) {
            if (!f.written && f.further)
                throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the text chunks would not read back as written: the " + shown + " chunk at offset " + std::to_string(f.offset) + " in the file as read would be read first");
            if (f.owner != e.owner)
                throw Failure(AG4_UNSUPPORTED, "the " + shown + " chunk is in another run of text chunks (the tag " + std::to_string(f.owner) + "): change it there");
            // two of one ID in the new bytes of one run: the codec writes at most one, so this is a guard that names the run, never Internal
            throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the text chunks would not read back as written: the run of the tag " + std::to_string(e.owner) + " holds two " + shown + " chunks");
        }
        // e is the first of its ID as read and is copied: a chunk written in front of it in another run would take its place
        if (f.written) throw Failure(AG4_UNSUPPORTED, "the " + shown + " chunk is in another run of text chunks (the tag " + std::to_string(e.owner) + "): change it there");
    }
}

// The chunk IDs of whole chunks laid out one behind the other (each with its pad byte), for P4.
std::vector<std::string> chunk_ids(const Bytes& b) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at + kChunkHeader <= b.size()) {
        out.push_back(id_of(b, at));
        const uint64_t size = int_at(b, at + 4, 4, kOrder);
        at += static_cast<size_t>(kChunkHeader + size + (size & 1u));
    }
    return out;
}

// The tags of the seam (step 6d, P2): the tags only the resolver changes, built by the field path's codecs and laid out by its rules.
struct SeamTag {
    const TagEdit* edit = nullptr;          // nullptr: none
    const TagInstance* tag = nullptr;       // nullptr: a tag the resolver makes
    size_t index = kNone;                   // the chunk of the form
    bool dropped = false;                   // SecondaryTags Remove: the field path's removal (aiff_drop_window)
};

}  // namespace

WritePlan plan_aiff_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config, uint32_t comment_stamp) {
    return plan_aiff_tags(model, src, resolve_aiff(model, src, edits, config), config, comment_stamp);
}

WritePlan plan_aiff_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config, uint32_t comment_stamp) {
    WritePlan plan;
    plan.old_size = src.size();
    const std::vector<LayoutNode>& regions = regions_of(model, plan.old_size);
    const AiffForm form = read_aiff_form(regions, src);
    const AiffTextChunks text = aiff_text_runs(form);
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const Limits limits = config.limits();
    const uint64_t max_padding = static_cast<uint64_t>(config.get_int(AG4_OPT_MAX_PADDING));
    const uint64_t option_padding = static_cast<uint64_t>(config.get_int(AG4_OPT_PADDING_RIFF));
    const Id3v2WriteOptions field_options = id3_write_options(config);   // the field path's: not strict
    Id3v2WriteOptions id3_options = field_options;
    id3_options.strict = true;   // rule 2: what would be cut is refused
    const bool per_tag = edits.per_tag();   // P8: without a change per tag the set is one of general fields alone, with the field path's checks and mode
    plan.warnings = edits.warnings;   // P3: the resolver's messages come first
    plan.infos = edits.infos;
    const bool text_work = edits.aiff_text.change || edits.aiff_text.remove;
    if (!per_tag && !edits.has_batches() && edits.drops.empty() && !edits.copy_form && !text_work && !edits.caller().segments().empty()) {
        // general fields that write nothing: the field path copies the file (the tags around the form too)
        for (const LayoutNode& n : regions) plan.steps.push_back(copy_step(n.range, kind_of(model, n)));
        decide_mode(plan, strategy);
        return plan;
    }
    const bool copy_form = edits.copy_form && !per_tag;

    // ---- the model: every AiffText tag is a run as the reader groups them (a reader invariant, as in the field path)
    std::vector<const TagInstance*> run_tag(text.runs.size(), nullptr);
    size_t texts = 0;
    for (const TagInstance& t : model.tags) {
        if (t.type != TagType::AiffText) continue;
        ++texts;
        const auto r = std::find_if(text.runs.begin(), text.runs.end(), [&](const AiffRun& x) { return form.chunks[x.first].offset == t.range.offset; });
        if (r == text.runs.end()) throw Failure(AG4_INTERNAL, "a text tag of the model is not a run of text chunks");
        run_tag[static_cast<size_t>(r - text.runs.begin())] = &t;
    }
    if (texts != text.runs.size()) throw Failure(AG4_INTERNAL, "the text chunks and the text tags of the model do not agree");
    std::vector<uint64_t> run_owner(text.runs.size(), 0);
    for (size_t r = 0; r < text.runs.size(); ++r) run_owner[r] = run_tag[r]->id;
    for (const TagEdit& e : edits.caller().tags())
        if (e.new_type == TagType::None && std::none_of(model.tags.begin(), model.tags.end(), [&](const TagInstance& t) { return t.id == e.tag_id; }))
            throw Failure(AG4_INTERNAL, "an edit names a tag that lies neither in the form nor around it");

    // ---- the runs: those the set removes per tag (gone), those it changes per tag (replayed with the batches the resolver placed in them), and those only the
    // resolver changes (the seam: the field path's change of the text)
    std::vector<bool> gone(form.chunks.size(), false);
    std::vector<const TagEdit*> run_entry(text.runs.size(), nullptr);
    size_t first_live = kNone;   // the first run the set leaves: the field path appends to it
    for (size_t r = 0; r < text.runs.size(); ++r) {
        const TagEdit* e = edits.caller_entry(run_tag[r]->id) ? edits.find(run_tag[r]->id) : nullptr;
        run_entry[r] = e;
        if (e && e->removed) {
            for (size_t i = text.runs[r].first; i <= text.runs[r].last; ++i) gone[i] = true;
            continue;
        }
        if (first_live == kNone) first_live = r;
    }

    // ---- the seam (P2): the tags only the resolver changes, in the field path's order: the front primary, the ID3 chunk as the primary, the text (the runs,
    // then the further chunks), the ID3 chunk as a secondary.  A tag with a change per tag is replayed below by the rules per tag.
    SeamTag front_s, id3_s;
    const TagEdit* seam_run = nullptr;   // a new run of the resolver
    for (const TagInstance& t : model.tags) {
        if (t.type == TagType::AiffText) continue;   // the runs: above
        const TagEdit* e = edits.find(t.id);
        const bool dropped = edits.dropped(t.id);
        if (!dropped && !(e && edits.seam(*e))) continue;
        if (t.type == TagType::Id3v2InContainer && in_form(form, t)) id3_s = SeamTag{e, &t, id3_chunk_of(form, t), dropped};
        else if (is_id3v2(t.type) && t.position == TagPosition::Start && !in_form(form, t) && !dropped) front_s = SeamTag{e, &t, kNone, false};
        // the ID3v1 tag behind the form: edge_tag_steps
    }
    for (const TagEdit* tag : edits.tags())
        if (tag->new_type != TagType::None && edits.seam(*tag)) {
            if (tag->new_type == TagType::AiffText) seam_run = tag;
            else id3_s = SeamTag{tag, nullptr, kNone, false};
        }
    std::vector<PlannedWindow> seam_windows;   // in the field path's order: InPlaceOnly names the reason of the last one that has no in-place layout
    std::vector<Step> text_inserts, id3_inserts;
    std::vector<std::string> seam_run_ids;
    const auto drop = [&](size_t first, size_t last, const std::string& why, const std::string& reason) {
        seam_windows.push_back(PlannedWindow{aiff_drop_window(form, first, last, why, reason), {}, 0});
    };
    // the front primary: built first (its InPlaceOnly refusal comes before the secondaries, as in the field path), laid out at its region
    std::optional<Bytes> front_bytes;
    if (front_s.edit) {
        const ResolvedBatch& b = seam_batch(*front_s.edit);
        const Id3v2Built built = build_taken_id3v2(front_s.tag, src, b.taken, b.edits, field_options);
        plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        front_bytes = finish_front_tag(built, front_s.tag->range.length, field_options.padding, max_padding, strategy);
    }
    // the ID3 chunk as the primary: built before the text, laid out behind it
    std::optional<Id3v2Built> id3_primary;
    if (id3_s.edit && seam_batch(*id3_s.edit).role == BatchRole::Primary) {
        const ResolvedBatch& b = seam_batch(*id3_s.edit);
        id3_primary = build_taken_id3v2(id3_s.tag, src, b.taken, b.edits, field_options);
        plan.warnings.insert(plan.warnings.end(), id3_primary->warnings.begin(), id3_primary->warnings.end());
    }
    // the text: the field path's change, applied to the runs of the seam as apply_change did (D1, "the same bytes change nothing"); its refusals come here, in
    // run order (a damaged run, a run above MaxTagSize + 4096, a COMT whose first comment cannot be read)
    const auto refuse_damaged = [&](size_t r) {
        if (run_tag[r]->damaged) throw Failure(AG4_UNSUPPORTED, "the text chunks are damaged: they are not rewritten", static_cast<int64_t>(run_tag[r]->range.offset));
    };
    if (edits.aiff_text.change) {
        const AiffTextChange change = aiff_change_text(form, text, gone, src, edits.aiff_text.edits, edits.aiff_text.keep_unfit);
        if (first_live != kNone) {
            plan.warnings.insert(plan.warnings.end(), change.warnings.begin(), change.warnings.end());
            plan.infos.insert(plan.infos.end(), change.infos.begin(), change.infos.end());
            for (size_t r = 0; r < text.runs.size(); ++r) {
                if (gone[text.runs[r].first] || run_entry[r]) continue;   // removed per tag, or replayed with the batches of the resolver (below)
                const AiffRun run = text.runs[r];
                const Bytes appended = r == first_live ? change.appended : Bytes();
                bool changed = !appended.empty();
                for (size_t i = run.first; i <= run.last; ++i) changed = changed || change.chunk[i].has_value();
                if (!changed) continue;
                refuse_damaged(r);
                const ByteRange old{form.chunks[run.first].whole.offset, form.chunks[run.last].whole.end() - form.chunks[run.first].whole.offset};
                // the bound of the reader is per chunk and the verifier sees only what is emitted: the size of a run is checked before it is read into memory
                if (old.length > limits.max_tag_size + 4096)
                    throw Failure(AG4_LIMIT_EXCEEDED, "the run of text chunks of " + std::to_string(old.length) + " bytes is above MaxTagSize + 4096: it is not rewritten", static_cast<int64_t>(old.offset));
                Bytes bytes;
                for (size_t i = run.first; i <= run.last; ++i) {
                    const IffChunk& c = form.chunks[i];
                    const Bytes piece = change.chunk[i] ? *change.chunk[i] : read_exact(src, c.whole.offset, static_cast<size_t>(c.whole.length));
                    bytes.insert(bytes.end(), piece.begin(), piece.end());
                    if (!change.chunk[i] && c.whole.length % 2 != 0) bytes.push_back(std::byte{0});   // the last chunk of the form without its pad byte
                }
                bytes.insert(bytes.end(), appended.begin(), appended.end());
                if (bytes.empty()) {
                    drop(run.first, run.last, "a run of text chunks that loses its last chunk is removed: it cannot be written in place", "the run of text chunks lost its last chunk");
                    continue;
                }
                // the same bytes change nothing; a last chunk without its pad byte stays without it
                const Bytes stored = read_exact(src, old.offset, static_cast<size_t>(old.length));
                if (bytes.size() >= stored.size() && bytes.size() - stored.size() == old.length % 2 && std::equal(stored.begin(), stored.end(), bytes.begin())) continue;
                seam_windows.push_back(PlannedWindow{aiff_replace_window(form, run.first, run.last, bytes, max_padding, option_padding, "the new text chunks"), chunk_ids(bytes),
                                                     run_tag[r]->id});
            }
        } else {
            // no run is left: the appended chunks are a new run (the field path tells no warning of it: both new, the ID3 chunk holds what the text cannot)
            plan.infos.insert(plan.infos.end(), change.infos.begin(), change.infos.end());
            if (seam_run && !change.appended.empty()) {
                text_inserts.push_back(emit_step({0, 0}, RangeKind::Tag, with_room(change.appended, option_padding, kOrder)));   // the range is set in the layout
                seam_run_ids = chunk_ids(change.appended);
            }
        }
        for (const size_t i : text.further)
            if (change.chunk[i]) drop(i, i, "a further text chunk is dropped: it cannot be written in place", "a further text chunk");
    }
    if (edits.aiff_text.remove) {   // B2: every run of the seam and every further chunk
        for (size_t r = 0; r < text.runs.size(); ++r) {
            if (gone[text.runs[r].first] || run_entry[r]) continue;   // removed per tag, or left by P5 (the resolver's info)
            refuse_damaged(r);
            drop(text.runs[r].first, text.runs[r].last, "the text chunks are removed by SecondaryTagPolicy::Remove: they cannot be written in place", "SecondaryTagPolicy::Remove");
        }
        for (const size_t i : text.further) {
            drop(i, i, "the text chunks are removed by SecondaryTagPolicy::Remove: they cannot be written in place", "SecondaryTagPolicy::Remove");
            plan.infos.push_back("a further " + aiff_shown_id(form.chunks[i].id) + " chunk is dropped");
        }
    }
    // the ID3 chunk: always rewritten (E4 for the bytes behind its tag); a new one that would hold no frame is not made (M-b)
    if (id3_s.dropped) {
        drop(id3_s.index, id3_s.index, "the ID3 chunk is removed by SecondaryTagPolicy::Remove: it cannot be written in place", "SecondaryTagPolicy::Remove");
    } else if (id3_s.edit) {
        Id3v2Built built;
        if (id3_primary) {
            built = std::move(*id3_primary);
        } else {   // the sync of a secondary chunk next to a front primary
            built = build_id3v2_frames(id3_s.tag, src, seam_batch(*id3_s.edit).edits, field_options);
            plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        }
        if (id3_s.tag) {
            if (id3_s.index == kNone) throw Failure(AG4_INTERNAL, "an ID3 tag of the model lies in no chunk of the form");
            info_bytes_behind_tag(plan, src, form.chunks[id3_s.index], *id3_s.tag);   // E4
            seam_windows.push_back(PlannedWindow{aiff_id3_window(form, id3_s.index, built, max_padding, field_options.padding), {}, 0});
        } else if (!built.frames.empty()) {   // M-b: a new chunk that would hold no frame is not created
            uint64_t total = 0;
            if (!checked_add(id3v2_min_size(built), field_options.padding, total)) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag with its padding is too large");
            for (Step& s : emit_pieces({0, 0}, id3_chunk_pieces("ID3 ", finish_id3v2_tag(built, total), kOrder))) id3_inserts.push_back(std::move(s));
        }
    }

    const NewTags fresh = new_tags(edits);
    const auto take = [&](const std::vector<std::string>& warnings, const std::vector<std::string>& infos) {
        plan.warnings.insert(plan.warnings.end(), warnings.begin(), warnings.end());
        plan.infos.insert(plan.infos.end(), infos.begin(), infos.end());
    };
    const auto build_id3 = [&](const TagInstance* old, const TagEdit& e) {
        Id3v2WriteOptions o = id3_options;
        if (e.new_type == TagType::Id3v2_3) o.version = 3;
        if (e.new_type == TagType::Id3v2_4) o.version = 4;
        Id3v2Built built = build_id3v2_changes(old, src, e.changes, o);
        take(built.warnings, {});
        return built;
    };

    // ---- the new tags are built first: a removal of the same type in the same set takes them into its window (P7)
    std::optional<AiffTextBuilt> new_run;
    std::optional<Id3v2Built> new_id3;
    if (fresh.text) {
        AiffTextBuilt built = build_aiff_text_changes(nullptr, {}, src, fresh.text->changes, comment_stamp, limits);
        take(built.warnings, built.infos);
        if (built.run.empty())
            plan.infos.push_back("the new text chunks hold no chunk: they were not written");
        else
            new_run = std::move(built);
    }
    if (fresh.id3) {
        // a chunk without a readable tag cannot be told from the tag the caller would create (C2)
        for (const IffChunk& c : form.chunks) {
            if (!is_id3_chunk(c.id)) continue;
            const bool holds_tag = std::any_of(model.tags.begin(), model.tags.end(), [&](const TagInstance& t) { return t.type == TagType::Id3v2InContainer && t.range.offset == c.offset + kChunkHeader; });
            if (!holds_tag) throw Failure(AG4_UNSUPPORTED, "the " + aiff_shown_id(c.id) + " chunk holds no readable ID3v2 tag: a new ID3 chunk is not written", static_cast<int64_t>(c.offset));
        }
        Id3v2Built built = build_id3(nullptr, *fresh.id3);
        if (built.frames.empty())
            plan.infos.push_back("the new ID3v2 tag holds no frame: it was not written");
        else
            new_id3 = std::move(built);
    }

    // ---- the tags inside the form: one window each, or an insertion
    std::vector<PlannedWindow> windows;
    const auto add_window = [&](Window w, std::vector<std::string> ids = {}, uint64_t owner = 0) { windows.push_back(PlannedWindow{std::move(w), std::move(ids), owner}); };
    bool text_placed = !new_run, id3_placed = !new_id3;   // a new tag that stays empty is placed already
    bool text_removed = false, id3_removed = false;
    bool text_stays = false, id3_stays = false;
    for (const TagInstance& t : model.tags) {
        const TagEdit* e = edits.find(t.id);
        if (!in_form(form, t)) {
            if (e && !is_edge_tag(regions, form, t)) throw Failure(AG4_INTERNAL, "an edit names a tag that lies neither in the form nor around it");
            continue;
        }
        if (t.type == TagType::AiffText) {
            const size_t r = static_cast<size_t>(std::find(run_tag.begin(), run_tag.end(), &t) - run_tag.begin());
            const AiffRun run = text.runs[r];
            e = run_entry[r];   // a run of the seam has none (above)
            if (!e || (!e->removed && e->changes.empty())) {   // an entry without changes copies the run
                text_stays = true;
                continue;
            }
            if (e->removed) {
                if (!text_removed) {   // P7: the new run takes the place of the first run that goes
                    text_removed = true;
                    if (!text_placed) {
                        add_window(aiff_replace_window(form, run.first, run.last, new_run->run, max_padding, option_padding, "the new text chunks", aiff_text_behind(form, run.last)),
                                   new_run->ids, fresh.text->tag_id);
                        text_placed = true;
                        continue;
                    }
                }
                add_window(aiff_removal_window(form, run.first, run.last, max_padding, "ag4_remove_tag"));
                continue;
            }
            text_stays = true;
            if (t.damaged) throw Failure(AG4_UNSUPPORTED, "the text chunks are damaged: they can be removed, not changed", static_cast<int64_t>(t.range.offset));
            // P6: the bound of the reader is per chunk and the verifier sees only what is emitted: the run is checked before it is read into memory
            const ByteRange old{form.chunks[run.first].whole.offset, form.chunks[run.last].whole.end() - form.chunks[run.first].whole.offset};
            if (old.length > limits.max_tag_size + 4096)
                throw Failure(AG4_LIMIT_EXCEEDED, "the run of text chunks of " + std::to_string(old.length) + " bytes is above MaxTagSize + 4096: it is not rewritten", static_cast<int64_t>(old.offset));
            std::vector<AiffRunChunk> chunks;
            for (size_t i = run.first; i <= run.last; ++i) chunks.push_back(AiffRunChunk{form.chunks[i].id, form.chunks[i].offset, form.chunks[i].size});
            const AiffTextBuilt built = build_aiff_text_changes(&t, chunks, src, e->changes, comment_stamp, limits);
            take(built.warnings, built.infos);
            if (built.unchanged) {   // rule 13, P2f: the stored run, also one whose last chunk lacks its pad byte (D1)
                plan.infos.push_back("the changes leave the text chunks of the run as they are: the run was copied");
            } else if (built.run.empty()) {   // N2
                text_stays = false;
                add_window(aiff_removal_window(form, run.first, run.last, max_padding, "the run of text chunks holds no chunk after the changes"));
                plan.infos.push_back("the run of text chunks holds no chunk after the changes: it was removed");
            } else {
                add_window(aiff_replace_window(form, run.first, run.last, built.run, max_padding, option_padding, "the new text chunks", aiff_text_behind(form, run.last)), built.ids,
                           t.id);
            }
            continue;
        }
        if (t.type != TagType::Id3v2InContainer) {
            if (e && (e->removed || !e->changes.empty())) throw Failure(AG4_INTERNAL, "a change of a tag of the form this planner does not write (type " + std::to_string(static_cast<int>(t.type)) + ")");
            continue;
        }
        const size_t index = id3_chunk_of(form, t);
        if (index == kNone) throw Failure(AG4_INTERNAL, "an ID3 tag of the model lies in no chunk of the form");
        if (edits.dropped(t.id) || (e && edits.seam(*e))) {   // the seam's (above)
            id3_stays = id3_stays || !edits.dropped(t.id);
            continue;
        }
        if (!e || (!e->removed && e->changes.empty())) {
            id3_stays = true;
            continue;
        }
        if (e->removed) {
            if (!id3_removed) {
                id3_removed = true;
                if (!id3_placed) {   // P7; the chunk keeps the ID it had, as in WAV (P8 of 4b)
                    add_window(aiff_id3_window(form, index, *new_id3, max_padding, id3_options.padding));
                    id3_placed = true;
                    continue;
                }
            }
            add_window(aiff_removal_window(form, index, index, max_padding, "ag4_remove_tag"));
            continue;
        }
        id3_stays = true;
        const std::string shown = aiff_shown_id(form.chunks[index].id);
        if (t.damaged) throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag in the " + shown + " chunk is damaged: it can be removed, not changed", static_cast<int64_t>(t.range.offset));
        const Id3v2Built built = build_id3(&t, *e);
        if (built.unchanged) {   // rule 13
            plan.infos.push_back("the changes leave the frames of the ID3v2 tag as they are: the tag was copied");
        } else if (built.frames.empty()) {   // N2
            id3_stays = false;
            add_window(aiff_removal_window(form, index, index, max_padding, "the ID3v2 tag holds no frame after the changes"));
            plan.infos.push_back("the ID3v2 tag holds no frame after the changes: the chunk was removed");
        } else {
            info_bytes_behind_tag(plan, src, form.chunks[index], t);   // E4
            add_window(aiff_id3_window(form, index, built, max_padding, id3_options.padding));
        }
    }
    // a new run or chunk beside one that stays is the API's refusal (P7, Q8)
    if (new_run && text_stays) throw Failure(AG4_INTERNAL, "a new run of text chunks beside a run that stays");
    if (new_id3 && id3_stays) throw Failure(AG4_INTERNAL, "a new ID3 chunk beside one that stays");

    // the insertions in front of the first SSND (A10, O7): the run first (the seam's or the caller's), then the ID3 chunk; the layout puts them in their place
    std::vector<Step> inserts = std::move(text_inserts);
    std::vector<std::string> inserted_ids = seam_run_ids;
    uint64_t inserted_owner = seam_run && !seam_run_ids.empty() ? seam_run->tag_id : 0;
    if (new_run && !text_placed) {
        for (Step& s : emit_pieces({0, 0}, {Piece{with_room(new_run->run, option_padding, kOrder), RangeKind::Tag}})) inserts.push_back(std::move(s));
        inserted_ids = new_run->ids;
        inserted_owner = fresh.text->tag_id;
    }
    for (Step& s : id3_inserts) inserts.push_back(std::move(s));
    if (new_id3 && !id3_placed) {
        uint64_t total = 0;
        if (!checked_add(id3v2_min_size(*new_id3), id3_options.padding, total)) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag with its padding is too large");
        for (Step& s : emit_pieces({0, 0}, id3_chunk_pieces("ID3 ", finish_id3v2_tag(*new_id3, total), kOrder))) inserts.push_back(std::move(s));
    }

    // the windows: InPlaceOnly names the reason of the last one that has no in-place layout.  A set of general fields alone passes those of the seam in the
    // field path's order and has no P4 (the field path had none); a set with changes per tag passes all of them in file order and decides P4 on the planned form.
    if (per_tag) {
        for (PlannedWindow& w : seam_windows) windows.push_back(std::move(w));
        std::sort(windows.begin(), windows.end(), [](const PlannedWindow& a, const PlannedWindow& b) { return a.window.first < b.window.first; });
        check_once_chunks(plan, form, text, run_owner, windows, inserted_ids, inserted_owner);   // P4, before a layout refusal can hide it
    } else {
        for (PlannedWindow& w : windows) seam_windows.push_back(std::move(w));
        windows = std::move(seam_windows);
    }
    std::vector<Window> laid_windows;
    for (const PlannedWindow& w : windows) laid_windows.push_back(w.window);
    if (!copy_form) plan.warnings.insert(plan.warnings.end(), edits.late_warnings.begin(), edits.late_warnings.end());   // E3, F3, G2 (P3)

    // ---- the steps in file order: the form from the layout (P5 on the planned form, also for a set of general fields alone since 6d: the runs keep their
    // boundaries), the tags around it from the planner of step 4a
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
            AiffFormSteps laid = lay_out_aiff(model, src, form, laid_windows, inserts, plan.steps.size(), strategy, true);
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
    check_tags_at_end(plan, model, src, limits, form.node->range.end());   // check B from the end of the form (Q6)
    warn_still_read(plan, model, src, edits.removed_fields, config);

    plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() && !rebuild ? PlanMode::InPlace : PlanMode::Rebuild;
    if (strategy == WriteStrategy::InPlaceOnly && plan.mode != PlanMode::InPlace)
        throw Failure(AG4_UNSUPPORTED, "the changes cannot be written in place (WriteStrategy InPlaceOnly)");
    return plan;
}

}  // namespace ag4
