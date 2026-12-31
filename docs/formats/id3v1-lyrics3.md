# ID3v1 (with the enhanced tag) and Lyrics3: how AG4 reads them, and what the real files showed

The codecs are `src/tags/id3v1.cpp` (with the genre list `src/tags/genres.cpp`) and `src/tags/lyrics3.cpp`; `src/formats/tag_extents.cpp` finds
the tags at the end of the file. ID3v1 is written; a Lyrics3 tag is read and can be removed, its writing is left
out (owner, 2026-12-27).

## The rules

- **ID3v1**: 128 bytes `TAG`, title, artist and album of 30 bytes, year of 4, comment of 30 (v1.1: byte 28 zero and byte 29 not zero is the
  track number), genre of 1 (255 is none; 0-191 the names of the Winamp list, checked against mutagen's list; another number gives a GENRE
  item without a name, its byte kept as its range). Texts with `TextFallback`, trailing zero bytes and blanks removed (leading blanks are kept:
  they are in the bytes).
- **The enhanced tag `TAG+`**: 227 bytes in front of the ID3v1 tag: title, artist and album of 60 bytes that continue full v1 fields, speed, a
  genre text, start and end time.
- **Lyrics3 v1**: `LYRICSBEGIN`, the lyrics (up to 5,100 bytes), `LYRICSEND`, in front of the ID3v1 tag.
- **Lyrics3 v2**: `LYRICSBEGIN`, fields of a three-letter ID, five digits of length and the value, then six digits of size and `LYRICS200`. The
  size counts `LYRICSBEGIN` and the fields (`docs/formats/mpeg-audio.md`, finding 2). The fields `IND`, `LYR`, `INF`, `AUT`, `EAL`, `EAR`, `ETT`
  (the last three override album, artist and title of ID3v1), `IMG` (links to images: text, never opened); unknown fields are kept as opaque
  items; a field that runs past the tag ends it as damaged.
- **Fields** (concept 9): ID3v1 comes after ID3v2 and APE, Lyrics3 last.
- **A `TAG` inside an APE tag is no ID3v1 tag** (the owner's decision of 2026-11-06). The `TAG` at EOF-128 is not taken for an ID3v1 tag when
  - a valid APE footer ends the file: the APE specification puts the ID3v1 tag behind the APE tag, so no ID3v1 tag follows that footer; or
  - the `TAG` is the one of an `APETAGEX` at EOF-131 that is a valid APE header or footer. This is mutagen's rule (mutagen 1.48.1,
    `mutagen/id3/_id3v1.py`, `find_id3v1`: "if TAG is part of APETAGEX assume this is an APEv2 tag"), here limited to a valid header or footer.
    mutagen is the independent reference for this second part only. In the first case mutagen has no rule: `find_id3v1` takes the first `TAG`
    in the last 131 bytes, reads nothing when that `TAG` is the one of the first `APETAGEX` in those bytes, and otherwise parses from it a tag
    of 124 to 128 bytes (`ParseID3v1`). So it reads an ID3v1 tag from a `TAG` at EOF-128 inside a footer-only tag whose items hold that `TAG`,
    when no other `TAG` stands in front of it in the last 131 bytes; a first `TAG` at EOF-131 to EOF-129 that is not the one of an `APETAGEX`
    makes it read none (the bytes from it are more than 128).

  "Valid" means the checks of the APE branch: version 1000 or 2000, the count fits, the size fits, and the header or footer that the flags
  name is there. Without the rule, a save could write a file whose APE tag, and a Lyrics3 tag behind it, would not read back: for example a new APE
  tag of 131 bytes with a header, a value holding `TAG` at that place, or an ID3v1 tag removed behind such an APE tag. The survey of
  2026-11-06 counted, over the 38,778 files of at least 160 bytes in the library: a `TAG` at EOF-128 in 27,052, a valid APE footer ending
  the file in 40 (35 `.mp3`, 5 `.wv`), both together in 0, and an `APETAGEX` at EOF-131 in 0. The rule therefore changes how no file of the library is read.
  The MPEG planners also check the end of the file they plan (`check_tags_at_end`): the tags at the end must read back as written, otherwise
  the save is `ValueNotRepresentable` and nothing is written. An example is a Lyrics3 tag whose text holds `TAG` at EOF-128 once the ID3v1 tag behind it goes.

## Findings

1. **The comparison of ID3v1 with mutagen 1.48.1 over 22,666 files** (`mutagen.id3._id3v1.find_id3v1`): 20,959
   tags; titles 20,888, artists 20,944, albums 14,254, years 14,117, comments 2,966, track numbers 14,506 and genres 12,303 equal. The other
   classes, looked at in the bytes:

   | Count | Class | What it is |
   |---|---|---|
   | 583 | not a year, mutagen reads it as a timestamp or drops it | years like "-" or "3/25"; AG4 keeps the text |
   | 112 | mutagen strips white space | fields that begin with a blank (61 titles, 33 albums, 17 comments, 1 artist) or end with a tab; AG4 keeps them |
   | 17 | mutagen writes four digits | the year "79" is "0079" in mutagen |
   | 12 | longer in AG4 (TAG+) | the album continues in the enhanced tag |
   | 7 | equal with Windows-1252 | bytes 0x80-0x9F (decision 2) |
2. **Lyrics3**: 396 Lyrics3 v2 tags and no v1 tag in the library. mutagen does not read Lyrics3, so there is no independent reference for their
   contents; the tests built from the specification (ported from AG3) cover them, and the corpus found the rule for the size (finding 2 of
   `mpeg-audio.md`).

## Not written

Every call that would write a Lyrics3 tag, or name one in a `Write` list, is refused with "Lyrics3 tags are read and can be removed, not written: use the field Lyrics of an ID3v2 or APE tag"
(owner, 2026-12-27; `AG4_UNSUPPORTED`, `AG4_INVALID_ARGUMENT` for the list). `ag4_remove_tag` removes the tag. A save that changes another tag copies it byte for byte.
