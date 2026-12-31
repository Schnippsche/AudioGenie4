# FLAC: how AG4 reads it, and what the real files showed

The reader is `src/formats/flac_reader.cpp` on the frame code `src/formats/flac_frame.cpp` (CRC-8, CRC-16, the frame header, the backward search
for the last frame, the subframe walk), the metadata blocks `src/formats/flac_metadata.cpp`, the tag codecs `src/tags/vorbis_comment.cpp` and
`src/tags/flac_picture.cpp`, the base64 decoder `src/text/base64.cpp` and `src/formats/container_tags.cpp` for the tags around the stream. This document holds the rules that the code follows, with the document each rule comes from,
and the deviations of real files from those documents with the decision of the owner for each. Native FLAC only; Ogg FLAC comes with the Ogg
reader. Writing (the Vorbis comment and the padding, M4 first slice) is in `flac-write.md`.

## The rules

The documents: RFC 9639, *Free Lossless Audio Codec (FLAC)* (IETF Standards Track, December 2024); Xiph, *Ogg Vorbis I format specification:
comment field and header specification* ("the Xiph comment specification"); the Xiph wiki page *VorbisComment* (cover art:
`METADATA_BLOCK_PICTURE` and the old `COVERART`); MusicBrainz Picard, *Tag Mapping* (appendix B of the Picard documentation, to which RFC 9639
8.6.1 refers for field names); RFC 4648, *The Base16, Base32, and Base64 Data Encodings* (section 4).

- **The stream** (RFC 9639 6, 8): `fLaC`, then metadata blocks, the first one STREAMINFO, then the frames. A block header is one byte (bit 7: the
  last block; bits 0-6: the type, 127 forbidden) and a 24-bit big-endian size. A file is FLAC only with `fLaC` and STREAMINFO as the first block
  (deviation 3a): without them `ag4_open` fails (`UnsupportedFormat` without `fLaC`, `InvalidStructure` without STREAMINFO first). A block size
  past the file clamps the block and ends the walk (warning, a `Damaged` leaf); a missing last flag ends the walk at the first frame (every
  frame starts with `0xFF`, which reads as "last block, type 127"). At most `max_items_per_tag` blocks.
- **STREAMINFO** (8.2): block sizes 16-65535 with minimum <= maximum, frame sizes (0 = unknown), the sample rate (20 bits; 0 only for non-audio),
  channels 1-8, bits 4-32, total samples (36 bits, 0 = unknown), the MD5. A value the RFC forbids is a warning and the value is kept (3b). The
  reported sample rate, channels and bits are STREAMINFO's, also where the frames change them (deviation 9).
- **The other blocks** (8.3-8.8): PADDING, APPLICATION, SEEKTABLE and CUESHEET are understood layout leaves (the seek table and the cue sheet
  are checked: every MUST of 8.5 and 8.7 is a warning at the block); reserved types 7-126 are opaque leaves with an info diagnostic; a second
  STREAMINFO, SEEKTABLE or VORBIS_COMMENT is an opaque leaf with a warning and the first one counts.
- **The Vorbis comment** (8.6, the Xiph comment specification): vendor length (32-bit little endian), vendor string, field count, fields
  `NAME=value` each with a 32-bit length. One tag instance (`VorbisComment`); the first item is the vendor string with an empty key; one Text
  item per field, key as stored, compared case-insensitively. The value is UTF-8; one that is not is decoded with `TextFallback` (deviation 2a).
  A field without `=` or with an empty name is an Opaque item with a warning; a name outside 0x20-0x7E is kept with a warning; a length past
  the block ends the walk (the tag is damaged and keeps its items). `WAVEFORMATEXTENSIBLE_CHANNEL_MASK` (8.6.2: `0x` and 1-8 hex digits) gives
  the speaker mask, else the default order of 9.1.3 (masks 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F for 1-8 channels).
- **The general fields** (plan Decision 2, Picard's map): Title `TITLE`, Artist `ARTIST`, Album `ALBUM`, AlbumArtist `ALBUMARTIST` (else
  `ALBUM ARTIST`), Composer `COMPOSER`, Genre `GENRE`, Date `DATE` (else `YEAR`; Year: the first four characters), Track `TRACKNUMBER` (in front
  of `/`), TrackTotal `TRACKTOTAL`, else `TOTALTRACKS`, else behind the `/`, Disc and DiscTotal likewise, Comment `COMMENT` else `DESCRIPTION`,
  Lyrics, Copyright, Encoder `ENCODERSETTINGS`, else `ENCODEDBY`, else `ENCODER`, Bpm, Isrc, Compilation, ReplayGain track/album, Rating `RATING` (the text as it is, since 2026-12-27). A
  repeated name is a list for the text fields; numbers and the date take the first value. The priority in a FLAC file: Vorbis comment ->
  ID3v2 -> APE -> ID3v1 -> Lyrics3 (plan Decision 1).
- **Pictures** (8.8; plan Decisions 6, 7): every PICTURE block is a picture (type 0-20, a reserved type reads as Other with a warning; media
  type; description; the data as a range of the file, read on demand); the media type `-->` makes a linked picture that is never opened (L9);
  width, height and depth come from the image bytes, not from the block. Adjacent PICTURE blocks form one tag instance `FlacPictures` (20).
  Pictures as base64 Vorbis fields: deviation 4.
- **Frames** (9): the sync `0b111111111111100`, the blocking strategy bit (which "MUST NOT change during the audio stream", 9.1), block size,
  sample rate, channel assignment and bit depth by tables 14-17 (the sample rate code 0b0000 and the depth code 0b000 refer to STREAMINFO), the
  coded number (UTF-8-like, up to 7 bytes; overlong forms refused as RFC 3629 does), the uncommon sizes and the CRC-8 (x^8 + x^2 + x + 1, check
  value 0xF4); the subframes; zero bits to the byte boundary; the CRC-16 (x^16 + x^15 + x^2 + 1, check value 0xFEE8) over the frame. The frames
  may change sample rate, channels and bit depth (9: "it also allows these properties to change mid-stream"; deviation 9).
- **The duration** (plan Decision 4): STREAMINFO total samples; if 0, the last frame (found backwards from the end of the audio region within
  `MaxScanWithoutStructure`, CRC-8 valid, the blocking strategy of the first frame) gives its first sample plus its block size; exact if found,
  else 0 with a warning. Not exact when the first or the last frame has another sample rate than STREAMINFO (deviation 9). The bit rate is the
  bytes of the audio region x 8 / the duration.
- **The audio ranges** (plan Decision 5, concept 8): the analysis gives [first frame, end of the audio region) as not exact, with `limit` = the
  end of the audio region: the start of the first trailing tag, else the end of the file (deviation 1). The exact end (`compute_flac_audio_ranges`,
  lazily for the digest and `ag4_get_audio_ranges`) finds the last frame header backwards from the limit and walks its subframes bit by bit
  with that frame's own channel assignment and bit depth (RFC 9639 9.2: the subframe header with the wasted bits, CONSTANT, VERBATIM, FIXED,
  LPC, the Rice-coded residual with its escapes and the strict partition rule of 9.2.7; no sample is computed), then the zero bits and the
  footer, and requires the CRC-16; the range ends there. Without such a frame the range runs to the limit. The first frame must be a valid
  header at the end of the metadata (else a warning, and the range starts there anyway).

## Deviations

Each deviation was looked at in the bytes of real files (among them the IETF test suite `flac-test-files`) and of about 60 byte-wise variants, compared with libFLAC (`flac -t`),
ffprobe 8.1, mutagen and AG3 3.1.0, and decided by the owner on 2026-10-11. Numbers 1-8 are those of the plan, 9 was found by the survey.

1. **Tags around the stream.** *Real files:* none in the library; in the corpus the byte-wise variants: ID3v2 in front (3 files), ID3v1 (4),
   APE (3) and Lyrics3 v2 (1) behind the last frame. RFC 9639 has nothing in front of `fLaC` and nothing behind the last frame. *Others:*
   mutagen reads an ID3v2 tag in front, ffprobe skips it; both ignore the tags behind. *Decision:* read as for WAV: the ID3v2 tag in front, and
   ID3v1, APE and Lyrics3 at the end of the file (`find_trailing_tags` from the first frame on: one directly behind the other up to the end of
   the file), each with an info diagnostic "RFC 9639 has no place for a tag ..."; the audio region, `limit` of the audio ranges, the bit rate
   and the backward search for the last frame end at the start of the first trailing tag. They enter the fields with the priority of plan
   Decision 1 (Vorbis comment -> ID3v2 -> APE -> ID3v1 -> Lyrics3). Bytes between the last frame and a trailing tag stay in the audio region of
   the analysis and fall out of the exact range (deviation 5).
2. **The Vorbis comment in practice.** *Real files:* the library has one value that is not UTF-8: one music file,
   DESCRIPTION `A9 20 ...` (starting with the copyright sign of Windows-1252 / ISO 8859-1); the corpus has the byte-wise
   variants (ISO 8859-1 and Windows-1252 values, an overlong form and a UTF-16 surrogate in UTF-8, two Vorbis comment blocks, a field without
   `=`, names with `~`, a control byte or a byte above 0x7F). *Others:* mutagen replaces the invalid bytes (U+FFFD), AG3 reads the byte as
   Windows-1252. *Decision 2a:* a value or a vendor string that is not valid UTF-8 is decoded as a whole with `TextFallback` (Windows-1252 by
   default, concept 9), with a warning that names the encoding; the raw bytes are unchanged. "As a whole" also means that a value with an
   overlong form or an encoded surrogate (`over C0 AF ong`) is read as Windows-1252 (`overÀ¯ong`), not partly as UTF-8. With
   `TextFallback::Utf8Strict` there is no other encoding: the invalid bytes become U+FFFD with the warning, and the comment is not refused for
   one value (an implementation choice, not decided). *Decision 2b:* a second Vorbis comment block (the first counts), fields without `=` and
   names outside the alphabet stay as built: reported and kept.
3. **STREAMINFO.** *Real files:* 6 library and 5 corpus files without STREAMINFO as the first block (`uncommon\10`, `11`: a raw frame stream,
   `faulty\06`: missing, `faulty\07`: not first); forbidden values in 3 + 3 files (block size 0 or 1, 8, min > max, rate 0; the 768 kHz of
   `uncommon\06` exceeds only the frame header's limit, not STREAMINFO's 20 bits); total samples 0 in 7 + 6 files. libFLAC refuses the files
   without STREAMINFO. *Decision 3a:* a file is FLAC only with `fLaC` and STREAMINFO first (RFC 9639 6, 8), as built. *Decision 3b:* a forbidden
   value is a warning and kept; total samples 0 take the last frame (plan Decision 4), as built.
4. **Pictures as Vorbis fields.** *Real files:* none in the library (its 26 files with cover art use PICTURE blocks); in the corpus one file with
   `METADATA_BLOCK_PICTURE` and one with `COVERART` and `COVERARTMIME`. The Xiph wiki (*VorbisComment*, Cover art) calls
   `METADATA_BLOCK_PICTURE` (the base64 of a FLAC PICTURE block, RFC 4648 section 4, "line feeds are not allowed and padding characters ('=') are
   required") "the preferred and recommended way of embedding cover art within VorbisComments" and `COVERART` (the base64 of the image alone)
   "an unofficial, not well supported comment field" (deprecated), without type and description; the MIME type field `COVERARTMIME` is the
   practice of old taggers, the wiki does not name it. *Others:* mutagen lists neither as a picture of a FLAC file. *Decision:* both become
   pictures of the Vorbis comment instance, with an info diagnostic; the field stays an item (key, raw range and position unchanged), of kind
   Picture, so that the picture API addresses it as an APIC frame or an APE cover item. Names are compared case-insensitively.
   `METADATA_BLOCK_PICTURE` is decoded at the analysis and read with the PICTURE codec (type, MIME type, description, `-->` linked); `COVERART`
   is checked only (its decoded size is known without decoding), its MIME type is the `COVERARTMIME` field of the same rank (else empty), its
   type is Other, as the Xiph wiki says for a conversion "in the absence of other information" (the plan suggested front cover "unless
   something says otherwise": the wiki says otherwise). The model keeps the base64 text as the item's payload and the picture's data range,
   with the new transform bit `kTransformBase64` (`AG4_TRANSFORM_BASE64` = 4 in `ag4.h`, the only change of the ABI: a new constant; no struct,
   function or existing value changed) and `value_offset`/`value_size` of the image inside the decoded bytes; `ag4_read_picture`,
   `ag4_read_item_value` and the format detection of `ag4_get_picture_info` read the text again and decode it within `max_tag_size` and
   `max_picture_size`, as for a compressed ID3v2 frame. The base64 is strict (`src/text/base64.cpp`, RFC 4648 section 4, tested with the vectors
   of section 10): the alphabet of table 1 only (no URL-safe alphabet), no whitespace or line break anywhere, the length a multiple of 4, `=`
   only as the last one or two characters, and the pad bits zero (3.5, the canonical encoding). A value that breaks a rule, is empty, or whose
   PICTURE block cannot be read stays a Text item, with a warning. The code serves Ogg (M2.6f).
5. **Bytes behind the last frame, damaged frames.** *Real files:* none in the library; 10 corpus variants with bytes behind the last frame that
   are no tag (zeros, `0x55`, text, a cut frame header) and 6 with a damaged frame (a CRC-8 or CRC-16 that fails in the middle or in the last
   frame, a damaged subframe). *Decision:* as built (plan Decision 5): the exact end is the end of the last frame that walks and whose CRC-16
   holds, the bytes behind it are no audio; without one the range runs to the limit.
6. **Blocks.** *Real files:* none in the library; in the corpus reserved types 7, 100 and 126 (3 files, two written by `metaflac`), a non-zero
   PADDING, three SEEKTABLE blocks, a block past the file. *Decision:* as built: reserved types are opaque leaves with an info diagnostic,
   PADDING is not checked, the first SEEKTABLE counts, a block past the file is clamped and damaged.
7. **Field names outside Picard's map.** *Real files:* in the library `ENCODER` (24 files, FFmpeg's "Lavf..."), `ALBUM ARTIST` and `ENCODED-BY`
   (2 and 1 files), `PERFORMER`, `LYRICIST`, the `*_SORT` names, `COMMENTS`, `URL`, `TIME`, `TDAT` and the
   fillers of the test files. *Decision:* three fallbacks, used only when Picard's name is missing: `YEAR` -> Date and Year (after `DATE`),
   `ALBUM ARTIST` -> AlbumArtist (after `ALBUMARTIST`), `ENCODER` -> Encoder (after `ENCODERSETTINGS` and `ENCODEDBY`); every other name stays
   an item only.
8. **The partition rule of RFC 9639 9.2.7.** libFLAC decodes a residual whose `block size >> partition order` equals the predictor order; the
   RFC says it MUST be larger. *Real files:* none in the library or the corpus (the survey repeats every refused walk with the relaxed rule).
   *Decision:* the strict rule stays.
9. **Frames that change sample rate, channels or bit depth.** *Real files:* `uncommon\01 - changing samplerate` (16, 24, 32 and 48 kHz against
   STREAMINFO's 32 kHz), `uncommon\02 - increasing number of channels` and the identical `FLAC_Increasing_Number_Of_Channels` (1, 2 and 6
   channels, STREAMINFO 1), `uncommon\03 - decreasing number of channels` (4, 2, 1; STREAMINFO 4), `uncommon\04 - changing bitdepth` (8, 16, 24
   bits; STREAMINFO 16), all with total samples 0, and `FLAC_Wrong_Number_of_Channels` (STREAMINFO 5 channels, every frame 1). RFC 9639 9: the
   header carries these values, which "allows these properties to change mid-stream", and "a decoder MAY choose to stop decoding on such a
   change"; only the blocking strategy "MUST NOT change during the audio stream" (9.1). The backward search for the last frame required
   STREAMINFO's channel count, so on `uncommon\02`, `03` and `FLAC_Increasing_Number_Of_Channels` the exact range ended early (47,538 of
   263,297 bytes) and the sample count was a wrong value reported as exact (147,456 instead of 638,856). *Others:* AG3 reports the short counts
   too. *Decision:* the backward search requires the blocking strategy only; the exact end walks the last frame with its own channel
   assignment and bit depth (as `flac_frame_end` always did) and is confirmed by the CRC-16. The first and the last frame are compared with
   STREAMINFO (a header code that refers to STREAMINFO agrees by definition); a difference is one warning "the audio properties change in the
   stream" that names the values; the reported sample rate, channels and bits stay STREAMINFO's; `samples_exact` is false when the first or
   the last frame has another sample rate (the count mixes samples of different rates). No walk over every frame: a change only in the middle
   is not seen. The analysis therefore always looks for the last frame (before: only with total samples 0): one block of 64 KiB at the end in
   the usual case, at most `MaxScanWithoutStructure` (1 MiB) where the end holds no frame.
