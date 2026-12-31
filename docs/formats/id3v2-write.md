# Writing ID3v2 and ID3v1 in MPEG audio files (M3, first slice)

What the writer does and what the roundtrip over real files found. The rules of the tags themselves are in `id3v2.md`, `id3v1-lyrics3.md` and `ape.md`;
the architecture (plan, verifier, executor) is in the concept, chapter 6.

**Since 2026-12-26** a date in an ID3v2.3 tag is `TYER`, `TDAT` and `TIME`, and a tag at the end of the file is written with its footer ([tag-spec-audit.md](tag-spec-audit.md), A1 and A4); where this document says that ID3v2.3 holds the year only, that is superseded.

**Since step 6b (`set_field` as a client of the base)** the field path of MPEG audio files has no planner of its own. `ag4_set_field` and `ag4_remove_field` are kept in the handle as a journal of segments; at the save the resolver (`resolve_mpeg`, `src/write/resolve_fields.*`) turns them into batches of the primary ID3v2 tag and, under `SecondaryTags` SyncExisting, of the ID3v1 tag at the end, and `plan_mpeg_tags` writes them. `plan_mpeg_save` remains as a wrapper over the two. Every rule of this document holds unchanged: a tag that only the general fields change is still built by `build_id3v2_frames` without the strict mode (Date wins, `TYER` cut with a warning, the date frame of the other version dropped, an undecodable `COMM` or `USLT` taken) and laid out by `finish_front_tag`, a new tag is inserted at offset 0 (also without a frame: the empty tag of decision 3 of 2026-11-14, kept in step 6), the ID3v1 tag is synchronised by `id3v1_steps` with its cuts and warnings, dropped under Remove, and check B runs as before. Field calls and per-tag calls may now be mixed on one MPEG handle; the later call wins. The rules of the mix and the choices made in 6b are in `tag-level-writing.md`, chapter "Step 6 (set_field as client)".

## Decisions of the owner

Findings of real files are decided by the owner, one at a time:

1. **A damaged ID3v2 tag** (decided 2026-10-29): a tag whose frames end at bytes that are no frame header is rewritten when nothing that looks like a frame
   lies in the rest (`filler_after_the_frames` in `src/tags/id3v2_write.cpp`): the frames before the damage are kept, the rest is dropped, and the save
   reports a warning ("N bytes behind the last frame ... were dropped"). If the rest holds something that looks like a frame (an id of capital letters and
   digits with a size that fits and defined flag bits), or the damage is of another kind (an extended header or a frame that does not fit, a tag that
   ends inside a frame), the tag is refused with `AG4_UNSUPPORTED` and the file is untouched. After this rule the roundtrip saves all 31 files.
   **Added 2026-12-24 (owner): the size field of a tag is too large and holds the first bytes of the audio.** They were dropped without a word when the tag was removed, and when zero padding stands
   between the frames and the audio also when the tag was changed. AG4 still takes the tag as long as its size field says; the save warns ("N bytes behind the last frame (from offset X) are no
   padding and were dropped: they may be audio, if the size in the tag is too large") and is not refused. The same warning comes for filler text when its tag is removed.
2. **Three-letter ids in a v2.3 header are normalised** when the tag is written (five files in the 2,096), decided 2026-10-29: this is right as long as the
   frames are carried over correctly, which the roundtrip checks (the fields, and no old-style id left).
3. **A `.mp3` file that is another format** is refused at `ag4_set_field`; nothing to decide unless a writer for that container exists.
4. **A file without a chain of audio frames is refused** (decided 2026-10-29, after `fuzz_write`): `AG4_UNSUPPORTED`, because nothing can be protected.
5. **A file whose audio the reader finds elsewhere once the tag has another size** (junk among or before the frames, a few frames behind a growing tag) is
   refused by the verification, not up front (decided 2026-10-29, after the one-hour run of `fuzz_write`): `AG4_VERIFICATION_FAILED`, the file is untouched.
6. **`Year ""` on a full `TDRC`** (G3, decided 2026-11-03, found in the review of the AIFF and WAV writers): in v2.4 a Year alone replaces only the year part of
   the old `TDRC` and keeps the rest (`2001-02-03` with Year `1999` is `1999-02-03`). With an empty value the rest is not kept: the frame is written empty,
   as Date `""` does, and Year and Date read empty. Before, `2001-02-03` became `-02-03`. The same holds for MPEG, AIFF and WAV (one serializer).

## The rating and the ReplayGain (2026-12-27)

The frames are checked against mutagen both ways (`id3v2_write_selftest.py --selftest-rating`).

- **ReplayGainTrack, ReplayGainAlbum** are the `TXXX` frames with the description `REPLAYGAIN_TRACK_GAIN` and `REPLAYGAIN_ALBUM_GAIN`, compared without regard to case. The first one changes where it
  stands and keeps the spelling of its description; further ones of the name go. A new one has the name in capitals. A removal takes all of them. The text is written as it is given.
- **Rating** is the rating byte of `POPM`, 0 to 255, as given and as read: AG4 converts no scale, since programs use different ones (Windows Media Player and others put five stars on 1, 64, 128, 196 and 255). What
  belongs in the byte is the matter of the program. Another text ("4.5", "256", "007", "") is `AG4_VALUE_NOT_REPRESENTABLE`, at the call per tag, else at the save.
- The first `POPM`, the one that is read, changes its byte; its address and its counter stay, and so do the frames of other addresses. A new one has an empty address and no counter. A removal takes every `POPM`, or
  the field would still be read. To write a frame with an address use `ag4_set_item_bytes(file, tag, "POPM", NULL, data, size, ...)` with the address, a zero byte, the rating byte and the counter.
