# ASF / WMA

The reader of M2.6d (`src/formats/asf_reader.*`, `asf_object.*`, `src/tags/asf_attributes.*`). The specification is the Microsoft ASF
Specification revision 01.20.03, digested in [asf-sources.md](asf-sources.md) (every rule there is tagged by where it comes from); this file
says what the reader does with it and what real files do that the specification does not describe. The independent reader that checks it is `tools/check/asf_reference.py`.

## What is read

The analysis reads the Header Object (30 bytes and its children, the Header Extension Object and its children) and the 50 bytes of the Data
Object. It never walks the data packets: the digest needs the byte range of the Data Object behind its 50 header bytes, not the packets, and a tag
change leaves that range alone. (The packet format is implemented in the Python reference, which parses every length type, single and multiple
payloads, compressed payloads and the padding, and reassembles the media objects; they equal the packets FFmpeg reads.)

| Part | What the reader does |
|---|---|
| Probe | the 16 bytes of `ASF_Header_Object` at the start; confidence 100 |
| Header Object | `InvalidStructure` if it declares fewer than 30 bytes or more than the file has; the second reserved byte not 2 and a child count that differs from the objects found are warnings |
| File Properties | duration, preroll, flags, packet sizes (reserved flag bits, minimum packet size not equal to the maximum: warnings); a second one is an opaque leaf (the first counts) |
| Stream Properties | the first audio stream with a `WAVEFORMATEX` gives the properties, also one inside an Extended Stream Properties Object; further audio streams are an information; streams that are not audio are skipped |
| Codec | the format tag: 0x0160 and 0x0161 `Wma`, 0x0162 `WmaPro`, 0x0163 `WmaLossless`, any other `Other` with the tag as `raw_codec_id`; `bits_per_sample` only for the lossless codec; the channel mask of WMA Pro is not read (speaker mask 0) |
| Duration | `(play duration - preroll) x rate / 10^7` rounded down, `samples_exact` false; unknown (a warning) with the Broadcast flag, a play duration of 0 or a preroll not below it |
| Bit rates | nominal `nAvgBytesPerSec x 8`; average = the Data Object behind its 50 bytes over the duration; `vbr` true |
| Audio range | the Data Object behind its 50 header bytes, exact; `limit` is the end of the Data Object; clamped to the file with a warning when the Data Object declares more |
| Tags | one tag instance per attribute object, in file order: Content Description `AsfContent`, Extended Content Description `AsfExtended`, Metadata `AsfMetadata`, Metadata Library `AsfMetadataLibrary` |
| Items | strings are Text items, BOOL/WORD/DWORD/QWORD Number items, byte arrays Binary items (the value as a range, never copied), GUIDs Text items; `stream` and (Library) `language` are item properties; a width that does not fit its type is an Opaque item with a warning |
| Pictures | `WM/Picture` (a byte array of: type, size, MIME type, description, data) is a Picture item and a picture; the layout is FFmpeg's, no free primary text states it |
| Other objects | Codec List, Script Command, Marker, bitrates, Content Branding, Error Correction, Padding, Language List, index parameters: understood layout leaves; DRM objects: an information that the content is protected; a Digital Signature: an information that a change of the header invalidates it; unknown GUIDs: an opaque leaf with an information |
| Layout | accounts for every byte: header, children (attribute objects with their items), Data Object (header, packets), indexes, other objects, trailing bytes |

The fields (concept 9): the order Content, Extended, Metadata, Library (only attributes of the whole file, stream 0), then ID3v2, APE, ID3v1,
Lyrics3; Title `Title`, Artist `Author`, Album `WM/AlbumTitle`, AlbumArtist `WM/AlbumArtist`, Composer `WM/Composer`, Genre `WM/Genre` (else
`WM/GenreID` through the ID3 genre table), Date `WM/Year` (Year its first four characters), Track `WM/TrackNumber` (the part in front of the slash;
else `WM/Track` plus 1, because it counts from 0), TrackTotal the part behind the slash, Disc and DiscTotal `WM/PartOfSet`, Comment `Description`,
Lyrics `WM/Lyrics`, Copyright `Copyright`, Encoder `WM/EncodingSettings` else `WM/ToolName`, Bpm `WM/BeatsPerMinute`, Isrc `WM/ISRC`, Rating
`WM/SharedUserRating`, Compilation `WM/IsCompilation`, ReplayGain `REPLAYGAIN_TRACK_GAIN` and `REPLAYGAIN_ALBUM_GAIN` in any case (since 2026-12-26, [tag-spec-audit.md](tag-spec-audit.md), B5). A number is given as decimal text.

## Facts the specification does not give

- `26F18B5D-4584-47EC-9F5F-0E651F0452C9` is the Compatibility Object (profile 2, mode 1, size 26): the specification's GUID table prints the Header
  Object's GUID for it. Seen in the Header Extension Object of every library file with the layout of 4.12 (asf-sources.md 9).
- BOOL is 32 bits in the Extended Content Description Object and 16 bits in the Metadata and Metadata Library Objects (the specification's tables say
  so; FFmpeg has a comment on the trap). Both are read in either width, with a warning for the unexpected one.

## Deviations (examined 2026-10-16, decided by the owner)

| # | Deviation | Library | Corpus | Decision |
|---|---|---|---|---|
| 1 | Unfinished recording: Broadcast flag, packet count `0xFFFFFFFF`, durations 0, Data Object size 50 (the bare header; the specification allows only 0), the packets run to the end of the file | 1 (one file, flags 0x9) | 6 | **Read to the end of the file**: with the Broadcast flag and a Data Object size of 0 or 50 the Data Object extends to the end of the file region (in front of trailing tags), with a warning; the audio range and the digest cover the packets (equal to the reference: 327 packets, MD5 `9da11656...`); the duration stays unknown (Broadcast flag). Any other size, or no Broadcast flag, is read as the specification says |
| 2 | Stale File Size, packet count or file ID (a tag editor left them: mutagen never updates File Size) | 0 | 47 | As built: none of them is trusted or used; the packet count and file ID differences are reported (warning / information) |
| 3 | Reserved bits and fields: File Properties flags 0x9, Header Object reserved2, Data Object reserved, Header Extension reserved fields | 1 (the same file) | 13 | As built: a warning, the value is kept |
| 4 | The same attribute in several objects: `IsVBR` in the Extended and the Metadata Object (equal values), `WM/Composer` in the Extended Object (one value) and the Metadata Library Object (the other composers) | 127; 40 | 203 files with an attribute in several objects (the sub-classes sum to more: a file can be in several) | **As built**: the first object in the order Content, Extended, Metadata, Library gives the field; every attribute stays an item of its tag |
| 5 | Value shapes the specification does not allow: BOOL in the other width, odd UTF-16 length, no NUL, a numeric type of the wrong width, an unknown type, a GUID outside the Library Object | 0 | 14 | As built: read and reported where a value can be read (BOOL either width), else an Opaque item with a warning |
| 6 | Tags the specification has no place for: ID3v2 in front of the Header Object, ID3v1, APE and Lyrics3 behind the last object | 0 | 12 | **Read as for WAV, FLAC and MP4**: an information that ASF has no place for them; the priority is Content, Extended, Metadata, Library, ID3v2, APE, ID3v1, Lyrics3; layout, ranges and the digest use the real offsets. The trailing tags are looked for where the walk of the top level by the declared sizes ends (the end of the last object that fits), never inside a Data Object that fits (review of 2026-10-17: packet bytes that begin with `TAG` made a tag and cut the audio range); an unfinished recording has no end by its sizes, so its tags are looked for from the end of the header; an object that fits but begins as a tag does (`TAG`, `APETAGEX`, `LYRICSBEGIN`) is taken for the tag, since the text of an ID3v1 tag can read as a size that fits (step 10). Before the decision `ag4_open` refused an ID3v2-prefixed file with `UnsupportedFormat` (the probe looks behind the tag, the reader began at 0) |
| 7 | `WM/Picture` shapes the layout does not describe: type above 20, size larger than the data, unterminated MIME type or description, empty | 0 (no pictures) | 15 | As built: the attribute stays a binary item with a warning, no picture; a type above 20 is `Other`; bytes behind the data are an information |
| 8 | Header Extension Object: a Header Extension Object inside it (the specification has it as a child of the Header Object only, 3.4), an unknown 34-byte object `D9AADE20-7C17-4F9C-BC28-8555DD98E2A2` (a placeholder written by Windows Media; in no specification), padding objects, a data size that does not match, children that do not fill it | 127; 104 padding | 1 nested; 2; 5; 3; 4 | **A nested Header Extension Object is out of place** (found by the review of 2026-10-17: the first version recursed once per level and a 69 KB file of 1,500 levels crashed the process): it is skipped with a warning and an opaque leaf, nothing below it is read. **Unknown object stays unknown** (an information in every file); padding in the extension is a layout leaf; size mismatches are warnings (the data are clamped to the object) |
| 9 | Packet-level irregularities (bytes after the last whole packet, a Data Object too big or too small, a packet size of 0, a wrong padding length) | 0 | 66 | None of them changes the analysis, which does not walk the packets; the Python reference reads them (inferring the padding where its field is 0) |

Structural damage (cut files, sizes past the parent or below 24, a missing or second File Properties, Stream Properties or Data Object, no audio
stream, DRM and signature objects) is covered by `tests/test_asf_reader.cpp` and the corpus: the reader keeps what it has, reports with a warning
and marks the layout node damaged or opaque.

### The tools disagree with each other too

- **ffprobe** shows a `WM/Picture` and the cover stream of its own muxer as a video stream, fails on the two ID3-prefixed files and on an unknown
  stream type, and gives a duration of 0 for a file whose header objects are reordered (the Header Object lists File Properties later).
- **mutagen** fails on the ID3-prefixed files and takes the sample rate of a video or cover stream for the audio.
- **The reference** keeps a UTF-16 byte order mark in a value; AG4 drops it (`decode_text` treats FF FE and FE FF as a mark). The specification
  says there is none.
