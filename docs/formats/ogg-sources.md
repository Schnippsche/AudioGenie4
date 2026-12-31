# Ogg: the sources (read 2026-10-23)

AG4 identifies files, reads and writes tags and computes a digest of the audio data. It does not decode. This digest therefore holds
only what that needs: the page structure and the CRC (to read packets and to rewrite pages), the identification headers (for the
properties), the granule position (for the duration) and the comment packets (for the tags). Where the sources disagree or are silent,
it is said. Neither the library nor AG3 was consulted.

## Sources

| Source | What it is | Used for |
|---|---|---|
| RFC 3533, "The Ogg Encapsulation Format Version 0" | the container: the page, the lacing, logical bitstreams, grouping and chaining | the page structure (normative) |
| `src/framing.c` of libogg (xiph/ogg, BSD licence) | the reference implementation | the CRC definition (RFC 3533 gives only the polynomial), page sync |
| RFC 7845, "Ogg Encapsulation for the Opus Audio Codec" | `OpusHead`, `OpusTags`, granule position, pre-skip, chaining | Opus |
| "Vorbis I specification", Xiph.Org, chapters 4.2, 5 and Appendix A | identification and comment header, the Ogg encapsulation, granule position, the last page | Vorbis |
| "Ogg Mapping" of FLAC (`xiph.org/flac/ogg_mapping.html`) | FLAC in Ogg | FLAC |
| "The Speex Manual", node 8 | the 80-byte Speex header, packet order, granule | Speex |
| oggenc2 2.88: `encode.c`, `skeleton.c` | a tool that writes Vorbis + Skeleton + Kate into one file | the fact that multiplexed files exist in practice |
| Vorbis comment, FLAC `PICTURE` | `src/tags/vorbis_comment.*`, `src/tags/flac_picture.*` | the tags are already implemented |

Deliberately not read, because a tagger does not decode: the Vorbis setup header, RFC 6716 (the Opus TOC byte), Theora, Skeleton and Kate
(beyond the fact below), OGM. Consequence: the exact starting position of a stream (first audio granule minus the samples of its first
packets) is not computed; see open point 2.

## The page (RFC 3533 section 6)

All numbers little endian. The header is 27 bytes plus the segment table.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `capture_pattern` = `OggS` |
| 4 | 1 | `stream_structure_version` = 0 |
| 5 | 1 | `header_type_flag`: 0x01 continued packet, 0x02 first page of a logical bitstream (bos), 0x04 last page (eos) |
| 6 | 8 | `granule_position` (signed; -1 = no packet finishes on this page); the meaning belongs to the codec |
| 14 | 4 | `bitstream_serial_number` |
| 18 | 4 | `page_sequence_number` (increases by 1 per page of one logical bitstream) |
| 22 | 4 | `CRC_checksum` |
| 26 | 1 | `number_page_segments` |
| 27 | n | `segment_table`: one lacing value per segment |

`header_size = 27 + segments`; `page_size = header_size + sum(lacing values)`; at most 27 + 255 + 255 * 255 = 65 307 bytes.

### Lacing

A packet is a series of 255-byte segments ended by one segment below 255. A packet whose length is a multiple of 255 (also 0) is ended by
a lacing value of 0. A packet may continue over pages (flag 0x01 on the page that carries the rest; the previous page then ends with a
lacing value of 255).

### The CRC

RFC 3533 names only the polynomial 0x04c11db7. libogg (`framing.c`): "the same as the ethernet generator polynomial, although we use an
unreflected algorithm and an init/final of 0, not 0xffffffff": register 0, per byte `crc = (crc << 8) ^ table[((crc >> 24) & 0xff) ^ byte]`
(MSB first, no reflection), no final XOR, stored little endian at offset 22. The CRC runs over the whole page (header, segment table,
body) with the four checksum bytes taken as zero. The table is generated with `crc = (crc << 1) ^ ((crc & 0x80000000) ? 0x04c11db7 : 0)`.
This is **not** the CRC-32 of zlib; a reference value has to come from an independent implementation (the plan names the check).
libogg's synchronisation finds `OggS`, checks the checksum and, on a mismatch, goes on searching one byte later.

## Logical bitstreams (RFC 3533 section 4)

- A logical bitstream starts with a bos page and ends with an eos page; the bos page identifies the codec.
- Secondary header packets follow the bos page and occupy whole pages without audio packets.
- **Grouping** (concurrent multiplexing): all bos pages of all streams MUST come together at the beginning. Serial numbers are unique in
  the physical stream.
- **Chaining** (sequential multiplexing): complete logical bitstreams one after the other without overlap, unique serial numbers.
  Groups can be chained.
- The pages of one logical bitstream MUST appear in temporal order.
- Recapture after a parsing error is named in the requirements but not as a rule; what the reader does with a damaged page is a decision
  of the project.
- Multiplexed files exist in practice: oggenc2 writes Vorbis, a Skeleton stream and a Kate stream (lyrics) into one grouped file, with
  the Skeleton bos page first. A reader that rejects a second logical stream rejects files that real software writes.

## Vorbis

Three header packets: identification (type 1), comment (type 3), setup (type 5); each starts with the type byte and `vorbis`. The
identification header (30 bytes with the type and `vorbis`):

| Offset after `vorbis` | Size | Field |
|---|---|---|
| 0 | 4 | `vorbis_version` (must be 0) |
| 4 | 1 | `audio_channels` (> 0) |
| 5 | 4 | `audio_sample_rate` (> 0) |
| 9 | 4 | `bitrate_maximum` (signed; a hint, meaningful only if > 0) |
| 13 | 4 | `bitrate_nominal` (signed) |
| 17 | 4 | `bitrate_minimum` (signed) |
| 21 | 1 | `blocksize_0` in the low nibble, `blocksize_1` in the high nibble; each the exponent of 2 (6 to 13, `blocksize_0 <= blocksize_1`) |
| 22 | 1 | `framing_flag` (bit 0 must be set) |

The first page holds the identification header alone (58 bytes). The comment and setup headers start on the second page; the setup
header ends its page, the first audio packet starts a fresh page; header pages have granule position 0.

The comment header: `vendor_length` (u32), the vendor (UTF-8), `user_comment_list_length` (u32), per comment a u32 length and UTF-8
`NAME=value`, then the framing bit. The specification contradicts itself on a missing framing bit or an early end of the packet
(chapter 5.2.1: error; chapter 4.2: "a non-fatal error condition"); the existing `src/tags/vorbis_comment.*` already handles the FLAC
case without a framing bit.

### Granule position and duration

The granule position counts PCM samples per channel; the granule of a page is the end position of the last packet finished on that page.
A page entirely spanned by one packet has -1. The last page (eos): if its granule indicates less audio than the last packet would return,
the difference is the number of trailing samples to discard. A stream may start at a positive or (first page) negative granule.

Duration for AG4 = the granule of the last page of the stream (for the properties, as samples and rate). Observed 2026-10-23: ffprobe
does not subtract the Opus pre-skip (2.5065 s where RFC 7845 and mutagen give 2.5 s), and gives a Speex file 2.5 s where the last
granule gives 2.491 s; the reference follows the granule and the RFC. FFmpeg's muxer gives concatenated files with equal parameters the
same serial number; a real chain needs unique serial numbers (RFC 3533), and ffprobe does not sum the links. The start offset (rare) is not
computed. FFmpeg and libvorbisfile do the same for the common case of a stream that starts at 0.

## Opus (RFC 7845)

The first page holds `OpusHead` alone (bos, granule 0):

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | `OpusHead` |
| 8 | 1 | version: "MUST always be 1" for this specification; upper 4 bits major, lower 4 bits minor version (the exact accept test is for the plan) |
| 9 | 1 | output channel count C (not 0) |
| 10 | 2 | pre-skip (samples at 48 kHz) |
| 12 | 4 | input sample rate (informational, 0 = unspecified, not the playback rate) |
| 16 | 2 | output gain, signed Q7.8 dB (`sample *= 10^(gain / (20 * 256))`) |
| 18 | 1 | channel mapping family (0: 1 or 2 channels, no table; 1: 1 to 8 channels in Vorbis order; 255 and 2 to 254: undefined) |
| 19 | | the channel mapping table, omitted for family 0: stream count N (1 byte), coupled count M (1 byte), C mapping bytes, so the header is 21 + C bytes for every other family (FFmpeg's 5.1 file, family 1, fits); not needed beyond its length |

The second packet is `OpusTags`: the magic, `vendor_length` (u32), the vendor (UTF-8), the comment count (u32), the comments
(u32 length + UTF-8 `NAME=value`), then optional trailing data; **no framing bit**. Lengths are validated against the remaining packet
before allocating. If the least significant bit of the first trailing byte is 1, editors SHOULD keep the data. The RFC allows treating a
comment header over 125 829 120 octets as invalid and ignoring comments not fully inside the first 61 440 octets. The tags header may
span pages; its page ends with it, granule 0. `R128_TRACK_GAIN` and `R128_ALBUM_GAIN` (at most one each, ASCII integers -32768 to
32767, at most 6 characters) apply in addition to the output gain. The RFC does not define `METADATA_BLOCK_PICTURE`; the project reads
it as for Vorbis.

The granule counts 48 kHz samples per channel; `PCM sample position = granule - pre-skip`, `time = position / 48000`. Duration for AG4 =
last granule - pre-skip (the start granule is normally 0). A granule smaller than the pre-skip on the eos page is invalid. An Opus file is
"one or more sequentially multiplexed segments, each exactly one Opus stream"; each segment has its own pre-skip and gain, so a
chained file's duration is the sum over the segments.

## FLAC in Ogg

The first page holds one packet of 51 bytes (the page is 79 bytes: 27 + 1 + 51; checked against FFmpeg's files, 2026-10-23): `0x7F`,
`FLAC`, major (1), minor (0), the count of header packets after this one (u16 big endian, 0 = unknown), `fLaC` (13 bytes so far), then
the block header of STREAMINFO (4 bytes) and its 34 bytes. The STREAMINFO layout is the native one (RFC 9639): minimum and maximum block
size (16 bits each), minimum and maximum frame size (24 bits each), sample rate (20 bits), channels - 1 (3 bits), bits per sample - 1
(5 bits), total samples (36 bits), MD5 (16 bytes). Every later header packet is one native FLAC metadata block; the first MUST be
`VORBIS_COMMENT`; the packet type byte is 0x01 to 0x7E or 0x81 to 0xFE. The last header packet ends its page; the first audio packet starts
a new page; header-only pages have granule 0. Each audio packet is one FLAC frame; the granule follows the Vorbis rule; STREAMINFO
minimum and maximum frame size, total samples and MD5 may be 0 (unknown). The existing `flac_metadata.*`, `flac_picture.*` read the
blocks.

Found by the builder (2026-10-23): FFmpeg treats a FLAC-in-Ogg packet that does not start with `0xFF` as a further header packet, so audio
packets start with the frame sync (`0xFF`, then `0xF8` or `0xF9`); a Vorbis audio packet has bit 0 of its first byte cleared, the header
packets (types 1, 3, 5) have it set. A page may have an empty body (for instance a lone terminating lacing value 0); readers accept it.

## Speex

The first packet is the 80-byte header (granule 0, bos): `Speex   ` (8 bytes), the version string (20 bytes), then the u32 fields
`speex_version_id` (28), `header_size` (32), `rate` (36), `mode` (40), `mode_bitstream_version` (44), `nb_channels` (48), `bitrate` (52),
`frame_size` (56), `vbr` (60), `frames_per_packet` (64), `extra_headers` (68), two reserved fields (72, 76). The second packet is a
Vorbis comment (granule 0); audio packets start at packet 2; the granule of an audio packet is "the number of the last sample encoded in
that packet". The manual does not describe the meaning of most fields.

## The digest (concept chapter 9)

The concept fixes it: the packets of the logical audio streams in packet order, without page headers and without the comment packet; the
identification and setup packets are included; packet boundaries are not hashed; chained streams one after the other. The comment packet
is the second packet for Vorbis, Opus and Speex, and the header packet of metadata block type 4 for FLAC. The packets of other
(multiplexed) streams in the file are not part of the digest.

## Points the specifications leave open

1. Scope: Vorbis and Opus are certain; FLAC-in-Ogg and Speex are small; any other logical stream (Skeleton, Kate, Theora) is skipped and
   named, and the file stays audio. Writing multiplexed files stays `Unsupported` (concept chapter 2).
2. Duration: the last granule (minus pre-skip for Opus); a start granule other than 0 gives an info diagnostic, not a corrected value.
3. Damaged pages: the CRC is checked for the pages the reader uses; on a mismatch the reader searches on (as libogg does) and reports a
   warning. Page sequence gaps, a bos page after audio, and doubled serial numbers: read on with a diagnostic.
4. Chained streams: all links are read (for the duration and the digest), with a work budget for the number of links.
5. A Vorbis comment without a framing bit or ending early: accept with a diagnostic, as for FLAC.
6. Opus: which version bytes are accepted; the output gain is a property, not applied.

## Found for the writing (tried 2026-12-26)

- Zero bytes behind the comment (5,000 and 300,000) in Vorbis, Opus and Speex files, and a page break in front of the Vorbis `setup` packet: FFmpeg decodes the same samples without a message, mutagen reads the tags. mutagen writes such zeros behind a Vorbis comment itself.
- `PICTURE` packets of FLAC in Ogg: `metaflac --list` shows them and `flac -t` accepts them; FFmpeg and mutagen pass over them and show only `METADATA_BLOCK_PICTURE` fields of the comment.
- An index of Skeleton 4 holds byte positions, one of Skeleton 3 none (Xiph wiki, "Ogg Skeleton 4").
