# ASF / WMA reader - specification digest (free sources only)

Fetched 2026-10-16. The primary source is the Microsoft ASF specification itself; no AG3 code and no file of the library was used
for the rules below. The digest follows the style of `mp4-sources.md`.

Rule status tags:

- **[P]** = stated by the ASF specification (section numbers are those of the document, which numbers its chapters 1..12).
- **[M]** = stated by Microsoft's Windows Media Format SDK documentation (free, learn.microsoft.com).
- **[D]** = de facto: read from the source of a widely used implementation. Not a specification.

All integers are little-endian. GUIDs are stored as in a Windows `GUID` struct (Data1 u32, Data2 u16, Data3 u16 little-endian, Data4 8
bytes as is). Text is UTF-16LE without BOM, normally NUL-terminated (the specification says "highly recommended", so a missing NUL
must be accepted).

## 0. Sources

| Key | Document | URL (as fetched) | Status |
|---|---|---|---|
| ASF | "Advanced Systems Format (ASF) Specification", Revision 01.20.03, December 2004, 104 pages (`.doc`, 1,612,288 bytes) | https://download.microsoft.com/download/7/9/0/790fecaa-f64a-4a5e-a430-0bccdab3f1b4/ASF_Specification.doc (linked from the WMF SDK overview) | primary. Converted with antiword; the figures are lost in the conversion, all tables and text are intact. Revision 01.20.03 differs from 01.20.02 only by the licence text. The IETF draft of 1998 and revision 01.20.06 were not found / not used |
| WMF-OVR | "Overview of the ASF Format", Windows Media Format SDK | https://learn.microsoft.com/en-us/windows/win32/wmformat/overview-of-the-asf-format | [M] confirms the three top-level objects and where the specification lives |
| WMF-ATTR | WMF SDK "Attribute List" (names, data types of the predefined attributes) | https://learn.microsoft.com/en-us/windows/win32/wmformat/attribute-list | [M] |
| WMF-PIC | WMF SDK `WM/Picture` and the `WM_PICTURE` structure (archived) | https://learn.microsoft.com/en-us/windows/win32/wmformat/wmpicture ; https://learn.microsoft.com/en-us/previous-versions/windows/desktop/api/wmsdkidl/ns-wmsdkidl-wm_picture | [M] gives the fields and the picture type values, **not** the serialised byte layout (it shows pointers) |
| WMF-ID3 | WMF SDK "ID3 Tag Support" | https://learn.microsoft.com/en-us/windows/win32/wmformat/id3-tag-support | [M] the `ID3/xxxx` attribute-name convention |
| mutagen | `mutagen/asf/_objects.py`, `_attrs.py` (main) | https://github.com/quodlibet/mutagen | [D] |

Also read (2026-10-16, targeted): FFmpeg `libavformat/asf.h`, `asf.c` (`WM/Picture`), `asfdec_f.c` (BOOL width); mutagen
`asf/_util.py`; ExifTool `TagNames/ASF.html`. Still to read before the deviation survey: the rest of `asfdec_f.c` (packet
parsing quirks, broken files).

## 1. Object, file structure

| Rule | Layout / value | Status, source |
|---|---|---|
| Object | GUID (16) + size u64 (counts the 24 header bytes) + data | [P] 2.1 |
| Top-level order | Header Object first, Data Object next, then index objects last; unknown top-level objects are ignored; custom ones belong between Data and Index objects | [P] 2.2, 8.2.11 |
| Header Object | GUID `75B22630-668E-11CF-A6D9-00AA0062CE6C`, size u64 (at least 30), number of header objects u32, reserved1 u8 = 1 (ignored), reserved2 u8 = 2 (**the reader should fail if different**). The header is 30 bytes, then the child objects | [P] 3.1 |
| Required children | File Properties, Header Extension, at least one Stream Properties; any order; unknown children are skipped | [P] 2.3, 3.1 |
| Number of Header Objects | counts the Header Extension Object as exactly one | [P] 3.1 |
| Data Object | GUID, size u64 (at least 50), File ID GUID, Total Data Packets u64, reserved u16 = 0x0101; then the packets. **The header is 50 bytes** | [P] 5.1 |
| Data Object size 0 | allowed only when the Broadcast flag is set (size unknown); invalid otherwise | [P] 5.1 |
| File ID | the same in File Properties, Data Object (and optionally Simple Index); changed on every modification | [P] 3.2, 5.1, 6.1 |
| Total Data Packets | equals the packet count of the File Properties Object; invalid with the Broadcast flag | [P] 5.1 |
| Padding Object | GUID `1806D474-CADF-4509-A4BA-9AABCB96AAE8`, size at least 24, filler bytes ignored. Purpose: edit the header in place without moving the Data Object | [P] 3.17 |

## 2. File Properties Object (`8CABDCA1-A947-11CF-8EE4-00C00C205365`, at least 104 bytes)

File ID GUID, File Size u64, Creation Date u64 (100 ns since 1601-01-01 UTC), Data Packets Count u64, Play Duration u64 (100 ns),
Send Duration u64 (100 ns), Preroll u64 (**milliseconds**), Flags u32 (bit 0 Broadcast, bit 1 Seekable, bits 2..31 reserved 0),
Min Data Packet Size u32, Max Data Packet Size u32 (equal in conforming files), Max Bitrate u32. [P] 3.2.

- With the Broadcast flag set, File Size, Creation Date, Packets Count, Play Duration and Send Duration are invalid. [P]
- Preroll: if non-zero, Play Duration and all payload presentation times are offset by it; the playing time is
  `Play Duration - Preroll * 10000` (100 ns units). [P]
- File Size should be checked against the real size (L3 of the concept: no trust in sizes).

## 3. Stream Properties Object (`B7DC0791-A9B7-11CF-8EE6-00C00C205365`, at least 78 bytes)

Stream Type GUID, Error Correction Type GUID, Time Offset u64 (100 ns), Type-Specific Data Length u32, Error Correction Data Length
u32, Flags u16 (bits 0..6 stream number 1..127, bit 15 encrypted content), reserved u32, Type-Specific Data, Error Correction Data.
[P] 3.3. May also be embedded at the end of an Extended Stream Properties Object. [P] 3.3, 4.1.

| GUID | Name |
|---|---|
| `F8699E40-5B4D-11CF-A8FD-00805F5C442B` | ASF_Audio_Media |
| `BC19EFC0-5B4D-11CF-A8FD-00805F5C442B` | ASF_Video_Media |
| `59DACFC0-59E6-11D0-A3AC-00A0C90348F6` | ASF_Command_Media |
| `B61BE100-5B4E-11CF-A8FD-00805F5C442B` / `35907DE0-E415-11CF-A917-00805F5C442B` | JFIF / degradable JPEG |
| `91BD222C-F21C-497A-8B6D-5AA86BFC0185` / `3AFB65E2-47EF-40F2-AC2C-70A90D71D343` | file transfer / binary |
| `20FB5700-5B55-11CF-A8FD-00805F5C442B` / `BFC3CD50-618F-11CF-8BB2-00AA00B4E220` | ASF_No_Error_Correction / ASF_Audio_Spread |

Streams with an unknown Stream Type are ignored. Stream numbers need not be sequential. [P]

**Audio type-specific data** = `WAVEFORMATEX` (wFormatTag u16, nChannels u16, nSamplesPerSec u32, nAvgBytesPerSec u32, nBlockAlign
u16, wBitsPerSample u16, cbSize u16, then cbSize bytes); cbSize should be 0 for PCM. [P] 9.1.

| Format tag | Codec | Source |
|---|---|---|
| 0x0161 / 0x0162 / 0x0163 | Windows Media Audio (7, 8, 9) / 9 Professional / 9 Lossless | [P] 11.1 |
| 0x7A21 / 0x7A22 | GSM-AMR fixed / variable bit rate | [P] 11.1 |

WMA type-specific data after `WAVEFORMATEX`: `dwSamplesPerBlock` u32, `wEncodeOptions` u16, `dwSuperBlockAlign` u32. [P] 11.1.1
(For tags 0x0161..0x0163 this is the `cbSize` payload; the exact byte split of `cbSize` is checked in the survey.)

**Spread audio** error correction data: Span u8, Virtual Packet Length u16, Virtual Chunk Length u16, Silence Data Length u16,
Silence Data. [P] 9.1.1. Audio payloads are multiples of the block alignment. [P] 9.1.2

## 4. Header Extension Object (`5FBF03B5-A92E-11CF-8EE3-00C00C205365`)

Reserved1 GUID `ABD3D211-A9BA-11CF-8EE6-00C00C205365`, reserved2 u16 (6), data size u32 (0, or at least 24; equals object size - 46),
then consecutive child objects with **no gaps or padding**. Object size 46 + data size. [P] 3.4

Children (all with the 24-byte object header):

| GUID | Object | Layout summary | Source |
|---|---|---|---|
| `14E6A5CB-C672-4332-8399-A96952065B5A` | Extended Stream Properties | start/end time u64 ms, bitrates, buffer sizes, flags u32, stream number u16, language index u16, avg time per frame u64, name count u16, payload extension count u16, names, extension systems, optional embedded Stream Properties Object. At least 88 bytes | [P] 4.1 |
| `7C4346A9-EFE0-4BFC-B229-393EDE415C85` | Language List | count u16; each: length u8 (bytes), UTF-16 id | [P] 4.6 |
| `C5F8CBEA-5BAF-4877-8467-AA8C44FA4CCA` | Metadata | see 5.3 | [P] 4.7 |
| `44231C94-9498-49D1-A141-1D134E457054` | Metadata Library | see 5.4 | [P] 4.8 |
| `D6E229DF-35DA-11D1-9034-00A0C90349BE` | Index Parameters | interval u32 ms (not 0), count u16, then (stream u16, type u16) | [P] 4.9 |
| `6B203BAD-3F11-48E4-ACA8-D7613DE2CFA7` / `F55E496D-9797-4B5D-8C8B-604DFE9BFB24` | Media Object / Timecode Index Parameters | same shape | [P] 4.10, 4.11 |
| `A08649CF-4775-4670-8A16-6E35357566CD`, `D1465A40-5A79-4338-B71B-E36B8FD6C249`, `D4FED15B-88D3-454F-81F0-ED5C45999E24`, `A69609E6-517B-11D2-B6AF-00C04FD908E9` | Advanced / Group mutual exclusion, stream prioritisation, bandwidth sharing | not needed for audio tags; skipped as unknown payload | [P] 4.2..4.5 |
| `43058533-6981-49E6-9B74-AD12CB86D58C` | Advanced Content Encryption | DRM; reported as protected, never decoded | [P] 4.13 |
| Padding | `1806D474-...` | may appear here; **a writer places padding at the top level** | [P] 4 intro, 3.17 |

Objects of chapter 3 may also appear inside the extension, so a reader must look at both levels. [P] 4 intro

## 5. Tag-carrying objects

### 5.1 Content Description Object (`75B22633-668E-11CF-A6D9-00AA0062CE6C`, at least 34 bytes)

Five lengths **in bytes** (u16 each: title, author, copyright, description, rating), then the five UTF-16 strings in that order.
No count, no NUL guarantee (NUL "highly recommended"). Each value at most 65,535 bytes. [P] 3.10, 7.4

### 5.2 Extended Content Description Object (`D2D0A440-E307-11D2-97F0-00A0C95EA850`, at least 26 bytes)

Count u16, then per descriptor: name length u16 (bytes), name (UTF-16), value type u16, value length u16 (bytes), value.
Types: 0 Unicode string, 1 byte array, **2 BOOL (32-bit, table says 32 bits)**, 3 DWORD, 4 QWORD, 5 WORD. Values at most 65,535
bytes. [P] 3.11

### 5.3 Metadata Object (`C5F8CBEA-...`)

Count u16; per record: reserved u16 (0), stream number u16 (0 = file), name length u16 (bytes, even), data type u16, data length u32
(valid values < 65,536), name, data. Types 0..5 as above, **but BOOL is 2 bytes here**. [P] 4.7

### 5.4 Metadata Library Object (`44231C94-...`)

As 5.3 with the reserved field replaced by the language list index u16 (0 when there is no Language List Object); data length may
exceed 65,535 (u32); adds type **6 GUID** (16 bytes); the same attribute may be defined more than once. BOOL is 2 bytes. [P] 4.8

### 5.5 Which object holds what (the order a writer picks the first that fits)

Content Description (title, author, copyright, description, rating) > Content Branding > Extended Content Description >
Metadata > Metadata Library. [P] 7.4. The two BOOL widths (4 bytes in 5.2, 2 bytes in 5.3 and 5.4) are a trap: one parser must not
serve both.

### 5.6 Other header objects relevant for a tag reader

| Object | GUID | Note |
|---|---|---|
| Content Branding | `2211B3FA-BD23-11D2-B4B7-00A0C955FC6E` | banner image type u32 (0 none, 1 bitmap, 2 JPEG, 3 GIF), data size u32, data, then ASCII URL fields with u32 lengths [P] 3.13 |
| Codec List | `86D15240-311D-11D0-A3A4-00A0C90348F6` | reserved GUID `86D15241-311D-11D0-A3A4-00A0C90348F6`, count u32; entries: type u16 (1 video, 2 audio, 0xFFFF), name length (chars) u16, name, description length (chars) u16, description, information length (bytes) u16, information [P] 3.5 |
| Script Command | `1EFB1A30-0B62-11D0-A39B-00A0C90348F6` | not a tag; kept as a native item / skipped [P] 3.6 |
| Marker | `F487CD01-A951-11CF-8EE6-00C00C205365` | markers = chapters candidates (offset u64, presentation time u64 in 100 ns, entry length u16, send time u32, flags u32, description length in **WCHARs** u32). The text of the spec corrects the older spec on both lengths [P] 3.7 |
| Stream Bitrate Properties | `7BF875CE-468D-11D1-8D82-006097C9A2B2` | count u16, then (flags u16 with the stream number in bits 0..6, average bitrate u32) [P] 3.12 |
| Content / Extended Content Encryption, Digital Signature | `2211B3FB-...`, `298AE614-2622-4C17-B935-DAE07EE9289C`, `2211B3FC-...` | DRM v1 / WMRM7; a file with these is protected; the signature covers the header between File Properties and the signature, **so a header write invalidates it** [P] 3.14..3.16 |

## 6. Attribute names and pictures

- Names are case-sensitive. The predefined list and the data types (`WM/AlbumTitle`, `WM/AlbumArtist`, `WM/Genre`, `WM/GenreID`,
  `WM/Year`, `WM/TrackNumber` (string), `WM/Track` (string, zero-based in old files), `WM/Composer`, `WM/Conductor`, `WM/Lyrics`,
  `WM/Publisher`, `WM/BeatsPerMinute` (string), `WM/PartOfSet`, `WM/EncodedBy`, `WM/Language`, `WM/ISRC`, `WM/Picture` (binary),
  `WM/SharedUserRating` (DWORD), `WM/UniqueFileIdentifier`, ...) are in [M] WMF-ATTR. Several are strings although they carry
  numbers (`WM/TrackNumber`, `WM/Year`, `WM/BeatsPerMinute`). `Title`, `Author`, `Copyright`, `Description`, `Rating` live in the
  Content Description Object (`WM/...`-less names). [M]
- ID3 frame equivalents: attributes named `ID3/XXXX` carry the frame of that id; the table maps `Author` = `TPE1`, `WM/AlbumArtist` =
  `TPE2`, `WM/AlbumTitle` = `TALB`, `WM/Year` = `TYER`, `WM/Picture` = `APIC`, etc. [M] WMF-ID3
- `WM/Picture` data item (structure of [M]): MIME type (wide string), picture type u8 (0..20, the ID3 APIC values: 3 = front
  cover, 4 = back cover, ...), description (wide string), data length u32, picture data. The SDK warns that attributes added through
  the SDK are not validated against the ID3 rules (one type 1, one type 2, description at most 64 characters).
- **Serialised layout on disk [D]** (FFmpeg `libavformat/asf.c`, `asf_read_picture`; the SDK structure shows only pointers, ExifTool
  lists only the field names): a byte-array attribute named `WM/Picture` whose value is
  `picture type u8, picture data size u32, MIME type (UTF-16LE, NUL-terminated), description (UTF-16LE, NUL-terminated), picture
  data`. FFmpeg's minimum is 1 + 4 + 2 + 2 bytes, and it rejects `picsize >= remaining length` after the MIME string. A picture type
  above 20 is treated as 0 there. No free primary text states this layout; the Python reference will define it and be checked
  against FFmpeg's reading and mutagen (which keeps `WM/Picture` as an opaque byte array) on built files.
- `WM/Picture` and `ID3` (a whole ID3 tag) are byte-array attributes with special meaning in FFmpeg (`ff_asf_handle_byte_array`). [D]

## 7. Data packets (the audio data, and what the digest covers)

The Data Object carries fixed-size data packets (the minimum and maximum packet size of File Properties are equal; the packet size
is under 64 KB). [P] 5.2, 8.2.13, 8.2.14

**Packet** = [error correction data] + payload parsing information + payload data + padding.

1. **Error correction** present if bit 7 of the first byte is set: flags byte (bits 0..3 data length, 4 opaque data present, 5..6
   length type (0 expected), 7 present), then the error correction data (normally 2 bytes: type/number, cycle). [P] 5.2.1
2. **Payload parsing information**: length type flags (bit 0 multiple payloads, bits 1..2 sequence type, 3..4 padding length type,
   5..6 packet length type, 7 error correction present - unused after error correction data), property flags (bits 0..1 replicated
   data length type, 2..3 offset-into-media-object type, 4..5 media object number type, 6..7 stream number type), then packet
   length, sequence, padding length (each 0/1/2/4 bytes by its type, 0 = absent), send time u32 ms, duration u16 ms. [P] 5.2.2
3. **Single payload**: stream number byte (7 bits + key frame bit), media object number, offset into media object, replicated data
   length, replicated data (begins with media object size u32 and presentation time u32), payload data (the rest of the packet minus
   padding). Replicated data length 1 = compressed payload (sub-payloads each with a u8 length); valid otherwise: 0 or at least 8.
   [P] 5.2.3.1, 5.2.3.2
4. **Multiple payloads**: payload flags byte (bits 0..5 number of payloads, not 0; bits 6..7 payload length type 1/2/3 = BYTE/WORD/
   DWORD), then each payload as above plus its payload length (not 0). [P] 5.2.3.3, 5.2.3.4
5. **Padding**: the padding length field, or if it is absent or **wrongly 0, inferred from the packet length and the payloads**;
   Windows Media Services writes padding length 0. [P] 5.2.2, 8.2.15

For audio-only files one media object is one codec block (a multiple of the block alignment); the audio of one stream may be
fragmented over packets and spread (error correction type spread audio).

**Digest (concept chapter 6)**: the bytes of the Data Object after its 50-byte header up to the end of the Data Object, i.e. all
packets with their headers and padding. Tag operations (rewrite of the Header Object, a changed File Size) do not change these
bytes. The File ID in the Data Object header (inside the 50 bytes) is deliberately not part of the digest.

## 8. Index objects (after the Data Object, never changed by tag work except for their positions)

| Object | GUID | Layout |
|---|---|---|
| Simple Index | `33000890-E5B1-11CF-89F4-00A0C90349CB` | File ID, interval u64 (100 ns), max packet count u32, entries count u32, entries (packet number u32, packet count u16). At least 56 bytes [P] 6.1 |
| Index | `D6E229D3-35DA-11D1-9034-00A0C90349BE` | interval u32 (**ms**), specifiers count u16, blocks count u32, specifiers (stream u16, type u16), blocks (entry count u32, block positions u64 per specifier, entries of u32 offsets per specifier, 0xFFFFFFFF = invalid). Offsets are relative to the first data packet (Data Object + 50) [P] 6.2 |
| Media Object Index | `FEB103F8-12AD-4C64-840F-2A1D2F7AD48C` | like Index, interval in media objects [P] 6.3 |
| Timecode Index | `3CB73FD0-0C4A-4803-953D-EDF7B6228F0C` | like Index with a timecode range u16 per block and a u32 timecode per entry [P] 6.4 |

Index positions are relative to the Data Object start, not to the file, so a tag write that moves the Data Object needs no index
change (an advantage over MP4). Indexes must be the last objects; other objects after the Data Object are allowed between the Data
Object and the indexes. [P] 2.2, 8.2.11, 8.2.12

## 9. Spec findings to handle (not decided; the owner decides)

1. **Compatibility Object GUID**: table 10.3 prints the Header Object GUID (`75B22630-...`) for `ASF_Compatibility_Object`, an
   evident error (revision history says the entry was added in 01.20.02). FFmpeg (`asf.h`, `asf.c`, `asfdec_f.c`) has no handling or
   GUID for it, mutagen's `_util.py` neither, and ExifTool omits tag GUIDs; no text confirms a value. **Observed (2026-10-16, while testing
   the reader on the library): `26F18B5D-4584-47EC-9F5F-0E651F0452C9` stands in front of exactly the layout of 4.12 (object size 26, profile 2,
   mode 1) in the Header Extension Object of the library's files.** The reader names that GUID "Compatibility"; the evidence is the layout,
   not a specification, so it is marked as observed. The object carries nothing a tag reader needs; the spec text says "at least 28 bytes"
   for 24 + 2, another small error of 4.12. [P] 10.3, 12
2. **Units differ**: Preroll in ms, durations in 100 ns, Simple Index interval in 100 ns but Index Object interval in ms, marker
   presentation time in 100 ns, script command time in ms.
3. **Lengths in bytes vs characters**: Content Description lengths are bytes; Codec List lengths are characters (name,
   description) and bytes (information); Marker name length says bytes, description length says WCHARs.
4. **BOOL width**: 4 bytes in the Extended Content Description Object, 2 bytes in Metadata and Metadata Library. FFmpeg's
   `asfdec_f.c` documents the same trap in a comment and reads type 2 as a DWORD in the Extended Content Description Object [D].
5. **Reserved2 = 2 in the Header Object**: "the application should fail to source the content" if different. A reader decision (strict
   vs lenient) belongs to the deviation survey.
6. **Data Object size 0** with the Broadcast flag: the Data Object then extends to the end of the file (or to the first following
   object found by the walk); the spec gives no rule, so the digest region and the tail walk need a decision.
7. **Ten kinds of length-type combinations** in packets are allowed by the format, while conforming files use one (padding byte,
   packet length absent, replicated data length BYTE, offset DWORD, media object BYTE, multiple payloads with WORD lengths); the
   reader parses all of them, the corpus decides which ones occur.
8. **Digital Signature Object**: any header write invalidates it; the writer must drop it or refuse (a decision for M4).

## 10. What a change of the header moves (read again for writing, 2026-12-26)

- **No field holds a position from the start of the file.** The marker offsets count into the Data Object (3.7), the positions of the Index, Media Object Index and
  Timecode Index Objects from the first data packet (6.2 to 6.4), the Simple Index Object counts packets. A header of another length changes none of them.
- **Sizes and counts that follow:** the size and the object count of the Header Object (3.1), the size of the Header Extension Object and the size of its data (3.4),
  the File Size of the File Properties Object, invalid with the Broadcast flag (3.2). Audio stays where the header keeps its length, which is what 3.17 has the
  Padding Object for: "to allow the header to be modified in place".
- **Several values of one name**, attributes in a language and values above 65,535 bytes are what the Metadata Library Object is for (4.8).
- **Types of the names.** The specification names no types; the attribute list of the Windows Media Format SDK does (learn.microsoft.com, "Attribute List", and the
  page of each attribute). The attributes a file stores that are not text:
  BOOL `IsVBR`, `WM/MediaIsDelay`, `-Finale`, `-Live`, `-Premiere`, `-Repeat`, `-SAP`, `-Stereo`, `-Subtitled`, `-Tape`, `WM/VideoClosedCaptioning`;
  DWORD `AverageLevel`, `PeakValue`, `WM/PeakBitrate`, `WM/SharedUserRating`, `WM/VideoFrameRate`, `WM/VideoHeight`, `WM/VideoWidth`, `WM/WMADRCAverageReference`,
  `WM/WMADRCAverageTarget`, `WM/WMADRCPeakReference`, `WM/WMADRCPeakTarget`; QWORD `WM/ASFPacketCount`, `WM/ASFSecurityObjectsSize`, `WM/EncodingTime`;
  GUID `WM/MediaClassPrimaryID`, `WM/MediaClassSecondaryID`, `WM/WMCollectionGroupID`, `WM/WMCollectionID`, `WM/WMContentID`; byte array `WM/ContainerFormat`,
  `WM/Lyrics_Synchronised`, `WM/MCDI`, `WM/Picture`, `WM/StreamTypeInfo`, `WM/Text`, `WM/UserWebURL`. All others are strings.
