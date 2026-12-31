# WAV (RIFF/WAVE, RIFX, RF64, BW64): how AG4 reads it, and what the real files showed

The reader is `src/formats/wav_reader.cpp` on the chunk walker `src/formats/riff.cpp`, the `fmt ` parser `src/formats/wav_format.cpp` and the tag
codecs `src/tags/riff_info.cpp`, `src/tags/riff_bwf.cpp`. This document
holds the rules that the code follows, with the document each rule comes from, and the deviations of real files from those documents with the
decision of the owner for each. The readers follow the published specifications first; what real files do differently was examined
afterwards, one case at a time (owner, 2026-10-10). AIFF has its own document: `aiff.md`. Writing (INFO, the `id3 ` chunk, the tags around the form, the sizes; M4 second slice) is in `wav-write.md`.

## The rules

The documents: *Multimedia Programming Interface and Data Specifications 1.0* (IBM/Microsoft, August 1991, "RIFF 1.0"); *Multimedia Standards
Update 3.0* (Microsoft, April 1994, "the 1994 update"); `WAVEFORMATEXTENSIBLE` (Microsoft Learn, `mmreg.h`); EBU Tech 3285 v2 (2011, `bext`);
EBU Tech 3306 v1.1 (2009, RF64); ITU-R BS.2088-2 (11/2025, BW64); AES46-2002 (`cart`).

- **Chunks** (RIFF 1.0): an ID of four bytes, a 32-bit size without the header and without the pad byte, a pad byte behind an odd payload
  (counted from the chunk), and a reader skips every chunk it does not know. RIFF is little endian; RIFX is the same with big-endian integers
  (deviation 5); RF64 and BW64 are RIFF with the ID `RF64`/`BW64` and the rules below. The walk is bounded: more than `max_items_per_tag` chunks
  is `LimitExceeded`; a size that runs past its container is clamped to it and ends the walk behind that chunk, with a warning; fewer than 8
  bytes, or an ID outside the alphabet (deviation 8), end the walk and the rest of the container is one `Damaged` layout leaf "unreadable
  chunks" with a warning. 1 MB of zeros behind the chunks cost one read of 8 bytes (AG3's lesson L11).
- **The WAVE form** (RIFF 1.0): `fmt ` and the wave data are mandatory and `fmt ` comes before the data; the wave data are one `data` chunk or a
  `LIST/wavl` of `data` and `slnt` chunks (silence: a sample count and no bytes). A missing `fmt `, missing wave data or wave data in front of
  `fmt ` is `InvalidStructure`. A second `fmt `, `data`, `fact` or `wavl` is a layout leaf with a warning and the first one counts (the
  specification has no rule for them).
- **`fmt `** (RIFF 1.0, 1994 update): the 14 common fields and `wBitsPerSample` for PCM; WAVEFORMATEX adds `cbSize` and the extra bytes (a
  `cbSize` that runs past the chunk ignores the extension and keeps the common fields; unknown bytes at the end are ignored). PCM of 1-8 bits is
  unsigned, 9 and more bits signed. `WAVE_FORMAT_EXTENSIBLE` (0xFFFE): `wValidBitsPerSample` (the model's bits per sample for uncompressed
  formats), `dwChannelMask` (the speaker positions, `speaker_mask`), and the sub-format GUID whose first two bytes are the format tag for the
  `KSDATAFORMAT_SUBTYPE_*` family `xxxxxxxx-0000-0010-8000-00AA00389B71`. The codecs: 1 Pcm, 3 PcmFloat, 6 ALaw, 7 MuLaw, 2 and 0x11 Adpcm, 0x55
  Mp3, 0x50 from `fwHeadLayer` of `MPEG1WAVEFORMAT` (1 Mp1, 2 Mp2, 4 Mp3, several bits or none Other), 0x2000 Ac3, 0x0161-0x0163 WMA, else
  Other. `raw_codec_id` is the stored format tag.
- **The duration** (plan Decision 7): PCM, float, A-law and mu-law, also as sub-formats of `WAVE_FORMAT_EXTENSIBLE`: data bytes / `wBlockAlign`
  (RIFF 1.0), exact; with `LIST/wavl` the bytes of all `data` chunks plus the samples of the `slnt` chunks. A `fact` chunk of such a file is
  ignored and checked: a different value is an info diagnostic (RIFF 1.0 does not need `fact` for PCM). Other formats: the `fact` sample count
  (RIFF 1.0 and the 1994 update require it), exact; without `fact` the samples are 0, `samples_exact` is false and a warning says that the
  required chunk is missing. For MPEG data deviation 4 decides. A block alignment of 0 gives an unknown length.
- **The audio ranges** (plan Decision 8, concept 8): the payload of the `data` chunk, or of every `data` chunk of a `wavl` list in order (`slnt`
  has no bytes); RF64 and BW64 with the `ds64` size. Clamped where the chunk runs past its container or the file (concept L3), with a warning.
  The pad byte is not payload. The digest hashes these ranges.
- **RF64 and BW64** (EBU Tech 3306, ITU-R BS.2088): `ds64` is the first chunk behind the header (RIFF size, `data` size, sample count (RF64) or
  a dummy (BW64), table length, the table of 64-bit sizes of other chunks); a 32-bit size of 0xFFFFFFFF means "take the 64-bit value" (RIFF size,
  `data` size, the `fact` sample count, table entries), any other value is used as it is. BW64 has its own container value (owner,
  2026-10-10) and is read by the same code. Without `ds64` the -1 sizes are clamped to the container with a warning. A 4 GiB + 2 bytes `data`
  chunk is tested over a sparse source without allocating it.
- **`LIST/INFO`** (RIFF 1.0, 1994 update): every subchunk is a NUL-terminated string (ZSTR; a value without NUL is read up to the end of the
  subchunk). The registered IDs: IARL, IART, ICMS, ICMT, ICOP, ICRD, ICRP, IDIM, IDPI, IENG, IGNR, IKEY, ILGT, IMED, INAM, IPLT, IPRD, ISBJ, ISFT,
  ISHP, ISRC, ISRF, ITCH; 1994: ISMP, IDIT. **ISRC is the source (the supplier), not the International Standard Recording Code.** INFO has no
  track number. One tag instance (`RiffInfo`) per list, one text item per subchunk, key = its ID.
- **`CSET`** (RIFF 1.0): the code page of the INFO text, wherever the chunk lies in the form (before or after the list): 0 and 28591 ISO 8859-1,
  1252 Windows-1252, 65001 UTF-8; any other code page reads as ISO 8859-1 with a diagnostic that names it. Without `CSET`: ISO 8859-1.
  `TextFallback` is not used for INFO (owner, 2026-10-10).
- **The general fields** (plan Decision 5): INAM Title, IART Artist, IPRD Album (the product the file was made for), ICRD Date and Year (its
  first four characters), IGNR Genre, ICMT Comment, ICOP Copyright, ISFT Encoder; no Track; ISRC gives no Isrc. The priority is ID3v2 (in front
  or in an `id3 ` chunk) -> INFO -> APE -> ID3v1 -> Lyrics3.
- **`bext`, `cart`, `DISP`** (EBU Tech 3285, AES46, the 1994 update): native items only, no general field. `bext`: Description, Originator,
  OriginatorReference, OriginationDate, OriginationTime, TimeReference, Version, the UMID (Version 1 and up), the five loudness values
  (Version 2), CodingHistory; `cart`: the fixed fields up to TagText; `DISP` type 1 (CF_TEXT) as text, other types one opaque item. A chunk
  shorter than its layout is read up to its end.
- **Layout leaves, no tag:** `LIST/adtl`, `cue `, `plst`, `smpl`, `inst`, `axml`, `bxml`, `sxml`, `chna`, `iXML`, `JUNK`, `PAD `, `CSET`, `_PMX`
  (understood where a document above defines them, opaque otherwise).

## Deviations

Each deviation was looked at in the bytes of real files (a music library and files written by FFmpeg), compared
with what FFmpeg (ffprobe 8.1), mutagen and AG3 3.1.0 do, and decided by the owner on 2026-10-10. Numbers 1-8 are those of the plan; 6 concerns
AIFF only (`aiff.md`).

1. **Tags outside the RIFF chunk.** *Real files:* 17 files of the library (`.mp3` files that are ID3v2 + RIFF/WAVE with MPEG Layer III data)
   have the ID3v2 tag in front of the RIFF chunk; 13 have an ID3v1 tag behind it (the RIFF size ends in front of it), one of them also a
   Lyrics3 v2 tag. The specification knows only the RIFF chunk. *Others:* ffprobe needs `-skip_initial_bytes` to read past the leading tag
   (FFmpeg's WAV demuxer does not skip it); AG3 treats these files as MP3 and finds the tags. *Decision:* the tags in front are read; behind the
   container the trailing tags (ID3v1, APE, Lyrics3) are looked for, only in the bytes behind the RIFF chunk and never inside it, with the logic
   of the MP3 files; they enter the fields with the usual priority; what is no tag stays an opaque leaf with a diagnostic. Ranges and digest do
   not change.
2. **The `id3 `/`ID3 ` chunk.** *Real files:* registered nowhere; written by FFmpeg (`-write_id3v2 1`), iTunes, foobar2000, mutagen; 5 corpus
   files (2 WAV from mutagen, 3 AIFF/AIFF-C), all read equal to mutagen. *Decision:* read as `Id3v2InContainer` with precedence over INFO; a
   supported deviation; a writer (M4) keeps and updates it.
3. **Sizes that do not fit.** *Real files:* one file of the library: the RIFF size and the `data` size are 3,558 bytes past the
   end of a truncated file and there is no ID3v1 tag; no streamed file (size 0 or 0xFFFFFFFF in a RIFF file) in the library or the corpus.
   *Others:* the MD5 of AG4's clamped range equals the MD5 of FFmpeg's packet data. *Decision:* a size past its container or the file is
   clamped with a warning (concept L3); a `data` size of 0 stays an empty chunk as the specification says (no streaming rule) until a real
   file shows otherwise; 0xFFFFFFFF means "ds64" only in RF64/BW64. *Added 2026-12-30 (owner):* three real files (MP3 frames in WAVE, cut, then
   tagged by a program that took them for MP3 files) have an ID3v1 tag in their last 128 bytes, inside the size the RIFF chunk declares (it runs
   1,093, 5,602 and 134,008 bytes past the end); for one of them it is the only tag, and seven other libraries show it. When the RIFF size runs past the end of the file, such a tag is read and the form and its audio end in front of it, unless a
   chunk that lies in the file whole claims the bytes (`id3v1_of_cut_form`). Only the ID3v1 tag; the same holds for AIFF (`aiff.md`); such a file is still not written.
4. **`fact` that does not match the data.** *Real files:* 5 of the 17 MP3-in-WAV files have a `fact` about four times the samples, the bytes
   of the decoded 16-bit stereo PCM (one file: 34,045,200 against 7,390 frames x 1,152 = 8,513,280); 12 more differ by 8-226 ms.
   *Others:* AG3 reads the frames inside as an MP3 file; ffprobe's duration is derived from the packets. *Decision:* for MPEG data (format tags
   0x0050 and 0x0055) the properties come from the MPEG frames inside the `data` chunk with the rules of an MP3 file (`read_mpeg_stream`: duration,
   version, layer, VBR, LAME delay and padding, `ExactFrameScan`); `fact` is only a cross-check (a diagnostic when it differs by more than one
   frame). Audio ranges and digest stay the `data` payload. Other compressed formats keep `fact`. A CBR file without a Xing/Info header is
   estimated from the size, so `samples_exact` is false for such MP3-in-WAV files, as for MP3 files.
5. **RIFX/WAVE.** *Real files:* none in the library or the corpus; RIFF 1.0 says "No RIFX form types are currently defined"; written by old Mac
   and SGI tools. *Others:* FFmpeg cannot write it, ffprobe reads it. *Decision:* read as RIFF with big-endian integers, the three integer
   fields of the extensible sub-format GUID big endian too (an assumption); a supported deviation.
7. **INFO in practice.** *Real files:* the 24 files of the library hold ICRD, ISFT and IENG; two have a stray byte behind the NUL (read
   correctly up to the NUL); none has `CSET`, a byte above 0x7F, ITRK/IPRT or a missing NUL. *Others:* ITRK and IPRT are written and read by FFmpeg and
   other tools; texts in UTF-8 or Windows-1252 without `CSET` exist. *Decision:* the specification stays (no track from INFO, ISO 8859-1 without
   `CSET`); the practice listed here is to be decided when real files show it. *Superseded on 2026-12-26* ([tag-spec-audit.md](tag-spec-audit.md), A3, B1, B2): the
   track is read from `IPRT` or `ITRK`, and valid UTF-8 is read as UTF-8.
8. **Chunk IDs, repeated chunks, `data` in front of `fmt `.** *Real files:* none in the library or the corpus; but Adobe's XMP specification
   (part 3) stores XMP in WAV as the chunk `_PMX`, which the alphabet of RIFF 1.0 (alphanumerics) refuses, so a file with its `data` chunk behind
   `_PMX` would have been refused. *Decision:* the RIFF forms read chunk IDs with the IFF alphabet (printable ASCII 0x20-0x7E, no blank in front
   of a printing character; NUL, control bytes, 0x7F and bytes above 0x7E still end the walk), also in the subchunk walk of `LIST/INFO` and
   `LIST/wavl`, so an INFO subchunk like `I_AB` is read; `ChunkAlphabet::Riff` stays in `riff.cpp` with its tests as the documentation of the
   specification, but no reader uses it. `_PMX` is an understood layout leaf (XMP; no tag until there is an XMP codec). A second `fmt `/`data`
   (the first counts, with a warning) and `data` in front of `fmt ` (`InvalidStructure`) stay as built.
