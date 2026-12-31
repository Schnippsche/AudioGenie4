// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The user data of the MP4 family (M2.6c, digest sections 6.1, 6.6, 6.7, plan Decisions 9, 10 and 12): the QuickTime text items (c)xxx, the 3GPP
// asset boxes, and the ID3v2 tag of an `ID32` box.  All three read the children of `udta` (or of the ISO `meta` of handler `ID32`); a child they
// do not know is ignored.
//
// Languages (digest 3.4, 6.1): a code of 0x400 and above is a packed ISO 639-2/T code ("eng"); below it a Macintosh language code of QTFF's table
// (QuickTime user data only).  Item::language holds the ISO code, "mac:<n>" for a Macintosh code, "mac:unspecified" for 0x7FFF and "" where the
// item has none or the code is not valid (reported); Item::numbers begins with the language as stored (the 16 bits).
//
// Memory (concept 7.1): the payload of each box is held on `budget.memory` (read_held) while it is read, every string of the items is charged
// before it is allocated, and tag_memory counts none of them again.
// Failure(LimitExceeded) for more items than limits.max_items_per_tag.  A box the walk marked as not fitting (a Warning-level Mp4Problem) marks
// the tag damaged; the walk of the tree reports the problems of the boxes, these readers report their own.

#include "core/limits.hpp"
#include "formats/container_tags.hpp"
#include "formats/mp4_box.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <span>
#include <string>

namespace ag4 {

// The children of `udta` that form tags of their own: the QuickTime text items ((c)xxx) and the 3GPP asset boxes.  One run of adjacent boxes of a kind is one tag.
enum class Mp4UserKind : uint8_t { Other, QtText, Asset };
Mp4UserKind mp4_user_kind(uint32_t type) noexcept;

// The Macintosh languages whose text the Mac OS Roman table decodes (QTFF "Language code values", digest 3.4): those that the Script Manager
// writes in the Roman script itself.  The Roman variants (Icelandic, Turkish, Croatian, Romanian, Slovenian, Faroese, Central European
// languages) differ from Mac OS Roman in a few bytes and are not decoded; neither are the other scripts.
bool mp4_mac_roman_language(uint16_t code) noexcept;

// QuickTime user data: the children of `udta` whose type begins with the byte 0xA9.  Each is a list of records {u16 size (the length of the text alone),
// u16 language, the text}; every record is one Text item (key = the type as text, e.g. "(c)nam" with the UTF-8 (c) sign; texts = {the text};
// language and numbers = {the language}); the records follow one another.  The text of an ISO language is UTF-8, or UTF-16 if it begins
// with the byte order mark 0xFEFF (0xFFFE is honoured too); the text of a Macintosh language (0 to 0x3FF) or 0x7FFF is Mac OS Roman if the language
// is written in the Roman script of the Macintosh (Encoding::MacRoman) and otherwise a Binary item (payload = the text bytes) with a warning: the
// other Mac scripts are not decoded.  A language code that is neither (>= 0x400 with the pad bit set, or a letter outside a-z) is reported and the
// text read as UTF-8.  A record whose size is below 4 or runs past the item ends the item (the tag is damaged); fewer than 4 bytes behind the last
// record are reported (Info).  TagType::Mp4Udta, Inside, range = the `udta` box.
TagRead read_qt_udta(const ByteSource& src, const Mp4Box& udta, const Limits& limits, Budget& budget, Diagnostics& diagnostics);
// The same for a run of the children of `udta` (no copy of the box); the range of the tag is that of `udta`, the caller narrows it.
TagRead read_qt_udta(const ByteSource& src, const Mp4Box& udta, std::span<const Mp4Box> children, const Limits& limits, Budget& budget,
                     Diagnostics& diagnostics);

// The 3GPP asset boxes (TS 26.244 8.2): titl dscp cprt perf auth gnre coll rtng clsf kywd loci albm yrrc urat thmb.  One item per box (key =
// the box type), all full boxes of version 0 (another version: an Opaque item and a warning).  Strings are NUL terminated UTF-8, or UTF-16 if
// they begin with the byte order mark 0xFEFF (0xFFFE honoured); a string without its terminator runs to the end of the box (warning).
//  - titl dscp cprt perf auth gnre coll: language, string -> Text {string}, numbers {language}.
//  - rtng: entity (4CC), criteria (4CC), language, string -> Text {info}, numbers {language, entity, criteria}.
//  - clsf: entity, table u16, language, string -> Text {info}, numbers {language, entity, table}.
//  - kywd: language, count u8, count x {size u8, string within these bytes} -> Text {every keyword}, numbers {language}.
//  - loci: language, name, role u8, longitude, latitude, altitude (s32 16.16), body, notes -> Text {name, astronomical body, notes}, numbers
//    {language, role, longitude, latitude, altitude} (the s32 values as 64-bit two's complement).
//  - albm: language, title, the track number u8 if bytes remain -> Text {title[, track in decimal]}, numbers {language[, track]}.
//  - yrrc: the year u16 -> Number, numbers {year}, texts {year in decimal}.  urat: 3 pad bytes, the rating u8 -> Number {rating} likewise.
//  - thmb: format u32, the image to the end -> a Picture item (type Other, MIME image/jpeg for the format 'jpeg', else from the bytes) and its
//    PictureInfo (item_index set; tag_index and the IDs by the caller).
// A box too short for its fixed fields, a keyword or string that does not fit: that item is kept as far as it was read where that is a value
// (text strings), else as an Opaque item; the tag is damaged and a warning says so.  TagType::Asset3gpp, Inside, range = the `udta` box.
TagRead read_3gpp_assets(const ByteSource& src, const Mp4Box& udta, const Limits& limits, Budget& budget, Diagnostics& diagnostics);
// The same for a run of the children of `udta` (no copy of the box).
TagRead read_3gpp_assets(const ByteSource& src, const Mp4Box& udta, std::span<const Mp4Box> children, const Limits& limits, Budget& budget,
                         Diagnostics& diagnostics);

struct Id32Read {
    TagRead read;               // the ID3v2 tag as TagType::Id3v2InContainer (version_major/minor from the tag), Inside, range = the tag
    std::string language;       // the packed ISO code of the box ("" if it is not valid)
    uint16_t language_raw = 0;
};

// `ID32` (full box, version 0; language u16; a complete ID3v2 tag to the end of the box, no footer): the tag is read by read_id3v2.  A box
// shorter than 6 bytes of payload, of another version, or whose tag does not begin with "ID3" or whose declared size runs past the box gives an
// empty damaged tag (range = the bytes behind the language) and a warning; as for the tags of a file, a tag whose size does not fit is not used.
Id32Read read_id32(const ByteSource& src, const Mp4Box& id32, TextFallback fallback, const Limits& limits, Budget& budget,
                   Diagnostics& diagnostics);

}  // namespace ag4
