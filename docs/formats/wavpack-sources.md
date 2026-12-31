# WavPack: the sources (read 2026-10-19)

WavPack (`.wv`) has a published format description by its author. The rules below are digested from it and from two independent readings of
the same structures. Where the sources disagree or are silent, it is said. Neither the library nor AG3 was consulted.

## Sources

| Source | What it is | Used for |
|---|---|---|
| "WavPack 4 & 5 Binary File / Block Format", David Bryant, 12 April 2020 (`wavpack.com/WavPack5FileFormat.pdf`, 6 pages) | the author's description of the block header, the flags, the metadata sub-blocks and the tags | the structures and their meaning (normative) |
| `include/wavpack.h` and `src/common_utils.c` of the reference library (dbry/WavPack, BSD licence) | the flag and id constants, the version limits, the table of standard sample rates | the constants; the sample rate table (the PDF names "one of 15 standard rates" but does not list them) |
| `libavformat/wvdec.c` and `wv.c` of FFmpeg (`master`, read 2026-10-19) | an independent demuxer | the probe, how format and duration are derived, the optional sub-blocks it reads (`0x0d`, `0x0e`, `0x27`), the tags |
| the APE tag and ID3v1 | see `docs/formats/ape.md`, `docs/formats/id3v1-lyrics3.md` | the tags at the end are already implemented (M2.3) |

## The layout

A file is a series of blocks. Tags and other data may sit before, between or after the blocks and are ignored for unpacking. "The first block
containing audio determines the format of the entire file." There is no seek table. A block holds up to 131072 samples (a sample is one
value of every channel); the whole block is at most 1 MB ("arbitrary"). Blocks are independent and mono or stereo; multichannel data is
split into a sequence of mono and stereo blocks that repeat, flagged INITIAL and FINAL (a mono or stereo file has both set in every block).
Correction files (`.wvc`) have the same structure and are not part of this reader.

## The block header (32 bytes, little endian)

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `ckID` = `wvpk` |
| 4 | 4 | `ckSize`: the size of the whole block minus 8 |
| 8 | 2 | `version`: 0x402 to 0x410 are valid for decode |
| 10 | 1 | `block_index_u8`: bits 32-39 of the block index (version 5) |
| 11 | 1 | `total_samples_u8`: bits 32-39 of the total samples (version 5) |
| 12 | 4 | `total_samples`: low 32 bits, for the whole file; valid only if `block_index` is 0 |
| 16 | 4 | `block_index`: low 32 bits of the index of the block's first sample |
| 20 | 4 | `block_samples`: samples in this block; 0 = a block without audio |
| 24 | 4 | `flags` |
| 28 | 4 | `crc` of the decoded data |

FFmpeg reads the same offsets and does not use the upper bytes (it keeps 32 bits) and does not check the version in the header parse; its
probe wants `ckSize` between 24 and its block limit and a version in 0x402-0x410 at offset 8 (`wv_probe`); `ff_wv_parse_header` demands
`ckSize >= 24` and subtracts 24 (the header without the 8 bytes already counted) to get the size of the payload. `ckSize + 8` is the length
of the block in the file.

## The flags

| Bits | Meaning |
|---|---|
| 1-0 | bytes per sample: 0 = 1 (1-8 bits), 1 = 2 (9-16), 2 = 3 (15-24 in the PDF; the ranges overlap, the bytes are what counts), 3 = 4 (25-32) |
| 2 | 1 = mono output |
| 3 | 1 = hybrid (lossy), 0 = lossless |
| 4 | joint stereo |
| 5 | cross-channel decorrelation |
| 6 | hybrid noise shaping |
| 7 | floating point data |
| 8 | extended size integers (> 24 bit) or shifted integers |
| 9 | hybrid parameters control bitrate |
| 10 | hybrid noise balanced between channels |
| 11 | initial block in a sequence |
| 12 | final block in a sequence |
| 17-13 | left shift after decode (0-31) |
| 22-18 | maximum magnitude of the decoded data (bits minus 1) |
| 26-23 | sample rate: an index into the table below; 15 (1111) = unknown/custom |
| 27 | reserved, ignored if set |
| 28 | the block has a checksum in its last 2 or 4 bytes (version 5) |
| 29 | IIR for negative hybrid noise shaping |
| 30 | false stereo: the data is mono, the output stereo |
| 31 | DSD audio (version 5) |

Sample rate table (`sample_rates`, index 0-14): 6000, 8000, 9600, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200,
96000, 192000. FFmpeg's table has the same 15 entries and a 16th, unknown. For DSD, FFmpeg's source multiplies the rate by 4 for the flag alone
(ffprobe 8.1 gives table x 4 without `0x0e` and table x `1 << shift` with it, no x 4); the reference library stores `1 << shift` of the first data byte of `0x0e` (0 to 31, stream 0 only) as
`dsd_multiplier` and does not apply the factor 4; its public `WavpackGetSampleRate` (`src/common_utils.c`) returns `config.sample_rate *
dsd_multiplier`, "the 'byte' rate that's used for seeking, duration, etc." (`WavpackGetNativeSampleRate` is that times 8). AG4 takes the same
product (owner, 2026-10-22, after the corpus file `c0_cli_dsd64.wv`: header 88200, shift 2, 0.50 s; the header rate alone gave a duration 4x too
long), 0 above 4294967295, and reports the multiplier as `rate_multiplier` (M2.6f). The sub-block `0x27` has 3 or 4 bytes in the reference library (little
endian; this digest first said 3).

## The metadata sub-blocks

After the 32 bytes, up to the end of the block:

```
uint8  id        0x3f unique id, 0x20 optional (a decoder skips what it does not know), 0x40 odd: the data length is one less, 0x80 large
uint8  ws        small: the data size in 16-bit words
  or
uint8  ws[3]     large: the data size in words, little endian (24 bits)
uint16 data[ws]  padded to an even number of bytes
```

A sub-block is 2 bytes plus the data and always has an even length. With the odd bit the real data length is `ws * 2 - 1`.

| Id | Meaning |
|---|---|
| 0x00 | dummy (padding) |
| 0x01 | encoder info (reference library; not in the PDF) |
| 0x02-0x09 | decorrelation terms, weights, samples; entropy variables; hybrid profile; shaping weights; float info; int32 info |
| 0x0a, 0x0b, 0x0c | the bitstream (wv), the correction bitstream (wvc), the extended bitstream (floats and integers > 24 bits) |
| 0x0d | channel info: the channel count and the channel mask |
| 0x0e | compressed DSD audio (version 5) |
| 0x21, 0x22 | RIFF header and trailer of the original `.wav` |
| 0x23, 0x24 | alternate header and trailer (version 5; non-wav files) |
| 0x25 | config block (encoding details, for information) |
| 0x26 | 16-byte MD5 of the raw audio |
| 0x27 | non-standard sample rate (FFmpeg: a 24-bit little-endian value) |
| 0x28 | target file name extension |
| 0x29 | 16-byte MD5 for the non-wav case |
| 0x2a | new config block (file type, non-wav formats) |
| 0x2b | channel identities |
| 0x2f | block checksum, 2 or 4 bytes (version 5) |

Unlisted ids are reserved. The PDF does not give the layout of 0x0d, 0x27 and 0x2a. 0x0d is defined by `read_channel_info` of the reference
library (`src/open_utils.c`, read 2026-10-19; checked against FFmpeg's reading): the data length (after the odd bit) must be 1 to 7 bytes.
Sizes 1 to 5 (old form): byte 0 is the channel count (stored as is), the remaining `size - 1` bytes are the channel mask, little endian (size 1:
no mask). Sizes 6 and 7 (new form, 5.0): the count is `(b0 | (b2 & 0x0f) << 8) + 1`, the number of streams is
`(b1 | (b2 & 0xf0) << 4) + 1`, the mask is bytes 3 to 5, and byte 6 as bits 24 to 31 when the size is 7. The library rejects the block when the
count exceeds twice the number of streams or when the mask has more bits set than there are channels. (An earlier version of this digest, after
FFmpeg's `wvdec.c` alone, said "the mask in `size - 2` bytes" and put the high count bits in sizes 4 and 5; that was wrong.)

## Facts stated by the sources

- The duration is `total_samples` of the first audio block (`block_index` 0), divided by the sample rate. 40 bits wide in version 5 (the upper 8
  bits in the header byte 11). A low part of all ones means "unknown" (FFmpeg: `0xFFFFFFFF`; the PDF says -1 in the struct comment and "1" in
  the prose about pipes; the two statements differ and the reference library returns the stored value or -1). The decoder then seeks to the end
  to find the real length; a file cut from a longer one starts with a block whose `block_index` is not 0 and its length is unknown as well.
  A streamed file ignores both fields in every block.
- A block with `block_samples` = 0 carries no audio (metadata only, typical at the start and end of a file); FFmpeg skips such blocks to
  find the first one with samples.
- The format (bits per sample, integer or float, rate, channel count and layout) is fixed by the first audio block. Lossless or hybrid, the
  hybrid bitrate and the speed may change.
- Channel count: 1 or 2 from the mono flag; more than 2 only through several blocks (INITIAL ... FINAL) and the `0x0d` channel info.
  FFmpeg takes the count and mask from that sub-block when the block sequence is not a single INITIAL+FINAL block.
- Bits per sample: `((flags & 3) + 1) * 8`; the shift (bits 13-17) and the magnitude (bits 18-22) say how many of them are significant.
  Float data (flag 7) is 32 bits. DSD has no bit depth in this sense.
- Tags: ID3v1 and APEv2 at the end of the file, ID3v1 last; both outside the blocks. FFmpeg reads the APE tag first and the ID3v1 only if the
  APE tag gave nothing, and stops reading blocks at the start of the APE tag.
- Versions 0x402-0x410 are decodable (4.x and 5.x). Earlier versions (up to 3.x) use another format with a different header and are not
  covered by the format description.

## Not stated (to decide with the owner after the corpus run)

- What a reader does with a `ckSize` that reaches past the end of the file, a block without `wvpk`, junk between blocks (the PDF allows tags
  and "other information" between blocks, without saying how to find the next block).
- The cap for the size of a block (the PDF: 1 MB, "arbitrary"; FFmpeg: its own block limit) and for the sub-block walk.
- What the audio data is for the digest (the bitstream sub-blocks of all blocks, or the blocks as a whole including the header); the
  reference does not define "the audio data alone" and the concept (chapter 8) says what the digest covers.
- Whether the duration comes from the header or from the sum of the blocks (M2.6e: from the header, not exact).
