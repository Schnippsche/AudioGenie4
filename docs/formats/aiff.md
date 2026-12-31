# AIFF and AIFF-C: how AG4 reads it, and what the real files showed

The reader is `src/formats/aiff_reader.cpp` on the chunk walker `src/formats/riff.cpp` (the big-endian `FORM`), the tag codec
`src/tags/riff_info.cpp` (`read_aiff_text`) and `src/formats/container_tags.cpp`. This document holds the rules that the code follows, with the document each
rule comes from, and the deviations of real files from those documents with the decision of the owner for each. The library holds no
AIFF file: the evidence is the FFmpeg corpus (18 files) and the builder files of the tests. WAV and its relatives: `wav.md`.

## The rules

The documents: Apple, *Audio Interchange File Format: "AIFF", Version 1.3* (January 1989, "AIFF 1.3"); Apple, *Audio Interchange File Format
AIFF-C* (draft of 26 August 1991, "the AIFF-C draft"); both on Electronic Arts' *IFF 85*.

- **Chunks** (IFF 85, AIFF 1.3): an ID of four printable ASCII characters 0x20-0x7E with no blank in front of a printing character, a big-endian
  size (a signed 32-bit `long` in the specification, read unsigned) without the header and the pad byte, a pad byte behind an odd payload. A
  reader skips every chunk it does not know. The `FORM` size that runs past the file is clamped to the file with a warning, and an ID3v1 tag
  in the last 128 bytes of such a file is read, the form ending in front of it (deviation 3 of `wav.md`, owner, 2026-12-30); a chunk that runs
  past the `FORM` is clamped to it and ends the walk; an ID outside the alphabet ends the walk, and the rest is one `Damaged` layout leaf
  "unreadable chunks".
- **`COMM`** (AIFF 1.3): exactly one; 18 bytes: channels, `numSampleFrames`, `sampleSize` (1-32), the sample rate as an IEEE 754 80-bit extended
  number (44,100 Hz = `40 0E AC 44 00 00 00 00 00 00`), rounded to the nearest integer. A rate that is zero, negative, NaN, infinity, a denormal,
  an unnormal or 2^32 and above is `InvalidStructure`. AIFF-C adds `compressionType` (a FOURCC) and `compressionName` (a pstring): 23 bytes at
  least. A second `COMM` is an opaque leaf with a warning; the first counts. No `COMM` is `InvalidStructure`.
- **`SSND`** (AIFF 1.3): at most one; `offset` and `blockSize` (4 bytes each), then `offset` bytes that are no sample frames, then the sound
  data. It is required unless `numSampleFrames` is 0 (`InvalidStructure` otherwise). An `SSND` shorter than 8 bytes is a damaged leaf and
  counts as none; an `offset` behind the sound data gives no range, with a warning. The layout shows the 8-byte header, the `offset` bytes and
  the sound data ("audio") separately.
- **The duration:** "the actual number of sample frames should always be obtained from `numSampleFrames`" (AIFF 1.3): the samples are
  `numSampleFrames`, exact (for `ima4` see deviation 6). A count larger than the sound data holds stays; an info diagnostic says it (in bytes of
  the stored sample size of the compression type).
- **The audio ranges** (plan Decision 8, concept 8): the sound data of `SSND` from `offset` on up to the end of the chunk, clamped where the chunk
  runs past the `FORM`. The digest hashes this range.
- **Bits and bit rate:** plain AIFF and the PCM types: `bits_per_sample` = `sampleSize`, bit rate = rate x channels x bits (0 if it does not fit
  32 bits). The coded types: see deviation 6.
- **AIFF-C** (the draft): `FVER` with the timestamp 0xA2805140 is required (without it, or with another value, the file is read with a warning;
  a wrong `FVER` is a damaged leaf); the types of the draft are `NONE` (uncompressed big-endian PCM), `ACE2`, `ACE8`, `MAC3`, `MAC6`. The model:
  container Aiff, `version` 1 for AIFF and 2 for AIFF-C, `raw_codec_id` = the compression type as a big-endian FOURCC (0 for AIFF).
- **The text chunks** (AIFF 1.3): `NAME`, `AUTH`, `(c) `, `ANNO` (any number), `COMT` (comments with a time stamp, a marker ID and a 16-bit
  count); "pure ASCII", not NUL-terminated, the length is the chunk size. Bytes above 0x7F are decoded with `TextFallback` (the specification
  gives no encoding, so the rule for undeclared encodings applies). At most one `NAME`, `AUTH`, `(c) `, `COMT`, `MARK`, `INST`: a second one is
  an opaque leaf with a warning, the first counts.
  **The AiffText run rule** (as built, Task 7): the text chunks that follow each other in the chunk walk (NAME, AUTH, `(c) `, ANNO, COMT) are one
  `AiffText` tag instance, so that no foreign chunk lies inside the range of a tag. The usual file has one run and one instance; NAME, `ID3 `,
  ANNO give two instances and one `Id3v2InContainer`; a second NAME/AUTH/`(c) `/COMT ends the run. The range of an instance ends with the payload
  of its last chunk; the pad byte stays in the layout leaf of that chunk. A damaged instance marks the leaves of its run damaged.
- **The general fields** (plan Decision 5): NAME Title, AUTH Artist, `(c) ` Copyright, Comment: the first comment of the first `COMT` that has one, in any run, else
  the first non-empty `ANNO` (rule C1 of the writer slice, `aiff-write.md`).
  The priority is ID3v2 (in front or in an `ID3 ` chunk) -> AIFF text -> APE -> ID3v1 -> Lyrics3.
- **Layout leaves, no tag:** `FVER`, `MARK`, `INST`, `MIDI`, `APPL`, `AESD` (understood), every other chunk opaque.

## Deviations

Looked at in the bytes of the 18 corpus files (generated by FFmpeg from three files of the library, outside the repository), compared with what
FFmpeg (ffprobe 8.1), mutagen and AG3 do, and decided by the owner on 2026-10-10. Numbers are those of the plan; 3, 4, 5, 7 and 8 concern WAV
(`wav.md`).

1. **Tags outside the `FORM` chunk.** *Real files:* none in the corpus. *Decision:* as for WAV: the tags in front of the `FORM` are read; the
   trailing tags (ID3v1, APE, Lyrics3) are looked for only in the bytes behind the `FORM` chunk, never inside it; what is no tag stays an opaque
   leaf "data behind the container" with a diagnostic. Ranges and digest do not change.
2. **The `ID3 `/`id3 ` chunk.** *Real files:* registered nowhere; FFmpeg writes it into AIFF (`-write_id3v2 1`), as do iTunes, foobar2000 and
   mutagen; 3 corpus files of AIFF and AIFF-C (`aiff_id3_A.aiff`, `aiff_id3_mutagen_A.aiff`, `aifc_sowt_id3_B.aifc`), read equal to mutagen.
   *Decision:* read as `Id3v2InContainer` with precedence over the AIFF text; a supported deviation; a writer (M4) keeps and updates it.
6. **AIFF-C compression types after the 1991 draft.** *Real files:* Apple's Sound Manager 3, QuickTime and Core Audio added types that the draft
   does not list; they are written by FFmpeg, Logic and SoX. 9 corpus files (`sowt` x3, `fl32`, `fl64`, `ulaw`, `alaw`, `raw `, `ima4`); their
   ranges and MD5 already equaled FFmpeg's packet data. *Others:* FFmpeg's `libavformat/aiffdec.c` with the table `ff_codec_aiff_tags`
   (`libavformat/aiff.c`) maps `NONE`, `twos`, `sowt`, `in24`, `in32`, `raw ` to PCM, `fl32`/`fl64` to float PCM, `ulaw`/`alaw` to G.711 and `ima4`
   to QuickTime IMA ADPCM with 64 samples and 34 bytes per channel per packet (`block_duration` 64, `block_align` 34 x channels); it also knows
   `MAC3`, `MAC6`, `GSM `, `G722`, `G726`, `G728`, `QDMC`, `QDM2`, `Qclp` and a few more as codecs of their own. *Decision:*

   | Compression type | Codec | Bits per sample | Samples |
   |---|---|---|---|
   | `NONE`, `twos`, `sowt`, `in24`, `in32`, `raw ` | Pcm | `sampleSize` | `numSampleFrames` |
   | `fl32`, `FL32` | PcmFloat | 32 | `numSampleFrames` |
   | `fl64`, `FL64` | PcmFloat | 64 | `numSampleFrames` |
   | `ulaw`, `ULAW` | MuLaw | 8 (the stored size; the draft's `sampleSize` is the original one) | `numSampleFrames` |
   | `alaw`, `ALAW` | ALaw | 8 (as above) | `numSampleFrames` |
   | `ima4` | Adpcm | 0 | `numSampleFrames` x 64 (it counts packets of 64 samples, 34 bytes per channel), exact |
   | `ACE2`, `ACE8`, `MAC3`, `MAC6`, unknown | Other | 0 | `numSampleFrames` |

   The bit rate of Pcm, PcmFloat, MuLaw and ALaw is rate x channels x bits (checked, 0 if it does not fit 32 bits); the others keep the sound
   data bytes x 8 x rate / samples. The info diagnostic "numSampleFrames larger than the sound data" uses the stored bytes per sample of the
   type (2 for `sowt`, 4 for `fl32`, 1 for `ulaw`/`alaw`/`raw `) and, for `ima4`, 34 x channels per packet, so it does not fire when the packets
   fill the `SSND` (the corpus file: 13,782 packets x 68 bytes = its `SSND`, 882,048 samples, 20.001 s, equal to ffprobe's `duration_ts`). A
   compression type is not checked against `sampleSize` otherwise. Documented as Apple's extensions after the draft. AIFF-C files without `FVER`
   are read with a warning (the draft requires it).
9. **The filler `    ` (four blanks).** *Real files:* none known (the library has no AIFF file); EA IFF 85 reserves the ID for padding and AIFF 1.3 allows it. *Others:* ffprobe
   skips it; mutagen fails on it in front of `COMM` ("No 'COMM' chunk found") and stops at it when looking for an `ID3 ` chunk. *Decision (A1 of the writer slice, owner,
   2026-11-02):* the chunk walker accepts it in the `FORM` of AIFF and AIFF-C only (`ChunkAlphabet::Aiff`), as an understood leaf "filler"; the RIFF forms and the LIST walk keep
   refusing it, and blanks in a RIFF form stay "no chunks". The writer treats a filler behind a run or an `ID3 ` chunk as room, like `JUNK`.
10. **A NUL inside a text value.** *Real files:* every FFmpeg file with an odd text (`aiffenc.c` zero-pads to an even length inside the size). *Decision (A2, owner, 2026-11-02):* the
   reader cuts `NAME`, `AUTH`, `(c) `, `ANNO` and the comments of `COMT` at the first NUL, as it does for INFO and as FFmpeg does in effect; `raw` stays the whole chunk, so an unchanged chunk
   is copied byte for byte.
