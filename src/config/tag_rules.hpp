// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The rules of the general fields (docs/formats/tag-rules.md): per format group the tags ag4_get_field reads from, those
// ag4_set_field writes into and those it removes.  A list is given and shown as text ("Id3v2:create, Id3v1:existing"); the configuration keeps the parsed form.

#include "core/enums.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ag4 {

struct TagInstance;

enum class RuleGroup : uint8_t { Mp3 = 0, Aac, Ape, WavPack, Flac, Ogg, Wav, Aiff, Mp4, Asf, Tta, Musepack };
inline constexpr size_t kRuleGroups = 12;
enum class RuleListKind : uint8_t { Read = 0, Write, Remove };

enum class RuleTag : uint8_t {
    Id3v2 = 0, Ape, Id3v1, Lyrics3, VorbisComment, Info, AiffText, Id3v2Chunk, Ilst, Mdta, Udta, Gpp3, Id3v2Box, AsfContent, AsfExtended, AsfMetadata, AsfLibrary,
    Bext, Cart, Disp,
    StreamGain   // the gain in the stream of a Musepack file: read alone
};
inline constexpr size_t kRuleTags = 21;

enum class RuleMode : uint8_t {
    Existing = 0,   // written where the tag is there
    Create,         // made where it is missing
    Fallback        // made where it is missing and the file holds no other tag of the list
};

struct RuleEntry {
    RuleTag tag = RuleTag::Id3v2;
    RuleMode mode = RuleMode::Existing;
    friend bool operator==(const RuleEntry&, const RuleEntry&) = default;
};

inline constexpr size_t kMaxRuleEntries = 10;   // no group has more tags (a static_assert in tag_rules.cpp)

struct RuleList {
    bool automatic = true;   // the option is empty: AG4's own rules
    uint8_t count = 0;       // 0 and not automatic: "None"
    std::array<RuleEntry, kMaxRuleEntries> entries{};

    std::span<const RuleEntry> items() const noexcept { return {entries.data(), count}; }
    const RuleEntry* find(RuleTag tag) const noexcept;
    friend bool operator==(const RuleList&, const RuleList&) = default;
};

struct GroupRules {
    RuleList read{}, write{}, remove{};
    RuleList& list(RuleListKind kind) noexcept { return kind == RuleListKind::Read ? read : kind == RuleListKind::Write ? write : remove; }
    const RuleList& list(RuleListKind kind) const noexcept { return const_cast<GroupRules*>(this)->list(kind); }
    friend bool operator==(const GroupRules&, const GroupRules&) = default;
};

struct TagRules {
    std::array<GroupRules, kRuleGroups> groups{};
    GroupRules& operator[](RuleGroup g) noexcept { return groups[static_cast<size_t>(g)]; }
    const GroupRules& operator[](RuleGroup g) const noexcept { return groups[static_cast<size_t>(g)]; }
    friend bool operator==(const TagRules&, const TagRules&) = default;
};

// The options of the lists: AG4_OPT_TAGS_MP3_READ = 700 and so on, ten numbers per group.
inline constexpr int32_t kFirstRuleOption = 700;
struct RuleOption {
    RuleGroup group;
    RuleListKind kind;
};
std::optional<RuleOption> rule_option(int32_t option) noexcept;

// The group of a container; nothing for one no tag is written in.
std::optional<RuleGroup> rule_group(Container container) noexcept;

const char* rule_tag_name(RuleTag tag) noexcept;
// The rule tag of a tag of a file; nothing for the pictures of a FLAC file and the chapters of an MP4 or Musepack file.
std::optional<RuleTag> rule_tag_of(const TagInstance& tag, Container container) noexcept;

// A list from its text; Failure(InvalidArgument) naming `key`: a name no tag has, a tag the group does not have (or not in this list), a tag twice, a mode it does not
// know, or one outside of Write.
RuleList parse_rule_list(RuleGroup group, RuleListKind kind, std::string_view key, std::string_view text);
// "" for automatic, "None" for a list without a tag.
std::string print_rule_list(const RuleList& list, RuleListKind kind);
// Failure(InvalidArgument) for a tag in Write and Remove of one group.
void check_rule_combinations(const TagRules& rules);

}  // namespace ag4
