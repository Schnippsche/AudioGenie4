# Ogg

The reader of M2.6g (`src/formats/ogg_reader.*`; the page layer `src/formats/ogg_page.*`, the codec headers `src/formats/ogg_headers.*`). Ogg is
RFC 3533 with the codec mappings of Vorbis I, RFC 7845 (Opus), the FLAC Ogg mapping and the Speex manual, digested in
[ogg-sources.md](ogg-sources.md); this file says what the reader does with them and, after Task 7 of the plan, what real and damaged files do that
the sources do not describe and how the owner decided them. The independent reader that
checks it is `tools/check/ogg_reference.py` (written from the digest alone), the builder of the tests `tests/support/ogg_builder.hpp` (checked against
the reference, ffprobe and mutagen by `tools/build/ogg-selftest.bat`). The writing: [ogg-write.md](ogg-write.md).

## What is read

The analysis reads the **head** (the pages from the first page until every audio stream of the first link has its header packets, or until a bos page
starts the next link) and the **tail** (the last valid page in front of the tags at the end, found by a backward search within
`MaxScanWithoutStructure` bytes). It never reads every page; that is the lazy walk behind `ag4_get_audio_ranges` and `ag4_audio_digest`
(`walk_ogg`, `compute_ogg_audio_ranges`). AG4 never decodes: the codecs are known only by their identification headers.

| Part | What the reader does (the source) |
|---|---|
| Probe | `OggS` behind the leading tags. A bos page whose first packet is `\x01vorbis`, `OpusHead`, `\x7fFLAC` or `Speex   `: Ogg with that codec, confidence 100. Another first packet (Skeleton in front, an unknown codec), or a page header that does not parse (a version other than 0, cut by the end of the file; owner's decision D8): Ogg, codec unknown, confidence 50 (75 with the extensions `ogg`, `oga`, `opus`, `spx`); the reader decides. Anything else in front of `OggS` is not looked through (D7) |
| Page | RFC 3533 6: 27 bytes, the segment table, the body as the sum of the lacing values (at most 65,307 bytes); version 0 only; the CRC of libogg `framing.c` (polynomial 0x04c11db7, register 0, MSB first, no reflection, no final XOR, the checksum field taken as 0), checked for every page used. A page that is not valid is passed by a search one byte on (libogg's resynchronisation) |
| The first page | the page at the start (behind ID3v2/APE): if it is valid, it is the first page. `OggS` missing there: `UnsupportedFormat` (D7). Damaged (checksum, version) or cut: the next valid page within `MaxScanWithoutStructure` bytes is taken with a warning and a damaged node; none: `Truncated` when the file ends inside the first page, else `InvalidStructure`; and when no audio stream follows the damaged first page, the same two statuses (D8) instead of `UnsupportedFormat` |
| Streams (RFC 3533 4) | the bos pages at the start are the first link's streams (grouping); Vorbis, Opus, FLAC and Speex are audio (Decision 1), every other stream is skipped with an information naming its serial number and, where its first packet's magic is known, its codec (Skeleton, Theora, Kate, Daala, Dirac, VP8, CELT, PCM, CMML, OGM, MIDI). No audio stream in the first link: `UnsupportedFormat`. The first audio stream gives the properties and the tags; a further audio stream of the link is an information (D6) |
| Identification headers | Vorbis I 4.2.2 (30 bytes; channels, rate, the three bit rates, blocksizes and framing are checked and reported); RFC 7845 5.1 (`OpusHead`, at least 19 bytes; a version with the major nibble 0 is read, a higher one is not (Decision 6); families 0, 1, 255 and 2 to 254 as 255; the count checks N >= 1, M <= N, M + N <= 255); the FLAC mapping (51 bytes: `\x7fFLAC`, version, the header count, `fLaC`, the STREAMINFO block); the Speex header (80 bytes). A first packet that does not end on its bos page is not read |
| Packets | assembled from the lacing values across the pages of one stream (a value below 255 ends a packet; 255 continues it on the next page of the stream); the packet is a list of pieces (file offsets), copied only for the header packets, within `MaxTagSize` and held on the memory budget before the allocation |
| Comment packet (Decision 5) | Vorbis: the second packet, `\x03vorbis`, the comment and the framing bit (missing or clear: a warning, the comment is read); Opus: the second packet, `OpusTags` (data behind the fields: an information, RFC 7845 5.2); FLAC: the first `VORBIS_COMMENT` header packet; Speex: the second packet. The fields are the shared Vorbis comment codec of FLAC (`src/tags/vorbis_comment.*`), including the base64 pictures of `METADATA_BLOCK_PICTURE`; a field count beyond the packet is damage, not a limit (D4). Item ranges are file offsets; an item or picture over several pages has the hull and the transform bit `AG4_TRANSFORM_OGG_PAGES` (the page headers are taken out when it is read). FLAC's `PICTURE` header packets are `FlacPictures` tags, one per run |
| A page without segments inside a packet | the packet stays open and goes on on the next page: only a lacing value below 255 ends one (RFC 3533 6) |
| Duration (Decisions 2 and 3) | the granule of the last page of the file when it belongs to the first audio stream, the head saw no second link and the first link has one audio stream; Opus: minus the pre-skip (RFC 7845 4); `samples_exact` false. A last page without eos: a warning, the granule is taken. A granule of -1 (no packet ends), a negative one, one below the Opus pre-skip, or one that gives more than 10^9 seconds (D2, `kOggMaxDurationSeconds`): unknown, a warning. A last page of another stream, a second link, several audio streams: unknown, an information. The start granule is not looked at (it needs the setup header and the decoder) |
| Properties (Decision 6) | the codec; channels; the speaker mask of the Vorbis channel order (Vorbis I 4.3.9, RFC 7845 5.1.1.2, RFC 9639 9.1.3; FLAC's `WAVEFORMATEXTENSIBLE_CHANNEL_MASK` field); Opus: rate 48,000, the pre-skip as `encoder_delay`, the output gain and the input rate in the model, `version` = the `OpusHead` version byte; FLAC: the bits; `vbr` false only for Vorbis with nominal > 0 and minimum = maximum > 0 and for Speex with its vbr field 0; the nominal bit rate from the Vorbis nominal or the Speex field, else the average over the pages from the first to the last |
| Tags around | ID3v2 and APE (with a header) in front, APE, ID3v1 and Lyrics3 behind, as for FLAC (the tag extents of M2.3), with an information: RFC 3533 has no place for them. Nothing in front of `OggS` except these is read (D7) |
| Audio ranges (concept 8) | the analysis: from the first page to the end of the last valid page, not exact. The walk: the body bytes of every page of the audio streams without the bytes of their comment packet, and of a FLAC stream without every metadata packet behind the first one and the 2 bytes of their count in it (owner, 2026-12-26; before, a picture changed the digest) (the other header packets, such as the Vorbis setup packet, are inside), in file order; page headers and the pages of other streams are outside. The digest is their concatenation |
| Layout | every page of the head (up to 1,024) with its header and body (`comment packet`, `picture packet`, `packets`, `data` for a stream that is not audio, opaque), the pages not read as one `pages` node, the last page, damaged regions as damaged nodes, the tags |

The fields (concept 9): the Vorbis comment, then ID3v2, APE, ID3v1, Lyrics3 (the priority of FLAC). In an Opus stream the ReplayGain fields are
`R128_TRACK_GAIN` and `R128_ALBUM_GAIN`, converted ([tag-spec-audit.md](tag-spec-audit.md), B10).

### The lazy walk and its diagnostics (D3)

`walk_ogg` reads every page from the first page to the end of the audio region (the start of the tags at the end), each with its CRC, and gives the
exact ranges, the number of pages and audio streams, and the links (a bos page that follows a page without the bos flag starts a link) with the
duration of each (its longest audio stream; unknown if one of its audio streams has a granule of -1, a negative one, one below the pre-skip or one
beyond 10^9 seconds). It runs once per handle, on the first `ag4_get_audio_ranges` or `ag4_audio_digest`.

What it finds and the analysis does not read is reported (owner's decision D3) through a mechanism added for it: the exact ranges carry a diagnostics
list (`AudioRanges::diagnostics`, empty in the ranges of a model), the handle keeps it with its lazily computed ranges, and `ag4_get_diagnostics`
appends its lines to the analysis's once the ranges were computed. The ABI is unchanged; only the documentation of `ag4_get_diagnostics` says that
lines can appear after the ranges or the digest were computed. One warning per kind, path `walk`, with the count, the first five offsets and, for
damaged regions, the bytes:

| Kind | Text (`N`, the offsets) |
|---|---|
| damaged regions | `the walk over every page: N damaged regions (no page, a cut page, or a page whose checksum does not match) were skipped, B bytes in all; the first at ...` (a region up to the end of the audio region counts, too) |
| sequence gaps | `... N page sequence gaps (a page of the stream is missing or repeated); ...` |
| pages behind eos | `... N pages follow the eos page of their stream; ...` |
| stray continued flag | `... N pages continue a packet while none is open (the first piece is dropped); ...` |
| packet not continued | `... N packets are not continued on the next page of their stream (they are dropped); ...` |
| a link while a stream is open | `... N bos pages start a new link while a stream of the link before has no eos page; ...` |
| serial number in use | `... N bos pages have the serial number of a stream that is open; ...` |
| no bos page | `... N pages belong to a serial number without a bos page (not audio); ...` |
| implausible duration | `... N links have a last granule that gives more than the plausible duration (D2): their duration is unknown (1000000000 seconds); ...` |

A gap or a broken packet on the first page of a stream behind a damaged region is the consequence of that region and is not counted again (a page
whose checksum fails is skipped, so its stream misses a page). A serial number used again after the eos page of its stream (FFmpeg's concatenation,
D1) is a second link, not a finding. Damage in the head is reported by the analysis (per region) and by the walk (in its count).

### The diagnostics of the analysis

The analysis's texts were listed with the reader in Task 5 (`ogg_reader.hpp`); Task 7 added: `the last granule G gives more than 1000000000 seconds,
which is not plausible: the duration is unknown` (warning, D2) and the failure texts `the first page is not valid (why) and no audio stream follows`
(`InvalidStructure` or `Truncated`, D8). From the shared codec: `the Vorbis comment holds fewer fields than its count says` (warning; D4 makes it the
result of a count beyond the packet, which was `LimitExceeded`).

Failures: `UnsupportedFormat` for `no Ogg page ("OggS") behind the tags at the start`, `no Vorbis, Opus, FLAC or Speex stream in the first link of the
Ogg file` and a refused audio stream (an `OpusHead` major version above 0, a cut identification header) when it is the only one; `InvalidStructure` and
`Truncated` for a damaged first page (D8); `LimitExceeded` for header packets above `MaxTagSize`, more fields than `MaxItemsPerTag`, more tags or pictures
or memory than the limits; `WorkBudgetExceeded` for more pages than `MaxOggPages` or more bytes searched than `MaxScanBytesPerAnalysis`.

## Deviations of real files (examined 2026-10-23, decided by the owner)

The counts are corpus files (the four bases together); "Result" is the reader as decided and built. Every deviation was examined with the corpus; the
library has none of them. The owner decided on 2026-10-23 (D1 to D8 below); deviations 4 (chains), 7 (header values) and 9 (tags around) stay as built in
Task 5, with their informations.

| # | Deviation | Corpus | Result | Decision |
|---|---|---|---|---|
| 1 | Junk in front of the first page, between pages, behind the last page; a cut file | 100 (`c1_*`) | 72 read, all with a diagnostic: junk between pages and in the middle is a warning of the walk (60 files: damaged regions); junk or a cut page behind the last page is a warning of the analysis and of the walk; junk behind beyond 1 MiB (4 files): no last page in the window, the duration unknown with an information; a fake page header (`OggS` and a size past the end) in front of a valid file (4 files): the first page is damaged, the valid bos page behind it is read with a warning. 16 `UnsupportedFormat`: junk in front (100, 70,000 and 1 MiB bytes, an `OggS` fragment). 12 `Truncated`: the file cut inside the first page (after 4 or 26 bytes, inside the first page's body; `UnsupportedFormat` for the cut header before D8) | **D7**: junk in front is not searched (`UnsupportedFormat`); only ID3v2 and APE in front are read. ffprobe and mutagen fail on the junk in front too (ffprobe reads 4 Vorbis files with `-skip_initial_bytes`). **D8** for the cut first page. The scan bound for junk behind the last page stays (duration unknown, an information) |
| 2 | Granules: -1 on every page or the last, -2, 0, a decrease, a jump, a first audio granule other than 0, a header page with a granule, the last pages dropped, no eos flag, a huge last granule (2^62, 2^63 - 1) | 64 (`c2_*`) | 64 read; ranges and digest as the reference. The huge last granule (8 files): duration unknown, a warning of the analysis and of the walk (was 9,223,372,036,854,775,807 ms); -1, -2: unknown, a warning; no eos: a warning, the granule taken. A decrease or a jump in the middle and a first granule other than 0 are not seen (30 files with no diagnostic: the analysis reads the head and the last page, the walk does not compare granules) | **D2**: a duration above 10^9 seconds (about 31.7 years) or an overflow of the granule arithmetic is unknown with a warning, in the analysis and per link in the walk; the bound is `kOggMaxDurationSeconds` in `ogg_reader.hpp`, the one place of the rule. The reference, ffprobe and mutagen give the 2^62 granule as a duration (104,573,379,102,661 s at 44.1 kHz; ffprobe a negative one for 2^63 - 1 in Speex) |
| 3 | Page sequence numbers that skip, repeat, decrease, start at 7, wrap, all 0; a CRC that does not match (one page, every other page, the comment page, all headers, all 0, a stale CRC after an edit of the comment) | 68 (`c3_*`) | 56 read, 12 `InvalidStructure`: the first page's CRC wrong or 0 (all pages, or all header pages; 8 of them `UnsupportedFormat` before D8). Damage in the head: a warning of the analysis (24 files). Damage in the middle: a warning of the walk (48 files; nothing before D3). A sequence that starts at 7 or wraps at 2^32 is valid (8 files, no diagnostic, as the reference) | **D3**: the analysis stays cheap and does not read the middle; the walk reports what it finds there, aggregated. **D8** for the first page. mutagen reads all 68 (it does not check the CRC: its durations differ in 7, where pages it should skip are counted) |
| 4 | Chains: 2 to 1,000 links, different codecs and parameters per link, a link without audio, a first link cut, a granule of -1 in a link, no eos between links, the same serial number twice (FFmpeg's concatenation) | 19 (`c4_*`) | 19 read; the analysis gives the first link's properties and the duration unknown with an information (18 files); the walk finds every link and sums their durations; the same serial number twice (`c4_chain_same_serial`): the analysis takes the last page as the first stream's and reports the duration of the last link's granule (4,000 ms of 8,000), as ffprobe and mutagen do; the walk sums both. No eos between links or a first link cut (2 files): a warning of the walk | **As built** (Decision 3). **D1**: the reused serial number stays; the analysis reports what ffprobe and mutagen report, a known limit; the walk (and the digest) has all links |
| 5 | Multiplexed: Skeleton, Kate, Theora, opaque streams in front of, behind or between the audio, the bos pages not together, two and three audio streams, a file without audio | 39 (`c5_*`) | 36 read, 3 `UnsupportedFormat` (no audio stream: Skeleton, Theora, unknown only). A foreign stream whose pages end the file, or bos pages after audio data: duration unknown, an information (the last page is not the audio's); the bos pages not together or after audio: a warning of the walk (8 files). Two or three audio streams: the first one's properties and tags, the duration unknown, an information | **D5** (a foreign stream behind the audio: duration unknown, no change) and **D6** (more audio streams: as built) |
| 6 | Comment packets: cut, over many pages (up to 24 MiB), a count or a length beyond the packet, no framing bit, an empty or duplicate vendor, invalid UTF-8, empty keys, keys without `=`, pictures (300 KB to 8 MiB, broken base64, cut blocks) | 169 (`c6_*`) | 169 read (4 `LimitExceeded` before D4). A count beyond the packet (4 files, the count 100,000): the fields that are there, a warning, the tag damaged. The other deviations are those of the shared Vorbis comment codec (FLAC, M2.6b): a key without `=` or an empty key is an opaque item (13 files differ from the reference's key list), a leading BOM is dropped by the UTF-8 decoding and a value with a NUL ends at the NUL in the C strings of the ABI (8), invalid UTF-8 goes through the text fallback (16; the reference replaces) | **D4**: a count beyond the packet is damage, not a limit, for FLAC and Ogg alike (the codec is shared): `LimitExceeded` stays for real overruns (more fields present than `MaxItemsPerTag`). The rest as built (Decision 5 and the codec's decisions of M2.6b) |
| 7 | Header values: `OpusHead` versions 0 to 255, channels 0 and 255, the mapping families and tables, gain, input rate, pre-skip; Vorbis rates, blocksizes, framing flag, bit rates; FLAC header counts, versions, STREAMINFO; Speex header sizes, modes, rates | 76 (`c7_*`) | 64 read, 12 `UnsupportedFormat` (an `OpusHead` major version above 0, a cut identification header, a FLAC first packet without `fLaC` or with a STREAMINFO of 30 bytes, a Vorbis first packet that is not the identification header) | **As built** (Decision 6, the RFC 7845 count checks); the information for each stays |
| 8 | Page flags and packets: a bos page after audio (another or the same serial number), a continued flag on the first page or without an open packet, a packet that is not continued, eos inside a packet, pages behind eos, a page without segments, reserved flags, serial numbers 0 and 0xFFFFFFFF, a page of version 1, zero-length packets | 68 (`c8_*`) | 64 read, 4 `UnsupportedFormat` (the continued flag on the bos page: its identification header is refused, so there is no audio stream). In the middle: a warning of the walk (32 files: sequence gaps, links while a stream is open, serial numbers in use, stray continued flags, packets not continued, pages behind eos, the version-1 page as a damaged region). The valid variants (serial 0 and 0xFFFFFFFF, one segment per page, two pages per packet, zero-length packets, reserved flags, two packets on the bos page) and a last packet that is not finished: no diagnostic (32 files) | **D3** |
| 9 | ID3v2, APE, ID3v1, Lyrics3 in front of the first page or behind the last, an ID3v1 tag between pages | 44 (`c9_*`) | 44 read; the tags in front and behind are read with an information; an ID3v1 tag between pages: a damaged region of the walk (4 files) | **As built**; the information stays |

### Known differences with the reference, ffprobe and mutagen

- **The reference** sums the links of a chain into its duration; the analysis does not (Decision 3; the walk does). It reports a reused serial number,
  a decrease of the granule and a last packet that is not finished; the walk does not (D1; the granules and the open packet at the end of a stream are
  not compared). It replaces invalid UTF-8; AG4 uses the text fallback.
- **ffprobe** adds the Opus pre-skip to the duration; it takes a huge granule as a duration (negative for 2^63 - 1); it does not read a file whose first
  page is damaged.
- **mutagen** does not check the page CRC (it reads the 12 files AG4 refuses for the first page and counts pages with a bad CRC in the duration); it fails
  on a count beyond the packet ("not a valid Vorbis comment"), where AG4 reads the fields that are there.
