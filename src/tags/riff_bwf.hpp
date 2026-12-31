// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The chunks of the Broadcast Wave Format and the Windows display chunk (M2.6a), as native items: bext (EBU Tech 3285 v2), cart (AES46-2002)
// and DISP (Microsoft Multimedia Standards Update 3.0).  The codecs take the payload of the chunk and its position in the file; the
// raw range of every item is absolute.  Numbers that the chunk does not reach completely are absent; a text or binary field cut by the end of
// the chunk is read up to that end.  Text fields are ASCII (read as ISO 8859-1), end at the first NUL, and an empty field makes no item (as in
// ID3v1).  Integers are little endian (DISP in a RIFX file is not handled: the dword is read little endian).
// The keys and the texts the codecs make are charged to `budget.memory` before they are allocated (Failure(LimitExceeded)); tag_memory counts none of them again.

#include "core/budget.hpp"
#include "model/tags.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace ag4 {

// Items: Description, Originator, OriginatorReference, OriginationDate, OriginationTime (Text); TimeReference (Number {64-bit value}); Version
// (Number); UMID (Binary, payload = the 64 bytes, only with Version >= 1); LoudnessValue, LoudnessRange, MaxTruePeakLevel,
// MaxMomentaryLoudness, MaxShortTermLoudness (Number; the signed 16-bit value x 100 as static_cast<uint64_t>(int64_t), so -23.00 LUFS is
// 2^64 - 2300; only with Version >= 2); CodingHistory (Text, the rest of the chunk up to the first NUL).  The reserved bytes make no item.
// TagType::RiffBext, TagPosition::Inside, range = the payload.
TagInstance read_bext(std::span<const std::byte> payload, uint64_t offset, Budget& budget);

// Items (Text): Version, Title, Artist, CutID, ClientID, Category, Classification, OutCue, StartDate, StartTime, EndDate, EndTime,
// ProducerAppID, ProducerAppVersion, UserDef, URL, TagText; LevelReference (Number).  Layout (AES46): Version 4, seven 64-byte fields, dates
// and times 10+8+10+8, three 64-byte fields, LevelReference 4, PostTimer 8 x (FOURCC + DWORD) = 64, Reserved 276, URL 1024 (at 1024),
// TagText from 2048.  PostTimer and the reserved bytes make no items.
// TagType::RiffCart, TagPosition::Inside, range = the payload.
TagInstance read_cart(std::span<const std::byte> payload, uint64_t offset, Budget& budget);

// Type 1 (CF_TEXT): one Text item "DISP", the text up to the first NUL (an empty text is still an item).  Any other type: one Opaque item
// "DISP" with payload = the data behind the type dword and numbers = {type}.  Fewer than 4 bytes: an Opaque item without a type (payload =
// the bytes there are).  TagType::RiffDisp, TagPosition::Inside, range = the payload.
TagInstance read_disp(std::span<const std::byte> payload, uint64_t offset, Budget& budget);

}  // namespace ag4
