# TTA: the sources (read 2026-10-23)

True Audio (`.tta`) has a published format description by its authors and a reference library. The rules below are digested from them and
from one independent demuxer. Where the sources disagree or are silent, it is said. Neither the library nor AG3 was consulted.

## Sources

| Source | What it is | Used for |
|---|---|---|
| "TTA Format Description" (`tta.sourceforge.net/en/tta-format-description/`) | the authors' description of the TTA1 header, seek table, frame layout and the TTA2 draft | the structures and their meaning (normative) |
| `libtta.h` and `libtta.c` of the reference library (gchudov/libtta, LGPL; read 2026-10-23) | the format values, the limits, the CRC definition, the frame length, how header, seek table and frames are checked | the constants, the CRC-32 (the description names no polynomial), the frame length |
| `libavformat/tta.c` of FFmpeg (`master`, read 2026-10-23) | an independent demuxer | the probe, the derived values, the tags |
| the write-up "libtta seek table count overflow oob write" (hackmd.io/@haindpwn) | an advisory on libtta's header handling | which header fields the reference library does *not* check (to be checked by this reader) |
| the APE tag, ID3v1 and ID3v2 | see `docs/formats/ape.md`, `docs/formats/id3v1-lyrics3.md`, `docs/formats/id3v2.md` | the tags at the start and the end are already implemented (M2.3) |

Read on 2026-12-27: the FFmpeg decoder (`libavcodec/tta.c`), the TTA code of TagLib and mutagen, the pages of Hydrogenaudio and the Mp3tag forum; FFmpeg 8.1 and mutagen 1.48
were tried on generated files (`tools/check/tta_reference.py --selftest`).

## The layout (TTA1)

A file is, in this order: optional ID3v2 tag, the 22-byte header, the seek table, the frames; then optional APEv2 / ID3v1 tags. All
numbers are little endian.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | signature `TTA1` |
| 4 | 2 | audio format: 1 = simple, 2 = encrypted (`TTA_FORMAT_SIMPLE`, `TTA_FORMAT_ENCRYPTED`; the description names no values) |
| 6 | 2 | number of channels |
| 8 | 2 | bits per sample |
| 10 | 4 | sample rate |
| 14 | 4 | data length in samples (per channel) |
| 18 | 4 | CRC-32 of bytes 0-17 |

Both libtta and FFmpeg read the same offsets. FFmpeg's probe wants format 1 or 2 and channels, bits and sample rate greater than 0.

### The CRC-32

The description says only "CRC32 block footer". libtta: the table `crc32_table[256]` starts `0x00000000, 0x77073096, 0xee0e612c, 0x990951ba`
and holds `0xedb88320` at index 0x80, that is the reflected IEEE 802.3 polynomial (the table is the evidence; the polynomial is not named
in the source). The register starts at `0xFFFFFFFF`, every byte updates it with `crc = table[(crc ^ b) & 0xff] ^ (crc >> 8)`, and the
result is `crc ^ 0xFFFFFFFF`, as in zlib. FFmpeg agrees (`av_crc` with `UINT32_MAX` initial value, `^ UINT32_MAX`). The reference check
value is the one of zlib: CRC-32 of `123456789` is `0xCBF43926`.

### The frame length and the frame count

- The standard frame length is `256 * sample_rate / 245` samples (integer division; the description gives the factor as the "frame time"
  1.04489795918367346939 s). The description's remark that the length is "a multiple of 576" is not true of this formula and is not used.
- `last_frame_length = samples mod frame_length`; if that is 0 it is `frame_length` (FFmpeg). The frame count is `samples / frame_length`,
  plus 1 if the remainder is not 0 (libtta, FFmpeg). The last frame is the only short one.
- The sample rate times 256 overflows 32 bits above 16 777 215 Hz; libtta does not check it (see below). FFmpeg limits the rate to
  1 000 000 Hz.

### The seek table

Directly after the header: one `u32` per frame (the size of the frame in bytes, including its CRC), then a `u32` CRC-32 of the table.
"The number of seek points must equal the number of frames." The data starts at `22 + 4 * frames + 4`. A frame starts where the previous
one ends. "A file with a corrupted seek table can still be decoded, but only in 'unseekable' mode": libtta disables seeking when the table
CRC fails and goes on; FFmpeg checks the table CRC only when asked (`AV_EF_CRCCHECK`) and fails when the file ends inside the table.

### The frames

Each frame is the bit stream followed by a `u32` CRC-32 over the frame's bytes (the CRC is part of the size in the seek table). The
bit stream is not needed by this reader (no decoding; the digest is over the bytes). A frame with a failed CRC is silenced by libtta.

### Duration and format values

Duration is `samples / sample_rate` (FFmpeg: `duration = nb_samples` in time base `1 / sample_rate`).

## Limits and what the sources do not agree on

| Value | libtta | FFmpeg demuxer | Note |
|---|---|---|---|
| format | at most 2 (`format > 2` is an error; 0 passes the check) | 1 or 2 in the probe, not checked in the header read | 2 = encrypted, needs a password; the audio cannot be decoded |
| channels | at most 6 (`MAX_NCH`); 0 not rejected | greater than 0; the decoder takes 1 to 16 | |
| bits per sample | 16 to 24 (`MIN_BPS`, `MAX_BPS`) | greater than 0; the decoder takes 8, 16 and 24 | FFmpeg writes files of 8 bits too |
| sample rate | not checked | 1 to 1 000 000 | 0 gives a division by zero in libtta |
| samples | not checked | greater than 0 | |
| header CRC | checked; failure is an error | checked on request, which the `ffmpeg` program makes: it refuses the file | |
| seek table CRC | checked; failure disables seeking | as the header CRC | |

The advisory (libtta up to 2.3) names what the reference library leaves unchecked: `sps = 0` (frame length 0, division by zero),
`256 * sps` wrapping, `nch = 0`, and a frame count of up to 4 294 967 295 (with `sps = 1`) that drives an allocation of
`frames * 8` bytes. A reader must bound the frame count by the bytes that are actually in the file (the seek table cannot be longer than
the file) before it allocates anything. The advisory's CVE numbers were not verified.

## Tags and the region of the audio

TTA supports ID3v1, ID3v2 and APEv2 (description; FFmpeg reads ID3v1, ID3v2 and APEv2 when seekable). libtta skips an ID3v2 tag at the
start by its synchsafe size plus 10 and expects `TTA1` right after it. The audio region for the digest (concept chapter 9: "everything
between the tags at the start and the tags at the end, including descriptors and seek tables") is the header, the seek table and the
frames. The end of the last frame is known exactly from the seek table (`data start + sum of the sizes`), which also separates trailing
tags from the audio.

The description names no place and no preference. What programs do (2026-12-27):

- FFmpeg writes APE v2 at the end, reads ID3v2 in front and APE at the end, and lets APE win. It ignores bytes behind the last frame.
- mutagen and TagLib have ID3v2 and ID3v1 for TTA and do not see an APE tag; Picard writes ID3 and ignores APE (Hydrogenaudio).
- foobar2000 prefers APE v2 (Hydrogenaudio). Mp3tag writes ID3 into a file without a tag and ignores ID3 where an APE tag is (Hydrogenaudio).

## TTA2 (draft)

The description marks it "in development": signature `TTA2` (the same 4 bytes at 0, then the channels, bits per sample, sample rate, a
channel mask, a 64-bit sample count and a 64-bit data size, CRC-32), the seek table at the *end* of the stream behind `0xFFFFFF`, frames
closed by `0xFFFFFE` and a CRC. The page lists no format value and no sample rate formula, libtta and FFmpeg read only TTA1, and no TTA2
file or encoder is known. FFmpeg's probe accepts `TTA1` with format 2 only as "encrypted"; it does not read `TTA2`.

## The points that were open

1. TTA2: recognise `TTA2` and report it as unsupported, or ignore it entirely.
2. Limits: follow libtta (16-24 bits, up to 6 channels) or accept what a consistent header and the file size allow (8 bits, more channels).
3. Format 2 (encrypted): read header, seek table and frames (the bytes are there; the digest could work) but mark the stream as not decodable.
4. A failed table CRC: refuse, or read on and say so (libtta decodes on without seeking).
5. A frame whose CRC fails: not checked while reading (it would mean reading all audio data); to be decided whether the digest path reports it.
