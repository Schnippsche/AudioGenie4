// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/resolve_rules.hpp"

#include "abi/guard.hpp"
#include "tags/aiff_text_write.hpp"
#include "tags/asf_attributes_write.hpp"
#include "tags/check_field.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"
#include "tags/id3v1_write.hpp"
#include "tags/mapped_fields.hpp"
#include "tags/mp4_ilst_write.hpp"
#include "tags/mp4_mdta_write.hpp"
#include "tags/mp4_udta_write.hpp"
#include "tags/riff_info_write.hpp"
#include "write/aac_plan.hpp"
#include "write/aiff_layout.hpp"
#include "write/aiff_tag_plan.hpp"
#include "write/ape_audio_plan.hpp"
#include "write/around_audio_plan.hpp"
#include "write/asf_layout.hpp"
#include "write/asf_tag_plan.hpp"
#include "write/field_union.hpp"
#include "write/flac_tag_plan.hpp"
#include "write/mp4_tag_plan.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/musepack_plan.hpp"
#include "write/ogg_tag_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"
#include "write/wav_layout.hpp"
#include "write/tta_plan.hpp"
#include "write/wav_tag_plan.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

RuleList list_of(std::initializer_list<RuleEntry> entries) {
    RuleList out;
    out.automatic = false;
    for (const RuleEntry& e : entries) out.entries[out.count++] = e;
    return out;
}

// What an empty Write list stands for.
RuleList default_write(RuleGroup group) {
    using T = RuleTag;
    using M = RuleMode;
    switch (group) {
        case RuleGroup::Mp3: return list_of({{T::Id3v2, M::Create}, {T::Id3v1}});
        case RuleGroup::Ape:
        case RuleGroup::WavPack: return list_of({{T::Ape, M::Create}, {T::Id3v1}});
        case RuleGroup::Flac: return list_of({{T::VorbisComment, M::Create}});
        case RuleGroup::Aac: return list_of({{T::Ape}, {T::Id3v2, M::Fallback}, {T::Id3v1}});
        case RuleGroup::Tta:
        case RuleGroup::Musepack: return list_of({{T::Ape, M::Fallback}, {T::Id3v2}, {T::Id3v1}});
        case RuleGroup::Ogg: return list_of({{T::VorbisComment, M::Create}});
        case RuleGroup::Mp4: return list_of({{T::Ilst, M::Fallback}, {T::Mdta}, {T::Udta}, {T::Gpp3}, {T::Id3v2Box}});
        case RuleGroup::Asf: return list_of({{T::AsfContent, M::Create}, {T::AsfExtended, M::Create}, {T::AsfMetadata}, {T::AsfLibrary}});
        case RuleGroup::Wav: return list_of({{T::Id3v2}, {T::Id3v2Chunk}, {T::Info}, {T::Id3v1}});   // what is made depends on the values: form_modes
        case RuleGroup::Aiff: return list_of({{T::Id3v2}, {T::Id3v2Chunk}, {T::AiffText}, {T::Id3v1}});
    }
    throw Failure(AG4_INTERNAL, "a format group without rules of its own");
}

bool has_defaults(RuleGroup g) { return g == RuleGroup::Aac || g == RuleGroup::Ogg || g == RuleGroup::Mp4 || g == RuleGroup::Asf || g == RuleGroup::Tta || g == RuleGroup::Musepack; }

// The lists a save follows.
struct Rules {
    RuleGroup group = RuleGroup::Mp3;
    const RuleList* read = nullptr;
    RuleList write{}, remove{};
    bool first_only = false;   // SecondaryTags Leave: the first tag of the list that takes a field
};

Rules rules_of(Container container, const ConfigValues& config) {
    Rules r;
    const std::optional<RuleGroup> group = rule_group(container);
    if (!group) throw Failure(AG4_INTERNAL, "a file type without rules");
    r.group = *group;
    const GroupRules& given = config.tag_rules()[r.group];
    r.read = &given.read;
    r.write = given.write.automatic ? default_write(r.group) : given.write;
    r.remove = given.remove;
    if (given.write.automatic && given.remove.automatic) {
        const auto policy = config.get_enum<SecondaryTagPolicy>(AG4_OPT_SECONDARY_TAGS);
        r.first_only = policy == SecondaryTagPolicy::Leave;
        const bool form = r.group == RuleGroup::Wav || r.group == RuleGroup::Aiff;   // there it depends on the tags of the file: form_policy
        if (policy == SecondaryTagPolicy::Remove && !form && r.write.find(RuleTag::Id3v1)) r.remove = list_of({{RuleTag::Id3v1}});
    }
    if (given.write.automatic) {   // what the caller removes is no target of a default
        const auto end = std::remove_if(r.write.entries.begin(), r.write.entries.begin() + r.write.count, [&](const RuleEntry& e) { return r.remove.find(e.tag) != nullptr; });
        r.write.count = static_cast<uint8_t>(end - r.write.entries.begin());
    }
    return r;
}

std::string key_of(RuleGroup group, RuleListKind kind) { return find_option(kFirstRuleOption + static_cast<int32_t>(group) * 10 + static_cast<int32_t>(kind))->key; }

const char* label_of(RuleTag kind) {
    switch (kind) {
        case RuleTag::Id3v2: return "ID3v2 tag";
        case RuleTag::Ape: return "APE tag";
        case RuleTag::Id3v1: return "ID3v1 tag";
        case RuleTag::Lyrics3: return "Lyrics3 tag";
        case RuleTag::VorbisComment: return "Vorbis comment";
        case RuleTag::Info: return "INFO list";
        case RuleTag::AiffText: return "text of the form";
        case RuleTag::Id3v2Chunk: return "ID3v2 chunk";
        case RuleTag::Ilst: return "iTunes metadata (ilst)";
        case RuleTag::Mdta: return "QuickTime metadata (mdta)";
        case RuleTag::Udta: return "QuickTime user data";
        case RuleTag::Gpp3: return "3GPP metadata";
        case RuleTag::Id3v2Box: return "ID3v2 tag in ID32";
        case RuleTag::AsfContent: return "Content Description Object";
        case RuleTag::AsfExtended: return "Extended Content Description Object";
        case RuleTag::AsfMetadata: return "Metadata Object";
        case RuleTag::AsfLibrary: return "Metadata Library Object";
        case RuleTag::Bext: return "bext chunk";
        case RuleTag::Cart: return "cart chunk";
        case RuleTag::Disp: return "DISP chunk";
        case RuleTag::StreamGain: return "gain in the stream";
    }
    return "tag";
}

TagType new_type_of(RuleTag kind, const ConfigValues& config) {
    const TagType id3v2 = config.get_int(AG4_OPT_ID3V2_VERSION) == 4 ? TagType::Id3v2_4 : TagType::Id3v2_3;
    switch (kind) {
        case RuleTag::Id3v2: return id3v2;
        case RuleTag::Ape: return TagType::Ape2;
        case RuleTag::Id3v1: return TagType::Id3v1;
        case RuleTag::VorbisComment: return TagType::VorbisComment;
        case RuleTag::Info: return TagType::RiffInfo;
        case RuleTag::AiffText: return TagType::AiffText;
        case RuleTag::Id3v2Chunk: return id3v2;
        case RuleTag::Ilst: return TagType::Mp4Ilst;
        case RuleTag::Mdta: return TagType::Mp4Mdta;
        case RuleTag::Udta: return TagType::Mp4Udta;
        case RuleTag::Gpp3: return TagType::Asset3gpp;
        case RuleTag::Id3v2Box: return TagType::Id3v2InContainer;
        case RuleTag::AsfContent: return TagType::AsfContent;
        case RuleTag::AsfExtended: return TagType::AsfExtended;
        case RuleTag::AsfMetadata: return TagType::AsfMetadata;
        case RuleTag::AsfLibrary: return TagType::AsfMetadataLibrary;
        case RuleTag::Lyrics3:
        case RuleTag::Bext:
        case RuleTag::Cart:
        case RuleTag::Disp:
        case RuleTag::StreamGain: break;
    }
    throw Failure(AG4_INTERNAL, "a tag that cannot be made");
}

std::optional<RuleTag> kind_of_type(TagType type, Container container) {
    const std::optional<RuleGroup> g = rule_group(container);
    if (is_id3v2(type) && (g == RuleGroup::Wav || g == RuleGroup::Aiff)) return RuleTag::Id3v2Chunk;   // a new one is made in the form
    TagInstance t;
    t.type = type;
    return rule_tag_of(t, container);
}

// The kinds whose codecs take the changes per tag alone: a batch becomes single fields there.
bool takes_single_fields(RuleTag kind) {
    switch (kind) {
        case RuleTag::Info:
        case RuleTag::AiffText:
        case RuleTag::Ilst:
        case RuleTag::Mdta:
        case RuleTag::Udta:
        case RuleTag::Gpp3:
        case RuleTag::AsfContent:
        case RuleTag::AsfExtended:
        case RuleTag::AsfMetadata:
        case RuleTag::AsfLibrary: return true;
        default: return false;
    }
}

bool is_value_fault(const Failure& e) { return e.status() == AG4_VALUE_NOT_REPRESENTABLE || e.status() == AG4_VALUE_TOO_LARGE || e.status() == AG4_INVALID_ARGUMENT; }

constexpr std::array kAllFields = {Field::Title,     Field::Artist, Field::Album,     Field::AlbumArtist, Field::Composer,  Field::Genre,   Field::Date,        Field::Track,
                                   Field::TrackTotal, Field::Disc,  Field::DiscTotal, Field::Comment,     Field::Lyrics,    Field::Copyright, Field::Encoder,   Field::Bpm,
                                   Field::Isrc,      Field::Compilation, Field::Rating, Field::ReplayGainTrack, Field::ReplayGainAlbum};

// One tag of the Write list that a save writes into.
struct Target {
    RuleTag kind = RuleTag::Id3v2;
    const TagInstance* tag = nullptr;   // of the file
    const TagEdit* fresh = nullptr;     // or made by the caller in this set; neither: made here
    // One field of the set in this tag: what it is there, and when it was called.
    struct Given {
        Field field = Field::None;
        bool has_value = false;
        uint64_t seq = 0;
        uint32_t order = 0;
        std::vector<TagChange> changes{};
    };
    std::vector<Given> given{};

    // As they are written (settle): the fields AG4 has its own way for, and the entries of a map or of a name.
    FieldUnion fields{};
    std::vector<std::pair<uint64_t, TagChange>> entries{};

    const Given* of(Field f) const {
        const auto at = std::find_if(given.begin(), given.end(), [&](const Given& g) { return g.field == f; });
        return at == given.end() ? nullptr : &*at;
    }
    bool made() const { return tag == nullptr && fresh == nullptr; }
};

class Resolver {
public:
    Resolver(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config)
        : model_(model), src_(src), edits_(edits), config_(config), container_(model.format.container), rules_(rules_of(container_, config)), set_(union_of(edits)), names_(edits.names()), view_{&config.field_setup(), &names_}, out_(edits) {
        all_fields_.assign(kAllFields.begin(), kAllFields.end());
        for (const MapLine& l : config.field_setup().maps)   // N4: the named fields AG4 knows of
            if (const Field f = names_.of(l.field); is_named(f) && std::find(all_fields_.begin(), all_fields_.end(), f) == all_fields_.end()) all_fields_.push_back(f);
        for (const FieldEdit& e : set_.edits.edits())
            if (is_named(e.field) && std::find(all_fields_.begin(), all_fields_.end(), e.field) == all_fields_.end()) all_fields_.push_back(e.field);
    }

    ResolvedEdits run() {
        if (set_.edits.empty()) return std::move(out_);
        for (const FieldEdit& e : set_.edits.edits())
            if (write_of(e.field).count == 0) throw Failure(AG4_UNSUPPORTED, "the general fields are not written in this file: " + write_key(e.field) + " names no tag");
        for (const TagEdit& e : edits_.tags())   // shares the images and payloads of the caller, so that the planners' set does not hold them twice
            if (out_.caller_entry(e.tag_id)) (void)out_.own(e.tag_id);
        if (is_form()) form_policy();
        find_removed();
        find_moved();
        if (is_form() && config_.tag_rules()[rules_.group].write.automatic) form_modes();
        find_targets();
        give_fields();
        tell_stream_gain();
        for (Target& t : targets_)
            if (t.made() && std::none_of(t.given.begin(), t.given.end(), [](const Target::Given& g) { return g.has_value; })) t.given.clear();   // W4: removals make none
        for (Target& t : targets_) {
            settle(t);
            write(t);
        }
        for (const TagInstance* t : dropped_) {
            tell_lost(*t);
            out_.own(t->id).removed = true;
        }
        if (std::none_of(targets_.begin(), targets_.end(), [](const Target& t) { return !t.given.empty(); })) out_.infos.push_back("no tag of the rules holds one of the fields: there is nothing to remove");
        return std::move(out_);
    }

    // Behind the plan: a general field of the set whose value the saved file still reads from a tag that did not get it.
    void warn_still_read(WritePlan& plan) const {
        if (set_.edits.empty()) return;
        const std::optional<FileModel> after = read_planned(plan, model_, src_, config_);
        if (!after) return;
        for (const FieldEdit& e : set_.edits.edits()) {
            const TagInstance* t = field_source(*after, e.field, {}, &read_of(e.field), view_);
            const std::optional<RuleTag> kind = t ? rule_tag_of(*t, container_) : std::nullopt;
            if (!kind || set_per_tag(*kind, e.field)) continue;
            const bool got_it = std::any_of(targets_.begin(), targets_.end(), [&](const Target& x) {
                const Target::Given* g = x.kind == *kind ? x.of(e.field) : nullptr;
                return g && g->has_value;
            });
            if (!got_it) plan.warnings.push_back(std::string("the ") + label_of(*kind) + " still holds " + view_.name(e.field) + ", and the field is read from there");
        }
    }

private:
    std::string label_of(const TagInstance& t) const {
        const std::optional<RuleTag> kind = rule_tag_of(t, container_);
        return kind ? ag4::label_of(*kind) : "tag";
    }
    static std::string label_of(RuleTag kind) { return ag4::label_of(kind); }

    const RuleList& write_of(Field f) const { return view_.list(rules_.group, RuleListKind::Write, f, rules_.write); }
    const RuleList& read_of(Field f) const { return view_.list(rules_.group, RuleListKind::Read, f, *rules_.read); }
    std::string write_key(Field f) const { return key_of(rules_.group, RuleListKind::Write) + (&write_of(f) == &rules_.write ? std::string() : "." + view_.name(f)); }

    bool is_form() const { return rules_.group == RuleGroup::Wav || rules_.group == RuleGroup::Aiff; }

    RuleTag form_text() const { return rules_.group == RuleGroup::Wav ? RuleTag::Info : RuleTag::AiffText; }
    bool fits_form_text(const EditSet& s) const {   // the fields with a list of their own do not ask for it
        const RuleTag text = form_text();
        const std::vector<const TagInstance*> found = there(text);
        const Target target{text, found.empty() ? nullptr : found.front(), made_by_caller(text), {}, {}, {}};
        return std::all_of(s.edits().begin(), s.edits().end(), [&](const FieldEdit& e) {
            return !e.value || &write_of(e.field) != &rules_.write || (has_place(target, e.field) && !fault(target, e.field, *e.value));
        });
    }

    // SecondaryTags Remove in a WAV or AIFF file without lists, as the resolvers of resolve_fields.* have it: the tags beside the one that is written go.
    void form_policy() {
        const GroupRules& given = config_.tag_rules()[rules_.group];
        if (!given.write.automatic || !given.remove.automatic || config_.get_enum<SecondaryTagPolicy>(AG4_OPT_SECONDARY_TAGS) != SecondaryTagPolicy::Remove) return;
        keep_read_ = true;
        const bool front = !there(RuleTag::Id3v2).empty(), chunk = !there(RuleTag::Id3v2Chunk).empty() || made_by_caller(RuleTag::Id3v2Chunk);
        rules_.remove = front                                          ? list_of({{RuleTag::Id3v2Chunk}, {form_text()}, {RuleTag::Id3v1}})
                        : chunk || !fits_form_text(set_.edits) ? list_of({{form_text()}, {RuleTag::Id3v1}})
                                                                       : list_of({{RuleTag::Id3v1}});
        const auto end = std::remove_if(rules_.write.entries.begin(), rules_.write.entries.begin() + rules_.write.count, [&](const RuleEntry& e) { return rules_.remove.find(e.tag) != nullptr; });
        rules_.write.count = static_cast<uint8_t>(end - rules_.write.entries.begin());
    }

    // A Remove list alone in a WAV or AIFF file: the tags that are there are written as without a list (an ID3v2 tag, else the text of the form while it holds every value, else a new
    // ID3v2 chunk).
    void form_modes() {
        const RuleTag text = form_text();
        if (!there(RuleTag::Id3v2).empty() || !there(RuleTag::Id3v2Chunk).empty() || made_by_caller(RuleTag::Id3v2Chunk)) return;
        const bool enough = !rules_.remove.find(text) && fits_form_text(set_.edits) && fits_form_text(moved_);
        for (RuleEntry& e : rules_.write.entries)
            if (e.tag == (enough ? text : RuleTag::Id3v2Chunk)) e.mode = RuleMode::Create;
    }

    bool removed(const TagInstance& t) const {
        const TagEdit* e = edits_.find(t.id);
        return e && e->removed;
    }
    bool goes(const TagInstance& t) const { return std::find(dropped_.begin(), dropped_.end(), &t) != dropped_.end(); }
    bool stays(const TagInstance& t) const { return !removed(t) && !goes(t); }

    TagFlavour flavour(const TagInstance* tag, const TagEdit* fresh) const {
        TagFlavour f;
        f.id3v2_version = static_cast<uint8_t>(config_.get_int(AG4_OPT_ID3V2_VERSION));
        if (tag && tag->type == TagType::Id3v2InContainer && (tag->version_major == 3 || tag->version_major == 4)) f.id3v2_version = tag->version_major;
        if (tag && tag->type == TagType::Id3v2_3) f.id3v2_version = 3;
        if (tag && tag->type == TagType::Id3v2_4) f.id3v2_version = 4;
        f.ape_version = (tag ? tag->type : fresh ? fresh->new_type : TagType::Ape2) == TagType::Ape1 ? 1000 : 2000;
        f.opus = model_.format.codec == Codec::Opus;
        f.fallback = config_.get_enum<TextFallback>(AG4_OPT_TEXT_FALLBACK);
        return f;
    }

    // Whether the set gives the field a value in a tag of the kind by a call per tag: what stands there then is the caller's.
    bool set_per_tag(RuleTag kind, Field field) const {
        for (const TagEdit& e : edits_.tags()) {
            const auto t = std::find_if(model_.tags.begin(), model_.tags.end(), [&](const TagInstance& x) { return x.id == e.tag_id; });
            if ((t != model_.tags.end() ? rule_tag_of(*t, container_) : kind_of_type(e.new_type, container_)) != kind) continue;
            const TagType type = t != model_.tags.end() ? t->type : e.new_type;
            const std::optional<MapKind> map = map_kind_of(type);
            const std::optional<std::vector<MapEntry>> entries = map ? view_.entries(*map, field) : std::nullopt;
            for (const TagChange& c : e.changes) {
                if (const auto* f = std::get_if<FieldEdit>(&c); f && f->value && unit_of(f->field) == unit_of(field)) return true;
                if (const auto* i = std::get_if<ItemChange>(&c); i && entries && (i->op == ItemOp::SetText || i->op == ItemOp::SetBytes || i->op == ItemOp::SetEntry))
                    if (std::any_of(entries->begin(), entries->end(), [&](const MapEntry& m) { return entry_matches(type, i->key, i->description, m); })) return true;
            }
        }
        return false;
    }

    // X1, X2: the tags of the Remove list that go.
    void find_removed() {
        for (const TagInstance& t : model_.tags) {
            const std::optional<RuleTag> kind = rule_tag_of(t, container_);
            if (!kind || !rules_.remove.find(*kind) || removed(t)) continue;
            if (out_.caller_entry(t.id)) out_.infos.push_back(std::string("the ") + label_of(*kind) + " was not removed: the set changes it per tag");
            else dropped_.push_back(&t);
        }
    }

    // X3: the general fields that only a removed tag gives.
    void find_moved() {
        if (dropped_.empty()) return;
        const auto slash_in = [&](Field number) {
            const FieldEdit* e = set_.edits.find(number);
            return e && e->value && e->value->find('/') != std::string::npos;
        };
        for (const Field f : all_fields_) {
            if (set_.edits.find(f) || (f == Field::Date && set_.edits.find(Field::Year))) continue;
            if ((f == Field::TrackTotal && slash_in(Field::Track)) || (f == Field::DiscTotal && slash_in(Field::Disc))) continue;
            if (const TagInstance* rest = field_source(model_, f, [&](const TagInstance& t) { return stays(t) && t.type != TagType::MusepackGain; }, &read_of(f), view_)) {   // that of the stream is no tag of the user
                if (!keep_read_) continue;   // X3: only what no other tag holds
                const TagInstance* read = field_source(model_, f, {}, &read_of(f), view_);
                if (!read || stays(*read) || field_values(*read, f, view_) == field_values(*rest, f, view_)) continue;
            }
            if (keep_read_ && field_values(model_, f, &read_of(f), view_).empty()) continue;
            const TagInstance* source = nullptr;   // the first of them in the order of the removed tags' own reading
            source = field_source(model_, f, [&](const TagInstance& t) { return goes(t); }, &read_of(f), view_);
            if (!source) source = field_source(model_, f, [&](const TagInstance& t) { return goes(t); }, nullptr, view_);
            if (!source) continue;
            const std::vector<std::string> values = field_values(*source, f, view_);
            if (values.empty()) continue;
            if (values.size() > 1) out_.warnings.push_back(std::string("the ") + label_of(*source) + " that is removed holds " + std::to_string(values.size()) + " values of " + view_.name(f) + ": the first one was kept");
            moved_.set(f, values.front());
        }
    }

    // The tags of a kind in the file that stay, in file order, and the one the caller makes.
    std::vector<const TagInstance*> there(RuleTag kind) const {
        std::vector<const TagInstance*> out;
        for (const TagInstance& t : model_.tags)
            if (rule_tag_of(t, container_) == kind && stays(t)) out.push_back(&t);
        return out;
    }
    const TagEdit* made_by_caller(RuleTag kind) const {
        for (const TagEdit& e : edits_.tags())
            if (e.new_type != TagType::None && kind_of_type(e.new_type, container_) == kind) return &e;
        return nullptr;
    }

    // Whether a new tag of the kind would hold one of the values of the fields that go by the list.
    bool takes_a_value(RuleTag kind, const RuleList& list) const {
        const Target fresh{kind, nullptr, nullptr, {}, {}, {}};
        const auto any = [&](const EditSet& s) {
            return std::any_of(s.edits().begin(), s.edits().end(),
                               [&](const FieldEdit& e) { return e.value && &write_of(e.field) == &list && has_place(fresh, e.field) && !fault(fresh, e.field, *e.value); });
        };
        return any(set_.edits) || any(moved_);
    }

    // W1, F1: the tags of the Write lists of the fields of the set, those to be made among them.
    void find_targets() {
        std::vector<const RuleList*> lists;
        for (const EditSet* s : std::initializer_list<const EditSet*>{&set_.edits, &moved_})
            for (const FieldEdit& e : s->edits())
                if (const RuleList* l = &write_of(e.field); std::find(lists.begin(), lists.end(), l) == lists.end()) lists.push_back(l);
        std::stable_partition(lists.begin(), lists.end(), [&](const RuleList* l) { return l == &rules_.write; });
        std::vector<RuleTag> makes;
        const auto is_there = [&](RuleTag kind) { return !there(kind).empty() || made_by_caller(kind); };
        const auto made = [&](RuleTag kind) { return std::find(makes.begin(), makes.end(), kind) != makes.end(); };
        for (const RuleList* l : lists)
            for (const RuleEntry& e : l->items())
                if (e.mode == RuleMode::Create && !is_there(e.tag) && !made(e.tag) && takes_a_value(e.tag, *l)) makes.push_back(e.tag);
        for (const RuleList* l : lists)
            if (std::none_of(l->items().begin(), l->items().end(), [&](const RuleEntry& e) { return is_there(e.tag) || (made(e.tag) && e.mode != RuleMode::Existing); }))
                for (const RuleEntry& e : l->items())
                    if (e.mode == RuleMode::Fallback && takes_a_value(e.tag, *l)) {
                        makes.push_back(e.tag);
                        break;
                    }
        for (const RuleList* l : lists)
            for (const RuleEntry& e : l->items()) {
                if (std::any_of(targets_.begin(), targets_.end(), [&](const Target& t) { return t.kind == e.tag; })) continue;
                const std::vector<const TagInstance*> found = there(e.tag);
                refuse_unreadable(e.tag, found);
                if (const TagEdit* fresh = made_by_caller(e.tag)) targets_.push_back({e.tag, nullptr, fresh, {}, {}, {}});
                else if (!found.empty())
                    for (const TagInstance* t : found) targets_.push_back({e.tag, t, nullptr, {}, {}, {}});
                else if (made(e.tag)) targets_.push_back({e.tag, nullptr, nullptr, {}, {}, {}});
            }
    }

    // W6: a tag of the list in front of the audio or behind it that the reader could not read, and that would be the one to write.
    void refuse_unreadable(RuleTag kind, const std::vector<const TagInstance*>& found) const {
        if (kind == RuleTag::Id3v2Chunk) {   // C2: it is neither rewritten nor duplicated
            const auto check = [&](const auto& form) {
                if (form.id3 == iff::kNone) return;
                const iff::IffChunk& c = form.chunks[form.id3];
                if (std::none_of(model_.tags.begin(), model_.tags.end(), [&](const TagInstance& t) { return t.type == TagType::Id3v2InContainer && t.range.offset == c.offset + iff::kChunkHeader; }))
                    throw Failure(AG4_UNSUPPORTED, "the " + aiff_shown_id(c.id) + " chunk holds no readable ID3v2 tag: it is not rewritten", static_cast<int64_t>(c.offset));
            };
            if (rules_.group == RuleGroup::Wav) check(wav_form());
            else check(aiff_form());
            return;
        }
        const char* const node = kind == RuleTag::Id3v2 ? "id3v2" : kind == RuleTag::Ape ? "ape" : nullptr;
        if (!node) return;
        for (const LayoutNode& n : regions_of(model_, src_.size())) {
            if (n.name != node || tag_at(model_, n.range)) continue;
            if (!found.empty() && found.front()->range.offset < n.range.offset) continue;
            throw Failure(AG4_UNSUPPORTED, std::string("the ") + label_of(kind) + " at " + std::to_string(n.range.offset) + " cannot be read: it is not rewritten", static_cast<int64_t>(n.range.offset));
        }
    }

    TagType type_of(const Target& t) const { return t.tag ? t.tag->type : t.fresh ? t.fresh->new_type : new_type_of(t.kind, config_); }
    std::vector<TagChange> changes_in(const Target& t, Field f, const std::string* value) const { return changes_of_field(view_, type_of(t), flavour(t.tag, t.fresh), t.tag, f, value); }
    bool has_place(const Target& t, Field f) const { return !changes_in(t, f, nullptr).empty(); }

    const WavForm& wav_form() const {
        if (!wav_) wav_ = read_wav_form(regions_of(model_, src_.size()), src_);
        return *wav_;
    }
    const AiffForm& aiff_form() const {
        if (!aiff_) aiff_ = read_aiff_form(regions_of(model_, src_.size()), src_);
        return *aiff_;
    }

    // The targets a field goes into: one per kind (W5), with a place for it (W2).
    std::vector<Target*> takers(Field f) {
        std::vector<Target*> out;
        for (const RuleEntry& e : write_of(f).items()) {
            Target* chosen = nullptr;
            const TagInstance* read = nullptr;
            for (const Field g : {f, unit_of(f), Field::TrackTotal, Field::DiscTotal, Field::Year})
                if (!read && unit_of(g) == unit_of(f)) read = field_source(model_, g, [&](const TagInstance& t) { return rule_tag_of(t, container_) == e.tag && stays(t); }, nullptr, view_);
            for (Target& t : targets_)
                if (t.kind == e.tag && !(t.made() && e.mode == RuleMode::Existing) && has_place(t, f) && (!chosen || (read && t.tag == read))) chosen = &t;
            if (chosen) out.push_back(chosen);
            if (chosen && rules_.first_only) break;
        }
        return out;
    }

    // What the value would meet in the tag; nothing: it fits.  ID3v2 writes what it can and says so, and so does ID3v1, but for a genre or a number of which nothing is left there.
    std::optional<Failure> fault(const Target& t, Field f, const std::string& value) const {
        for (const TagChange& change : changes_in(t, f, &value)) {
            if (const auto* e = std::get_if<FieldEdit>(&change); e && e->value) return field_fault(t, e->field, value);   // its own way, or a slot of an ID3v1 tag
            if (const auto* c = std::get_if<ItemChange>(&change); c && c->op == ItemOp::SetEntry) return codec_fault(t, change, [&] { check_entry_value(type_of(t), flavour(t.tag, t.fresh), MapEntry{false, c->key, c->description}, value); }, value);
        }
        return std::nullopt;
    }

    std::optional<Failure> field_fault(const Target& t, Field f, const std::string& value) const {
        if (t.kind == RuleTag::Id3v1 && !value.empty() && (f == Field::Genre || f == Field::Track)) {
            EditSet one;
            one.set(f, value);
            const Id3v1Built built = build_id3v1(TagInstance{}, {}, one, config_.get_enum<TextFallback>(AG4_OPT_TEXT_FALLBACK));
            const bool lost = f == Field::Genre ? built.bytes[127] == std::byte{255} : built.bytes[126] == std::byte{0};
            if (lost) return Failure(AG4_VALUE_NOT_REPRESENTABLE, built.warnings.empty() ? std::string("ID3v1 has no place for it") : built.warnings.front());
        }
        const bool id3v2 = t.kind == RuleTag::Id3v2 || t.kind == RuleTag::Id3v2Box || t.kind == RuleTag::Id3v2Chunk;
        if (t.kind == RuleTag::Id3v1 || (id3v2 && f != Field::Rating)) return std::nullopt;   // the rating is one byte there: another value has no part that could be written
        return codec_fault(t, FieldEdit{f, value}, [&] { check_field_of_tag(type_of(t), flavour(t.tag, t.fresh), f, &value); }, value);
    }

    template <class Check>
    std::optional<Failure> codec_fault(const Target& t, const TagChange& change, const Check& check, const std::string& value) const {
        try {
            const TagType type = type_of(t);
            check();
            if (t.kind == RuleTag::Info) {   // the encoding is that of the form, for a new list too
                const InfoEncoding e = wav_info_encoding(wav_form(), src_);
                if (!e.supported) return Failure(AG4_VALUE_NOT_REPRESENTABLE, "the code page of its CSET chunk is not supported");
                if (!encode_info_text(value, e.encoding)) return Failure(AG4_VALUE_NOT_REPRESENTABLE, "the encoding of the INFO list lacks a character of it");
                return std::nullopt;
            }
            if (t.kind == RuleTag::AiffText) {
                (void)build_aiff_text_changes(nullptr, {}, src_, {change}, 0, config_.limits());
                return std::nullopt;
            }
            if (t.tag && takes_single_fields(t.kind)) {   // the width of an item in the file, the type of an attribute: the codec tells
                const std::vector<TagChange> one{change};
                const Limits limits = config_.limits();
                if (type == TagType::Mp4Ilst) (void)build_mp4_ilst(t.tag, src_, one, limits);
                else if (type == TagType::Mp4Mdta) (void)build_mp4_mdta(t.tag, src_, mp4_boxes_of(model_), one, limits);
                else if (type == TagType::Mp4Udta || type == TagType::Asset3gpp) (void)build_mp4_user_data(type, t.tag, src_, one, limits);
                else if (const auto object = asf_attribute_object(type)) {
                    AsfLanguages languages = map_asf_header(src_, model_, limits).languages;
                    (void)build_asf_attributes(*object, t.tag, src_, one, languages, limits);
                }
            }
        } catch (const Failure& e) {
            if (!is_value_fault(e)) throw;
            return e;
        }
        return std::nullopt;
    }

    void put(Target& t, Field f, const std::string* value) {
        Target::Given g;
        g.field = f;
        g.has_value = value != nullptr;
        std::tie(g.seq, g.order) = edits_.last_call(f);
        g.changes = changes_in(t, f, value);
        t.given.push_back(std::move(g));
    }

    // Where neither has an entry of its own in this tag, the two are one value.
    static void give_date_the_year(Target& t) {
        const auto own_way = [&](Field f) -> FieldEdit* {
            for (Target::Given& g : t.given)
                if (g.field == f && g.changes.size() == 1)
                    if (auto* e = std::get_if<FieldEdit>(&g.changes.front()); e && e->field == f) return e;
            return nullptr;
        };
        FieldEdit *year = own_way(Field::Year), *date = own_way(Field::Date);
        if (!year || !date) return;
        date->value = year->value;
        for (Target::Given& g : t.given)
            if (g.field == Field::Date) g.has_value = year->value.has_value();
    }

    // M7: of two fields that are the same entry of the tag the later call counts.  Then the fields with a way of their own, and the entries in the order of the calls.
    void settle(Target& t) {
        const TagType type = type_of(t);
        if (year_decides(edits_, container_)) give_date_the_year(t);
        std::stable_sort(t.given.begin(), t.given.end(), [](const Target::Given& a, const Target::Given& b) { return std::pair(a.seq, a.order) < std::pair(b.seq, b.order); });
        const auto value_of = [](const TagChange& c) -> const std::string* {
            if (const auto* f = std::get_if<FieldEdit>(&c)) return f->value ? &*f->value : nullptr;
            const auto* i = std::get_if<ItemChange>(&c);
            return i && i->op == ItemOp::SetEntry ? &i->text : nullptr;
        };
        for (size_t later = 1; later < t.given.size(); ++later)
            for (size_t earlier = 0; earlier < later; ++earlier)
                std::erase_if(t.given[earlier].changes, [&](const TagChange& a) {
                    const auto b = std::find_if(t.given[later].changes.begin(), t.given[later].changes.end(), [&](const TagChange& x) { return same_place(type, a, x); });
                    if (b == t.given[later].changes.end()) return false;
                    const std::string *va = value_of(a), *vb = value_of(*b);
                    if (va && (!vb || *va != *vb))
                        out_.warnings.push_back(view_.name(t.given[earlier].field) + " and " + view_.name(t.given[later].field) + " are the same entry of the " + label_of(t.kind) +
                                                ": the later call, for " + view_.name(t.given[later].field) + ", counts");
                    return true;
                });
        for (const FieldEdit& e : set_.edits.edits())   // in the order of the set
            for (Target::Given& g : t.given)
                if (g.field == e.field) take(t, g);
        for (Target::Given& g : t.given)
            if (!set_.edits.find(g.field)) take(t, g);
        std::stable_sort(t.entries.begin(), t.entries.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    }
    static void take(Target& t, const Target::Given& g) {
        for (const TagChange& c : g.changes) {
            const auto* f = std::get_if<FieldEdit>(&c);
            if (!f) {
                t.entries.emplace_back(g.seq, c);
                continue;
            }
            if (f->value) t.fields.edits.set(f->field, *f->value);
            else t.fields.edits.remove(f->field);
            t.fields.last.emplace_back(f->field, g.seq);
        }
    }

    void give_fields() {
        for (const FieldEdit& e : set_.edits.edits()) {
            const std::vector<Target*> into = takers(e.field);
            const auto other_of_kind = [&](Target& t) {   // another tag of a kind that is written and holds the field: it would be read next
                return t.tag && std::find(into.begin(), into.end(), &t) == into.end() && write_of(e.field).find(t.kind) &&
                       (!rules_.first_only || std::any_of(into.begin(), into.end(), [&](const Target* x) { return x->kind == t.kind; })) && has_place(t, e.field) &&
                       !field_values(*t.tag, e.field, view_).empty();
            };
            if (!e.value) {   // W4; a tag that is made gets it too: of Date and Year the later call decides
                for (Target* t : into) put(*t, e.field, nullptr);
                for (Target& t : targets_)
                    if (other_of_kind(t))
                        put(t, e.field, nullptr);
                continue;
            }
            if (into.empty())   // a new tag would have a place for the field, but not hold the value
                for (const RuleEntry& w : write_of(e.field).items())
                    if (const Target fresh{w.tag, nullptr, nullptr, {}, {}, {}}; w.mode != RuleMode::Existing && has_place(fresh, e.field))
                        if (const std::optional<Failure> no = fault(fresh, e.field, *e.value)) throw Failure(*no);
            if (into.empty())
                throw Failure(AG4_UNSUPPORTED, std::string("no tag of ") + write_key(e.field) + " (" + print_rule_list(write_of(e.field), RuleListKind::Write) + ") takes the field " +
                                                   view_.name(e.field) + " in this file");
            std::vector<std::optional<Failure>> faults;
            faults.reserve(into.size());
            for (Target* t : into) faults.push_back(fault(*t, e.field, *e.value));
            const bool fits_one = std::any_of(faults.begin(), faults.end(), [](const auto& f) { return !f; });
            if (!fits_one) throw Failure(*faults.front());
            if (e.value->empty())
                for (Target& t : targets_)   // an empty text chunk is not read: the next run would be
                    if (t.kind == RuleTag::AiffText && other_of_kind(t)) put(t, e.field, nullptr);
            for (size_t i = 0; i < into.size(); ++i) {
                if (!faults[i]) {
                    put(*into[i], e.field, &*e.value);
                    tell_other_entries(*into[i], e.field, *e.value);
                    tell_second(*into[i], e.field);
                    continue;
                }
                if (!into[i]->made()) put(*into[i], e.field, nullptr);   // W3: no old value stays
                out_.warnings.push_back(std::string("the ") + label_of(into[i]->kind) + " cannot hold the value of " + view_.name(e.field) + " (" + faults[i]->what() + "): the field was left out there");
            }
        }
        for (const FieldEdit& e : moved_.edits()) {   // in front of every change of the caller: what the tag starts from
            bool kept = false;
            for (Target* t : takers(e.field)) {
                if (t->tag && !field_values(*t->tag, e.field, view_).empty()) continue;
                if (fault(*t, e.field, *e.value)) continue;
                put(*t, e.field, &*e.value);
                kept = true;
            }
            if (!kept) unmoved_.push_back(e.field);
        }
    }

    // Musepack (O2): the gain in the stream stays, and programs may prefer it.
    void tell_stream_gain() {
        for (const TagInstance& t : model_.tags)
            if (t.type == TagType::MusepackGain && std::any_of(set_.edits.edits().begin(), set_.edits.edits().end(), [&](const FieldEdit& e) {
                    return e.value && (e.field == Field::ReplayGainTrack || e.field == Field::ReplayGainAlbum) && !field_values(t, e.field).empty();
                }))
                out_.infos.push_back("the stream holds a ReplayGain value of its own, which stays: programs may use that one");
    }

    // M2: the other entries of the line stay.
    void tell_other_entries(const Target& t, Field f, const std::string& value) {
        const std::optional<MapKind> kind = map_kind_of(type_of(t));
        const std::optional<std::vector<MapEntry>> line = kind && t.tag ? view_.entries(*kind, f) : std::nullopt;
        if (!line || value.empty()) return;
        const std::vector<TagChange> changes = changes_in(t, f, &value);
        for (const MapEntry& e : *line) {
            const std::vector<std::string> held = e.builtin ? field_values(*t.tag, f) : entry_values(*t.tag, e);
            if (held.empty() || held.front() == value) continue;
            const TagChange here = e.builtin ? TagChange(FieldEdit{f, std::nullopt}) : TagChange(ItemChange{ItemOp::RemoveEntry, 0, e.key, e.description, {}, {}, {}, {}, false, nullptr, {}, {}});
            if (std::none_of(changes.begin(), changes.end(), [&](const TagChange& c) { return same_place(t.tag->type, c, here); }))
                out_.infos.push_back(std::string("the ") + label_of(t.kind) + " holds another value of " + view_.name(f) + " in " + (e.builtin ? std::string("the entry AG4 uses for it") : shown_entry(*kind, e)) + ": it was not changed");
        }
    }

    // W5: another tag of the kind that holds the field too.
    void tell_second(const Target& t, Field f) {
        for (const TagInstance& x : model_.tags)
            if (&x != t.tag && t.tag && rule_tag_of(x, container_) == t.kind && stays(x) && !field_values(x, f, view_).empty()) {
                out_.infos.push_back(std::string("another ") + label_of(t.kind) + " holds " + view_.name(f) + " too: it was not changed");
                return;
            }
    }

    void write(Target& t) {
        if (t.given.empty()) return;
        if (t.made()) {
            const TagType type = new_type_of(t.kind, config_);
            if (container_ == Container::Mp4) check_new_mp4_tag(model_, src_, flattened(out_), config_, type);
            TagEdit& e = out_.make(type);
            place(e, t.fields);
            insert_entries(e, t);
            return;
        }
        TagEdit& e = out_.own(t.tag ? t.tag->id : t.fresh->tag_id);
        place(e, t.fields, t.kind == RuleTag::Id3v1 ? BatchRole::Sync : BatchRole::Primary);
        insert_entries(e, t);
    }

    // Behind every change of the tag that was called before them.
    static void insert_entries(TagEdit& e, const Target& t) {
        for (const auto& [seq, change] : t.entries) {
            const auto at = std::upper_bound(e.seqs.begin(), e.seqs.end(), seq) - e.seqs.begin();
            e.changes.insert(e.changes.begin() + at, change);
            e.seqs.insert(e.seqs.begin() + at, seq);
        }
    }

    // X4: what a removed tag held besides the general fields that moved or that another tag gives.
    void tell_lost(const TagInstance& t) {
        const auto pictures = std::count_if(model_.pictures.begin(), model_.pictures.end(), [&](const PictureInfo& p) { return p.tag_id == t.id; });
        size_t items = 0;
        for (const Item& i : t.items) {
            if (i.key.empty() || std::any_of(model_.pictures.begin(), model_.pictures.end(), [&](const PictureInfo& p) { return p.item_id == i.id; })) continue;   // the vendor of a Vorbis comment
            TagInstance one;
            one.type = t.type;
            one.version_major = t.version_major;
            one.opus = t.opus;
            one.items.push_back(i);
            items += std::any_of(all_fields_.begin(), all_fields_.end(), [&](Field f) { return !field_values(one, f, view_).empty(); }) ? 0u : 1u;
        }
        std::string lost;
        const auto add = [&](const std::string& what) { lost += (lost.empty() ? "" : ", ") + what; };
        if (pictures > 0) add(std::to_string(pictures) + (pictures == 1 ? " picture" : " pictures"));
        if (items > 0) add(std::to_string(items) + (items == 1 ? " item that is" : " items that are") + " no general field");
        for (const Field f : unmoved_)
            if (!field_values(t, f, view_).empty()) add(view_.name(f) + ", which no written tag takes");
        const std::string label = label_of(t);
        if (lost.empty()) out_.infos.push_back("the " + label + " was removed");
        else out_.warnings.push_back("the " + label + " was removed, and with it " + lost);
    }

public:
    // The resolved changes as changes per tag alone, for the planners that take those.
    static TagEdits flattened(const ResolvedEdits& r) {
        const std::vector<const TagEdit*> entries = r.tags();
        std::vector<TagEdit> tags;
        tags.reserve(entries.size());
        for (const TagEdit* e : entries) tags.push_back(*e);
        return TagEdits::of_entries(std::move(tags));
    }

private:
    const FileModel& model_;
    const ByteSource& src_;
    const TagEdits& edits_;
    const ConfigValues& config_;
    const Container container_;
    Rules rules_;
    mutable std::optional<WavForm> wav_;   // read when a chunk of the form is asked for
    mutable std::optional<AiffForm> aiff_;
    const FieldUnion set_;
    FieldNames names_;
    const FieldView view_;
    bool keep_read_ = false;          // a field that is read from a tag that goes keeps its value, also where a tag that stays has another
    std::vector<Field> all_fields_;   // those of AG4 and the named ones it knows of
    ResolvedEdits out_;
    EditSet moved_;
    std::vector<Field> unmoved_;
    std::vector<const TagInstance*> dropped_;
    std::vector<Target> targets_;
};

// The batches of the resolver as single fields, for the codecs of MP4 and ASF.
TagEdits with_single_fields(const TagEdits& edits, const FileModel& model) {
    std::vector<TagEdit> tags;
    for (const TagEdit& e : edits.tags()) {
        const auto t = std::find_if(model.tags.begin(), model.tags.end(), [&](const TagInstance& x) { return x.id == e.tag_id; });
        const std::optional<RuleTag> kind = t != model.tags.end() ? rule_tag_of(*t, model.format.container) : kind_of_type(e.new_type, model.format.container);
        if (!kind || !takes_single_fields(*kind)) {
            tags.push_back(e);
            continue;
        }
        TagEdit out{e.tag_id, e.new_type, e.removed, {}, e.id3v1_items, {}};
        for (const TagChange& c : e.changes) {
            if (const auto* b = std::get_if<ResolvedBatch>(&c)) std::copy(b->edits.edits().begin(), b->edits.edits().end(), std::back_inserter(out.changes));
            else out.changes.push_back(c);
        }
        tags.push_back(std::move(out));
    }
    return TagEdits::of_entries(std::move(tags));
}

}  // namespace

bool written_by_rules(Container container, const ConfigValues& config) {
    const std::optional<RuleGroup> g = rule_group(container);
    if (!g) return false;
    const GroupRules& rules = config.tag_rules()[*g];
    return has_defaults(*g) || !rules.write.automatic || !rules.remove.automatic;
}

bool written_by_rules(Container container, const ConfigValues& config, const TagEdits& edits) {
    if (written_by_rules(container, config)) return true;
    const std::optional<RuleGroup> g = rule_group(container);
    if (!g) return false;
    const FieldView view{&config.field_setup(), &edits.names()};
    const RuleList none;
    const auto asks = [&](Field f) {   // a name, a map or a list of its own
        if (is_named(f) || &view.list(*g, RuleListKind::Write, f, none) != &none) return true;
        for (size_t k = 0; k < kMapKinds; ++k)
            if (group_has_kind(*g, static_cast<MapKind>(k)) && view.entries(static_cast<MapKind>(k), f)) return true;
        return false;
    };
    const std::vector<FieldSegment>& all = edits.segments();
    return std::any_of(all.begin(), all.end(), [&](const FieldSegment& s) { return std::any_of(s.edits.edits().begin(), s.edits.edits().end(), [&](const FieldEdit& e) { return asks(e.field); }); });
}

bool general_fields_writable(Container container, const ConfigValues& config, const FieldView& view, Field field) {
    const std::optional<RuleGroup> g = rule_group(container);
    if (!g) return true;
    const RuleList& write = view.list(*g, RuleListKind::Write, field, config.tag_rules()[*g].write);
    return write.automatic || write.count > 0;
}

WritePlan plan_by_rules(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config, uint32_t comment_stamp) {
    Resolver resolver(model, src, edits, config);
    ResolvedEdits resolved = resolver.run();
    resolved.by_rules = true;
    const Container c = model.format.container;
    if (c == Container::MpegAudio || c == Container::Flac || is_ape_audio(c)) {   // the planners that write a batch as ag4_set_field does without a list
        WritePlan direct = c == Container::MpegAudio ? plan_mpeg_tags(model, src, resolved, config) : c == Container::Flac ? plan_flac_tags(model, src, resolved, config) : plan_ape_audio_tags(model, src, resolved, config);
        resolver.warn_still_read(direct);
        return direct;
    }
    const TagEdits flat = with_single_fields(Resolver::flattened(resolved), model);
    WritePlan plan = is_aac(c)             ? plan_aac_tags(model, src, flat, config)
                     : c == Container::Tta ? plan_tta_tags(model, src, flat, config)
                     : c == Container::Musepack ? plan_musepack_tags(model, src, flat, config)
                     : c == Container::Ogg ? plan_ogg_tags(model, src, flat, config)
                     : c == Container::Mp4 ? plan_mp4_tags(model, src, flat, config)
                     : c == Container::Aiff ? plan_aiff_tags(model, src, flat, config, comment_stamp)
                     : rule_group(c) == RuleGroup::Wav ? plan_wav_tags(model, src, flat, config)
                                           : plan_asf_tags(model, src, flat, config);
    plan.warnings.insert(plan.warnings.begin(), resolved.warnings.begin(), resolved.warnings.end());
    plan.infos.insert(plan.infos.begin(), resolved.infos.begin(), resolved.infos.end());
    resolver.warn_still_read(plan);
    return plan;
}

}  // namespace ag4
