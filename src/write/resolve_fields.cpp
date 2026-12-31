// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/resolve_fields.hpp"

#include "abi/guard.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"
#include "tags/aiff_text_write.hpp"
#include "tags/ape_write.hpp"
#include "tags/riff_info_write.hpp"
#include "write/aiff_layout.hpp"
#include "write/aiff_plan.hpp"
#include "write/field_union.hpp"
#include "write/flac_layout.hpp"
#include "write/iff_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/wav_layout.hpp"

#include <algorithm>
#include <functional>
#include <utility>
#include <variant>

namespace ag4 {

const TagEdit* ResolvedEdits::find(uint64_t tag_id) const noexcept {
    for (const TagEdit& e : own_)
        if (e.tag_id == tag_id) return &e;
    return caller_entry(tag_id);
}

const TagEdit* ResolvedEdits::caller_entry(uint64_t tag_id) const noexcept {
    const TagEdit* e = caller_->find(tag_id);
    if (e && !caller_->segments().empty() && only_withdrawn(*e)) return nullptr;   // review I1: the picture calls did not happen
    return e;
}

bool ResolvedEdits::per_tag() const noexcept {
    return std::any_of(caller_->tags().begin(), caller_->tags().end(), [&](const TagEdit& e) { return caller_entry(e.tag_id) != nullptr; });
}

std::vector<const TagEdit*> ResolvedEdits::tags() const {
    std::vector<const TagEdit*> out;
    for (const TagEdit& e : caller_->tags())
        if (const TagEdit* f = find(e.tag_id)) out.push_back(f);   // an entry caller_entry hides is left out, unless the resolver wrote into its tag
    for (const TagEdit& e : own_)
        if (!caller_->find(e.tag_id)) out.push_back(&e);
    return out;
}

TagEdit& ResolvedEdits::own(uint64_t tag_id) {
    for (TagEdit& e : own_)
        if (e.tag_id == tag_id) return e;
    if (const TagEdit* e = caller_entry(tag_id)) {
        TagEdit copy{e->tag_id, e->new_type, e->removed, {}, e->id3v1_items, e->seqs};
        copy.changes.reserve(e->changes.size());
        for (const TagChange& change : e->changes) {
            const ItemChange* c = std::get_if<ItemChange>(&change);
            if (!c || (c->op != ItemOp::AddPicture && c->op != ItemOp::SetBytes)) {
                copy.changes.push_back(change);
                continue;
            }
            // the image or the payload stays the caller's: the copy points to it (the handle lives through the save)
            ItemChange shared{c->op, c->target, c->key, c->description, c->language, c->text, {}, c->picture, c->withdrawn, &bytes_of(*c), c->values, {}};
            copy.changes.emplace_back(std::move(shared));
        }
        own_.push_back(std::move(copy));
    } else {
        own_.push_back(TagEdit{tag_id, TagType::None, false, {}, {}, {}});
    }
    return own_.back();
}

TagEdit& ResolvedEdits::make(TagType type) {
    own_.push_back(TagEdit{kResolverTagIds + next_local_++, type, false, {}, {}, {}});
    return own_.back();
}

bool resolver_only(const TagEdit& e) noexcept {
    return !e.changes.empty() && std::all_of(e.changes.begin(), e.changes.end(), [](const TagChange& c) { return std::holds_alternative<ResolvedBatch>(c); });
}

bool ResolvedEdits::seam(const TagEdit& e) const noexcept { return resolver_only(e) && !caller_entry(e.tag_id); }

bool ResolvedEdits::dropped(uint64_t tag_id) const noexcept { return std::find(drops.begin(), drops.end(), tag_id) != drops.end(); }

const EditSet& seam_edits(const TagEdit& e) { return seam_batch(e).edits; }

const ResolvedBatch& seam_batch(const TagEdit& e) {
    if (e.changes.size() != 1 || !std::holds_alternative<ResolvedBatch>(e.changes.front())) throw Failure(AG4_INTERNAL, "a tag of the seam holds more than one batch");
    return std::get<ResolvedBatch>(e.changes.front());
}

namespace {

using Union = FieldUnion;

}  // namespace

ResolvedEdits resolve_flac(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues&) {
    ResolvedEdits r(edits);
    if (edits.segments().empty()) return r;
    // the refusals of the chain come first, as in the field path
    (void)read_flac_chain(model, regions_of(model, src.size()), src);

    const TagInstance* tag = nullptr;
    for (const TagInstance& t : model.tags)
        if (t.type == TagType::VorbisComment) {
            tag = &t;
            break;
        }
    const TagEdit* old = tag ? edits.find(tag->id) : nullptr;
    const bool stays = tag && !(old && old->removed);
    const TagEdit* fresh = nullptr;   // P5: the caller's new comment is the primary
    for (const TagEdit& e : edits.tags())
        if (e.new_type == TagType::VorbisComment) {
            fresh = &e;
            break;
        }
    if (stays && !fresh && tag->damaged) throw Failure(AG4_UNSUPPORTED, "the Vorbis comment is damaged: it is not rewritten", static_cast<int64_t>(tag->range.offset));

    const Union u = union_for_tags(edits, model.format.container);
    if (u.edits.empty()) return r;
    r.removed_fields = iff::removed_or_emptied(u.edits);   // the tags around the stream are not written: the planner asks the planned file for them
    const bool removals_only = std::all_of(u.edits.edits().begin(), u.edits.edits().end(), [](const FieldEdit& e) { return !e.value; });
    if (!fresh && !stays && removals_only) {
        r.infos.push_back("the file has no Vorbis comment: there is nothing to remove");
        return r;
    }
    TagEdit& target = fresh ? r.own(fresh->tag_id) : stays ? r.own(tag->id) : r.make(TagType::VorbisComment);
    place(target, u);
    return r;
}

namespace {

// The tags around the audio, a WAV or an AIFF form (K1d of wav-write.md and aiff-write.md, as OutsideRegions of the field path): the ID3v1 tag at the end
// follows SecondaryTags (SyncExisting and a set that names a field ID3v1 holds: a sync batch; Remove: a drop, except a tag the set changes per tag, P5; a tag
// the caller removes gets nothing); every other tag that the set does not change per tag is told "not changed" at its region.  `primary`: the tag among them
// the fields go into, or nullptr.  `id3v2_label`: what an ID3v2 tag is called that is not the primary.
void resolve_edges(ResolvedEdits& r, const FileModel& model, const std::vector<LayoutNode>& regions, const Union& u, SecondaryTagPolicy policy,
                   const TagInstance* primary, const char* id3v2_label = "second ID3v2") {
    const bool sync = policy == SecondaryTagPolicy::SyncExisting && touches_id3v1(u.edits);
    const auto id3v1_slot = [](Field f) { return id3v1_field(f).has_value(); };
    for (const LayoutNode& n : regions) {
        if (!is_tag_node(n)) continue;
        const TagInstance* t = tag_at(model, n.range);
        if (t && t == primary) continue;
        const TagEdit* e = t ? r.caller_entry(t->id) : nullptr;   // an entry of an added picture removed again is none (I1)
        if (t && t->type == TagType::Id3v1 && t->position == TagPosition::End) {
            if (e && e->removed) continue;   // P5: a tag the caller removes does not exist for the resolver
            if (policy == SecondaryTagPolicy::Remove) {
                if (e) r.region_infos.push_back({n.range.offset, "the ID3v1 tag was not removed: the set changes it per tag"});   // P5, owner 2026-11-14
                else r.drops.push_back(t->id);
            } else if (sync) {
                place(r.own(t->id), u, BatchRole::Sync, id3v1_slot);
            }
            continue;
        }
        if (e) continue;   // a tag the set changes or removes per tag: the planner tells what happens to it
        const std::string label = t ? (is_id3v2(t->type) ? id3v2_label : tag_label(*t)) : std::string();
        r.region_infos.push_back({n.range.offset, t ? "the " + label + " tag was not changed" : "the " + n.name + " tag that cannot be read was not changed"});
    }
    // the caller's new ID3v1 tag exists for the policy (P5): it gets the sync, and Remove leaves it
    if (!sync) return;
    for (const TagEdit& e : r.caller().tags())
        if (e.new_type == TagType::Id3v1) {
            place(r.own(e.tag_id), u, BatchRole::Sync, id3v1_slot);
            break;
        }
}

}  // namespace

namespace {

// Whether the set changes an APE or ID3v1 tag of the file per tag or makes one (R8 of 2026-12-24-caller-decides-a2.md, E3); a removed one is not in the file at all.
bool writes_outer_per_tag(const ResolvedEdits& r, const FileModel& model) {
    const auto outer = [](TagType t) { return is_ape(t) || t == TagType::Id3v1; };
    for (const TagInstance& t : model.tags)
        if (const TagEdit* e = outer(t.type) ? r.caller_entry(t.id) : nullptr; e && !e->removed && !e->changes.empty()) return true;
    return std::any_of(r.caller().tags().begin(), r.caller().tags().end(), [&](const TagEdit& e) { return outer(e.new_type); });
}

}  // namespace

ResolvedEdits resolve_mpeg(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    ResolvedEdits r(edits);
    if (edits.segments().empty()) return r;
    const std::vector<LayoutNode>& regions = regions_of(model, src.size());   // the field path's first refusal
    const Union u = union_for_tags(edits, model.format.container);
    if (u.edits.empty()) return r;   // nothing to write: the planner copies the file, as the field path did

    const auto removed = [&](const TagInstance& t) {
        const TagEdit* e = edits.find(t.id);
        return e && e->removed;
    };
    const TagEdit* fresh = nullptr;      // P5: the caller's new ID3v2 tag is the primary
    for (const TagEdit& e : edits.tags())
        if (!fresh && is_id3v2(e.new_type)) fresh = &e;
    const TagInstance* primary = nullptr;   // the first ID3v2 tag at the start that stays, as build_id3v2_frames takes it
    if (!fresh)
        for (const TagInstance& t : model.tags)
            if (is_id3v2(t.type) && t.position == TagPosition::Start && !removed(t)) {
                primary = &t;
                break;
            }
    for (const LayoutNode& n : regions) {   // an ID3v2 tag at the start that the reader could not read comes before it: it would be the primary one
        if (primary && n.range.offset >= primary->range.offset) break;
        if (n.name == "id3v2" && !tag_at(model, n.range))
            throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag at the start of the file cannot be read: it is not rewritten", static_cast<int64_t>(n.range.offset));
    }

    const uint8_t version = static_cast<uint8_t>(config.get_int(AG4_OPT_ID3V2_VERSION));   // 3 or 4 (ConfigValues::validate)
    TagEdit& target = fresh ? r.own(fresh->tag_id) : primary ? r.own(primary->id) : r.make(version == 4 ? TagType::Id3v2_4 : TagType::Id3v2_3);
    place(target, u, BatchRole::Primary);

    // the ID3v1 tag at the end follows SecondaryTags; every other tag the set does not change per tag is copied, and told (as OutsideRegions told it)
    resolve_edges(r, model, regions, u, config.get_enum<SecondaryTagPolicy>(AG4_OPT_SECONDARY_TAGS), primary);
    return r;
}

ResolvedEdits resolve_ape_audio(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    ResolvedEdits r(edits);
    if (edits.segments().empty()) return r;
    const std::vector<LayoutNode>& regions = regions_of(model, src.size());
    const Union u = union_for_tags(edits, model.format.container);
    if (u.edits.empty()) return r;   // nothing to write: the planner copies the file

    const auto removed = [&](const TagInstance& t) {
        const TagEdit* e = edits.find(t.id);
        return e && e->removed;
    };
    const TagInstance* primary = nullptr;
    for (const LayoutNode& n : regions) {
        if (n.name != "ape") continue;
        const TagInstance* t = tag_at(model, n.range);
        if (t && removed(*t)) continue;
        // Q1, B7, Q2: the reader may take a field from this tag, or the library cannot write it
        if (!t) throw Failure(AG4_UNSUPPORTED, "the APE tag cannot be read: it is not rewritten", static_cast<int64_t>(n.range.offset));
        ape_check_tag(*t);
        if (t->position == TagPosition::Start)   // B7: the calls per tag change it, ag4_set_field writes only the tag at the end
            throw Failure(AG4_UNSUPPORTED, "the general fields are not written while an APE tag stands at the start of the file", static_cast<int64_t>(t->range.offset));
        if (!primary) primary = t;
    }
    const TagEdit* fresh = nullptr;   // the caller's new APE tag is the primary
    for (const TagEdit& e : edits.tags())
        if (!fresh && is_ape(e.new_type)) fresh = &e;
    if (fresh) primary = nullptr;

    const bool removals_only = std::all_of(u.edits.edits().begin(), u.edits.edits().end(), [](const FieldEdit& e) { return !e.value; });
    if (!fresh && !primary && removals_only) r.infos.push_back("the file has no APE tag: there is nothing to remove");   // Q3
    else place(fresh ? r.own(fresh->tag_id) : primary ? r.own(primary->id) : r.make(TagType::Ape2), u);

    const auto policy = config.get_enum<SecondaryTagPolicy>(AG4_OPT_SECONDARY_TAGS);
    resolve_edges(r, model, regions, u, policy, primary, "ID3v2");
    for (const TagInstance& t : model.tags)   // the policy drops the ID3v1 tag alone, with every field it holds: the save says so
        if (r.dropped(t.id)) r.region_infos.push_back({t.range.offset, "the ID3v1 tag was removed (SecondaryTags Remove)"});

    for (const FieldEdit& e : u.edits.edits())
        if (!e.value) r.removed_fields.push_back(e.field);   // B4: the planner asks the planned file for them
    return r;
}

ResolvedEdits resolve_wav(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    using namespace iff;
    ResolvedEdits r(edits);
    if (edits.segments().empty()) return r;
    // ---- the refusals of the field path that come before anything is decided, in its order
    const std::vector<LayoutNode>& regions = regions_of(model, src.size());
    const WavForm form = read_wav_form(regions, src);
    const auto entry = [&](const TagInstance& t) { return r.caller_entry(t.id); };
    const auto removed = [&](const TagInstance& t) {
        const TagEdit* e = edits.find(t.id);
        return e && e->removed;
    };
    const TagInstance* first_info = nullptr;   // as the model has them (the field path's checks)
    const TagInstance* first_id3 = nullptr;
    const TagInstance* info = nullptr;   // P5: the tags as the set leaves them: the first INFO list, id3 chunk and front tag the set does not remove
    const TagInstance* id3 = nullptr;
    const TagInstance* front = nullptr;
    size_t infos_found = 0, id3_removed = 0;
    for (const TagInstance& t : model.tags) {
        if (t.type == TagType::RiffInfo && !first_info) first_info = &t;
        if (t.type == TagType::Id3v2InContainer && !first_id3) first_id3 = &t;
        if (removed(t)) {
            id3_removed += t.type == TagType::Id3v2InContainer ? 1 : 0;
            continue;
        }
        if (t.type == TagType::RiffInfo) {
            if (infos_found == 0) info = &t;
            ++infos_found;
        }
        if (!id3 && t.type == TagType::Id3v2InContainer) id3 = &t;
        if (!front && is_id3v2(t.type) && t.position == TagPosition::Start && t.range.end() <= form.node->range.offset) front = &t;
    }
    check_front_tags(model, regions, form.node, front, "RIFF");
    if ((first_info != nullptr) != (form.info != kNone)) throw Failure(AG4_INTERNAL, "the INFO list and the INFO tag of the model do not agree");
    if (first_info && first_info->range.offset != form.chunks[form.info].offset) throw Failure(AG4_INTERNAL, "the INFO tag of the model is not the first INFO list");
    const Union u = union_for_tags(edits, model.format.container);
    if (u.edits.empty()) return r;   // nothing to write: the planner copies the file, as the field path did

    // C2: an id3 chunk that the reader could not read is neither rewritten nor duplicated, and a removal cannot tell what it holds
    if (form.id3 != kNone && (!first_id3 || first_id3->range.offset != form.chunks[form.id3].offset + kChunkHeader))
        throw Failure(AG4_UNSUPPORTED, "the " + form.chunks[form.id3].id + " chunk holds no readable ID3v2 tag: it is not rewritten", static_cast<int64_t>(form.chunks[form.id3].offset));

    const TagEdit* fresh_info = nullptr;   // P5: the caller's new INFO list and id3 chunk exist for the resolver
    const TagEdit* fresh_id3 = nullptr;
    for (const TagEdit& e : edits.tags()) {
        if (!fresh_info && e.new_type == TagType::RiffInfo) fresh_info = &e;
        if (!fresh_id3 && (e.new_type == TagType::Id3v2_3 || e.new_type == TagType::Id3v2_4 || e.new_type == TagType::Id3v2InContainer)) fresh_id3 = &e;
    }
    const bool has_info = info || fresh_info, has_id3 = id3 || fresh_id3;
    const auto policy = config.get_enum<SecondaryTagPolicy>(AG4_OPT_SECONDARY_TAGS);
    const bool v1_changes = id3v1_changes(model, u.edits, policy);
    const InfoEncoding choice = wav_info_encoding(form, src);
    const auto info_can_hold = [&](const EditSet& set) {
        return std::all_of(set.edits().begin(), set.edits().end(), [&](const FieldEdit& e) { return !e.value || (info_id(e.field) && choice.supported && encode_info_text(*e.value, choice.encoding)); });
    };
    // P5, owner decision 2: a secondary tag the set changes per tag is not dropped by Remove (a new tag of the caller is left without an info)
    const auto left = [&](const TagInstance* t) { return t && entry(*t) != nullptr; };

    // E1, F1: under Remove the primary takes, for every unedited field it does not hold and a dropped tag gives, the value the reader shows now.  The tags that
    // go: those of the form and the front tag the save rewrites or drops (a secondary the set changes per tag stays, P5), and the ID3v1 tag behind the form
    // unless the set changes it per tag; a tag the caller removes is never a source of a value (P5).
    EditSet taken = u.edits;
    if (policy == SecondaryTagPolicy::Remove) {
        std::vector<const TagInstance*> going;
        if (front) going.push_back(front);
        const bool id3_primary = !front;
        for (const TagInstance* t : {id3, info})
            if (t && !(left(t) && !(t == id3 && id3_primary))) going.push_back(t);
        const auto goes = [&](const TagInstance& t) {
            if (std::find(going.begin(), going.end(), &t) != going.end()) return true;
            return t.type == TagType::Id3v1 && t.position == TagPosition::End && !edits.find(t.id);
        };
        if (front || has_id3) {
            const TagInstance* p = front ? front : id3;
            take_shown_values_if(taken, model, u.edits, p ? std::vector<const TagInstance*>{p} : std::vector<const TagInstance*>{}, goes);
        } else {
            // without an ID3v2 tag INFO is the primary when it can hold them all, else a new id3 chunk takes every value; an INFO list that is not the primary
            // goes with this save (dropped by Remove), unless it is left
            take_shown_values_if(taken, model, u.edits, info ? std::vector<const TagInstance*>{info} : std::vector<const TagInstance*>{}, goes);
            if (!info_can_hold(taken)) {
                taken = u.edits;
                take_shown_values_if(taken, model, u.edits, {}, goes);
            }
        }
    }
    const auto removals_only = [](const EditSet& set) { return std::all_of(set.edits().begin(), set.edits().end(), [](const FieldEdit& e) { return !e.value; }); };

    // E3, F3, G2 (told after the warnings of the codecs): the tags this save rewrites or drops, and the ID3v2 tags it writes and keeps
    std::vector<const TagInstance*> rewritten, kept_id3;
    for (const TagInstance& t : model.tags)
        if (removed(t)) rewritten.push_back(&t);   // a tag the caller removes goes
    const auto tell_still_reads = [&] {
        const auto stays = [&](const TagInstance& t) {
            if (std::find(rewritten.begin(), rewritten.end(), &t) != rewritten.end()) return false;
            if (t.type != TagType::Id3v1 || t.position != TagPosition::End) return true;
            if (policy == SecondaryTagPolicy::Leave) return true;
            return policy == SecondaryTagPolicy::Remove && entry(t) != nullptr;   // P5: a tag the set changes per tag is not dropped
        };
        if (writes_outer_per_tag(r, model)) r.removed_fields = removed_or_emptied(u.edits);   // what these tags hold after the save only the planned file tells
        else r.late_warnings = removed_still_reads(model, u.edits, stays, kept_id3);
    };
    const auto copy_form = [&] {   // the field path's copy of the form: the tags around it still follow SecondaryTags
        r.copy_form = true;
        resolve_edges(r, model, regions, u, policy, nullptr);
        tell_still_reads();
        return r;
    };

    // removals on a file without tags: nothing to remove, nothing to write
    if (!has_info && !has_id3 && !front && removals_only(taken)) {
        if (!v1_changes) r.infos.push_back("the file has no INFO list and no id3 chunk: there is nothing to remove");
        return copy_form();
    }
    size_t id3_left = form.id3_chunks - std::min(form.id3_chunks, id3_removed);
    if (infos_found > 1) r.infos.push_back("a second INFO list is not changed");
    if (id3_left > 1) r.infos.push_back("a second id3 chunk is not changed");
    if (info && info->damaged) throw Failure(AG4_UNSUPPORTED, "the INFO list is damaged: it is not rewritten", static_cast<int64_t>(info->range.offset));
    if (first_id3 != nullptr && form.id3 == kNone) throw Failure(AG4_INTERNAL, "the id3 chunk and the id3 tag of the model do not agree");

    // ---- the primary: the front tag (K1a), the id3 chunk when there is one or a value needs one, else INFO
    const bool use_id3 = has_id3 || !info_can_hold(taken);

    // the secondary INFO list next to an ID3v2 primary
    const auto secondary_info = [&] {
        if (!has_info) return;
        if (policy == SecondaryTagPolicy::Remove) {
            if (info && !left(info)) {
                r.drops.push_back(info->id);
                rewritten.push_back(info);
            } else if (info) {
                r.infos.push_back("the INFO list was not removed: the set changes it per tag");   // P5, owner decision 2
            }
        } else if (policy == SecondaryTagPolicy::SyncExisting) {
            place(r.own(fresh_info ? fresh_info->tag_id : info->id), u, BatchRole::Secondary);
            if (info) rewritten.push_back(info);
        }
    };

    if (front) {
        // K1a-K1c: the front tag is the primary; the INFO list and the id3 chunk are secondaries; nothing new is created
        place(r.own(front->id), u, BatchRole::Primary, nullptr, &taken);
        rewritten.push_back(front);
        kept_id3.push_back(front);
        secondary_info();
        if (has_id3) {
            if (policy == SecondaryTagPolicy::Remove) {
                if (id3 && !left(id3)) {
                    r.drops.push_back(id3->id);
                    rewritten.push_back(id3);
                } else if (id3) {
                    r.infos.push_back("the id3 chunk was not removed: the set changes it per tag");   // P5, owner decision 2
                }
            } else if (policy == SecondaryTagPolicy::SyncExisting) {
                place(r.own(fresh_id3 ? fresh_id3->tag_id : id3->id), u, BatchRole::Secondary);
                if (id3) {
                    rewritten.push_back(id3);
                    kept_id3.push_back(id3);
                }
            }
        }
    } else if (!use_id3) {
        if (!v1_changes && std::any_of(u.edits.edits().begin(), u.edits.edits().end(), [](const FieldEdit& e) { return !e.value && !info_id(e.field); }))
            r.infos.push_back("the file has no id3 chunk: a field INFO lacks cannot be removed, there is nothing to remove");
        if (has_info) {
            place(r.own(fresh_info ? fresh_info->tag_id : info->id), u, BatchRole::Primary, nullptr, &taken);
            if (info) rewritten.push_back(info);
        } else {
            // a new list that would hold no subchunk: nothing to remove, nothing to write (the field path's build decides it)
            if (build_riff_info(nullptr, src, taken, choice.encoding, form.order, false).chunk.empty()) {
                if (!v1_changes) r.infos.push_back("the file has no INFO list: there is nothing to remove");
                return copy_form();
            }
            place(r.make(TagType::RiffInfo), u, BatchRole::Primary, nullptr, &taken);
        }
    } else {
        // P1: a new id3 chunk next to an INFO list also takes the fields of INFO that the edits do not touch and no ID3v2 tag of the file holds (Remove: `taken`
        // holds them already); Year and Date share ICRD: Date stands for both
        EditSet id3_taken = taken;
        if (info && !id3 && policy != SecondaryTagPolicy::Remove)
            for (const Field f : {Field::Title, Field::Artist, Field::Album, Field::Date, Field::Genre, Field::Comment, Field::Copyright, Field::Encoder, Field::Track, Field::TrackTotal}) {
                const std::string key = *info_id(f);
                const bool touched = std::any_of(u.edits.edits().begin(), u.edits.edits().end(), [&](const FieldEdit& e) { return info_id(e.field) == key; });
                if (touched) continue;
                if (id3v2_holds(model, f) || (f == Field::Date && id3v2_holds(model, Field::Year))) continue;
                const std::vector<std::string> values = field_values(*info, f);
                if (!values.empty() && !values[0].empty()) id3_taken.set(f, values[0]);
            }
        TagEdit& primary = fresh_id3 ? r.own(fresh_id3->tag_id) : id3 ? r.own(id3->id) : r.make(TagType::Id3v2InContainer);
        place(primary, u, BatchRole::Primary, nullptr, &id3_taken);
        if (id3) {
            rewritten.push_back(id3);
            kept_id3.push_back(id3);
        }
        if (has_info) {
            secondary_info();
        } else if (!id3 && policy == SecondaryTagPolicy::SyncExisting && choice.supported) {
            place(r.make(TagType::RiffInfo), u, BatchRole::Secondary);   // both are new: the INFO list takes the fields it can hold
        }
    }
    tell_still_reads();
    resolve_edges(r, model, regions, u, policy, front);
    return r;
}

namespace {

// A new ID3 chunk holds no empty frames (F3): a value of "" is left out, a removal stays a removal.
EditSet without_empty_values(const EditSet& edits) {
    EditSet out;
    for (const FieldEdit& e : edits.edits()) {
        if (!e.value)
            out.remove(e.field);
        else if (!e.value->empty())
            out.set(e.field, *e.value);
    }
    return out;
}

}  // namespace

ResolvedEdits resolve_aiff(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    using namespace iff;
    ResolvedEdits r(edits);
    if (edits.segments().empty()) return r;
    // ---- the refusals of the field path that come before anything is decided, in its order
    const std::vector<LayoutNode>& regions = regions_of(model, src.size());
    const AiffForm form = read_aiff_form(regions, src);
    const AiffTextChunks text = aiff_text_runs(form);
    const auto entry = [&](const TagInstance& t) { return r.caller_entry(t.id); };
    const auto removed = [&](const TagInstance& t) {
        const TagEdit* e = edits.find(t.id);
        return e && e->removed;
    };
    std::vector<const TagInstance*> texts;   // the runs of the model, as the field path checks them
    const TagInstance* first_id3 = nullptr;
    const TagInstance* id3 = nullptr;        // P5: the tags as the set leaves them: the first ID3 chunk and front tag the set does not remove
    const TagInstance* front = nullptr;
    size_t id3_removed = 0;
    for (const TagInstance& t : model.tags) {
        if (t.type == TagType::AiffText) texts.push_back(&t);
        if (t.type == TagType::Id3v2InContainer && !first_id3) first_id3 = &t;
        if (removed(t)) {
            id3_removed += t.type == TagType::Id3v2InContainer ? 1 : 0;
            continue;
        }
        if (!id3 && t.type == TagType::Id3v2InContainer) id3 = &t;
        if (!front && is_id3v2(t.type) && t.position == TagPosition::Start && t.range.end() <= form.node->range.offset) front = &t;
    }
    check_front_tags(model, regions, form.node, front, "AIFF");
    if (texts.size() != text.runs.size()) throw Failure(AG4_INTERNAL, "the text chunks and the text tags of the model do not agree");
    for (size_t run = 0; run < texts.size(); ++run)
        if (texts[run]->range.offset != form.chunks[text.runs[run].first].offset) throw Failure(AG4_INTERNAL, "a text tag of the model is not its run");
    const Union u = union_for_tags(edits, model.format.container);
    if (u.edits.empty()) return r;   // nothing to write: the planner copies the file, as the field path did

    const auto policy = config.get_enum<SecondaryTagPolicy>(AG4_OPT_SECONDARY_TAGS);
    const bool v1_changes = id3v1_changes(model, u.edits, policy);
    // C2: an ID3 chunk the reader could not read is neither rewritten nor duplicated, and a removal cannot tell what it holds
    if (form.id3 != kNone && (!first_id3 || first_id3->range.offset != form.chunks[form.id3].offset + kChunkHeader))
        throw Failure(AG4_UNSUPPORTED, "the " + aiff_shown_id(form.chunks[form.id3].id) + " chunk holds no readable ID3v2 tag: it is not rewritten", static_cast<int64_t>(form.chunks[form.id3].offset));

    // P5: the runs the set removes do not exist for the field path; the caller's new run and ID3 chunk do
    std::vector<bool> gone(form.chunks.size(), false);
    std::vector<size_t> live;   // the indexes of the runs the set leaves, in file order
    for (size_t run = 0; run < texts.size(); ++run) {
        if (!removed(*texts[run])) {
            live.push_back(run);
            continue;
        }
        for (size_t i = text.runs[run].first; i <= text.runs[run].last; ++i) gone[i] = true;
    }
    const TagEdit* fresh_text = nullptr;
    const TagEdit* fresh_id3 = nullptr;
    for (const TagEdit& e : edits.tags()) {
        if (!fresh_text && e.new_type == TagType::AiffText) fresh_text = &e;
        if (!fresh_id3 && (e.new_type == TagType::Id3v2_3 || e.new_type == TagType::Id3v2_4 || e.new_type == TagType::Id3v2InContainer)) fresh_id3 = &e;
    }
    const bool has_text = !live.empty() || fresh_text, has_id3 = id3 || fresh_id3;
    const auto text_can_hold = [&](const EditSet& set) {
        return std::all_of(set.edits().begin(), set.edits().end(), [&](const FieldEdit& e) {
            return !e.value || e.value->empty() || (aiff_text_id(e.field) && aiff_text_holds(*e.value) && (e.field != Field::Comment || aiff_comment_fits(*e.value, form, text, gone, src)));   // "" makes no new ID3 chunk (F3)
        });
    };
    // P5, owner decision 2: a secondary tag the set changes per tag is not dropped by Remove (a new tag of the caller is left without an info)
    const auto left = [&](const TagInstance* t) { return t && entry(*t) != nullptr; };

    // E1, F1: under Remove the primary takes, for every unedited field it does not hold and a dropped tag gives, the value the reader shows now.  The tags that
    // go: the front tag, the ID3 chunk and the runs the save rewrites or drops (a secondary the set changes per tag stays, P5), and the ID3v1 tag behind the form
    // unless the set changes it per tag; a tag the caller removes is never a source of a value (P5).
    EditSet taken = u.edits;
    std::vector<const TagInstance*> live_runs;
    for (const size_t run : live) live_runs.push_back(texts[run]);
    if (policy == SecondaryTagPolicy::Remove) {
        std::vector<const TagInstance*> going;
        if (front) going.push_back(front);
        if (id3 && !(left(id3) && front)) going.push_back(id3);
        for (const TagInstance* t : live_runs)
            if (!left(t)) going.push_back(t);
        const auto goes = [&](const TagInstance& t) {
            if (std::find(going.begin(), going.end(), &t) != going.end()) return true;
            return t.type == TagType::Id3v1 && t.position == TagPosition::End && !edits.find(t.id);
        };
        if (front || has_id3) {
            const TagInstance* p = front ? front : id3;
            take_shown_values_if(taken, model, u.edits, p ? std::vector<const TagInstance*>{p} : std::vector<const TagInstance*>{}, goes);
        } else {
            // without an ID3v2 tag the text is the primary when it can hold them all, else a new ID3 chunk takes every value
            take_shown_values_if(taken, model, u.edits, live_runs, goes);
            if (!text_can_hold(taken)) {
                taken = u.edits;
                take_shown_values_if(taken, model, u.edits, {}, goes);
            }
        }
    }
    const bool only_removals = std::all_of(taken.edits().begin(), taken.edits().end(), [](const FieldEdit& e) { return !e.value || e.value->empty(); });

    // E3, F3, G2 (told after the warnings of the codecs): the tags this save rewrites or drops, and the ID3v2 tags it writes and keeps
    std::vector<const TagInstance*> rewritten, kept_id3;
    for (const TagInstance& t : model.tags)
        if (removed(t)) rewritten.push_back(&t);   // a tag the caller removes goes
    const auto tell_still_reads = [&] {
        const auto stays = [&](const TagInstance& t) {
            if (std::find(rewritten.begin(), rewritten.end(), &t) != rewritten.end()) return false;
            if (t.type != TagType::Id3v1 || t.position != TagPosition::End) return true;
            if (policy == SecondaryTagPolicy::Leave) return true;
            return policy == SecondaryTagPolicy::Remove && entry(t) != nullptr;   // P5: a tag the set changes per tag is not dropped
        };
        if (writes_outer_per_tag(r, model)) r.removed_fields = removed_or_emptied(u.edits);   // what these tags hold after the save only the planned file tells
        else r.late_warnings = removed_still_reads(model, u.edits, stays, kept_id3);
    };

    // removals on a file without tags: nothing to remove, nothing to write
    if (!has_text && !has_id3 && !front && only_removals) {
        if (!v1_changes) r.infos.push_back("the file has no text chunks and no ID3 chunk: there is nothing to remove");
        r.copy_form = true;   // the field path's copy of the form: the tags around it still follow SecondaryTags
        resolve_edges(r, model, regions, u, policy, nullptr);
        tell_still_reads();
        return r;
    }
    const size_t id3_left = form.id3_chunks - std::min(form.id3_chunks, id3_removed);
    if (id3_left > 1) r.infos.push_back("a second ID3 chunk is not changed");
    if (first_id3 && form.id3 == kNone) throw Failure(AG4_INTERNAL, "the ID3 chunk and the ID3 tag of the model do not agree");

    // ---- the primary: an ID3v2 tag when there is one or a value needs one, else the text
    const bool use_id3 = has_id3 || !text_can_hold(taken);

    // The text: the planner applies the field path's change to the runs it alone changes (the seam); the runs the set changes per tag, the caller's new run and a
    // new run of the resolver get the fields that go into them as batches (P6), placed among their changes.  `set` is what the text writes: `taken` as the
    // primary, the edits as a secondary.
    const auto text_batches = [&](const EditSet& set, bool keep_unfit, BatchRole role, const EditSet* moved) {
        r.aiff_text.change = true;
        r.aiff_text.edits = set;
        r.aiff_text.keep_unfit = keep_unfit;
        const AiffTextTargets targets = aiff_text_targets(form, text, gone, src, set, keep_unfit);
        const auto keep_of = [](std::vector<Field> fields) { return [fields = std::move(fields)](Field f) { return std::find(fields.begin(), fields.end(), f) != fields.end(); }; };
        for (const size_t run : live) {
            std::vector<Field> fields = targets.runs[run];
            if (run == live.front()) fields.insert(fields.end(), targets.appended.begin(), targets.appended.end());
            if (!entry(*texts[run]) || fields.empty()) continue;   // a run of the seam: the planner writes the field path's change
            place(r.own(texts[run]->id), u, role, keep_of(fields), moved);
        }
        if (!live.empty() || targets.appended.empty()) return;
        // no run is left: the appended chunks are the caller's new run (replayed) or a new run of the resolver (the seam: in front of SSND)
        place(fresh_text ? r.own(fresh_text->tag_id) : r.make(TagType::AiffText), u, role, keep_of(targets.appended), moved);
    };
    // The text next to an ID3v2 primary follows SecondaryTags.
    const auto secondary_text = [&] {
        if (!has_text) return;
        if (policy == SecondaryTagPolicy::Remove) {
            r.aiff_text.remove = true;   // B2: the planner drops every run of the seam and every further chunk
            for (const TagInstance* t : live_runs)
                if (left(t)) r.infos.push_back("the text chunks were not removed: the set changes them per tag");   // P5, owner decision 2
        } else if (policy == SecondaryTagPolicy::SyncExisting) {
            text_batches(u.edits, true, BatchRole::Secondary, nullptr);
        }
    };

    if (front) {
        // the front tag is the primary; the text and the ID3 chunk are secondaries; nothing new is created (K1c)
        place(r.own(front->id), u, BatchRole::Primary, {}, &taken);
        rewritten.push_back(front);
        kept_id3.push_back(front);
        secondary_text();
        if (has_id3) {
            if (policy == SecondaryTagPolicy::Remove) {
                if (id3 && !left(id3)) {
                    r.drops.push_back(id3->id);
                    rewritten.push_back(id3);
                } else if (id3) {
                    r.infos.push_back("the ID3 chunk was not removed: the set changes it per tag");   // P5, owner decision 2
                }
            } else if (policy == SecondaryTagPolicy::SyncExisting) {
                place(r.own(fresh_id3 ? fresh_id3->tag_id : id3->id), u, BatchRole::Secondary);
                if (id3) {
                    rewritten.push_back(id3);
                    kept_id3.push_back(id3);
                }
            }
        }
    } else if (!use_id3) {
        if (!v1_changes && std::any_of(u.edits.edits().begin(), u.edits.edits().end(), [](const FieldEdit& e) { return (!e.value || e.value->empty()) && !aiff_text_id(e.field); }))
            r.infos.push_back("the file has no ID3 chunk: a field the text chunks lack cannot be removed, there is nothing to remove");
        text_batches(taken, false, BatchRole::Primary, &taken);
    } else {
        // P1: a new ID3 chunk next to the text also takes the text values that the edits do not touch and no ID3v2 tag of the file holds (Remove: `taken` holds
        // them already)
        EditSet id3_taken = taken;
        if (!live.empty() && !id3 && policy != SecondaryTagPolicy::Remove)
            for (const Field f : {Field::Title, Field::Artist, Field::Copyright, Field::Comment}) {
                if (u.edits.find(f)) continue;
                if (id3v2_holds(model, f)) continue;
                if (f == Field::Comment) {   // the value the reader shows (C1)
                    const std::vector<std::string> values = aiff_comment_values(model);
                    if (!values.empty()) id3_taken.set(f, values[0]);
                    continue;
                }
                for (const TagInstance* t : live_runs) {
                    const std::vector<std::string> values = field_values(*t, f);
                    if (!values.empty() && !values[0].empty()) {
                        id3_taken.set(f, values[0]);
                        break;
                    }
                }
            }
        TagEdit& primary = fresh_id3 ? r.own(fresh_id3->tag_id) : id3 ? r.own(id3->id) : r.make(TagType::Id3v2InContainer);
        place(primary, u, BatchRole::Primary, {}, &id3_taken);
        if (!id3)   // a new chunk holds no empty frames (F3)
            for (TagChange& c : primary.changes)
                if (ResolvedBatch* b = std::get_if<ResolvedBatch>(&c)) b->taken = without_empty_values(b->taken);
        if (id3) {
            rewritten.push_back(id3);
            kept_id3.push_back(id3);
        }
        if (has_text) {
            secondary_text();
        } else if (!id3 && policy == SecondaryTagPolicy::SyncExisting) {
            text_batches(u.edits, true, BatchRole::Secondary, nullptr);   // both are new: what the text cannot hold is in the ID3 chunk alone
        }
    }
    // E3: the runs this save rewrites or drops (a run the set changes per tag is left by Remove, P5)
    if ((!front && !use_id3) || policy == SecondaryTagPolicy::SyncExisting) {
        rewritten.insert(rewritten.end(), live_runs.begin(), live_runs.end());
    } else if (policy == SecondaryTagPolicy::Remove) {
        for (const TagInstance* t : live_runs)
            if (!left(t)) rewritten.push_back(t);
    }
    tell_still_reads();
    resolve_edges(r, model, regions, u, policy, front);
    return r;
}

}  // namespace ag4
