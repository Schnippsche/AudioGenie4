// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/around_audio_plan.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "formats/aac_reader.hpp"
#include "formats/aiff_reader.hpp"
#include "formats/ape_audio_reader.hpp"
#include "formats/asf_reader.hpp"
#include "formats/flac_reader.hpp"
#include "formats/mp4_reader.hpp"
#include "formats/mpeg_reader.hpp"
#include "formats/ogg_reader.hpp"
#include "formats/wav_reader.hpp"
#include "formats/musepack_reader.hpp"
#include "formats/tta_reader.hpp"
#include "formats/wavpack_reader.hpp"
#include "tags/ape_write.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"
#include "tags/id3v1_write.hpp"
#include "tags/id3v2_write.hpp"
#include "write/plan_regions.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace ag4 {
namespace {

// The field edits of a tag, in order; the ID3v1 calls of Task 5 arrive as field edits too.  An added picture is refused (P18 of the pictures plan: the API
// refuses it, and a picture cannot be dropped silently).
EditSet field_edits(const TagEdit& e) {
    if (adds_picture(&e)) throw Failure(AG4_INTERNAL, "a picture cannot be written into this tag");
    EditSet out;
    for (const TagChange& c : e.changes) {
        if (std::holds_alternative<ResolvedBatch>(c)) throw Failure(AG4_INTERNAL, "a batch of general fields in a tag of changes per tag alone");   // build_id3v1_changes takes those
        if (const FieldEdit* f = std::get_if<FieldEdit>(&c)) {
            const Field field = f->field == Field::Date ? Field::Year : f->field;   // one slot: the later call decides, and an edit that is replaced keeps its place in the list
            if (f->value) out.set(field, *f->value);
            else out.remove(field);
        }
    }
    return out;
}

// The options of a tag written per tag: as in plan_mpeg_save, and what would be cut is refused.
Id3v2WriteOptions id3v2_options(const ConfigValues& config) {
    Id3v2WriteOptions o;
    o.version = static_cast<uint8_t>(config.get_int(AG4_OPT_ID3V2_VERSION));
    o.encoding = config.get_enum<Id3v2Encoding>(AG4_OPT_ID3V2_ENCODING);
    o.padding = static_cast<uint64_t>(config.get_int(AG4_OPT_PADDING_ID3V2));
    o.strict = true;
    return o;
}

// The text of the first warning that is not the one about a stale continuation of TAG+ (that one is no change of the value).
std::string first_value_warning(const std::vector<std::string>& warnings) {
    for (const std::string& w : warnings)
        if (w.find("enhanced tag") == std::string::npos) return w;
    return warnings.front();
}

// Whether the entry holds a batch of the resolver.
bool has_batch(const TagEdit& e) noexcept {
    return std::any_of(e.changes.begin(), e.changes.end(), [](const TagChange& c) { return std::holds_alternative<ResolvedBatch>(c); });
}

// The 128 bytes of an ID3v1 tag after the changes of a mixed entry (step 6, 6b.3), in call order over the old bytes (128, or 355 with TAG+; none for a new
// tag): a run of field edits per tag is refused where build_id3v1 would change the value (rule 2; as field_edits: Year and Date one slot, the later call
// wins); a batch of the resolver is the field path's sync, cut with warnings.  Each step starts from the bytes the one before it left.  The stale
// continuations of TAG+ of every step are cleared.  A warning of a batch about a slot that a later change writes again is not told: the value it names is
// not in the tag (a warning names its slot: "ID3v1 <field>: ...", Year and Date one slot).
Id3v1Built build_id3v1_changes(std::span<const std::byte> old, const std::vector<TagChange>& changes, TextFallback fallback) {
    constexpr size_t kTag = 128, kEnhanced = 227;
    std::vector<std::byte> plus, now(old.begin(), old.end());
    if (now.size() == kTag + kEnhanced) plus.assign(now.begin(), now.begin() + kEnhanced);
    Id3v1Built out;
    const auto slot = [](std::string name) { return name == field_name(Field::Date) ? std::string(field_name(Field::Year)) : name; };
    struct Told {
        std::string text, slot;
        size_t run = 0;
    };
    std::vector<Told> told;
    std::vector<std::vector<std::string>> slots;   // the slots each run writes
    size_t i = 0;
    while (i < changes.size()) {
        EditSet edits;
        bool cut = false;
        if (const ResolvedBatch* b = std::get_if<ResolvedBatch>(&changes[i])) {
            edits = b->edits;
            cut = true;
            ++i;
        } else {
            for (; i < changes.size() && !std::holds_alternative<ResolvedBatch>(changes[i]); ++i) {
                if (const FieldEdit* f = std::get_if<FieldEdit>(&changes[i])) {
                    const Field field = f->field == Field::Date ? Field::Year : f->field;
                    if (f->value) edits.set(field, *f->value);
                    else edits.remove(field);
                } else if (const ItemChange* c = std::get_if<ItemChange>(&changes[i]); c && c->op == ItemOp::AddPicture && !c->withdrawn) {
                    throw Failure(AG4_INTERNAL, "a picture cannot be written into this tag");
                }
            }
        }
        const Id3v1Built built = build_id3v1(TagInstance{}, now, edits, fallback);
        std::vector<std::string> written;
        for (const FieldEdit& e : edits.edits())
            if (id3v1_field(e.field)) written.push_back(slot(field_name(e.field)));
        slots.push_back(std::move(written));
        for (const std::string& w : built.warnings) {
            const bool stale = w.find("enhanced tag") != std::string::npos;   // told in the infos; no change of the value
            if (!cut && !stale) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, w);
            const bool again = std::any_of(told.begin(), told.end(), [&](const Told& t) { return t.text == w; });
            if (cut && (!stale || !again)) {
                const size_t colon = w.find(':');
                told.push_back({w, w.rfind("ID3v1 ", 0) == 0 && colon != std::string::npos ? slot(w.substr(6, colon - 6)) : std::string(), slots.size() - 1});
            }
        }
        for (const std::string& f : built.stale_continuation)
            if (std::find(out.stale_continuation.begin(), out.stale_continuation.end(), f) == out.stale_continuation.end()) out.stale_continuation.push_back(f);
        out.bytes = built.bytes;
        now = plus;
        now.insert(now.end(), built.bytes.begin(), built.bytes.end());
    }
    for (const Told& t : told) {
        bool overwritten = false;
        for (size_t later = t.run + 1; later < slots.size() && !overwritten; ++later)
            overwritten = std::find(slots[later].begin(), slots[later].end(), t.slot) != slots[later].end();
        if (!overwritten) out.warnings.push_back(t.text);
    }
    if (changes.empty()) out = build_id3v1(TagInstance{}, now, EditSet{}, fallback);
    return out;
}

}  // namespace

void tell_region(WritePlan& plan, const ResolvedEdits& edits, uint64_t offset) {
    for (const ResolvedEdits::RegionInfo& i : edits.region_infos)
        if (i.offset == offset) plan.infos.push_back(i.text);
}

bool adds_picture(const TagEdit* e) noexcept {
    if (!e) return false;
    return std::any_of(e->changes.begin(), e->changes.end(), [](const TagChange& change) {
        const ItemChange* c = std::get_if<ItemChange>(&change);
        return c && c->op == ItemOp::AddPicture && !c->withdrawn;
    });
}

namespace {

// The bytes of an ID3v2 tag that the save drops although they are neither frames nor zero padding: the size field of the tag is too large and holds the first
// bytes of the audio, or an old tool wrote filler text.  A warning, no refusal (owner, 2026-12-24).  `removed`: the whole tag goes; a tag that is written anew
// has the warning of the bytes at TagInstance::invalid_tail from the codec.
void warn_bytes_behind_frames(WritePlan& plan, const TagInstance& tag, const ByteSource& src, bool removed) {
    const std::optional<uint64_t> start = tag.padding_start ? tag.padding_start : removed ? tag.invalid_tail : std::nullopt;
    if (!is_id3v2(tag.type) || !start) return;
    uint64_t end = tag.range.end();
    const Chunk head = read_chunk(src, tag.range.offset, 10);
    if (tag.version_major == 4 && head.data.size() == 10 && (head.data[5] & std::byte{0x10}) != std::byte{0} && end >= *start + 10) end -= 10;   // the footer
    for (uint64_t at = *start; at < end;) {
        const Chunk c = read_chunk(src, at, static_cast<size_t>(std::min<uint64_t>(end - at, 65536)));
        if (c.data.empty()) return;
        const auto first = std::find_if(c.data.begin(), c.data.end(), [](std::byte b) { return b != std::byte{0}; });
        at += static_cast<uint64_t>(first - c.data.begin());
        if (first == c.data.end()) continue;
        plan.warnings.push_back("ID3v2 tag: " + std::to_string(end - at) + " bytes behind the last frame (from offset " + std::to_string(at) +
                                ") are no padding and were dropped: they may be audio, if the size in the tag is too large");
        return;
    }
}

}  // namespace

bool edge_tag_steps(WritePlan& plan, const FileModel& model, const ByteSource& src, const LayoutNode& n, const TagEdits& edits, const ConfigValues& config,
                    RangeKind copy_kind, EdgeTagState& state) {
    return edge_tag_steps(plan, model, src, n, ResolvedEdits(edits), config, copy_kind, state);
}

bool edge_tag_steps(WritePlan& plan, const FileModel& model, const ByteSource& src, const LayoutNode& n, const ResolvedEdits& edits, const ConfigValues& config,
                    RangeKind copy_kind, EdgeTagState& state) {
    if (!is_tag_node(n)) return false;
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const auto fallback = config.get_enum<TextFallback>(AG4_OPT_TEXT_FALLBACK);
    const uint64_t max_padding = static_cast<uint64_t>(config.get_int(AG4_OPT_MAX_PADDING));
    const Id3v2WriteOptions options = id3v2_options(config);
    const Limits limits = config.limits();

    const TagInstance* t = tag_at(model, n.range);
    if (t && edits.dropped(t->id)) {   // SecondaryTags Remove (the resolver): the field path's Removed step
        plan.steps.push_back(removed_step(n.range, RangeKind::Tag, "SecondaryTagPolicy::Remove"));
        state.id3v1_goes = state.id3v1_goes || t->type == TagType::Id3v1;
        return true;
    }
    const TagEdit* e = t ? edits.find(t->id) : nullptr;
    if (e && e->removed) {
        warn_bytes_behind_frames(plan, *t, src, true);
        plan.steps.push_back(removed_step(n.range, RangeKind::Tag, "ag4_remove_tag"));
        state.id3v1_goes = state.id3v1_goes || t->type == TagType::Id3v1;
        return true;
    }
    const bool changed = e && !e->changes.empty();   // an entry without changes copies the tag
    if (changed && t->type == TagType::Id3v1 && edits.seam(*e)) {   // the field path's sync: cut with warnings
        id3v1_steps(plan, *t, src, seam_edits(*e), fallback);
        return true;
    }
    if (changed && t->type == TagType::Id3v1 && has_batch(*e)) {   // a mixed tag: each change by the rules of its origin
        id3v1_steps(plan, *t, src, [&](std::span<const std::byte> old) { return build_id3v1_changes(old, e->changes, fallback); });
        return true;
    }
    if (changed && t->type == TagType::Id3v1) {
        // Rule 2: what build_id3v1 reports is a change the caller did not ask for, except the clearing of a stale continuation of TAG+
        // (one info and one warning each in id3v1_steps): that one is done and told in the infos.
        WritePlan local;
        id3v1_steps(local, *t, src, field_edits(*e), fallback);
        if (local.warnings.size() > local.infos.size()) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, first_value_warning(local.warnings));
        plan.steps.insert(plan.steps.end(), std::make_move_iterator(local.steps.begin()), std::make_move_iterator(local.steps.end()));
        plan.infos.insert(plan.infos.end(), local.infos.begin(), local.infos.end());
        return true;
    }
    if (changed && is_id3v2(t->type) && edits.seam(*e) && t->position != TagPosition::End) {   // the primary of the field path: non-strict, always written, an emptied tag as padding
        Id3v2WriteOptions loose = options;
        loose.strict = false;
        const Id3v2Built built = build_id3v2_frames(t, src, seam_edits(*e), loose);
        plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        warn_bytes_behind_frames(plan, *t, src, false);
        plan.steps.push_back(emit_step(n.range, RangeKind::Tag, finish_front_tag(built, t->range.length, options.padding, max_padding, strategy)));
        return true;
    }
    if (changed && is_id3v2(t->type)) {
        const Id3v2Built built = build_id3v2_changes(t, src, e->changes, options);
        plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        if (built.unchanged) {   // rule 7 applies only when the tag is altered
            plan.infos.push_back("the changes leave the frames of the ID3v2 tag as they are: the tag was copied");
            plan.steps.push_back(copy_step(n.range, copy_kind));
            return true;
        }
        warn_bytes_behind_frames(plan, *t, src, false);
        if (built.frames.empty()) {   // N2: a tag MUST contain at least one frame
            plan.steps.push_back(removed_step(n.range, RangeKind::Tag, "the ID3v2 tag holds no frame after the changes"));
            plan.infos.push_back("the ID3v2 tag holds no frame after the changes: it was not written");
            return true;
        }
        plan.steps.push_back(emit_step(n.range, RangeKind::Tag, t->position == TagPosition::End ? finish_appended_id3v2_tag(built)
                                                                                                : finish_front_tag(built, t->range.length, options.padding, max_padding, strategy)));
        return true;
    }
    if (changed && is_ape(t->type)) {
        const ApeBuilt built = build_ape_changes(t, src, e->changes, limits);
        plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        plan.infos.insert(plan.infos.end(), built.infos.begin(), built.infos.end());
        if (built.unchanged) {
            plan.infos.push_back("the changes leave the items of the APE tag as they are: the tag was copied");
            plan.steps.push_back(copy_step(n.range, copy_kind));
            return true;
        }
        if (built.count == 0) {   // N2
            plan.steps.push_back(removed_step(n.range, RangeKind::Tag, "the APE tag holds no item after the changes"));
            plan.infos.push_back("the APE tag holds no item after the changes: it was not written");
            return true;
        }
        plan.steps.push_back(emit_step(n.range, RangeKind::Tag, finish_ape_tag(built)));
        return true;
    }
    if (changed) throw Failure(AG4_INTERNAL, "a change of a tag this planner does not write");   // the API refuses it before
    state.lyrics3_stays = state.lyrics3_stays || (t && is_lyrics3(t->type));
    plan.steps.push_back(copy_step(n.range, copy_kind));
    return true;
}

void finish_edge_tags(WritePlan& plan, const EdgeTagState& state, bool id3v1_comes) {
    if (state.lyrics3_stays && state.id3v1_goes && !id3v1_comes) plan.warnings.push_back("the Lyrics3 tag stays without the ID3v1 tag behind it, where players look for it");
}

namespace {

// What the warnings call the tag `t` of `model`.
std::string still_read_label(const FileModel& model, const TagInstance& t) {
    const auto first = std::find_if(model.tags.begin(), model.tags.end(), [&](const TagInstance& x) { return x.type == t.type; });
    const bool is_first = &*first == &t;
    switch (t.type) {
        case TagType::AiffText: return "a text chunk";
        case TagType::RiffInfo: return is_first ? "the INFO list" : "a second INFO list";
        case TagType::Id3v2InContainer: return is_first ? "the ID3 chunk" : "a second ID3 chunk";
        case TagType::Id3v1: return "the ID3v1 tag";
        default: return "the " + (is_id3v2(t.type) ? std::string("ID3v2") : tag_label(t)) + " tag";
    }
}

}  // namespace

std::optional<FileModel> read_planned(const WritePlan& plan, const FileModel& model, const ByteSource& src, const ConfigValues& config) {
    WritePlan storage;
    const std::unique_ptr<ByteSource> file = planned_file(with_patches_applied(plan, storage), src);
    ReaderOptions options;
    options.limits = config.limits();
    options.text_fallback = config.get_enum<TextFallback>(AG4_OPT_TEXT_FALLBACK);
    const auto read = [&](const char* hint, FileModel (*reader)(const ByteSource&, const ReaderOptions&)) {
        options.extension_hint = hint;
        return reader(*file, options);
    };
    try {
        switch (model.format.container) {
            case Container::MpegAudio: return read("mp3", read_mpeg_audio);
            case Container::AacAdts:
            case Container::AacAdif: return read("aac", read_aac);
            case Container::Flac: return read("flac", read_flac);
            case Container::MonkeysAudio: return read("ape", read_ape_audio);
            case Container::WavPack: return read("wv", read_wavpack);
            case Container::Tta: return read("tta", read_tta);
            case Container::Musepack: return read("mpc", read_musepack);
            case Container::Ogg: return read("ogg", read_ogg);
            case Container::Mp4: return read("m4a", read_mp4);
            case Container::Asf: return read("wma", read_asf);
            case Container::Aiff: return read("aiff", read_aiff);
            default: return read("wav", read_wav);   // RIFF, RIFX, RF64, BW64
        }
    } catch (const Failure& e) {
        if (e.status() == AG4_LIMIT_EXCEEDED) return std::nullopt;   // the limits of the save are below what the file holds: a warning is no reason to refuse it
        throw;
    }
}

void warn_still_read(WritePlan& plan, const FileModel& model, const ByteSource& src, const std::vector<Field>& removed, const ConfigValues& config) {
    if (removed.empty()) return;
    std::function<bool(TagType)> written;   // the tag the fields go into: what the caller wrote there after the removal is not told
    if (model.format.container == Container::Flac) written = [](TagType t) { return t == TagType::VorbisComment; };
    if (model.format.container == Container::MonkeysAudio || model.format.container == Container::WavPack) written = is_ape;
    const std::optional<FileModel> planned = read_planned(plan, model, src, config);
    if (!planned) return;
    const FileModel& after = *planned;
    for (const Field f : removed) {
        const TagInstance* t = field_source(after, f);
        if (!t || (written && written(t->type))) continue;
        plan.warnings.push_back(still_read_label(after, *t) + " still holds " + field_name(f) + ", so the field still reads its value");
    }
}

void tell_new_front_id3v2(WritePlan& plan, const ResolvedEdits& edits, const std::string& file) {
    const std::vector<const TagEdit*> tags = edits.tags();
    const bool asked = std::any_of(tags.begin(), tags.end(), [](const TagEdit* e) { return is_id3v2(e->new_type); });
    const bool written = !plan.steps.empty() && plan.steps.front().kind == StepKind::Emit && plan.steps.front().source.offset == 0 && plan.steps.front().source.length == 0;
    if (asked && written) plan.infos.push_back("other programs may not open " + file + " file that begins with an ID3v2 tag");
}

void warn_cut_audio(WritePlan& plan, const FileModel& model) {
    if (!model.audio_cut) return;
    const uint64_t audio_end = model.audio_ranges.ranges.back().end();
    const bool tag_behind = std::any_of(plan.steps.begin(), plan.steps.end(), [&](const Step& s) { return s.kind == StepKind::Emit && s.source.offset >= audio_end; });
    if (tag_behind) plan.warnings.push_back("the audio is cut off: it should reach past the tags at the end of the file");
}

void new_front_tag_steps(WritePlan& plan, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config) {
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const Id3v2WriteOptions options = id3v2_options(config);
    for (const TagEdit* tag : edits.tags()) {
        const TagEdit& e = *tag;
        if (is_id3v2(e.new_type) && edits.seam(e)) {   // the field path's new primary: non-strict
            Id3v2WriteOptions o = options;
            o.version = e.new_type == TagType::Id3v2_4 ? 4 : 3;
            o.strict = false;
            const Id3v2Built built = build_id3v2_frames(nullptr, src, seam_edits(e), o);
            plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
            if (built.frames.empty()) {   // N2: a new tag left without a frame is not written (owner, after 6b: the field path wrote one of padding alone)
                plan.infos.push_back("the new ID3v2 tag holds no frame: it was not written");
                continue;
            }
            if (strategy == WriteStrategy::InPlaceOnly)
                throw Failure(AG4_UNSUPPORTED, "the file has no ID3v2 tag: a new ID3v2 tag has to be inserted, which cannot be done in place");
            uint64_t size = 0;
            if (!checked_add(id3v2_min_size(built), options.padding, size)) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag with its padding is too large");
            plan.steps.push_back(emit_step({0, 0}, RangeKind::Tag, finish_id3v2_tag(built, size)));
            continue;
        }
        if (is_id3v2(e.new_type)) {
            Id3v2WriteOptions o = options;
            o.version = e.new_type == TagType::Id3v2_4 ? 4 : 3;
            const Id3v2Built built = build_id3v2_changes(nullptr, src, e.changes, o);
            plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
            if (built.frames.empty()) {
                plan.infos.push_back("the new ID3v2 tag holds no frame: it was not written");
                continue;
            }
            if (strategy == WriteStrategy::InPlaceOnly) throw Failure(AG4_UNSUPPORTED, "a new ID3v2 tag has to be inserted, which cannot be done in place");
            uint64_t size = 0;
            if (!checked_add(id3v2_min_size(built), options.padding, size)) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag with its padding is too large");
            plan.steps.push_back(emit_step({0, 0}, RangeKind::Tag, finish_id3v2_tag(built, size)));
        }
    }
}

std::optional<std::vector<std::byte>> new_ape_tag(WritePlan& plan, const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config) {
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const Limits limits = config.limits();
    std::optional<std::vector<std::byte>> new_ape;
    size_t new_apes = 0;
    for (const TagEdit* tag : edits.tags()) {
        const TagEdit& e = *tag;
        if (is_ape(e.new_type)) {
            // the API refuses both cases before; the planner keeps only one new APE tag and would drop the other silently
            if (++new_apes > 1) throw Failure(AG4_INTERNAL, "more than one new APE tag");
            for (const TagInstance& t : model.tags)
                if (is_ape(t.type)) {
                    const TagEdit* old = edits.find(t.id);
                    if (!(old && old->removed)) throw Failure(AG4_INTERNAL, "a new APE tag beside an APE tag that stays");
                }
            const ApeBuilt built = build_ape_changes(nullptr, src, e.changes, limits, e.new_type == TagType::Ape1 ? 1000 : 2000);
            plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
            plan.infos.insert(plan.infos.end(), built.infos.begin(), built.infos.end());
            if (built.count == 0) {
                plan.infos.push_back("the new APE tag holds no item: it was not written");
                continue;
            }
            if (strategy == WriteStrategy::InPlaceOnly) throw Failure(AG4_UNSUPPORTED, "a new APE tag has to be inserted, which cannot be done in place");
            new_ape = finish_ape_tag(built);
        }
    }
    return new_ape;
}

uint64_t new_ape_offset(const std::vector<LayoutNode>& regions, uint64_t file_size) {
    size_t ape_at = regions.size();   // the first region of the run of tags at the end that stand behind the APE tag
    while (ape_at > 0 && is_tag_node(regions[ape_at - 1]) &&
           (regions[ape_at - 1].name == "lyrics3v1" || regions[ape_at - 1].name == "lyrics3v2" || regions[ape_at - 1].name == "id3v1"))
        --ape_at;
    return ape_at < regions.size() ? regions[ape_at].range.offset : file_size;
}

bool new_id3v1_steps(WritePlan& plan, const ResolvedEdits& edits, const ConfigValues& config) {
    const auto fallback = config.get_enum<TextFallback>(AG4_OPT_TEXT_FALLBACK);
    bool id3v1_comes = false;
    for (const TagEdit* tag : edits.tags()) {
        const TagEdit& e = *tag;
        if (e.new_type == TagType::Id3v1) {
            id3v1_comes = true;
            Id3v1Built built;
            if (has_batch(e)) {   // a sync of the resolver into the caller's new tag: cut with warnings; the changes per tag refused where they would cut
                built = build_id3v1_changes({}, e.changes, fallback);
                plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
            } else {
                built = build_id3v1(TagInstance{}, {}, field_edits(e), fallback);
                if (!built.warnings.empty()) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, built.warnings.front());
            }
            plan.steps.push_back(emit_step({plan.old_size, 0}, RangeKind::Tag, std::vector<std::byte>(built.bytes.begin(), built.bytes.end())));
        }
    }
    return id3v1_comes;
}

WritePlan plan_around_audio(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config, const AroundAudio& container) {
    WritePlan plan;
    plan.old_size = src.size();
    const std::vector<LayoutNode>& regions = regions_of(model, plan.old_size);
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const Limits limits = config.limits();

    plan.warnings = edits.warnings;   // P3: the resolver's messages come first
    plan.infos = edits.infos;
    if (!edits.per_tag() && !edits.has_batches() && edits.drops.empty() && !edits.caller().segments().empty()) {   // general fields alone that write nothing: the field path copies the file
        for (const LayoutNode& n : regions) {
            if (is_tag_node(n)) tell_region(plan, edits, n.range.offset);
            plan.steps.push_back(copy_step(n.range, container.kind_of(model, n)));
        }
        plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() ? PlanMode::InPlace : PlanMode::Rebuild;
        return plan;
    }

    new_front_tag_steps(plan, src, edits, config);
    std::optional<std::vector<std::byte>> new_ape = new_ape_tag(plan, model, src, edits, config);
    const uint64_t ape_at = new_ape_offset(regions, plan.old_size);

    EdgeTagState state;
    for (const LayoutNode& n : regions) {
        if (new_ape && n.range.offset == ape_at) {
            plan.steps.push_back(emit_step({ape_at, 0}, RangeKind::Tag, std::move(*new_ape)));
            new_ape.reset();
        }
        if (is_tag_node(n))   // P18: the API refuses a picture in an APE v1 tag
            if (const TagInstance* t = tag_at(model, n.range); t && t->type == TagType::Ape1 && adds_picture(edits.find(t->id)))
                throw Failure(AG4_INTERNAL, "a picture in an APE v1 tag");
        if (!edge_tag_steps(plan, model, src, n, edits, config, container.kind_of(model, n), state)) plan.steps.push_back(copy_step(n.range, container.kind_of(model, n)));
        if (is_tag_node(n)) tell_region(plan, edits, n.range.offset);
    }
    if (new_ape) plan.steps.push_back(emit_step({plan.old_size, 0}, RangeKind::Tag, std::move(*new_ape)));
    const bool id3v1_comes = new_id3v1_steps(plan, edits, config);
    for (const TagEdit* tag : edits.tags())
        if (tag->new_type != TagType::None && tag->new_type != TagType::Id3v1 && !is_id3v2(tag->new_type) && !is_ape(tag->new_type))
            throw Failure(AG4_UNSUPPORTED, "a new tag of this type cannot be written yet");
    finish_edge_tags(plan, state, id3v1_comes);
    if (container.tag_scan_start) {   // check B (owner, 2026-11-06)
        if (model.audio_ranges.ranges.empty()) throw Failure(AG4_INTERNAL, "a file without audio");
        const ScanInside inside{model.audio_ranges.ranges.front().offset, container.tag_scan_start};
        check_tags_at_end(plan, model, src, limits, std::nullopt, &inside);
    } else {
        check_tags_at_end(plan, model, src, limits);
    }

    plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() ? PlanMode::InPlace : PlanMode::Rebuild;
    if (strategy == WriteStrategy::InPlaceOnly && plan.mode != PlanMode::InPlace)
        throw Failure(AG4_UNSUPPORTED, "the changes cannot be written in place (WriteStrategy InPlaceOnly)");
    return plan;
}

}  // namespace ag4
