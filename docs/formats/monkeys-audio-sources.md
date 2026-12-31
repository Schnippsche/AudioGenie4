# Monkey's Audio: the sources (read 2026-10-17)

Monkey's Audio (`.ape`, `.apl`) has no standard text. The format is defined by the source of the reference implementation; the rules below
are digested from the two free sources that state the on-disk layout, and from nothing else. Where the sources disagree or are silent, it is
said. Neither the library nor AG3 was consulted.

## Sources

| Source | What it is | Used for |
|---|---|---|
| `MACLib.h`, `APEHeader.h` of Monkey's Audio (Matthew T. Ashland; the copy of the project `monkeys-audio` by Fernando Tarlá Cardoso Lemos, `src/MACLib/`, as in the Haiku tree) | the reference implementation's headers; the file layout comment, `APE_DESCRIPTOR`, `APE_HEADER`, `APE_HEADER_OLD`, the format flags, the compression levels | the structures and their meaning (normative) |
| `libavformat/ape.c` of FFmpeg (`master`, read 2026-10-17) | an independent demuxer | the reading order of the fields, the old header (before 3.98), the version range, how frames and the duration are derived (a second reading of the same structures) |
| the Monkey's Audio APE tag | see `docs/formats/ape.md` | the tag at the end (APEv1/APEv2) is already implemented by M2.3 |

## The layout (versions 3.98 and later, "the new format")

```
[junk]            any bytes before the descriptor (typically an ID3v2 tag)
APE_DESCRIPTOR    52 bytes or nDescriptorBytes
APE_HEADER        24 bytes (nHeaderBytes)
SEEK TABLE        nSeekTableBytes: uint32 little-endian offsets of the frames
HEADER DATA       nHeaderDataBytes: the WAV header of the original file (optional)
APE FRAMES        nAPEFrameDataBytes (+ nAPEFrameDataBytesHigh << 32): the compressed audio
TERMINATING DATA  nTerminatingDataBytes: the data behind the audio of the original file (optional)
[TAG]             APEv2 (or APEv1), ID3v1 behind it
```

All integers are little endian. `APE_DESCRIPTOR` (52 bytes, FFmpeg's `descriptorlength > 52` skip is the room for later expansion):

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `cID` = `MAC ` |
| 4 | 2 | `nVersion` = version x 1000 (3.99 = 3990) |
| 6 | 2 | padding (FFmpeg `padding1`; the reference struct has the field order `cID`, `nVersion`, then `nDescriptorBytes`, so the 2 bytes keep the following 32-bit fields aligned; value ignored) |
| 8 | 4 | `nDescriptorBytes`: the size of the descriptor (allows later expansion) |
| 12 | 4 | `nHeaderBytes`: the size of `APE_HEADER` |
| 16 | 4 | `nSeekTableBytes` |
| 20 | 4 | `nHeaderDataBytes` |
| 24 | 4 | `nAPEFrameDataBytes` (low 32 bits) |
| 28 | 4 | `nAPEFrameDataBytesHigh` |
| 32 | 4 | `nTerminatingDataBytes` (not including the tag) |
| 36 | 16 | `cFileMD5` (see below) |

`APE_HEADER` (24 bytes), right behind the descriptor (at `nDescriptorBytes`):

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | `nCompressionLevel`: 1000 fast, 2000 normal, 3000 high, 4000 extra high, 5000 insane (`COMPRESSION_LEVEL_*`) |
| 2 | 2 | `nFormatFlags` |
| 4 | 4 | `nBlocksPerFrame` |
| 8 | 4 | `nFinalFrameBlocks` |
| 12 | 4 | `nTotalFrames` |
| 16 | 2 | `nBitsPerSample` (typically 16) |
| 18 | 2 | `nChannels` |
| 20 | 4 | `nSampleRate` |

Facts stated by the sources:

- A block is one sample of every channel; the duration in samples per channel is `(nTotalFrames - 1) * nBlocksPerFrame + nFinalFrameBlocks`
  (FFmpeg `total_blocks`; the header says "the number of samples in the final frame" in the old header, "blocks" in the new one). Zero frames: no
  audio (FFmpeg refuses: "No frames in the file").
- The seek table is an array of `uint32` offsets from the start of the file (without the junk: FFmpeg adds the junk length) of every frame; its
  length in entries should be at least `nTotalFrames` (FFmpeg refuses fewer). "May become delta values someday."
- The MD5 is computed out of order (the header is written last): first from the end of the seek table to the end of the terminating data, then
  from the end of the descriptor to the end of the seek table. It does **not** cover the descriptor itself and not the tag.
- The junk before the descriptor "may not be supported in the future"; the project asks to use the APE tag for all metadata.
- The format flags (new header): `MAC_FORMAT_FLAG_8_BIT` 1, `_CRC` 2, `_HAS_PEAK_LEVEL` 4, `_24_BIT` 8, `_HAS_SEEK_ELEMENTS` 16,
  `_CREATE_WAV_HEADER` 32. All six are marked obsolete; in files of 3.98 and later the bits per sample are in `nBitsPerSample`.

## The old format (versions before 3.98: 3.80 to 3.97)

`APE_HEADER_OLD`, 32 bytes at the start of the file (junk first), no descriptor:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `cID` = `MAC ` |
| 4 | 2 | `nVersion` |
| 6 | 2 | `nCompressionLevel` |
| 8 | 2 | `nFormatFlags` |
| 10 | 2 | `nChannels` |
| 12 | 4 | `nSampleRate` |
| 16 | 4 | `nHeaderBytes`: the WAV header of the original file after the MAC header |
| 20 | 4 | `nTerminatingBytes`: the data behind the audio |
| 24 | 4 | `nTotalFrames` |
| 28 | 4 | `nFinalFrameBlocks` |

Then, as FFmpeg reads them: with `HAS_PEAK_LEVEL` a `uint32` peak level; with `HAS_SEEK_ELEMENTS` a `uint32` number of seek entries (else the seek
table has `nTotalFrames` entries); the WAV header (`nHeaderBytes`, absent when `CREATE_WAV_HEADER` is set); the seek table; for versions below
3.81 (3810) a bit table of one byte per frame after the seek table, and the first frame starts `nTotalFrames` bytes later. The bits per sample are
8 (flag 1), 24 (flag 8) or 16. `nBlocksPerFrame` is not stored: 73728 x 4 for versions from 3.95, 73728 for 3.90 and later (and for 3.80 to 3.89
with a compression level of 4000 or more), else 9216.

FFmpeg accepts versions 3800 to 3990 (`APE_MIN_VERSION`, `APE_MAX_VERSION`); the source of the reference implementation does not state a range.

## The tag

The APE tag (APEv2, rarely APEv1) and an ID3v1 behind it are found by the tag extents of M2.3 (`docs/formats/ape.md`); they are not part of the
audio. Monkey's Audio files also occur with an ID3v2 tag in front ("junk"), which the layout comment above allows.

## What the sources do not say (decisions for the owner)

1. **The audio range.** Concept chapter 8 (`Monkey's Audio ... everything between the tags at the start and the tags at the end, including
   descriptors and seek tables`) is decided; the descriptor sizes give the same range in a new-format file as a cross-check: from the
   descriptor to the end of the terminating data.
2. **The version range** to accept (3.80 to 3.99 as FFmpeg, or all that parse).
3. **The duration** of a file whose header counts disagree with its size (there is no packet walk; the header is trusted as for the other
   containers, `samples_exact` false?).
4. **Which of the fields in `Properties`** an APE has: sample rate, channels, bits per sample, duration, the compression level as the
   "profile"; the bit rate from the frame data size and the duration.
