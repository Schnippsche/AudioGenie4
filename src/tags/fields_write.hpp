// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The write map of the general fields (M3): the inverse of the read map in fields.cpp for ID3v2 (v2.3 and v2.4) and ID3v1.

#include "core/enums.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

// The frame IDs a field is written to, for ID3v2 version 3 or 4; empty for Field::None and for another version.  Several IDs mean several frames (none today).
//   v2.3: TIT2 TPE1 TALB TPE2 TCOM TCON TYER (Year and Date; the day and month of a date go to TDAT, its hour and minute to TIME) TRCK TPOS COMM USLT TCOP
//         TSSE TBPM TSRC TCMP POPM (Rating) TXXX (ReplayGain, by its description);  v2.4: the same, TDRC for Year and Date.
std::vector<std::string> id3v2_frame_ids(Field field, uint8_t version);

// The description of the TXXX frame of a field (the ReplayGain fields), empty for every other field.  It is compared without regard to case.
std::string_view id3v2_field_description(Field field);

// The rating byte of a POPM frame: a whole number from 0 to 255 as it reads back.  It is passed on as it is; the scale is the caller's matter.
// Failure(ValueNotRepresentable) for every other text.
uint8_t id3v2_rating(const std::string& value);

// The key of the ID3v1 item of a field (TITLE ARTIST ALBUM YEAR COMMENT TRACK GENRE), or nullopt when ID3v1 has no such field.
std::optional<std::string> id3v1_field(Field field);

// The name of a field as the messages give it ("Title", "TrackTotal", ...).
const char* field_name(Field f);

}  // namespace ag4
