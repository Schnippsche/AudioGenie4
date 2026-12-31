// SPDX-License-Identifier: LGPL-2.1-or-later
#include "config/field_map.hpp"

#include "abi/guard.hpp"
#include "config/options.hpp"
#include "core/utf8.hpp"
#include "tags/fields_write.hpp"
#include "tags/mapped_fields.hpp"
#include "text/nocase.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <array>
#include <iterator>

namespace ag4 {
namespace {

constexpr std::array<const char*, kMapKinds> kKindNames = {"Id3v2", "Ape", "Id3v1", "VorbisComment", "Info", "AiffText", "Ilst", "Mdta", "Udta", "Gpp3", "Asf"};
constexpr std::array<const char*, kRuleGroups> kGroupNames = {"Mp3", "Aac", "Ape", "WavPack", "Flac", "Ogg", "Wav", "Aiff", "Mp4", "Asf", "Tta", "Musepack"};

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

[[noreturn]] void bad(std::string_view key, const std::string& what) { throw Failure(AG4_INVALID_ARGUMENT, std::string(key) + " " + what); }

// "<first>.<second>.<rest>"; the rest may hold points.
struct KeyParts {
    std::string_view first, second, rest;
};
std::optional<KeyParts> parts_of(std::string_view key) noexcept {
    const size_t a = key.find('.');
    if (a == std::string_view::npos) return std::nullopt;
    const size_t b = key.find('.', a + 1);
    if (b == std::string_view::npos) return std::nullopt;
    return KeyParts{key.substr(0, a), key.substr(a + 1, b - a - 1), key.substr(b + 1)};
}

template <size_t N>
std::optional<size_t> index_of(const std::array<const char*, N>& names, std::string_view name) noexcept {
    for (size_t i = 0; i < N; ++i)
        if (name == names[i]) return i;
    return std::nullopt;
}

std::optional<RuleListKind> list_kind(std::string_view name) noexcept {
    if (name == "Read") return RuleListKind::Read;
    if (name == "Write") return RuleListKind::Write;
    return std::nullopt;
}

std::string canonical_name(std::string_view key, std::string_view name) {
    try {
        check_field_name(name);
    } catch (const Failure& f) {
        bad(key, std::string("names no field: ") + f.what());
    }
    const std::optional<Field> f = builtin_field(name);
    return f ? std::string(field_name(*f)) : std::string(name);
}

// The entries of a line: separated by commas; one with a comma stands in quotation marks, a mark in it is doubled.
struct RawEntry {
    std::string text;
    bool quoted = false;
};
std::vector<RawEntry> split_entries(std::string_view key, std::string_view value) {
    std::vector<RawEntry> out;
    for (bool more = true; more;) {
        value = trim(value);
        RawEntry e;
        if (!value.empty() && value.front() == '"') {
            e.quoted = true;
            size_t i = 1;
            for (;; ++i) {
                if (i >= value.size()) bad(key, "has an entry without its closing quotation mark");
                if (value[i] != '"') e.text.push_back(value[i]);
                else if (i + 1 < value.size() && value[i + 1] == '"') e.text.push_back(value[i++]);
                else break;
            }
            value = trim(value.substr(i + 1));
            if (!value.empty() && value.front() != ',') bad(key, "has text behind the closing quotation mark");
            more = !value.empty();
            if (more) value.remove_prefix(1);
        } else {
            const size_t comma = value.find(',');
            more = comma != std::string_view::npos;
            e.text = std::string(trim(value.substr(0, comma)));
            if (more) value.remove_prefix(comma + 1);
        }
        if (e.text.empty()) bad(key, "has an empty entry");
        out.push_back(std::move(e));
        if (out.size() > kMaxMapEntries) bad(key, "has more than " + std::to_string(kMaxMapEntries) + " entries");
    }
    return out;
}

std::string print_entry(MapKind kind, const MapEntry& e) {
    if (e.builtin) return "Default";
    std::string text = shown_entry(kind, e);
    const bool plain = text.find_first_of(",\"") == std::string::npos && text != "Default" && text.front() != ' ' && text.back() != ' ' && text.front() != '\t' && text.back() != '\t';
    if (plain) return text;
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"') out.push_back('"');
        out.push_back(c);
    }
    return out + "\"";
}

}  // namespace

const char* map_kind_name(MapKind kind) noexcept { return kKindNames[static_cast<size_t>(kind)]; }

std::optional<MapKind> map_kind_of(TagType type) noexcept {
    switch (type) {
        case TagType::Id3v2_2:
        case TagType::Id3v2_3:
        case TagType::Id3v2_4:
        case TagType::Id3v2InContainer: return MapKind::Id3v2;
        case TagType::Ape1:
        case TagType::Ape2: return MapKind::Ape;
        case TagType::Id3v1: return MapKind::Id3v1;
        case TagType::VorbisComment: return MapKind::VorbisComment;
        case TagType::RiffInfo: return MapKind::Info;
        case TagType::AiffText: return MapKind::AiffText;
        case TagType::Mp4Ilst: return MapKind::Ilst;
        case TagType::Mp4Mdta: return MapKind::Mdta;
        case TagType::Mp4Udta: return MapKind::Udta;
        case TagType::Asset3gpp: return MapKind::Gpp3;
        case TagType::AsfContent:
        case TagType::AsfExtended:
        case TagType::AsfMetadata:
        case TagType::AsfMetadataLibrary: return MapKind::Asf;
        case TagType::None:
        case TagType::Lyrics3v1:
        case TagType::Lyrics3v2:
        case TagType::RiffBext:
        case TagType::RiffCart:
        case TagType::RiffDisp:
        case TagType::FlacPictures:
        case TagType::MusepackChapters:
        case TagType::MusepackGain:
        case TagType::Mp4Chapters: break;
    }
    return std::nullopt;
}

bool group_has_kind(RuleGroup group, MapKind kind) noexcept {
    switch (kind) {
        case MapKind::Id3v2:
        case MapKind::Ape:
        case MapKind::Id3v1: return true;   // around the audio, in every format
        case MapKind::VorbisComment: return group == RuleGroup::Flac || group == RuleGroup::Ogg;
        case MapKind::Info: return group == RuleGroup::Wav;
        case MapKind::AiffText: return group == RuleGroup::Aiff;
        case MapKind::Ilst:
        case MapKind::Mdta:
        case MapKind::Udta:
        case MapKind::Gpp3: return group == RuleGroup::Mp4;
        case MapKind::Asf: return group == RuleGroup::Asf;
    }
    return false;
}

const MapLine* FieldSetup::map(MapKind kind, std::string_view field) const noexcept {
    for (const MapLine& l : maps)
        if (l.kind == kind && equal_nocase(l.field, field)) return &l;
    return nullptr;
}

const RuleList* FieldSetup::list(RuleGroup group, RuleListKind kind, std::string_view field) const noexcept {
    for (const FieldListLine& l : lists)
        if (l.group == group && l.kind == kind && equal_nocase(l.field, field)) return &l.list;
    return nullptr;
}

bool is_field_setup_key(std::string_view key) noexcept {
    if (key == "Maps" || key.starts_with("Map.")) return true;
    const std::optional<KeyParts> p = parts_of(key);
    return p && index_of(kGroupNames, p->first) && (list_kind(p->second) || p->second == "Remove");
}

void assign_field_line(FieldSetup& setup, std::string_view key, std::string_view value) {
    if (static_cast<int64_t>(value.size()) > kMaxStringOption) bad(key, "is longer than " + std::to_string(kMaxStringOption) + " bytes");
    value = trim(value);
    if (key == "Maps") {
        if (!value.empty()) bad(key, "takes no value: the empty line takes every map and every list of a field away");
        setup = FieldSetup{};
        return;
    }
    const std::optional<KeyParts> p = parts_of(key);
    if (!p) bad(key, "is no line of a map: Map.<kind of tag>.<field>");
    const std::string field = canonical_name(key, p->rest);
    if (p->first != "Map") {
        const std::optional<RuleListKind> kind = list_kind(p->second);
        if (!kind) bad(key, "is no list of a field: Remove concerns whole tags and stays with the group");
        const std::optional<size_t> group_at = index_of(kGroupNames, p->first);
        if (!group_at) bad(key, "names no group of formats");
        const auto group = static_cast<RuleGroup>(*group_at);
        std::erase_if(setup.lists, [&](const FieldListLine& l) { return l.group == group && l.kind == *kind && equal_nocase(l.field, field); });
        if (!value.empty()) setup.lists.push_back({group, *kind, field, parse_rule_list(group, *kind, key, value)});
        return;
    }
    const std::optional<size_t> at = index_of(kKindNames, p->second);
    if (!at) {
        std::string names;
        for (const char* n : kKindNames) names += (names.empty() ? "" : ", ") + std::string(n);
        bad(key, "names no kind of tag with a map: '" + std::string(p->second) + "' (possible: " + names + ")");
    }
    MapLine line{static_cast<MapKind>(*at), field, {}};
    if (!value.empty())
        for (const RawEntry& raw : split_entries(key, value)) {
            MapEntry e;
            if (raw.text == "Default" && !raw.quoted) {
                e.builtin = true;
            } else {
                try {
                    e = parse_entry(line.kind, raw.text);
                } catch (const Failure& f) {
                    bad(key, "has the entry '" + raw.text + "' that no field can be: " + f.what());
                }
            }
            if (std::find(line.entries.begin(), line.entries.end(), e) != line.entries.end()) bad(key, "names " + raw.text + " twice");
            line.entries.push_back(std::move(e));
        }
    std::erase_if(setup.maps, [&](const MapLine& l) { return l.kind == line.kind && equal_nocase(l.field, field); });
    if (!line.entries.empty()) setup.maps.push_back(std::move(line));
}

std::string print_field_setup(const FieldSetup& setup) {
    std::string out = "Maps =\n";
    for (const MapLine& l : setup.maps) {
        std::string value;
        for (const MapEntry& e : l.entries) value += (value.empty() ? "" : ", ") + print_entry(l.kind, e);
        out += std::string("Map.") + map_kind_name(l.kind) + "." + l.field + " = " + value + "\n";
    }
    for (const FieldListLine& l : setup.lists)
        out += std::string(kGroupNames[static_cast<size_t>(l.group)]) + (l.kind == RuleListKind::Read ? ".Read." : ".Write.") + l.field + " = " + print_rule_list(l.list, l.kind) + "\n";
    return out;
}

void check_field_lists(const FieldSetup& setup, const TagRules& rules) {
    for (const FieldListLine& l : setup.lists) {
        if (l.kind != RuleListKind::Write) continue;
        for (const RuleEntry& e : rules[l.group].remove.items())
            if (l.list.find(e.tag)) {
                const std::string group = kGroupNames[static_cast<size_t>(l.group)];
                std::string what = rule_tag_name(e.tag);
                what.append(" cannot stand in ").append(group).append(".Write.").append(l.field).append(" and in ").append(group).append(".Remove");
                throw Failure(AG4_INVALID_ARGUMENT, what);
            }
    }
}

std::optional<Field> builtin_field(std::string_view name) noexcept {
    for (uint16_t i = 1; i <= static_cast<uint16_t>(Field::ReplayGainAlbum); ++i)
        if (equal_nocase(name, field_name(static_cast<Field>(i)))) return static_cast<Field>(i);
    return std::nullopt;
}

void check_field_name(std::string_view name) {
    if (name.empty()) throw Failure(AG4_INVALID_ARGUMENT, "the name of a field must not be empty");
    if (name.size() > kMaxFieldName) throw Failure(AG4_INVALID_ARGUMENT, "the name of a field has at most " + std::to_string(kMaxFieldName) + " bytes");
    if (name.front() == ' ' || name.back() == ' ') throw Failure(AG4_INVALID_ARGUMENT, "the name of a field must not start or end with a blank");
    if (std::any_of(name.begin(), name.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; }))
        throw Failure(AG4_INVALID_ARGUMENT, "the name of a field must not hold a control character");
    try {
        (void)utf8_to_utf16(std::string(name));
    } catch (const std::exception&) {
        throw Failure(AG4_INVALID_ARGUMENT, "the name of a field is not valid UTF-8");
    }
}

std::optional<Field> FieldNames::find(std::string_view name) const noexcept {
    if (const std::optional<Field> f = builtin_field(name)) return f;
    for (size_t i = 0; i < names_.size(); ++i)
        if (equal_nocase(names_[i], name)) return static_cast<Field>(kFirstNamedField + i);
    return std::nullopt;
}

Field FieldNames::of(std::string_view name) {
    if (const std::optional<Field> f = find(name)) return *f;
    constexpr size_t kMost = 10000;
    if (names_.size() >= kMost) throw Failure(AG4_LIMIT_EXCEEDED, "one set of changes holds at most " + std::to_string(kMost) + " named fields");
    names_.emplace_back(name);
    return static_cast<Field>(kFirstNamedField + names_.size() - 1);
}

std::string FieldNames::name(Field f) const {
    if (!is_named(f)) return field_name(f);
    const size_t i = static_cast<size_t>(f) - kFirstNamedField;
    return i < names_.size() ? names_[i] : std::string("a named field");
}

std::string FieldView::name(Field f) const { return names ? names->name(f) : std::string(field_name(f)); }

std::optional<std::vector<MapEntry>> FieldView::entries(MapKind kind, Field field) const {
    const bool named = is_named(field);
    if (!named && (!setup || setup->maps.empty())) return std::nullopt;
    const std::string wanted = name(field);
    const MapLine* line = setup ? setup->map(kind, wanted) : nullptr;
    if (!named) {
        if (!line || (line->entries.size() == 1 && line->entries.front().builtin)) return std::nullopt;
        return line->entries;
    }
    // a name of the caller: `Default` is the free entry of this name, and so is the lack of a line
    const std::optional<MapEntry> free = free_entry(kind, wanted);
    std::vector<MapEntry> out;
    if (!line) {
        if (free) out.push_back(*free);
        return out;
    }
    for (const MapEntry& e : line->entries) {
        if (!e.builtin) out.push_back(e);
        else if (free) out.push_back(*free);
    }
    return out;
}

const RuleList& FieldView::list(RuleGroup group, RuleListKind kind, Field field, const RuleList& group_list) const {
    if (!setup || setup->lists.empty()) return group_list;
    const RuleList* own = setup->list(group, kind, name(field));
    return own ? *own : group_list;
}

}  // namespace ag4
