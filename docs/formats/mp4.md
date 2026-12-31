# MP4 (ISO base media, QuickTime, 3GP): how AG4 reads it, and what the real files showed

The reader is `src/formats/mp4_reader.cpp` on the box walk `src/formats/mp4_box.cpp`, the movie and its sample tables
`src/formats/mp4_movie.cpp`, the fragments `src/formats/mp4_fragments.cpp`, the codec configurations `src/formats/mp4_codec.cpp`, the
metadata codecs `src/tags/mp4_meta.cpp` (iTunes `ilst`, QuickTime `mdta`), `src/tags/mp4_udta.cpp` (QuickTime user data, 3GPP asset boxes,
`ID32`), `src/tags/mp4_chapters.cpp` (`chpl`, the chapter track) and `src/formats/container_tags.cpp` for the tags around the container. This document holds the rules the code follows, with the document each rule comes from,
and the deviations of real files from those documents with the decision of the owner for each. The ISO/IEC 14496 parts are sold only; the
rules come from the free sources digested in `docs/formats/mp4-sources.md`, where every rule is marked **[P]** (a free primary document),
**[D]** (de facto: FFmpeg, mutagen, AtomicParsley, Bento4, ExifTool) or **[N]** (only ISO states it); the section numbers below are the
digest's.

## The rules

The documents: Apple, *QuickTime File Format Specification* (QTFF); the MP4 Registration Authority (mp4ra.org); 3GPP TS 26.244 and 26.245;
ETSI TS 102 366 Annex F (AC-3, E-AC-3); Xiph, *Encapsulation of Opus in ISO Base Media File Format* and *Encapsulation of FLAC in ISO Base
Media File Format*; Apple, *Apple Lossless Format Magic Cookie Description*; RFC 6381; W3C, *ISO BMFF Byte Stream Format*; Unicode, *Apple
MacRoman to Unicode* (`ROMAN.TXT`).

- **Boxes** (digest 1, 2; plan Decision 6): `size` u32 + `type`; size 1 = a u64 size follows (at least 16), size 0 = to the end of the file
  (top level only); a box is at least 8 bytes; containers are known by type and parent, unknown boxes and `uuid` are opaque leaves. A box
  past its parent or the file, size 0 below the top level, or fewer than 8 bytes at the end of a container end the walk of that container
  with a Damaged or Opaque leaf and a diagnostic (Info for up to 7 zero bytes, the terminator of old user data lists). Every size is checked
  in 64-bit arithmetic against the parent and the file (L3); the walk is bounded by `MaxNestingDepth`, the scan budget and
  `MaxMemoryPerHandle`.
- **Identity** (digest 2; plan Decision 2): `ftyp` as the first box (confidence 100); a file without `ftyp` (QuickTime before 2004) by a
  first box `moov`, `mdat`, `free`, `skip`, `wide` or `pnot` that fits, followed by a `moov` within `MaxScanWithoutStructure` (confidence
  90). `version` = the major brand, `raw_codec_id` = the sample entry's fourcc, `profile` = the MPEG-4 audio object type.
- **Movie and tracks** (digest 3): `mvhd`, `tkhd`, `mdhd` (v0 and v1), `hdlr` (a counted name only in QuickTime files and for `mhlr`/`dhlr`),
  `dref` (flag 1 = the data are here; so are they for an entry without the flag that names nothing), `elst`; the sample tables `stts`, `stsc`, `stsz`/`stz2`, `stco`/`co64` with their cross-checks: a
  table with any inconsistency is unusable for the digest. The properties come from the first enabled `soun` track with samples in track ID
  order (plan Decision 4).
- **Sample entries** (digest 4.1; plan Decisions 3, 5): the 36-byte AudioSampleEntry; the QuickTime sound descriptions of version 1 (16 more
  bytes) and 2 (`sizeOfStructOnly`, float64 rate) in QuickTime files, and since deviation 8 for every entry of version 1 or 2 in an `stsd`
  of version 0. Rate, channels and bits come from the codec configuration (`esds` + AudioSpecificConfig, `dac3`/`dec3`, `dOps`, `dfLa`, the
  ALAC cookie, the first MPEG frame), else from the entry; uncompressed QuickTime entries whose `stsz` says 1 byte per sample count frames
  (QTFF pseudo samples).
- **Duration and delay** (digest 5, 8; plan Decision 5): the samples are the sum of the `stts` deltas (in a fragmented file the timeline of
  the runs, deviation 4), converted to the rate (exact when nothing is rounded). Delay and padding: a single edit with a media time above 0,
  else `iTunSMPB` (deviation 12), else the Opus pre-skip, else 0 (deviation 2).
- **Audio ranges** (concept 8; plan Decision 7): the samples of the `soun` tracks whose data are in the file, in sample order, tracks in
  track ID order, adjacent ones joined; computed lazily. Overlapping samples or samples outside the file refuse the digest
  (`InvalidStructure`); samples inside the file but outside every `mdat` count with a warning (deviation 17).
- **Fragments** (digest 8; plan Decision 8 as changed by deviation 4): `mvex`/`trex`, `moof`/`traf`/`tfhd` (the three base offset rules)/
  `tfdt`/`trun`, `sidx` and `mfra` as understood leaves; a `moof` without `mvex` is damaged.
- **Metadata** (digest 6; plan Decisions 9-12): `meta` in the QuickTime form (no version/flags) or the ISO form, told apart by where `hdlr`
  is (deviation 7 for neither place); iTunes `ilst` (handler `mdir`), QuickTime `mdta` (`keys` + `ilst`), QuickTime user data `©` items
  (u16 text length, u16 language, the text; Mac OS Roman for the Roman-script Macintosh languages), 3GPP asset boxes, `ID32`; one tag
  instance per location; `data` atoms by their well-known type; every `covr` atom a front cover. Field priority: `ilst` -> `mdta` -> user
  data -> 3GPP -> `ID32`, then the tags around the container. Names outside QTFF that FFmpeg writes are general fields too (owner,
  2026-12-25): Album `©alb` and Genre `©gen` in the user data (every `.mov` of FFmpeg), and in `mdta` the bare keys `title`, `artist`, `album`,
  `album_artist`, `composer`, `genre`, `date`, `track` ("n/total"), `disc`, `comment`, `copyright`, `encoder` (`-movflags use_metadata_tags`),
  behind Apple's `com.apple.quicktime.*`. Over 5,204 files of the corpus and the library no value changed; values came only where none was.
- **Chapters** (digest 7; plan Decision 13): the chapter track named by `tref`/`chap` (text samples: u16 length + UTF-8 or BOM UTF-16) and
  Nero `chpl` (deviation 9).
- **Not read** (plan Decision 14): `cmov`, `rmra` (`Unsupported`); an audio track whose data are in another file is read without a digest.
- **Limits** (decided during M2.6c, see "Found and fixed during the task"): `MaxMemoryPerHandle` is charged for every kept box, track,
  fragment, tag, layout node, range and diagnostic; `MaxTagsPerFile` by `add_tag` for every reader; `MaxMp4SampleRanges` bounds the samples,
  `MaxChapterNodes` the chapters.

## Deviations

(The numbers of this chapter are of 2026-10-15; the library has grown since, to 4,702 files of the MP4 family on 2026-12-25.)

Each deviation was looked at in the bytes of real files and of 357 byte-wise variants with one deviation each, compared with ffprobe 8.1, mutagen 1.48.1, the Python reference
`tools/check/mp4_reference.py` and AG3 3.1.0, and decided by the owner on 2026-10-15. The numbering is the owner's list (1-18 and 4a); the
classes of the plan's "Deviations" section (1-7) are named in each.

1. **Freeform items of data type 0** (plan 2c/7c). *Real files:* 13 library files hold `----:com.apple.iTunes:Encoding Params` of type 0,
   32 bytes of binary data written by iTunes (`vers\0\0\0\1acbf\0\0\0\1brat...`); corpus
   `bytewise_ilst_freeform_binary` (the bytes 0-255). AG4 read type 0 of a freeform item as UTF-8 text: the value became `vers` (cut at the
   first NUL by the C string) with a warning "not valid text" (finding B2 of the survey). mutagen gives the 32 bytes (the survey's 111 was a miscount). *Decision:* a freeform
   value of type 0 is text when it is valid UTF-8 without a NUL byte, else binary data (all bytes, no diagnostic).
2. **No delay information** (plan 4a). *Real files:* 86 library files have no `elst`; 73 of them have no `iTunSMPB` either (13 have it, all
   with delay 2112). QTFF says QuickTime assumes 2112 samples of priming for AAC without explicit information. *Decision:* as built: no
   `elst`, no `iTunSMPB` (and no Opus pre-skip) means delay 0; no implicit 2112.
3. **Trailing NULs of text values** (plan 2g). *Real files:* the 8 YouTube `.mp4` of the library (`gshh`, `gspm`, `gspu`, `gssd`, type 1); mutagen keeps the NULs. *Decision:* stripped, as AG4 showed them. The model held the NULs
   and only the C strings of the ABI ended there; since the decision the reader drops NULs at the end of every UTF-8 and UTF-16 value (a NUL
   inside a value stays).
4. **Fragmented files: the duration** (plan question "mehd vs sum of runs", survey finding B3). *Real files:* none in the library; corpus
   `bytewise_frag_mehd_half` / `_double` / `_zero`: AG4 followed `mehd` (264,600 / 1,058,400 / 0 samples) where the runs sum to 530,224
   (ffprobe 530,224); with the correct `mehd` AG4 gave 529,200 (FFmpeg writes the presented duration, 12 s, into `mehd`) instead of the exact
   run sum. *Decision:* the samples are the sum of the run durations (exact); `mehd` is only compared, a difference is a warning. AG4 compares
   `mehd` with the track's duration and with that duration less the delay of its edit (FFmpeg's presented duration), rounded to the movie
   timescale, and warns only when it agrees with neither.
4a. **Fragmented files: `tfdt`** (survey finding B4, addendum to 4). *Real files:* corpus `bytewise_frag_tfhd_defaults_dropped_trex_zero`
   (every sample duration 0): AG4 reported 34,608 samples (from `mehd`). *Decision:* with `tfdt` the end of the timeline is the largest
   `tfdt` plus the durations of that `traf`'s runs over all fragments, without `tfdt` the sum (ffprobe's rule; equal to the sum for consistent
   files); a difference from the plain sum is a warning; samples of duration 0 are a warning. AG4 also marks the count inexact when samples
   of duration 0 exist (they are counted by no clock).
5. **Tags around the container** (plan 1, concept L4). *Real files:* none in the library; corpus `bytewise_id3v2_front_*` (7 files: offsets
   corrected or stale, a big tag, `mdat` first) and `bytewise_id3v1_behind` (4), `_ape_behind` (2), `_lyrics3_behind` (1). The probe said MP4
   for ID3v2 + `ftyp`, but the reader walked from byte 0: status -107 for all seven; a tag behind the last box was read as a box header past
   the file (warning "box 'orpu' declares size ...") and not read as a tag. ffprobe fails on the ID3v2 files without `-skip_initial_bytes`,
   mutagen refuses them; AG3 reads them and ignores the tags behind. *Decision:* read as for WAV and FLAC: the ID3v2 tags in front of the first
   box (`find_leading_tags`), ID3v1/APE/Lyrics3 behind the last box that fits (`find_trailing_tags` from where the walk of the top level met a
   box that does not fit: the tag's header read as a size), each with an info "the MP4 family has no place for a tag ..."; bytes between the
   last box and the first tag are an opaque leaf "data behind the boxes" (info); the MP4 part between is read normally, the layout covers every
   byte, `audio_ranges.limit` is the end of the boxes. These tags come after the MP4 tags in the fields (plan Decision 11).
6. **`stz2` field size 32** (open question of Task 4). *Real files:* none in the library; corpus `bytewise_stz2_field_size_{32,16,8,4}`, `_bad_field_size` (12):
   32 and 12 made the table unusable; ffprobe reads 32. *Decision:* field size 32 is read as 32-bit sizes, with an info; contradictory sample
   tables stay unusable for the digest (strict: 10 corpus files, ffprobe reads 7 of them); the properties as now.
7. **`meta` with `hdlr` in neither position** (plan 2b). *Real files:* one library file has a QuickTime-form `moov/meta` (the Android
   recording, read as before); corpus `bytewise_meta_hdlr_last`, `_meta_no_hdlr`, `_meta_qt_form_no_hdlr`: not read, warning; mutagen and AG3
   read the ISO form without `hdlr`. *Decision:* read it when its children parse cleanly as boxes in exactly one of the two forms (with or
   without version and flags), with an info; otherwise as now (not read, warning). A `meta` without any `hdlr` has its `ilst` read as iTunes
   metadata (as mutagen and AG3), with an info.
8. **QuickTime sound entries v1/v2 without the brand `qt  `** (open question of Task 4, survey finding B5). *Real files:* none in the
   library; corpus `bytewise_lpcm_without_qt_brand.mov` (v2 `lpcm`): AG4 read 1 Hz, 3 channels, 6 samples (ffprobe 44,100 Hz, 2 channels);
   `bytewise_qt_v1_entry_isom_brand.mov` (v1 `mp4a`): codec `other`, the `esds` behind the 16 extra bytes not found. *Decision:* as FFmpeg
   (`mov.c`): an entry of version 1 or 2 in an `stsd` of version 0 has the QuickTime layout, with an info (plan Decision 6 kept the QuickTime
   shapes to QuickTime files; ISO's AudioSampleEntryV1 lives in an `stsd` of version 1, where the ISO layout stays). The uncompressed pseudo
   samples follow the layout.
9. **`chpl` layout** (plan 6a, survey finding B6). *Real files:* none in the library; corpus `bytewise_chpl_v{0,1}_{with,without}_reserved`:
   version 0 with the reserved bytes (mutagen's reading) and version 1 without them gave 0 chapters (info "bytes behind the last chapter").
   *Decision:* the layout of the version first; if the chapters do not fill the box exactly with it but do with the other, the other (info);
   neither: as now.
10. **iTunes text that is not UTF-8** (plan 2g). *Real files:* none in the library; corpus `bytewise_ilst_text_latin1`, `_text_cp1252`:
    U+FFFD with a warning; mutagen decodes strictly. *Decision:* type-1 text (and the UTF-8 of type 0, 4) that is not valid UTF-8 is decoded
    as a whole with `TextFallback` (Windows-1252 by default), with a warning, as the Vorbis comment (M2.6b deviation 2a); with
    `Utf8Strict` the invalid bytes become U+FFFD.
11. **iTunes text with a UTF-16 byte order mark despite type 1** (survey finding B7). *Real files:* corpus `bytewise_ilst_text_utf16_bom_fffe`, `_feff`: an
    `FF FE` value was shown as `\uFFFD\uFFFDL...` with a warning (`FE FF` in type 2 and the UTF-8 mark were handled). *Decision:* a type-1
    value that begins with `FE FF` or `FF FE` (bytes never valid in UTF-8) is read as UTF-16 by the mark, with an info.
12. **`iTunSMPB` sanity** (plan 4e). *Real files:* 13 library files, all sane (delay 2112, padding 136-1008); corpus
    `bytewise_itunsmpb_absurd_delay` (delay = padding = 2,147,483,647) and `_delay_exceeds_total` were used as they were. *Decision:* if delay
    + padding exceed the sample count, the values are not used (warning); the next source applies (the Opus pre-skip), else 0.
13. **A box past its parent or the file** (plan 5a). *Real files:* none in the library; corpus `bytewise_child_past_parent_*` (8) and
    `_child_past_file_*` (20). *Decision:* as built: such a `moov`, `trak` or `stbl` is not read (no partial tables); a `stbl` past its parent
    leaves the track without codec and digest, a `trak` past its parent leaves the file without audio track.
14. **`esds` without a leading ES_Descriptor; OTI 0x40 without an AudioSpecificConfig.** *Real files:* corpus
    `bytewise_esds_first_descriptor_not_3`, `bytewise_esds_no_asc_oti40`; ffprobe says `aac`. *Decision:* as built: codec `Other` with a warning.
15. **`ilst` outside `moov/udta/meta`** (plan 2a). *Real files:* the library's Android file has a `moov/meta` of kind `mdta` (normal for
    QuickTime, read); corpus `bytewise_ilst_at_*` (16 made): read at the file level, `moov/meta`, `trak/meta`, `trak/udta/meta`, `udta/meta`;
    not read in `mdia/meta` (2 files), directly in `moov` (2) and directly in `udta` (2); mutagen reads only `moov/udta/meta/ilst`. *Decision:*
    `ilst` in `mdia/meta` or directly in `moov` or `udta` is a writer's error: not read, now with an info diagnostic.
16. **Item shapes.** *Real files:* the library has `trkn` of 8 bytes (75 files) and `disk` of 6 (75), `gnre` 99 in 2 files; the corpus the
    other sizes and values (`bytewise_ilst_trkn_{2,4,6,10,12}_bytes`, `_tmpo_8_bytes`, `_gnre_{0,81,200,65535}`, the Macintosh languages, the
    `udta` runs). *Decision:* as built: `trkn` only of 8 bytes (other sizes binary with a warning), `disk` 6 or 8; type 21 with 8 bytes a
    number; Mac text as Mac OS Roman only for the Roman-script languages (the others binary); `gnre` outside the list no genre; several tag
    runs in one `udta` several tags; the track tags after the movie tags. *Superseded on 2026-12-26* ([tag-spec-audit.md](tag-spec-audit.md), B3): `trkn` of 6 bytes is read
    as a pair, and the integer items are numbers without a type too.
17. **Samples outside every `mdat`** (plan 5d, open question "samples outside every mdat (fragments)"). *Real files:* none in the library;
    corpus: 10 files with sample-table offsets outside every `mdat` (read: ranges, digest, warning) and 3 fragmented files
    (`bytewise_frag_samples_before_moof`, `_frag_samples_outside_mdat`, ...): there the cursor stopped (`OutsideMdat`), samples 0 (inexact), no ranges, digest -107; ffprobe
    530,224. *Decision:* for sample tables and fragments alike a warning, the samples count and the digest is computed (no `InvalidStructure`
    for this alone); samples outside the file still refuse the digest.
18. **Other structure.** *Decision:* as built, confirmed: several `moov`: the first, with a warning; fewer than 8 bytes at the end of a
    container: info for zeros, else warning; `mdat` of size 0 inside the file (it swallows the boxes behind it): an error (-107); `hdlr`
    component type 0 in a QuickTime file: the ISO form; `elng` and `mdia/meta` not read; one external `soun` track: no digest for the file; no
    `ftyp`: confidence 90 (the search reaches 1 MB); a `traf` flagged duration-is-empty with samples: counted, with a warning.
