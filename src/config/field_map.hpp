// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The map of the general fields and their lists per field (docs/formats/tag-rules.md): which entry of a kind of tag a field is
// ("Map.Id3v2.AlbumArtist = TPE2, TXXX:ALBUMARTIST"), and the lists that count for one field alone ("Mp3.Write.Comment = Id3v2:create").  A field is one of AG4 or a name
// of the caller; both are asked for by name, without regard to case.

#include "config/tag_rules.hpp"
#include "core/enums.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

// The kinds of tag a map has: an ID3v2 tag is one kind wherever it stands, and so are the four objects of ASF.
enum class MapKind : uint8_t { Id3v2 = 0, Ape, Id3v1, VorbisComment, Info, AiffText, Ilst, Mdta, Udta, Gpp3, Asf };
inline constexpr size_t kMapKinds = 11;

const char* map_kind_name(MapKind kind) noexcept;
// Nothing for a tag without a map (Lyrics3, bext, cart, DISP, the pictures of FLAC, the chapters).
std::optional<MapKind> map_kind_of(TagType type) noexcept;
bool group_has_kind(RuleGroup group, MapKind kind) noexcept;

// One entry of a line: `Default`, what AG4 does by itself for the field, or an entry of the tag that holds the value as plain text.
struct MapEntry {
    bool builtin = false;
    std::string key;
    std::string description;   // ID3v2 alone: TXXX, WXXX, COMM, USLT
    friend bool operator==(const MapEntry&, const MapEntry&) = default;
};

struct MapLine {
    MapKind kind = MapKind::Id3v2;
    std::string field;   // the name: as AG4 spells its own fields, else as given
    std::vector<MapEntry> entries;
    friend bool operator==(const MapLine&, const MapLine&) = default;
};

struct FieldListLine {
    RuleGroup group = RuleGroup::Mp3;
    RuleListKind kind = RuleListKind::Read;   // Read or Write
    std::string field;
    RuleList list{};
    friend bool operator==(const FieldListLine&, const FieldListLine&) = default;
};

inline constexpr size_t kMaxMapEntries = 16;     // of one line
inline constexpr size_t kMaxFieldName = 255;     // bytes

// All lines of a configuration, in the order they were given.
struct FieldSetup {
    std::vector<MapLine> maps;
    std::vector<FieldListLine> lists;

    const MapLine* map(MapKind kind, std::string_view field) const noexcept;
    const RuleList* list(RuleGroup group, RuleListKind kind, std::string_view field) const noexcept;
    bool empty() const noexcept { return maps.empty() && lists.empty(); }
    friend bool operator==(const FieldSetup&, const FieldSetup&) = default;
};

// Whether a key of the text is a line of this kind: "Maps", "Map.<kind>.<field>", "<Group>.<Read|Write>.<field>".
bool is_field_setup_key(std::string_view key) noexcept;
// Takes one line into the setup; an empty value takes the line of this field away, "Maps" every line.  Failure(InvalidArgument) for a line AG4 cannot use.
void assign_field_line(FieldSetup& setup, std::string_view key, std::string_view value);
// The lines as text, each with its end; "Maps =" in front.
std::string print_field_setup(const FieldSetup& setup);
// Failure(InvalidArgument) for a tag in the Write list of a field and in Remove of the group.
void check_field_lists(const FieldSetup& setup, const TagRules& rules);

// A field of AG4 by its name, without regard to case.
std::optional<Field> builtin_field(std::string_view name) noexcept;
// Failure(InvalidArgument): empty, too long, no UTF-8, a control character, blanks at an end.
void check_field_name(std::string_view name);

// ---- named fields as values of Field

inline constexpr uint16_t kFirstNamedField = 1000;
constexpr bool is_named(Field f) noexcept { return static_cast<uint16_t>(f) >= kFirstNamedField; }

// The named fields of one set of changes, or of one call.
class FieldNames {
public:
    // The field of the name: one of AG4, or the number of the name here, given at its first use.  Failure(LimitExceeded) when no number is left.
    Field of(std::string_view name);
    std::optional<Field> find(std::string_view name) const noexcept;
    // The name as it was first given; that of a field of AG4 for the others.
    std::string name(Field f) const;
    const std::vector<std::string>& names() const noexcept { return names_; }
    void clear() noexcept { names_.clear(); }

private:
    std::vector<std::string> names_;
};

// What reading and writing by fields asks: the lines and the names.  Without both: what AG4 does by itself.
struct FieldView {
    const FieldSetup* setup = nullptr;
    const FieldNames* names = nullptr;

    // Where the field stands in a kind of tag.  No value: as AG4 has it by itself.  Empty: this kind has no place for it.
    std::optional<std::vector<MapEntry>> entries(MapKind kind, Field field) const;
    // The list of the field, or `group_list`.
    const RuleList& list(RuleGroup group, RuleListKind kind, Field field, const RuleList& group_list) const;
    std::string name(Field f) const;
};

}  // namespace ag4
