# APE tags (v1 and v2): how AG4 reads them, and what the real files showed

The codec is `src/tags/ape.cpp`; `src/formats/tag_extents.cpp` finds the tag (at the end of the file, in front of Lyrics3 and ID3v1 in any order,
or at the start). The writing is described in `tag-level-writing.md`; a tag at the start can be changed since 2026-12-24.
A tag at the start without a footer, which the specification allows, is read by its header since 2026-12-26 and written with a footer once it changes ([tag-spec-audit.md](tag-spec-audit.md), A5).

## The rules

- **Header and footer** (APE tag specification, wiki.hydrogenaud.io): 32 bytes, `APETAGEX`, version 1000 or 2000, the size (items and footer),
  the item count, flags; v2 may have a header in front of the items. A footer whose item count cannot fit the size (11 bytes per item at least)
  is no tag.
- **Items**: four bytes value size, four bytes flags, a key of 2 to 255 bytes from 0x20 up with a terminator, the value. A key that breaks these
  rules or a value that runs past the items ends the walk and marks the tag damaged; the items read so far stay. The keys `ID3`, `TAG`, `OggS`
  and `MP+` are not allowed and become opaque items. More items than `MaxItemsPerTag` is `LimitExceeded`.
- **Values**: bits 1-2 of the flags: 0 text, 1 binary, 2 locator. Text and locators are lists separated by zero bytes, UTF-8 in v2 and with
  `TextFallback` in v1 (APE v1 declares no encoding); an item of size 0 has one empty value (since 2026-12-24, as in mutagen; before, none), a run of zero bytes at the end gives no empty values, more values than `MaxItemsPerTag`
  make the item opaque. A binary item keeps its value as a range; a binary "Cover Art (...)" item is a picture (description, zero byte, image),
  the picture type from the name in the parentheses (the list of the APE key recommendations).
- **An APE tag at the end comes before an ID3v1 tag** (the owner's decision of 2026-11-06). The `TAG` at EOF-128 is no ID3v1 tag when a valid APE
  footer ends the file (the order of the APE specification: ID3v1 behind
  the APE tag), or when it is the `TAG` of an `APETAGEX` at EOF-131 that is a valid APE header or footer (mutagen 1.48.1, `find_id3v1`).
  Valid means the checks of the footer above: version, count, size, and the header or footer the flags name. The survey of the library (38,778
  files): no file has both a valid APE footer at the end and a `TAG` at EOF-128, and none has `APETAGEX` at EOF-131. The details are in `id3v1-lyrics3.md`.
- **Fields** (concept 9): the keys are compared case-insensitively (`Title`, `Artist`, `Album`, `Album Artist`, `Composer`, `Genre`, `Year`,
  `Track`, `Disc`, `Comment`, `Lyrics`, `Copyright`, `ISRC`, `BPM`, `Compilation`, `Rating`, `REPLAYGAIN_*`); `Rating` is read and written as the text it is, since the
  key recommendations give it no scale (O1, 2026-12-27); APE comes after ID3v2 and before ID3v1.

## Findings

1. **The comparison with mutagen 1.48.1 over 22,666 files** (`mutagen.apev2.APEv2`): 342 APE v2 tags at the end
   of a file, their 2,020 text items all equal (key and values). No APE v1 tag and no APE tag at the start is in the library; both are covered by
   the tests ported from AG3.
2. **The survey of 2026-11-06** (38,794 files, 29,840 MPEG audio files), for the writer: 1,613 MPEG audio files have an APE tag, all APE v2, none damaged, none at the start. Every one has header and footer (header flags `0xA0000000`, footer flags `0x80000000`, no read-only bit, no undefined bit, the reserved bytes zero, item count and size agree with the items). The 10,606 items are all text (type 0), none read only, none of size 0. The items are not sorted by size in any of the tags. The order at the end: APE then ID3v1 in 1,538 files, APE then Lyrics3 v2 then ID3v1 in 40, APE last in 35, always without a gap, and no APE tag next to Lyrics3 v1. 27 distinct keys: MP3Gain's `REPLAYGAIN_TRACK_GAIN`, `REPLAYGAIN_TRACK_PEAK` and `MP3GAIN_MINMAX` (1,576 tags each), `REPLAYGAIN_ALBUM_GAIN`, `REPLAYGAIN_ALBUM_PEAK` and `MP3GAIN_ALBUM_MINMAX` (1,453), `MP3GAIN_UNDO` (1,289), then `Album` 37, `Year` 36, `Artist` and `Title` 35, `Genre` 35, `Track` 33, and a few single ones. No tag holds keys that differ only in case or a key twice. The library's APE tags are written by MP3Gain almost all, so each has the form a new tag gets.
3. **Found by the tests and fixed**: a text value of many zero bytes became one empty value per byte; the number of values is limited by
   `MaxItemsPerTag` (`docs/formats/id3v2.md`, finding 3).

## Writing

Writing of APE v1 and v2 tags in MPEG audio, Monkey's Audio and WavPack files, per tag and per item (and by `ag4_set_field` in the latter two), is described in `docs/formats/tag-level-writing.md` (chapter "APE"): the rules, the decisions A1 to A9 and P1 to P6, and the known limits. The codec is `src/tags/ape_write.*`, the independent definition `tools/check/ape_tag_reference.py`. A valid APE footer ending the file is no ID3v1 tag (`docs/formats/id3v1-lyrics3.md`).

## Known difference: the names of the cover keys

No official APEv2 text names the keys `Cover Art (...)`: the Hydrogenaudio specification and the saved "APE key" page (2026-11-06) list none, and Hydrogenaudio says there is no authority; only `Cover Art (Front)` and `Cover Art (Back)` are common (Mp3tag forum, https://community.mp3tag.de/t/54604). The independent list is `APE_PICTURE_TYPES` of the Rust crate lofty 0.16.1. It agrees with the table of `src/tags/ape.cpp` on 19 of the 21 names and differs on the types 1 and 2: lofty has `Cover Art (Png Icon)` and `Cover Art (Icon)`, `ape.cpp` has `Cover Art (Icon)` and `Cover Art (Other Icon)`. The owner kept the names of `ape.cpp` for reader and writer (2026-11-13); the types 1 and 2 are rare. `tools/check/ape_tag_reference.py` (`COVER_NAMES`, `LOFTY_DIFFERENCES`) follows `ape.cpp`, and tests the types 1 and 2 against its own table only. A file written by lofty with `Cover Art (Icon)` is read as type 1 here (lofty: type 2).

## Not covered yet

The image format and dimensions of a cover (M2.4).
