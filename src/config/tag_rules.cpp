// SPDX-License-Identifier: LGPL-2.1-or-later
#include "config/tag_rules.hpp"

#include "abi/guard.hpp"
#include "config/options.hpp"
#include "model/model.hpp"
#include "tags/check_field.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <bit>

namespace ag4 {
namespace {

constexpr const char* kNames[] = {"Id3v2", "Ape", "Id3v1", "Lyrics3", "VorbisComment", "Info", "AiffText", "Id3v2Chunk", "Ilst", "Mdta",
                                  "Udta", "Gpp3", "Id3v2Box", "AsfContent", "AsfExtended", "AsfMetadata", "AsfLibrary", "Bext", "Cart", "Disp", "StreamGain"};
static_assert(std::size(kNames) == kRuleTags);

constexpr uint32_t bit(RuleTag t) { return uint32_t{1} << static_cast<unsigned>(t); }
template <class... T>
constexpr uint32_t bits(T... t) { return (bit(t) | ...); }

constexpr uint32_t kAround = bits(RuleTag::Id3v2, RuleTag::Ape, RuleTag::Id3v1, RuleTag::Lyrics3);
constexpr uint32_t kOnlyRemoved = bits(RuleTag::Bext, RuleTag::Cart, RuleTag::Disp);
constexpr uint32_t kOnlyRead = bit(RuleTag::StreamGain);

// The tags of a group, in the order of RuleGroup.
constexpr uint32_t kGroupTags[] = {
    kAround, kAround, kAround, kAround,
    kAround | bit(RuleTag::VorbisComment), kAround | bit(RuleTag::VorbisComment),
    kAround | bits(RuleTag::Info, RuleTag::Id3v2Chunk) | kOnlyRemoved,
    kAround | bits(RuleTag::AiffText, RuleTag::Id3v2Chunk),
    kAround | bits(RuleTag::Ilst, RuleTag::Mdta, RuleTag::Udta, RuleTag::Gpp3, RuleTag::Id3v2Box),
    kAround | bits(RuleTag::AsfContent, RuleTag::AsfExtended, RuleTag::AsfMetadata, RuleTag::AsfLibrary),
    kAround,
    kAround | bit(RuleTag::StreamGain),
};
static_assert(std::size(kGroupTags) == kRuleGroups);
static_assert(std::ranges::all_of(kGroupTags, [](uint32_t tags) { return static_cast<size_t>(std::popcount(tags)) <= kMaxRuleEntries; }));

constexpr uint32_t allowed(RuleGroup group, RuleListKind kind) {
    const uint32_t tags = kGroupTags[static_cast<size_t>(group)];
    if (kind == RuleListKind::Remove) return tags & ~kOnlyRead;
    return kind == RuleListKind::Read ? tags & ~kOnlyRemoved : tags & ~(kOnlyRemoved | kOnlyRead | bit(RuleTag::Lyrics3));
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

std::string names_of(uint32_t tags) {
    std::string out;
    for (size_t i = 0; i < kRuleTags; ++i)
        if (tags & (uint32_t{1} << i)) out += (out.empty() ? "" : ", ") + std::string(kNames[i]);
    return out;
}

[[noreturn]] void bad(std::string_view key, const std::string& what) { throw Failure(AG4_INVALID_ARGUMENT, std::string(key) + " " + what); }

}  // namespace

const RuleEntry* RuleList::find(RuleTag tag) const noexcept {
    for (const RuleEntry& e : items())
        if (e.tag == tag) return &e;
    return nullptr;
}

std::optional<RuleOption> rule_option(int32_t option) noexcept {
    const int32_t at = option - kFirstRuleOption;
    if (at < 0 || at >= static_cast<int32_t>(kRuleGroups) * 10 || at % 10 > 2) return std::nullopt;
    return RuleOption{static_cast<RuleGroup>(at / 10), static_cast<RuleListKind>(at % 10)};
}

std::optional<RuleGroup> rule_group(Container container) noexcept {
    switch (container) {
        case Container::MpegAudio: return RuleGroup::Mp3;
        case Container::AacAdts:
        case Container::AacAdif: return RuleGroup::Aac;
        case Container::MonkeysAudio: return RuleGroup::Ape;
        case Container::WavPack: return RuleGroup::WavPack;
        case Container::Flac: return RuleGroup::Flac;
        case Container::Ogg: return RuleGroup::Ogg;
        case Container::Wav:
        case Container::Rf64:
        case Container::Rifx:
        case Container::Bw64: return RuleGroup::Wav;
        case Container::Aiff: return RuleGroup::Aiff;
        case Container::Mp4: return RuleGroup::Mp4;
        case Container::Asf: return RuleGroup::Asf;
        case Container::Tta: return RuleGroup::Tta;
        case Container::Musepack: return RuleGroup::Musepack;
        case Container::Unknown: break;
    }
    return std::nullopt;
}

const char* rule_tag_name(RuleTag tag) noexcept { return kNames[static_cast<size_t>(tag)]; }

std::optional<RuleTag> rule_tag_of(const TagInstance& tag, Container container) noexcept {
    switch (tag.type) {
        case TagType::Id3v2_2:
        case TagType::Id3v2_3:
        case TagType::Id3v2_4: return RuleTag::Id3v2;
        case TagType::Id3v2InContainer: return container == Container::Mp4 ? RuleTag::Id3v2Box : RuleTag::Id3v2Chunk;
        case TagType::Ape1:
        case TagType::Ape2: return RuleTag::Ape;
        case TagType::Id3v1: return RuleTag::Id3v1;
        case TagType::Lyrics3v1:
        case TagType::Lyrics3v2: return RuleTag::Lyrics3;
        case TagType::VorbisComment: return RuleTag::VorbisComment;
        case TagType::RiffInfo: return RuleTag::Info;
        case TagType::RiffBext: return RuleTag::Bext;
        case TagType::RiffCart: return RuleTag::Cart;
        case TagType::RiffDisp: return RuleTag::Disp;
        case TagType::AiffText: return RuleTag::AiffText;
        case TagType::Mp4Ilst: return RuleTag::Ilst;
        case TagType::Mp4Mdta: return RuleTag::Mdta;
        case TagType::Mp4Udta: return RuleTag::Udta;
        case TagType::Asset3gpp: return RuleTag::Gpp3;
        case TagType::MusepackGain: return RuleTag::StreamGain;
        case TagType::AsfContent: return RuleTag::AsfContent;
        case TagType::AsfExtended: return RuleTag::AsfExtended;
        case TagType::AsfMetadata: return RuleTag::AsfMetadata;
        case TagType::AsfMetadataLibrary: return RuleTag::AsfLibrary;
        case TagType::None:
        case TagType::FlacPictures:
        case TagType::MusepackChapters:
        case TagType::Mp4Chapters: break;
    }
    return std::nullopt;
}

RuleList parse_rule_list(RuleGroup group, RuleListKind kind, std::string_view key, std::string_view text) {
    RuleList out;
    text = trim(text);
    if (text.empty()) return out;
    out.automatic = false;
    if (text == "None") return out;
    const uint32_t tags = allowed(group, kind);
    for (bool more = true; more;) {
        const size_t comma = text.find(',');
        more = comma != std::string_view::npos;
        const std::string_view part = trim(text.substr(0, comma));
        if (more) text.remove_prefix(comma + 1);
        const size_t colon = part.find(':');
        const std::string_view name = trim(part.substr(0, colon));
        RuleEntry e;
        const auto* const at = std::find(std::begin(kNames), std::end(kNames), name);
        if (at == std::end(kNames) || !(tags & bit(static_cast<RuleTag>(at - std::begin(kNames)))))
            bad(key, "has no tag '" + std::string(name) + "' (possible: " + names_of(tags) + ", or None)" +
                         (kind == RuleListKind::Write && name == kNames[static_cast<size_t>(RuleTag::Lyrics3)] ? std::string("; ") + kLyrics3NotWritten : std::string()));
        e.tag = static_cast<RuleTag>(at - std::begin(kNames));
        if (out.find(e.tag)) bad(key, "names " + std::string(name) + " twice");
        if (colon != std::string_view::npos) {
            const std::string_view mode = trim(part.substr(colon + 1));
            if (kind != RuleListKind::Write) bad(key, "takes no mode: '" + std::string(part) + "'");
            if (mode != "existing" && e.tag == RuleTag::Id3v2 && (group == RuleGroup::Wav || group == RuleGroup::Aiff))   // a tag in front of the form hides it from other programs
                bad(key, "makes no Id3v2 tag in front of the form: a new ID3v2 tag is Id3v2Chunk here");
            if (mode == "create") e.mode = RuleMode::Create;
            else if (mode == "fallback") e.mode = RuleMode::Fallback;
            else if (mode != "existing") bad(key, "has no mode '" + std::string(mode) + "' (possible: existing, create, fallback)");
        }
        out.entries[out.count++] = e;   // a tag stands once, so the group's number of tags is the limit
    }
    return out;
}

std::string print_rule_list(const RuleList& list, RuleListKind kind) {
    if (list.automatic) return {};
    if (list.count == 0) return "None";
    std::string out;
    for (const RuleEntry& e : list.items()) {
        out += (out.empty() ? "" : ", ") + std::string(rule_tag_name(e.tag));
        if (kind == RuleListKind::Write) out += e.mode == RuleMode::Create ? ":create" : e.mode == RuleMode::Fallback ? ":fallback" : ":existing";
    }
    return out;
}

void check_rule_combinations(const TagRules& rules) {
    for (size_t g = 0; g < kRuleGroups; ++g)
        for (const RuleEntry& e : rules.groups[g].remove.items())
            if (rules.groups[g].write.find(e.tag)) {
                const auto key = [&](RuleListKind kind) { return std::string(find_option(kFirstRuleOption + static_cast<int32_t>(g) * 10 + static_cast<int32_t>(kind))->key); };
                throw Failure(AG4_INVALID_ARGUMENT, std::string(rule_tag_name(e.tag)) + " cannot stand in " + key(RuleListKind::Write) + " and in " + key(RuleListKind::Remove));
            }
}

}  // namespace ag4
