# Writing the Vorbis comment and the padding in native FLAC files (M4, first slice)

What the writer does and what the roundtrip over real files found. The rules of the format (blocks, Vorbis comment, general fields) are in `flac.md`
(RFC 9639, sections 8.1 to 8.6); the architecture (plan, verifier, executor) is in the concept, chapter 6. The sibling for MPEG audio
files is `id3v2-write.md`.

**Writing per tag and per item** (the Vorbis comment, the runs of PICTURE blocks, `ag4_remove_tag`, `ag4_add_tag`, `ag4_set_tag_field`, the item calls) is in `tag-level-writing.md`, chapter "FLAC (step 4a)". The field path described here (`ag4_set_field`) keeps its rules, and since step 4a its chain is laid out through `lay_out_flac` (`src/write/flac_layout.*`), the function that writing per tag uses too; the split was made so that the files it writes stay as they were (Q1).

**Since step 6a (`set_field` as a client of the base)** the field path of FLAC files has no planner of its own. `ag4_set_field` and `ag4_remove_field` are kept in the handle as a journal of segments; at the save the resolver (`resolve_flac`, `src/write/resolve_fields.*`) turns them into batches of the Vorbis comment, and `plan_flac_tags` writes them. `plan_flac_save` remains as a wrapper over the two. Every rule of this document holds unchanged: a comment that only the general fields change is still built by `build_vorbis_comment` (Date wins, decision 5, only the 24 bits of a block as the limit), and a set of field calls alone keeps the old mode and checks. Field calls and per-tag calls may now be mixed on one FLAC handle; the later call wins. The rules of the mix are in `tag-level-writing.md`, chapter "Step 6 (set_field as client)".

## The rules

The block chain (RFC 9639 8.1): `fLaC`, then blocks `[last flag bit 7 | type bits 0-6][24-bit big-endian length][payload]`; exactly one block, the final
one, has the flag. The planner (`src/write/flac_plan.*`) reads the chain from the block headers in the source, starting behind the 4 bytes of the `fLaC`
layout node, until the flag. The audio frames, STREAMINFO (with its MD5) and every block the writer does not rewrite are never changed; SEEKTABLE offsets
are relative to the first frame, so they stay valid when the chain gets another length.

- **The window** is the part of the chain the planner rewrites: the first VORBIS_COMMENT block (type 4) plus the run of PADDING blocks (type 1) directly
  behind it. Without a comment block it is the run of PADDING blocks directly behind STREAMINFO (possibly empty: an insertion there). `W` is the window's
  total length including the headers.
- **New content** of the window: the comment block (`C` = 4 + body) and optionally one PADDING block (4 + `p`). Only the final emitted block carries the
  last flag, and only if the window ends the chain.
- **In place** (default strategy): `C == W` (no padding block), or `C + 4 <= W` with `p = W - C - 4` and `p <= min(MaxPadding, 0xFFFFFF)`. A shrinking
  comment grows the padding, a growing one eats it, down to a padding body of 0 (a block of 4 bytes) and no further. Everything else is a rebuild with
  `p = PaddingFlac` (default 4096; no padding block if that is 0). `AlwaysRebuild` always lays out like a rebuild; `InPlaceOnly` refuses with
  `AG4_UNSUPPORTED` when the plan is not in-place capable. The decision is made as for MPEG audio files.
- **Insertion behind a STREAMINFO that carries the last flag:** the header byte of STREAMINFO is written again with the flag cleared; the inserted blocks
  carry the flag.
- **The comment block** of the file is rewritten where it stands; a file without one gets it directly behind STREAMINFO. A second comment block, or any
  other block (APPLICATION, SEEKTABLE, CUESHEET, PICTURE), is copied as it is.
- **Limits:** the comment body and every padding body must fit the 24 bits of a block length (16 MiB - 1): `AG4_LIMIT_EXCEEDED`, checked before any byte is
  written.
- **Fields:** unchanged items are copied byte for byte from their `raw` range; the vendor string (the first item, empty key) is copied. An edit replaces
  the first field of its name set where it stands, written under the canonical name, and drops the others of the set; a field that is not present is
  appended. A removal removes the whole set. An edit carries one string, so it gives one field; repeated fields of one name (several `ARTIST`) survive only
  when untouched. The name sets (canonical name first) are exactly the names the read map `vorbis_field` in `src/tags/fields.cpp` reads, so a written
  value reads back:

  | Field | Names |
  |---|---|
  | Title, Artist, Album, Composer, Genre, Lyrics, Copyright, Bpm, Isrc, Compilation | the field's own name (`TITLE`, `ARTIST`, ...) |
  | AlbumArtist | `ALBUMARTIST`, `ALBUM ARTIST` |
  | Year, Date | `DATE`, `YEAR` (one set; when both are edited, Date wins, but a Year set after Date was removed is written) |
  | Track, Disc | `TRACKNUMBER`, `DISCNUMBER` |
  | TrackTotal, DiscTotal | `TRACKTOTAL`, `TOTALTRACKS`; `DISCTOTAL`, `TOTALDISCS` |
  | Comment | `COMMENT`, `DESCRIPTION` (a set changes the one the field reads and leaves the other, since 2026-12-26: [tag-spec-audit.md](tag-spec-audit.md), A2) |
  | Encoder | `ENCODERSETTINGS`, `ENCODEDBY`, `ENCODER` (as Comment) |
  | ReplayGainTrack, ReplayGainAlbum | `REPLAYGAIN_TRACK_GAIN`, `REPLAYGAIN_ALBUM_GAIN` |
  | Rating | `RATING`, the text as it is given: programs use scales of 5, 10 and 100 (O2, 2026-12-27) |

  `Field::None` is `AG4_INVALID_ARGUMENT`, as in `id3v2_write.cpp`.
- **Track/Disc with a total** (the Vorbis counterpart of the pair rule of `id3v2-write.md`): if Track or TrackTotal is edited, both parts are recomputed.
  The old number and total are taken as the read map takes them (first non-empty `TRACKNUMBER`, split at `/`; total = first non-empty `TRACKTOTAL`, else
  `TOTALTRACKS`, else the part behind the slash). An edited Track `5/12` sets both parts; an edited TrackTotal sets the total. The result is
  `TRACKNUMBER=<number>` and `TRACKTOTAL=<total>`, each omitted (and its set dropped) when empty. The same for Disc and DiscTotal. A total with a slash,
  and a Track or Disc with more than one slash, is `AG4_INVALID_ARGUMENT`.
- **A new comment block** (the file has none) gets the vendor `AudioGenie4 <major.minor.patch>`.

## Decisions of the owner

Decided on 2026-10-30, before the work:

1. **Scope of the slice:** the general fields in the Vorbis comment, and the padding. No pictures, no change of the tags around the stream (ID3v2, APE,
   ID3v1 are copied), no Ogg FLAC, no SEEKTABLE regeneration. (The calls per tag change those tags, and since 2026-12-24 they create them too: the chapter
   "The caller decides: A2" of `tag-level-writing.md`.)
2. **The vendor string stays** as it is in an existing Vorbis comment.
3. **An edited field is written under its canonical name and the alias names of the same field are removed** (`YEAR` next to `DATE`, `ALBUM ARTIST`,
   `TOTALTRACKS`, ...). Changed on 2026-12-26: the names of Comment and Encoder are no spellings of one thing and stay ([tag-spec-audit.md](tag-spec-audit.md), A2).
4. **Refusals** with `AG4_UNSUPPORTED`, the file untouched: a file without a reachable frame chain (nothing can be protected, as decision 4 of
   `id3v2-write.md`), and a damaged comment block ("the Vorbis comment is damaged: it is not rewritten"). A chain with a block of the forbidden type 127,
   one that does not end with a flagged block inside the file, and a first block that is not STREAMINFO are refused the same way.

Decided during the work (Task 5, the comparison with the independent Python reference):

5. **Track/Disc with a slash and an explicit TrackTotal/DiscTotal in one edit set:** the explicit total always wins, independent of the order of the
   edits. (`Track "5/12"` alone sets both parts; `Track "5/12"` and `TrackTotal "30"` give `TRACKNUMBER=5`, `TRACKTOTAL=30` in either order.) The reference
   `tools/check/flac_reference.py` and the scenarios `s6_*` of its `--selftest-write` encode this.
