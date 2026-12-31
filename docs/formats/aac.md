# AAC (ADTS and ADIF)

The reader of M2.6h (`src/formats/aac_reader.*`, the header codec and the frame walk `src/formats/aac.*`, the bit reader `src/formats/bit_reader.hpp`).
Raw AAC files (`.aac`, `.adts`, `.adif`) are ADTS (a sequence of frames, each with a header) or ADIF (one header, then the raw data blocks). **No
specification text was reached** (ISO/IEC 13818-7 is withdrawn, 14496-3 is not free): the layouts rest on three independent parsers that agree (FFmpeg,
getID3, mutagen), the Library of Congress table for ADIF and Brandenburg's AES paper for the framing, digested in [aac-sources.md](aac-sources.md).
This file says what the reader does with them and what real and damaged files do that the sources do not describe. The independent reader that checks it is `tools/check/aac_reference.py`, the builder of the tests
`tests/support/aac_builder.hpp`. AG4 never decodes: the only AAC syntax it reads is the 7-byte ADTS header (9 with the CRC), the ADIF header and the
program config element (PCE).

## What is read

| Part | What the reader does |
|---|---|
| Probe | `ADIF` at the start or behind the leading tags (confidence 100); a **chain of three ADTS frames** with the same sample rate and channels directly behind the tags (confidence 100; the head of 16 KiB is read; the third frame may be cut by the end of the head: two whole frames are enough when the head ends where the second ends or inside the third header, and the 1 to 6 bytes of that header that are there must match the first two frames: sync, layer 00, the sampling index and channel configuration of the first frame, a frame length of at least 7; frames of 8191 bytes leave 2 bytes of it, D-fix below). Sync `0xFFF` and layer `00` (`(b1 & 0xF6) == 0xF0`), sampling index 0 to 12, frame length at least 7. **With the extension** `aac`, `adts` or `adif` (D6: each accepts both kinds, ADTS frames and the ADIF magic), in any case, with or without a leading dot, and when nothing else matched: the reader's search (`find_first_adts_frame`) within `MaxScanWithoutStructure` bytes behind the leading tags, which takes **one valid ADTS header directly behind the tags** (short files, D2) and else a chain of three or the ADIF magic further on (junk, D1); confidence 90. MPEG audio, MP4 and the other formats are tried first and win |
| Tags at the start | ID3v2 (and an APE tag with a header) as for the other containers: the tag extents of M2.3 (`find_leading_tags`). Raw AAC has no tag container of its own |
| Junk | an ADIF magic or one valid ADTS header directly behind the tags is taken; else the first position within `MaxScanWithoutStructure` bytes that starts the ADIF magic or a chain of three frames with the same fixed header (`find_first_adts_frame`; a frame that does not fit the file does not count); the bytes skipped are an opaque leaf `junk` with a warning; nothing found: `UnsupportedFormat`. The reader does not look at the extension (the probe decided) |
| The ADTS header | 56 bits big endian: sync, ID (1 = MPEG-2, 0 = MPEG-4), layer (must be 0), `protection_absent` (0: a CRC follows, header of 9 bytes), profile (the audio object type minus 1), sampling index (0 to 12: 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350; 13 to 15 are no frame), private bit, channel configuration (7 = 8 channels), original, home, copyright bits, the 13-bit frame length (at least the header length), the buffer fullness (`0x7FF` = variable rate), the raw data blocks minus one. The CRC is not checked (it covers raw data); the frame length covers it in every case |
| The fixed header | ID, profile, sampling index and channel configuration of the first frame are the stream's. A later frame that differs is no frame of the stream (the walk resyncs, a warning with the position); `protection_absent`, the private bit and the copyright bits may change |
| Identity | container `AacAdts` or `AacAdif`, codec `Aac`, `raw_codec_id` 0; `version` 40 (ID bit 0, MPEG-4) or 20 (ID bit 1, MPEG-2, and always ADIF, which has no ID bit); `profile` = the audio object type (profile bits + 1: 1 Main, 2 LC, 3 SSR, 4 LTP; for ADIF the object type of the first PCE + 1); confidence 100 |
| Sample rate, channels | ADTS: from the first frame (the table above; channels = the configuration, 7 = 8). **Channel configuration 0** (Decision 4): the channels of the PCE at the start of the first raw data block (`id_syn_ele` 5 after three bits) when the first frame has one block; with several blocks, another element or a PCE cut by the frame: 0 channels with an information. ADIF: rate, channels and profile of the first PCE; a reserved rate index in it: rate 0 with a warning. Bits per sample 0 |
| Duration, ADTS (Decision 1) | **Default: an estimate**, `samples_exact` false: the size of the audio range times the samples per byte of the first 100 frames that follow each other (equal to the count when the range is frames of the stream only and has at most 100 frames; proportional otherwise; an ID3v2 tag or damage inside counts as frames of the average length). The estimate is the same as mutagen's (the first 100 frames). **Exact on request** (`AG4_OPT_EXACT_FRAME_SCAN`): a walk over every frame (a hop of `frame_length`, at least 7 bytes, linear), samples = raw data blocks x 1024 of the frames of the stream, `samples_exact` true. The estimate can be several percent off for files whose first frames are not typical (D4, below) |
| Duration, ADIF (Decision 2) | `bytes behind the header x 8 x rate / bit rate`, always `samples_exact` false; a bit rate of 0 is unknown (Library of Congress): duration and bit rates 0 with an information, the file is read. For variable rate the header value is the peak rate (an estimate in any case) |
| Bit rates | ADTS: nominal = the bytes of the frames counted (or sampled) x 8 x rate / their samples; average = the audio range x 8 x rate / samples; `vbr` true when a counted frame has the buffer fullness `0x7FF`. ADIF: both are the header bit rate; `vbr` from `bitstream_type` |
| The walk and resync (exact mode) | from a frame the next starts after `frame_length` bytes; where there is none, the next position that starts a valid frame of the stream that is followed by another frame (or ends at the range's end) is taken. The bytes between: an ID3v2 tag with a valid size (Decision 3: an information, an opaque node `id3v2`, **no tag of the model**, not counted), else a damaged region (a warning, the node `damaged`). A cut last frame: a warning, the node `cut frame`, not counted. A gap that needs more than `MaxScanWithoutStructure` bytes ends the walk (warning, damaged node, `samples_exact` false); more bytes searched than `max_scan_bytes_per_analysis` leaves: `WorkBudgetExceeded`. At most 1024 regions are listed (`kAacMaxRegionNodes`), the rest of the range is one damaged node `frames and gaps` with an information |
| The ADIF header | `ADIF`, copyright id flag (72 bits follow), original, home, `bitstream_type`, the 23-bit bit rate, the number of PCEs minus one, per PCE the 20-bit buffer fullness (only for `bitstream_type` 0) and the PCE (shared with the MP4 parser's layout). Read within 512 bytes (`kAdifMaxHeaderSize`) and `MaxScanWithoutStructure`; a header cut by the end of the file or the bound: `Truncated` |
| Audio range | concept 8: from the first frame (or the ADIF magic) to the first tag at the end (or the end of the file), exact, without a walk. Junk in front is not part of it. ID3v2 tags and damage inside are inside |
| Tags at the end | APEv2/APEv1, Lyrics3 and ID3v1 (`find_trailing_tags`), searched behind the header of the first frame. **An ID3v1 tag in front of an APE tag at the end is no tag** (D3): its 128 bytes are audio, the walk finds them to be no frame |
| Layout | accounts for every byte, in file order: tags at the start, `junk`, `audio` (ADTS: opaque without the walk, with it the children `frames`, `id3v2`, `damaged`, `cut frame`; ADIF: `header` and `raw data blocks`), the tags at the end |

The fields (concept 9, as for WavPack and Monkey's Audio): APE, then ID3v2, ID3v1, Lyrics3; the mapping of each tag type is that of the MPEG-style files.

### The diagnostics

| Severity | Path | Text |
|---|---|---|
| warning | `junk` | `N bytes in front of the first frame are no tag: they are skipped (junk)` (`... in front of the ADIF header`) |
| warning | `frame` | `the first frame has a length of N bytes and runs past the end of the audio (M bytes are left)` (default mode; the walk reports it as a cut frame) |
| warning | `audio` | exact mode: `the frame at P has a length of N bytes and runs past the end of the audio (M bytes are left)`; `N bytes at P belong to no frame`; `N bytes at P up to the end belong to no frame`; `N bytes at the end are too few for a frame header`; `a frame at P has another fixed header (...)`; `no frame found within N bytes behind the damage at P; the walk stops`; `the search for frames after damage exceeds the budget of N bytes; the walk stops at P` |
| information | `id3v2` | exact mode: `an ID3v2 tag of N bytes lies between two frames` |
| information | `audio` | `N more findings of the walk are not kept`; `N more regions of the walk (damage, tags between frames) behind P ...` |
| information | `frame` | `channel configuration 0 and N raw data blocks in the first frame: the program config element is not read, the channels are unknown`; `... does not start with a program config element ...`; `... is cut by the frame ...` |
| information | `header` | `the bit rate of the ADIF header is 0 (unknown): the duration is unknown` |
| warning | `header` | `the first program config element has the reserved sampling frequency index N: the sample rate is unknown` |

Failures: `UnsupportedFormat` for `no ADTS frame and no ADIF header within N bytes behind the tags at the start`; `Truncated` for `the ADIF header is cut`;
`LimitExceeded` (tags, pictures, memory) and `WorkBudgetExceeded` (the exact walk) as for the other readers.

## Deviations of real files (examined 2026-10-25)

The counts are corpus files. "Result" is the reader as built; the decision column says who decided it. The owner decided on 2026-10-25 **D1 to D4** (below) and, with
the plan, Decisions 1 to 5; the rules marked "plan" were proposed in the plan and built, and the owner has not decided them one by one.

| # | Deviation | Corpus | Result | Decision |
|---|---|---|---|---|
| 1 | Zeros or junk between the tag at the start and the first frame (stale padding of ID3v2), or junk in front | 5 (`b_zeros_between_tag_and_first_frame`, `b_junk_before_first_frame`, `b_zeros_and_junk_after_tag`, `c9_id3v24_zeros_after_tag`, `c9_id3v24_junk_after_tag`) | survey 1: all refused (the probe saw no chain behind the tag); survey 2: read, the junk is an opaque leaf with a warning (117, 120, 300, 300, 100 bytes), the audio range starts at the first frame and equals the reference's. ffprobe reads all, mutagen reads all | **D1** (owner, 2026-10-25): found only with the extension `aac`/`adts` (`adif` for the magic), within `MaxScanWithoutStructure` |
| 2 | An ID3v2 tag between two frames (concatenated tagged files); an APE or ID3v1 tag in the middle | 9 (ID3v2 inside: `b_id3v2_inside_one`, `_two`, `_after_second_frame`, `b_concat_two_tagged_files_same_parameters`, `c2_concat_id3_same`, `c2_concat_id3_128_256`, `c2_id3v2_middle`; APE and ID3v1 in the middle: `c2_apev2_middle`, `c2_id3v1_middle`) | exact mode: ID3v2 with a valid size is an information and an opaque node, not a tag of the model, not counted (the reference counts it as `id3v2_inside`); an APE tag or ID3v1 tag in the middle is not recognised: `N bytes belong to no frame` (c2_apev2_middle 135 bytes, c2_id3v1_middle 128 bytes), a warning, not counted. The default mode reports none of it (no walk) and counts the tag's bytes as frames of the average length (estimate). ffprobe reads all; its durations differ (38.3 s to 57.0 s for the 40 s files) | **Plan** (Decision 3) for ID3v2; the rest as the resync rule |
| 3 | A change of rate, channels or profile between frames (concatenated streams) | 10 (`b_concat_other_rate`, `_channels`, `_profile`, `b_concat_a_b_a_resync`; `c3_*`: 6) | the first stream defines the format; frames with another fixed header are no frames: a warning `a frame at P has another fixed header`, and the bytes up to the next frame of the stream are a damaged region (c3_stereo_to_mono_44100: 250,860 bytes; c3_stereo_to_51_44100: 489,001 bytes; c3_lc_then_main_patched: 333,639 bytes). The duration is that of the first stream (about 20 s for the 20 s files), `b_concat_a_b_a_resync` finds the third part again. ffprobe's durations are 24.3 to 53.7 s | **D5** (owner, 2026-10-25): as built. The first stream defines the one format and the duration; later frames with another fixed header belong to no frame, stay in the audio range and are reported with a warning that names the byte count |
| 4 | A cut last frame (`frame_length` past the region), a file cut inside a header | 10 (`b_cut_*`: 4, `c4_*`: 5, `c5_last_framelen_past_end`) | the frame that runs past the region is a warning (exact: `cut frame`, not counted); a cut inside the header: `N bytes at the end are too few for a frame header`; the audio range keeps the region (to the end). The default mode warns only for a first frame that runs past the range. ffprobe and mutagen read all | **Plan** (concept 8: exact range, L3) |
| 5 | A frame length below the header length (0, 3), +100, garbage or zeros inside a frame or between frames | 7 (`c5_*`) | 7 read; `framelen_0` and `framelen_3_below_header`: `407 bytes at 2532 belong to no frame` (the walk resyncs behind the damaged frame, 862 of 863 frames counted); `framelen_plus100`: 292 bytes; `zeros_between_frames`: 16 bytes; garbage or zeros inside a frame: no finding (the frame length is right, the payload is opaque). ffprobe's durations differ (15.3 s, 13.8 s) because it follows the length | **Plan** (the resync rule, AG3's rule) |
| 6 | MPEG audio frames (layer 1 to 3) or an MP4 inside a `.aac` file; ADTS under another name | 3 (`c6_mp3_lame_as_aac`, `c6_m4a_as_aac`, `c6_adts_as_mp3.mp3`) | by content: the MP3 is MPEG audio, the m4a is MP4 (the probe tries them first), the ADTS file named `.mp3` is ADTS (a chain of three behind the tags is a certain signature). The reference, mutagen refuse the first two; ffprobe reads all | **The extension is a hint that never overrides a signature** (probe, M2.1); also with the extension `aac` (tests) |
| 7 | CRC present, several raw data blocks per frame, the buffer fullness `0x7FF` | 3 (`c7_*`) and the builder examples | read; the CRC is not checked (`frame_length` covers it), blocks counted (1024 samples each), `vbr` true when a counted frame has `0x7FF`. ffprobe's durations differ (19.1 s, 20.26 s) | **Plan** |
| 8 | `channel_configuration` 0 with a PCE (one block, several blocks), with no usable PCE | 6 builder examples (`b_pce_*`: stereo, stereo with CRC, 5.1 at 48 kHz, 10 channels, mixdowns with comment and coupling, cut by the frame) | the channels of the PCE when the first frame has one block; else 0 with an information. mutagen reads no PCE of ADTS (channels 0), ffprobe's decoder cannot start on the opaque payload (rate unknown) | **Decision 4** of the plan |
| 9 | Tags: ID3v2.2/2.3/2.4, footer, unsynchronisation, an APE tag in front, APEv1, ID3v1 behind the APE tag, Lyrics3 + ID3v1, a size that runs past the file | 19 (`c9_*`) and the builder examples | the tags are the shared codecs of M2.3. **A tag size 50 bytes too large** (`c9_id3v24_size_plus50`): the tag ends inside the first frame, the scan finds the first frame behind it (368 bytes of junk, a warning; one frame is lost: 861 of 863, the reference counts 861 too); **a size past the end of the file** (`c9_id3v23_size_past_end`: 433,649 bytes declared): the warning `ID3v2 tag of N bytes is larger than the file`, no tag, the first 76 bytes are junk; survey 1 refused both, survey 2 reads both (D1). **An ID3v1 tag in front of an APE tag at the end** (`c9_id3v1_then_apev2_back`, `b_id3v1_then_ape_back`): no tag, 128 bytes of audio; survey 1: range, tags and warning differed from the reference, survey 2: equal (D3). ffprobe and mutagen read 18 of the 19 `c9` files (neither reads `c9_id3v23_size_past_end`) | **D1** (the sizes) and **D3** (ID3v1 before APE); the other tag cases are the shared tag code (`ape.md`, `id3v2.md`, `id3v1-lyrics3.md`) |
| 10 | ADIF: bit rate 0, variable rate, several PCEs, copyright id, a tag in front, a cut header | 14 (`b_adif_*`: 7, `c8_*`: 7) | 14 read; bit rate 0: duration 0 with an information (2 files); the others: duration = body x 8 / bit rate (124 ms for 2,000 bytes at 128 kbit/s; 83 ms for the VBR file with the peak rate). ffprobe has no ADIF demuxer and refuses all 14; mutagen reads all 14 | **Decision 2** of the plan |
| 11 | HE-AAC: the core rate in the header against the decoded rate | 1 (the library file); no encoder here, no corpus file | **As built: AG4 reports the rate of the header** (22,050 Hz); ffprobe reads the file as implicit SBR at 44,100 Hz and `HE-AAC`, mutagen says 22,050 Hz. The duration is unaffected (frames x 1024 / header rate); the explicit hierarchical signalling is not in the ADTS header, so an HE-AAC stream with implicit SBR cannot be recognised from the header alone | **D7** (owner, 2026-10-25): as built, a documented known limit; see "Not covered" |
| 12 | A reserved sampling index (13 to 15) or layer bits not 0 in a frame | 5 (`c12_*`) | in a later frame: the frame is lost (862 of 863), `407 bytes at 2532 belong to no frame` (exact mode); in the first frame: **D1** finds the valid frames behind it (`c12_sfi13_frame0`: 30 bytes of junk, a warning, the range starts at 30 like the reference's); survey 1 refused this file. ffprobe reads all | **Plan**; the first frame by **D1** |
| 13 | The extension against the content | 3 (as 6) | as 6 | as 6 |
| 14 | A file with one or two valid frames | 4 (`c11_one_frame`, `_id3`, `_mono`, `c11_two_frames`) | survey 1: the three one-frame files refused (a chain of three is the probe's rule); survey 2: read (23 ms, 1,024 samples at 44.1 kHz); `c11_two_frames` was read in both (two frames and the end of the file are a chain of the old rule). AG3 takes one frame, as D2. mutagen refuses all four, ffprobe the two-frame file | **D2** (owner, 2026-10-25): one valid header directly behind the tags is enough, only with the extension |

### The owner's decisions of 2026-10-25 (M2.6h, Task 7)

- **D1. The probe searches behind junk, only with the extension.** With the extension `aac`, `adts` or `adif` (D6: each accepts both kinds), in any case, with or without a
  leading dot, and when nothing else matched, the probe searches behind the tags at the start, within `limits.max_scan_without_structure` bytes, for a chain of
  three ADTS frames with the same fixed header (the reader's rule, `find_first_adts_frame`) or the `ADIF` magic, exactly as WavPack (`wv`) and Monkey's Audio
  (`ape`) do. Without the extension the probe stays as it is (a chain directly behind the tags). Covers: stale zero padding or junk between a tag and the first
  frame, an ID3v2 tag whose size is 50 bytes too large or runs past the end of the file, an invalid first frame (reserved sampling index) in front of valid ones.
- **D2. Short files.** With the extension (`aac`, `adts`, `adif`), one valid ADTS header directly behind the tags is enough for the probe (AG3 does the same); without the
  extension the chain of three remains the rule. Covers the 1- and 2-frame files and a file whose ID3v2 tag comes after the second frame.
- **D3. An ID3v1 tag in front of an APE tag at the end is no tag** (its 128 bytes are audio), as decided for Monkey's Audio and WavPack (M2.6e,
  `ape.md`). The shared tag code is unchanged; the builder, the Python reference and their selftest say the same.
- **D4. The default duration estimate stays as it is** (the first 100 frames; exact on request through `AG4_OPT_EXACT_FRAME_SCAN`). It can be several percent off
  for files whose first frames are not typical: measured over the 11 `c0` controls, the default mode differs from the exact count by -4.47 % (`c0_st44100_64k_plain`,
  19.14 s against 20.04 s), -2.63 %, -1.92 %, -1.90 %, -1.32 %, -1.06 % and by less than 1.1 % for the other five. It is the same estimate as mutagen's (equal to the
  millisecond in all 11); ffprobe's duration, taken from the bit rate, is further off (up to -9.5 %). The exact mode equals the frame count of the reference in all 11.

- **D5. Concatenated streams with changed parameters stay as built** (deviation 3): the first stream defines the one format and the duration; later frames with another
  fixed header belong to no frame, stay in the audio range and are reported with a warning that names the byte count. No code change.
- **D6. The three extensions accept both kinds.** `aac`, `adts` and `adif` (any case, with or without a leading dot) each accept, behind junk, a chain of three ADTS
  frames (or one valid header directly behind the tags, D2) and the `ADIF` magic; before, `.adif` found only ADIF and `.aac`/`.adts` only ADTS. Without one of the
  three extensions the probe stays as it is. Code: `is_aac_extension` (a plain predicate, the three-valued `AacExtension` is gone) in `aac_reader.*`, the scan in
  `src/formats/probe.cpp`.
- **D7. HE-AAC (implicit SBR) stays as built** (deviation 11): AG4 reports the rate and the profile of the header (the library file: 22,050 Hz LC; ffprobe reads 44,100 Hz and
  HE-AAC); the duration is unaffected. A documented known limit, no code change.
- **D-fix (the owner's design intent, a bug).** The probe's chain of three frames without the extension failed for a stream of frames of the maximum length 8191
  (`b_frame_length_max_8191`): the head of 16 KiB holds two whole frames and only 2 bytes of the third header, which `adts_at` cannot parse. `adts_chain` now accepts two
  whole frames when fewer than 7 bytes of the third header are left in the head (also when the head ends exactly at the end of the second frame, as before); the
  bytes that are there must match the first frame's fixed header (sync byte; layer bits when 2 bytes are there; the sampling index and the channel bit of byte 2 when 3 are;
  the other channel bits when 4 are; the frame length of at least 7 when 6 are). The head size is unchanged. A file that ends in 1 to 6 such bytes after two frames is
  taken too (before: refused).

Decisions 1 to 5 of the plan (2026-10-25): the duration of ADTS exact on request by a walk; the ADIF duration from the bit rate, bit rate 0 = unknown;
ID3v2 tags between frames an information and part of the audio range; the channels of `channel_configuration` 0 from the PCE; the ADIF corpus from a builder.

### Known differences with ffprobe and mutagen

- **Duration:** ffprobe estimates from the bit rate (19.1 to 20.3 s for the 20 s files) and sums all streams of a concatenation; mutagen takes the first 100
  frames like AG4's default mode; the exact mode equals the frame count.
- **Rate:** ffprobe reports the rate unknown for the synthetic files (its decoder cannot start on opaque payload) and the double rate for HE-AAC.
- **PCE:** mutagen reads no PCE of an ADTS stream; ffprobe has no ADIF demuxer.
- **Short files and junk:** mutagen needs three valid frames (refuses 1- and 2-frame files, files with a wrong ID3v2 size) and finds the first frame within 512
  bytes; ffprobe resyncs up to its probe size.

## Writing the tags (step 7b, 2026-12-24)

The calls per tag, per item and for pictures work on ADTS and ADIF files; `ag4_set_field` follows the rules of `tag-rules.md`. The audio range is copied byte for byte. The rules, the code and the roundtrip are the chapter
"Step 7b (raw AAC)" of `tag-level-writing.md`. **A last ADTS frame that is cut off is not noticed:** a tag written behind it comes without a warning, and a decoder may take its first bytes for the
rest of the frame.

Facts for the choice of the tag (read and measured 2026-12-24; AG4 draws no conclusion from them):

- No AAC specification names a tag. RFC 8216, 3.4 (HTTP Live Streaming) demands an ID3 `PRIV` frame with a time stamp at the start of each packed audio segment.
- Mp3tag (its author in the forum, 2010 and 2018) and MusicBrainz Picard write APEv2; TagLib, Lofty and music-metadata write ID3v2. Lofty reads no APE tag, Picard no ID3v2 tag. FFmpeg reads both
  and prefers ID3v1 and APE to ID3v2.
- **A cover in an APE tag** (one file of 863 frames, eight pictures of 0.4 to 1.5 MB): FFmpeg searches the picture for frames. JPEG: 1 false packet each, the decoded audio unchanged. PNG: 126 to 248
  false packets, the decoded audio changed in 1 of 4. mutagen reports 36 to 82 s instead of 20.25 s. The same covers in an ID3v2 tag changed nothing.

## Not covered

- **HE-AAC** (deviation 11, D7): there is no encoder here, so no corpus file; the library's file is the only one. The header rate and profile are reported, not the decoded ones (known limit).
- **CRC values are not checked**: they cover raw data and need the AAC syntax; the position of the CRC fields is accounted for by `frame_length`.
- **ADTS with several raw data blocks and `channel_configuration` 0**: the PCE is read only when the first frame has one block (the information otherwise); a PCE in a
  later frame, or one announced by `id_syn_ele` other than 5, is not looked for.
- LOAS/LATM and AAC in MP4 (the MP4 reader's job).
