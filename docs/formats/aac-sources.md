# AAC (ADTS and ADIF): the sources (read 2026-10-25)

Raw AAC files (`.aac`, `.adts`, `.adif`) come in two framings: **ADTS**, a sequence of self-synchronising frames each with a header, and **ADIF**,
one header followed by the raw data blocks. (AAC in MP4 is the MP4 reader's job; LOAS/LATM is not a file format AG4 reads.) The decoder is of no
interest: the reader needs the header values, the exact extent of the audio, the duration and the tags. Where the sources disagree or are
silent, it is said. Neither the library nor AG3 was consulted.

## Sources

| Source | What it is | Used for |
|---|---|---|
| `libavformat/aacdec.c` and `libavcodec/adts_header.c` of FFmpeg (`master`, read 2026-10-25) | an independent ADTS demuxer and the header parser | the probe, the header bit fields and the checks, the tags |
| `getid3/module.audio.aac.php` of getID3 (`master`, read 2026-10-25) | an independent ADIF and ADTS parser | the ADIF header, the profile and rate tables, the duration |
| `mutagen/aac.py` (`main`, read 2026-10-25) | an independent ADIF and ADTS parser | the ADIF/ADTS fields, the PCE layout, the limits, the ID3v2 skip |
| K. Brandenburg, "MP3 and AAC explained", AES 17th International Conference, 1999 (`AES-17-Conference_mp3-and-AAC-explained_AES17.pdf`, 12 pages, supplied by the owner; section 6 "File formats") | the authors' overview of MPEG-1/2 Layer-3 and MPEG-2 AAC and of the two AAC transport formats | the framing concepts (below); no bit layouts, no tables |
| Library of Congress, "AAC_ADIF (Audio Data Interchange Format)", FDD000112 (`loc.gov/preservation/digital/formats/fdd/fdd000112.shtml`, supplied by the owner, read 2026-10-25) and the sibling FDD000036 (AAC_MP2) | a format description of ADIF (it cites the "Audio Coding Wiki" and ISO/IEC 13818-7:2003, withdrawn) | a **fourth reading of the ADIF header** (below); nothing on ADTS bit layouts or tags |
| ARIB STD-B32 Part 2, Version 2.1-E1, "Chapter 5 audio coding", the Interpretation chapter and Appendix 1 (`arib.or.jp/english/html/overview/doc/6-STD-B32v2_1-E1.pdf`, supplied by the owner, read 2026-10-26 from the downloaded PDF, pages 74, 90-91, 95-96 of the file) | a broadcasting standard that restricts ISO/IEC 13818-7 ADTS and explains the CRC procedure of the MPEG-2 AAC standard (Appendix 1: "the interpretation was confirmed at the MPEG Beijing meeting, July 2000") | independent confirmation of the ADTS header values and of what the CRC covers (below); no complete header table |
| `src/formats/mp4_codec.cpp` of AG4 (M2.6c) | the AudioSpecificConfig and program config element (PCE) parser written from the MP4 sources | the PCE, the rate table, `channels_of_configuration` (ADIF and ADTS use the same PCE) |
| the APE tag, ID3v1/Lyrics3 and ID3v2 | see `docs/formats/ape.md`, `docs/formats/id3v1-lyrics3.md`, `docs/formats/id3v2.md` | the tags are already implemented (M2.3) |

**Not reached or not free:** the normative texts ISO/IEC 13818-7 (ADTS, ADIF) and ISO/IEC 14496-3 are not freely published; the MultimediaWiki
ADTS page could not be fetched; the Wikipedia article has no bit tables. The header layouts below therefore rest on **three independent parsers
that agree**, not on a specification text. Open point 1.

## What the AES paper says (Brandenburg, section 4 and 6.2)

- AAC uses **1024 frequency lines** per frame (576 for Layer-3), which is the 1024 samples per raw data block of the ADTS rules below.
- The standard defines **two example transports**: ADIF puts everything that controls the decoder into **a single header** in front of the audio;
  it suits file exchange, but "does not allow for break-in or start of decoding at any point in time". ADTS packs the data into frames with
  headers "very similar to the MPEG-1/2 header", AAC being signalled as the otherwise non-existent "Layer-4" (the layer bits `00`); unlike
  Layer-3 the frame length is variable and each frame holds the data of a complete frame between two sync words; ADTS allows start of decoding in
  the middle of a stream and "has emerged as the de-facto standard".
- For the MPEG-1/2 header: "the sync word can occur within the audio data, too", so a synchronisation routine should check for more than one
  sync word at the right distance (the chain of three frames of AG4's probe) and resync only when none is found where it should be. The same
  holds for ADTS, whose header is the same kind.
- "A properly built decoder even can read over other information attached to the begin of an audio file (like RIFF/WAV headers or metadata
  describing the content)": a tag in front of the first frame is the normal case for these streams.
- The prediction tool exists only in the Main profile (which supports the profile field of the header: Main, LC, SSR, as the three parsers have it).
- Silent on: the ADTS and ADIF bit layouts, the sampling frequency index table (it names the MPEG-2 low rates 16, 22.05 and 24 kHz), the
  channel configurations and the tags. So open point 1 stays.

## What ARIB STD-B32 Part 2 says (read 2026-10-26)

The standard restricts ISO/IEC 13818-7 for Japanese digital broadcasting; the restrictions name the ADTS fields and so confirm their meaning:

- **Fixed header:** `protection_absent` '0' means "CRC error check is always presented" (the CRC is present: the 9-byte header); `profile` 1 is the LC profile
  (so the 2-bit field is the audio object type minus 1: Main 0, LC 1); `sampling_frequency_index` 0x3 to 0x8 are 48, 44.1, 32, 24, 22.05 and 16 kHz (indices
  3 to 8 of the table of this digest); `channel_configuration`: see its section 5.2.3 (not reproduced).
- **Variable header:** `adts_buffer_fullness` 0x7FF "indicating variable rate"; `number_of_raw_data_blocks_in_frame` 0 means "number of raw_data_blocks per frame = 1"
  (so the field is the count minus 1). The meaning of the fullness as defined by ISO/IEC 13818-7:2003 is the "amount of remained equivalent buffer per channel
  (6,144 bits per channel)"; the 1997 edition did not define it (Appendix 3).
- **One CRC per raw data block:** "the number of pieces of raw_data_block() controlled by a single header also represents the number of CRCs" (Interpretation,
  section 5.2.2 (3)); the standard itself restricts broadcasting to one block per header.
- **PCE and `channel_configuration` 0:** "when the channel_configuration bit in ADTS header is 0, it is possible to accurately represent the intended state of
  reproduction by decoding PCE"; the PCE shall be consistent with the header (the rule of Decision 4 of the plan).
- **SBR in ADTS:** for `sampling_frequency_index` 0x6 to 0x8 (24, 22.05 and 16 kHz) `EXT_SBR_DATA` and `EXT_SBR_DATA_CRC` may be used in the fill element: an ADTS
  stream at these header rates can carry SBR, and the header then names the core rate (the case of deviation 11 and Decision D7 of the plan).
- **Appendix 1, the CRC:** the CRC of `adts_error_check()` is "generated as described in ISO/IEC 11172-3, subclause 2.4.3.1" (the CRC-16 of MPEG audio). The bits fed into it, in
  order of appearance: all bits of the headers; the first 192 bits of any `single_channel_element`, `channel_pair_element`, `coupling_channel_element` and
  `low frequency enhancement channel`; additionally the first 128 bits of the second `individual_channel_stream` of a channel pair; every bit of any program config
  element or data element. An element shorter than its protected length is zero-padded to it (for a channel pair shorter than 192 bits with a second stream shorter
  than 128 bits: first the pair is padded to 192 bits, then the second stream to 128, so (192 - pair length) + (128 - second stream length) zero bits are added).
  **Consequence for this reader:** the protected length depends on where each syntax element ends, so checking the CRC needs the AAC syntax (a decoder); the
  decision of the plan not to check it stands, now with the standard as the reason, not only the three parsers.
- It gives no bit table of the ADTS header and no ADIF; ISO/IEC 13818-7 itself (withdrawn, not free) remains unread (open point 1 stays, with one more agreeing source).

## Tags (the weight of this reader)

- Raw AAC has no tag container of its own. Tags are **ID3v2 at the start** (the common case: encoders and taggers write it before the first
  frame), and **APEv2, Lyrics3 and ID3v1 at the end** (rare). They are exactly the tags of an MP3 file, and the codecs and `tag_extents` of M2.3 find
  them; this reader decides the extent of the audio between them (concept 8: "everything between the tags at the start and the tags at the end").
- mutagen reads the ID3v2 size only to skip the tag and parses the stream behind it; getID3 takes the audio extent from the framework
  (`avdataoffset`, `avdataend`), also not parsing the tag. FFmpeg's demuxer additionally accepts **an ID3v2 tag between two frames**: when
  the 12 sync bits are not found at a frame start it looks for `ID3`, parses that tag and reports its metadata as an update (`handle_id3`);
  anything else is skipped by a resync scan (up to the probe size) to the next byte whose high nibble is `0xF`. A file made by concatenating
  tagged AAC files therefore carries tags inside the stream. Open point 3.
- FFmpeg reads ID3v1 and then, only if no metadata was found yet, the APE tag (a seekable input only).
- The probe (M2.1) already identifies ADTS by a chain of three frames and ADIF by its magic; an ID3v2 tag at the start is skipped before it.
- An ADTS frame starts with 12 sync bits and layer `00`; an MPEG audio frame has layer 01 to 11 (`00` is reserved there), so the two cannot be
  confused by the layer bits alone (the probe checks `(b1 & 0xF6) == 0xF0`, as FFmpeg's probe does with `0xFFF6 == 0xFFF0`).

## ADTS

A file is a sequence of frames. Each frame is `frame_length` bytes (13 bits, the header included), and carries one to four raw data blocks
(`number_of_raw_data_blocks_in_frame + 1`, 1024 samples each). All parsers agree on the 7-byte header (56 bits, big endian bit order):

| Bits | Field | Notes |
|---|---|---|
| 12 | syncword `0xFFF` | |
| 1 | ID | 1 = MPEG-2 AAC, 0 = MPEG-4 (getID3) |
| 2 | layer | must be 0; FFmpeg's parser does not check it, getID3 warns, the probes require it |
| 1 | protection_absent | 0 = a CRC follows the header (9-byte header) |
| 2 | profile | the audio object type minus 1 (FFmpeg: `object_type = aot + 1`): 0 Main, 1 LC, 2 SSR, 3 LTP (getID3's table) |
| 4 | sampling_frequency_index | 0..12 = 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350; 13..15 reserved (FFmpeg: `AAC_PARSE_ERROR_SAMPLE_RATE`; mutagen: unknown 0) |
| 1 | private_bit | |
| 3 | channel_configuration | mutagen: 7 = 8 channels, above 7 unknown, else the value; FFmpeg stores it raw; 0 = the layout is in a PCE in the first raw data block (no parser decodes it) |
| 1+1 | original/copy, home | |
| 1+1 | copyright identification bit and start | |
| 13 | aac_frame_length | bytes, header and CRC included; FFmpeg rejects < 7 |
| 11 | adts_buffer_fullness | `0x7FF` = variable bit rate |
| 2 | number_of_raw_data_blocks_in_frame | frames carry this + 1 blocks |

- **The fixed header** (mutagen: everything from ID to home, plus the copyright bits; the reference and the plan compare only ID, profile, rate
  index and channel configuration, so a changed `protection_absent` or private bit is not a different stream) must be the same in every frame of a stream (mutagen rejects a
  frame whose fixed header differs; FFmpeg's probe wants equal rate and channels, as AG4's probe does). The variable part is the frame length,
  the buffer fullness and the block count.
- **The CRC** (`protection_absent` = 0): 16 bits after the header (when the block count is 0). With more blocks, a table of 16-bit block
  positions and CRCs follows (mutagen: the overhead is `(blocks) * 16` bits, doubled when there is more than one block). FFmpeg never reads
  or checks the CRC. The CRC covers parts of the raw data blocks, so checking it needs the AAC syntax; this reader does not check it.
  (`frame_length` covers it in every case, so a walk by `frame_length` is independent of the CRC.)
- **Samples** = frames times blocks times 1024. FFmpeg's header parse: `bit_rate = size * 8 * rate / samples`.
- **Duration.** FFmpeg's demuxer sets none (a time base of 1/28224000 only; the parser and the generic index estimate it later); getID3
  extrapolates from the frames scanned (default up to 1 000 000) and mutagen from the first 100 frames: both are **estimates**. An exact
  duration needs a walk over every frame by `frame_length` (the sum of the blocks times 1024 over the audio extent): exact and cheap in the
  ranges concept 8 gives (a lazy walk as for Ogg). Open point 2.
- **Sync search**: mutagen scans 512 bytes for the first sync, 10 bytes between frames, tries 10 times and wants 3 valid frames; FFmpeg
  resyncs up to the probe size.
- **Channels from a PCE** (`channel_configuration` = 0): the PCE is the same structure as in an MP4 AudioSpecificConfig (AG4 has the parser);
  in ADTS it sits in the first raw data block (`id_syn_ele` = 5 after the three bits of the element id), which none of the three parsers read.
  Open point 4.

## ADIF

One header at the start (after an ID3v2 tag, if any), then the raw data blocks; there is **no frame structure** a reader can walk without
decoding. getID3 and mutagen read the header with a bit reader:

| Bits | Field |
|---|---|
| 32 | `ADIF` |
| 1 | copyright_id_present; if set, 72 bits of copyright id follow |
| 1+1 | original_copy, home |
| 1 | bitstream_type: 0 = constant rate, 1 = variable rate (getID3 calls it `is_vbr`) |
| 23 | bitrate (CBR: the bit rate; VBR: the peak rate) |
| 4 | num_program_config_elements (+1 elements follow; getID3 stores value + 1) |
| per PCE | adif_buffer_fullness (20 bits, **only if bitstream_type is 0**), then the program config element |

The PCE (both parsers agree): element_instance_tag (4), object_type (2), sampling_frequency_index (4), the counts of front (4), side (4), back
(4), LFE (2), associated data (3) and valid coupling channel elements (4), three optional mixdown blocks each gated by a 1-bit flag (mono: 4
bits; stereo: 4; matrix: 3), then the per-element lists (a CPE flag and a tag select each), the associated data, the coupling channels, a byte
alignment, and a length-prefixed (8 bits) comment. **Channels** = for each front, side and back element 1 (+1 if it is a channel pair) plus 1
per LFE. The first PCE gives rate and channels (mutagen).

- **Duration** = `(bytes after the header) * 8 / bitrate` (both parsers). For a variable-rate file the 23-bit value is only the peak, so this is
  an upper bound; getID3 reports such a file as corrupt (it leaves the bit rate unset: a defect of that parser).
- **The Library of Congress description agrees with all of the above** and adds the wording: `bitstream_type` 0 = CBR, 1 = VBR; `bitrate` "CBR:
  bitrate, VBR: peak bitrate, **0 = unknown**"; `num_program_config_elements` is "the number of program config elements minus one"; the PCE
  and (CBR only) the 20-bit `buffer_fullness` repeat `num_program_config_elements + 1` times. The fixed part is 63 bits (135 with the copyright
  id), before the repeated elements. It gives `.aac` as the extension (ADIF and ADTS share it) and `audio/aac` as the media type, and calls ADIF
  "not in current use". It describes no tags. So a bit rate of 0 is *unknown* by definition, not necessarily an error: the duration stays
  unknown, not zero (open point 2).
- A bit rate of 0 is an error in getID3 and leaves the duration unset in mutagen.
- FFmpeg has no ADIF demuxer.
