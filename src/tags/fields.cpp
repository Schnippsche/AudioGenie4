// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/fields.hpp"

#include "config/tag_rules.hpp"
#include "model/model.hpp"
#include "tags/genres.hpp"
#include "tags/mapped_fields.hpp"
#include "tags/r128_gain.hpp"
#include "text/nocase.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <initializer_list>
#include <optional>
#include <utility>

namespace ag4 {
namespace {

bool all_digits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::vector<std::string> non_empty(const std::vector<std::string>& v) {
    std::vector<std::string> out;
    for (const std::string& s : v)
        if (!s.empty()) out.push_back(s);
    return out;
}

// The values of the first item whose key is one of `keys` (exact for ID3v2, ID3v1 and Lyrics3; case-insensitive for APE) and that has values.
std::vector<std::string> first_of(const TagInstance& tag, std::span<const std::string_view> keys, bool ignore_case) {
    for (std::string_view key : keys) {
        for (const Item& item : tag.items) {
            const bool match = ignore_case ? equal_nocase(item.key, key) : item.key == key;
            if (match) {
                std::vector<std::string> v = non_empty(item.texts);
                if (!v.empty()) return v;
            }
        }
    }
    return {};
}

std::vector<std::string> first_of(const TagInstance& tag, std::initializer_list<std::string_view> keys, bool ignore_case) {
    return first_of(tag, std::span<const std::string_view>(keys.begin(), keys.size()), ignore_case);
}

// "3/12": the part in front of the slash (Track, Disc) or behind it (TrackTotal, DiscTotal).
std::vector<std::string> part_of(const std::vector<std::string>& values, bool total) {
    if (values.empty()) return {};
    const std::string& v = values.front();
    const size_t slash = v.find('/');
    std::string part = total ? (slash == std::string::npos ? std::string() : v.substr(slash + 1)) : v.substr(0, slash);
    if (part.empty()) return {};
    return {part};
}

std::vector<std::string> year_of(const std::vector<std::string>& values) {
    if (values.empty() || values.front().size() < 4) return values;
    return {values.front().substr(0, 4)};
}

// COMM or USLT: the first one without a description in any language; for USLT else the first one (its description is a content descriptor
// such as "Lyrics"), for COMM never one with a description (that is a value of an application: iTunNORM, MusicMatch_Tempo; owner, 2026-10-10).
std::vector<std::string> comment_like(const TagInstance& tag, std::initializer_list<std::string_view> keys, bool described_ones_count) {
    const Item* first = nullptr;
    for (std::string_view key : keys) {
        for (const Item& item : tag.items) {
            if (item.key != key || non_empty(item.texts).empty()) continue;
            if (item.description.empty()) return non_empty(item.texts);
            if (!first) first = &item;
        }
    }
    return first && described_ones_count ? non_empty(first->texts) : std::vector<std::string>{};
}

std::vector<std::string> txxx(const TagInstance& tag, std::initializer_list<std::string_view> keys, std::string_view description) {
    for (std::string_view key : keys)
        for (const Item& item : tag.items)
            if (item.key == key && equal_nocase(item.description, description)) return non_empty(item.texts);
    return {};
}

std::vector<std::string> genres_of(const std::vector<std::string>& values) {
    std::vector<std::string> out;
    for (const std::string& v : values)
        for (std::string& g : resolve_genre(v)) out.push_back(std::move(g));
    return out;
}

bool is_id3v2(TagType t) {
    return t == TagType::Id3v2_2 || t == TagType::Id3v2_3 || t == TagType::Id3v2_4 || t == TagType::Id3v2InContainer;
}

int priority(TagType t) {
    if (is_id3v2(t)) return 0;
    if (t == TagType::RiffInfo || t == TagType::AiffText) return 1;
    if (t == TagType::Ape1 || t == TagType::Ape2) return 2;
    if (t == TagType::Id3v1) return 3;
    if (t == TagType::Lyrics3v1 || t == TagType::Lyrics3v2) return 4;
    if (t == TagType::VorbisComment) return 5;   // first in a FLAC file (see field_values), absent from the other containers
    return 6;
}

// Every non-empty value of every item whose key is the first of `keys` that has one (case-insensitive), in file order: a Vorbis comment
// repeats a name for several values ("Field names are not required to be unique", Xiph).
std::vector<std::string> all_of(const TagInstance& tag, std::initializer_list<std::string_view> keys) {
    for (std::string_view key : keys) {
        std::vector<std::string> out;
        for (const Item& item : tag.items)
            if (equal_nocase(item.key, key))
                for (const std::string& v : item.texts)
                    if (!v.empty()) out.push_back(v);
        if (!out.empty()) return out;
    }
    return {};
}

// The Vorbis comment (names of the Xiph specification and of Picard's tag map, case-insensitive; the vendor item has an empty key and is never a
// field; Decision 2 of the M2.6b plan).  The total of a track or disc is its own field, else the part behind the slash of the number.  Three
// names outside Picard's map are used only when Picard's name is missing (deviation 7, owner 2026-10-11): YEAR after DATE, "ALBUM ARTIST"
// after ALBUMARTIST, ENCODER after ENCODERSETTINGS and ENCODEDBY.
std::vector<std::string> vorbis_field(const TagInstance& t, Field f) {
    const auto one = [&](std::initializer_list<std::string_view> keys) { return first_of(t, keys, true); };
    const auto total = [&](std::initializer_list<std::string_view> keys, std::string_view number) {
        std::vector<std::string> v = one(keys);
        return v.empty() ? part_of(one({number}), true) : v;
    };
    // an Opus stream has names of its own for the gain, with another reference (r128_gain.hpp); a value that is no such number is passed over
    const auto gain = [&](std::string_view r128, std::string_view replaygain) {
        if (t.opus)
            for (const std::string& v : one({r128}))
                if (std::optional<std::string> g = replaygain_of_r128(v)) return std::vector<std::string>{*std::move(g)};
        return one({replaygain});
    };
    // the text fields give every value (a repeated name is a list); the numbers and the date give the first
    const auto all = [&](std::initializer_list<std::string_view> keys) { return all_of(t, keys); };
    switch (f) {
        case Field::Title: return all({"TITLE"});
        case Field::Artist: return all({"ARTIST"});
        case Field::Album: return all({"ALBUM"});
        case Field::AlbumArtist: return all({"ALBUMARTIST", "ALBUM ARTIST"});
        case Field::Composer: return all({"COMPOSER"});
        case Field::Genre: return all({"GENRE"});
        case Field::Year: return year_of(one({"DATE", "YEAR"}));
        case Field::Date: return one({"DATE", "YEAR"});
        case Field::Track: return part_of(one({"TRACKNUMBER"}), false);
        case Field::TrackTotal: return total({"TRACKTOTAL", "TOTALTRACKS"}, "TRACKNUMBER");
        case Field::Disc: return part_of(one({"DISCNUMBER"}), false);
        case Field::DiscTotal: return total({"DISCTOTAL", "TOTALDISCS"}, "DISCNUMBER");
        case Field::Comment: return all({"COMMENT", "DESCRIPTION"});
        case Field::Lyrics: return all({"LYRICS"});
        case Field::Copyright: return all({"COPYRIGHT"});
        case Field::Encoder: return all({"ENCODERSETTINGS", "ENCODEDBY", "ENCODER"});
        case Field::Bpm: return one({"BPM"});
        case Field::Isrc: return one({"ISRC"});
        case Field::Compilation: return one({"COMPILATION"});
        case Field::ReplayGainTrack: return gain("R128_TRACK_GAIN", "REPLAYGAIN_TRACK_GAIN");
        case Field::ReplayGainAlbum: return gain("R128_ALBUM_GAIN", "REPLAYGAIN_ALBUM_GAIN");
        case Field::Rating: return one({"RATING"});   // the text as it stands: programs use scales of 5, 10 and 100
        case Field::None: break;
    }
    return {};
}

// INFO (the meanings of the specification; keys are exact FOURCCs): Track and TrackTotal from IPRT, else ITRK, which programs write
// although RIFF has no subchunk for it (docs/formats/tag-spec-audit.md, B1); no Isrc (ISRC means "source").
std::vector<std::string> riff_info_field(const TagInstance& t, Field f) {
    switch (f) {
        case Field::Title: return first_of(t, {"INAM"}, false);
        case Field::Artist: return first_of(t, {"IART"}, false);
        case Field::Album: return first_of(t, {"IPRD"}, false);
        case Field::Year: return year_of(first_of(t, {"ICRD"}, false));
        case Field::Date: return first_of(t, {"ICRD"}, false);
        case Field::Genre: return first_of(t, {"IGNR"}, false);
        case Field::Comment: return first_of(t, {"ICMT"}, false);
        case Field::Copyright: return first_of(t, {"ICOP"}, false);
        case Field::Encoder: return first_of(t, {"ISFT"}, false);
        case Field::Track: return part_of(first_of(t, {"IPRT", "ITRK"}, false), false);   // not in RIFF 1.0; FFmpeg and TagLib write IPRT, other taggers ITRK
        case Field::TrackTotal: return part_of(first_of(t, {"IPRT", "ITRK"}, false), true);
        default: return {};
    }
}

// AIFF text chunks: the Comment is the first COMT comment, else the first ANNO; across the runs of a file see aiff_comment_values.
std::vector<std::string> aiff_text_field(const TagInstance& t, Field f) {
    switch (f) {
        case Field::Title: return first_of(t, {"NAME"}, false);
        case Field::Artist: return first_of(t, {"AUTH"}, false);
        case Field::Copyright: return first_of(t, {"(c) "}, false);
        case Field::Comment: return first_of(t, {"COMT", "ANNO"}, false);
        default: return {};
    }
}

// Four digits "aabb" with both numbers in their range, or nothing.
std::optional<std::pair<std::string, std::string>> two_numbers(const std::vector<std::string>& v, unsigned least, unsigned a_most, unsigned b_most) {
    if (v.empty() || v.front().size() != 4 || !all_digits(v.front())) return std::nullopt;
    const std::string a = v.front().substr(0, 2), b = v.front().substr(2);
    const auto in = [&](const std::string& s, unsigned most) { return std::stoul(s) >= least && std::stoul(s) <= most; };
    if (!in(a, a_most) || !in(b, b_most)) return std::nullopt;
    return std::pair(a, b);
}

// The date of ID3v2.2 and 2.3 (ID3v2.3.0 4.2.1): TYER, and TDAT (DDMM) and TIME (HHMM) where they are what the specification says; the form of TDRC.
std::vector<std::string> date_v23(const TagInstance& t) {
    std::vector<std::string> year = first_of(t, {"TYER", "TYE"}, false);
    if (year.empty() || year.front().size() != 4 || !all_digits(year.front())) return year;
    const auto day = two_numbers(first_of(t, {"TDAT", "TDA"}, false), 1, 31, 12);
    if (!day) return year;
    std::string date = year.front() + "-" + day->second + "-" + day->first;
    if (const auto time = two_numbers(first_of(t, {"TIME", "TIM"}, false), 0, 23, 59)) date += "T" + time->first + ":" + time->second;
    return {date};
}

std::vector<std::string> id3v2_field(const TagInstance& t, Field f) {
    // the IDs of v2.3/v2.4 and of v2.2
    switch (f) {
        case Field::Title: return first_of(t, {"TIT2", "TT2"}, false);
        case Field::Artist: return first_of(t, {"TPE1", "TP1"}, false);
        case Field::Album: return first_of(t, {"TALB", "TAL"}, false);
        case Field::AlbumArtist: return first_of(t, {"TPE2", "TP2"}, false);
        case Field::Composer: return first_of(t, {"TCOM", "TCM"}, false);
        case Field::Genre: return genres_of(first_of(t, {"TCON", "TCO"}, false));
        case Field::Year: {
            std::vector<std::string> y = first_of(t, {"TYER", "TYE"}, false);
            return y.empty() ? year_of(first_of(t, {"TDRC"}, false)) : y;
        }
        case Field::Date: {
            std::vector<std::string> d = first_of(t, {"TDRC"}, false);
            return d.empty() ? date_v23(t) : d;
        }
        case Field::Track: return part_of(first_of(t, {"TRCK", "TRK"}, false), false);
        case Field::TrackTotal: return part_of(first_of(t, {"TRCK", "TRK"}, false), true);
        case Field::Disc: return part_of(first_of(t, {"TPOS", "TPA"}, false), false);
        case Field::DiscTotal: return part_of(first_of(t, {"TPOS", "TPA"}, false), true);
        case Field::Comment: return comment_like(t, {"COMM", "COM"}, false);
        case Field::Lyrics: return comment_like(t, {"USLT", "ULT"}, true);
        case Field::Copyright: return first_of(t, {"TCOP", "TCR"}, false);
        case Field::Encoder: return first_of(t, {"TSSE", "TSS", "TENC", "TEN"}, false);
        case Field::Bpm: return first_of(t, {"TBPM", "TBP"}, false);
        case Field::Isrc: return first_of(t, {"TSRC", "TRC"}, false);
        case Field::Compilation: return first_of(t, {"TCMP", "TCP"}, false);
        case Field::Rating: return first_of(t, {"POPM", "POP"}, false);
        case Field::ReplayGainTrack: return txxx(t, {"TXXX", "TXX"}, "REPLAYGAIN_TRACK_GAIN");
        case Field::ReplayGainAlbum: return txxx(t, {"TXXX", "TXX"}, "REPLAYGAIN_ALBUM_GAIN");
        case Field::None: break;
    }
    return {};
}

std::vector<std::string> ape_field(const TagInstance& t, Field f) {
    const std::vector<std::string> v = first_of(t, ape_field_keys(f), true);
    switch (f) {
        case Field::Year: return year_of(v);
        case Field::Track:
        case Field::Disc: return part_of(v, false);
        case Field::TrackTotal:
        case Field::DiscTotal: return part_of(v, true);
        default: return v;
    }
}

std::vector<std::string> id3v1_field(const TagInstance& t, Field f) {
    switch (f) {
        case Field::Title: return first_of(t, {"TITLE"}, false);
        case Field::Artist: return first_of(t, {"ARTIST"}, false);
        case Field::Album: return first_of(t, {"ALBUM"}, false);
        case Field::Year:
        case Field::Date: return first_of(t, {"YEAR"}, false);
        case Field::Comment: return first_of(t, {"COMMENT"}, false);
        case Field::Track: return first_of(t, {"TRACK"}, false);
        case Field::Genre: return first_of(t, {"GENRE"}, false);
        default: return {};
    }
}

std::vector<std::string> lyrics3_field(const TagInstance& t, Field f) {
    switch (f) {
        case Field::Title: return first_of(t, {"ETT"}, false);
        case Field::Artist: return first_of(t, {"EAR"}, false);
        case Field::Album: return first_of(t, {"EAL"}, false);
        case Field::Lyrics: return first_of(t, {"LYR"}, false);
        default: return {};
    }
}

// ---- MP4 (M2.6c, Decision 11; concept chapter 9)

// Every non-empty value of every item whose key is exactly the first of `keys` that has one, in file order: several `data` atoms of an iTunes item
// and several strings of a QuickTime text item are several items with the same key (a list, as for Vorbis).
std::vector<std::string> all_exact(const TagInstance& tag, std::initializer_list<std::string_view> keys) {
    for (std::string_view key : keys) {
        std::vector<std::string> out;
        for (const Item& item : tag.items)
            if (item.key == key)
                for (const std::string& v : item.texts)
                    if (!v.empty()) out.push_back(v);
        if (!out.empty()) return out;
    }
    return {};
}

// trkn and disk: Item::numbers = {data type, locale, number, total}; 0 is "not given".
std::vector<std::string> pair_part(const TagInstance& tag, std::string_view key, bool total) {
    for (const Item& item : tag.items) {
        if (item.key != key || item.kind != ItemKind::Number || item.numbers.size() < 4) continue;
        const uint64_t v = item.numbers[total ? 3 : 2];
        return v == 0 ? std::vector<std::string>{} : std::vector<std::string>{std::to_string(v)};
    }
    return {};
}

// gnre: the ID3v1 genre index + 1 (Item::numbers = {data type, locale, value}); a value outside the list gives no genre.
std::vector<std::string> ilst_genre(const TagInstance& tag) {
    for (const Item& item : tag.items) {
        if (item.key != "gnre" || item.kind != ItemKind::Number || item.numbers.size() < 3) continue;
        const uint64_t v = item.numbers[2];
        if (v == 0 || v > 256) return {};
        const std::string_view name = genre_name(static_cast<unsigned>(v - 1));
        return name.empty() ? std::vector<std::string>{} : std::vector<std::string>{std::string(name)};
    }
    return {};
}

// The (c) of the item names: the byte 0xA9 in the file, U+00A9 (C2 A9) in the key.
#define AG4_C "\xC2\xA9"

// iTunes `ilst` (keys: the 4CC as text, freeform "----:<mean>:<name>").
std::vector<std::string> ilst_field(const TagInstance& t, Field f) {
    const auto all = [&](std::initializer_list<std::string_view> keys) { return all_exact(t, keys); };
    switch (f) {
        case Field::Title: return all({AG4_C "nam"});
        case Field::Artist: return all({AG4_C "ART"});
        case Field::Album: return all({AG4_C "alb"});
        case Field::AlbumArtist: return all({"aART"});
        case Field::Composer: return all({AG4_C "wrt", AG4_C "com"});
        case Field::Genre: {
            std::vector<std::string> g = all({AG4_C "gen"});
            return g.empty() ? ilst_genre(t) : g;
        }
        case Field::Year: return year_of(first_of(t, {AG4_C "day"}, false));
        case Field::Date: return first_of(t, {AG4_C "day"}, false);
        case Field::Track: return pair_part(t, "trkn", false);
        case Field::TrackTotal: return pair_part(t, "trkn", true);
        case Field::Disc: return pair_part(t, "disk", false);
        case Field::DiscTotal: return pair_part(t, "disk", true);
        case Field::Comment: return all({AG4_C "cmt"});
        case Field::Lyrics: return all({AG4_C "lyr"});
        case Field::Copyright: return all({"cprt"});
        case Field::Encoder: return all({AG4_C "too", AG4_C "enc"});
        case Field::Bpm: return first_of(t, {"tmpo"}, false);
        case Field::Isrc: return first_of(t, {"----:com.apple.iTunes:ISRC"}, true);   // the names of freeform items in any case
        case Field::Compilation: return first_of(t, {"cpil"}, false);
        case Field::ReplayGainTrack: return first_of(t, {"----:com.apple.iTunes:replaygain_track_gain"}, true);
        case Field::ReplayGainAlbum: return first_of(t, {"----:com.apple.iTunes:replaygain_album_gain"}, true);
        case Field::Rating:   // `rtng` is the content advisory, not a rating
        case Field::None: break;
    }
    return {};
}

// QuickTime `mdta` metadata: the keys of QTFF "QuickTime metadata keys", then the bare names FFmpeg writes with -movflags use_metadata_tags
// (owner, 2026-12-25).
std::vector<std::string> mdta_field(const TagInstance& t, Field f) {
    const auto all = [&](std::initializer_list<std::string_view> keys) { return all_exact(t, keys); };
    switch (f) {
        case Field::Title: return all({"com.apple.quicktime.title", "title"});
        case Field::Artist: return all({"com.apple.quicktime.artist", "artist"});
        case Field::Album: return all({"com.apple.quicktime.album", "album"});
        case Field::AlbumArtist: return all({"com.apple.quicktime.album.artist", "album_artist"});
        case Field::Composer: return all({"com.apple.quicktime.composer", "composer"});
        case Field::Genre: return all({"com.apple.quicktime.genre", "genre"});
        case Field::Year: return year_of(first_of(t, {"com.apple.quicktime.creationdate", "com.apple.quicktime.year", "date"}, false));
        case Field::Date: return first_of(t, {"com.apple.quicktime.creationdate", "com.apple.quicktime.year", "date"}, false);
        case Field::Track: return part_of(first_of(t, {"track"}, false), false);
        case Field::TrackTotal: return part_of(first_of(t, {"track"}, false), true);
        case Field::Disc: return part_of(first_of(t, {"disc"}, false), false);
        case Field::DiscTotal: return part_of(first_of(t, {"disc"}, false), true);
        case Field::Comment: return all({"com.apple.quicktime.comment", "comment"});
        case Field::Copyright: return all({"com.apple.quicktime.copyright", "copyright"});
        case Field::Encoder: return all({"com.apple.quicktime.software", "encoder"});
        default: return {};
    }
}

// QuickTime user data text items (QTFF "User data atoms"); (c)alb and (c)gen are not in QTFF, FFmpeg writes them into every .mov (owner, 2026-12-25).
std::vector<std::string> udta_field(const TagInstance& t, Field f) {
    const auto all = [&](std::initializer_list<std::string_view> keys) { return all_exact(t, keys); };
    switch (f) {
        case Field::Title: return all({AG4_C "nam"});
        case Field::Artist: return all({AG4_C "ART", AG4_C "prf"});
        case Field::Album: return all({AG4_C "alb"});
        case Field::Genre: return all({AG4_C "gen"});
        case Field::Composer: return all({AG4_C "com"});
        case Field::Year: return year_of(first_of(t, {AG4_C "day"}, false));
        case Field::Date: return first_of(t, {AG4_C "day"}, false);
        case Field::Comment: return all({AG4_C "cmt", AG4_C "inf"});
        case Field::Copyright: return all({AG4_C "cpy"});
        case Field::Encoder: return all({AG4_C "swr"});
        case Field::Isrc: return first_of(t, {AG4_C "isr"}, false);
        default: return {};
    }
}

#undef AG4_C

// 3GPP asset boxes (TS 26.244 8.2): albm holds the title (and the track number as a second value), yrrc the year.
std::vector<std::string> asset_field(const TagInstance& t, Field f) {
    const auto all = [&](std::initializer_list<std::string_view> keys) { return all_exact(t, keys); };
    switch (f) {
        case Field::Title: return all({"titl"});
        case Field::Artist: return all({"perf"});
        case Field::Album: {
            for (const Item& item : t.items)
                if (item.key == "albm" && !item.texts.empty() && !item.texts.front().empty()) return {item.texts.front()};
            return {};
        }
        case Field::Track:
            for (const Item& item : t.items)
                if (item.key == "albm" && item.texts.size() > 1) return {item.texts[1]};
            return {};
        case Field::Genre: return all({"gnre"});
        case Field::Year:
        case Field::Date: return first_of(t, {"yrrc"}, false);
        case Field::Comment: return all({"dscp"});
        case Field::Copyright: return all({"cprt"});
        default: return {};
    }
}

bool is_mp4_tag(TagType t) { return t == TagType::Mp4Ilst || t == TagType::Mp4Mdta || t == TagType::Mp4Udta || t == TagType::Asset3gpp; }

std::vector<std::string> mp4_field(const TagInstance& tag, Field field) {
    switch (tag.type) {
        case TagType::Mp4Ilst: return ilst_field(tag, field);
        case TagType::Mp4Mdta: return mdta_field(tag, field);
        case TagType::Mp4Udta: return udta_field(tag, field);
        case TagType::Asset3gpp: return asset_field(tag, field);
        default: return {};
    }
}

// ASF (M2.6d, Decision 2): the attributes of the four objects by their names (case-sensitive, the specification says so).  Only attributes of the whole
// file (stream 0) are fields.  A number (WM/SharedUserRating, a DWORD WM/Year) is given as decimal text.
bool is_asf_tag(TagType t) {
    return t == TagType::AsfContent || t == TagType::AsfExtended || t == TagType::AsfMetadata || t == TagType::AsfMetadataLibrary;
}

std::vector<std::string> asf_values(const TagInstance& t, std::string_view key) {
    std::vector<std::string> out;
    for (const Item& item : t.items) {
        if (item.stream != 0 || !asf_is_name(item.key, key)) continue;
        if (item.kind == ItemKind::Text) {
            for (const std::string& v : item.texts)
                if (!v.empty()) out.push_back(v);
        } else if (item.kind == ItemKind::Number && !item.numbers.empty()) {
            out.push_back(std::to_string(item.numbers.front()));
        }
    }
    return out;
}

// The values of the first of `keys` that has any.
std::vector<std::string> asf_first(const TagInstance& t, std::initializer_list<std::string_view> keys) {
    for (std::string_view key : keys) {
        std::vector<std::string> v = asf_values(t, key);
        if (!v.empty()) return v;
    }
    return {};
}

std::vector<std::string> asf_field(const TagInstance& t, Field f) {
    const auto first_value = [&](std::initializer_list<std::string_view> keys) {
        std::vector<std::string> v = asf_first(t, keys);
        if (v.size() > 1) v.resize(1);
        return v;
    };
    switch (f) {
        case Field::Title: return asf_first(t, {"Title"});
        case Field::Artist: return asf_first(t, {"Author"});
        case Field::Album: return asf_first(t, {"WM/AlbumTitle"});
        case Field::AlbumArtist: return asf_first(t, {"WM/AlbumArtist"});
        case Field::Composer: return asf_first(t, {"WM/Composer"});
        case Field::Genre: {
            std::vector<std::string> g = asf_first(t, {"WM/Genre"});
            return g.empty() ? genres_of(asf_first(t, {"WM/GenreID"})) : g;
        }
        case Field::Year: return year_of(first_value({"WM/Year"}));
        case Field::Date: return first_value({"WM/Year"});
        case Field::Track: {
            std::vector<std::string> number = part_of(first_value({"WM/TrackNumber"}), false);
            if (!number.empty()) return number;
            // WM/Track counts from 0 in the files that have only it (the Windows Media Player); the field counts from 1
            std::vector<std::string> zero_based = first_value({"WM/Track"});
            if (zero_based.empty() || !all_digits(zero_based.front()) || zero_based.front().size() > 9) return zero_based;
            return {std::to_string(std::stoul(zero_based.front()) + 1)};
        }
        case Field::TrackTotal: return part_of(first_value({"WM/TrackNumber"}), true);
        case Field::Disc: return part_of(first_value({"WM/PartOfSet"}), false);
        case Field::DiscTotal: return part_of(first_value({"WM/PartOfSet"}), true);
        case Field::Comment: return asf_first(t, {"Description"});
        case Field::Lyrics: return asf_first(t, {"WM/Lyrics"});
        case Field::Copyright: return asf_first(t, {"Copyright"});
        case Field::Encoder: return asf_first(t, {"WM/EncodingSettings", "WM/ToolName"});
        case Field::Bpm: return first_value({"WM/BeatsPerMinute"});
        case Field::Isrc: return first_value({"WM/ISRC"});
        case Field::Rating: return first_value({"WM/SharedUserRating"});
        case Field::Compilation: return first_value({"WM/IsCompilation"});
        case Field::ReplayGainTrack: return first_value({"REPLAYGAIN_TRACK_GAIN"});
        case Field::ReplayGainAlbum: return first_value({"REPLAYGAIN_ALBUM_GAIN"});
        case Field::None: break;
    }
    return {};
}

}  // namespace

bool asf_is_name(std::string_view name, std::string_view field_name) {
    return name == field_name || (field_name.starts_with("REPLAYGAIN_") && equal_nocase(name, field_name));
}

std::span<const std::string_view> ape_field_keys(Field f) {
    static constexpr std::string_view kTitle[] = {"Title"}, kArtist[] = {"Artist"}, kAlbum[] = {"Album"}, kAlbumArtist[] = {"Album Artist", "AlbumArtist"},
        kComposer[] = {"Composer"}, kGenre[] = {"Genre"}, kYear[] = {"Year"}, kTrack[] = {"Track"}, kDisc[] = {"Disc"}, kComment[] = {"Comment"},
        kLyrics[] = {"Lyrics"}, kCopyright[] = {"Copyright"}, kEncoder[] = {"Tool Name", "Encoder"}, kBpm[] = {"BPM"}, kIsrc[] = {"ISRC"},
        kCompilation[] = {"Compilation"}, kRating[] = {"Rating"}, kGainTrack[] = {"REPLAYGAIN_TRACK_GAIN"}, kGainAlbum[] = {"REPLAYGAIN_ALBUM_GAIN"};
    switch (f) {
        case Field::Title: return kTitle;
        case Field::Artist: return kArtist;
        case Field::Album: return kAlbum;
        case Field::AlbumArtist: return kAlbumArtist;
        case Field::Composer: return kComposer;
        case Field::Genre: return kGenre;
        case Field::Year:
        case Field::Date: return kYear;
        case Field::Track:
        case Field::TrackTotal: return kTrack;
        case Field::Disc:
        case Field::DiscTotal: return kDisc;
        case Field::Comment: return kComment;
        case Field::Lyrics: return kLyrics;
        case Field::Copyright: return kCopyright;
        case Field::Encoder: return kEncoder;
        case Field::Bpm: return kBpm;
        case Field::Isrc: return kIsrc;
        case Field::Compilation: return kCompilation;
        case Field::Rating: return kRating;
        case Field::ReplayGainTrack: return kGainTrack;
        case Field::ReplayGainAlbum: return kGainAlbum;
        case Field::None: break;
    }
    return {};
}

std::vector<std::string> resolve_genre(std::string_view tcon) {
    if (tcon.empty()) return {};
    if (all_digits(tcon)) {   // v2.4: a number
        if (tcon == "255") return {};   // "no genre" in ID3v1 (owner, 2026-10-10)
        const std::string_view name = tcon.size() <= 3 ? genre_name(static_cast<unsigned>(std::stoul(std::string(tcon)))) : std::string_view{};
        return {name.empty() ? std::string(tcon) : std::string(name)};
    }
    if (tcon == "RX") return {"Remix"};   // ID3v2.4.0 frames, 4.2.3: the two keywords stand there without parentheses, as the numbers do
    if (tcon == "CR") return {"Cover"};
    if (tcon.size() >= 2 && tcon[0] == '(' && tcon[1] == '(') return {std::string(tcon.substr(1))};   // an escaped parenthesis
    std::vector<std::string> refs;
    size_t p = 0;
    while (p < tcon.size() && tcon[p] == '(') {
        const size_t close = tcon.find(')', p);
        if (close == std::string_view::npos) break;
        const std::string_view inner = tcon.substr(p + 1, close - p - 1);
        if (inner == "RX") refs.emplace_back("Remix");
        else if (inner == "CR") refs.emplace_back("Cover");
        else if (inner == "255") {}   // "no genre" in ID3v1: a reference without a name
        else if (all_digits(inner) && inner.size() <= 3 && !genre_name(static_cast<unsigned>(std::stoul(std::string(inner)))).empty())
            refs.emplace_back(genre_name(static_cast<unsigned>(std::stoul(std::string(inner)))));
        else break;   // not a reference: the whole value is text
        p = close + 1;
    }
    if (p == 0) return {std::string(tcon)};
    if (p < tcon.size()) return {std::string(tcon.substr(p))};   // "(4)Eurodisco": the text refines the reference
    return refs;
}

std::string year_of_date(const std::string& date) { return year_of({date}).front(); }

std::vector<std::string> field_values(const TagInstance& tag, Field field) {
    if (is_mp4_tag(tag.type)) return mp4_field(tag, field);
    if (is_asf_tag(tag.type)) return asf_field(tag, field);
    if (tag.type == TagType::MusepackGain)
        return field == Field::ReplayGainTrack ? first_of(tag, {"REPLAYGAIN_TRACK_GAIN"}, true) : field == Field::ReplayGainAlbum ? first_of(tag, {"REPLAYGAIN_ALBUM_GAIN"}, true) : std::vector<std::string>{};
    switch (priority(tag.type)) {
        case 0: return id3v2_field(tag, field);
        case 1: return tag.type == TagType::RiffInfo ? riff_info_field(tag, field) : aiff_text_field(tag, field);
        case 2: return ape_field(tag, field);
        case 3: return id3v1_field(tag, field);
        case 4: return lyrics3_field(tag, field);
        case 5: return vorbis_field(tag, field);
        default: return {};
    }
}

std::vector<std::string> field_values(const TagInstance& tag, Field field, const FieldView& view) {
    const std::optional<MapKind> kind = map_kind_of(tag.type);
    if (!kind) return is_named(field) ? std::vector<std::string>{} : field_values(tag, field);
    const std::optional<std::vector<MapEntry>> entries = view.entries(*kind, field);
    if (!entries) return field_values(tag, field);
    for (const MapEntry& e : *entries) {
        std::vector<std::string> v = e.builtin ? field_values(tag, field) : entry_values(tag, e);
        if (!v.empty()) return v;
    }
    return {};
}

namespace {

using TagFilter = std::function<bool(const TagInstance&)>;

// What a field reads and the tag it reads from.
struct Found {
    const TagInstance* tag = nullptr;
    std::vector<std::string> values;
};

bool accepted(const TagFilter& among, const TagInstance& tag) { return !among || among(tag); }

Found find_aiff_comment(const FileModel& model, const TagFilter& among) {
    for (const std::string_view key : {std::string_view("COMT"), std::string_view("ANNO")})
        for (const TagInstance& tag : model.tags) {
            if (tag.type != TagType::AiffText || !accepted(among, tag)) continue;
            std::vector<std::string> v = first_of(tag, {key}, false);
            if (!v.empty()) return {&tag, std::move(v)};
        }
    return {};
}

Found find_field(const FileModel& model, Field field, const TagFilter& among, const RuleList* read, const FieldView& view) {
    const bool aiff_comment = field == Field::Comment && !view.entries(MapKind::AiffText, field);   // a map names the entry: then per tag, as every other field
    const auto first_in = [&](auto&& matches) -> Found {
        for (const TagInstance& tag : model.tags) {
            if (!matches(tag.type) || !accepted(among, tag)) continue;
            std::vector<std::string> v = field_values(tag, field, view);
            if (!v.empty()) return {&tag, std::move(v)};
        }
        return {};
    };
    if (read && !read->automatic) {   // the caller's list: the tags it names, in its order
        for (const RuleEntry& e : read->items()) {
            if (e.tag == RuleTag::AiffText && aiff_comment) {
                Found f = find_aiff_comment(model, among);
                if (f.tag) return f;
            }
            for (const TagInstance& tag : model.tags) {
                if (rule_tag_of(tag, model.format.container) != e.tag || !accepted(among, tag)) continue;
                std::vector<std::string> v = field_values(tag, field, view);
                if (!v.empty()) return {&tag, std::move(v)};
            }
        }
        return {};
    }
    // MP4 (M2.6c, Decision 11): iTunes ilst -> mdta metadata -> QuickTime user data -> 3GPP asset boxes -> ID32 (and the other tag types after them)
    if (model.format.container == Container::Mp4) {
        for (const TagType type : {TagType::Mp4Ilst, TagType::Mp4Mdta, TagType::Mp4Udta, TagType::Asset3gpp}) {
            Found f = first_in([type](TagType t) { return t == type; });
            if (f.tag) return f;
        }
        for (int level = 0; level < 6; ++level) {
            Found f = first_in([level](TagType t) { return !is_mp4_tag(t) && priority(t) == level; });
            if (f.tag) return f;
        }
        return {};
    }
    // ASF (M2.6d, Decision 2): Content Description -> Extended Content Description -> Metadata -> Metadata Library, then the other tag types by their priority
    if (model.format.container == Container::Asf) {
        for (const TagType type : {TagType::AsfContent, TagType::AsfExtended, TagType::AsfMetadata, TagType::AsfMetadataLibrary}) {
            Found f = first_in([type](TagType t) { return t == type; });
            if (f.tag) return f;
        }
        for (int level = 0; level < 6; ++level) {
            Found f = first_in([level](TagType t) { return !is_asf_tag(t) && priority(t) == level; });
            if (f.tag) return f;
        }
        return {};
    }
    // the priority depends on the container: in a FLAC file the Vorbis comment is the specification's tag and comes first (M2.6b, Decision 1); in a
    // Monkey's Audio file the APE tag, which the project asks to use for all metadata, then ID3v2, ID3v1, Lyrics3 (M2.6e: proposed, to be confirmed by
    // the owner; concept 9); in a WavPack file the same (M2.6f, Decision 4); in an Ogg file the order of FLAC (M2.6g, Decision 6); in a raw AAC file
    // (ADTS, ADIF) the order of WavPack (M2.6h, the plan's "Rules proposed from the sources"); in a TTA file too (step 11, G8), and in a
    // Musepack file, whose stream has a gain of its own behind them all (step 12, G9 and O2)
    static constexpr int kDefault[6] = {0, 1, 2, 3, 4, 5};
    static constexpr int kFlac[6] = {5, 0, 1, 2, 3, 4};
    static constexpr int kMonkeysAudio[6] = {2, 0, 3, 4, 1, 5};
    const Container c = model.format.container;
    const int* order = c == Container::Flac || c == Container::Ogg ? kFlac
                       : c == Container::MonkeysAudio || c == Container::WavPack || c == Container::Tta || c == Container::Musepack || c == Container::AacAdts || c == Container::AacAdif ? kMonkeysAudio
                                                                                                                                       : kDefault;
    for (int step = 0; step < 6; ++step) {
        const int level = order[step];
        if (aiff_comment && level == priority(TagType::AiffText)) {   // COMT wins across the runs (C1), not instance by instance
            Found f = find_aiff_comment(model, among);
            if (f.tag) return f;
        }
        Found f = first_in([level](TagType t) { return priority(t) == level; });
        if (f.tag) return f;
    }
    return first_in([](TagType t) { return t == TagType::MusepackGain; });
}

}  // namespace

std::vector<std::string> aiff_comment_values(const FileModel& model) { return find_aiff_comment(model, {}).values; }

std::vector<std::string> field_values(const FileModel& model, Field field, const RuleList* read, const FieldView& view) { return find_field(model, field, {}, read, view).values; }

const TagInstance* field_source(const FileModel& model, Field field, const TagFilter& among, const RuleList* read, const FieldView& view) { return find_field(model, field, among, read, view).tag; }

}  // namespace ag4
