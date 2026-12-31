// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/mapped_fields.hpp"

#include "abi/guard.hpp"
#include "core/utf8.hpp"
#include "tags/aiff_text_write.hpp"
#include "tags/ape_write.hpp"
#include "tags/asf_attributes_write.hpp"
#include "tags/fields.hpp"
#include "tags/id3v1_write.hpp"
#include "tags/id3v2.hpp"
#include "tags/id3v2_write.hpp"
#include "tags/mp4_ilst_write.hpp"
#include "tags/mp4_mdta_write.hpp"
#include "tags/mp4_udta_write.hpp"
#include "tags/riff_info_write.hpp"
#include "tags/vorbis_comment_write.hpp"
#include "text/nocase.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ag4 {
namespace {

[[noreturn]] void bad(const std::string& what) { throw Failure(AG4_INVALID_ARGUMENT, what); }

constexpr std::array<std::pair<const char*, Field>, 7> kSlots = {{{"TITLE", Field::Title}, {"ARTIST", Field::Artist}, {"ALBUM", Field::Album}, {"YEAR", Field::Year}, {"COMMENT", Field::Comment},
                                                                 {"TRACK", Field::Track}, {"GENRE", Field::Genre}}};
constexpr std::array<const char*, 5> kAsfContent = {"Title", "Author", "Copyright", "Description", "Rating"};

bool is_user_frame(std::string_view id) { return id == "TXXX" || id == "WXXX"; }
bool is_comment_frame(std::string_view id) { return id == "COMM" || id == "USLT"; }

// "abc" is the ID "abc ": a blank at the end of a line is not seen.
std::string padded(std::string_view id) {
    std::string out(id);
    if (!out.empty()) out.resize(std::max<size_t>(out.size(), 4), ' ');
    return out;
}
std::string without_blanks(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

bool vorbis_text_key(std::string_view key) {
    return vorbis_valid_key(key) && !equal_nocase(key, "METADATA_BLOCK_PICTURE") && !equal_nocase(key, "COVERART") && !equal_nocase(key, "COVERARTMIME");
}
bool ape_text_key(std::string_view key) { return ape_valid_key(key) && !(key.size() >= 9 && equal_nocase(key.substr(0, 9), "Cover Art")); }

bool ilst_text_key(std::string_view key) {
    if (!mp4_valid_key(key)) return false;
    const std::string shown = mp4_shown_key(key);
    return shown != "covr" && shown != "trkn" && shown != "disk";   // pictures, and a number with its total in one value
}

MapEntry id3v2_entry(std::string_view text) {
    const size_t colon = text.find(':');
    MapEntry e;
    e.key = std::string(text.substr(0, colon));
    if (colon != std::string_view::npos) e.description = std::string(text.substr(colon + 1));
    if (e.key.size() != 4 || !std::all_of(e.key.begin(), e.key.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); })) bad("a frame ID has four characters from A to Z and 0 to 9");
    if (is_user_frame(e.key)) {
        if (e.description.empty()) bad("the frame " + e.key + " needs its description: " + e.key + ":<description>");
    } else if (is_comment_frame(e.key)) {
        if (colon != std::string_view::npos && e.description.empty()) bad("the description behind the colon is empty");
    } else {
        if (!id3v2_is_text_frame(e.key) && e.key[0] != 'W') bad("the frame " + e.key + " holds no text");
        if (colon != std::string_view::npos) bad("the frame " + e.key + " has no description");
    }
    return e;
}

TagType user_type(MapKind kind) { return kind == MapKind::Udta ? TagType::Mp4Udta : TagType::Asset3gpp; }

// Whether an item of the key can hold a text: some want a year, a number or a box that is there.
bool user_text_key(TagType type, const std::string& key) {
    const auto takes = [&](const std::string* text) {
        try {
            mp4_check_user_data_item(type, key, {}, text);
            return true;
        } catch (const Failure&) {
            return false;
        }
    };
    const std::string letter = "x", year = "2000";
    return takes(nullptr) && (takes(&letter) || takes(&year));
}

std::vector<std::string> values_of(const Item& item) {
    std::vector<std::string> out;
    if (item.kind == ItemKind::Number) {
        if (!item.numbers.empty()) out.push_back(std::to_string(item.numbers.front()));
        return out;
    }
    if (item.kind == ItemKind::Text || !item.texts.empty())
        for (const std::string& v : item.texts)
            if (!v.empty()) out.push_back(v);
    return out;
}

// Whether several items of one name are one list, as in the built-in fields of these tags.
bool items_are_a_list(MapKind kind) {
    return kind == MapKind::VorbisComment || kind == MapKind::Ilst || kind == MapKind::Mdta || kind == MapKind::Udta || kind == MapKind::Gpp3 || kind == MapKind::Asf;
}

}  // namespace

MapEntry parse_entry(MapKind kind, std::string_view text) {
    MapEntry e;
    e.key = std::string(text);
    try {
        (void)utf8_to_utf16(e.key);
    } catch (const std::exception&) {
        bad("it is not valid UTF-8");
    }
    if (std::any_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; })) bad("it holds a control character");
    switch (kind) {
        case MapKind::Id3v2: return id3v2_entry(text);
        case MapKind::Ape:
            if (!ape_text_key(text)) bad("an APE key has 2 to 255 characters from 0x20 to 0x7E, and names no cover");
            break;
        case MapKind::VorbisComment:
            if (!vorbis_text_key(text)) bad("a field name of a Vorbis comment has characters from 0x20 to 0x7D without '=', and names no picture");
            break;
        case MapKind::Info:
            e.key = padded(text);
            if (!info_new_id(e.key)) bad("a subchunk ID has four letters or digits");
            break;
        case MapKind::AiffText:
            e.key = padded(text);
            if (!aiff_text_key(e.key)) bad("the text chunks are NAME, AUTH, (c), ANNO and COMT");
            break;
        case MapKind::Id3v1: {
            const auto slot = std::find_if(kSlots.begin(), kSlots.end(), [&](const auto& s) { return equal_nocase(s.first, text); });
            if (slot == kSlots.end()) bad("the entries of an ID3v1 tag are TITLE, ARTIST, ALBUM, YEAR, COMMENT, TRACK and GENRE");
            e.key = slot->first;
            break;
        }
        case MapKind::Ilst:
            if (!ilst_text_key(text)) bad("it is no item with a text: four characters, or ----:<mean>:<name>");
            e.key = mp4_shown_key(text);
            break;
        case MapKind::Mdta:
            if (!mp4_valid_mdta_key(text)) bad("it is no key of the QuickTime metadata");
            break;
        case MapKind::Udta:
        case MapKind::Gpp3:
            if (!user_text_key(user_type(kind), e.key)) bad("it is no item with a text");
            break;
        case MapKind::Asf:
            if (asf_is_picture_key(e.key)) bad("the attribute holds a picture");
            break;
    }
    return e;
}

std::string shown_entry(MapKind kind, const MapEntry& e) {
    if (kind == MapKind::Id3v2) return e.description.empty() ? e.key : e.key + ":" + e.description;
    return kind == MapKind::Info || kind == MapKind::AiffText ? without_blanks(e.key) : e.key;
}

std::optional<MapEntry> free_entry(MapKind kind, const std::string& name) {
    switch (kind) {
        case MapKind::Id3v2: return MapEntry{false, "TXXX", name};
        case MapKind::Ape: return ape_text_key(name) ? std::optional(MapEntry{false, name, {}}) : std::nullopt;
        case MapKind::VorbisComment: return vorbis_text_key(name) ? std::optional(MapEntry{false, name, {}}) : std::nullopt;
        case MapKind::Ilst: {
            const std::string key = "----:com.apple.iTunes:" + name;
            return mp4_valid_key(key) ? std::optional(MapEntry{false, key, {}}) : std::nullopt;
        }
        case MapKind::Mdta: return mp4_valid_mdta_key(name) ? std::optional(MapEntry{false, name, {}}) : std::nullopt;
        case MapKind::Asf: return asf_is_picture_key(name) ? std::nullopt : std::optional(MapEntry{false, name, {}});
        case MapKind::Id3v1:
        case MapKind::Info:
        case MapKind::AiffText:
        case MapKind::Udta:
        case MapKind::Gpp3: break;
    }
    return std::nullopt;
}

bool entry_matches(TagType type, const std::string& key, const std::string& description, const MapEntry& entry) {
    const std::optional<MapKind> kind = map_kind_of(type);
    if (!kind || entry.builtin) return false;
    switch (*kind) {
        case MapKind::Id3v2: return key == entry.key && equal_nocase(description, entry.description);
        case MapKind::Ape:
        case MapKind::VorbisComment:
        case MapKind::Mdta:
        case MapKind::Asf: return equal_nocase(key, entry.key);
        case MapKind::Ilst: return key.starts_with("----:") ? equal_nocase(key, entry.key) : key == entry.key;
        case MapKind::Id3v1:
        case MapKind::Info:
        case MapKind::AiffText:
        case MapKind::Udta:
        case MapKind::Gpp3: return key == entry.key;
    }
    return false;
}

bool entry_matches(const TagInstance& tag, const Item& item, const MapEntry& entry) {
    if (item.stream != 0) return false;   // ASF: an attribute of one stream is no value of the file
    if (map_kind_of(tag.type) != MapKind::Id3v2) return entry_matches(tag.type, item.key, item.description, entry);
    const bool described = is_user_frame(entry.key) || is_comment_frame(entry.key);   // the other frames have none that would count
    std::string key = item.key;
    if (tag.type == TagType::Id3v2_2 || tag.version_major == 2) key = id3v2_written_key(item.key, 2, 3).value_or(std::string());
    return entry_matches(tag.type, key, described ? item.description : std::string(), entry);
}

std::vector<std::string> entry_values(const TagInstance& tag, const MapEntry& entry) {
    std::vector<std::string> out;
    const std::optional<MapKind> kind = map_kind_of(tag.type);
    if (!kind) return out;
    for (const Item& item : tag.items) {
        if (!entry_matches(tag, item, entry)) continue;
        const std::vector<std::string> v = values_of(item);
        out.insert(out.end(), v.begin(), v.end());
        if (!out.empty() && !items_are_a_list(*kind)) break;
    }
    return out;
}

bool entry_has_place(TagType type, const MapEntry& entry) {
    if (type == TagType::AsfContent) return std::find(kAsfContent.begin(), kAsfContent.end(), entry.key) != kAsfContent.end();
    return map_kind_of(type).has_value();
}

bool entry_of_version(TagType type, const TagFlavour& flavour, const MapEntry& entry) { return map_kind_of(type) != MapKind::Id3v2 || id3v2_frame_in_version(entry.key, flavour.id3v2_version); }

void check_entry_value(TagType type, const TagFlavour& flavour, const MapEntry& entry, const std::string& value) {
    const std::optional<MapKind> kind = map_kind_of(type);
    if (!kind || !entry_has_place(type, entry)) throw Failure(AG4_UNSUPPORTED, "the tag has no place for the entry " + entry.key);
    switch (*kind) {
        case MapKind::Id3v2:
            if (entry.key[0] == 'W') {
                if (value.empty() && entry.key != "WXXX") throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the URL frame " + entry.key + " must not be empty: a frame has at least one byte");
                for (const char32_t cp : utf8_code_points(value, entry.key.c_str()))
                    if (cp > 0xFF) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the URL frame " + entry.key + " has a character that ISO-8859-1 cannot hold");
            }
            return;
        case MapKind::Ape: ape_check_text(value, flavour.ape_version); return;
        case MapKind::AiffText:
            if (!aiff_text_holds(value)) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the AIFF text chunks hold only ASCII (0x01 to 0x7F)");
            return;
        case MapKind::Ilst: mp4_check_text(entry.key, value); return;
        case MapKind::Udta:
        case MapKind::Gpp3: mp4_check_user_data_item(type, entry.key, {}, &value); return;
        case MapKind::Id3v1: id3v1_check_exact(id3v1_slot(entry), value, flavour.fallback); return;
        case MapKind::VorbisComment:
        case MapKind::Info:
        case MapKind::Mdta:
        case MapKind::Asf: return;
    }
}

Field id3v1_slot(const MapEntry& entry) {
    for (const auto& [key, field] : kSlots)
        if (entry.key == key) return field;
    throw Failure(AG4_INTERNAL, "an entry that is no slot of an ID3v1 tag");
}

std::vector<TagChange> changes_of_field(const FieldView& view, TagType type, const TagFlavour& flavour, const TagInstance* tag, Field field, const std::string* value) {
    const std::optional<MapKind> kind = map_kind_of(type);
    const std::optional<std::vector<MapEntry>> line = kind ? view.entries(*kind, field) : std::nullopt;
    const auto edit = [&](Field f) { return FieldEdit{f, value ? std::optional(*value) : std::nullopt}; };
    if (!line) {
        if (is_named(field) || !tag_has_place(type, flavour, field)) return {};
        return {edit(field)};
    }
    const auto has_place = [&](const MapEntry& e) { return e.builtin ? !is_named(field) && tag_has_place(type, flavour, field) : entry_has_place(type, e); };
    const auto change = [&](const MapEntry& e, bool set) -> TagChange {
        if (e.builtin || *kind == MapKind::Id3v1) {
            const Field f = e.builtin ? field : id3v1_slot(e);
            return set ? edit(f) : FieldEdit{f, std::nullopt};
        }
        ItemChange c;
        c.op = set ? ItemOp::SetEntry : ItemOp::RemoveEntry;
        c.key = e.key;
        c.description = e.description;
        if (set) c.text = *value;
        return c;
    };
    std::vector<TagChange> out;
    const MapEntry* chosen = nullptr;
    if (value) {   // M2: the first entry of this version, or one the tag holds all the same; else the first there is a place for
        for (const MapEntry& e : *line)
            if (!chosen && has_place(e) && (e.builtin || entry_of_version(type, flavour, e) || (tag && !entry_values(*tag, e).empty()))) chosen = &e;
        for (const MapEntry& e : *line)
            if (!chosen && has_place(e)) chosen = &e;
        if (!chosen) return {};
    }
    if (!value || value->empty())   // M3; an empty value reads as none, so the next entry would be read
        for (const MapEntry& e : *line)
            if (&e != chosen && has_place(e)) out.push_back(change(e, false));
    if (chosen) out.push_back(change(*chosen, true));
    return out;
}

bool same_place(TagType type, const TagChange& a, const TagChange& b) {
    const auto* fa = std::get_if<FieldEdit>(&a);
    const auto* fb = std::get_if<FieldEdit>(&b);
    if (fa && fb) return fa->field == fb->field;
    const auto* ia = std::get_if<ItemChange>(&a);
    const auto* ib = std::get_if<ItemChange>(&b);
    if (ia && ib) return entry_matches(type, ia->key, ia->description, MapEntry{false, ib->key, ib->description});
    const FieldEdit* field = fa ? fa : fb;
    const ItemChange* item = ia ? ia : ib;
    if (!field || !item) return false;
    TagInstance one;   // a tag of this entry alone: whether the built-in field reads it
    one.type = type;
    one.version_major = type == TagType::Id3v2_4 ? 4 : 3;
    Item i;
    i.kind = ItemKind::Text;
    i.key = item->key;
    i.description = item->description;
    for (const char* sample : {"1/2", "1"}) {
        i.texts = {sample};
        one.items = {i};
        if (!field_values(one, field->field).empty()) return true;
    }
    return false;
}

}  // namespace ag4
