# Musepack: the sources (read 2026-10-25, completed 2026-12-29)

Musepack (`.mpc`, also `.mp+`, `.mpp`) has two live stream formats: SV7 (`MP+`, a fixed header followed by bit-packed frames) and SV8
(`MPCK`, a packet stream). SV4-SV6 are historic. The decoder is of no interest here: the reader needs the header values (duration, rate,
channels, replay gain, encoder), the exact extent of the audio data and the tags. Where the sources disagree or are silent, it is said.
Neither the library nor AG3 was consulted. The rules AG4 follows are in `musepack.md`.

## Sources

| Source | What it is | Used for |
|---|---|---|
| "SV8 Specification" (`mutagen-specs.readthedocs.io/en/latest/mpc/sv8.html`, a copy of the Musepack wiki page) | the format description of SV8: packet syntax, all packet types | SV8 structures (normative; read through a summarising fetch, the bit widths must be confirmed by the reader's tests against files) |
| `libavformat/mpc.c` and `mpc8.c` of FFmpeg (`master`, read 2026-10-25) | independent demuxers for SV7 and SV8 | the probe, the derived values, the tags |
| `getid3/module.audio.mpc.php` of getID3 (`master`, read 2026-10-25) | an independent parser of SV4-SV8 | the SV7 header layout (all fields), the profile and encoder tables, the SV8 SH/RG/EI bit fields |
| `mutagen/musepack.py` (`main`, read 2026-10-25) | an independent parser of SV4-SV8 | the SV7/SV8 values, the errors, the replay gain conversion |
| the APE tag, ID3v1 and ID3v2 | see `docs/formats/ape.md`, `docs/formats/id3v1-lyrics3.md`, `docs/formats/id3v2.md` | the tags are already implemented (M2.3) |

Read on 2026-12-29, after the first digest:

| Source | What it is | Used for |
|---|---|---|
| "SV7 Specification" and "SV8 Specification" of the Musepack wiki (`trac.musepack.net`, which no longer answers; the copies of web.archive.org) | the format descriptions themselves | both headers, the frames of SV7, every packet of SV8, the example file |
| the reference library r495 (`libmpcdec/streaminfo.c`, `mpc_demux.c`; `mpcchap`) | the decoder of the authors | the sample count of SV7, the gain, the chapters |
| the tools `mpcenc`, `mpcdec`, `mpcchap`, `mpc2sv8`, `mpcgain` (Debian `musepack-tools`) and published sample files (4 SV7, 7 SV8) | what is written and read in practice | every claim marked "tried" below |

## Tags (the weight of this reader)

- Musepack carries its tags as **APEv2 at the end of the file**, optionally followed by an ID3v1 tag; an ID3v2 tag at the start is skipped
  by mutagen and is possible (SV7 header after it). FFmpeg 8.0.1 reads such a file, FFmpeg 8.1 does not open it (tried, both stream versions). The tag codecs and `tag_extents` of M2.3 find all three; this reader adds no tag codec
  and only decides where the stream ends.
- SV8 states: "no packet may follow SE", the tags sit after it. SE is mandatory and the last stream packet, so the end of the stream is
  known exactly from the packet walk (unlike SV7).
- FFmpeg (SV8) takes the start of the APE tag as the end of the audio and stops reading there; for SV7 it seeks to the end, parses the APE tag
  and falls back to ID3v1 only when it found nothing.
- The APE key `MP+` is forbidden in a tag (`ape.md`), because it would be taken for a Musepack signature.
- SV8 **CT** (chapter) packets carry an APEv2 tag *without* the `APETAGEX` header, "preferably without the footer": a chapter's tag overrides
  the file's tags for that chapter. FFmpeg and getID3 do not handle CT (getID3 stops with "unhandled key" at a CT packet). This is the only
  tag location that the existing APE codec could not read as is. `mpcchap` writes the 32-byte header without its first eight bytes `APETAGEX`
  (24 bytes: version, size, item count, flags, 8 reserved), then the items, and no footer; the size counts the items alone (tried).
- Replay gain is in the stream (SV7 header, SV8 RG packet) and may also be in the APE tag (`REPLAYGAIN_*`); the two are separate values.

## SV8 (`MPCK`)

Byte order is big endian unless said. The file starts with the 32-bit magic `MPCK`, then packets until SE.

### The packet

`key` (2 bytes, two letters A-Z), `size` (variable length), payload. The size is a big-endian run of 7-bit groups; the top bit of a byte
says another byte follows. Capacity 2^7-1, 2^14-1, 2^21-1, ... **The size counts the key and the size field itself** (a packet is at least
3 bytes; the payload may be empty); unused bits are zero. Variable-length numbers in payloads use the same code (1 to 9 bytes; FFmpeg's
probe accepts 10). FFmpeg subtracts the header length to get the payload size and treats an overflow as invalid; mutagen limits to 9 bytes.

| Key | Packet | Mandatory |
|---|---|---|
| SH | stream header (before the first AP) | yes |
| RG | replay gain | yes |
| EI | encoder info | no |
| SO | seek table offset (required if ST is present) | no |
| AP | audio (the first frame is a key frame) | yes |
| ST | seek table | no |
| CT | chapter tag (beta) | no |
| SE | stream end, size exactly 3 | yes, last |

Packets other than these are skipped by size (FFmpeg, mutagen); getID3 stops at an unknown key.

### SH (stream header)

CRC-32 (4 bytes, over the packet without the CRC field; 0 = invalid; "the algorithm of the PNG specification"). FFmpeg's probe wants an SH of 11 to
28 bytes with a non-zero CRC, its demuxer skips the CRC unchecked. Then: stream version (1 byte, 8), sample count (varlen, 0 = unknown),
beginning silence (varlen, samples to skip; the sample count includes them), then two bytes of bit fields (getID3, mutagen and FFmpeg agree):

| Bits (of the 16) | Field |
|---|---|
| 15-13 | sample frequency: 0 = 44100, 1 = 48000, 2 = 37800, 3 = 32000; 4-7 undefined (mutagen: error) |
| 12-8 | max used bands |
| 7-4 | channels **minus 1** (so 1 to 16) |
| 3 | mid/side used |
| 2-0 | audio block frames: 4^value frames per AP packet |

(The wiki page reads like "channel count 4 bits, 1-16"; the three parsers use value + 1.) FFmpeg's frame size is `1152 << (2 * value)`
samples per AP packet. Duration is `(sample count - beginning silence) / rate` (mutagen), FFmpeg uses the sample count.

### RG (replay gain)

Version (1 byte, 1), then title gain, title peak, album gain, album peak, each 16 bits. The format is dB in Q8.8; 0 = not computed. The
fields hold the *measured* loudness, not the adjustment: the adjustment is `64.82 - value / 256` dB (`libmpcdec`: `MPC_OLD_GAIN_REF 64.82`,
and mutagen), so the specification's example, 78.56 dB = 0x4E8F, is an adjustment of -13.74 dB. The peak is `20 * log10(peak) * 256` of a 16-bit
sample value, so `10^(value / 5120)`; full scale is 32768 (the example 0x60C1 is a peak of 68813, above full scale). mutagen divides by 65535,
which gives half the value the ReplayGain fields of other formats hold.

### EI (encoder info)

Profile (7 bits, quality in 4.3 fixed point: 0 to 15.875), PNS flag (1 bit), then major, minor and build (1 byte each). An odd minor
number is an unstable release. getID3 reports `quality - 5`.

### ST, SO, CT, SE

- **SO**: varlen offset to ST, counted from the first byte of the SO packet (tried on all samples). `mpcenc` writes it in front of the first AP.
  FFmpeg parses ST when it meets SO.
- **ST**: seek count (varlen), seek distance (4 bits, 2^value), then offsets relative to the magic: the first two as varlen, the rest as
  second-order differences, sign in the low bit, Golomb coded with M = 2^12. The reader needs none of it; the audio extent comes from the
  packet walk.
- **CT**: sample offset (varlen), chapter gain and peak (16 bits each, as in RG), then an APEv2 tag (no preamble); all CT packets
  are consecutive, after ST if ST is at the end, else before SE. The chapter begins at its sample and lasts to the next one.
- **SE**: exactly 3 bytes, the last packet.

### Derived values

Rate, channels and sample count from SH; the encoder from EI; gain from RG. Bit rate is not stored: bytes of audio data / duration. The
number of AP packets times 4^value is the frame count, and only the last AP packet may hold fewer frames.

## SV7 (`MP+`)

Little endian (the specification and `libmpcdec` agree with the table below). Magic `MP+` and the stream version byte (getID3: `0x0F` mask, major 7; FFmpeg accepts `0x07` and `0x17`; getID3 reads
the high nibble as the minor version: 1 means that PNS was used). The header is **28 bytes** in getID3's reading (mutagen reads 32; the bytes 28-31 hold no
field in any source) and the frames follow it.

| Offset | Size | Field |
|---|---|---|
| 0 | 3 | `MP+` |
| 3 | 1 | stream version (low nibble 7) |
| 4 | 4 | frame count |
| 8 | 4 | flags 1 (below) |
| 12 | 2 | title peak (unsigned) |
| 14 | 2 | title gain (signed) |
| 16 | 2 | album peak (unsigned) |
| 18 | 2 | album gain (signed) |
| 20 | 4 | flags 2 (below) |
| 24 | 3 | the first 24 bits of the frames: the header is a stream of 32-bit words, and its last 8 bits, the encoder version, are the top byte of word 6 |
| 27 | 1 | encoder version |

Flags 1 (bit 31 down): intensity stereo (1), mid/side (1), max subband (6, bits 30-24 in getID3's masks: `0x3F000000`), profile (4,
`0x00F00000`), begin loud (1), end loud (1), sample frequency (2 bits, `0x00030000`: 44100, 48000, 37800, 32000), max level (16, low word).
getID3 lists intensity stereo at bit 31 *and* mid/side at bit 30 *and* the 6-bit max subband at `0x3F000000` (bits 29-24), consistently.
Flags 2: true gapless (bit 31), last frame length (11 bits, `0x7FF00000`, bits 30-20). Channels are always 2.

- **Samples** (`libmpcdec`): `frames * 1152`, less `1152 - last frame length` with true gapless (a last frame length of 0 is a full frame), else less
  481, the delay of the synthesis filter. `(frames - 1) * 1152 + last frame length` of getID3 is the same for the first case; `frames * 1152 - 576` of
  mutagen matches neither. `mpcdec` tells the first count (tried on the four samples).
- **Replay gain**: getID3 divides the signed gains by 100 (dB, the adjustment), mutagen too, and converts peaks by `/65535` (mutagen) or
  `(log2(v) - 15) * 6` dB (getID3). A peak is a 16-bit sample value: full scale is 32768, as in SV8.
- **Profile** (4 bits): 0 none, 1 experimental, 5-15 the quality 0 to 10 (names "below Telephone", "Telephone", "Thumb", "Radio",
  "Standard", "Extreme", "Insane", "BrainDead", "above BrainDead"); 2-4 unused.
- **Encoder version**: the byte is the version times 100; 0 = old (Buschmann 1.7 / Klemm 0.90-1.05); a multiple of 10 a release; an even number a
  beta, an odd number an alpha.
- **The frames** are not byte aligned: the stream is read as little-endian 32-bit words, most significant bit first. The first frame begins at bit 200
  (word 6, bit 8); each is a 20-bit length and as many bits. Behind the last frame stand 11 more bits, the last frame length again, and the stream is
  filled up to a word: so computed, the end meets the tags or the end of the file exactly in the four samples (tried). It can only be found by a walk
  over all lengths; FFmpeg and `libmpcdec` take the start of the tags instead.

## SV4-SV6

An 8-byte header of two dwords (getID3): bit rate in bits 31-23 of dword 0 (0 = VBR), intensity and mid/side, the stream version in
bits 21-11 (10 bits in mutagen), the max band and block size; dword 1 is the frame count (SV4: the upper 16 bits). The rate is always 44100.
Only getID3 and mutagen handle these, with differing masks, and no sample file or specification is at hand. Open point 6.

## The open points of the first digest

All closed on 2026-12-29: 1 and 2 by the specifications and `libmpcdec` (above); 3 by `libmpcdec`; 4 (chapters), 5 (the end of SV7) and 6 (SV4 to SV6) by the
rules O1, G5 and G2; 7 by the Musepack tools of Debian, which make SV8 files and convert SV7 to SV8. No
program at hand makes SV7 files: those come from the builder of `tools/check/musepack_reference.py` and from the published samples.
