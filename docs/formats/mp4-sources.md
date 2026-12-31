# MP4 / ISOBMFF / QuickTime audio reader - specification digest (free sources only)

Fetched 2026-10-11. No ISO/IEC 14496 text (-3, -12, -14, -1) and no pirated copy was used. Everything below is from the
sources in section 0. Where the only authoritative text is an ISO part, the rule is marked **[N]** (no free primary source) and the
de-facto sources that were actually read are named.

Rule status tags used in every table:

- **[P]** = stated by a free primary/normative document (Apple QTFF, 3GPP/ETSI, ETSI TS 102 366, Opus/FLAC/ALAC encapsulation docs, IETF RFC, MP4RA registry).
- **[D]** = de facto: read from source code or third-party docs of widely used implementations. Not a specification.
- **[N]** = the normative text is ISO-paywalled; nothing free states it; only [D] evidence exists.

All multi-byte integers are big-endian unless a rule says otherwise. "u8/u16/u24/u32/u64" = unsigned, "s32" = signed.

## 0. Sources

| Key | Document | URL (as fetched) | Status |
|---|---|---|---|
| QTFF | Apple "QuickTime File Format Specification" (developer.apple.com, DocC, page = `.../quicktime-file-format/<Page_name>.md`) | https://developer.apple.com/documentation/quicktime-file-format | primary for QuickTime; documents 32-bit (version 0) layouts only; Apple states "functionally identical" to ISO box/full box |
| MP4RA | MP4 Registration Authority, registered types; machine-readable CSVs | https://mp4ra.org/ ; https://github.com/mp4ra/mp4ra.github.io/tree/main/data (boxes.csv, boxes-udta.csv, boxes-qt.csv, brands.csv, handlers.csv, sample-entries*.csv, oti.csv, stream-types.csv, track-references.csv, key-namespaces.csv, data-references.csv, specifications.json) | primary for 4CC registration; no layouts |
| 3GPP-244 | 3GPP TS 26.244 v19.1.0 (ETSI TS 126 244 V19.1.0, 2026-02) "3GPP file format (3GP)" | https://www.etsi.org/deliver/etsi_ts/126200_126299/126244/19.01.00_60/ts_126244v190100p.pdf (3gpp.org FTP returned 403 to scripted clients; ETSI mirror is the same text) | primary for 3GP brands, asset boxes, ID32, and (as copy) sidx/tfdt |
| 3GPP-245 | 3GPP TS 26.245 v19.0.0 "Timed text format" | https://www.etsi.org/deliver/etsi_ts/126200_126299/126245/19.00.00_60/ts_126245v190000p.pdf | primary for tx3g text samples |
| ETSI-366 | ETSI TS 102 366 V1.4.1 (2017-09), Annex F | https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf | primary for ac-3/dac3, ec-3/dec3 |
| OPUS-ISO | "Encapsulation of Opus in ISO Base Media File Format" v0.6.8 (marked "incomplete", last updated 2016-04-28) | https://opus-codec.org/docs/opus_in_isobmff.html | primary (Xiph/Opus project; MP4RA's registered spec) |
| FLAC-ISO | "Encapsulation of FLAC in ISO Base Media File Format" v0.0.4 | https://raw.githubusercontent.com/xiph/flac/master/doc/isoflac.txt | primary (MP4RA's registered spec) |
| ALAC | Apple "Apple Lossless Format Magic Cookie Description" | https://raw.githubusercontent.com/macosforge/alac/master/ALACMagicCookieDescription.txt | primary (Apple) |
| RFC6381 | IETF RFC 6381 "The 'Codecs' and 'Profiles' Parameters" | https://www.rfc-editor.org/rfc/rfc6381.txt | primary for the `mp4a.40.2` naming only |
| RFC6416 / RFC3640 | IETF RTP payload formats for MPEG-4 audio | https://www.rfc-editor.org/rfc/rfc6416.txt ; rfc3640.txt | **do not define** the AudioSpecificConfig bit layout; only reference 14496-3 and give hex examples |
| MMW | MultimediaWiki "MPEG-4 Audio" (rev 15579, 2021-08-13) | https://wiki.multimedia.cx/index.php?title=MPEG-4_Audio | de facto (community summary); AOT list, frequency table, channel configs 0-7 |
| FFmpeg | libavformat/mov.c, isom.c, isom.h, mov_esds.c, movenc.c; libavcodec/mpeg4audio.c (master) | https://github.com/FFmpeg/FFmpeg | de facto |
| mutagen | mutagen/mp4/__init__.py, _atom.py, _as_entry.py (main) | https://github.com/quodlibet/mutagen | de facto |
| AP | AtomicParsley (wez fork) src/main.cpp, AtomDefs.h | https://github.com/wez/atomicparsley | de facto |
| Bento4 | Ap4MehdAtom/Ap4MfhdAtom/Ap4MfroAtom/Ap4TfraAtom.cpp | https://github.com/axiomatic-systems/Bento4 | de facto |
| ExifTool | QuickTime tag tables (ItemList, UserData, Keys) | https://exiftool.org/TagNames/QuickTime.html | de facto (key names, value meanings) |
| MS-SSTR | [MS-SSTR] 2.2.4.x TrunBox etc. (Microsoft Open Specifications) | https://msdn.microsoft.com/en-us/library/ff469478.aspx | free, but only a "strict subset" description of ISO trun |
| W3C-MSE | "ISO BMFF Byte Stream Format" | https://www.w3.org/TR/mse-byte-stream-format-isobmff/ | free; structural rules only, no box layouts |

Not consulted (stated for completeness): the libmp4v2 wiki (Bento4/AtomicParsley/FFmpeg/mutagen were used instead), Apple HLS fMP4
pages (no box-level layouts there), DASH-IF/CMAF documents. ISO's "Publicly Available Standards" list may host an older
14496-12 edition (mutagen's docstring cites a 2005 URL); this was not verified and, per the task, not used.

---

## 1. Box / atom header

| Rule | Layout / value | Status, source |
|---|---|---|
| Header | `size` u32, `type` u32 (4CC), then payload. `size` counts header + payload (+ children). Big-endian everywhere unless stated. | [P] QTFF "Atoms" |
| Minimum size | actual size of an atom cannot be less than 8 | [P] QTFF "Atoms" |
| size == 1 | a u64 `extended size` follows `type` (header = 16 bytes; the u64 covers the whole atom incl. the 16 header bytes). mutagen rejects values < 16. | [P] QTFF "Atoms"; < 16 check [D] mutagen `_atom.py` |
| size == 0 | allowed only for a top-level atom; atom extends to end of file; designates the last atom | [P] QTFF "Atoms" ("normally used only for 'mdat'") |
| FFmpeg quirk | in `mov_read_default`, `a.size = avio_rb64() - 8` after the 8 header bytes were counted; a size of 0 inside a container becomes "rest of the parent" | [D] mov.c `mov_read_default` |
| `type` | 32-bit value, usually 4 ASCII chars; non-ASCII values exist (e.g. 0x00000001). All-lowercase 4CCs are reserved to Apple. The (c) in `(c)nam` is byte 0xA9 (MacRoman), not UTF-8. | [P] QTFF "Atoms", "User data atoms" |
| Unknown types | skip with `size`; never interpret; "Do not conclude that a particular atom is not present until you have parsed all atoms" | [P] QTFF "Atoms", "QuickTime movie files" |
| Parent-dependence | meaning of a type depends on the parent (e.g. `prfl`/`hdlr`/`udta`/`meta`/`name` differ by container) | [P] QTFF "Atoms" |
| Full atom/box | after the header: `version` u8 + `flags` u24; "must always be set to zero unless otherwise specified". Apple does not count them as header. | [P] QTFF "Atoms" |
| `wide` | exactly 8 bytes (size 8, type `wide`); placeholder that may be overwritten by an extended-size header of the following atom | [P] QTFF "Atoms", "Wide atom" |
| `free`, `skip` | header + unused bytes; may be skipped; space reusable | [P] QTFF "Free space atom", "Skip atom" |
| `uuid` | ISO extension box: 16-byte `usertype` follows the header. Apple's QTFF only says UUID atoms may be placed anywhere a succession of atoms is allowed and must not be used for types already defined as 4CC. | layout **[N]**; Apple remark [P] QTFF "Extensibility"; FFmpeg `mov_read_uuid` [D] |
| Container vs leaf | not self-describing: determined by type and parent. Containers that matter for audio: `moov, trak, mdia, minf, dinf, stbl, edts, tref, udta, meta, ilst` + each ilst item, `mvex, moof, traf, mfra`, `wave`; `stsd`/`dref` are full boxes with an entry count whose entries are themselves size+type records. | [P] QTFF "Movie atoms" figures; [D] mutagen `_CONTAINERS` = moov, udta, trak, mdia, meta, ilst, stbl, minf, moof, traf (with `meta` skipping 4 extra bytes) |
| Trailing bytes in a container | FFmpeg loops `while total_size <= parent_size - 8` and skips garbage at the end; QTFF `stsd` warns that some sample descriptions end with 4 zero bytes not otherwise indicated (so always honour the entry size). | [D] mov.c; [P] QTFF "Sample description atom" |
| Nesting guard | FFmpeg aborts at depth > 10 | [D] mov.c |
| Dates | seconds since 1904-01-01 00:00 UTC (UTC "preferably"; older files used local time) | [P] QTFF "Movie header atom" |

## 2. File level

### 2.1 `ftyp`  [P] QTFF "File type compatibility atom"; brands [P] MP4RA brands.csv, 3GPP-244 5.3.4

Layout: header, `major_brand` u32, `minor_version` u32, then `compatible_brands` u32[] to the end of the atom.

- QTFF: optional but "strongly recommended"; if present it must be the first significant atom (before `moov`, `mdat`, `free`, `pnot`). Files before 2004 have none. Major brand must appear in compatible brands; entries of value 0 are placeholders and "should be ignored".
- QTFF: QuickTime `major_brand` = `'qt  '` (two trailing spaces); `minor_version` for QuickTime = BCD year/month, e.g. `20 04 06 00` (June 2004). A file is a QuickTime movie only if `'qt  '` is among the compatible brands.
- FFmpeg decides "ISO vs QuickTime" by `major_brand != 'qt  '` (`c->isom`), which changes how `hdlr` name, audio `stsd`, language and `meta` are read (see 3.6, 4.1) [D] mov.c `mov_read_ftyp`.
- mutagen identifies MP4 audio by `b"ftyp" in header` and `b"mp4" in header` (score) [D].

Brands relevant for audio (MP4RA brands.csv, with its descriptions):

| Brand (4CC) | Meaning | Spec per MP4RA |
|---|---|---|
| `M4A ` | iTunes MPEG-4 audio, protected or not; may contain audio + video + 3g text track + chapter track | iTunes |
| `M4B ` | iTunes audiobook, protected or not (same contents) | iTunes |
| `M4P ` / `M4V ` | MPEG-4 protected audio / protected audio+video | iTunes |
| `mp41`, `mp42` | MP4 version 1 / 2 | ISO/IEC 14496-14 (spec label "MP4v2") |
| `isom` | all files based on ISO Base Media File Format | ISO |
| `iso2` ... `isoc` | versions of the ISO file format (`iso2` = 2004 edition; `iso3..iso9, isoa, isob, isoc, isod` later) | ISO |
| `qt  ` | QuickTime | QT |
| `3gp4 3gp5 3gp6 3gp7 3gp8 3gp9` | 3GPP Release 4..9 basic | 3GPP |
| `3gg6 3gg9`, `3ge6 3ge7 3ge9`, `3gr6 3gr9`, `3gs6 3gs9`, `3gt8 3gt9`, `3gh9`, `3gm9`, `3gf9`, `3g2a` | 3GPP general / extended presentation / progressive download / streaming server / media stream recording / adaptive streaming / media segment / file-delivery profiles; `3g2a` = 3GPP2 | 3GPP |
| `dash`, `msdh`, `msix`, `cmf2 cmfc cmff cmfl cmfs cmfr`, `piff` | DASH / CMAF / PIFF fragmented brands | DASH, CMAF, PIFF |
| `dby1` | MP4 with Dolby content (AC-4, DD+, TrueHD) | Dolby |
| `MSNV` | portable CE products, MP4 with AVC + AAC | IEC 62592 |

3GP profile rules [P] 3GPP-244 5.3.4: brand "shall be one of the profile brands" for `.3gp`; `minor_version` for `3gLZ` brand of release Z.x.y = x*256 + y; readers "should check the compatible-brands list for the identifiers they recognize, and not rely on the file having a particular primary brand".

### 2.2 Top-level atoms

`ftyp`, `moov` (required in a QuickTime file; QTFF: "must contain a movie atom"), `mdat` (zero or more; may exceed 2^32 -> size=1), `free`/`skip`/`wide`, `pnot` (QT preview), `moof`/`mdat` pairs (fragmented), `sidx`, `mfra`, `meta` (file-level), `uuid`. Order is free except `ftyp` first; for progressive playback `moov` should precede `mdat` (recommendation) [P] QTFF "QuickTime movie files".

`moov` content [P] QTFF "Movie atom": required `mvhd` (or `cmov` compressed movie, or `rmra` reference movie - at least one of `mvhd`/`rmra`); optional `prfl`, `clip`, `ctab`, `udta`; `trak`+. `cmov` (compressed movie: child `dcom` = one 32-bit id of a lossless algorithm, child `cmvd` = u32 uncompressed size + compressed `moov` data; the algorithm code values are not listed on the fetched page) [P] QTFF "Compressed movie resources"; `rmra` (reference movie) [P] QTFF "Reference movies". An audio-file reader may treat both as unsupported.

`mdat`: header (16 bytes if size=1) + media data. Offsets in `stco/co64` are absolute **file** offsets, not offsets into `mdat` [P] QTFF "Chunk offset atom".

## 3. Movie structure

### 3.1 `mvhd` (movie header, leaf)  [P] QTFF "Movie header atom" for version 0; **version 1 [N]**, [D] FFmpeg `mov_read_mvhd`, mutagen `_parse_mvhd`

| Field | v0 | v1 | Notes |
|---|---|---|---|
| version, flags | u8, u24 | | flags = 0 |
| creation_time | u32 | u64 | 1904 epoch |
| modification_time | u32 | u64 | |
| timescale | u32 | u32 | units/second; 0 invalid (FFmpeg defaults to 1) |
| duration | u32 | u64 | in timescale units; QTFF: = duration of the longest track. FFmpeg treats all-ones as unknown. |
| preferred rate | s16.16 (4 B) | same | 1.0 = normal |
| preferred volume | 8.8 (2 B) | same | 1.0 = full |
| reserved | 10 B, zero | | |
| matrix | 36 B = 9 x u32 (a b u c d v x y w; 16.16 except u v w 2.30) | | |
| preview time, preview duration, poster time, selection time, selection duration, current time | 6 x u32 | | |
| next track ID | u32 | | 0 is not a valid track ID |

### 3.2 `trak`, `tkhd`  [P] QTFF "Track atom", "Track header atom"; v1 **[N]**/[D] FFmpeg `mov_read_tkhd`

`trak` requires `tkhd` and `mdia`; optional `prfl, tapt, clip, matt, edts, tref, txas, load, imap, udta`. (QTFF lists them; `meta` inside `trak` is allowed for QuickTime metadata, see 6.)

`tkhd` v0: version u8, flags u24, creation u32, modification u32, track_ID u32 (0 not allowed), reserved u32 (0), duration u32 (movie timescale; = sum of the track's edits, or sum of sample durations converted if no edit list), reserved 8 B, layer s16, alternate_group s16 (0 = none), volume 8.8, reserved u16, matrix 36 B, width 16.16, height 16.16. v1 [D]: creation u64, modification u64, track_ID u32, reserved u32, duration u64.
`tkhd` flags (u24) [P]: 0x0001 track enabled, 0x0002 in movie, 0x0004 in preview, 0x0008 in poster.

### 3.3 `tref`  [P] QTFF "Track reference atoms", "Track reference type atom"

`tref` contains one atom per reference type; each atom's payload is a list of u32 track IDs (count = (size - 8) / 4). Reference index 0 means "no reference". References point from the recipient to the source track. Types in QTFF: `chap` (chapter list, usually references a text track), `scpt` (transcript), `sync`, `tmcd`, `hint`, `cdsc`, `clcp`, `fall`, `folw`, `forc`, `ssrc`. MP4RA track-references.csv adds ISO types (`dpnd`, `ipir`, `mpod`, `font`, `subt`, `thmb`, `auxl`, `adda`, `adrc`, `aest`, `rndr`, ...).

### 3.4 `mdia`, `mdhd`, `hdlr`, `elng`  [P] QTFF "Media atom", "Media header atom", "Handler reference atom", "Extended language tag atom"

`mdia`: required `mdhd`; optional `elng`, `hdlr`, `minf`, `udta`. (ISO requires `hdlr`; FFmpeg tolerates absence.)

`mdhd` v0 [P]: version u8, flags u24 (0), creation u32, modification u32, timescale u32, duration u32, language u16, quality u16. v1 [D] (FFmpeg `mov_read_mdhd`, mutagen): creation u64, modification u64, timescale u32, duration u64, then language u16, quality/pre_defined u16. FFmpeg rejects version > 1; treats duration 0xFFFFFFFF (v0) / all-ones (v1) as unknown; timescale <= 0 -> 1.

`language` u16:
- ISO form: bit 15 = 0, then three 5-bit values, each = lowercase letter - 0x60 (ISO 639-2/T), MSB-first: `((c1-0x60)<<10)|((c2-0x60)<<5)|(c3-0x60)`. Example `jpn` -> 0x2A0E. [P] QTFF "Language code values"; 3GPP-244 8.2 (same packing, "Pad" bit + `unsigned int(5)[3]`).
- Macintosh form: value < 0x400 (table in QTFF "Language code values": 0 English, 1 French, 2 German, 3 Italian, 4 Dutch, 5 Swedish, 6 Spanish, 7 Danish, 8 Portuguese, 9 Norwegian, 10 Hebrew, 11 Japanese, 12 Arabic, 13 Finnish, 14 Greek, 15 Icelandic, 16 Maltese, 17 Turkish, 18 Croatian, 19 Traditional Chinese, 20 Urdu, 21 Hindi, 22 Thai, 23 Korean, 24 Lithuanian, 25 Polish, 26 Hungarian, 27 Estonian, 28 Latvian, 29 Sami, 30 Faroese, 31 Farsi, 32 Russian, 33 Simplified Chinese, 34 Flemish, 35 Irish, 36 Albanian, 37 Romanian, 38 Czech, 39 Slovak, 40 Slovenian, 41 Yiddish, 42 Serbian, 43 Macedonian, 44 Bulgarian, 45 Ukrainian, 46 Belarusian, 47 Uzbek, 48 Kazakh, 49 Azerbaijani, 50 AzerbaijanAr, 51 Armenian, 52 Georgian, 53 Moldavian, 54 Kirghiz, 55 Tajiki, 56 Turkmen, 57 Mongolian, 58 MongolianCyr, 59 Pashto, 60 Kurdish, 61 Kashmiri, 62 Sindhi, 63 Tibetan, 64 Nepali, 65 Sanskrit, 66 Marathi, 67 Bengali, 68 Assamese, 69 Gujarati, 70 Punjabi, 71 Oriya, 72 Malayalam, 73 Kannada, 74 Tamil, 75 Telugu, 76 Sinhala, 77 Burmese, 78 Khmer, 79 Lao, 80 Vietnamese, 81 Indonesian, 82 Tagalog, 83 MalayRoman, 84 MalayArabic, 85 Amharic, 87 Galla/Oromo (Apple lists 87 for both; 86 is absent), 88 Somali, 89 Swahili, 90 Kinyarwanda, 91 Rundi, 92 Nyanja, 93 Malagasy, 94 Esperanto, 128 Welsh, 129 Basque, 130 Catalan, 131 Latin, 132 Quechua, 133 Guarani, 134 Aymara, 135 Tatar, 136 Uighur, 137 Dzongkha, 138 Javanese Roman, 0x7FFF = unspecified). Text tied to a Mac code is MacRoman-style Mac text encoding.
- Rule of thumb for a reader [P]+[D]: `>= 0x400` and `!= 0x7FFF` -> packed ISO; else Mac index (FFmpeg `ff_mov_lang_to_iso639`, isom.c table).
- `elng` (full atom: version u8, flags u24, then an RFC 4646/BCP 47 tag string, to end of atom; optional, at most one per media; overrides `mdhd` language when inconsistent; no validation required; readers must cope with invalid tags). [P] QTFF "Extended language tag atom".

`hdlr` [P] QTFF "Handler reference atom" - **QuickTime layout** (media handler): version u8, flags u24, component_type u32 (`'mhlr'` media handler or `'dhlr'` data handler - "only two values are valid"), component_subtype u32 (media type: `soun`, `vide`, `text`, `sbtl`, `subt`, `meta`, `tmcd`, ...), component_manufacturer u32 (0), component_flags u32 (0), component_flags_mask u32 (0), component_name = **counted (Pascal) string** (may be empty).
**ISO layout** [N] / [D]: version/flags, `pre_defined` u32 (=0, occupies the QuickTime component_type slot), `handler_type` u32 (same slot as component_subtype), `reserved` u32[3], `name` = **null-terminated UTF-8** (may be empty). Evidence: FFmpeg writes this (movenc `mov_write_itunes_hdlr_tag`: size 33 = 12 + 4+4 + 12 + 1), and reads both: the name is treated as Pascal string when `!isom && name[0] == name_size - 1` [D] mov.c `mov_read_hdlr`. mutagen reads `data[8:12] == b"soun"` (the handler_type at offset 8 of the payload incl. version/flags) [D].
Handler types [P] MP4RA handlers.csv: `soun` Audio (ISO), `vide`, `text` (3GPP), `sbtl` (QT subtitle), `subt` (ISO subtitles), `meta` (ISO metadata), `null`, `hint`, `tmcd` (Apple timecode), `ID32` (ID3v2 meta handler, id3v2), `clcp` (QT closed caption), `musi`, `MPEG`, `sprt`, `strm`, `twen`, `qd3d` (QT), `mdir`/`mdta` are **not listed** in handlers.csv (see 6.2). 3GPP-244 5.4.3: `vide`, `soun`, `text`, `sdsm`.

### 3.5 `minf`, `smhd`, `dinf`/`dref`  [P] QTFF "Media information atoms", "Sound media information header atom", "Data information atom", "Data references"

- `minf` holds the handler-specific header: `smhd` for sound (`vmhd` video, `gmhd` base/text). `smhd`: version u8, flags u24, balance 8.8 s16, reserved u16 (note: QTFF calls `balance` a 16-bit integer; ISO fixed-point 8.8 [N]).
- `dinf` -> `dref`: version u8, flags u24, entry_count u32, then entries each formatted like an atom: size u32, type u32, version u8, flags u24, data. QTFF types: `alis` (Mac alias), `rsrc` (deprecated), `url ` (C string URL, possibly followed by more data). **Flag 0x000001 = "self reference"**: media data is in the same file as the `moov` (set to 1 even for other forks on Macintosh). MP4RA data-references.csv adds `urn ` and `imdt`, `snim` (ISO). ISO convention [D/N]: a self-contained `url ` entry has flags=1 and **no payload** (entry size 12) - FFmpeg `mov_read_dref` handles `url ` with flag 1 as "this file". A reader that only supports self-contained files should require every used `dref` entry to have flag bit 0 set.
- `data_reference_index` in each sample entry selects the `dref` entry (1-based).

### 3.6 `stbl` and its tables  [P] QTFF "Sample table atom" and the table pages; `stz2` and `co64` [N]/[D]

`stbl` children: `stsd`, `stts`, `ctts`, `cslg`, `stss`, `stps`, `stsc`, `stsz` (or `stz2`), `stco` (or `co64`), `sdtp`, `stsh`; recent additions `sgpd`, `sbgp` (QTFF Appendix G). If the track references data, `stsd`, `stsz`, `stsc`, `stco` are required; "all subtables use the same total sample count". `stsd` needs >= 1 entry. No `stss` = all samples are sync samples. All are full atoms (version u8 = 0, flags u24 = 0 "set this field to 0").

| Atom | Body after version/flags | Status/source |
|---|---|---|
| `stsd` | entry_count u32, then entries: size u32, data-format 4CC u32, reserved 6 B (0), data_reference_index u16, then format-specific fields/atoms. Honour each entry's size. | [P] QTFF "Sample description atom" |
| `stts` | entry_count u32; entries {sample_count u32, sample_duration u32}; `DT(n+1) = DT(n) + delta(n)`; deltas non-negative; sum = media duration (before edit list) | [P] QTFF "Time-to-sample atom/table" (QTFF's layout table has a typo: shows Type = 'ctts' for stts) |
| `stsc` | entry_count u32; entries {first_chunk u32 (1-based), samples_per_chunk u32, sample_description_id u32 (1-based)}; each entry applies from `first_chunk` until the next entry's first_chunk-1 | [P] QTFF "Sample-to-chunk atom/table" |
| `stsz` | sample_size u32 (0 = table follows; else all samples that size and **no table**), entry_count u32 (= sample count), then entry_count x u32 | [P] QTFF "Sample size atom" |
| `stz2` | reserved u24, field_size u8 (4, 8 or 16), sample_count u32, then sample_count entries of field_size bits, packed MSB-first (4-bit: two per byte, high nibble first, pad to byte) | **[N]**; [D] FFmpeg `mov_read_stsz` (also accepts 32); not in QTFF |
| `stco` | entry_count u32; entries u32 absolute file offsets of chunks (first = chunk 1) | [P] QTFF "Chunk offset atom" |
| `co64` | as `stco` but u64 entries; "used in place of" `stco`; only one of them in an `stbl` | name/rule [P] QTFF note under "Chunk offset atom"; layout [D] FFmpeg (`atom.size-8)/8`) |
| `ctts` | entry_count u32; entries {sample_count u32, composition offset u32 (v0) / s32 (v1)}; not needed for most audio | QTFF "Composition offset atom"; v1 signedness [D] |
| `stss` | entry_count u32 + u32 sample numbers | [P] QTFF "Sync sample atom" |
| `sgpd`/`sbgp` | used for `roll` (AAC/Opus priming); see 5 | [P] QTFF Appendix G pages "Sample group description atom", "Sample-to-group atom" |

Chunk/sample location algorithm (derivable from the tables): sample -> chunk via `stsc` runs; chunk offset from `stco/co64`; sample offset = chunk offset + sum of previous sample sizes in the chunk (`stsz`). Sample time via `stts` (+ `ctts` for composition). (Compressed-audio caveat for QuickTime compression ID 0: see 4.1.)

### 3.6a `saio` and `iloc`: further absolute positions  **[N]** ISO 14496-12; [D] FFmpeg n8.0 `mov.c`, `mov_read_saio`, `mov_read_iloc`

| Box | Layout behind version and flags |
|---|---|
| `saio` | flag 0x000001: u32 `aux_info_type`, u32 `aux_info_type_parameter`; u32 entry count; per entry the offset, u32 in version 0, u64 in version 1. Inside a `stbl` the offsets are positions in the file |
| `iloc` | u8: offset size (high nibble), length size; u8: base offset size, index size (versions 1 and 2, else reserved); item count u16 (u32 in version 2); per item: item ID u16 (u32 in version 2), in versions 1 and 2 a u16 whose low 4 bits are the construction method (0 = position in the file, 1 = in `idat`), u16 data reference index (0 = this file), base offset, u16 extent count; per extent: index (with an index size), offset, length. The position is base offset + extent offset. The sizes are 0, 4 or 8 |

**`saio` in a `traf`.** Its offsets are not positions in the file: they count from the base data offset of the track fragment (chapter 8, `tfhd`), as the runs do.
[D] FFmpeg n8.0 `mov_read_saio` (https://raw.githubusercontent.com/FFmpeg/FFmpeg/n8.0/libavformat/mov.c, fetched 2026-12-26) adds the base data offset of the
fragment to every entry it reads while it is in a fragment.

No free source says from where the positions of an `iloc` count that stands inside a `moof` (**[N]**).

### 3.7 `edts` / `elst`  [P] QTFF "Edit atom", "Edit list atom/table"; v1 **[N]**/[D] FFmpeg `mov_read_elst`

`elst`: version u8, flags u24, entry_count u32, entries v0 {track_duration u32 (**movie** timescale), media_time s32 (**media** timescale; -1 = empty edit), media_rate 16.16 s32}; v1 {track_duration u64, media_time s64, media_rate 16.16}. QTFF rules: media rate cannot be 0 or negative; last edit should never be empty; difference between movie duration and track duration is an implicit empty edit; no `edts`/`elst` = whole media is used; an empty edit offsets the start. FFmpeg tolerates a wrong `entry_count` by deriving it from the atom size (12 / 20 bytes per entry).

### 3.8 `udta` generalities  [P] QTFF "User data atoms"

At most one `udta` directly under a `moov` or `trak`. Children are atoms (type + payload); unrecognised ones are ignored. Details in 6.1. (QTFF does not mention the legacy 32-bit zero terminator of a user-data list; handle `size < 8` at the end of a container as end-of-list, as FFmpeg effectively does [D].)

---

## 4. Audio sample entries (`stsd` entries of a `soun` track)

### 4.1 Common entry shape and the QuickTime v0/v1/v2 vs ISO conflict

Offsets are inside the entry (entry starts at its `size` field):

| Off | Size | Field | QuickTime v0/v1 | QuickTime v2 | ISO AudioSampleEntry [N]/[D] |
|---|---|---|---|---|---|
| 0 | 4 | size | | | |
| 4 | 4 | data format (4CC) | | | = box type |
| 8 | 6 | reserved | 0 | 0 | 0 |
| 14 | 2 | data_reference_index | | | |
| 16 | 2 | **version** | 0, 1 ("Currently 0 or 1") | 2 | ISO: `entry_version` (0; 1 exists in later ISO editions with `srat`/`chnl`) |
| 18 | 2 | revision level | 0 | 0 | ISO: reserved |
| 20 | 4 | vendor | 0 | 0 | ISO: reserved (together bytes 16..23 = `reserved[2]` u32) |
| 24 | 2 | number of channels | 1 or 2 ("higher numbers not supported" in v0/v1 text) | **always3** = 3 | `channelcount` (default 2) |
| 26 | 2 | sample size (bits) | 8 or 16 (>16 bit formats store 16 and use v1) | **always16** = 16 | `samplesize` (default 16) |
| 28 | 2 | compression ID | 0; **-2 (0xFFFE)** = redefined sample tables (v1 only) | **alwaysMinus2** = 0xFFFE | `pre_defined` = 0 |
| 30 | 2 | packet size | 0 | **always0** = 0 | reserved = 0 |
| 32 | 4 | sample rate, 16.16 | integer part "should match the media's time scale"; rates > 65535 "not supported" | **always65536** = 0x00010000 | `samplerate` = rate << 16; integer part is only 16 bits |

Sources: QTFF "Sound sample description version 0/1/2" and their field sub-pages [P]; ISO column [D] mutagen `_as_entry.py` (reads exactly this for every ISO entry: skip 6+2, skip 8, channels u16, sample_size u16, skip 2+2, `sample_rate = u32 >> 16`), FFmpeg `mov_parse_stsd_audio`, ETSI-366 F.3.1 / OPUS-ISO / ALAC (all show the same 36-byte AudioSampleEntry).

- **Version 1** adds 16 bytes after offset 36 (QTFF): samples_per_packet u32 (frame duration in media timescale when timescale = sample rate; uncompressed: 1), bytes_per_packet u32, bytes_per_frame u32, bytes_per_sample u32 (1 for 8-bit, else 2). With compression ID -2 (QuickTime 4.1+ VBR rule): one **compressed frame = one media sample**; `stsc`/`stco` point to frames, `stsz` holds frame sizes, `stts` frame durations; `bytes_per_packet`/`bytes_per_frame` are reserved = 0; for compression ID 0 the sample tables pretend 1-byte uncompressed samples. "File readers only need to check to see if samplesPerPacket is 0." QTFF: v1 fields do not mean the same for compressed/uncompressed audio.
- **Version 2** [P] QTFF v2 page lists, after `vendor` (offset 20): always3 u16, always16 u16, alwaysMinus2 u16, always0 u16, always65536 u32, **sizeOfStructOnly u32** (= offset to extensions; 72 for an unextended v2 entry), **audioSampleRate = 64-bit IEEE float (QTFF page omits this field from its list; confirmed by [D] FFmpeg: `av_int2double(avio_rb64())`)**, numAudioChannels u32, always7F000000 u32, constBitsPerChannel u32, formatSpecificFlags u32, constBytesPerAudioPacket u32, constLPCMFramesPerAudioPacket u32. Format `lpcm` for PCM; format flags: float 0x1, big-endian 0x2, signed int 0x4, packed 0x8, aligned-high 0x10, non-interleaved 0x20, non-mixable 0x40; Apple Lossless flags 1..4 = 16/20/24/32-bit source. `const*` fields are zero when not constant (e.g. AAC).
- **Extensions** (all versions >= 1): atoms appended after the fixed part, "standard [size, type]" (for v2 starting at `sizeOfStructOnly`): `wave` (siDecompressionParam; for `mp4a` contains in order `frma`, `mp4a`, `esds`, terminator atom), `frma` (u32 original format), `esds`, `chan` (channel layout), terminator atom = 8 bytes with size 8 and **type 0x00000000** [P] QTFF "Sound sample description extensions", "siDecompressionParam atom", "Format atom", "Terminator atom". The QTFF `mp4a` description (compression ID -2, `wave`/`esds`) is the QuickTime packaging; ISO/MP4 files put `esds` directly in the `mp4a` entry.
- **Which layout applies?** Apple documents only the QuickTime layout; ISO's differs from QuickTime v1/v2 in the bytes at offsets 16..23 and in that ISO entry_version 1 appends different data. FFmpeg's rule [D] mov.c: read v1/v2 extra fields iff `!isom` (major brand is `qt  `), or compatible brands contain `qt  `, or (the `stsd` full-box version is 0 and the entry version > 0). For an audio-tag reader: use brand `M4A /mp42/isom/3gp*` => ISO shape (v0 only); `qt  ` => honour entry version 0/1/2.
- Practical derivations: channels/sample rate from the entry are only hints; the authoritative values are in the codec config (ASC for AAC, `dac3/dec3`, `dOps`, `dfLa` STREAMINFO, ALAC cookie), because the 16.16 field cannot hold rates > 65535 (FLAC-ISO: store 48000 for 96k/192k; AC-3 rate and EC-3 `fscod2` also not representable) and ETSI-366 says ChannelCount/SampleSize of ac-3/ec-3 entries "shall be ignored".

Sound format codes in QuickTime (QTFF "Sound sample descriptions" table) [P]: `NONE`/0x00000000 (treat as `raw `/`twos` by sample size), `raw ` (8-bit offset binary, 128 = silence), `twos` (16-bit BE signed), `sowt` (16-bit LE), `in24`, `in32`, `fl32`, `fl64`, `ulaw`, `alaw`, `ima4`, `MAC3`, `MAC6`, `QDMC`, `QDM2`, `Qclp`, `dvca`, `0x6D730002` (MS ADPCM), `0x6D730011` (DVI IMA), `0x6D730055` (MPEG-1 layer 3 CBR, pre-QT 4.1), `.mp3` (layer 3 CBR+VBR, QT 4.1+), `mp4a` (AAC), `ac-3` (AC-3/E-AC-3 in QT), `lpcm` (v2). MP4RA sample-entries*.csv [P] additionally registers audio entries: `mp4a` (MPEG-4 Audio, OTI 0x40 "others"), `alac`, `ac-3`, `ec-3`, `ac-4`, `Opus`, `fLaC`, `samr`, `sawb`, `sawp`, `sevc`, `sqcp`, `ssmv`, `dtsc dtsh dtsl dtse`, `mlpa`, `mha1 mha2`, `ipcm`, `fpcm`, `twos`, `raw `, `enca` (encrypted audio), `ulaw alaw fl32 fl64 in24 in32 lpcm ima4 QDMC QDM2` (QT), `tmcd`, `tx3g`, `wvtt`, `stpp`, `sbtt`; `ec+3` is "withdrawn". `.mp3` and `sowt` are **not** in the MP4RA CSVs (QTFF only). MP4RA config boxes (sample-entries-boxes.csv): `esds` (MP4v2), `dac3` / `dec3` (ETSI AC-3), `dac4` (ETSI AC-4), `dfLa` (FLAC), `dmlp` (Dolby MLP), `mhaC`, `btrt`, `chnl`, `srat`, `dmix`, `leqi`, `pdc1`, `pdi1`. **`dOps` and an ALAC config box are not in the CSVs** (the Opus spec is cited via `specifications.json` -> RFC 6716 / encapsulation doc).

### 4.2 AAC / MPEG-4 audio: `mp4a` + `esds`

`esds` (leaf, full box) [P] QTFF "MPEG-4 elementary sound stream descriptor atom" (says only: contains an ES descriptor "defined in ISO/IEC FDIS 14496", with version/flags u32 = 0); layout of the descriptors **[N]**; [D] FFmpeg `ff_mov_read_esds`/`ff_mp4_read_dec_config_descr`, mutagen `_as_entry.py`:

```
esds payload:  version u8 (=0, mutagen rejects != 0), flags u24
  descriptor := tag u8, length (expandable), body
  length: up to 4 bytes; each byte = 7 data bits, MSB 1 = another byte follows (FFmpeg reads <=4; mutagen errors if the 4th byte still has the MSB set)
  ES_Descriptor        tag 0x03: ES_ID u16, streamDependenceFlag(1) URL_Flag(1) OCRstreamFlag(1) streamPriority(5),
                                  [dependsOn_ES_ID u16 if dep flag] [URLlength u8 + URLstring if URL flag] [OCR_ES_Id u16 if OCR flag],
                                  then DecoderConfigDescriptor
                       (FFmpeg: if the first tag is not 0x03 it reads a bare u16 ES_ID and continues - QuickTime-style files)
  DecoderConfigDescriptor tag 0x04: objectTypeIndication u8, streamType(6) upStream(1) reserved(1),
                                  bufferSizeDB u24, maxBitrate u32, avgBitrate u32, [DecoderSpecificInfo]
  DecoderSpecificInfo  tag 0x05: bytes = AudioSpecificConfig (for OTI 0x40 and streamType 5); length may be wrong in the wild
                                  (mutagen continues parsing if the inner parse is shorter than the stated length)
  SLConfigDescriptor   tag 0x06: normally length 1, value 0x02 (not needed to read audio)
```

Tags: 0x01 ObjectDescriptor, 0x02 InitialObjectDescriptor, 0x03 ES_Descriptor, 0x04 DecoderConfigDescriptor, 0x05 DecoderSpecificInfo, 0x06 SLConfigDescriptor [D] FFmpeg isom.h `MP4*DescrTag`.
streamType 0x05 = AudioStream [P] MP4RA stream-types.csv (01 OD, 02 clock reference, 03 scene description, 04 visual, 05 audio, 06 MPEG-7, 07 IPMP, 08 OCI, 09 MPEG-J, 0A interaction, 0B IPMP tool, 0C font data, 0D streaming text, 20-3F user private, 00 forbidden).

objectTypeIndication (OTI) for audio [P] MP4RA oti.csv (hex): `40` Audio ISO/IEC 14496-3 (AAC and all MPEG-4 audio), `66` ISO/IEC 13818-7 Main, `67` 13818-7 LC, `68` 13818-7 SSR, `69` ISO/IEC 13818-3 (MPEG-2 audio, e.g. MP3 at low rates), `6B` ISO/IEC 11172-3 (MPEG-1 audio, MP3/MP2), `A5`/`A6` and `AE` "withdrawn, unused, do not use" (were AC-3 / E-AC-3 / AC-4), `A7` DRA, `A8` ITU G.719, `A9 AA AB AC` DTS-HD, `AD` Opus, `AF` Auro-Cx, `A0` EVRC, `A1` SMV, `E1` 13K, `00` forbidden, `FF` no object type, `C0-E0` and `E2-FE` user private. FFmpeg additionally maps non-standard `DD` (Vorbis, gpac) [D].
No DecoderSpecificInfo is defined for OTI `0x69` / `0x6B` (FFmpeg returns early; it cites 14496-3:2009 9.D.2.2) [D].
RFC 6381 [P]: codecs string = `mp4a.<OTI hex>[.<audioObjectType decimal>]`, e.g. AAC-LC `mp4a.40.2`.

**AudioSpecificConfig** (the DecoderSpecificInfo body). Free primary source: **none** (RFC 3640/6416 only reference "AudioSpecificConfig() as defined in ISO/IEC 14496-3"; RFC 6416 7.4.1.5-7.4.1.8 give LATM `config=` hex examples and explain hierarchical signalling in prose). De facto: MMW (basic header + tables), FFmpeg `mpeg4audio.c` (full), mutagen `_as_entry.py` (full incl. GASpecificConfig). Bit layout (MSB first) [D]:

```
audioObjectType            5 bits ; if == 31 (escape): audioObjectTypeExt 6 bits, AOT = 32 + ext
samplingFrequencyIndex     4 bits ; if == 0xF: samplingFrequency 24 bits (explicit Hz) ; index 13, 14 reserved
channelConfiguration       4 bits
-- explicit hierarchical signalling (SBR / PS):
if AOT == 5 (SBR) or AOT == 29 (PS):
    extensionAudioObjectType = 5 ; sbrPresent = 1 ; (AOT 29 => psPresent = 1)
    extensionSamplingFrequencyIndex 4 bits (+24 bits if 0xF)   -- the SBR (output) rate; the first rate above was the core rate
    audioObjectType = (5 bits, +6 if 31)                        -- the core codec AOT
    if core AOT == 22 (ER BSAC): extensionChannelConfiguration 4 bits
-- AOT-specific config:
GASpecificConfig for AOT 1,2,3,4,6,7,17,19,20,21,22,23:
    frameLengthFlag 1 (0 -> 1024 samples/frame, 1 -> 960; AOT 23/39 ER LD/ELD: 512/480)
    dependsOnCoreCoder 1 ; if 1: coreCoderDelay 14
    extensionFlag 1
    if channelConfiguration == 0: program_config_element() (carries real channel count)
    if AOT == 6 or 20: layerNr 3
    if extensionFlag: [AOT 22: numOfSubFrame 5, layer_length 11] [AOT 17,19,20,23: 3 resilience flags] extensionFlag3 1 (must be 0)
if AOT in {17,19,20,21,22,23,24,25,26,27,39}: epConfig 2 bits (2 and 3 unsupported)
-- backward-compatible implicit signalling (only if the hierarchical form was NOT used and >= 16 bits remain):
syncExtensionType 11 bits == 0x2B7 :
    extensionAudioObjectType (5 bits, +6 if 31)
    if == 5: sbrPresentFlag 1 ; if 1: extensionSamplingFrequencyIndex 4 (+24)
             then if >= 12 bits left: syncExtensionType 11 == 0x548 -> psPresentFlag 1
    if == 22: sbrPresentFlag 1 ; if 1: extension frequency ; extensionChannelConfiguration 4
```

Facts and quirks [D]: SBR may be implicit (no signalling: AAC-LC at <= 24 kHz core could be HE-AAC; mutagen/FFmpeg then report core rate; the real output rate is 2x - FFmpeg decides after decoding). `ps` requires `sbr`; FFmpeg limits implicit PS to mono AAC-LC. FFmpeg special-cases AOT 29 as "old MP3onMP4 draft" when the next bits look like a layer config. FFmpeg scans bit-by-bit for 0x2B7 ("while bits_left > 15") because GASpecificConfig is not fully parsed there; mutagen parses GASpecificConfig properly (needed anyway to read the PCE). AOT >= 32: `Layer-1` (32), `Layer-2` (33), `Layer-3` (34), ALS (36), ER AAC ELD (39), USAC (42/45). ALS has its own header after the ASC (magic `ALS\0`, sample rate u32, samples u32, channels-1 u16) overriding the ASC values.

AOT table (MMW + mutagen names) [D]: 0 Null, 1 AAC Main, 2 AAC LC, 3 AAC SSR, 4 AAC LTP, 5 SBR, 6 AAC Scalable, 7 TwinVQ, 8 CELP, 9 HVXC, 10-11 reserved, 12 TTSI, 13 Main synthetic, 14 Wavetable synthesis, 15 General MIDI, 16 Algorithmic synthesis & audio FX, 17 ER AAC LC, 18 reserved, 19 ER AAC LTP, 20 ER AAC scalable, 21 ER TwinVQ, 22 ER BSAC, 23 ER AAC LD, 24 ER CELP, 25 ER HVXC, 26 ER HILN, 27 ER Parametric, 28 SSC, 29 PS, 30 MPEG Surround, 31 escape, 32 Layer-1, 33 Layer-2, 34 Layer-3, 35 DST, 36 ALS, 37 SLS, 38 SLS non-core, 39 ER AAC ELD, 40 SMR Simple, 41 SMR Main, 42 USAC (no SBR), 43 SAOC, 44 LD MPEG Surround, 45 USAC.
samplingFrequencyIndex [D] MMW/FFmpeg/mutagen: 0 96000, 1 88200, 2 64000, 3 48000, 4 44100, 5 32000, 6 24000, 7 22050, 8 16000, 9 12000, 10 11025, 11 8000, 12 7350, 13/14 reserved, 15 explicit.
channelConfiguration: 0 = defined in AOT-specific config (PCE); 1 mono (C); 2 stereo (L R); 3 (C L R); 4 (C L R + back C); 5 (C L R Ls Rs); 6 (5.0 + LFE) = 6 ch; 7 = 8 ch (7.1: C L R, side L/R, back L/R, LFE); 8-15 "reserved" per MMW. FFmpeg's table (newer 14496-3 editions) [D]: 11 -> 7 ch (3/3.1), 12 -> 8 ch (3/2/2.1), 13 -> 24 ch, 14 -> 8 ch; 8..10 invalid.

### 4.3 `alac`  [P] ALAC document; QuickTime `wave` form also [P]

Entry `alac` = AudioSampleEntry (36 bytes; "sample size = source pcm bitdepth", sample rate as 16.16 field; for some files the entry values default to 44100/2 ch and the cookie is authoritative - mutagen comment [D]) followed by a child box:
`alac` box (full box): size u32 (= 12 + 24 [+ 24] = 36 or 60), type `alac`, version/flags u32 = 0, then the **magic cookie** = ALACSpecificConfig (24 bytes, big-endian): frameLength u32 (4096 default), compatibleVersion u8 (**must be 0**; mutagen stops if != 0), bitDepth u8 (<= 32), pb u8 (40), mb u8 (10), kb u8 (14), numChannels u8, maxRun u16 (255), maxFrameBytes u32 (0 = unknown), avgBitRate u32 (0 = unknown), sampleRate u32. Optional ALACChannelLayoutInfo (24 bytes): size u32 (24), `chan` u32, versionFlags u32 (0), channelLayoutTag u32, reserved u32, reserved u32. Absent layout: 1 ch mono, 2 ch L R, > 2 discrete. Layout tags: Mono (100<<16)|1, Stereo (101<<16)|2, MPEG_3_0_B (113<<16)|3, MPEG_4_0_B (116<<16)|4, MPEG_5_0_D (120<<16)|5, MPEG_5_1_D (124<<16)|6, AAC_6_1 (142<<16)|7, MPEG_7_1_B (127<<16)|8.
Older ("compatibility") form: the cookie is wrapped in `wave`-style atoms: `frma` (12 bytes, format `alac`) + `alac` (36 bytes: size, `alac`, version/flags, 24-byte cookie) + terminator (8 bytes, size 8, type 0). Readers must accept both; the cookie is "contiguous set of bytes". `alac` in an `.m4a` uses `M4A ` brand [D].

### 4.4 `ac-3` / `ec-3`  [P] ETSI-366 Annex F

- Track rules: handler `soun`, `smhd` present; entry is `AC3SampleEntry` (type `ac-3` = 0x61632d33) or `EC3SampleEntry` (`ec-3` = 0x65632d33), shaped like AudioSampleEntry (reserved[6]=0, data-reference-index, reserved[2], ChannelCount=2, SampleSize=16, reserved, SamplingRate (16 bits) + reserved 16 bits). **ChannelCount and SampleSize "shall be ignored".** `mdhd` timescale and SamplingRate **shall equal** the bitstream sample rate in Hz. AC-3/E-AC-3 **shall not** be signalled with `mp4a` + an OTI (prohibited; so OTIs A5/A6 are never legitimate). AC-3 sample = exactly one syncframe; E-AC-3 sample = the syncframes needed for 6 audio blocks of every substream starting with independent substream 0; `stts` sample_delta shall be **1536**; samples are byte-aligned (up to 7 zero pad bits). Syncword 0x0B77 (big-endian, strongly recommended) or 0x770B (little-endian, valid).
- `dac3` (plain Box, 3 payload bytes; box type 0x64616333): `fscod`(2) `bsid`(5) `bsmod`(3) `acmod`(3) `lfeon`(1) `bit_rate_code`(5) `reserved`(5, =0). fscod 00=48, 01=44.1, 10=32 kHz, 11 reserved. acmod channel arrays: 000 1+1 (2 ch: Ch1 Ch2), 001 1/0 (1: C), 010 2/0 (2), 011 3/0 (3), 100 2/1 (3), 101 3/1 (4), 110 2/2 (4), 111 3/2 (5); total channels = Nfchans + lfeon. bit_rate_code 0..18 -> 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640 kbit/s. Sources: ETSI-366 F.4, Tables 4.1, 4.3, F.4.1.
- `dec3` (plain Box, type 0x64656333): `data_rate`(13, kbit/s of whole stream = sum of substreams, max if VBR) `num_ind_sub`(3, value = number of independent substreams - 1); then for i in 0..num_ind_sub: `fscod`(2) `bsid`(5) `reserved`(1) `asvc`(1: 1 = associated service) `bsmod`(3) `acmod`(3) `lfeon`(1) `reserved`(3) `num_dep_sub`(4), then if `num_dep_sub > 0`: `chan_loc`(9) else `reserved`(1); finally reserved bits to the end. So each substream record is 24 or 32 bits (byte-aligned). `chan_loc` bits: 0 Lc/Rc, 1 Lrs/Rrs, 2 Cs, 3 Ts, 4 Lsd/Rsd, 5 Lw/Rw, 6 Lvh/Rvh, 7 Cvh, 8 (MSB) LFE2. Rest of ETSI-366 F.6.2 gives the same-value-as-bitstream rules. For E-AC-3 `fscod`=11 means reduced rates (24/22.05/16 kHz via `fscod2` in the bitstream - not in `dec3`): take the rate from the entry/`mdhd` timescale [D] mutagen comment.
- mutagen decodes `dac3` only (channels via acmod+lfeon, bitrate via bit_rate_code) [D].

### 4.5 `Opus` / `dOps`  [P] OPUS-ISO (v0.6.8 "incomplete")

- Handler `soun`, `smhd` required, sample entry `Opus` (`OpusSampleEntry` extends AudioSampleEntry), exactly one `dOps` child. `channelcount` = M+N (coupled + stream count; = OutputChannelCount for family 0 mono/stereo), `samplesize` = 16, `samplerate` = 48000<<16 (always 48 kHz regardless of input rate). No brand is defined; the `iso2` brand is the minimum example (roll groups).
- `dOps` is a plain **Box (not a full box)**: `Version` u8 (**shall be 0**; a reader that does not know a version "shall not read the fields after this"), `OutputChannelCount` u8, `PreSkip` u16 (samples at 48 kHz; "at least 80 ms worth"; informational - trimming is done by the edit list), `InputSampleRate` u32, `OutputGain` s16 (Q7.8), `ChannelMappingFamily` u8; if family != 0: `StreamCount` u8, `CoupledCount` u8, `ChannelMapping` u8[OutputChannelCount]. All **big-endian** (Ogg OpusHead is little-endian; FFmpeg byte-swaps when building OpusHead) [D] mov.c `mov_read_dops`.
- Samples: one Opus packet per bitstream (self-delimiting framing for all but the last stream, RFC 6716 Appendix B); every sample is a sync sample; pre-roll >= 80 ms via `sgpd`/`sbgp` grouping type `roll` (AudioRollRecoveryEntry, negative roll_distance), never `prol`.
- Duration/trim: track timescale typically 48000; Edit box and `elst` shall be present; single edit: `segment_duration` = number of valid samples, `media_time` = priming samples, `media_rate` = 1<<16. Last sample's duration = valid samples there. segment_duration 0 = to the end for live/fragmented use.
- MP4RA: OTI `AD` = Opus (registered; Opus-in-ISOBMFF "does not define" an `mp4a` encapsulation).

### 4.6 `fLaC` / `dfLa`  [P] FLAC-ISO (v0.0.4)

- Brand: none defined; `isom` minimum. Entry `fLaC` (`FLACSampleEntry`), handler `soun`, exactly one `dfLa`. `channelcount` and `samplesize` = values of STREAMINFO (frame headers must agree). `samplerate` = rate<<16 when <= 65535; for higher rates the greatest regular division (48000 for 96k/192k) else 65535.0 - **read the real rate from STREAMINFO**.
- `dfLa` is a **FullBox** (version 0, flags 0; reader must not parse after an unknown version): a sequence of FLAC metadata blocks to the end of the box: `LastMetadataBlockFlag`(1) `BlockType`(7) `Length`(24) `BlockData[Length]`; the **first block shall be STREAMINFO (type 0, 34 bytes)**; other blocks (e.g. VORBIS_COMMENT type 4, PICTURE type 6) may follow and may be preserved. Everything big-endian. FFmpeg requires atom size >= 42 and warns that non-STREAMINFO blocks are ignored [D].
- Samples: one FLAC frame each (header + subframes + footer); every sample a sync sample; duration = frame blocksize (variable allowed) in `mdhd` timescale.

### 4.7 MP3 in MP4/QuickTime

- ISO/MP4: `mp4a` entry + `esds` with OTI 0x6B (MPEG-1 audio) or 0x69 (MPEG-2 audio); no DecoderSpecificInfo [P] MP4RA OTI list + [D] FFmpeg. Each sample = one MPEG audio frame (reader parses the frame header; `mdhd` timescale = sample rate).
- QuickTime: `.mp3` (QT 4.1+) and `0x6D730055` (pre-4.1) entries [P] QTFF; FFmpeg forces full parsing for `.mp3` v0/v1 non-VBR layouts [D].
- 14496-3 AOT 32/33/34 (Layer 1/2/3 in AOT form) and AOT 29-as-MP3onMP4 exist [D] (FFmpeg table `mp4_audio_types`).

### 4.8 3GP audio entries (for completeness)

`samr`/`sawb` (AMR-NB/WB) + `damr` [P] 3GPP-244 6.5/6.7 (layouts not extracted here); `sawp`, `sevc`, `sqcp`, `ssmv` registered in MP4RA. Text: `tx3g` (3GPP-245).

---

## 5. Encoder delay / priming / gapless

- Historical (Apple): QuickTime assumes an **implicit AAC encoder delay of 2112 samples**; the `elst` media_time starts at the beginning of the delay; a player trims 2112 + 1024-multiples [P] QTFF "Historical solution for implicit encoder delay". MP3/AC-3 have the same problem (no explicit representation).
- Explicit (Apple): `elst` with one entry: media_time = encoder delay (2112 in the example), track_duration = source duration (movie timescale), rate 1.0; plus `sgpd` (version 1, grouping_type `roll`, default_length 2, entry count 1, payload s16 = -1, "typical for AAC") and `sbgp` (version 0, `roll`, entry count 1, sample_count = number of AAC packets, group_description_index 1). Presence of the roll groups signals that explicit delay information exists; without them assume 2112. Remainder samples are derived from the end of the edit within the last packet. [P] QTFF Appendix G ("Using track structures to represent encoder delay explicitly", "Representing encoder delay explicitly", "Representing encoder delay with track structures"). Example sizes: `sgpd` 26 bytes, `sbgp` 22, `elst` 28; the `sbgp` figure is an error of the example, its own field list (and the ISO box) gives 28 = 8 header + 4 version/flags + 4 grouping type + 4 entry count + 8 per entry.
- iTunes `iTunSMPB` freeform item (`----:com.apple.iTunes:iTunSMPB`) carries priming/remainder/sample counts as hex text [D] FFmpeg `ff_itunes_parse_smpb`; FFmpeg accepts priming 0 < p < 16384.
- Opus: `elst` + `dOps.PreSkip` (4.5).

---

## 6. Metadata

### 6.1 QuickTime user data (`udta`) text items  [P] QTFF "User data atoms"

Item types starting with `(c)` (byte 0xA9) are "international text": the payload is a list of text strings, each in a *small-integer atom*: **u16 size (the length of the text alone, not counting these 4 bytes), u16 language code, then text of `size` bytes**; the next string starts `4 + size` bytes after the start of this one. [Corrected: the first version of this digest took the size to include the 4 header bytes. QTFF "User data text strings and language codes" calls the 16-bit field the length of the text string, and FFmpeg agrees: `mov_read_udta_string` reads `str_size` bytes after the language, and its muxer writes the text length. The wrong reading cut every text by 4 bytes ("Corpus T" for "Corpus Title") and made FFmpeg warn "overread end of atom" for the files of this library's own builder.] Multiple strings = translations. Language codes: < 0x400 = Mac language (text in Mac encoding); >= 0x400 = packed ISO 639-2/T (text is Unicode: UTF-8 unless it starts with BOM 0xFEFF, then UTF-16 BE); 0x7FFF = unspecified Mac language. Table of (c)-items [P] QTFF: `(c)arg` arranger, `(c)ark` arranger keywords*, `(c)cok` composer keywords*, `(c)com` composer, `(c)cpy` copyright, `(c)day` creation date, `(c)dir` director, `(c)ed1`..`(c)ed9` edit dates, `(c)fmt` format, `(c)inf` information, `(c)isr` ISRC, `(c)lab` label, `(c)lal` label URL, `(c)mak` maker, `(c)mal` maker URL, `(c)nak` title keywords*, `(c)nam` title, `(c)pdk` producer keywords*, `(c)phg` recording copyright, `(c)prd` producer, `(c)prf` performers, `(c)prk` main artist keywords*, `(c)prl` main artist URL, `(c)req` requirements, `(c)snk` subtitle keywords*, `(c)snm` subtitle, `(c)src` source credits, `(c)swf` songwriter, `(c)swk` songwriter keywords*, `(c)swr` software, `(c)wrt` writer (* = sorting keywords). Non-text: `name` (object name), `tnam` (track name: u16 packed ISO language? Apple lists "32-bit integer; 16-bit packed ISO 639-2/T; string"), `tagc` (media characteristic tag, ASCII subset `A-Za-z0-9-._~`, no terminator, `public.` prefix reserved), `LOOP` (u32 0 normal, 1 palindrome), `WLOC` (2 x u16), `AllF`/`SelO` (byte), `ptv ` (16 bytes), `hinf`, `hnti`.
Real iTunes/Nero files also put `(c)ART`, `(c)alb`, `(c)gen`, `(c)too`, `(c)cmt`, `(c)grp`, `(c)lyr`, `(c)trk` etc. in `ilst` with `data` children instead (6.4); ExifTool and FFmpeg also decode the udta form [D].
FFmpeg's heuristic for udta text: read u16 length + u16 language; if the length exceeds the atom size, fall back to a raw string; Mac decoding when data_type is 3 or (0 and langcode < 0x400 or == 0x7FFF) [D] mov.c `mov_read_udta_string`.

FFmpeg 8.1 (tried 2026-12-25) writes `©nam ©ART ©aut ©alb ©gen ©day ©cmt ©cpy ©swr ©des ©mak ©xyz` into the `udta` of a `.mov`, language `und` (0x55C4),
without the four zero bytes at the end; `©alb`, `©gen`, `©aut` and `©des` are not in QTFF's list.

### 6.2 `meta`: QuickTime atom vs ISO full box (the central difference)

| | QuickTime `meta` | ISO `meta` |
|---|---|---|
| Header | size, type, **no version/flags**; children follow immediately | size, type, **version u8 + flags u24 (4 bytes, = 0)**, then children |
| Source | [P] QTFF "Metadata atom": data fields = Size, Type, then `hdlr`, optional `mhdr`, `keys`, `ilst`, `ctry`, `lang`, `free`. States `hdlr` "is a full atom". | **[N]** ISO 14496-12 8.11.1 (`MetaBox extends FullBox('meta', 0, 0)`); free corroboration only [D]: mutagen `_SKIP_SIZE[meta]=4`, FFmpeg's writer emits `avio_wb32(0)` after `meta` in all modes; 3GPP-244 8.3 only says "Meta box defined by the ISO base media file format" |
| Typical location | `moov`, `trak`, `mdia` (one `meta` per location; metadata overrides user data on conflict) | `moov/udta/meta` (iTunes/M4A), file level, `moov`, `trak` (3GPP ID32, HEIF items) |
| Handler in the `hdlr` child | `mdta` (reverse-DNS key namespace) | `mdir` (iTunes, with manufacturer `appl`), `ID32`, `mp7t`, `pict`, ... |

**How a reader detects it** (needs no external knowledge): after the `meta` header read the next 8 bytes `b0..b7`. If `b4..b7 == 'hdlr'` -> QuickTime form (children start at payload offset 0). Else if `b0..b3 == 0` and the bytes 8..11 are `'hdlr'` -> ISO form (children start at offset 4). FFmpeg does the equivalent by scanning the payload in 4-byte steps until it sees `hdlr`, then rewinding 8 bytes (`mov_read_meta`) [D]; mutagen assumes ISO unconditionally (would misparse QuickTime-form `meta`) [D]. Also check the `hdlr` handler type (`mdta` per QTFF: "A reader should confirm the handler type is 'mdta' before interpreting the other structures according to this specification"; otherwise "the interpretation is defined by another specification").

The metadata `hdlr` (both forms use the ISO-style body in practice): version u8 (0), flags u24 (0), predefined u32 (0), handler_type u32 (`mdta`; `mdir` in iTunes files, followed by reserved u32[3]; FFmpeg's iTunes `mdir` hdlr is `0, 0, 'mdir', 'appl', 0, 0, 0x00` = 33 bytes; mutagen writes `00*8 'mdirappl' 00*9`), reserved u32[3] (0), name = NUL-terminated UTF-8, may be empty ("a single byte containing 0") [P] QTFF "Metadata handler atom" (for `mdta`); `mdir`/`appl` [D] FFmpeg movenc, mutagen.

### 6.3 QuickTime "mdta" metadata (keys + ilst)  [P] QTFF "Metadata atoms and types", "Metadata item keys atom", "Metadata item list atom", "Metadata item atom", "Value atom"/"Data atom", "Type indicator", "Locale indicator", "Name atom", "Item information atom", "Metadata header atom", "Country list atom", "Language list atom", "Extensibility", "Data ordering"

- `meta` must contain `hdlr`, `keys`, `ilst`; optional `mhdr`, `ctry`, `lang`, `free`. `free` may sit between the child atoms of `meta` but **never between or inside the items of `ilst`**. Unknown atoms in `ilst` are ignored. UUID atoms may appear where atoms may.
- `keys` (full atom, type 'keys'): version/flags u32 = 0, `entry_count` u32, then entries {`key_size` u32 (whole entry incl. these 8 bytes), `key_namespace` u32, `key_value` bytes = key_size-8}. **Indexes are 1-based**, 0 reserved. Namespaces [P] MP4RA key-namespaces.csv: `mdta` (reverse-DNS names, QT), `udta` (QuickTime user-data 4CC, e.g. `@cpy`; 12-byte entry in Apple's example), `me4c` (ISO), `uiso` (ISO user data).
- `ilst`: its child atoms' **type is the u32 big-endian key index** (not a 4CC); each item holds optional `itif` (full atom: version/flags, `item_ID` u32; mandatory if the item has an ID or non-zero flags; no flags defined), optional `name` (full atom, UTF-8 name filling the atom; no two items may share a name), and one or more value atoms (`data`). `mhdr` (full atom; Apple's text is inconsistent about its type: title says `mhdr`, field list says `mdhr`) = `nextItemID` u32, required when `itif` IDs are used.
- Value atom `data`: header, **type indicator u32**, **locale indicator u32**, value bytes. Type indicator: first byte (the "indicator byte") **must be 0** (well-known set; all other values reserved), following 24 bits = well-known type code. Locale indicator: country u16 + language u16; 0 = default for any locale; 1-255 = 1-based index into the `ctry` / `lang` lists; otherwise ISO 3166 code (country) / packed ISO 639-2/T (language); `ZZ` = no country restriction, `und` = undetermined language. Multiple `data` atoms per item must be ordered most specific first; a reader may stop at the first acceptable one.
- `ctry` / `lang` (full atoms): entry_count u32, then lists each starting with u16 count followed by u16 codes (ISO 3166 / packed ISO 639-2/T); max 255 lists.
- Standard keys (`mdta`) [P] QTFF "QuickTime metadata keys": `com.apple.quicktime.` + `album artist artwork author comment copyright creationdate description director title genre information keywords location.ISO6709 producer publisher software year collection.user rating.user location.name location.body location.note location.role location.date direction.facing direction.motion`. Types: text = UTF-8 (type 1) with optional multiple locales; `artwork` = JPEG 13 / PNG 14 / BMP 27; `rating.user` = BE float32 (type 23) 0.0-5.0; `location.role` = unsigned int (22), 0 shooting, 1 real, 2 fictional; `location.ISO6709` = ISO 6709:2008 string; `location.date` = ISO 8601.
- FFmpeg [D] only accepts keys with namespace `mdta`, resolves item atom type -> key via 1-based index, treats `com.apple.quicktime.artwork` as cover art.

FFmpeg 8.1 with `-movflags use_metadata_tags` (tried 2026-12-25) writes a `meta` of handler `mdta` in the ISO form into `moov/udta`, with its own bare names
as keys in the namespace `mdta`: `title artist album album_artist composer genre date track disc comment copyright encoder` and others; `track` is "3/9".

### 6.4 `data` atom type codes - "Well-known types"  [P] QTFF "Well-known types"

| Code | Meaning | Code | Meaning |
|---|---|---|---|
| 0 | reserved / no type indicated (iTunes "implicit": the item's own definition fixes the type) | 24 | BE float64 |
| 1 | UTF-8, no count, no NUL | 27 | BMP |
| 2 | UTF-16 (BE) | 28 | QuickTime metadata atom (nested) |
| 3 | S/JIS (deprecated) | 65 | int8 signed |
| 4 | UTF-8 sort variant | 66 | BE int16 signed |
| 5 | UTF-16 sort variant | 67 | BE int32 signed |
| 13 | JPEG (JFIF) | 70 / 71 / 72 | BE PointF32 / DimensionsF32 / RectF32 |
| 14 | PNG | 74 | BE int64 signed |
| 21 | BE signed integer, 1, 2, 3 or 4 bytes (size gives width) | 75 / 76 / 77 / 78 | uint8 / BE uint16 / uint32 / uint64 |
| 22 | BE unsigned integer, 1-4 bytes | 79 | AffineTransformF64 (3x3 BE float64) |
| 23 | BE float32 | | |

Codes seen in iTunes-era documentation but absent from Apple's current table (de facto, mutagen `AtomDataType`): 6 HTML, 7 XML, 8 UUID, 9 ISRC, 10 MI3P, 12 GIF (deprecated), 15 URL, 16 duration (ms, 32 bit), 17 date/time (1904 seconds, 32 or 64 bit), 18 genres list, 21 "integer 1,2,3,4,8 bytes" (note: includes 8), 24 RIAA parental advisory (int8: -1 no, 1 yes, 0 unspecified), 25 UPC (UTF-8). [D] mutagen `__init__.py`.
In the iTunes ilst the type indicator is the 24-bit `flags` of the full-box-shaped `data` header, version byte = 0: `data` = size u32, 'data', **version u8 (0) + flags u24 (= type code)**, **u32 locale/reserved (normally 0)**, value. mutagen writes `pack(">2I", version<<24 | flags, 0)` and accepts type 0 or 1 for text [D].

### 6.5 iTunes-style `ilst` (handler `mdir`, path `moov/udta/meta/ilst`)  [D] mutagen, FFmpeg, AtomicParsley, ExifTool - no free primary document

Container: `ilst` children are 4CC-typed item atoms; each contains one or more `data` atoms (multiple = multiple values; FFmpeg appends with `;`). Free atoms usually follow `ilst` as padding (mutagen reuses an adjacent `free`). Item order written by iTunes: `(c)nam (c)ART (c)wrt (c)alb (c)gen gnre trkn disk (c)day cpil pgap pcst tmpo (c)too ---- covr (c)lyr` [D] mutagen `_item_sort_key`.

| Atom | Name | `data` type / layout (reader rules) | Source |
|---|---|---|---|
| `(c)nam` | title | text (type 1; type 0 tolerated) | mutagen, ExifTool |
| `(c)ART` | artist | text | |
| `aART` | album artist | text | |
| `(c)alb` | album | text | |
| `(c)wrt` / `(c)com` | composer | text | mutagen / ExifTool |
| `(c)gen` | genre (free text) | text | |
| `gnre` | genre (ID3v1) | 2 bytes BE, type 0 (implicit): value = **ID3v1 genre index + 1** (value 1 = Blues). FFmpeg reads the 2nd byte only; mutagen rejects len != 2 and maps `GENRES[value-1]` (out of range -> keep unparsed). Do not write both `gnre` and `(c)gen`. | mutagen `__parse_genre`, FFmpeg `mov_metadata_gnre` |
| `(c)day` | date/year | text; a year `2007` or an ISO 8601 date/time | |
| `trkn` | track number | **8 bytes**, type 0: `u16 0, u16 track, u16 total, u16 0`. mutagen parses bytes [2:6]; FFmpeg reads u16 skip, track, total. Value 0 total = unknown. | AtomicParsley (writes `[0,0,0,0,0,0,0,pos,0,total,0,0]` after the 8-byte data header), mutagen |
| `disk` | disc number | **6 bytes**, type 0: `u16 0, u16 disc, u16 total` (older writers add 2 trailing zero bytes -> 8 bytes; accept both) | mutagen (writes 6), FFmpeg |
| `tmpo` | BPM | BE integer, type 21, normally 2 bytes | mutagen |
| `cpil`, `pgap`, `pcst`, `hdvd`, `shwm` | compilation / gapless album / podcast / HD video / show-movement flags | 1 byte, type 21 (iTunes: 0 = no, 1 = yes; for `pgap` 1 = no gap; mutagen requires length 1) | mutagen, ExifTool |
| `stik` | media kind | 1 byte; 0 Movie (old), 1 Normal (Music), 2 Audiobook, 5 Whacked Bookmark, 6 Music Video, 9 Movie, 10 TV Show, 11 Booklet, 14 Ringtone, 21 Podcast, 23 iTunes U | ExifTool, AtomicParsley |
| `rtng` | content advisory | 1 byte: 0 none, 1 explicit, 2 clean, 4 explicit (old) | ExifTool |
| `(c)cmt`, `desc`, `ldes`, `(c)grp` (ExifTool also `grup`), `(c)lyr`, `(c)too`, `(c)enc`, `cprt`, `purd`, `purl`, `egid`, `catg`, `keyw`, `tvsh`, `tvnn`, `tven`, `(c)st3`, `(c)mvn`, `(c)wrk` | comment, description, long description, grouping, lyrics, encoder, encoded-by, copyright, purchase date, podcast URL / episode GUID / category / keywords, TV show / network / episode id, subtitle, movement name, work | text | mutagen, ExifTool |
| `soal soar soaa sonm soco sosn` | sort album / artist / album artist / name / composer / show | text | mutagen, FFmpeg, ExifTool |
| `tvsn`, `tves`, `(c)mvi`, `(c)mvc` | season, episode number, movement number, movement count | BE int (type 21) 4/4/2/2 bytes | mutagen |
| `plID` (8 bytes), `cnID`, `geID`, `atID`, `sfID` (4), `cmID` (4), `akID` (1) | iTunes store IDs | BE int, type 21 | mutagen |
| `covr` | cover art | one `data` atom per image; type **13 = JPEG, 14 = PNG, 27 = BMP**; type 0 or wrong values occur ("in all cases it was jpeg" - mutagen defaults to JPEG; FFmpeg sniffs the PNG signature `89 50 4E 47 0D 0A 1A 0A`). A `name` child may follow data atoms (mutagen skips it). | mutagen, FFmpeg |
| `----` | freeform | children in order: `mean` (u32 size, 'mean', u32 version/flags 0, UTF-8 namespace, usually `com.apple.iTunes`), `name` (same shape, UTF-8 name), then >= 1 `data` (usually type 1 UTF-8). Key = `----:<mean>:<name>`. Common names: `iTunSMPB`, `iTunNORM`, `iTunes_CDDB_IDs`, `DISCSUBTITLE`. | mutagen `__parse_freeform`, FFmpeg `mov_read_custom` |

Reader rules from mutagen: a malformed item is kept as raw bytes (do not drop on rewrite); unknown 4CC items are text only if every `data` has type 1; `data` payload begins at atom offset 16; a `data` header shorter than 16 bytes is an error.

### 6.6 3GPP asset boxes in `udta` (3GP, also read in MP4)  [P] 3GPP-244 clause 8.2

All are **full boxes** (version 0, flags 0) directly in `moov/udta` (or `trak/udta`); "zero or more of each kind, zero or one for each language / role". Text fields are **null-terminated UTF-8, or UTF-16 if they begin with BOM 0xFEFF**. After the 8-byte full-box header the layouts are:

| Box | Body |
|---|---|
| `titl`, `dscp`, `cprt`, `perf`, `auth`, `gnre`, `coll` | pad(1)=0 + language(15, packed ISO 639-2/T) = u16, then string |
| `rtng` | RatingEntity u32 (4CC e.g. 'BBFC'), RatingCriteria u32 (4CC e.g. 'PG13'), language u16, RatingInfo string |
| `clsf` | ClassificationEntity u32 (4CC; blanks allowed), ClassificationTable u16 (0 = none), language u16, ClassificationInfo string |
| `kywd` | language u16, KeywordCnt u8 (> 0), then KeywordCnt x {KeywordSize u8 (bytes), KeywordInfo string} |
| `loci` | language u16, Name string, Role u8 (0 shooting, 1 real, 2 fictional; others reserved), Longitude s32 16.16 degrees (west negative), Latitude s32 16.16, Altitude s32 16.16 m, Astronomical_body string, Additional_notes string (|lon|>180 or |lat|>90 = unspecified) |
| `albm` | language u16, AlbumTitle string, TrackNumber u8 (optional; present iff bytes remain) |
| `yrrc` | RecordingYear u16 (no language field) |
| `urat` | 3 pad bytes (24 bits 0) + StarRating u8: 0 = none, else 10..50 (= 1.0..5.0 stars) |
| `thmb` | Format u32 ('jpeg'), then image data to end of box |
| `orie` | Digital_zoom u16 (8.8), Optical_zoom u16 (8.8), Pan_indication bit + Pan 16.15, Rotation 16.16, Tilt 16.16 |

MP4RA boxes-udta.csv also registers (Apple/ISO): `cprt`, `kind`, `tsel`, `strk`, `hinf`, `hnti`, `ludt`, `tlou`, `alou`, `ades`, `angl`, `clfn`, `clid`, `cmid`, `cmnm`, `date`, `manu`, `modl`, `reel`, `scen`, `shot`, `slno`, `swre`, `orie`, `thmb`, `urat`, `coll`. Note: `cprt` in 3GP = the full-box language+string form; `(c)cpy` in QuickTime udta = the small-atom text list; do not confuse with iTunes `cprt` in `ilst`.

### 6.7 ID3v2 in ISO files: `meta` with handler `ID32`, box `ID32`  [P] 3GPP-244 8.3 (informative copy of the MP4RA procedure; the original MP4RA/id3.org text was not obtainable) + MP4RA boxes.csv (`ID32` "ID3 version 2 container", spec id3v2) and handlers.csv (`ID32` "ID3 version 2 meta-data handler (meta box)")

`meta` (ISO full box) containing `hdlr` with handler_type `ID32`, and one or more `ID32` boxes (or the set referenced as primary item). `ID32` box: **full box** (version 0, flags 0), then `pad` 1 bit (0) + `language` 15 bits (packed ISO 639-2/T; must not conflict with language fields inside the ID3 tag - use `mul` or `und` then), then `ID3v2data` (complete ID3v2.x.x tag: header, frames, **no footer**; the ID3 header and frames must be of the same ID3 version) to the end of the box. Multiple `ID32` boxes with different languages may exist.

---

## 7. Chapters

1. **QuickTime chapter track** [P] QTFF "Chapter lists", "Track reference type atom" (`chap`), "Text media", "Text sample data":
   - `tref/chap` in an **enabled** track (any media type) lists one or more track IDs of a text track (the chapter list). If several enabled tracks have `chap`, QuickTime uses the first list found. The text track itself need not be (and normally is not) enabled.
   - One text sample per chapter; **the sample's start time (via `stts`) is the chapter start**; its duration runs to the next chapter (FFmpeg: next sample timestamp, last = track duration).
   - Text sample format [P] QTFF "Text sample data" + 3GPP-245 5.17: **u16 length in bytes (excluding the length word), then the text, then optional modifier boxes** (`styl`, `hlit`, `hclr`, `drpo`, `drpt`, `imag`, `ftab`, ...) to the end of the sample; no NUL. 3GPP-245: text is UTF-8, or UTF-16 if it starts with BOM 0xFEFF (receivers must recognise the BE BOM; reversed 0xFFFE not required). Unknown boxes are skipped. Text sample entry: `text` (QTFF, handler `text`) or `tx3g` (3GPP-245). MP4RA's description of brands `M4A `/`M4B ` says they "can contain audio + video + 3g text track + chapter track" [P], i.e. the 3GPP text track is the chapter carrier in iTunes audiobooks (the exact sample entry used by iTunes was not verified).
   - `encd` text-encoding sample modifier: **no free primary description found** (not in QTFF's modifier table, not in 3GPP-245). [D] FFmpeg comment in `mov_read_chapters`: "samples could theoretically be in any encoding if there's an `encd` atom following, but in practice are only utf-8 or utf-16, distinguished instead by the presence of a BOM"; FFmpeg ignores `encd` and tests BOM 0xFEFF/0xFFFE after the length word. Hence: treat `encd` as unsupported/ignored; use BOM sniffing.
   - FFmpeg also supports video tracks as chapter thumbnails (first frame as attached picture) [D].
2. **Nero `chpl`** in `moov/udta` - **no specification at all** (not in QTFF/MP4RA boxes.csv). De facto layout [D] FFmpeg `mov_read_chpl` (reader) and movenc `mov_write_chpl_tag` (writer), mutagen `MP4Chapters._parse_chpl`:
   `size, 'chpl', version u8, flags u24, [reserved u32 - present when version != 0; FFmpeg writes version 1 and 4 zero bytes], chapter_count u8 (so <= 255), then chapter_count x { start u64 in 100-nanosecond units (10^-7 s, absolute, not mdhd/mvhd timescale), title_length u8, title bytes (UTF-8, not NUL-terminated) }`.
   Disagreement: mutagen always skips 4 reserved bytes (`data[8]` = count); FFmpeg skips them only if `version != 0`. Writers in the wild (Nero, FFmpeg, MP4Box) use version 1.
3. `(c)chp` (user-data item for chapter text), `HMMT` (GoPro HiLight tags: u32 count + u32 ms times) are other FFmpeg-read oddities [D] mov.c.

---

## 8. Fragmented files

Free primary coverage: **none for the full set of boxes**. The ISO boxes `mvex/mehd/trex/moof/mfhd/traf/tfhd/trun/mfra/tfra/mfro` are only defined in ISO 14496-12 [N]. What is free:
- [P] 3GPP-244 13.4/13.5 reproduce **`sidx`** and **`tfdt`** in full; 5.4.9 (adaptive-streaming profile) gives file-structure rules; the W3C-MSE byte-stream spec gives segment structure; [MS-SSTR] gives `TrunBox` as a "strict subset" of ISO `trun` (plus Fragment/Tfxd/Tfrf boxes). Everything else below is [D] from FFmpeg `mov.c` (reader) and Bento4.

Structure rules:
- Initialization segment [P] W3C-MSE 3: one `ftyp` + one `moov`; tracks contain **no samples** (`entry_count` = 0 in `stts`, `stsc`, `stco`); `moov` contains `mvex`; `pdin`, `free`, `sidx` may precede `moov` and are ignored. Edit list: `edts` with a single `elst` entry with media rate 1 (duration 0 = rest, or total duration).
- Media segment [P] W3C-MSE 4: optional `styp`, one `moof`, one or more `mdat`; other valid top-level boxes may appear between segments and must be ignored.
- 3GPP adaptive-streaming profile [P] 3GPP-244 5.4.9: `moov` right after `ftyp` (and optional `pdin`); all media in fragments; `moov` has `mvex`; each `moof` has >= 1 `traf`; **`moof` addressing must be movie-fragment-relative and `default-base-is-moof` must be set; absolute offsets must not be used**; if `tfdt` is present it shall duplicate `elst` semantics and `elst` is then ignored.

Box layouts (all full boxes: version u8, flags u24 first):

| Box | Body | Status/source |
|---|---|---|
| `mvex` | container; `mehd`? + `trex`+ | [D]; presence rule [P] W3C-MSE/3GPP-244 |
| `mehd` | v0: fragment_duration u32; v1: u64 (movie timescale; total duration incl. fragments) | [D] Bento4 `Ap4MehdAtom` (FFmpeg ignores it; it sets `fc->duration` unknown when `trex` exists) |
| `trex` | track_ID u32, default_sample_description_index u32, default_sample_duration u32, default_sample_size u32, default_sample_flags u32 | [D] FFmpeg `mov_read_trex` |
| `moof` | container: `mfhd`, `traf`+ | [D] |
| `mfhd` | sequence_number u32 | [D] Bento4 `Ap4MfhdAtom` |
| `traf` | container: `tfhd`, `tfdt`?, `trun`* (+ `sbgp`/`sgpd`/`saiz`/`saio`/`subs`) | [D] |
| `tfhd` | track_ID u32 (0 invalid), then optional by flags: base_data_offset u64 (0x000001), sample_description_index u32 (0x000002), default_sample_duration u32 (0x000008), default_sample_size u32 (0x000010), default_sample_flags u32 (0x000020). Flag 0x010000 = duration-is-empty, **0x020000 = default-base-is-moof**. Base data offset: explicit if 0x1, else moof start if 0x20000, else (no flags) the end of the previous track fragment's data in the same moof (the first track fragment of each moof: the moof start). Missing defaults come from `trex`. | [D] FFmpeg `mov_read_tfhd` + isom.h; flag 0x020000 rule [P] 3GPP-244 5.4.9 |
| `tfdt` | v1: baseMediaDecodeTime u64; v0: u32 (sum of earlier sample durations in media timescale; sits after `tfhd`, before the first `trun`) | [P] 3GPP-244 13.5 |
| `trun` | sample_count u32; if flags&0x000001: data_offset s32 (relative to base data offset; MS-SSTR: from the start of `moof`); if 0x000004: first_sample_flags u32; then per sample, in this order, each present only if its flag is set: duration u32 (0x000100), size u32 (0x000200), flags u32 (0x000400), composition_time_offset u32 (v0) / s32 (v1) (0x000800). Absent per-sample values use the `tfhd`/`trex` defaults. | [D] FFmpeg `mov_read_trun` + isom.h; [P-subset] MS-SSTR TrunBox |
| sample flags (u32) | bit 16 `sample_is_non_sync_sample`; bits 19..17 padding; 21..20 redundancy; 23..22 is_depended_on; 25..24 depends_on (1 = depends, 2 = does not); 15..0 degradation_priority (bits 31..26 = reserved/is_leading, not used by FFmpeg) | [D] FFmpeg `MOV_FRAG_SAMPLE_FLAG_*` masks in isom.h |
| `sidx` | reference_ID u32, timescale u32, v0: earliest_presentation_time u32 + first_offset u32; v1: both u64; reserved u16 (0); reference_count u16; per reference: reference_type(1: 0 = `moof`, 1 = `sidx`) + referenced_size(31), subsegment_duration u32, starts_with_SAP(1) + SAP_type(3) + SAP_delta_time(28). Anchor point = first byte after the `sidx` box; `first_offset` is from the anchor. FFmpeg refuses reference_type 1. | [P] 3GPP-244 13.4 |
| `mfra` | container at the end of the file: `tfra`* then `mfro` (last child) | [D] FFmpeg `mov_read_mfra`: seek to EOF-4, read u32 = size of `mfra`, seek back by that size, verify the leading size field and the type 'mfra' |
| `mfro` | size u32 = total size of the enclosing `mfra` (so it is the last 4 bytes of the file) | [D] Bento4 `Ap4MfroAtom` |
| `tfra` | v0/v1; track_ID u32; reserved(26) + length_size_of_traf_num(2) + length_size_of_trun_num(2) + length_size_of_sample_num(2) (as one u32: bits 5-4, 3-2, 1-0); number_of_entry u32; per entry: time (u32 v0 / u64 v1), moof_offset (u32 / u64), traf_number, trun_number, sample_number each (length_size+1) bytes | [D] Bento4 `Ap4TfraAtom` (FFmpeg writer writes v1 with 1-byte numbers) |
| `styp` | same as `ftyp` | [P] W3C-MSE; MP4RA |
| `ssix` | behind version and flags: subsegment_count u32; per subsegment range_count u32; per range level u8 and range_size u24. No position: it divides the subsegments of the `sidx` in front of it | [D] GPAC `ssix_box_read` (https://raw.githubusercontent.com/gpac/gpac/master/src/isomedia/box_code_base.c, fetched 2026-12-26) |

A `trun` without `data_offset` (flag 0x000001 clear): per ISO 14496-12 [N] its data follow those of the run before in the same `traf`, the first run's begin at the
base data offset. [D] FFmpeg n8.0 `mov_read_trun` differs: it reads every run without `data_offset` from the base. AG4 follows the ISO rule.

FFmpeg 8.0.1 and a `moof` with a 64-bit size (a header of 16 bytes): it finds the samples of a base that counts from the `moof` 8 bytes too far (tried 2026-12-26). AG4 counts from the first byte of the box, as the ISO rule says.

What else a segment holds names no position in the file, so a file whose boxes move keeps these boxes as they are:

| Box | What it holds | Source (fetched 2026-12-26) |
|---|---|---|
| `emsg` | scheme and value strings, a time scale, times or time differences, a duration, an id, message bytes | [D] GPAC `emsg_box_read`, `box_code_base.c` (URL above) |
| `prft` | reference track ID, an NTP time, a media time | [D] GPAC `prft_box_read`, the same file |
| `styp` | brands, as `ftyp` | [P] W3C-MSE; [D] GPAC `ftyp_box_read`, the same file, for the layout |
| `senc` | sample count; per sample an initialization vector and, with flag 0x000002, pairs of clear and protected byte counts | [D] FFmpeg n8.0 `mov_read_senc`, `mov_read_sample_encryption_info` (URL in 3.6a) |
| `saiz` | (flag 0x000001: type and parameter) the default size of a sample's auxiliary information, the sample count, else one size per sample | [D] GPAC `saiz_box_read`, `box_code_base.c` |
| `uuid` `tfxd` (Smooth Streaming) | version, flags, the time and the duration of the fragment | [D] GPAC `tfxd_box_read`, the same file |
| `uuid` `tfrf` (Smooth Streaming) | version, flags, a count; per later fragment its time and duration | [D] GPAC `tfrf_box_read`, the same file |

An audio-file reader that only needs tags and stream properties normally needs: `mvex/trex` presence (file is fragmented, `mvhd` duration is not the file duration), `mehd` or the sum of `trun` durations / last `sidx` (duration), `elst` in `moov` (priming), the sample entry in `moov/stsd`. Reading samples requires `trun`/`tfhd` handling as above.

---

## 9. Open questions - where sources disagree or are silent

1. **`meta` full box vs not.** QTFF "Metadata atom" lists no version/flags (children start right after the header); ISO 14496-12 [N] defines a FullBox (confirmed only indirectly by mutagen/FFmpeg behaviour; FFmpeg's own muxer writes the 4 bytes even for `mdta`). 3GPP-244 8.3 only says "Meta box defined by ISO". Recommended detection: section 6.2. Unresolved: whether iPhone/Apple-produced `.mov` with `mdta` always omit the 4 bytes (Apple spec says yes; not verified with sample files).
2. **`hdlr` name encoding.** QTFF: counted (Pascal) string, `component_type` = `mhlr`/`dhlr` only. ISO [N]: `pre_defined` (0) + NUL-terminated UTF-8. FFmpeg heuristic (first byte == len-1 and non-ISO brand). QTFF's *metadata* `hdlr` page already uses the ISO shape with NUL-terminated name.
3. **Audio `stsd` entry: QuickTime v1/v2 vs ISO.** QTFF v1 adds 16 bytes and v2 changes the whole structure (sizeOfStructOnly, float64 rate); ISO entry_version 1 differs. QTFF's v2 field list omits the float64 `audioSampleRate` (found only by FFmpeg code). QTFF v0/v1 say channels "1 or 2 ... higher numbers not supported", sample size 8/16, rate integer part must equal the timescale, but real ISO entries carry any channel count and `samplesize`/`samplerate` are mostly decorative (ETSI says ignore for ac-3/ec-3; FLAC-ISO says use STREAMINFO; Opus fixes 48000/16). Decision needed: authoritative values from codec config; entry values as fallback only.
4. **`stsd` sample size semantic for QuickTime compressed audio.** compression ID 0 -> sample tables describe 1-byte pseudo samples; compression ID -2 (v1) -> one frame per sample (QTFF). ISO/MP4 always one access unit per sample. A reader must branch on (brand, entry version, compression ID).
5. **Language in `mdhd`.** QTFF "Language code values" says ISO codes "can be used only for user data text; all other elements, including text tracks, must be specified using Macintosh language codes", yet QTFF "Track header atom" example and `elng` text say `mdhd` may carry `eng`/`fra`/`jpn` ISO codes, and MP4/3GP files universally use the packed ISO form. Treat `>= 0x400` as ISO regardless of container.
6. **Version-1 (64-bit) `mvhd/tkhd/mdhd/elst/sidx/tfdt` layouts.** QTFF documents only 32-bit versions; v1 layouts rest on ISO [N] + FFmpeg/mutagen; `sidx` and `tfdt` v1 are in 3GPP-244 [P]. Unknown versions (> 1): FFmpeg errors for `mdhd`/`sidx`, mutagen skips duration.
7. **`stz2`, `co64` layouts, `uuid` extended type, `ctts` v1 signedness** have no free primary source (QTFF names `co64`/`'ctts'` but gives no `stz2`; `uuid` only mentioned).
8. **`chpl`**: no specification; reserved-bytes handling differs (mutagen always 4, FFmpeg only if version != 0); chapter count is one byte; times in 10^-7 s; `encd` has no free definition.
9. **QTFF typos**: `stts` layout table shows Type 'ctts'; `mhdr` vs `mdhr` in "Metadata header atom"; the stsz atom has "Number of entries" even for the constant-size case; Language table lists both Galla and Oromo as 87 and leaves 86 undefined; "Number of channels" in v1 "higher numbers not supported" conflicts with `chan` layouts.
10. **OTI values for AC-3/E-AC-3** (`A5`/`A6`): MP4RA now says "withdrawn, unused, do not use"; ETSI-366 prohibits `mp4a`+OTI for them; FFmpeg still maps them. A reader should identify by sample entry `ac-3`/`ec-3`, and may tolerate the OTI.
11. **MP4RA gaps**: `mdta`/`mdir` handler types are not in handlers.csv although QTFF/iTunes use them; `dOps`, `.mp3`, `sowt`, ALAC cookie box are not registered in the CSVs used here; `chpl` not registered. Do not use the registry as a completeness check.
12. **Opus spec status**: v0.6.8 is marked "incomplete" and requires `roll` sample groups (`iso2`-class brand) that many Opus-in-MP4 writers omit; real files may lack `sgpd/sbgp` roll or `elst`.
13. **iTunes `ilst` types** (no free spec): `gnre` index base (+1), `trkn` 8 vs `disk` 6 byte forms, `cpil`/`pgap` byte semantics, `covr` type 0/13/14/27, `rtng` values, `stik` values come only from mutagen/FFmpeg/AtomicParsley/ExifTool; Apple's well-known-types table (current) does not list the older codes 6-12, 15-18, 24-25 that mutagen still names.
14. **Where `ilst` lives**: iTunes: `moov/udta/meta/ilst` (ISO `meta`); QuickTime `mdta`: `moov/meta` (or `trak/meta`, `mdia/meta`). FFmpeg parses `ilst` anywhere (sets the iTunes flag by atom type); mutagen only the first path.
