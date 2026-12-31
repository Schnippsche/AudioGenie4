# Writing the general fields in AIFF and AIFF-C files (M4, third slice)

What the writer does and what the corpus and the roundtrip found. The rules of the format (chunks, the text chunks, `COMT`, `ID3 `) are in `aiff.md` (AIFF 1.3,
AIFF-C draft of 1991, EA IFF 85); the architecture (plan, verifier, executor) is in the concept, chapter 6. The siblings are `wav-write.md`, `flac-write.md` and `id3v2-write.md`.

The calls per tag (`ag4_add_tag`, `ag4_remove_tag`, `ag4_set_tag_field`, `ag4_set_item_text`, ...) on the runs of text chunks, the `ID3 ` chunk and the tags around the
form (step 4c) are in `tag-level-writing.md`, chapter "AIFF (step 4c)". The field path described here lays the form out through the same functions as they do,
`src/write/aiff_layout.*` (with `keep_runs_apart` false, byte for byte what it was: the 396 lines of the roundtrip and the 222 kept files are identical before and after
the move); it keeps its own policy (the primary tag, E1 to E4, F1 to F3, G1 to G3).

**Since step 6d (`set_field` as a client of the base)** the field path of AIFF and AIFF-C files has no planner of its own. `ag4_set_field` and `ag4_remove_field` are kept in the handle as a journal of segments; at the save the resolver (`resolve_aiff`, `src/write/resolve_fields.*`) decides the primary, `SecondaryTags`, E1, F1 to F3 and P1 as before, and `plan_aiff_tags` writes the tags. `plan_aiff_save` remains as a wrapper over the two. Every rule of this document holds unchanged: a tag that only the general fields change is still built by the field path's codecs (`build_taken_id3v2`, `build_id3v2_frames`, and the text by `aiff_change_text`, the field path's `change_text` kept in `src/write/aiff_plan.cpp`) and laid out by its windows (an unchanged run copied, a run without a chunk dropped, `aiff_drop_window` for a policy removal and for a further chunk, M-b), with the messages in the same order, and a set of general fields alone has no check B. **One thing changed, by the owner's decision N6 of 2026-11-14: the join of two runs is fixed** (the known limit below). The form is laid out with `keep_runs_apart` for every set, as the calls per tag do: a rewritten run that would stand directly in front of another run gets an empty `JUNK` between them in a rebuild, and `InPlaceOnly` refuses such a save. Field calls and per-tag calls may now be mixed on one AIFF handle; the later call wins. The rules of the mix and the choices made in 6d are in `tag-level-writing.md`, chapter "Step 6 (set_field as client)".

## The sources

The writer is built from the specifications first (spec chapter 1; fetched and read on 2026-11-02): Apple, *Audio Interchange File Format: "AIFF"*, version 1.3
(chunks, the pad byte, no chunk order, `NAME`, `AUTH`, `(c) `, `ANNO`, `COMT`), Apple, *AIFF-C* (draft of 26 August 1991: `FVER`, the rule that unknown chunks are
discarded) and Electronic Arts, *"EA IFF 85"* (the chunk grammar, the reserved filler ID `    `). The `ID3 ` chunk is in no specification (`aiff.md`, deviation
2). FFmpeg's `aiffenc.c`/`aiffdec.c` and mutagen's `aiff.py` were looked at for practice only, never as a rule. The checks of the bytes use
`tools/check/riff_reference.py` (written from those documents), ffprobe and mutagen. The rules were checked on built files; no collection of real AIFF files was at hand.

## The rules

The form is `FORM`, a 32-bit big-endian size, `AIFF` or `AIFC`, then chunks `[ID 4][size 4][payload][pad byte if the size is odd]`. The planner
(`src/write/aiff_plan.*`) reads the chunk headers itself from the source at the offsets of the layout nodes; the helpers it shares with the WAV planner (chunk
header, pieces, windows, room, the form-size patch, `copy_all`, the ID3v1 check, the ID3v2 options, `decide_mode`) are in `src/write/iff_plan.*`; the bytes of a
text chunk and of `COMT` come from `src/tags/aiff_text_write.*`. The audio (`SSND`) and every chunk the writer does not own (`COMM`, `FVER`, `MARK`, `INST`,
`MIDI`, `AESD`, `APPL`, unknown ones) are never changed and always copied (A3).

- **Runs.** A run is a maximal sequence of adjacent text chunks (`NAME`, `AUTH`, `(c) `, `ANNO`, `COMT`) as the reader groups them, one `AiffText` tag instance
  per run. A second `NAME`, `AUTH`, `(c) ` or `COMT` ends the run and is a *further chunk*, an opaque leaf outside every run.
- **Refusals** (`AG4_UNSUPPORTED`, before anything is planned, the file untouched): a node in front of the form that is no tag; `unreadable chunks`; a chunk
  whose size runs past the end of the form; a form whose declared size runs past the file; a damaged run that would be rewritten or dropped; an `ID3 ` chunk
  without a readable tag, also when the edits only remove (C2); an ID3v2 tag in front of the form that the reader cannot read (K1e); `InPlaceOnly` for a plan that
  is not in place. `Rating`, `ReplayGainTrack` and `ReplayGainAlbum` have no text chunk and go into the ID3v2 tag (since 2026-12-27). A form that would be larger than 0xFFFFFFFF after the
  save is `AG4_LIMIT_EXCEEDED` from the verifier (A12). A filler `    ` is no longer among the unreadable chunks (A1).
- **Which tag takes the edits (4.1 of the spec).** The reader's priority decides, so that a written value is the value read back: the ID3v2 tag in front of the form
  (K1), else the `ID3 ` chunk, else the text chunks, else new text chunks (A4). The text is primary only when every value that is set fits it: a field with a text
  chunk (Title `NAME`, Artist `AUTH`, Copyright `(c) `, Comment `COMT`/`ANNO`), only bytes 0x01 to 0x7F (A5), and for a target in `COMT` at most 65,535 bytes. Otherwise
  a new `ID3 ` chunk is the primary and also takes the unedited text values (P1). Every other field (Album, Year, Track, Genre, ...) creates an `ID3 ` chunk, unless its value is `""`: no new `ID3 ` chunk is created only for `""`, and a new chunk holds no empty frames (F3).
- **The secondary tags follow `SecondaryTags`.** The text chunks and an `ID3 ` chunk next to a front tag: with `SyncExisting` rewritten with the edits they can hold (a
  value the text cannot hold leaves its chunk, with a warning that names the field; SyncExisting keeps the tags that exist, so a form without any text chunk next
  to an ID3v2 primary gets none), with `Leave` copied, with `Remove` every text chunk of the form goes, also the further ones, with an info for each further
  chunk (B2). Under `Remove` the primary first takes, for every unedited field it does not hold, the value the reader shows now when the tag it is read from goes with this save (E1, F1): a field nobody edited does not change, and a field read from a tag that stays (an APE or Lyrics3 tag, a second ID3 chunk) is left alone. Which tag a field is read from is the reader's own precedence (`field_source`), not the order of the file. The
  text stays the primary when it can hold what it takes (an ID3v1 tag that gives the Title), else a new `ID3 ` chunk holds it all (an ID3v1 tag that gives the Album). Year and Date move as one, the number and
  its total move as two fields the writer joins, unless an edit of the number holds a slash: that sets the total too, and the old total is not taken (I3); `Rating` and `ReplayGain` move too (since 2026-12-27). A value the primary cannot take is left out with a warning naming the field (F2). The tags around the form (A11, K1d, K1e) as in WAV: the ID3v1 tag behind the form
  is synchronised, copied or dropped by the policy; Lyrics3 and APE tags are copied with an info; a front tag is never created. The calls per tag create APE and ID3v1 tags behind the form (A2, `tag-level-writing.md`).
- **The text chunks** (`change_text`): per chunk one of unchanged, new bytes, dropped; plus chunks appended to the first run.

  | Field | Chunk |
  |---|---|
  | Title | `NAME` |
  | Artist | `AUTH` |
  | Copyright | `(c) ` |
  | Comment | the first comment of the first `COMT` that has one, in any run, else the first non-empty `ANNO`, else a new `ANNO` |

  A value is its bytes without a terminator, with a pad byte when odd; line breaks as they are. An unchanged chunk is its bytes as stored plus the pad byte, also a
  NUL inside its size (the reader cuts the value at the first NUL, `raw` stays whole, A2). Title, Artist, Copyright: the first chunk of the ID takes the value or
  goes; further chunks of that ID go with an info (A8); a missing field is appended to the first run. Comment set: only the first comment of the target changes, with its
  time stamp and marker; further `COMT` go with an info (A13); further `ANNO` stay. Comment removed: every `COMT` and every `ANNO` go (A7), so the field reads empty. A value of `""` acts as a removal in the text chunks, as the primary and as a secondary: no empty chunk is
  written (E2), and no new `ID3 ` chunk is created for it (F3); on a file without tags it writes nothing, with the info of a removal, whatever the field. An existing `ID3 ` chunk or front tag keeps an empty frame, which the reader skips: the field reads empty unless another tag that stays holds it, or the primary holds another frame of the field (two `COMM` or `USLT` frames that differ in language, two `TIT2`: the serializer empties the first frame only), and then one warning names it (F3, G2).
  A run above `MaxTagSize` + 4096 bytes that an edit touches is refused with `AG4_LIMIT_EXCEEDED` before it is read into memory, also when the edit only drops it; `Remove` drops a run without reading it and is not limited.
- **The `ID3 ` chunk** (`build_id3v2_frames` with the instance to rewrite, `finish_id3v2_tag`): the tag keeps its version, a new tag has `Id3v2Version`; an existing chunk
  keeps its ID (`ID3 ` or `id3 `), a new chunk is spelled `ID3 ` (A10: neither FFmpeg nor mutagen reads `id3 ` in AIFF).
- **The window** of a run or of the `ID3 ` chunk is that and the room directly behind it. Room is `JUNK` or the filler `    ` (A9); nothing else, as an unknown
  chunk may hold data. Any number of windows, in file order.
- **In place** (the file keeps its length, no size is patched): the new bytes and, for a rest, one `JUNK`; the rest must be 0, or even and at least 8 bytes with a
  payload of at most `MaxPadding`, else the save is a rebuild. For the `ID3 ` chunk the new tag fills the window exactly (it must leave at most `MaxPadding` bytes of padding).
- **Rebuild:** the new bytes and a `JUNK` of `PaddingRiff` bytes (none for 0); an `ID3 ` chunk gets `PaddingId3v2` inside its tag. A window that fits keeps its in-place layout
  in a rebuild, except under `AlwaysRebuild`. A run without a chunk left and a further chunk are removed alone, the room behind stays (P2).
- **New chunks** go directly in front of the first `SSND`: text with its room first, then `ID3 ` (A10, O7). Without `SSND` (allowed when `numSampleFrames` is 0)
  they go behind the last chunk, after its pad byte if that chunk is odd and has none.
- **The size.** A rebuild emits the 12 header bytes with a big-endian `PatchField` at offset 4: the new length of the form minus 8 (the tags around the form are outside).
  Verifier rule 3 checks the value against the length recomputed from the steps and refuses above 0xFFFFFFFF.
- **Strategy:** as for WAV: `InPlace` exactly when the strategy is not `AlwaysRebuild` and the plan is in-place capable.

## Decisions of the owner

All decided on 2026-11-02, one at a time: A1 to A13, B1 and B2 before the work, C1 to C5 in the review of the planner, D1 after the roundtrip, E1 to E4 in the final review; F1 to F3 on 2026-11-03 in the review of E1; G1 to G3 on 2026-11-03 in the review of F. A rule of the WAV slice is cited by its name there (O4, O6, O8, O9, P1, P2, R2, K1 to K1e).

| | Decision |
|---|---|
| A1 | The chunk walker accepts the filler `    ` in the `FORM` of AIFF and AIFF-C only, as an understood leaf; the RIFF forms keep refusing it. |
| A2 | The reader cuts `NAME`, `AUTH`, `(c) `, `ANNO` and the comments of `COMT` at the first NUL; `raw` stays the whole chunk. |
| A3 | Unknown chunks are always copied (a recorded deviation from the AIFF-C draft, which demands discarding them). |
| A4 | A file without tags gets new text chunks; a field they lack also creates a new `ID3 ` chunk. |
| A5 | Only ASCII (0x01 to 0x7F) is written; another value goes into a new `ID3 ` chunk (text primary) or leaves the chunk with a warning naming the field (text secondary). |
| A6 | A new Comment is a new `ANNO`; an existing `COMT` is edited first, then an existing `ANNO` (a recorded deviation from the "should" of AIFF 1.3). |
| A7 | Removing the Comment removes every comment of `COMT` and every `ANNO`; the `MARK` chunk stays. |
| A8 | An edit of Title, Artist or Copyright drops further chunks of that ID, with an info; further `ANNO` stay when a value is set. |
| A9 | The room behind rewritten text is a `JUNK` chunk of `PaddingRiff` bytes; an existing `JUNK` or `    ` counts as room. |
| A10 | New chunks go in front of `SSND`; a new ID3 chunk is spelled `ID3 `. |
| A11 | O4, O6, O8, O9, P1, P2, R2 and K1, K1a to K1e of the WAV slice apply. |
| A12 | A save is refused when the form would exceed 0xFFFFFFFF (a recorded deviation from the signed `long` of AIFF 1.3). |
| A13 | An edit of the Comment (set or remove) drops further `COMT` chunks, with an info. |
| B1 | The Comment across runs: first answer "the target follows the reader" - replaced by C1. |
| B2 | `SecondaryTags` Remove drops every text chunk of the form, also the further ones, with an info. |
| C1 | `COMT` wins across all runs: the Comment is the first comment of the first `COMT` that has one, in any run, else the first non-empty `ANNO`; the reader's lookup follows this rule and the writer targets that chunk (replaces B1). |
| C2 | An unreadable `ID3 ` chunk is refused before the removals-only shortcut, in AIFF and WAV. |
| C3 | `copy_all`, `v1_changes` and the ID3v2 options live in `iff_plan`, shared by both planners. |
| C4 | A second ID3 chunk is copied (with an info); a removal of a field it still holds gives a warning naming the field, in AIFF and WAV. |
| C5 | A removal that `Leave` keeps because a new ID3 chunk made the text (or INFO) secondary gives a warning naming the field, in AIFF and WAV. |
| D1 | An odd final chunk without its pad byte is copied as stored; the file stays without the byte after every save. |
| E1 | Under `SecondaryTags` Remove the primary takes, for every unedited field it does not hold, the value the reader shows now, in AIFF and WAV: a field nobody edited does not change (widens R2). F1 limits it to a tag the save drops. |
| E2 | In the AIFF text chunks `""` acts as a removal (A7, A8): no empty chunk is written and the field reads empty, as the primary and as a secondary. |
| E3 | A removed field that still reads after the save gives a warning naming the field, in AIFF and WAV, also under `Leave` next to an existing primary and in WAV for a second INFO list; the bytes do not change (widens C4 and C5). |
| E4 | Bytes behind the tag in an ID3 chunk that are not all zero give an info with their count when a rewrite loses them, in AIFF and WAV; the bytes written do not change. |
| F1 | E1 takes a value only from a tag this save drops; a field read from a tag that stays is left alone, in AIFF and WAV. |
| F2 | An unedited value the primary cannot take is left out with a warning naming the field and the save goes through; of `1/2/3` the Track moves and only the total is left out, in AIFF and WAV. |
| F3 | A field set to `""` that still reads a value after the save gives a warning naming the field, in AIFF and WAV. In AIFF no new `ID3 ` chunk is created only for `""`, and a new chunk holds no empty frames; an existing `ID3 ` chunk keeps the empty frame. |
| G1 | F2 stays as built under every `SecondaryTags` policy: under `Leave` and `SyncExisting` the value that the new primary cannot take stays readable in the text (or INFO), with the warning; under `Remove` it is lost, with the warning. No code change. |
| G2 | A `""` on a field the primary holds in more frames (two `COMM` or `USLT` frames that differ in language, two `TIT2`) gives the warning of F3 naming the field, one per field, under all policies, in AIFF and WAV, with a chunk or a front tag as the primary. The bytes do not change; the MPEG path does not change. |
| G3 | `Year ""` on a full `TDRC` writes an empty `TDRC`, as `Date ""` does: month and day go with the year, and Year and Date read empty. This is the shared serializer, so MPEG, AIFF and WAV alike (`id3v2-write.md`). |

## Known limits

Each is a property of the file format, of another tool or of a decision; none loses audio or damages a file.

- **FFmpeg shows the last `ANNO` and no `COMT`.** Two `NAME`: the last one; two `ANNO`: the last one; `COMT` alone shows nothing; `COMT` next to an `ANNO` shows the
  `ANNO`. AG4 reads the first `NAME` and, by C1, a `COMT` before any `ANNO`. So after a Comment edit that targets a `COMT` (A6), FFmpeg keeps showing an `ANNO` it
  took, or nothing. FFmpeg also stops reading text behind an `APPL` (or an `SSND` in front of `COMM`), and an `ID3 ` chunk behind the text chunk overrides `NAME`/`AUTH`.
- **mutagen reads no text chunks.** `tags` is empty after a save into `NAME`; it reads the `ID3 ` chunk only in upper case. It also stops at a filler `    `: an `ID3 ` chunk
  behind any `    ` chunk gives no tags, and a filler in front of `COMM` fails with "No 'COMM' chunk found" (a `JUNK` instead is read). The writer therefore
  uses `JUNK` as the room it creates (A9) and never writes a filler.
- **`id3 ` in lower case is read only by AG4.** FFmpeg and mutagen do not read it; an existing `id3 ` chunk keeps its ID, a new chunk is `ID3 ` (A10).
- **A damaged further `COMT` is dropped without a refusal.** The refusal for a damaged run applies to the runs that are rewritten; a further `COMT` is an opaque leaf
  and A13 drops it with an info when the Comment is edited. Its comments were never shown by the reader.
- **A second ID3 chunk** is copied as stored with the info "a second ID3 chunk is not changed" (WAV: "a second id3 chunk is not changed"); the reader asks every ID3v2 tag in
  turn, so a field removed from the first chunk reads the value of the second (C4). Under `Remove` a field read from the second chunk stays there, as the chunk stays (F1).
- **A removed field that still reads**, and a field set to `""` that still reads (F3), give one warning (E3): "<holder> still holds <field>: it is not changed, so the field still reads its value". The holder is the tag the field is read from after the save, by the reader's own order among the tags the save does not
  change: "a text chunk" (WAV: "the INFO list", "a second INFO list"), "the ID3 chunk" (next to a front tag under `Leave`), "a second ID3 chunk", "the ID3v1 tag" (under `Leave`), "the APE tag",
  "the Lyrics3 tag", "the second ID3v2 tag". One rule for what C4, C5 and F3 name; a field has one warning at most. When the field reads on from another frame of the primary itself (G2), the holder is that tag: "<holder> holds another frame of <field>: only one is emptied, so the field still reads its value".
- **What moves under `Remove` (E1, F1).** Only a value read from a tag this save drops moves: the text chunks and the ID3 chunk next to their primary, and the ID3v1 tag behind the form. Known limits:
  - An edit carries one string, so a list (several values of a frame) moves with its first value only.
  - Pictures and `TXXX` of a dropped tag are lost: no general field carries them.
  - A value is reinterpreted on moving, as it moves in the form the reader shows: a genre `(17)` of a `TCON`, or the genre byte of an ID3v1 tag, is written as `Rock`; a date goes into the frame of the primary's version, `TYER` or `TDRC`; an ID3v2.3 primary holds a date to the minute (`TYER`, `TDAT`, `TIME`), with the writer's warning for the rest. An APE or a Lyrics3 tag stays, so its values do not move.
  - Removing a field the file does not hold, under `Remove` with an ID3v1 tag, grows the file: the tag goes and its values move into new text chunks or a new `ID3 ` chunk, with their padding.
- **An unedited value the primary cannot take is left out (F2).** One warning names the field: "the ID3v2 tag cannot hold the value of <field>: it is left out", and the save goes through. Of `TRCK 1/2/3` the Track `1` moves and only the TrackTotal `2/3` is left out (the same for `TPOS`). The refusals of a value this covers are those of the ID3v2 serializer (`id3v2_takes_value`): a character the encoding cannot hold (`Id3v2Encoding` Latin-1 above U+00FF), a NUL or invalid UTF-8, a slash in a total, a second slash in a number. It covers what `Remove` moves and what P1 moves under `SyncExisting` and `Leave`, where the value stays in the text and reads on from there. A value that is set keeps refusing. The size limit is not a matter of the value: moved values that take the tag above `MaxTagSize` stay a refusal.
- **A new ID3 chunk that would hold no frame is not created (M-b).** When nothing remains for it (every value it was to take is removed or left out by F2, for instance a Latin-1 save that drops the ID3v1 tag whose only value the frame cannot hold), the chunk is not written; the F2 warning stays. The ID3v1 tag is still dropped by `Remove`, so that value then reads from nowhere.
- **Disc `2/7` with DiscTotal `""` on a bare AIFF file reads total 7 (M-a).** The `""` of the total is taken out of a new chunk (F3: no empty frames) and was one half of the `TPOS` value: contradictory edits, the only place where AIFF and WAV differ here. No warning.
- **An INFO or text value with bytes 0x80 to 0x9F moved into a Latin-1 frame reads differently (M-c).** U+0080 to U+009F pass the check of F2 and the reader takes a Latin-1 frame as Windows-1252, so a `0x80` reads as a euro sign afterwards; no warning. Only with `Id3v2Encoding` Latin-1.
- **With two ID3 chunks every `Remove` save drops the next chunk (M-d).** The first save keeps the second chunk (F1, C4); the next save finds it as the first chunk, drops it and moves its values, so `Remove` is no fixed point. Under Latin-1 a value above U+00FF may be left out on a later save, with the warning of F2.
- **Track `5/` next to an APE tag with `3/9` reads total 9 (case C).** A slash with no total asks for none, but a tag that stays gives the total, as for every field a staying tag holds; no warning.
- **The refusal of a Track next to a total that ISO-8859-1 cannot hold** (`TRCK 3/` and U+65E5, Latin-1, Track `5`) stays `AG4_VALUE_NOT_REPRESENTABLE`; its message names TrackTotal, the value that cannot be written.
- **Saves that returned 0 may now return status 1.** The warnings of E3, F2 and F3 make a save that worked return `AG4_OK_WITH_WARNINGS`.
- **SyncExisting creates no text chunk where none exists.** A form without any text chunk next to an ID3v2 primary (a front tag or an `ID3 ` chunk) gets no `NAME` and no
  new run for a Title: the primary takes it, the file keeps its shape. When the form has one text chunk, a field it lacks is appended to the first run.
- **D1: an odd final chunk without its pad byte** (S1 asks for it; the reader accepts the file) stays without it after every save: the writer copies SSND (or the last chunk) as
  stored, the declared size matches the layout, and no tool objects (digest, ffmpeg packets, ffprobe and mutagen are equal before and after). Adding the byte on a rebuild
  was the alternative; the owner decided against it, as one file would then differ by the way it is saved.
- **Bytes behind the tag inside an `ID3 ` chunk are lost on a rewrite** (inherited from WAV). The chunk is rewritten from the tag the reader parsed, so bytes that stand inside the chunk's size but behind the tag's own size do not
  survive a save that rewrites the chunk. When any of them is not zero, an info gives their count: "the ID3 chunk holds 8 bytes behind its tag that are not all zero: the rewrite does not keep them" (E4); zero bytes are padding and stay silent.
- **Fixed in step 6d (owner decision N6 of 2026-11-14): the field path joined two runs and lost the second run's tag silently (found in step 4c; the per-tag path did not have it).** The reader
  groups adjacent text chunks into one run. An in-place rewrite whose new run fills its window exactly (a rest of 0) in front of another run, and a rebuild with `PaddingRiff` 0
  whose window used up the room in front of another run, leave two runs side by side, and the reader then reads one. Reproduced with the release DLL: `[COMM][NAME "Old"][JUNK 0][ANNO "x"][SSND]`
  with Title set through `ag4_set_field` has 2 text tags before the save and 1 after when the new `NAME` fills its window exactly (Title `New title12`, in place; Title `New` leaves a `JUNK` of the rest and keeps 2); so does a rebuild with `PaddingRiff` 0 with any Title, and a rebuild with `PaddingRiff` 0 over `[NAME][JUNK 100][ANNO]`. The calls per tag keep the runs apart (P5 of
  `tag-level-writing.md`). Since 6d the field path lays the form out as the calls per tag do (`keep_runs_apart`): `[COMM][NAME "Old"][JUNK 0][ANNO "x"][SSND]` with Title `New title12` is a rebuild that keeps the window's in-place layout and puts an empty `JUNK` between `NAME` and `ANNO` (2 text tags after the save; `InPlaceOnly` refuses it), and so is the rebuild with `PaddingRiff` 0 (the test `set field: AIFF: a field that fills the room between two runs ...` of `tests/test_set_field.cpp`). Not covered by the fix: a further chunk that the field path drops between two runs (`[ANNO][NAME One][NAME Two][COMT]` with Title set: the further `NAME` goes and the runs `[ANNO NAME]` and `[COMT]` are read as one), which the layout counts as one stretch of text chunks; it is pinned by the test `aiff plan: dropping a further NAME between two runs ...` of `tests/test_aiff_plan.cpp`, unchanged, and kept as a known limit (decided by the owner, 2026-12-23): the values read as before, the boundary of the two runs goes.
- **Not changed by the writer:** the time stamp and the marker of a comment (an edit keeps them); the `MARK` chunk when comments linked to markers are removed (A7).
- **Observations, not decided** (found in the review; the behaviour is pre-existing and reads back consistently): setting the value already shown on an empty `COMT` comment changes the file (it reads back correctly).

## The tests

- The serializer (`tests/test_aiff_text_write.cpp`), the planner (`tests/test_aiff_plan.cpp`, with the independent parser of `tests/support/aiff_write_checks.hpp`, written from AIFF 1.3
  and sharing nothing with `src/`), the reader fixes A1 and A2 and C1 (`test_riff.cpp`, `test_aiff_reader.cpp`), the executor, the API (`test_save_api.cpp`), the ABI callers (C, C#, Python: one
  AIFF save) and the changes in the WAV planner (C2, C4, C5, E1, E3, E4). E1 and F1 check every field the edits do not name against the reader before and after; E3 and F3 run twelve layouts under the three policies, for a removal and for `""`, and ask for one warning exactly when the field still reads.
- The sweeps on SimFs (`tests/test_write_sweeps.cpp`): rebuild fault 24 calls, in-place fault 16, the crash sweeps coarse and exhaustive, and the front tag with ID3v1.
- `tools/check/riff_reference.py --selftest-write <ag4.dll>`, run by `tools\build\riff-selftest.bat`: 55 WAV saves and **96 AIFF saves** through the C API against the
  independent reference, the form-size definition, ffprobe and mutagen ("all 55 saved files agree", "AIFF: all 96 saved files agree"), one scenario per decision; F1 to F3, G2, G3 and I3 are written by hand (`aiff_scenarios`, `wav_decision_scenarios`), with mutagen reading the front tag, the ID3 chunk and the APE tag.
- `fuzz_write` with AIFF seeds (24 layouts x 8 control blocks = 192 seeds): see `docs/fuzzing.md`.
