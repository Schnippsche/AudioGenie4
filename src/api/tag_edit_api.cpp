// SPDX-License-Identifier: LGPL-2.1-or-later
// The changes per tag and per item (concept 9, design 2026-11-04): they are kept in the handle until ag4_save_changes.
#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/utf8.hpp"
#include "images/image_info.hpp"
#include "session/analyze.hpp"
#include "session/file.hpp"
#include "session/ids.hpp"
#include "tags/aiff_text_write.hpp"
#include "tags/ape.hpp"
#include "tags/ape_write.hpp"
#include "tags/check_field.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"
#include "tags/id3v1_write.hpp"
#include "tags/mapped_fields.hpp"
#include "tags/id3v2.hpp"
#include "tags/id3v2_frames.hpp"
#include "tags/id3v2_write.hpp"
#include "tags/r128_gain.hpp"
#include "tags/mp4_ilst_write.hpp"
#include "tags/asf_attributes_write.hpp"
#include "tags/mp4_mdta_write.hpp"
#include "write/asf_layout.hpp"
#include "tags/mp4_udta_write.hpp"
#include "tags/riff_info_write.hpp"
#include "tags/values.hpp"
#include "tags/vorbis_comment_write.hpp"
#include "text/encoding.hpp"
#include "write/aac_plan.hpp"
#include "write/aiff_layout.hpp"
#include "write/ape_audio_plan.hpp"
#include "write/mp4_tag_plan.hpp"
#include "write/plan_regions.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using ag4::Failure;

// P1: what a picture item and a run of PICTURE blocks take instead of the item and field calls.
constexpr const char* kPictureCalls = "a picture is replaced by ag4_remove_picture and ag4_add_picture";

bool is_riff_wave(ag4::Container c) { return c == ag4::Container::Wav || c == ag4::Container::Rifx || c == ag4::Container::Rf64 || c == ag4::Container::Bw64; }

// WAV and AIFF (AIFF-C too): the tags of a form of chunks, an ID3v2 chunk among them that is another type than the ID3v2 tag in front of the form (Q8).
bool is_chunk_form(ag4::Container c) { return is_riff_wave(c) || c == ag4::Container::Aiff; }

void require_tag_writable(const ag4_file& file) {
    if (file.access.state() == ag4::FileState::Invalid) throw Failure(AG4_WRONG_STATE, "the handle is invalid: the file changed, or a save failed; only reading and close are left");
    if (file.source.io) throw Failure(AG4_UNSUPPORTED, "a handle with custom I/O cannot be saved: the library never writes into the application's stream");
    const ag4::Container c = file.model.format.container;
    if (c != ag4::Container::MpegAudio && c != ag4::Container::Flac && !is_chunk_form(c) && !ag4::is_ape_audio(c) && !ag4::is_aac(c) && c != ag4::Container::Tta && c != ag4::Container::Musepack && c != ag4::Container::Mp4 && c != ag4::Container::Ogg && c != ag4::Container::Asf)
        throw Failure(AG4_UNSUPPORTED, "changes per tag are written only in MPEG audio, FLAC, WAV, AIFF, Monkey's Audio, WavPack, TTA, Musepack, raw AAC, MP4, Ogg and ASF files");
    // N7 ended (step 6: FLAC 6a, MPEG audio 6b, WAV files 6c, AIFF files 6d): the general fields are resolved at the save, beside the changes per tag
}

void note_change(ag4_file& file) {
    if (file.access.state() == ag4::FileState::Analyzed) file.access.transition(ag4::FileState::Modified);
}

// A tag of the model that is still there, or a new tag of this set of changes.
struct Target {
    const ag4::TagInstance* tag = nullptr;   // nullptr: a new tag
    ag4::TagType type = ag4::TagType::None;
};

Target target_of(const ag4_file& h, int64_t tag_id) {
    if (tag_id > 0)
        if (const ag4::TagEdit* e = h.tag_edits.find(static_cast<uint64_t>(tag_id))) {
            if (e->removed) throw Failure(AG4_NOT_FOUND, "the tag with the ID " + std::to_string(tag_id) + " was removed");
            if (e->new_type != ag4::TagType::None) return {nullptr, e->new_type};
        }
    const ag4::TagInstance& t = h.model.tags[ag4::lookup_id(h, tag_id, ag4::IdEntry::What::Tag, "tag").tag_index];
    if (h.model.format.container == ag4::Container::Mp4 && !ag4::mp4_box_tag(t.type) && !ag4::mp4_outer_tag(t))
        throw Failure(AG4_UNSUPPORTED, "the chapters of an MP4 file cannot be changed yet");
    if (t.type == ag4::TagType::MusepackChapters) throw Failure(AG4_UNSUPPORTED, "the chapters of a Musepack file are read, not written");
    if (t.type == ag4::TagType::MusepackGain) throw Failure(AG4_UNSUPPORTED, "the gain in the stream of a Musepack file is read, not written: ReplayGain values go into a tag");
    return {&t, t.type};
}

ag4::Field field_of(int32_t field) {
    if (field <= AG4_FIELD_NONE || field > AG4_FIELD_REPLAYGAIN_ALBUM) throw Failure(AG4_INVALID_ARGUMENT, "the field " + std::to_string(field) + " is not one of AG4_FIELD_*");
    return static_cast<ag4::Field>(field);
}

void check_value(const ag4_file& file, const char* value) {
    if (!value) throw Failure(AG4_INVALID_ARGUMENT, "value must not be null");
    const std::string utf8(value);
    if (utf8.size() > file.config.limits().max_tag_size) throw Failure(AG4_LIMIT_EXCEEDED, "the value of " + std::to_string(utf8.size()) + " bytes is above MaxTagSize");
    try {
        (void)ag4::utf8_to_utf16(utf8);
    } catch (const std::exception&) {
        throw Failure(AG4_INVALID_ARGUMENT, "the value is not valid UTF-8");
    }
}

// The types ag4_add_tag creates around the audio: ID3v2.3 and ID3v2.4 in front, APE and ID3v1 behind.
bool around_audio_type(ag4::TagType t) { return t == ag4::TagType::Id3v1 || t == ag4::TagType::Id3v2_3 || t == ag4::TagType::Id3v2_4 || ag4::is_ape(t); }

bool holds_type(const ag4_file& h, ag4::TagType wanted) {   // after the changes so far
    const auto same = [&](ag4::TagType t) {   // all ID3v2 versions are one type, and so are APE v1 and v2
        return ag4::is_id3v2(wanted) ? ag4::is_id3v2(t) : ag4::is_ape(wanted) ? ag4::is_ape(t) : t == wanted;
    };
    for (const ag4::TagInstance& t : h.model.tags) {
        const ag4::TagEdit* e = h.tag_edits.find(t.id);
        if (ag4::is_id3v2(t.type) && t.position == ag4::TagPosition::End) continue;   // an appended ID3v2.4 tag: a new one goes to the start
        if (same(t.type) && !(e && e->removed)) return true;
    }
    for (const ag4::TagEdit& e : h.tag_edits.tags())
        if (e.new_type != ag4::TagType::None && same(e.new_type)) return true;
    return false;
}

// WAV and AIFF (Q8): the ID3v2 chunk (`id3 ` of WAV, `ID3 ` of AIFF) and the ID3v2 tag in front of the form are two types, and any of the three ID3v2 types the
// call creates makes the chunk.  Whether the file holds a tag of the type of `wanted` (the text of the form, RiffInfo or AiffText, or the chunk) after the changes
// so far; a new tag counts (P8 of 4b, P7 of 4c: a new tag beside one that stays, and a second new one, are refused here).
bool holds_form_type(const ag4_file& h, ag4::TagType wanted) {
    const ag4::TagType text = h.model.format.container == ag4::Container::Aiff ? ag4::TagType::AiffText : ag4::TagType::RiffInfo;
    const bool chunk = wanted != text;
    for (const ag4::TagInstance& t : h.model.tags) {
        const ag4::TagEdit* e = h.tag_edits.find(t.id);
        if (t.type == (chunk ? ag4::TagType::Id3v2InContainer : text) && !(e && e->removed)) return true;
    }
    for (const ag4::TagEdit& e : h.tag_edits.tags()) {
        if (e.new_type == ag4::TagType::None) continue;
        if (chunk ? (e.new_type == ag4::TagType::Id3v2_3 || e.new_type == ag4::TagType::Id3v2_4 || e.new_type == ag4::TagType::Id3v2InContainer) : e.new_type == text) return true;
    }
    return false;
}

// ---- AIFF: the runs of text chunks (step 4c, plan 2026-11-12-tag-level-aiff.md: P1 to P7, Q9 to Q11)

// The chunks of the run of `tag` as the layout has them: the children of the form whose header lies in the tag's range (the tag's range ends with the payload of
// the last chunk; its leaf is a byte longer for an odd last chunk); none for a new run.  Only the IDs and offsets: the calls replay without a source.
std::vector<ag4::AiffRunChunk> aiff_run_chunks(const ag4_file& h, const ag4::TagInstance* tag) {
    std::vector<ag4::AiffRunChunk> out;
    if (!tag) return out;
    for (const ag4::LayoutNode& top : h.model.layout.children)
        for (const ag4::LayoutNode& n : top.children)
            if (n.name != "header" && n.range.offset >= tag->range.offset && n.range.offset < tag->range.end()) out.push_back(ag4::AiffRunChunk{n.name, n.range.offset, 0});
    return out;
}

// The live items and chunks of a run as the changes so far leave them (the codec's replay, without a source).  nullopt when the changes cannot be replayed (a
// damaged run with changes, P3, a comment above 65,535 bytes by the Comment field): the save refuses them too, so that nothing is written.
std::optional<ag4::AiffTextLive> aiff_live(const ag4_file& h, uint64_t tag_id, const ag4::TagInstance* tag) {
    try {
        const ag4::TagEdit* e = h.tag_edits.find(tag_id);
        static const std::vector<ag4::TagChange> none;
        return ag4::aiff_text_live(tag, aiff_run_chunks(h, tag), e ? e->changes : none);
    } catch (const Failure&) {
        return std::nullopt;
    }
}

// Q9: NAME, AUTH, "(c) " and COMT are once per FORM.  The tag of another run (of the file and not removed, or new) that holds a chunk of `id` after the changes
// so far, else 0.  A run whose changes cannot be replayed holds nothing here: the save refuses its changes, and a call on this run never fails with its message.
uint64_t aiff_run_holding(const ag4_file& h, uint64_t tag_id, const std::string& id) {
    const auto holds = [&](uint64_t other, const ag4::TagInstance* tag) {
        const std::optional<ag4::AiffTextLive> live = aiff_live(h, other, tag);
        return live && std::find(live->chunk_ids.begin(), live->chunk_ids.end(), id) != live->chunk_ids.end();
    };
    for (const ag4::TagInstance& t : h.model.tags) {
        if (t.type != ag4::TagType::AiffText || t.id == tag_id) continue;
        if (const ag4::TagEdit* e = h.tag_edits.find(t.id); e && e->removed) continue;
        if (holds(t.id, &t)) return t.id;
    }
    for (const ag4::TagEdit& e : h.tag_edits.tags())
        if (e.new_type == ag4::TagType::AiffText && e.tag_id != tag_id && holds(e.tag_id, nullptr)) return e.tag_id;
    return 0;
}

void refuse_other_run(const ag4_file& h, uint64_t tag_id, const std::string& id) {
    if (const uint64_t other = aiff_run_holding(h, tag_id, id))
        throw Failure(AG4_UNSUPPORTED, "the " + ag4::aiff_shown_id(id) + " chunk is in another run of text chunks (the tag " + std::to_string(other) + "): change it there");
}

void refuse_damaged_run(const ag4::TagInstance* tag) {
    if (tag && tag->damaged) throw Failure(AG4_UNSUPPORTED, "the text chunks are damaged: they can be removed, not changed");   // rule 9
}

void check_aiff_ascii(const std::string& value) {   // A5, N3: it depends only on the value
    if (!ag4::aiff_text_holds(value)) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the AIFF text chunks hold only ASCII (0x01 to 0x7F)");
}

void check_aiff_comment(const std::string& value) {   // P6: the count of a comment is 16 bits
    if (value.size() > ag4::kAiffMaxComment) throw Failure(AG4_VALUE_TOO_LARGE, "a comment of the COMT chunk holds at most 65,535 bytes");
}

bool is_asf_items(ag4::TagType t) { return ag4::asf_attribute_object(t).has_value(); }

const char* asf_items_name(ag4::AsfAttributeObject which) {
    switch (which) {
        case ag4::AsfAttributeObject::Content: return "texts of the Content Description Object";
        case ag4::AsfAttributeObject::Extended: return "attributes of the Extended Content Description Object";
        case ag4::AsfAttributeObject::Metadata: return "attributes of the Metadata Object";
        case ag4::AsfAttributeObject::Library: break;
    }
    return "attributes of the Metadata Library Object";
}

// The tags whose changes are tried at the call, by the codec that writes them.
// The tags inside the boxes of an MP4 file whose items are boxes: the iTunes and the QuickTime metadata, the user data and the 3GPP boxes (ID32 holds an ID3v2 tag);
// and the four attribute objects of an ASF file.
bool is_mp4_items(ag4::TagType t) { return t == ag4::TagType::Mp4Ilst || t == ag4::TagType::Mp4Mdta || t == ag4::TagType::Mp4Udta || t == ag4::TagType::Asset3gpp || is_asf_items(t); }

const char* mp4_items_name(ag4::TagType t) {
    if (const auto which = ag4::asf_attribute_object(t)) return asf_items_name(*which);
    return t == ag4::TagType::Mp4Ilst   ? "iTunes metadata (ilst)"
           : t == ag4::TagType::Mp4Mdta ? "QuickTime metadata (mdta)"
           : t == ag4::TagType::Mp4Udta ? "QuickTime user data"
                                        : "3GPP boxes";
}

void refuse_damaged_items(const ag4::TagInstance* tag) {
    if (tag && tag->damaged) throw Failure(AG4_UNSUPPORTED, std::string("the ") + mp4_items_name(tag->type) + " are damaged: they can be removed, not changed");   // rule 9, S5, S20
}

// The version the frames of an ID3v2 tag are written in: that of the tag (the `id3 ` chunk of a WAV file keeps its own), and for v2.2 the configured one.
uint8_t id3v2_version(const ag4_file& h, const Target& t) {
    if (t.type == ag4::TagType::Id3v2InContainer && t.tag && (t.tag->version_major == 3 || t.tag->version_major == 4)) return static_cast<uint8_t>(t.tag->version_major);
    return t.type == ag4::TagType::Id3v2_4 ? 4 : t.type == ag4::TagType::Id3v2_3 ? 3 : static_cast<uint8_t>(h.config.get_int(AG4_OPT_ID3V2_VERSION));
}

// The version an APE tag is written in: a tag keeps its own, a new one has the version of the type it was created with.
uint32_t ape_version(const Target& t) { return t.type == ag4::TagType::Ape1 ? 1000 : 2000; }

// An ID3v2 tag in front of or behind the audio, and the one inside an `id3 ` chunk of a WAV file (P12): the same frames and the same calls.
bool is_id3v2_family(ag4::TagType t) { return ag4::is_id3v2(t) || t == ag4::TagType::Id3v2InContainer; }

// bext, cart and DISP: tags of WAV chunks with fixed fields, which can be removed and not changed (P11, Q12).
bool is_wav_chunk_tag(ag4::TagType t) { return t == ag4::TagType::RiffBext || t == ag4::TagType::RiffCart || t == ag4::TagType::RiffDisp; }

// The ID3v2 tag in an ID32 box; that of a chunk is judged by its own planner.
void refuse_damaged_id32(const ag4_file& h, const Target& t) {
    if (h.model.format.container == ag4::Container::Mp4 && t.type == ag4::TagType::Id3v2InContainer && t.tag && t.tag->damaged)
        throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag in ID32 is damaged: it can be removed, not changed");
}

// Which fields the tag type holds, and whether the value fits, as far as that depends only on the tag.
// Whether the tag takes changes of a field at all.
void check_field_target(const ag4_file& h, const Target& t) {
    refuse_damaged_id32(h, t);
    if (ag4::is_ape(t.type) && t.tag) ag4::ape_check_tag(*t.tag);
    if (t.type == ag4::TagType::VorbisComment && t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the Vorbis comment is damaged: it can be removed, not changed");   // rule 9
    if (t.type == ag4::TagType::FlacPictures) throw Failure(AG4_UNSUPPORTED, kPictureCalls);   // P10, P1
    if (t.type == ag4::TagType::RiffInfo && t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the INFO list is damaged: it can be removed, not changed");   // rule 9
    if (t.type == ag4::TagType::AiffText) refuse_damaged_run(t.tag);   // Q9 needs the tag's ID: ag4_set_tag_field checks it
    if (is_mp4_items(t.type)) refuse_damaged_items(t.tag);
}

ag4::TagFlavour flavour_of(const ag4_file& h, const Target& t) {
    return {id3v2_version(h, t), ape_version(t), h.model.format.codec == ag4::Codec::Opus, h.config.get_enum<ag4::TextFallback>(AG4_OPT_TEXT_FALLBACK)};
}

void check_field(const ag4_file& h, const Target& t, ag4::Field f, const std::string* value) {
    check_field_target(h, t);
    ag4::check_field_of_tag(t.type, flavour_of(h, t), f, value);
}

// The changes a set (`value`) or a removal of the field is in this tag by the map of the handle; nothing without a line for it: the field is what AG4 makes of it.
std::optional<std::vector<ag4::TagChange>> mapped_changes(const ag4_file& h, const Target& t, ag4::Field f, const std::string* value) {
    const ag4::FieldView view{&h.config.field_setup(), nullptr};
    const std::optional<ag4::MapKind> kind = ag4::map_kind_of(t.type);
    if (!kind || !view.entries(*kind, f)) return std::nullopt;
    check_field_target(h, t);
    const ag4::TagFlavour flavour = flavour_of(h, t);
    std::vector<ag4::TagChange> changes = ag4::changes_of_field(view, t.type, flavour, t.tag, f, value);
    if (changes.empty()) throw Failure(AG4_UNSUPPORTED, std::string("the map of the field ") + ag4::field_name(f) + " names no entry this tag has a place for");
    for (const ag4::TagChange& c : changes) {
        if (const auto* e = std::get_if<ag4::FieldEdit>(&c)) ag4::check_field_of_tag(t.type, flavour, e->field, e->value ? &*e->value : nullptr);
        else if (const auto* i = std::get_if<ag4::ItemChange>(&c); i && i->op == ag4::ItemOp::SetEntry) ag4::check_entry_value(t.type, flavour, {false, i->key, i->description}, i->text);
    }
    return changes;
}

// ---- the native items

// ID3v2.3.0 and 2.4.0, "frame ID": four characters A-Z, 0-9.
bool valid_id3v2_key(const std::string& key) {
    return key.size() == 4 && std::all_of(key.begin(), key.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
}

// Which arguments the form of the frame has (the table of the plan, by ID3v2.4.0 frames 4.2, 4.3, 4.8, 4.10).
void check_text_key(const std::string& key, const std::string& description, const std::string& language) {
    const bool comment = key == "COMM" || key == "USLT";
    const bool user = key == "TXXX" || key == "WXXX";
    if (!comment && !ag4::id3v2_is_text_frame(key) && key[0] != 'W') throw Failure(AG4_UNSUPPORTED, "the frame " + key + " has no text form: use ag4_set_item_bytes");
    if (!comment && !language.empty()) throw Failure(AG4_INVALID_ARGUMENT, "the frame " + key + " has no language");
    if (!comment && !user && !description.empty()) throw Failure(AG4_INVALID_ARGUMENT, "the frame " + key + " has no description");
}

void check_bytes_key(const std::string& key, const std::vector<std::byte>& bytes) {
    if (bytes.empty()) throw Failure(AG4_INVALID_ARGUMENT, "the frame " + key + " has at least one byte");
}

// A URL is ISO-8859-1, and a frame has at least one byte: refused where it depends only on the key.  `key` may be the three letters of a v2.2 frame.
void check_url(const std::string& key, const std::string& value) {
    if (key[0] != 'W') return;
    if (value.empty() && key != "WXXX" && key != "WXX") throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the URL frame " + key + " must not be empty: a frame has at least one byte");
    for (const char32_t cp : ag4::utf8_code_points(value, key.c_str()))
        if (cp > 0xFF) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the URL frame " + key + " has a character that ISO-8859-1 cannot hold");
}

// The field of an item of an ID3v1 tag: the inverse of id3v1_field; TAG+ and SPEED are no fields.
ag4::Field id3v1_field_of(const std::string& key) {
    for (const ag4::Field f : {ag4::Field::Title, ag4::Field::Artist, ag4::Field::Album, ag4::Field::Year, ag4::Field::Comment, ag4::Field::Track, ag4::Field::Genre})
        if (ag4::id3v1_field(f) == key) return f;
    throw Failure(AG4_UNSUPPORTED, "an ID3v1 tag has no writable item " + key);
}

// The target of an item ID: an item of the model, or an item this set of changes created.
struct ItemTarget {
    uint64_t tag_id = 0;
    const ag4::Item* item = nullptr;   // nullptr: created by this set of changes
    std::string key;                   // ID3v2: the key of the item
    ag4::Field id3v1 = ag4::Field::None;   // ID3v1: the field of an item this set of changes created
    ag4::ItemOp created = ag4::ItemOp::Remove;   // an item this set created: SetText or SetBytes, the change that made it (APE: its kind)
};

// An ID above the model is an item this set of changes created; every other ID goes through the index of the model.
ItemTarget item_target(const ag4_file& h, int64_t item_id) {
    const uint64_t id = item_id > 0 ? static_cast<uint64_t>(item_id) : 0;
    if (h.tag_edits.item_removed(id)) throw Failure(AG4_NOT_FOUND, "the item with the ID " + std::to_string(item_id) + " was removed");
    if (id > h.largest_model_id())
        for (const ag4::TagEdit& e : h.tag_edits.tags()) {
            for (const auto& [provisional, field] : e.id3v1_items)
                if (provisional == id) return {e.tag_id, nullptr, {}, field};
            for (const ag4::TagChange& c : e.changes)
                if (const auto* i = std::get_if<ag4::ItemChange>(&c); i && i->target == id) return {e.tag_id, nullptr, i->key, ag4::Field::None, i->op};
        }
    const ag4::IdEntry& entry = ag4::lookup_id(h, item_id, ag4::IdEntry::What::Item, "item");
    if (entry.parent_id != 0) throw Failure(AG4_UNSUPPORTED, "a subframe of a chapter cannot be changed yet");
    const uint64_t tag = h.model.tags[entry.tag_index].id;
    if (const ag4::TagEdit* e = h.tag_edits.find(tag); e && e->removed) throw Failure(AG4_NOT_FOUND, "the tag of the item was removed");
    return {tag, entry.item, entry.item->key, ag4::Field::None};
}

ag4_status set_id3v1_item(ag4_file& h, int64_t tag_id, const Target& t, const std::string& key, const std::string& description, const std::string& language, const std::string* text, int64_t* item_id) {
    if (!text) throw Failure(AG4_UNSUPPORTED, "the items of an ID3v1 tag are texts: use ag4_set_item_text");
    if (!description.empty() || !language.empty()) throw Failure(AG4_INVALID_ARGUMENT, "an item of an ID3v1 tag has no description and no language");
    const ag4::Field field = id3v1_field_of(key);
    check_field(h, t, field, text);
    uint64_t id = 0;
    if (t.tag)
        for (const ag4::Item& i : t.tag->items)
            if (i.key == key && !h.tag_edits.item_removed(i.id)) {
                id = i.id;
                break;
            }
    if (const ag4::TagEdit* e = h.tag_edits.find(static_cast<uint64_t>(tag_id)); !id && e)
        for (const auto& [provisional, f] : e->id3v1_items)
            if (f == field && !h.tag_edits.item_removed(provisional)) {
                id = provisional;
                break;
            }
    ag4::TagEdit& e = h.tag_edits.of(static_cast<uint64_t>(tag_id));
    if (!id) {   // a blank slot has no item
        id = h.take_id();
        e.id3v1_items.emplace_back(id, field);
    }
    h.tag_edits.append(static_cast<uint64_t>(tag_id), ag4::FieldEdit{field, *text});
    if (item_id) *item_id = static_cast<int64_t>(id);
    note_change(h);
    return AG4_OK;
}

// The bytes of a frame as the reader of the library sees them, so that an identity means the same as for a frame of a file.
ag4::Item decoded_frame(const ag4_file& h, const Target& t, const std::string& key, const std::vector<std::byte>& body) {
    const uint8_t version = id3v2_version(h, t);
    const auto append_text = [](std::vector<std::byte>& out, std::string_view s) {
        const std::span<const std::byte> bytes = std::as_bytes(std::span(s));   // no push_back per byte: a false -Wfree-nonheap-object of gcc 14 at -O3
        out.insert(out.end(), bytes.begin(), bytes.end());
    };
    const uint64_t frame_size = uint64_t{10} + body.size();
    std::vector<std::byte> tag;
    tag.reserve(static_cast<size_t>(10 + frame_size));
    append_text(tag, "ID3");
    tag.push_back(static_cast<std::byte>(version));
    tag.insert(tag.end(), 2, std::byte{0});
    const auto tag_size = ag4::id3v2_synchsafe(frame_size);
    tag.insert(tag.end(), tag_size.begin(), tag_size.end());
    append_text(tag, key);
    if (version == 4) {
        const auto size = ag4::id3v2_synchsafe(body.size());
        tag.insert(tag.end(), size.begin(), size.end());
    } else {
        for (const int shift : {24, 16, 8, 0}) tag.push_back(static_cast<std::byte>((body.size() >> shift) & 0xFF));
    }
    tag.insert(tag.end(), 2, std::byte{0});
    tag.insert(tag.end(), body.begin(), body.end());
    const ag4::MemorySource src{std::span<const std::byte>(tag)};
    const ag4::Limits limits = h.config.limits();
    ag4::Budget budget(limits);
    ag4::Diagnostics diagnostics;
    ag4::Id3v2Read read = ag4::read_id3v2(src, 0, tag.size(), h.config.get_enum<ag4::TextFallback>(AG4_OPT_TEXT_FALLBACK), limits, budget, diagnostics);
    if (read.tag.items.size() != 1) throw Failure(AG4_INVALID_ARGUMENT, "the bytes of the frame " + key + " cannot be read as that frame");
    return std::move(read.tag.items.front());
}

// The PRIV with these bytes, in the file or in this set of changes: the standard allows no second one (ID3v2.4.0 frame 4.27).  0 without one.
uint64_t identical_priv(const ag4_file& h, int64_t tag_id, const Target& t, const std::vector<std::byte>& bytes, const ag4::Item& decoded) {
    if (t.tag) {
        const auto zero = std::find(bytes.begin(), bytes.end(), std::byte{0});
        const std::vector<std::byte> value(zero == bytes.end() ? zero : zero + 1, bytes.end());
        const std::unique_ptr<ag4::ByteSource> src = ag4::reopen(h);
        for (const ag4::Item& i : t.tag->items) {
            if (i.key != "PRIV" || i.kind != ag4::ItemKind::Binary || !i.payload || i.description != decoded.description || h.tag_edits.item_removed(i.id)) continue;
            ag4::StoredValue stored;
            stored.payload = *i.payload;
            stored.transform = i.transform;
            stored.value_offset = i.value_offset;
            stored.value_size = i.value_size;
            if (ag4::read_value(*src, stored, h.config.limits(), h.config.limits().max_tag_size) == value) return i.id;
        }
    }
    if (const ag4::TagEdit* e = h.tag_edits.find(static_cast<uint64_t>(tag_id)))
        for (const ag4::TagChange& c : e->changes)
            if (const auto* i = std::get_if<ag4::ItemChange>(&c); i && i->op == ag4::ItemOp::SetBytes && i->key == "PRIV" && i->bytes == bytes && !h.tag_edits.item_removed(i->target)) return i->target;
    return 0;
}

// The rule of id3v2_same_identity for an item this set of changes created: no language wanted finds any language; a frame created without one holds XXX.
bool same_language(const std::string& created, const std::string& wanted) { return wanted.empty() || (created.empty() ? std::string("XXX") : created) == wanted; }

// One frame of a key as it stands after the changes so far: of the file (and not removed), or created by this set.  What a frame holds is what the last change gave it, so
// that an identity holds against the pending changes too.
struct FrameNow {
    uint64_t id = 0;
    const ag4::Item* item = nullptr;           // of the file; nullptr: created by this set
    const ag4::ItemChange* set = nullptr;      // the last set of this frame, SetText or SetBytes
    std::optional<std::string> url;            // the text the last set or replace gave it
};

std::vector<FrameNow> frames_now(const ag4_file& h, int64_t tag_id, const Target& t, const std::string& key) {
    std::vector<FrameNow> out;
    if (t.tag)
        for (const ag4::Item& i : t.tag->items)
            if (!h.tag_edits.item_removed(i.id) && ag4::id3v2_written_key(i.key, t.tag->version_major, id3v2_version(h, t)) == key) out.push_back({i.id, &i, nullptr, std::nullopt});
    const ag4::TagEdit* e = h.tag_edits.find(static_cast<uint64_t>(tag_id));
    if (!e) return out;
    for (const ag4::TagChange& change : e->changes) {
        const auto* c = std::get_if<ag4::ItemChange>(&change);
        if (!c || c->op == ag4::ItemOp::Remove || c->op == ag4::ItemOp::AppendText || h.tag_edits.item_removed(c->target)) continue;
        auto at = std::find_if(out.begin(), out.end(), [&](const FrameNow& n) { return n.id == c->target; });
        // an AddPicture is a live frame of its key too (P4), with its description; a withdrawn one has its ID noted as removed
        const bool sets = c->op == ag4::ItemOp::SetText || c->op == ag4::ItemOp::SetBytes || (c->op == ag4::ItemOp::AddPicture && !c->withdrawn);
        if (at == out.end()) {
            if (!sets || c->key != key || c->target <= h.largest_model_id()) continue;
            out.push_back({c->target, nullptr, nullptr, std::nullopt});
            at = out.end() - 1;
        }
        if (sets) at->set = c;
        if (c->op != ag4::ItemOp::AddPicture) at->url = c->text;
    }
    return out;
}

// The URL a frame holds now, or nullptr.
const std::string* url_now(const FrameNow& n) {
    if (n.url) return &*n.url;
    return n.item && n.item->texts.size() == 1 ? &n.item->texts.front() : nullptr;
}

// The stored bodies of opaque frames of the file: read when they are needed, through one reopen.
class StoredBodies {
public:
    explicit StoredBodies(const ag4_file& h) : h_(h) {}

    // The body of an opaque frame with compression and unsynchronisation undone; nothing for a frame that cannot be read so, which then matches nothing.  The inflated bytes of one call
    // together stay within MaxDecompressedPerTag: past it a compressed frame matches nothing.  A failed inflating has used an unknown part of that, so it counts as all of it.
    std::optional<std::vector<std::byte>> of(const ag4::Item& i) {
        if (i.encrypted || i.kind != ag4::ItemKind::Opaque || !i.payload) return std::nullopt;
        const bool compressed = (i.transform & ag4::kTransformZlib) != 0;
        ag4::Limits limits = h_.config.limits();
        if (compressed) {
            if (inflated_ >= limits.max_decompressed_per_tag) return std::nullopt;
            limits.max_decompressed_per_tag -= inflated_;
        }
        if (!src_) src_ = ag4::reopen(h_);
        ag4::StoredValue stored;
        stored.payload = *i.payload;
        stored.transform = i.transform;
        stored.value_offset = i.value_offset;
        stored.value_size = i.value_size;
        try {
            std::vector<std::byte> body = ag4::read_value(*src_, stored, limits, limits.max_tag_size);
            if (compressed) inflated_ += body.size();
            return body;
        } catch (const Failure& f) {
            if (f.status() != AG4_LIMIT_EXCEEDED && f.status() != AG4_INVALID_STRUCTURE) throw;
            if (compressed) inflated_ = h_.config.limits().max_decompressed_per_tag;
            return std::nullopt;
        }
    }

private:
    const ag4_file& h_;
    std::unique_ptr<ag4::ByteSource> src_;
    uint64_t inflated_ = 0;
};

// What names a frame now, from the frames the reader decodes, the last change, or the stored body; nothing for a frame whose head cannot be read.
std::optional<ag4::Id3v2FrameHead> head_now(const ag4_file& h, StoredBodies& stored, const std::string& key, const FrameNow& n) {
    const ag4::TextFallback fallback = h.config.get_enum<ag4::TextFallback>(AG4_OPT_TEXT_FALLBACK);
    if (n.set) {
        ag4::Id3v2FrameHead head;
        if (n.set->op == ag4::ItemOp::SetBytes)
            if (const auto read = ag4::id3v2_frame_head(key, n.set->bytes, fallback)) head = *read;
        head.description = n.set->description;
        head.language = !n.set->language.empty() ? n.set->language : n.item ? n.item->language : std::string("XXX");   // a frame created without a language holds XXX
        return head;
    }
    if (n.item->kind != ag4::ItemKind::Opaque) return ag4::Id3v2FrameHead{n.item->language, n.item->description, std::nullopt};
    const std::optional<std::vector<std::byte>> body = stored.of(*n.item);
    if (!body) return std::nullopt;
    return ag4::id3v2_frame_head(key, *body, fallback);
}

[[noreturn]] void refuse_bytes(const std::string& key) { throw Failure(AG4_INVALID_ARGUMENT, "the bytes of the frame " + key + " cannot be read as that frame"); }

// What the bytes of a frame name: the frames the reader decodes must read as that frame as well.
ag4::Id3v2FrameHead head_of_bytes(const ag4_file& h, const Target& t, const std::string& key, const std::vector<std::byte>& bytes) {
    const bool decoded_by_reader = key == "UFID" || key == "POPM" || key == "GEOB" || key == "CHAP" || key == "CTOC" || key == "COMM" || key == "USLT" || key == "WXXX" || key == "USER" || key == "TXXX" || key == "APIC";
    ag4::Id3v2FrameHead head;
    if (decoded_by_reader) {
        const ag4::Item decoded = decoded_frame(h, t, key, bytes);
        if (decoded.kind == ag4::ItemKind::Opaque) refuse_bytes(key);
        head.description = decoded.description;
    }
    if (key != "UFID" && key != "POPM" && key != "GEOB" && key != "CHAP" && key != "CTOC" && key != "TXXX" && key != "APIC") {
        const std::optional<ag4::Id3v2FrameHead> read = ag4::id3v2_frame_head(key, bytes, h.config.get_enum<ag4::TextFallback>(AG4_OPT_TEXT_FALLBACK));
        if (!read) refuse_bytes(key);
        head = *read;
    }
    return head;
}

// Where the bytes of a frame go, by the uniqueness rule of the key in the version of the tag.
struct BytesTarget {
    uint64_t id = 0;              // 0: a new frame
    bool nothing_changes = false; // the frame is in the tag: `id` names it
    std::string description, language, url;
};

BytesTarget bytes_target(const ag4_file& h, int64_t tag_id, const Target& t, const std::string& key, const std::string& description, const std::vector<std::byte>& bytes) {
    BytesTarget out;
    if (key == "PRIV") {
        const ag4::Item decoded = decoded_frame(h, t, key, bytes);
        if (decoded.kind == ag4::ItemKind::Opaque) refuse_bytes(key);   // the owner has no terminator: such a frame stays opaque, and identical ones could not be told
        if (!description.empty() && description != decoded.description)
            throw Failure(AG4_INVALID_ARGUMENT, "the description \"" + description + "\" is not the owner in the bytes of the frame PRIV, \"" + decoded.description + "\"");
        out.description = decoded.description;
        out.id = identical_priv(h, tag_id, t, bytes, decoded);
        out.nothing_changes = out.id != 0;
        return out;
    }
    const ag4::Id3v2IdentityRule rule = ag4::id3v2_identity_rule(key, id3v2_version(h, t));
    const std::vector<FrameNow> frames = frames_now(h, tag_id, t, key);
    const bool no_description = rule == ag4::Id3v2IdentityRule::Key || rule == ag4::Id3v2IdentityRule::Content || rule == ag4::Id3v2IdentityRule::Url || key == "USER";
    if (no_description && !description.empty()) throw Failure(AG4_INVALID_ARGUMENT, "the frame " + key + " has no description");
    StoredBodies stored(h);
    switch (rule) {
        case ag4::Id3v2IdentityRule::Key:
            if (!frames.empty()) out.id = frames.front().id;
            return out;
        case ag4::Id3v2IdentityRule::Url: {
            const ag4::Item decoded = decoded_frame(h, t, key, bytes);
            if (decoded.kind == ag4::ItemKind::Opaque) refuse_bytes(key);
            out.url = decoded.texts.empty() ? std::string() : decoded.texts.front();
            for (const FrameNow& n : frames)
                if (const std::string* url = url_now(n); url && *url == out.url) {
                    out.id = n.id;
                    break;
                }
            return out;
        }
        case ag4::Id3v2IdentityRule::Content: {
            const bool whole_text = key[0] == 'W' && std::find(bytes.begin(), bytes.end(), std::byte{0}) == bytes.end();   // a W frame the version does not define is read as a URL, and its bytes are that text
            const std::string as_text = ag4::decode_text(bytes, ag4::Encoding::Latin1, ag4::TextFallback::Latin1).utf8;
            for (const FrameNow& n : frames) {
                bool same = false;
                if (n.set) {
                    same = n.set->op == ag4::ItemOp::SetBytes && n.set->bytes == bytes;
                    if (!same && whole_text && n.url) same = *n.url == as_text;
                } else if (n.item->kind == ag4::ItemKind::Opaque) {
                    if (n.item->transform != ag4::kTransformNone || n.item->value_size == bytes.size()) same = stored.of(*n.item) == bytes;
                } else if (whole_text) {
                    if (const std::string* url = url_now(n)) same = *url == as_text;
                }
                if (same) {
                    out.id = n.id;
                    out.nothing_changes = true;
                    return out;
                }
            }
            return out;
        }
        case ag4::Id3v2IdentityRule::Head: {
            const ag4::Id3v2FrameHead head = head_of_bytes(h, t, key, bytes);
            if (!description.empty() && description != head.description)
                throw Failure(AG4_INVALID_ARGUMENT, "the description \"" + description + "\" is not the one in the bytes of the frame " + key + ", \"" + head.description + "\"");
            out.description = head.description;
            out.language = head.language;
            for (const FrameNow& n : frames) {
                const std::optional<ag4::Id3v2FrameHead> now = head_now(h, stored, key, n);
                if (now && now->description == head.description && (head.language.empty() || now->language == head.language)) {
                    out.id = n.id;
                    break;
                }
            }
            return out;
        }
        case ag4::Id3v2IdentityRule::OwnerAndSymbol: {
            const ag4::Id3v2FrameHead head = head_of_bytes(h, t, key, bytes);
            if (!description.empty() && description != head.description)
                throw Failure(AG4_INVALID_ARGUMENT, "the description \"" + description + "\" is not the owner in the bytes of the frame " + key + ", \"" + head.description + "\"");
            out.description = head.description;
            uint64_t by_owner = 0, by_symbol = 0;
            for (const FrameNow& n : frames) {
                const std::optional<ag4::Id3v2FrameHead> now = head_now(h, stored, key, n);
                if (!now) continue;
                if (!by_owner && now->description == head.description) by_owner = n.id;
                if (!by_symbol && now->symbol == head.symbol) by_symbol = n.id;
            }
            if (by_owner && by_symbol && by_owner != by_symbol)
                throw Failure(AG4_INVALID_ARGUMENT, "the owner in the bytes of the frame " + key + " is that of one frame, the symbol that of another: the standard allows only one of each");
            out.id = by_owner ? by_owner : by_symbol;
            return out;
        }
    }
    return out;
}

// ASCII only, never the locale: the keys of an APE tag are compared without regard to case.
bool ape_key_equal(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return lower(x) == lower(y); });
}

// The items of an APE tag after the changes so far that the key names: of the tag (not removed), then created by this set; the first decides (A2, P5).
struct ApeItemNow {
    uint64_t id = 0;
    std::string key;
    bool text = false;     // a text or a locator, or created by SetText
    bool opaque = false;
};

std::optional<ApeItemNow> ape_item_now(const ag4_file& h, int64_t tag_id, const Target& t, const std::string& key) {
    if (t.tag)
        for (const ag4::Item& i : t.tag->items)
            if (!h.tag_edits.item_removed(i.id) && ape_key_equal(i.key, key))
                return ApeItemNow{i.id, i.key, i.kind == ag4::ItemKind::Text || i.kind == ag4::ItemKind::Url, i.kind == ag4::ItemKind::Opaque};
    if (const ag4::TagEdit* e = h.tag_edits.find(static_cast<uint64_t>(tag_id)))
        for (const ag4::TagChange& change : e->changes) {
            const auto* c = std::get_if<ag4::ItemChange>(&change);
            const bool creates = c && (c->op == ag4::ItemOp::SetText || c->op == ag4::ItemOp::SetBytes || (c->op == ag4::ItemOp::AddPicture && !c->withdrawn));   // P4
            if (creates && c->target > h.largest_model_id() && !h.tag_edits.item_removed(c->target) && ape_key_equal(c->key, key))
                return ApeItemNow{c->target, c->key, c->op == ag4::ItemOp::SetText, false};
        }
    return std::nullopt;
}

// Whether a field removal of this set erased the item before now (the codec erases every text or locator item of the field's keys, P3), and no set
// by key made it again under its ID since.  Track and Disc are left to the codec: their removal keeps the item while the other part has a value.
bool ape_erased_by_field(const ag4_file& h, uint64_t tag_id, uint64_t item_id, const std::string& key) {
    const ag4::TagEdit* e = h.tag_edits.find(tag_id);
    if (!e) return false;
    bool gone = false;
    for (const ag4::TagChange& change : e->changes) {
        if (const auto* f = std::get_if<ag4::FieldEdit>(&change)) {
            if (f->value || f->field == ag4::Field::Track || f->field == ag4::Field::TrackTotal || f->field == ag4::Field::Disc || f->field == ag4::Field::DiscTotal) continue;
            for (const std::string_view k : ag4::ape_field_keys(f->field))
                if (ape_key_equal(key, k)) gone = true;
        } else if (const auto* c = std::get_if<ag4::ItemChange>(&change); c && (c->op == ag4::ItemOp::SetEntry || c->op == ag4::ItemOp::RemoveEntry)) {
            if (ape_key_equal(key, c->key)) gone = c->op == ag4::ItemOp::RemoveEntry;   // a set keeps the first item of the key
        } else if (c && c->target == item_id && (c->op == ag4::ItemOp::SetText || c->op == ag4::ItemOp::SetBytes)) {
            gone = false;
        }
    }
    return gone;
}

// A picture written as the bytes of the item `id` (0: a new one) counts for MaxPicturesPerFile (R4), unless that item is a picture already.
void check_picture_count(const ag4_file& h, uint64_t id) {
    const uint64_t limit = h.config.limits().max_pictures_per_file;
    const std::vector<uint64_t> items = ag4::picture_items_after_changes(h);
    if (items.size() >= limit && (id == 0 || std::find(items.begin(), items.end(), id) == items.end()))
        throw Failure(AG4_LIMIT_EXCEEDED, "the file would hold " + std::to_string(items.size() + 1) + " pictures, above MaxPicturesPerFile (" + std::to_string(limit) + ")");
}

ag4_status set_ape_item(ag4_file& h, int64_t tag_id, const Target& t, const std::string& key, const std::string& description, const std::string& language, const std::string* text,
                        std::vector<std::byte> bytes, int64_t* item_id) {
    if (t.tag) ag4::ape_check_tag(*t.tag);
    if (!ag4::ape_valid_key(key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + ag4::ape_printable_key(key) + "\" is no APE key: 2 to 255 characters from 0x20 to 0x7E, not ID3, TAG, OggS or MP+");
    if (!description.empty() || !language.empty()) throw Failure(AG4_INVALID_ARGUMENT, "an item of an APE tag has no description and no language");
    if (text) {
        ag4::ape_check_text(*text, ape_version(t));
    } else {
        if (ape_version(t) < 2000) throw Failure(AG4_UNSUPPORTED, "an APE v1 tag knows no binary items");
    }
    const std::optional<ApeItemNow> now = ape_item_now(h, tag_id, t, key);
    if (now) {
        if (text && !now->text) throw Failure(AG4_UNSUPPORTED, "the item " + now->key + " is binary: use ag4_set_item_bytes");
        if (!text && now->opaque) throw Failure(AG4_UNSUPPORTED, "the item " + now->key + " is kept as it is: it can only be removed");
        if (!text && now->text) throw Failure(AG4_UNSUPPORTED, "the item " + now->key + " is a text: use ag4_set_item_text");
    }
    if (!text && ag4::ape_is_cover_key(now ? now->key : key)) check_picture_count(h, now ? now->id : 0);
    const uint64_t id = now ? now->id : h.take_id();
    ag4::ItemChange c;
    c.op = text ? ag4::ItemOp::SetText : ag4::ItemOp::SetBytes;
    c.target = id;
    c.key = now ? now->key : key;
    if (text) c.text = *text;
    else c.bytes = std::move(bytes);
    h.tag_edits.append(static_cast<uint64_t>(tag_id), std::move(c));
    if (item_id) *item_id = static_cast<int64_t>(id);
    note_change(h);
    return AG4_OK;
}

// The first item of a Vorbis comment of the key after the changes so far, without regard to case: of the tag (not removed), then created by this set.
struct VorbisItemNow {
    uint64_t id = 0;
    ag4::ItemKind kind = ag4::ItemKind::Text;
    std::string key;
};

// The live fields of the comment as the changes so far leave them (the codec replays them from the model alone, so that dropped, removed and merged fields are
// told apart, and no file is touched).  nullopt when the changes cannot be replayed: the save refuses them too (P4, a damaged comment), so that nothing is written
// and what a later call finds or refuses does not matter; a set by key then hands out its provisional ID, never the ID of an item that may be gone.
std::optional<std::vector<ag4::VorbisLiveEntry>> vorbis_live(const ag4_file& h, int64_t tag_id, const Target& t) {
    try {
        const ag4::TagEdit* e = h.tag_edits.find(static_cast<uint64_t>(tag_id));
        static const std::vector<ag4::TagChange> none;
        return ag4::vorbis_live_entries(t.tag, e ? e->changes : none, h.model.format.codec == ag4::Codec::Opus);
    } catch (const Failure&) {
        return std::nullopt;
    }
}

// The first field of the key: the first live one; its first ID, or `fallback` for a field without an ID.
std::optional<VorbisItemNow> vorbis_item_now(const ag4_file& h, int64_t tag_id, const Target& t, const std::string& key, uint64_t fallback) {
    if (const auto live = vorbis_live(h, tag_id, t)) {
        for (const ag4::VorbisLiveEntry& e : *live)
            if (ape_key_equal(e.name, key)) return VorbisItemNow{e.ids.empty() ? fallback : e.ids.front(), e.kind, e.name};
        return std::nullopt;
    }
    return std::nullopt;   // no live field of the key, or the changes cannot be replayed: the provisional ID is the field's
}

ag4_status set_vorbis_item(ag4_file& h, int64_t tag_id, const Target& t, const std::string& key, const std::string& description, const std::string& language, const std::string* text,
                           int64_t* item_id) {
    if (t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the Vorbis comment is damaged: it can be removed, not changed");   // rule 9
    if (!ag4::vorbis_valid_key(key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" is no Vorbis field name: one or more characters from 0x20 to 0x7D, not '='");
    if (!description.empty() || !language.empty()) throw Failure(AG4_INVALID_ARGUMENT, "a field of a Vorbis comment has no description and no language");
    if (!text) throw Failure(AG4_UNSUPPORTED, "the fields of a Vorbis comment are texts: use ag4_set_item_text");
    const uint64_t provisional = h.take_id();
    const std::optional<VorbisItemNow> now = vorbis_item_now(h, tag_id, t, key, provisional);
    if (now && now->kind == ag4::ItemKind::Opaque)   // P3; a picture field is a text like any other (A7)
        throw Failure(AG4_UNSUPPORTED, "the field " + now->key + " of the Vorbis comment is kept as it is: a text call cannot change it");
    // P2: the change goes by key, with a provisional ID of its own as target, so that the codec warns of further fields of the key; it gives that ID to the entry it changes
    ag4::ItemChange c;
    c.op = ag4::ItemOp::SetText;
    c.target = provisional;
    c.key = key;   // Q3: as given; the codec keeps the name of an entry that is there
    c.text = *text;
    h.tag_edits.append(static_cast<uint64_t>(tag_id), std::move(c));
    if (item_id) *item_id = static_cast<int64_t>(now ? now->id : provisional);   // the live field's first ID: none of a dropped, removed or merged one
    note_change(h);
    return AG4_OK;
}

// The live subchunks of an INFO list as the changes so far leave them (the codec replays them from the model alone, so that dropped and removed subchunks are told
// apart and no file is touched).  nullopt when the changes cannot be replayed: the save refuses them too, so that nothing is written.
std::optional<std::vector<ag4::InfoLiveEntry>> info_live(const ag4_file& h, int64_t tag_id, const Target& t) {
    try {
        const ag4::TagEdit* e = h.tag_edits.find(static_cast<uint64_t>(tag_id));
        static const std::vector<ag4::TagChange> none;
        return ag4::info_live_entries(t.tag, e ? e->changes : none);
    } catch (const Failure&) {
        return std::nullopt;
    }
}

ag4_status set_info_item(ag4_file& h, int64_t tag_id, const Target& t, const std::string& key, const std::string& description, const std::string& language, const std::string* text,
                         int64_t* item_id) {
    if (t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the INFO list is damaged: it can be removed, not changed");   // rule 9
    if (!ag4::info_valid_id(key))
        throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" is no INFO subchunk ID: four characters from 0x20 to 0x7E, blanks only at the end");   // P2
    if (!description.empty() || !language.empty()) throw Failure(AG4_INVALID_ARGUMENT, "a subchunk of an INFO list has no description and no language");
    if (!text) throw Failure(AG4_UNSUPPORTED, "the subchunks of an INFO list are texts: use ag4_set_item_text");
    const std::optional<std::vector<ag4::InfoLiveEntry>> live = info_live(h, tag_id, t);
    const ag4::InfoLiveEntry* now = nullptr;   // the first live subchunk of the key, byte for byte
    if (live)
        for (const ag4::InfoLiveEntry& e : *live)
            if (!e.dropped && e.id == key) {
                now = &e;
                break;
            }
    if (live && !now && !ag4::info_new_id(key))
        throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" cannot be the ID of a new INFO subchunk: ASCII letters and digits, blanks only at the end");   // P2
    // the change goes by key, with a provisional ID of its own as target, so that the codec warns of further subchunks of the key; it gives that ID to the subchunk it changes
    const uint64_t provisional = h.take_id();
    const uint64_t id = now && !now->ids.empty() ? now->ids.front() : provisional;
    ag4::ItemChange c;
    c.op = ag4::ItemOp::SetText;
    c.target = provisional;
    c.key = key;
    c.text = *text;
    h.tag_edits.append(static_cast<uint64_t>(tag_id), std::move(c));
    if (item_id) *item_id = static_cast<int64_t>(id);
    note_change(h);
    return AG4_OK;
}

// A run of AIFF text chunks (Q9, Q10, P2): the key is the chunk ID; the first live item of the key changes, else a chunk (or a comment of the COMT the run has)
// is appended at the end of the run.  Every refusal comes before the entry of the tag is made.
ag4_status set_aiff_item(ag4_file& h, int64_t tag_id, const Target& t, const std::string& key, const std::string& description, const std::string& language, const std::string* text,
                         int64_t* item_id) {
    if (!ag4::aiff_text_key(key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" is no AIFF text chunk: NAME, AUTH, \"(c) \", ANNO or COMT");
    if (!description.empty() || !language.empty()) throw Failure(AG4_INVALID_ARGUMENT, "an AIFF text chunk has neither a description nor a language");
    if (!text) throw Failure(AG4_UNSUPPORTED, "the AIFF text chunks are texts: use ag4_set_item_text");
    refuse_damaged_run(t.tag);
    check_aiff_ascii(*text);
    if (key == "COMT") check_aiff_comment(*text);
    const uint64_t tag = static_cast<uint64_t>(tag_id);
    if (ag4::aiff_is_once_id(key)) {   // Q9, Q10: a chunk the run lacks while another run holds one
        const std::optional<ag4::AiffTextLive> live = aiff_live(h, tag, t.tag);
        const bool here = live && std::find(live->chunk_ids.begin(), live->chunk_ids.end(), key) != live->chunk_ids.end();
        if (!here) refuse_other_run(h, tag, key);
    }
    // the change goes by key, with a provisional ID of its own as target (never the ID handed back), which the codec gives to the item it changes or makes
    const uint64_t provisional = h.take_id();
    ag4::ItemChange c;
    c.op = ag4::ItemOp::SetText;
    c.target = provisional;
    c.key = key;
    c.text = *text;
    h.tag_edits.append(tag, std::move(c));
    // the ID handed back: the first ID of the live item that the change reached (the model's, or of an earlier set), else the provisional one
    uint64_t id = provisional;
    if (const std::optional<ag4::AiffTextLive> live = aiff_live(h, tag, t.tag))
        for (const ag4::AiffTextLiveEntry& e : live->entries)
            if (std::find(e.ids.begin(), e.ids.end(), provisional) != e.ids.end()) {
                id = e.ids.front();
                break;
            }
    if (item_id) *item_id = static_cast<int64_t>(id);
    note_change(h);
    return AG4_OK;
}

// The items of a tag inside the boxes of an MP4 file after the changes so far and `next`.  What the changes cannot do is refused here, before `next` is kept (its Failure).
std::vector<ag4::Mp4LiveItem> mp4_live(const ag4_file& h, uint64_t tag_id, const Target& t, const std::optional<ag4::TagChange>& next = std::nullopt) {
    const ag4::TagEdit* e = h.tag_edits.find(tag_id);
    std::vector<ag4::TagChange> changes = e ? e->changes : std::vector<ag4::TagChange>();
    if (next) changes.push_back(*next);
    std::unique_ptr<ag4::ByteSource> src;
    const ag4::Mp4SourceOf source = [&]() -> const ag4::ByteSource& {
        if (!src) src = ag4::reopen(h);
        return *src;
    };
    if (const auto which = ag4::asf_attribute_object(t.type)) {
        const ag4::ByteSource& file = source();
        return ag4::asf_live_attributes(*which, t.tag, file, changes, ag4::map_asf_header(file, h.model, h.config.limits()).languages, h.config.limits());
    }
    if (t.type == ag4::TagType::Mp4Ilst) return ag4::mp4_live_items(t.tag, changes, source);
    if (t.type == ag4::TagType::Mp4Mdta) return ag4::mp4_live_mdta(t.tag, changes, source, ag4::mp4_boxes_of(h.model), h.config.limits());
    return ag4::mp4_live_user_data(t.type, t.tag, changes, source, h.config.limits());
}

// The key of a picture in these metadata; "" for the user data, which hold none.
std::string mp4_picture_key(ag4::TagType t) {
    return t == ag4::TagType::Mp4Ilst ? "covr" : t == ag4::TagType::Mp4Mdta ? "com.apple.quicktime.artwork" : t == ag4::TagType::Asset3gpp ? "thmb" : is_asf_items(t) && t != ag4::TagType::AsfContent ? "WM/Picture" : "";
}

// What depends on the key, the language and the value alone (S1, S3, S4; S21 to S25; S28).  The key as the reader shows it.
std::string check_mp4_item(ag4::TagType type, const std::string& key, const std::string& description, const std::string& language, const std::string* text, const std::vector<std::byte>& bytes) {
    if (!description.empty()) throw Failure(AG4_INVALID_ARGUMENT, std::string("an item of the ") + mp4_items_name(type) + " has no description");
    if (is_asf_items(type)) return key;   // the codec judges the key, the language and the value, in mp4_live
    if (type == ag4::TagType::Mp4Udta || type == ag4::TagType::Asset3gpp) {
        ag4::mp4_check_user_data_item(type, key, language, text);
        if (!text) ag4::mp4_check_user_data_bytes(type, key, bytes);
        return key;
    }
    if (type == ag4::TagType::Mp4Mdta) {
        if (!ag4::mp4_valid_mdta_key(key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" is no key of QuickTime metadata: any text but an empty one and #<number>, which stands for an item without a key");
    } else if (!ag4::mp4_valid_key(key)) {
        throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" is no key of iTunes metadata: four characters (\xC2\xA9 for the byte 0xA9), 0x and eight hexadecimal digits, or ----:<mean>:<name>");
    }
    if (!language.empty()) throw Failure(AG4_INVALID_ARGUMENT, std::string("an item of the ") + mp4_items_name(type) + " has no language");
    if (type == ag4::TagType::Mp4Mdta) return key;
    if (text) ag4::mp4_check_text(key, *text);
    return ag4::mp4_shown_key(key);
}

// An item inside the boxes of an MP4 file: the key is that of the reader; the first value of the key (and of the language, where it has one) changes, else a new item
// is appended.
ag4_status set_mp4_item(ag4_file& h, int64_t tag_id, const Target& t, const std::string& key, const std::string& description, const std::string& language, const std::string* text,
                        std::vector<std::byte> bytes, int64_t* item_id) {
    refuse_damaged_items(t.tag);
    // the change goes by key, with a provisional ID of its own as target, which the codec gives to the value it changes or makes
    ag4::ItemChange c;
    c.op = text ? ag4::ItemOp::SetText : ag4::ItemOp::SetBytes;
    c.key = check_mp4_item(t.type, key, description, language, text, bytes);
    c.target = h.take_id();
    c.language = language;
    if (text) c.text = *text;
    c.bytes = std::move(bytes);
    uint64_t id = c.target;
    for (const ag4::Mp4LiveItem& i : mp4_live(h, static_cast<uint64_t>(tag_id), t, c))
        if (std::find(i.ids.begin(), i.ids.end(), c.target) != i.ids.end()) {
            id = i.ids.front();
            break;
        }
    if (c.key == mp4_picture_key(t.type)) {
        // bytes over a picture are a picture of the file's count, once; the change names that picture, so that its removal takes the bytes with it (P3, A6)
        check_picture_count(h, id);
        c.target = id;
    }
    h.tag_edits.append(static_cast<uint64_t>(tag_id), std::move(c));
    if (item_id) *item_id = static_cast<int64_t>(id);
    note_change(h);
    return AG4_OK;
}

ag4_status set_item(ag4_file& h, int64_t tag_id, const std::string& key, const std::string& description, const std::string& language, const std::string* text, std::vector<std::byte> bytes, int64_t* item_id) {
    const Target t = target_of(h, tag_id);
    refuse_damaged_id32(h, t);
    if (t.type == ag4::TagType::AiffText) return set_aiff_item(h, tag_id, t, key, description, language, text, item_id);
    if (t.type == ag4::TagType::Id3v1) return set_id3v1_item(h, tag_id, t, key, description, language, text, item_id);
    if (ag4::is_ape(t.type)) return set_ape_item(h, tag_id, t, key, description, language, text, std::move(bytes), item_id);
    if (t.type == ag4::TagType::VorbisComment) return set_vorbis_item(h, tag_id, t, key, description, language, text, item_id);
    if (t.type == ag4::TagType::FlacPictures) throw Failure(AG4_UNSUPPORTED, kPictureCalls);   // P10, P1
    if (is_mp4_items(t.type)) return set_mp4_item(h, tag_id, t, key, description, language, text, std::move(bytes), item_id);
    if (t.type == ag4::TagType::RiffInfo) return set_info_item(h, tag_id, t, key, description, language, text, item_id);
    if (is_wav_chunk_tag(t.type)) throw Failure(AG4_UNSUPPORTED, "the fixed fields of this chunk cannot be written yet");   // P11
    if (ag4::is_lyrics3(t.type)) throw Failure(AG4_UNSUPPORTED, ag4::kLyrics3NotWritten);
    if (!is_id3v2_family(t.type)) throw Failure(AG4_UNSUPPORTED, "the items of this tag type cannot be written yet");
    if (!valid_id3v2_key(key)) throw Failure(AG4_INVALID_ARGUMENT, "\"" + key + "\" is no ID3v2 frame ID: four characters A-Z, 0-9");
    if (!language.empty() && !(language.size() == 3 && std::all_of(language.begin(), language.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); })))   // not std::isalpha: that goes by the locale of the application
        throw Failure(AG4_INVALID_ARGUMENT, "a language has three letters");
    uint64_t id = 0;
    std::string identity = description;
    std::string resolved_language = language;
    std::string url;
    if (text) {
        check_text_key(key, description, language);
        check_url(key, *text);
        url = *text;
        const bool by_url = key == "WOAR" || key == "WCOM";
        for (const FrameNow& n : frames_now(h, tag_id, t, key)) {
            bool same = false;
            if (by_url) {   // what the URL is now: a replace before this call counts
                const std::string* now = url_now(n);
                same = now && *now == url;
            } else if (n.item) {
                same = ag4::id3v2_same_identity(*n.item, key, identity, language, url, t.tag->version_major, id3v2_version(h, t));
            } else {
                same = n.set && n.set->description == identity && same_language(n.set->language, language);
            }
            if (!same) continue;
            id = n.id;
            if (!n.item && language.empty()) resolved_language = n.set->language;   // the change holds the language of the frame it found: only that one names this frame for a later set
            break;
        }
    } else {
        check_bytes_key(key, bytes);
        BytesTarget found = bytes_target(h, tag_id, t, key, description, bytes);
        if (found.nothing_changes) {
            if (item_id) *item_id = static_cast<int64_t>(found.id);
            return AG4_OK;
        }
        id = found.id;
        identity = std::move(found.description);
        resolved_language = std::move(found.language);
        url = std::move(found.url);
        if (key == "APIC") check_picture_count(h, id);
    }
    ag4::ItemChange c;
    if (!text && ag4::id3v2_is_text_frame(key))   // R4: what a further value goes behind
        if (ag4::Item decoded = decoded_frame(h, t, key, bytes); decoded.kind == ag4::ItemKind::Text) c.values = std::move(decoded.texts);
    if (!id) id = h.take_id();
    c.op = text ? ag4::ItemOp::SetText : ag4::ItemOp::SetBytes;
    c.target = id;
    c.key = key;
    c.description = identity;
    c.language = resolved_language;
    c.text = url;   // for WOAR and WCOM by bytes too: their identity
    c.bytes = std::move(bytes);
    h.tag_edits.append(static_cast<uint64_t>(tag_id), std::move(c));
    if (item_id) *item_id = static_cast<int64_t>(id);
    note_change(h);
    return AG4_OK;
}

// Whether the frame has a text form, as check_text_key says; `key` may be the three letters of a v2.2 frame.
bool has_text_form(const std::string& key) { return ag4::id3v2_is_text_frame(key) || key[0] == 'W' || key == "COMM" || key == "USLT" || key == "COM" || key == "ULT"; }

// Whether a further value can go behind the text of a frame after the changes so far: what the last change left there, else what the reader found in the file.
bool text_is_readable(const ag4_file& h, uint64_t tag_id, uint64_t item_id, const ag4::Item* item, const std::string& key) {
    const auto field_writes = [](ag4::Field f, const std::string& frame) {
        for (const uint8_t version : {uint8_t{3}, uint8_t{4}})
            for (const std::string& id : ag4::id3v2_frame_ids(f, version))
                if (id == frame) return true;
        return false;
    };
    std::optional<bool> readable;
    if (const ag4::TagEdit* e = h.tag_edits.find(tag_id))
        for (const ag4::TagChange& change : e->changes) {
            const auto* c = std::get_if<ag4::ItemChange>(&change);
            if (const auto* f = std::get_if<ag4::FieldEdit>(&change)) {
                if (readable && field_writes(f->field, key)) readable = true;   // the field call may have written the frame: the codec knows, at the save
            } else if (!c) {
                continue;
            } else if (c->target == item_id) {
                if (c->op == ag4::ItemOp::SetBytes) readable = c->values.has_value();
                else if (c->op == ag4::ItemOp::SetText || c->op == ag4::ItemOp::ReplaceText) readable = true;
            }
        }
    return readable.value_or(!item || item->kind != ag4::ItemKind::Opaque);
}

// Whether this set wrote the item `id` by its bytes.
bool written_as_bytes(const ag4_file& h, uint64_t id) {
    for (const ag4::TagEdit& e : h.tag_edits.tags())
        for (const ag4::TagChange& change : e.changes)
            if (const auto* c = std::get_if<ag4::ItemChange>(&change); c && c->op == ag4::ItemOp::SetBytes && c->target == id) return true;
    return false;
}

// P3: the picture this set added does not happen; the bytes a later call gave the same item go with it.
void withdraw_added_picture(ag4_file& h, uint64_t tag_id, uint64_t id) {
    const ag4::TagEdit* e = h.tag_edits.find(tag_id);
    const bool bytes_over = e && std::any_of(e->changes.begin(), e->changes.end(), [&](const ag4::TagChange& change) {
        const auto* c = std::get_if<ag4::ItemChange>(&change);
        return c && c->op == ag4::ItemOp::SetBytes && c->target == id;
    });
    if (!h.tag_edits.withdraw_picture(id)) throw Failure(AG4_NOT_FOUND, "the ID " + std::to_string(id) + " names no picture");
    if (!bytes_over) return;
    ag4::ItemChange c;
    c.op = ag4::ItemOp::Remove;
    c.target = id;
    h.tag_edits.append(tag_id, std::move(c));
}

// ag4_replace_item_text, ag4_append_item_text and ag4_remove_item (value: nullptr), inside the exclusive scope; ag4_remove_picture goes through it too (P1).
void change_item_in(ag4_file& h, int64_t item_id, ag4::ItemOp op, const char* value) {
            require_tag_writable(h);
            if (op != ag4::ItemOp::Remove) check_value(h, value);
            const ItemTarget it = item_target(h, item_id);
            if (!it.item && it.created == ag4::ItemOp::AddPicture) {   // P1, P3: the picture this set added
                if (op != ag4::ItemOp::Remove) throw Failure(AG4_UNSUPPORTED, kPictureCalls);
                withdraw_added_picture(h, it.tag_id, static_cast<uint64_t>(item_id));
                note_change(h);
                return;
            }
            const Target t = target_of(h, static_cast<int64_t>(it.tag_id));
            refuse_damaged_id32(h, t);
            // P1; the picture fields of a Vorbis comment are fields (A7)
            if (it.item && it.item->kind == ag4::ItemKind::Picture && op != ag4::ItemOp::Remove && t.type != ag4::TagType::VorbisComment)
                throw Failure(AG4_UNSUPPORTED, kPictureCalls);
            const std::string text = value ? value : "";
            if (t.type == ag4::TagType::Id3v1) {
                if (op == ag4::ItemOp::AppendText) throw Failure(AG4_UNSUPPORTED, "an item of an ID3v1 tag holds no list of values");
                const ag4::Field field = it.item ? id3v1_field_of(it.key) : it.id3v1;
                check_field(h, t, field, value ? &text : nullptr);
                std::optional<std::string> written;
                if (value) written = text;
                h.tag_edits.append(it.tag_id, ag4::FieldEdit{field, std::move(written)});
            } else if (is_id3v2_family(t.type)) {
                if (op != ag4::ItemOp::Remove && !has_text_form(it.key)) throw Failure(AG4_UNSUPPORTED, "the frame " + it.key + " has no text form: use ag4_set_item_bytes");
                if (op == ag4::ItemOp::AppendText && (it.key[0] != 'T' || id3v2_version(h, t) != 4)) throw Failure(AG4_UNSUPPORTED, "the frame " + it.key + " of this version holds no list of values");
                if (op == ag4::ItemOp::AppendText && !text_is_readable(h, it.tag_id, static_cast<uint64_t>(item_id), it.item, it.key)) throw Failure(AG4_UNSUPPORTED, "the frame " + it.key + " cannot be decoded: a further value would lose its content");
                if (op == ag4::ItemOp::ReplaceText) check_url(it.key, text);
                ag4::ItemChange c;
                c.op = op;
                c.target = static_cast<uint64_t>(item_id);
                c.text = text;
                h.tag_edits.append(it.tag_id, std::move(c));
            } else if (ag4::is_ape(t.type)) {
                if (t.tag) ag4::ape_check_tag(*t.tag);
                if (op != ag4::ItemOp::Remove) {
                    const bool text_like = it.item ? (it.item->kind == ag4::ItemKind::Text || it.item->kind == ag4::ItemKind::Url) : it.created == ag4::ItemOp::SetText;
                    if (!text_like) throw Failure(AG4_UNSUPPORTED, "the item " + it.key + " is binary: use ag4_set_item_bytes");
                    if (ape_erased_by_field(h, it.tag_id, static_cast<uint64_t>(item_id), it.key))
                        throw Failure(AG4_UNSUPPORTED, "the item " + it.key + " was removed by a field removal in this set of changes");
                    if (op == ag4::ItemOp::AppendText) ag4::ape_check_append(text, ape_version(t));
                    else ag4::ape_check_text(text, ape_version(t));
                }
                ag4::ItemChange c;
                c.op = op;
                c.target = static_cast<uint64_t>(item_id);
                c.text = text;
                h.tag_edits.append(it.tag_id, std::move(c));
            } else if (t.type == ag4::TagType::VorbisComment) {
                // the vendor string is the first item of the tag, whatever its key
                const bool vendor = it.item && t.tag && !t.tag->items.empty() && t.tag->items.front().id == it.item->id;
                if (vendor && op == ag4::ItemOp::Remove) throw Failure(AG4_UNSUPPORTED, "the vendor string cannot be removed: a Vorbis comment has one");   // Q4a
                if (vendor && op == ag4::ItemOp::AppendText) throw Failure(AG4_UNSUPPORTED, "text cannot be appended to the vendor string");              // Q4a
                if (op != ag4::ItemOp::Remove) {
                    if (t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the Vorbis comment is damaged: it can be removed, not changed");   // rule 9
                    if (it.item && !vendor && it.item->kind == ag4::ItemKind::Opaque)   // P3
                        throw Failure(AG4_UNSUPPORTED, "the field " + it.key + " of the Vorbis comment is kept as it is: a text call cannot change it");
                }
                // a removal takes every ID of the field with it: the aliases that by-key sets gave it, too
                std::vector<uint64_t> group{static_cast<uint64_t>(item_id)};
                const auto before = op == ag4::ItemOp::Remove ? vorbis_live(h, static_cast<int64_t>(it.tag_id), t) : std::nullopt;
                if (before)
                    for (const ag4::VorbisLiveEntry& e : *before)
                        if (std::find(e.ids.begin(), e.ids.end(), group.front()) != e.ids.end()) group = e.ids;
                ag4::ItemChange c;
                c.op = op;
                c.target = static_cast<uint64_t>(item_id);
                c.text = text;
                h.tag_edits.append(it.tag_id, std::move(c));
                if (op == ag4::ItemOp::Remove)
                    for (const uint64_t id : group) h.tag_edits.note_removed_item(id);
            } else if (t.type == ag4::TagType::FlacPictures) {
                // P1: one PICTURE block of the run goes; the planner lays the run out without it (P12), and removes the run with its last block
                if (op != ag4::ItemOp::Remove) throw Failure(AG4_UNSUPPORTED, kPictureCalls);
                if (t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the run of PICTURE blocks is damaged: it can be removed, not changed");   // rule 9
                ag4::ItemChange c;
                c.op = op;
                c.target = static_cast<uint64_t>(item_id);
                h.tag_edits.append(it.tag_id, std::move(c));
            } else if (t.type == ag4::TagType::RiffInfo) {
                if (op == ag4::ItemOp::AppendText) throw Failure(AG4_UNSUPPORTED, "a subchunk of an INFO list holds one value: text cannot be appended");   // P2
                const auto live = info_live(h, static_cast<int64_t>(it.tag_id), t);
                // P3: a replace of a subchunk that a field change of this set dropped is refused by the codec at the save, as in the Vorbis comment
                if (op == ag4::ItemOp::ReplaceText && t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the INFO list is damaged: it can be removed, not changed");   // rule 9
                // a removal takes every ID of the subchunk with it: the aliases that by-key sets gave it, too
                std::vector<uint64_t> group{static_cast<uint64_t>(item_id)};
                if (op == ag4::ItemOp::Remove && live)
                    for (const ag4::InfoLiveEntry& e : *live)
                        if (std::find(e.ids.begin(), e.ids.end(), group.front()) != e.ids.end()) group = e.ids;
                ag4::ItemChange c;
                c.op = op;
                c.target = static_cast<uint64_t>(item_id);
                c.text = text;
                h.tag_edits.append(it.tag_id, std::move(c));
                if (op == ag4::ItemOp::Remove)
                    for (const uint64_t id : group) h.tag_edits.note_removed_item(id);
            } else if (t.type == ag4::TagType::AiffText) {
                if (op == ag4::ItemOp::AppendText && it.key != "ANNO" && it.key != "COMT")   // NAME, AUTH, "(c) "
                    throw Failure(AG4_UNSUPPORTED, "the chunk " + ag4::aiff_shown_id(it.key) + " holds one value: text cannot be appended");
                if (op != ag4::ItemOp::Remove) {
                    refuse_damaged_run(t.tag);   // rule 9; a removal of an item of a damaged run is refused at the save
                    check_aiff_ascii(text);
                    if (it.key == "COMT") check_aiff_comment(text);
                }
                // P3: a replace or a further value of an item that a field change of this set dropped is refused by the codec at the save.  A removal takes every
                // ID of the item with it (the model's, and the provisional IDs of the sets by key that reached it), taken before the removal is in the changes.
                std::vector<uint64_t> group{static_cast<uint64_t>(item_id)};
                if (op == ag4::ItemOp::Remove)
                    if (const auto live = aiff_live(h, it.tag_id, t.tag))
                        for (const ag4::AiffTextLiveEntry& e : live->entries)
                            if (std::find(e.ids.begin(), e.ids.end(), group.front()) != e.ids.end()) group = e.ids;
                ag4::ItemChange c;
                c.op = op;
                c.target = static_cast<uint64_t>(item_id);
                c.text = text;
                h.tag_edits.append(it.tag_id, std::move(c));
                if (op == ag4::ItemOp::Remove)
                    for (const uint64_t id : group) h.tag_edits.note_removed_item(id);
            } else if (is_mp4_items(t.type)) {
                refuse_damaged_items(t.tag);
                if (op == ag4::ItemOp::ReplaceText && t.type == ag4::TagType::Mp4Ilst) ag4::mp4_check_text(it.key, text);
                ag4::ItemChange c;
                c.op = op;
                c.target = static_cast<uint64_t>(item_id);
                c.text = text;
                std::vector<uint64_t> group;   // a removal takes every ID of the value with it: the aliases that sets by key gave it, too
                if (op == ag4::ItemOp::Remove)
                    for (const ag4::Mp4LiveItem& i : mp4_live(h, it.tag_id, t))
                        if (std::find(i.ids.begin(), i.ids.end(), c.target) != i.ids.end()) group = i.ids;
                (void)mp4_live(h, it.tag_id, t, c);
                h.tag_edits.append(it.tag_id, std::move(c));
                for (const uint64_t id : group) h.tag_edits.note_removed_item(id);
            } else if (is_wav_chunk_tag(t.type)) {
                throw Failure(AG4_UNSUPPORTED, "the fixed fields of this chunk cannot be written yet");   // P11
            } else if (ag4::is_lyrics3(t.type)) {
                throw Failure(AG4_UNSUPPORTED, ag4::kLyrics3NotWritten);
            } else {
                throw Failure(AG4_UNSUPPORTED, "the items of this tag type cannot be written yet");
            }
            if (op == ag4::ItemOp::Remove) h.tag_edits.note_removed_item(static_cast<uint64_t>(item_id));
            note_change(h);
}

ag4_status change_item(ag4_file* file, int64_t item_id, ag4::ItemOp op, const char* value, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) { change_item_in(h, item_id, op, value); });
        return AG4_OK;
    });
}

// ---- pictures (step 5, plan 2026-11-13-tag-level-pictures.md: P1 to P21)

// The files whose tags stand around the audio, for the messages.
std::string around_audio_file(ag4::Container c) {
    if (ag4::is_ape_audio(c)) return std::string("a ") + ag4::ape_audio_name(c) + " file";
    return ag4::is_aac(c) ? "a raw AAC file" : c == ag4::Container::Tta ? "a TTA file" : c == ag4::Container::Musepack ? "a Musepack file" : c == ag4::Container::Mp4 ? "an MP4 file" : c == ag4::Container::Ogg ? "an Ogg file" : c == ag4::Container::Asf ? "an ASF file" : "an MPEG audio file";
}

// Whether a Vorbis comment takes pictures (METADATA_BLOCK_PICTURE): in every Ogg stream.  FLAC in Ogg has PICTURE packets as well, but most programs read the
// field alone there: the caller names the tag.  A FLAC file has blocks for them.
bool comment_holds_pictures(const ag4_file& h) { return h.model.format.container == ag4::Container::Ogg; }

// Where pictures go in a file of this container, for the messages of P5.
std::string where_pictures_go(ag4::Container c) {
    if (c == ag4::Container::Flac) return "in a FLAC file pictures go into PICTURE blocks (ag4_add_tag with AG4_TAG_FLAC_PICTURES makes a run where the file has none), an ID3v2 tag or an APE v2 tag";
    if (is_riff_wave(c)) return "in a WAV file pictures go into the id3 chunk, an ID3v2 tag or an APE v2 tag";
    if (c == ag4::Container::Aiff) return "in an AIFF file pictures go into the ID3 chunk, an ID3v2 tag or an APE v2 tag";
    if (c == ag4::Container::Mp4) return "in an MP4 file pictures go into the iTunes metadata (ilst; ag4_add_tag with AG4_TAG_MP4_ILST makes them where the file has none), the QuickTime metadata (mdta), the 3GPP boxes (a JPEG thumbnail), an ID3v2 tag or an APE v2 tag";
    if (c == ag4::Container::Ogg) return "in an Ogg file pictures go into the Vorbis comment, the PICTURE blocks of a FLAC stream (ag4_add_tag with AG4_TAG_FLAC_PICTURES), an ID3v2 tag or an APE v2 tag";
    if (c == ag4::Container::Asf) return "in an ASF file pictures go into the Extended Content Description, the Metadata or the Metadata Library Object (AG4_TAG_ASF_METADATA_LIBRARY, the only one for a picture above 65,535 bytes), an ID3v2 tag or an APE v2 tag";
    return "in " + around_audio_file(c) + " pictures go into an ID3v2 tag or an APE v2 tag";
}

// P5: the item key of a picture in the tag (APIC, "Cover Art (<name>)", PICTURE), or AG4_UNSUPPORTED with a message that names the tag and where pictures go.
std::string picture_key(const ag4_file& h, const Target& t, ag4::PictureType type) {
    const std::string where = where_pictures_go(h.model.format.container);
    if (is_id3v2_family(t.type)) {
        if (t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag is damaged: it can be removed, not changed");   // rule 9
        return "APIC";
    }
    if (ag4::is_ape(t.type)) {
        if (t.tag) ag4::ape_check_tag(*t.tag);   // damaged (rule 9), two versions
        if (ape_version(t) < 2000) throw Failure(AG4_UNSUPPORTED, "an APE v1 tag knows no binary items: it takes no picture (" + where + ")");   // A4
        return ag4::ape_cover_key(type);
    }
    if (t.type == ag4::TagType::FlacPictures) {
        if (t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the run of PICTURE blocks is damaged: it can be removed, not changed");   // rule 9
        return "PICTURE";
    }
    if (t.type == ag4::TagType::VorbisComment && comment_holds_pictures(h)) {
        if (t.tag && t.tag->damaged) throw Failure(AG4_UNSUPPORTED, "the Vorbis comment is damaged: it can be removed, not changed");   // rule 9
        return "METADATA_BLOCK_PICTURE";
    }
    if (const std::string key = mp4_picture_key(t.type); !key.empty()) {
        refuse_damaged_items(t.tag);
        if (is_asf_items(t.type)) return key;
        if (t.type == ag4::TagType::Asset3gpp) {   // S26
            if (type != ag4::PictureType::Other) throw Failure(AG4_UNSUPPORTED, "the 3GPP boxes have no field for a picture type: thmb holds a thumbnail (AG4_PICTURE_OTHER)");
        } else if (type != ag4::PictureType::FrontCover) {
            throw Failure(AG4_UNSUPPORTED, std::string(mp4_items_name(t.type)) + " have no field for a picture type: " + key + " holds front covers (AG4_PICTURE_FRONT_COVER)");
        }
        return key;
    }
    std::string tag = "a tag of this type";
    switch (t.type) {
        case ag4::TagType::Id3v1: tag = "an ID3v1 tag"; break;
        case ag4::TagType::Lyrics3v1:
        case ag4::TagType::Lyrics3v2: throw Failure(AG4_UNSUPPORTED, ag4::kLyrics3NotWritten);
        case ag4::TagType::VorbisComment: tag = "the Vorbis comment"; break;   // O6
        case ag4::TagType::RiffInfo: tag = "an INFO list"; break;
        case ag4::TagType::Mp4Udta: tag = "the QuickTime user data"; break;
        case ag4::TagType::AsfContent: tag = "the Content Description Object"; break;
        case ag4::TagType::AiffText: tag = "a run of AIFF text chunks"; break;
        case ag4::TagType::RiffBext: tag = "the bext chunk"; break;
        case ag4::TagType::RiffCart: tag = "the cart chunk"; break;
        case ag4::TagType::RiffDisp: tag = "the DISP chunk"; break;
        default: break;
    }
    throw Failure(AG4_UNSUPPORTED, tag + " takes no picture: " + where);
}

// The picture ID of an item: the picture of the model that it holds, else the item ID (an added picture has one ID for both, P1).
uint64_t picture_id_of(const ag4_file& h, uint64_t item_id) {
    for (const ag4::PictureInfo& p : h.model.pictures)
        if (p.item_id == item_id) return p.id;
    return item_id;
}

// P8 in an ID3v2 tag: a live APIC with the same description (exactly, with regard to case), after the changes so far; a frame the reader could not decode matches
// nothing.  AG4_ALREADY_EXISTS (P9) names the picture that holds the place.
void refuse_same_description(const ag4_file& h, int64_t tag_id, const Target& t, const std::string& description) {
    for (const FrameNow& n : frames_now(h, tag_id, t, "APIC")) {
        const std::string* now = nullptr;
        if (n.set) now = &n.set->description;
        else if (n.item && n.item->kind == ag4::ItemKind::Picture) now = &n.item->description;
        if (now && *now == description)
            throw Failure(AG4_ALREADY_EXISTS, "the ID3v2 tag holds a picture with the description \"" + description + "\" (the picture ID " + std::to_string(picture_id_of(h, n.id)) +
                                                  "): remove it first");
    }
}

// P8 in an APE tag: a live item of the cover key, of any kind, without regard to case.
void refuse_same_key(const ag4_file& h, int64_t tag_id, const Target& t, const std::string& key) {
    if (const std::optional<ApeItemNow> now = ape_item_now(h, tag_id, t, key)) {
        const uint64_t picture = picture_id_of(h, now->id);
        std::string named = "the item ID " + std::to_string(now->id);
        if (picture != now->id) named += ", the picture ID " + std::to_string(picture);
        throw Failure(AG4_ALREADY_EXISTS, "the APE tag holds the item " + ag4::ape_printable_key(now->key) + " (" + named + "): remove it first");
    }
}

// What the caller of ag4_add_picture_as names; without a media type, and -1 for a number: from the bytes.
struct NamedPicture {
    std::optional<std::string> mime;
    int32_t width = -1, height = -1, depth = -1, colors = -1;
    bool numbers() const { return width >= 0 || height >= 0 || depth >= 0 || colors >= 0; }
};

// The picture as it is written (A5, "the caller decides"): the names of the caller, else what the bytes say, else what the standards give for "not known".
ag4::PictureSpec picture_spec(const Target& t, ag4::PictureType type, const NamedPicture& named, std::span<const std::byte> bytes, std::vector<std::string>& notes) {
    const bool flac = t.type == ag4::TagType::FlacPictures || t.type == ag4::TagType::VorbisComment, ape = ag4::is_ape(t.type), asf = is_asf_items(t.type), mp4 = is_mp4_items(t.type) && !asf;
    const bool link = named.mime && *named.mime == "-->";
    if (named.mime)
        for (const char c : *named.mime)
            if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E)
                throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the media type holds a character outside 0x20 to 0x7E");   // RFC 9639 8.8; RFC 2045 5.1 for ID3v2
    if (link && ape) throw Failure(AG4_UNSUPPORTED, "an APE cover item holds an image, never a link to one");
    if (link && mp4) throw Failure(AG4_UNSUPPORTED, mp4_picture_key(t.type) + " holds an image, never a link to one");
    const ag4::ImageInfo info = link ? ag4::ImageInfo{} : ag4::image_info(bytes);
    const auto number = [](int32_t given, uint64_t read) { return given >= 0 ? static_cast<uint32_t>(given) : static_cast<uint32_t>(std::min<uint64_t>(read, UINT32_MAX)); };
    ag4::PictureSpec spec;
    spec.type = type;
    spec.format = info.format;
    spec.width = number(named.width, info.width);   // RFC 9639 8.8: a number that is not known "MUST be set to zero"
    spec.height = number(named.height, info.height);
    spec.depth = number(named.depth, info.depth);
    spec.colors = number(named.colors, 0);
    const bool known = info.format != ag4::ImageFormat::Unknown && info.format != ag4::ImageFormat::Link;
    if (named.mime) spec.mime = *named.mime;
    else if (known) spec.mime = std::string(ag4::image_mime(info.format, info.hevc));
    else spec.mime = flac || asf ? "application/octet-stream" : "image/";   // RFC 2046 4.5.1; ID3v2.3.0 4.15, ID3v2.4.0 4.14: "image/" is implied where the type is omitted
    if (t.type == ag4::TagType::Asset3gpp && info.format != ag4::ImageFormat::Jpeg) throw Failure(AG4_UNSUPPORTED, "thmb holds a JPEG image alone (TS 26.244)");   // S26
    if (mp4) {   // the type number says the format: JPEG, PNG and BMP have one
        const std::string name = t.type == ag4::TagType::Asset3gpp ? "the 3GPP boxes" : t.type == ag4::TagType::Mp4Mdta ? "QuickTime metadata" : "iTunes metadata";
        if (info.format != ag4::ImageFormat::Jpeg && info.format != ag4::ImageFormat::Png && info.format != ag4::ImageFormat::Bmp)
            notes.push_back(name + " have type numbers only for JPEG, PNG and BMP: the picture was written without one");
        if (named.mime || named.numbers()) notes.push_back(name + " have no place for the media type, the size, the depth and the colours of a picture: what the caller gave was left out");
        return spec;
    }
    if (!known && !named.mime)
        notes.push_back("the format of the picture was not recognised: " + (ape ? std::string("it was written as it is") : "it was written with the media type " + spec.mime));
    if (ape && (named.mime || named.numbers())) notes.push_back("an APE tag has no place for the media type, the size, the depth and the colours of a picture: what the caller gave was left out");
    else if (!ape && !flac && named.numbers()) notes.push_back(std::string(asf ? "an attribute of an ASF file" : "an ID3v2 tag") + " has no place for the size, the depth and the colours of a picture: what the caller gave was left out");
    return spec;
}

constexpr uint64_t kMaxFlacBlock = 0xFFFFFF;   // the 24-bit length of a metadata block header (RFC 9639 8.1)

ag4_status add_picture(ag4_file& h, int64_t tag_id, ag4::PictureType type, const NamedPicture& named, const std::string& description, const uint8_t* data, int32_t size, int64_t* picture_id) {
    require_tag_writable(h);
    check_value(h, description.c_str());   // P6: valid UTF-8, at most MaxTagSize
    const Target t = target_of(h, tag_id);
    const std::string key = picture_key(h, t, type);   // P5
    if (is_mp4_items(t.type) && !is_asf_items(t.type) && !description.empty()) throw Failure(AG4_UNSUPPORTED, key + " has no place for the description of a picture");
    const ag4::Limits limits = h.config.limits();
    // P6: the bytes, against the handle's limit
    if (static_cast<uint64_t>(size) > limits.max_picture_size)
        throw Failure(AG4_LIMIT_EXCEEDED, "the picture of " + std::to_string(size) + " bytes is above MaxPictureSize (" + std::to_string(limits.max_picture_size) + ")");
    const std::span<const std::byte> bytes(reinterpret_cast<const std::byte*>(data), static_cast<size_t>(size));
    std::vector<std::string> notes;
    ag4::PictureSpec spec = picture_spec(t, type, named, bytes, notes);
    if (t.type == ag4::TagType::FlacPictures) {   // P11
        const uint64_t payload = uint64_t{32} + spec.mime.size() + description.size() + static_cast<uint64_t>(size);
        if (payload > kMaxFlacBlock)
            throw Failure(AG4_VALUE_TOO_LARGE, "a PICTURE block holds at most 16777215 bytes in all: the picture and its description take " + std::to_string(payload));   // N3
    }
    if (is_id3v2_family(t.type)) {   // P7: the description against the encoding of the handle (the save checks it again with its own)
        const auto encoding = h.config.get_enum<ag4::Id3v2Encoding>(AG4_OPT_ID3V2_ENCODING);
        if (encoding == ag4::Id3v2Encoding::Latin1)
            for (const char32_t cp : ag4::utf8_code_points(description, "picture description"))
                if (cp > 0xFF) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the picture description has a character that ISO-8859-1 (AG4_OPT_ID3V2_ENCODING) cannot hold");
        refuse_same_description(h, tag_id, t, description);   // P8
    } else if (ag4::is_ape(t.type)) {
        refuse_same_key(h, tag_id, t, key);   // P8
    }
    // P15: the count, then the hold, then the copy
    const uint64_t count = ag4::pictures_after_changes(h);
    if (count >= limits.max_pictures_per_file)
        throw Failure(AG4_LIMIT_EXCEEDED, "the file would hold " + std::to_string(count + 1) + " pictures, above MaxPicturesPerFile (" + std::to_string(limits.max_pictures_per_file) + ")");
    const uint64_t id = h.take_id();
    h.tag_edits.hold_picture(id, static_cast<uint64_t>(tag_id), static_cast<uint64_t>(size) + description.size(), limits.max_memory_per_handle);
    try {
        ag4::ItemChange c;
        c.op = ag4::ItemOp::AddPicture;
        c.target = id;
        c.key = key;
        c.description = description;
        c.bytes.assign(bytes.begin(), bytes.end());
        c.picture = std::move(spec);
        c.notes = std::move(notes);
        if (is_mp4_items(t.type)) (void)mp4_live(h, static_cast<uint64_t>(tag_id), t, c);   // a key that the metadata cannot take
        h.tag_edits.append(static_cast<uint64_t>(tag_id), std::move(c));
    } catch (...) {
        h.tag_edits.release_picture(id);
        throw;
    }
    if (picture_id) *picture_id = static_cast<int64_t>(id);
    note_change(h);
    return AG4_OK;
}

// Where a node of the layout stands: in front of the audio, or behind it.
const char* where_in_file(const ag4_file& h, const ag4::ByteRange& range) {
    for (const ag4::LayoutNode& n : h.model.layout.children)
        if (n.name == "audio") return range.offset < n.range.offset ? "at the start of the file" : "at the end of the file";
    return "of the file";
}

}  // namespace

extern "C" {

ag4_status AG4_CALL ag4_add_tag(ag4_file* file, int32_t tag_type, int64_t* tag_id, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !tag_id) throw Failure(AG4_INVALID_ARGUMENT, "file and tag_id must not be null");
        if (tag_type <= AG4_TAG_NONE || tag_type > AG4_TAG_MUSEPACK_GAIN) throw Failure(AG4_INVALID_ARGUMENT, "the tag type " + std::to_string(tag_type) + " is not one of AG4_TAG_*");
        const auto type = static_cast<ag4::TagType>(tag_type);
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_tag_writable(h);
            if (ag4::is_lyrics3(type)) throw Failure(AG4_UNSUPPORTED, ag4::kLyrics3NotWritten);
            const bool behind_form = is_chunk_form(h.model.format.container) && (type == ag4::TagType::Id3v1 || ag4::is_ape(type));
            if (h.model.format.container == ag4::Container::Flac) {
                if (type != ag4::TagType::VorbisComment && type != ag4::TagType::FlacPictures && !around_audio_type(type))   // P10; a run of PICTURE blocks (O2, P13)
                    throw Failure(AG4_UNSUPPORTED, "a tag of this type cannot be created in a FLAC file");
            } else if (behind_form) {   // A2: an ID3v1 or APE tag behind the form; the ID3v2 types mean the chunk
            } else if (is_riff_wave(h.model.format.container)) {
                const bool info = type == ag4::TagType::RiffInfo;
                if (!info && type != ag4::TagType::Id3v2_3 && type != ag4::TagType::Id3v2_4 && type != ag4::TagType::Id3v2InContainer)
                    throw Failure(AG4_UNSUPPORTED, "a tag of this type cannot be created in a WAV file");   // P10
                if (holds_form_type(h, type))
                    throw Failure(AG4_UNSUPPORTED, std::string("the WAV file holds ") + (info ? "an INFO list" : "an id3 chunk") + ": change that one, or remove it first");   // P8, Q8
                if (!info)   // C2: a chunk without a readable tag cannot be told from the tag the caller would create
                    for (const ag4::LayoutNode& form : h.model.layout.children)
                        for (const ag4::LayoutNode& n : form.children)
                            if ((n.name == "id3 " || n.name == "ID3 ") && n.children.empty())
                                throw Failure(AG4_UNSUPPORTED, "the '" + n.name + "' chunk holds no readable ID3v2 tag: it is not rewritten", static_cast<int64_t>(n.range.offset));
            } else if (h.model.format.container == ag4::Container::Aiff) {
                const bool text = type == ag4::TagType::AiffText;
                if (!text && type != ag4::TagType::Id3v2_3 && type != ag4::TagType::Id3v2_4 && type != ag4::TagType::Id3v2InContainer)
                    throw Failure(AG4_UNSUPPORTED, "a tag of this type cannot be created in an AIFF file");   // Q8
                if (holds_form_type(h, type))   // P7, Q8: a run or a chunk of the file that stays, or a new one
                    throw Failure(AG4_UNSUPPORTED, text ? "the AIFF file holds text chunks: change them, or remove them first" : "the AIFF file holds an ID3 chunk: change that one, or remove it first");
                if (!text)   // C2, as in WAV
                    for (const ag4::LayoutNode& form : h.model.layout.children)
                        for (const ag4::LayoutNode& n : form.children)
                            if ((n.name == "id3 " || n.name == "ID3 ") && n.children.empty())
                                throw Failure(AG4_UNSUPPORTED, "the '" + n.name + "' chunk holds no readable ID3v2 tag: it is not rewritten", static_cast<int64_t>(n.range.offset));
            } else if (h.model.format.container == ag4::Container::Mp4 && ag4::mp4_box_tag(type)) {   // check_new_mp4_tag knows what the movie holds
            } else if (h.model.format.container == ag4::Container::Asf && is_asf_items(type)) {
            } else if (h.model.format.container == ag4::Container::Ogg && h.model.format.codec == ag4::Codec::Flac && type == ag4::TagType::FlacPictures) {   // a run of PICTURE packets
            } else if (h.model.format.container == ag4::Container::Ogg && type == ag4::TagType::VorbisComment) {
                if (std::none_of(h.model.tags.begin(), h.model.tags.end(), [](const ag4::TagInstance& t) { return t.type == ag4::TagType::VorbisComment; }))
                    throw Failure(AG4_UNSUPPORTED, "the Ogg stream has no comment packet that is whole: a comment cannot be written into it");
            } else if (!around_audio_type(type)) {
                throw Failure(AG4_UNSUPPORTED, "a tag of this type cannot be created in " + around_audio_file(h.model.format.container));
            }
            const bool in_boxes = h.model.format.container == ag4::Container::Mp4 && ag4::mp4_box_tag(type);
            if (!in_boxes && (behind_form || !is_chunk_form(h.model.format.container)) && holds_type(h, type)) throw Failure(AG4_UNSUPPORTED, "the file holds a tag of this type: change that one, or remove it first");
            if (ag4::is_ape(type))
                for (const ag4::LayoutNode& n : h.model.layout.children)
                    if (n.name == "ape" && !ag4::tag_at(h.model, n.range))
                        throw Failure(AG4_UNSUPPORTED, std::string("the APE tag ") + where_in_file(h, n.range) + " cannot be read: it is not rewritten", static_cast<int64_t>(n.range.offset));
            if (!in_boxes && ag4::is_id3v2(type) && !is_chunk_form(h.model.format.container))   // WAV, AIFF: the ID3v2 chunk is no tag in front, and one the reader cannot read is copied (P13)
                for (const ag4::LayoutNode& n : h.model.layout.children) {
                    if (n.name != "id3v2" && n.name != "ape") break;   // the tags at the start
                    if (n.name == "id3v2" && !ag4::tag_at(h.model, n.range))
                        throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag at the start of the file cannot be read: it is not rewritten", static_cast<int64_t>(n.range.offset));
                }
            if (h.model.format.container == ag4::Container::Mp4) ag4::check_new_mp4_tag(h.model, *ag4::reopen(h), h.tag_edits, h.config, type);
            const uint64_t id = h.take_id();
            h.tag_edits.add_new(id, type);
            *tag_id = static_cast<int64_t>(id);
            note_change(h);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_set_tag_field(ag4_file* file, int64_t tag_id, int32_t field, const char* value_utf8, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_tag_writable(h);
            check_value(h, value_utf8);
            const Target t = target_of(h, tag_id);
            const std::string value(value_utf8);
            if (const auto mapped = mapped_changes(h, t, f, &value)) {
                for (const ag4::TagChange& c : *mapped) {
                    const auto* item = std::get_if<ag4::ItemChange>(&c);
                    const auto* edit = std::get_if<ag4::FieldEdit>(&c);
                    if (t.type == ag4::TagType::AiffText) {   // Q9, as below
                        if (item && item->op == ag4::ItemOp::SetEntry && item->key != "ANNO") refuse_other_run(h, static_cast<uint64_t>(tag_id), item->key);
                        if (edit && edit->value && f != ag4::Field::Comment) refuse_other_run(h, static_cast<uint64_t>(tag_id), *ag4::aiff_text_id(f));
                    }
                    if (is_mp4_items(t.type)) (void)mp4_live(h, static_cast<uint64_t>(tag_id), t, c);
                }
                for (const ag4::TagChange& c : *mapped) h.tag_edits.append(static_cast<uint64_t>(tag_id), c);
                note_change(h);
                return;
            }
            check_field(h, t, f, &value);
            // Q9: Title, Artist and Copyright make or change the chunk of their ID in the run; the Comment field never makes a COMT (P1: its new chunk is an ANNO)
            if (t.type == ag4::TagType::AiffText && f != ag4::Field::Comment) refuse_other_run(h, static_cast<uint64_t>(tag_id), *ag4::aiff_text_id(f));
            if (is_mp4_items(t.type)) (void)mp4_live(h, static_cast<uint64_t>(tag_id), t, ag4::FieldEdit{f, value});   // the width of the item in the file
            h.tag_edits.append(static_cast<uint64_t>(tag_id), ag4::FieldEdit{f, value});
            note_change(h);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_remove_tag_field(ag4_file* file, int64_t tag_id, int32_t field, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_tag_writable(h);
            const Target t = target_of(h, tag_id);
            if (const auto mapped = mapped_changes(h, t, f, nullptr)) {
                for (const ag4::TagChange& c : *mapped) h.tag_edits.append(static_cast<uint64_t>(tag_id), c);
                note_change(h);
                return;
            }
            check_field(h, t, f, nullptr);
            h.tag_edits.append(static_cast<uint64_t>(tag_id), ag4::FieldEdit{f, std::nullopt});
            note_change(h);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_remove_tag(ag4_file* file, int64_t tag_id, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_tag_writable(h);
            (void)target_of(h, tag_id);
            h.tag_edits.remove_tag(static_cast<uint64_t>(tag_id));
            if (h.tag_edits.empty()) {   // the last new tag is gone: nothing is left to save
                if (h.access.state() == ag4::FileState::Modified) h.access.transition(ag4::FileState::Analyzed);
            } else {
                note_change(h);
            }
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_set_item_text(ag4_file* file, int64_t tag_id, const char* key_utf8, const char* description_utf8, const char* language, const char* value_utf8, int64_t* item_id, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !key_utf8) throw Failure(AG4_INVALID_ARGUMENT, "file and key must not be null");
        return ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_tag_writable(h);
            check_value(h, value_utf8);
            if (description_utf8) check_value(h, description_utf8);
            const std::string value(value_utf8);
            return set_item(h, tag_id, key_utf8, description_utf8 ? description_utf8 : "", language ? language : "", &value, {}, item_id);
        });
    });
}

ag4_status AG4_CALL ag4_set_item_bytes(ag4_file* file, int64_t tag_id, const char* key_utf8, const char* description_utf8, const uint8_t* value, int32_t size, int64_t* item_id, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !key_utf8) throw Failure(AG4_INVALID_ARGUMENT, "file and key must not be null");
        if (size < 0 || (!value && size > 0)) throw Failure(AG4_INVALID_ARGUMENT, "the value must not be null, and its size not negative");
        return ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_tag_writable(h);
            if (description_utf8) check_value(h, description_utf8);
            if (static_cast<uint64_t>(size) > h.config.limits().max_tag_size) throw Failure(AG4_LIMIT_EXCEEDED, "the value of " + std::to_string(size) + " bytes is above MaxTagSize");
            const auto* bytes = reinterpret_cast<const std::byte*>(value);
            return set_item(h, tag_id, key_utf8, description_utf8 ? description_utf8 : "", "", nullptr, size > 0 ? std::vector<std::byte>(bytes, bytes + size) : std::vector<std::byte>{}, item_id);
        });
    });
}

ag4_status AG4_CALL ag4_append_item_text(ag4_file* file, int64_t item_id, const char* value_utf8, ag4_error** err) { return change_item(file, item_id, ag4::ItemOp::AppendText, value_utf8, err); }

ag4_status AG4_CALL ag4_replace_item_text(ag4_file* file, int64_t item_id, const char* value_utf8, ag4_error** err) { return change_item(file, item_id, ag4::ItemOp::ReplaceText, value_utf8, err); }

ag4_status AG4_CALL ag4_remove_item(ag4_file* file, int64_t item_id, ag4_error** err) { return change_item(file, item_id, ag4::ItemOp::Remove, nullptr, err); }

ag4_status AG4_CALL ag4_add_picture(ag4_file* file, int64_t tag_id, int32_t picture_type, const char* description_utf8, const uint8_t* data, int32_t size, int64_t* picture_id,
                                    ag4_error** err) {
    return ag4_add_picture_as(file, tag_id, picture_type, nullptr, description_utf8, -1, -1, -1, -1, data, size, picture_id, err);
}

ag4_status AG4_CALL ag4_add_picture_as(ag4_file* file, int64_t tag_id, int32_t picture_type, const char* mime_type, const char* description_utf8, int32_t width, int32_t height,
                                       int32_t depth, int32_t colors, const uint8_t* data, int32_t size, int64_t* picture_id, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        // P6: the arguments, before the scope
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        if (!data || size < 1) throw Failure(AG4_INVALID_ARGUMENT, "the picture must not be null, and hold at least one byte");
        if (picture_type < 0 || picture_type > 20) throw Failure(AG4_INVALID_ARGUMENT, "the picture type " + std::to_string(picture_type) + " is not one of AG4_PICTURE_* (0 to 20)");
        if (width < -1 || height < -1 || depth < -1 || colors < -1) throw Failure(AG4_INVALID_ARGUMENT, "the width, the height, the depth and the colours are -1 (from the bytes) or more");
        NamedPicture named;
        if (mime_type) named.mime = mime_type;
        named.width = width;
        named.height = height;
        named.depth = depth;
        named.colors = colors;
        const std::string description = description_utf8 ? description_utf8 : "";
        return ag4::with_exclusive(*file, [&](ag4_file& h, auto&) { return add_picture(h, tag_id, static_cast<ag4::PictureType>(picture_type), named, description, data, size, picture_id); });
    });
}

ag4_status AG4_CALL ag4_remove_picture(ag4_file* file, int64_t picture_id, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_tag_writable(h);
            const uint64_t id = picture_id > 0 ? static_cast<uint64_t>(picture_id) : 0;
            if (h.tag_edits.item_removed(id)) throw Failure(AG4_NOT_FOUND, "the picture with the ID " + std::to_string(picture_id) + " was removed");
            if (id > h.largest_model_id() || written_as_bytes(h, id)) {   // P3: a picture this set added, or one it wrote as bytes (A6), over a picture of the file too
                const std::vector<uint64_t> items = ag4::picture_items_after_changes(h);
                if (std::find(items.begin(), items.end(), id) == items.end()) throw Failure(AG4_NOT_FOUND, "the ID " + std::to_string(picture_id) + " names no picture");
                change_item_in(h, picture_id, ag4::ItemOp::Remove, nullptr);
                return;
            }
            // P1: the item of the picture, as ag4_remove_item of it does; both IDs give AG4_NOT_FOUND afterwards
            const ag4::PictureInfo& p = h.model.pictures[ag4::lookup_id(h, picture_id, ag4::IdEntry::What::Picture, "picture").picture_index];
            change_item_in(h, static_cast<int64_t>(p.item_id), ag4::ItemOp::Remove, nullptr);
            h.tag_edits.note_removed_item(id);
        });
        return AG4_OK;
    });
}

}  // extern "C"
