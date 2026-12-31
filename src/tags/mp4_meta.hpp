// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The metadata items of the MP4 family (M2.6c, digest docs/formats/mp4-sources.md sections 6.3 to 6.5, plan Decisions 9, 10 and 12): the iTunes
// `ilst` (4CC items and freeform `----` items) and the QuickTime `mdta` metadata (`keys` + `ilst` items typed by the 1-based key index).  Both
// hold `data` atoms: a type indicator (the indicator byte 0 and the 24-bit well-known type), a locale and the value.
//
// What the readers make of it (the same for both):
// - One Item per `data` atom, in file order; several `data` atoms of one item are several items with the same key (a list of values, as for
//   Vorbis comments).  Item::raw is the whole item box (header, `mean`, `name`, every `data` atom), the same range for each of its values.
//   Item::key: the 4CC as text (the byte 0xA9 as the UTF-8 (c) sign; a 4CC with other unprintable bytes as 0x........), a freeform item
//   "----:<mean>:<name>", an mdta item the key of the `keys` box (namespace `mdta`: the reverse-DNS text; `udta`: the 4CC as text; another
//   namespace: "<namespace>:<value>"; an index without a key, 0 or past the count: "#<index>" and an Opaque item).
// - Item::numbers always begins with {the data type, the locale as stored (country u16 << 16 | language u16)}; the values of a Number item
//   follow (trkn {track, total}, disk {disc, total}, gnre {the value}, integers {the value; a signed value as its 64-bit two's complement},
//   floats {the IEEE bits (32 or 64)}).  Item::texts: Text items {the value as UTF-8}; Number items {the value as text: trkn/disk "n/total",
//   integers in decimal, floats as the shortest text that reads back the same}.  Binary items and pictures keep the value as Item::payload.
// - The types (digest 6.4): 1 and 4 UTF-8, 2 and 5 UTF-16 (big endian, a byte order mark of either order is honoured) -> Text; 0 (no type
//   indicated): the item's own definition: trkn (8 bytes), disk (6 or 8), gnre (2) -> Number, 4CC items that begin with (c) or are in the
//   digest's list of text items (aART desc ldes grup cprt purd purl egid catg keyw tvsh tvnn tven soal soar soaa sonm soco sosn) and every
//   mdta item -> Text (UTF-8), a freeform item -> Text if the value is valid UTF-8 without a NUL byte, else Binary without a diagnostic (Decision 1
//   of 2026-10-15), `covr` and the artwork key -> Picture, every other item -> Binary (Info); 21 (signed,
//   1 to 4 or 8 bytes), 22 (unsigned, 1 to 4), 65-67 and 74 (signed 8, 16, 32, 64 bit), 75-78 (unsigned) -> Number; 23, 24 -> Number (float);
//   13 (JPEG), 14 (PNG), 27 (BMP) -> Picture; 3 (Shift-JIS), the types 28, 70-72 and 79 of the table that are not interpreted, and unknown
//   types -> Binary with a diagnostic (Warning for 3 and unknown types, Info for the others).  A value whose size does not fit its type and an
//   indicator byte that is not 0 are reported (Warning); a size that does not fit gives a Binary item.  The decisions of 2026-10-15 on the texts:
//   NULs at the end of a value are dropped (3); a UTF-8 value that is not valid UTF-8 is decoded as a whole with the TextFallback, with a
//   warning (10; with Utf8Strict U+FFFD for the invalid bytes); a UTF-8 value that begins with a UTF-16 byte order mark (FE FF or FF FE) is read
//   as UTF-16 by the mark, with an Info (11).  Invalid UTF-16 gives U+FFFD and a warning.
// - Pictures: every `data` atom of `covr` and of the key com.apple.quicktime.artwork is a picture of type FrontCover whatever its type indicator
//   (MIME: 13 image/jpeg, 14 image/png, 27 image/bmp; else from the first bytes of the image); a picture of another key with the type 13, 14 or
//   27 has the type Other.  The PictureInfo::data is the value in the file; item_index is the index of the item in the tag; tag_index and the
//   IDs are set by the caller (add_tag).  An empty image is a Binary item with a warning.  The size is not compared with
//   limits.max_picture_size (the limit applies when the data are read); the caller's add_tag enforces limits.max_pictures_per_file.
// - The TagInstance: type Mp4Ilst / Mp4Mdta, position Inside, range = the `ilst` box.  A box of the list that the walk marked as not fitting
//   (a Warning-level Mp4Problem), a `data` atom shorter than its type and locale fields, and a `keys` box that is cut short mark the tag damaged
//   (the walk of the tree reports the problems of the boxes; this reader reports its own).  `free` and `skip` between items are skipped.
//   Failure(LimitExceeded) for more items than limits.max_items_per_tag or a text value above limits.max_tag_size.

#include "core/limits.hpp"
#include "formats/container_tags.hpp"
#include "formats/mp4_box.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstddef>
#include <span>
#include <string>

namespace ag4 {

// `ilst`: the walked `ilst` box (its children are the items).  iTunes metadata: moov/udta/meta/ilst (handler `mdir`).
//
// Memory (concept 7.1): every value, `mean`, `name` and keys box is held on `budget.memory` (read_held) while it is decoded, and every string the
// reader makes is charged before it is allocated (decode_text_charged and the helpers of the reader); tag_memory counts none of them again.
TagRead read_mp4_ilst(const ByteSource& src, const Mp4Box& ilst, TextFallback fallback, const Limits& limits, Budget& budget, Diagnostics& diagnostics);

// `keys`: the walked `keys` box of the same `meta` (nullptr if there is none: every item is then an opaque item with the key "#<index>").
// Entries: key_size u32 (the whole entry), namespace u32, the key.  An entry smaller than 8 bytes or past the box ends the list (damaged);
// fewer entries than the count says are reported, more are ignored.  Failure(LimitExceeded) for a count above limits.max_items_per_tag.
TagRead read_mp4_mdta(const ByteSource& src, const Mp4Box* keys, const Mp4Box& ilst, TextFallback fallback, const Limits& limits, Budget& budget,
                      Diagnostics& diagnostics);

// Whether a `data` atom of type 0 under this 4CC holds UTF-8 text: the (c) items and the text items the digest lists (6.5).
bool mp4_is_text_item(uint32_t type) noexcept;

// The width of the integer an item of this 4CC holds (the QuickTime and iTunes metadata, digest 6.5); 0 for one that is no integer item.
size_t mp4_int_item_width(uint32_t type) noexcept;

// The key of an entry of `keys` as the reader shows it; `entry`: the namespace and the key behind it.
std::string mp4_mdta_key_name(std::span<const std::byte> entry);

// The media type of an image from its first bytes ("" if they are no image format that ag4 knows).
std::string mp4_image_mime(const ByteSource& src, ByteRange image);

}  // namespace ag4
