# Writing the general fields in WAV files (M4, second slice: RIFF, RIFX, RF64, BW64)

What the writer does and what the survey and the roundtrip over real files found. The rules of the format (chunks, INFO, `id3 `, RF64) are in `wav.md`
(RIFF 1.0, EBU Tech 3285 and 3306, ITU-R BS.2088-2); the architecture (plan, verifier, executor) is in the concept, chapter 6. The siblings are `flac-write.md` and `id3v2-write.md`.

**Since step 6c (`set_field` as a client of the base)** the field path of WAV files has no planner of its own. `ag4_set_field` and `ag4_remove_field` are kept in the handle as a journal of segments; at the save the resolver (`resolve_wav`, `src/write/resolve_fields.*`) decides the primary, `SecondaryTags`, E1, F1 and P1 as before and turns the general fields into batches of the tags, and `plan_wav_tags` writes them. `plan_wav_save` remains as a wrapper over the two. Every rule of this document holds unchanged: a tag that only the general fields change is still built by the field path's codecs (`build_taken_id3v2`, `build_riff_info`, `build_id3v2_frames`) and laid out by its rules (identical INFO bytes copied, P2, `wav_drop_window` for a policy removal, M-b, the window order INFO then `id3 `), with the messages in the same order, and a set of general fields alone has no check B. Field calls and per-tag calls may now be mixed on one WAV handle; the later call wins. The rules of the mix and the choices made in 6c are in `tag-level-writing.md`, chapter "Step 6 (set_field as client)".

Writing per tag and per item in WAV files (the INFO list, the `id3 ` chunk, the removal of `bext`, `cart` and `DISP`, the tags around the form; step 4b) is in the chapter "WAV (step 4b)" of `tag-level-writing.md`. The layout of the form (the chunks, the windows, the form-size patches) now lives in `src/write/wav_layout.*`; this field path (`src/write/wav_plan.*`) lays the form out through it, with the same bytes as before the split.

## The sources

The writer is built from the specifications first (spec chapter 1; fetched and read on 2026-10-31): *Multimedia Programming Interface and Data
Specifications 1.0* (RIFF 1.0: chunks, pad byte, INFO, CSET, JUNK), EBU Tech 3285 v2 (BWF: other chunks are passed on), EBU Tech 3306 (RF64: `ds64`, the
-1 rule, the `JUNK` placeholder), ITU-R BS.2088-2 (BW64). The `id3 ` chunk is in no specification (`wav.md`, deviation 2). mutagen and FFmpeg's muxer were
looked at for practice only, never as a rule. The checks of the bytes use `tools/check/riff_reference.py` (written from those documents), ffprobe and
mutagen.

## The rules

The form is `RIFF`/`RIFX`/`RF64`/`BW64`, a 32-bit size (big endian only for RIFX), `WAVE`, then chunks `[ID 4][size 4][payload][pad byte if the size is
odd]`. The planner (`src/write/wav_plan.*`) reads the chunk headers itself from the source at the offsets of the layout nodes (as the FLAC planner reads the
block chain). The audio (`data`, `LIST/wavl`) and every chunk the writer does not own (`fmt `, `fact`, `bext`, `cart`, `CSET`, `_PMX`, `iXML`, `axml`, ...)
are never changed; a second INFO list or a second `id3 ` chunk is copied with the info "a second INFO list is not changed" / "a second id3 chunk is not
changed".

- **Refusals** (`AG4_UNSUPPORTED`, before anything is planned, the file untouched): a form child `unreadable chunks`; a chunk whose declared size (with
  the `ds64` value for 0xFFFFFFFF) runs past the end of the form (clamped for reading, refused for writing: concept L3); a form whose declared size runs past
  the file; a damaged INFO list or ID3v2 tag that would be rewritten (the ID3v2 filler repair of `id3v2-write.md` applies); an `id3 ` chunk without a
  readable tag in it; a front ID3v2 tag that the reader cannot read (K1e); a node in front of the form that is no tag at all. As built, any readable tag node in front of the form is accepted: the ID3v2 tag is the primary, every other tag (APE, Lyrics3, a second ID3v2 tag) is copied with an info "the X tag was not changed".
- **Which tag takes the edits (primary, 4.1 of the spec).** The reader's priority decides, so that a written value is the value read back: the ID3v2 tag in
  front of the form (K1), else the `id3 ` chunk, else the INFO list, else a new INFO list (O1). A front tag or an `id3 ` chunk, if present, is the primary and
  takes every edit. With none of them, INFO (existing or new) is the primary when every edit that sets a value is a field INFO can hold with an encoding that
  can hold the value; otherwise a new `id3 ` chunk (`Id3v2Version`) is created as the primary (O3, O5), and it also takes INFO's unedited general fields
  (P1), so that it is a complete primary whatever `SecondaryTags` says. Removals of fields INFO lacks in a file without an ID3v2 tag: nothing to remove (an
  info). An edit set of removals only on a file without tags: a plan of copies. `Rating`, `ReplayGainTrack` and `ReplayGainAlbum` have no
  INFO subchunk and go into the ID3v2 tag (since 2026-12-27, `id3v2-write.md`), `Field::None` is `AG4_INVALID_ARGUMENT`.
- **The secondary tags follow `SecondaryTags`.** The INFO list next to an ID3v2 primary, and the `id3 ` chunk next to a front primary (K1a, K1c): with
  `SyncExisting` rewritten with the edits it can hold (a value its encoding cannot hold leaves the subchunk as it is, with a warning that names the field),
  with `Leave` copied, with `Remove` a `Removed` step with the reason `SecondaryTagPolicy::Remove` (a JUNK chunk behind it stays). Under `Remove` the primary first takes, for every unedited field it does not hold, the value the reader shows now when the tag it is read from goes with this save (E1, which widens R2, and the F1 of the AIFF slice; a field read from a tag that stays, an APE or Lyrics3 tag, a second INFO list or `id3 ` chunk, is left alone; which tag is the reader's own precedence, not the order of the file; Year is not added apart from Date, the number and its total move as two fields the writer joins, unless an edit of the number holds a slash, which sets the total too (I3); `Rating` and `ReplayGain` do not move): INFO stays the primary when it can hold what it takes, else a new `id3 ` chunk holds it all. The tags behind the form
  (K1d) as in an MPEG file, in every WAV file: the ID3v1 tag is synchronised with `SyncExisting` when an edit touches its fields, copied with `Leave`,
  dropped with `Remove`; a Lyrics3 or APE tag behind the form is copied with the MPEG writer's info "the X tag was not changed" (and the MPEG warning when the
  ID3v1 tag behind it is dropped). The tags around the form are outside the form: its sizes do not count them. A new front tag is never created (K1e). The calls per tag create APE and ID3v1 tags
  behind the form (A2, `tag-level-writing.md`).
  A file without tags under `SyncExisting` that gets a new `id3 ` chunk also gets a new INFO list for the fields INFO can hold (INFO first, then the `id3 `
  chunk); under `Leave` and `Remove` it gets no INFO list.
- **The INFO list** (`src/tags/riff_info_write.*`, `build_riff_info`): the items in file order; an unchanged subchunk is the bytes of its `raw` plus a pad
  byte when `raw.length` is odd (known IDs and unknown ones); an edit replaces the first subchunk of its ID where it stands and drops the others of that ID; a
  field that is not present is appended; a removal drops every subchunk of its ID. A value is the encoded text and one NUL (a ZSTR), an odd subchunk gets a
  pad byte. An edit carries one string, so there is no list value to join. The map (inverse of the read map `riff_info_field` in `fields.cpp`):

  | Field | Subchunk |
  |---|---|
  | Title | `INAM` |
  | Artist | `IART` |
  | Album | `IPRD` |
  | Year, Date | `ICRD` (one subchunk) |
  | Genre | `IGNR` |
  | Comment | `ICMT` |
  | Copyright | `ICOP` |
  | Encoder | `ISFT` |

  Year and Date share `ICRD`: Date wins when both are edited, but a Year set after Date was removed is written (2026-12-29); a Year alone replaces the first four characters of an `ICRD` that begins with four ASCII
  digits, else it is the whole `ICRD`. Track is `IPRT`, or the `ITRK` that is there (since 2026-12-26, [tag-spec-audit.md](tag-spec-audit.md), B1). Every other field (Disc, Composer, AlbumArtist, Lyrics, Bpm, Isrc, Compilation, ...) INFO cannot hold.
- **The encoding (O5).** The encoding of the file's first `CSET` as the reader takes it (code page 0 and 28591 ISO 8859-1, 1252 Windows-1252, 65001
  UTF-8), ISO 8859-1 without `CSET` (RIFF 1.0), and UTF-8 for a text ISO 8859-1 cannot hold (since 2026-12-26, B2 there). The `CSET` chunk is never created or changed (the writer reads its code page only and copies the chunk). A
  value the encoding cannot hold, or any value when the `CSET` names a code page the reader has no encoding for, never becomes a replacement character: with
  INFO as the primary a new `id3 ` chunk takes the value (O3); with INFO as a secondary the field stays as it is, with a warning. Line breaks in `ICMT` are
  written as they are (O4).
- **The `id3 ` chunk** (`build_id3v2_frames` with the tag instance to rewrite, `finish_id3v2_tag`): the tag keeps its version (v2.2 is normalised as for
  MPEG); a new tag has `Id3v2Version`; a new chunk is called `id3 `, an existing one keeps its ID (`id3 ` or `ID3 `). The ID3v2 tag inside keeps its own byte
  order in RIFX files.
- **The window** of a rewritten chunk is the chunk node plus the run of `JUNK` and `PAD ` chunks directly behind it, except the RF64 placeholder (a `JUNK`
  that is the first chunk of a `RIFF`/`RIFX` form with a payload of exactly 28 bytes, EBU Tech 3306 3.5; it is never room and never moved) and except
  anything behind the form. `W` is the window's total length. At most one INFO window and one `id3 ` window are rewritten, so the steps stay in file order.
- **In place** (`Auto`, `InPlaceOnly`; the file keeps its length, nothing outside the windows changes, so no size is patched):
  - INFO: the new list `L` (with its pad byte) and, if `W > L`, one `JUNK` chunk for the rest `W - L`: the rest must be at least 8 bytes, its payload
    `W - L - 8` at most `MaxPadding`. A rest of 1 to 7 bytes cannot be a chunk, so the save is a rebuild.
  - `id3 `: the new chunk fills `W` exactly: the payload `P = W - 8` is the tag's total size (`finish_id3v2_tag(built, P)`), requiring
    `id3v2_min_size(built) <= P` and `P - id3v2_min_size(built) <= MaxPadding`. When `W` equals the old chunk and its declared size is `P`, the chunk header
    is copied and only the tag is emitted.
  - **An odd window or an odd rest is a rebuild.** A chunk and its pad byte are always even, so a window can be odd only when the last chunk of the form
    has no pad byte (a damaged file), and an odd rest can only come from that. The earlier wording of the rule ("an odd JUNK rest is declared one less with a
    pad byte") was wrong: the size cannot shrink by one, the stray byte would misalign the next header. The writer makes the plan not in-place capable
    instead.
- **Rebuild:** INFO: the new list and, when `PaddingRiff > 0` (default 4096, 0 to `MaxPadding`, option 416 `AG4_OPT_PADDING_RIFF`), one `JUNK` chunk with a
  payload of `PaddingRiff` bytes (O6), superseding the window. `id3 `: a chunk whose tag is `10 + frames + PaddingId3v2` bytes plus a pad byte when the size
  is odd. A window that fits in place keeps its layout also in a rebuild: an `id3 ` window that fits keeps its padding (= the rest), not `PaddingId3v2`; only
  windows that must grow change their size. `AlwaysRebuild` lays out every window as a rebuild. A new chunk goes directly in front of the wave data (the first
  `data` chunk, or the first `LIST` of type `wavl`; O7); both new: INFO with its JUNK first, then `id3 `. A new chunk never goes in front of the RF64
  placeholder or `ds64` (they are the first chunk of the form, a new chunk goes in front of the wave data). Identical INFO bytes are copied, not emitted.
- **The sizes (4.5, O9, O10).** The new form size is the new length of the form minus 8 (the form ends behind its last chunk; the tags around it are
  outside). It is written as a `PatchField` (offset in the new file, width, byte order, value, and the range whose length it is): RIFF and RIFX at offset 4
  (RIFX big endian); RF64 and BW64 the `ds64` riffSize (offset 8 of its payload), and the 32-bit field too when it was not 0xFFFFFFFF in the original. (R1: in
  BW64 as in RF64; BW64 normally has 0xFFFFFFFF there). `dataSize`, the sample count and the table of `ds64` stay (no chunk the table names changes size). The header (12 bytes)
  and the first 16 bytes of `ds64` are emitted as `ContainerMeta` and patched. Above 0xFFFFFFFF in a 4-byte field of RIFF or RIFX: `AG4_LIMIT_EXCEEDED` from the
  verifier (rule 4, before a byte is written); an RF64 32-bit field then gets 0xFFFFFFFF instead of a patch. No conversion RIFF to RF64 in this slice.
- **Verifier rule 3** (`check_patches` in `verify_plan.cpp`): a patch lies inside one Emit of `RangeKind` `ContainerMeta`, touches no audio, does not overlap
  another, the value fits the width, and the value equals the length of its range recomputed from the steps, not taken from the planner. A plan with patches is
  not in-place capable (`WritePlan::in_place_capable()`); the executor applies the patches over the bytes of the steps after the verification. The ID3v2
  recognition of an Emit (verifier rule 5 and the executor's header-last order) looks at a whole header (version byte, synchsafe size), so the chunk header
  `ID3 ` is not taken for an ID3v2 tag (`is_id3v2_tag_bytes`).
- **Strategy:** as for MPEG and FLAC: `InPlace` exactly when the strategy is not `AlwaysRebuild` and the plan is in-place capable; `InPlaceOnly` refuses a
  plan that would not be with `AG4_UNSUPPORTED` and the reason. This also holds when only the regions outside the form force the rebuild (the ID3v1 tag behind
  the form dropped by `Remove`; fix 58d74f9).

## Decisions of the owner

All decided on 2026-10-31, one at a time, before the work (O1 to O10, P1, P2), after the survey (K1, K1a to K1e) and after the roundtrip (F1); E1, E3 and E4 on 2026-11-02 and "AIFF F1" to "AIFF F3" and "AIFF G1" to "AIFF G3" on 2026-11-03 in the AIFF slice. The F1 of this slice is about FFmpeg's INFO and is another decision than the F1 of the AIFF slice.

| | Decision |
|---|---|
| O1 | A file without ID3v2 and without INFO gets a new INFO list. |
| O2 | The INFO list next to an `id3 ` primary follows `SecondaryTags`; the tags around the form were not to be written (changed by K1 and K1d). |
| O3 | A field INFO cannot hold, in a file without an `id3 ` chunk, creates a new `id3 ` chunk as the primary. |
| O4 | Line breaks in `ICMT` are written as they are. |
| O5 | INFO in the encoding of the file's `CSET`, ISO 8859-1 without one; `CSET` is never created or changed; a value it cannot hold goes into a new `id3 ` chunk (INFO primary) or leaves the field with a warning (INFO secondary). |
| O6 | The option `PaddingRiff` (default 4096, 0 to `MaxPadding`, 0 = no `JUNK`) is the room behind a rewritten INFO list in a rebuild. |
| O7 | A new chunk goes directly in front of the wave data. |
| O8 | Concept 6.4 stays: no growth by appending behind the last chunk; a tag that outgrows its room is a rebuild. |
| O9 | The sizes are `PatchField` entries with an independent check by verifier rule 3. |
| O10 | RIFX is written, with big-endian sizes. |
| P1 | A new `id3 ` chunk next to an existing INFO list also takes INFO's unedited general fields. |
| P2 | An INFO list that loses its last subchunk is removed (a `Removed` step for the list node only; a `JUNK` behind it stays). |
| K1 | The ID3v2 tag in front of the form is written (this changes the first half of O2). |
| K1a | The front tag is the primary; an `id3 ` chunk in the same form is a secondary. |
| K1b | The front tag is written as the MPEG writer writes it: in place within its old length when the new tag fits and its padding stays within `MaxPadding`, else a rebuild with `PaddingId3v2`; the form behind it is copied unchanged when nothing in it is rewritten. |
| K1c | The INFO list next to a front primary follows `SecondaryTags`; a front primary never gets a new `id3 ` chunk. |
| K1d | The ID3v1 tag behind the form follows `SecondaryTags` in every WAV file; Lyrics3 and APE tags are copied (this changes the second half of O2). |
| K1e | A new front tag is never created; a front tag the reader cannot read, a form past the end of the file and the damage of the rules stay refused. |
| R1 | A real 32-bit size field of an RF64 or BW64 form is patched too, besides the `ds64` riffSize (final review). |
| R2 | With `SecondaryTags` Remove next to an ID3v2 primary (an `id3 ` chunk or the front tag), the primary takes the general fields that only INFO holds before the INFO list is dropped (final review). |
| F1 | O5 stays after the roundtrip: FFmpeg reads INFO as UTF-8 whatever the file says. Documented below as a deviation of FFmpeg. |
| E1 | Under `SecondaryTags` Remove the primary takes, for every unedited field it does not hold, the value the reader shows now: a field nobody edited does not change (widens R2). AIFF F1 limits it to a tag the save drops. |
| E3 | A removed field that still reads after the save gives a warning naming the field, also under `Leave` next to an existing primary and for a second INFO list; the bytes do not change (widens C4 and C5). |
| E4 | Bytes behind the tag in an `id3 ` chunk that are not all zero give an info with their count when a rewrite loses them; the bytes written do not change. |
| AIFF F1 | E1 takes a value only from a tag this save drops; a field read from a tag that stays is left alone. |
| AIFF F2 | An unedited value the primary cannot take is left out with a warning naming the field and the save goes through; of `1/2/3` the Track moves and only the total is left out. |
| AIFF F3 | A field set to `""` that still reads a value after the save gives a warning naming the field. The rest of F3 (no new chunk only for `""`, no empty frames in a new chunk) is AIFF only: the bytes of a WAV save do not change. |
| AIFF G1 | F2 stays as built under every `SecondaryTags` policy: under `Leave` and `SyncExisting` the value the new primary cannot take stays readable in the INFO list, with the warning; under `Remove` it is lost, with the warning. No code change. |
| AIFF G2 | A `""` on a field the primary holds in more frames (two `COMM` or `USLT` frames that differ in language, two `TIT2`) gives the warning of F3 naming the field, one per field, under all policies, with an `id3 ` chunk or a front tag as the primary. The bytes do not change. |
| AIFF G3 | `Year ""` on a full `TDRC` writes an empty `TDRC`, as `Date ""` does; Year and Date read empty (`id3v2-write.md`). |

## Accepted behaviours (as built, reviewed)

Found while the planner was built and accepted by review; none is a decision of the owner except where noted.

- An odd window or an odd rest becomes a rebuild (see the rules).
- A file without tags under `SyncExisting` that gets a new `id3 ` chunk also gets a new INFO list (`Leave` and `Remove`: no INFO list).
- Unchanged windows keep their layout in a rebuild; an `id3 ` window that fits keeps its padding (= the rest), not `PaddingId3v2`.
- Identical INFO bytes are copied, so a plan that sets the value a file already has is all copies.
- An `id3 ` chunk without a readable tag is `AG4_UNSUPPORTED`, also when the edits only remove (C2, decided 2026-11-02 in the AIFF slice; the planner checks it before the shortcut for removals only).
- A second `id3 ` chunk is copied with the info "a second id3 chunk is not changed" as before (C4).
- A removed field that still reads after the save, and a field set to `""` that still reads (AIFF F3), give one warning (E3): "<holder> still holds <field>: it is not changed, so the field still reads its value". The holder is the tag the field is read from after the save, by the reader's own order among the tags the save does not change: "the INFO list" (under `Leave`), "a second INFO list", "the ID3 chunk" (next to a front tag under `Leave`), "a second ID3 chunk", "the ID3v1 tag" (under `Leave`), "the APE tag", "the Lyrics3 tag", "the second ID3v2 tag". It is the one rule for what C4, C5 and F3 name; a field has one warning at most.
- A rewrite of an `id3 ` chunk loses bytes inside the chunk's size behind the tag's own size; when any of them is not zero, an info gives their count: "the id3 chunk holds 8 bytes behind its tag that are not all zero: the rewrite does not keep them" (E4). Zero bytes are padding and stay silent.
- Lyrics3 and APE tags behind the form get the MPEG wording "the X tag was not changed".
- The planner checks an unreadable front tag before the shortcut for an empty edit set (the MPEG planner checks it after); a file the reader cannot read in
  front is refused also when nothing is edited.
- A Year edit next to P1 or E1 keeps the copy of a full `ICRD` date from being added (Date stands for both Year and Date; a field the primary holds is not
  overwritten by another tag).
- Only a value read from a tag this save drops moves under `Remove` (F1). Known limits:
  - An edit carries one string, so a list moves with its first value only.
  - Pictures and `TXXX` of a dropped tag are lost, and so are INFO subchunks without a general field (`IENG`, ...): no general field carries them. `Rating` and `ReplayGain` move since 2026-12-27; a rating that is no whole number from 0 to 255 is left out with a warning.
  - A value is reinterpreted on moving, as it moves in the form the reader shows: a genre `(17)` of a `TCON`, or the genre byte of an ID3v1 tag, is written as `Rock`; a date goes into the frame of the primary's version, `TYER` or `TDRC`; an ID3v2.3 primary holds a date to the minute (`TYER`, `TDAT`, `TIME`), with the writer's warning for the rest. An APE or a Lyrics3 tag stays, so its values do not move.
  - Removing a field the file does not hold, under `Remove` with an ID3v1 tag, grows the file: the tag goes and its values move into a new INFO list or a new `id3 ` chunk, with their padding; a value only such a tag gives can make a new `id3 ` chunk the primary (a track of an ID3v1 tag).
- An unedited value the primary cannot take is left out with one warning naming the field: "the ID3v2 tag cannot hold the value of <field>: it is left out", and the save goes through (F2). Of `TRCK 1/2/3` the Track `1` moves and only the TrackTotal `2/3` is left out (the same for `TPOS`). The refusals of a value this covers are those of the ID3v2 serializer (`id3v2_takes_value`): a character the encoding cannot hold (`Id3v2Encoding` Latin-1 above U+00FF), a NUL or invalid UTF-8, a slash in a total, a second slash in a number. It covers what `Remove` moves and what P1 moves under `SyncExisting` and `Leave`, where the value stays in INFO and reads on from there. A value that is set keeps refusing. The size limit is not a matter of the value: moved values that take the tag above `MaxTagSize` stay a refusal.
- A field set to `""` still creates a new INFO list or `id3 ` chunk in WAV, and a new `id3 ` chunk holds its empty frames: F3 changes that in AIFF only. The warning of F3 holds here too.
- A new `id3 ` chunk that would hold no frame is not created (AIFF M-b): when every value it was to take is removed or left out by F2, the chunk is not written and the F2 warning stays; `Remove` still drops the ID3v1 tag, so a value only that tag held then reads from nowhere.
- A `""` on a field the primary holds in more frames gives the warning "<holder> holds another frame of <field>: only one is emptied, so the field still reads its value" (G2); a field has one warning at most.
- Known limits shared with AIFF: INFO bytes 0x80 to 0x9F moved into a Latin-1 frame read differently, with no warning (M-c); with two `id3 ` chunks each `Remove` save drops the next chunk, and under Latin-1 a value may go on a later save, with the warning of F2 (M-d); Track `5/` next to an APE tag with `3/9` reads total 9 (case C). The case M-a (Disc `2/7` with DiscTotal `""` on a bare file) is AIFF only.
- The refusal of a Track next to a total that ISO-8859-1 cannot hold stays `AG4_VALUE_NOT_REPRESENTABLE`; its message names TrackTotal.
- Saves that returned 0 may now return status 1: the warnings of E3, F2 and F3 make a save that worked return `AG4_OK_WITH_WARNINGS`.

## The tests

- The INFO serializer, the `id3 ` chunk, the planner (`tests/test_riff_info_write.cpp`, `test_wav_plan.cpp`, `[wavplan]`, `[front]`), `PatchField` and the
  verifier rule (`test_write_patch.cpp`), the executor, the sweeps and the API (WAV in place, rebuild with a patch, front tag plus ID3v1; fault and crash sweeps
  on SimFs), the ABI callers (C, C#, Python: one WAV save).
- `tools/check/riff_reference.py --selftest-write <ag4.dll>`, run by `tools\build\riff-selftest.bat`: 55 saves through the C API against the independent INFO
  builder, the form-size definition, ffprobe and mutagen (RIFF, RIFX, RF64, BW64; the `id3 ` chunk; the tags around the form; R2; AIFF F1 to F3, G2, G3 and I3, written by hand in `wav_decision_scenarios`).
- `fuzz_write` with WAV seeds (1,708 seeds in all): 60 s, 10 min and one hour clean, and 10 min after the front tag; no finding (`docs/fuzzing.md`).
