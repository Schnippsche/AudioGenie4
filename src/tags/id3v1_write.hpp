// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The ID3v1 serializer of M3 (the layout of id3.org / the v1.1 extension: "TAG", title 30, artist 30, album 30, year 4, comment 30 or 28 + $00 + track,
// genre 1 byte; the 192 names of tags/genres).  It writes the new bytes of an ID3v1 tag that already exists, in step with the edits of the ID3v2 tag
// (concept: the secondary tag follows the primary one); it never creates a tag.  The planner (write/mpeg_plan, Task 4) places the 128 bytes and leaves
// the 227 bytes of an enhanced tag "TAG+" in front of them as they are.

#include "core/enums.hpp"
#include "model/tags.hpp"
#include "session/edit_set.hpp"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

struct Id3v1Built {
    std::array<std::byte, 128> bytes{};
    std::vector<std::string> warnings;           // values cut, fields emptied, genres that are no ID3v1 genre; each names the field
    std::vector<std::string> stale_continuation; // "TITLE", "ARTIST", "ALBUM": the new value fills all 30 bytes while the enhanced tag "TAG+" still holds a
                                                 // continuation for it (the reader would append it to the new text); the planner zeroes those 60 bytes
};

// The 128 bytes of the tag after the edits.  `old_bytes` are the 128 bytes of the old tag, or the 355 bytes of an enhanced tag followed by it (what
// read_id3v1 takes; the 227 bytes of "TAG+" are only looked at, never changed); anything else gives a blank tag ("TAG", NULs, genre 255).  Only the
// slots that an edit touches are written, every other byte is exactly as it was (padding with blanks, a genre above 191, bytes that are no valid text
// in the fallback: all stay).  `old_tag` is the model's ID3v1 TagInstance (kept for the planner's interface; the bytes are the source).
//
// The edits (ID3v1 has no more fields than these, the others are ignored without a warning):
//   - Title, Artist, Album: the value (padded with NULs); Comment: 30 bytes, or 28 in the v1.1 layout (byte 125 = 0, byte 126 = the track).
//   - An edit that sets a track makes the layout v1.1: the comment is shortened to 28 bytes (a warning only when text bytes are lost); removing the
//     track (or a value that is no track) returns to the 30 byte comment; an edit of the comment alone keeps the layout of the old tag.
//   - Year and Date: the first four bytes when the value starts with four digits, else the value cut to four bytes with a warning.
//   - Track: "n" or "n/total": n in 1..255 is the track byte; another value (0, above 255, no number) makes the track byte 0 with a warning.
//   - Genre: a name of the list (compared without regard to case), else 255 with a warning.  "17" and "(17)" are no names: 255 with a warning.
//   - A removal empties the field (NULs, genre 255, track 0).  Of two edits of one slot (Year and Date) the later one counts.
// A text is cut to the size of its field at a character boundary of the target encoding (one byte per character in Windows-1252 and ISO 8859-1, UTF-8
// for TextFallback::Utf8Strict) with a warning; a character the encoding cannot hold anywhere in the value (or a NUL, or invalid UTF-8) empties that
// field only, with a warning that names the field and the character, whatever its position (also beyond the cut).  The function never throws for a value.
Id3v1Built build_id3v1(const TagInstance& old_tag, std::span<const std::byte> old_bytes, const EditSet& edits, TextFallback fallback);

// Rule 2 of the design 2026-11-04: throws unless build_id3v1 would hold exactly this value: Failure(ValueNotRepresentable) for a character the encoding lacks, a NUL or invalid UTF-8,
// a track that is not a plain number from 1 to 255, a genre that is no name of the list; Failure(ValueTooLarge) for a text above its slot (30 bytes, Comment 28 or 30: the save checks the layout) or a year not of four
// bytes.  An empty value is fine.
void id3v1_check_exact(Field field, const std::string& value, TextFallback fallback);

}  // namespace ag4
