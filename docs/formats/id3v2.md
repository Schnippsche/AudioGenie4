# ID3v2 (2.2, 2.3, 2.4): how AG4 reads it, and what the real files showed

The codec is `src/tags/id3v2.cpp` (the tag and the walk over the frame headers) and `src/tags/id3v2_frames.cpp` (the frames as items and
pictures); inflate is `src/tags/inflate.cpp` around Mark Adler's puff (`third_party/puff`). Writing: `id3v2-write.md`.

## The rules

- **The tag** (id3.org: ID3v2.2, ID3v2.3.0, ID3v2.4.0 structure): `ID3`, version 2 to 4, flags, a synchsafe size. A v2.2 tag with the
  compression flag is not read (no scheme was ever defined; a diagnostic). The extended header is skipped (v2.3: its size does not count its
  own four bytes; v2.4: it does); one that does not fit marks the tag damaged. The footer of v2.4 belongs to the tag. A tag at the end of the file is found by it ([tag-spec-audit.md](tag-spec-audit.md), A4).
- **Unsynchronisation**: in v2.2 and v2.3 the flag of the tag header means the whole tag; it is read completely (bounded by `MaxTagSize`) and
  `FF 00` becomes `FF`, also at the end of the tag. The positions of the dropped zero bytes are kept, so that every item and picture still has
  its exact range in the file. In v2.4 it is a flag of each frame; the flag of the tag header applies to all frames (many taggers set only that
  one), and the data are resynchronised once.
- **The walk over the frames**: 6-byte headers in v2.2, 10 bytes in v2.3 and v2.4 (plain sizes in v2.3, synchsafe in v2.4). A zero byte where
  an ID would begin is padding and ends the walk. A header that is not valid, or a frame that runs past the tag, ends the walk and marks the tag
  damaged; the frames read so far stay. v2.4 sizes written as plain numbers (old iTunes) are taken when the synchsafe reading does not lead to
  a frame header and the plain one does; a header counts only if its size fits the rest of the tag (text of capital letters looks like an ID,
  not like a size). Three-character v2.2 IDs padded with a zero byte in a v2.3 tag (old iTunes) are read with their v2.2 ID.
  `MaxItemsPerTag` counts the frames and the subframes.
- **The additional header fields** (v2.3: decompressed size, encryption method, group; v2.4: group, encryption method, data length indicator)
  are read in the order of the flags; the data begin behind them.
- **What is read at the analysis** (decision 3 of the plan): each frame as its decoder needs it. Text, URL, comment, lyrics, counter and
  chapter frames completely; of APIC, PIC, GEOB, PRIV and UFID only the head with their fields (4 KiB, 64 KiB if the fields are longer;
  beyond that the frame stays opaque); of any other frame nothing (an opaque item with its range). A compressed or (v2.4) unsynchronised frame is
  read completely. A picture of 500 KB is therefore not read; the next frame header behind it is.
- **Text** (decision 2): encoding `$00` with `TextFallback` (Windows-1252 by default; ISO-8859-1 in the standard), `$01` UTF-16 with a byte
  order mark (little-endian without one), `$02` UTF-16BE, `$03` UTF-8; all four in every version. Another encoding byte makes the frame opaque.
  Values are separated by terminators; a run of terminators at the end pads the field and gives no empty values. Invalid sequences become
  U+FFFD (a diagnostic), with `Utf8Strict` the frame becomes opaque. USLT and USER hold one text: bytes behind its terminator are not part of it.
  The language of COMM, USLT and USER is three bytes of ISO-8859-1.
- **The frames** (ID3v2.3.0 and 2.4.0 native frames, Chapter Frame Addendum 1.0): T*** and unknown T frames, TXXX (description, values), W***
  and WXXX (URLs in ISO-8859-1), COMM, USLT, USER, APIC and PIC (MIME type or the three letters of v2.2 mapped to a MIME type, picture type,
  description, the data as a range; a PIC frame in a v2.3 tag has the layout of APIC), PCNT and POPM (counters of any length up to 64 bits),
  UFID, PRIV, GEOB (MIME type, file name, description, object as a range), CHAP and CTOC with their subframes (depth `MaxNestingDepth`, nodes
  `MaxChapterNodes`, a table of contents that refers to itself is `LimitExceeded`). Every other frame, an encrypted frame and one that cannot be
  decoded is an opaque item with its range and a diagnostic. A linked picture (MIME type `-->`) is reported with its target as text and never
  opened (concept 7.2).
- **Compression**: zlib streams (RFC 1950: header and Adler-32 checked), decompressed at the analysis; all decompressed frames of a tag together
  are limited by `MaxDecompressedPerTag` (a frame beyond it stays opaque). The value of a compressed frame keeps the stored stream as its range
  and the position of the value in the decompressed data.

## Findings

1. **The comparison with mutagen 1.48.1 over 22,666 files** (ID3 with `translate=False`, `load_v1=False`):
   the 19,683 v2.3, 1,510 v2.4 and 64 v2.2 tags. 119,775 text frames, 4,387 COMM, 1,355 USLT, 1,257 TXXX, 3,638 pictures (type, MIME type,
   size), 19,923 PRIV, 291 UFID, 167 PCNT and 9 POPM are equal. The other classes, each looked at in the bytes:

   | Count | Class | What it is |
   |---|---|---|
   | 3,047 | empty frame, mutagen drops it (1,984 COMM, 988 T***, 68 WXXX, 7 W***) | frames without a value; AG4 keeps them as items (they are written back unchanged) |
   | 122 | mutagen drops a picture of a few bytes | MusicMatch wrote APIC frames whose image is four zero bytes; AG4 reports them as they are |
   | 33 | equal with Windows-1252 | encoding `$00` with bytes 0x80-0x9F (decision 2): 32 USLT, 1 text frame |
   | 10 | frames repeated, mutagen keeps one | two byte-identical COMM frames; AG4 keeps both (each with its range) |
   | 5 | invalid language, mutagen drops the frame | COMM frames whose language bytes are `00 AA 6E`; AG4 reads them |
   | 5 | not a timestamp, mutagen empties it | TDRC "19__" and the like; AG4 keeps the text |
   | 4 | mutagen keeps empty values at the end | iTunes COMM "iTunPGAP" with `1 00 00` in v2.4 |
   | 1 | unknown frame ID, mutagen skips it | a frame "TT22" |

   Mutagen joins frames of one key (COMM of one language and description) into one frame; the script joins AG4's items the same way before
   comparing, and it gives the frames of a v2.2 tag the v2.3 IDs that mutagen gives them.
2. **Found by the comparison and fixed** (each with a test): a run of zero bytes behind a value made empty values (TXXX "ip date" `00 00 00`);
   USLT frames with other bytes behind the terminator of the lyrics gave those bytes as further values; a "PIC" frame in a v2.3 tag (old
   iTunes) has the layout of APIC (`PNG` with a terminator), read with the v2.2 layout its image began with a zero byte.
3. **Found by the tests and fixed**: a value of zero bytes split into one empty value per byte (64 MB of decompressed zeros would have been 64
   million strings): the number of values of one item is limited by `MaxItemsPerTag`, beyond it the item stays opaque (also in APE). A source
   that ends inside the tag made the walk read behind the end of a buffer (`tag_extents` prevents that in the reader; a direct caller did not).
4. **Damaged tags**: 36 tags, all written by MP3ext 3.3.19, which writes its name ("MP3ext V3.3.19(unicode)") as text into the padding. The walk
   stops there, as mutagen's does; the frames in front are read. AG4 marks these tags damaged (a frame header that is not valid), and
   rewriting them (M3) will replace the text by zero padding.
5. **The cost of the tags** (64-bit release, warm cache, the groups of finding 5 of `mpeg-audio.md`; ms per file, AG3 and AG4): no ID3v2 0.041
   and 0.036, ID3v2 under 8 KB 0.048-0.049 and 0.048, 8 to 64 KB 0.051-0.053 and 0.055-0.056, over 64 KB 0.098-0.105 and 0.061. Weighted by the
   shares of the library AG4 is about 3 % faster than AG3 with both parsing the tags; with tags of 8 to 64 KB it is about 5 % slower (all text is
   decoded to UTF-8 at the analysis; not profiled yet). Reading each frame as its decoder needs it instead of copying every frame up to 64 KiB
   first took the 8 to 64 KB group from 0.059 to 0.055. On a cold disk (E:, 600 files) AG3 took 29.9 and 24.7 ms per file, AG4 26.0 and 26.3
   (32 KiB blocks); the block size stays 32 KiB.

## The general fields (M2.5)

Two rules of the fields: the field Comment is a COMM frame without a
description only (a described one - iTunNORM, iTunSMPB, MusicMatch_Preference, CDDB Disc ID - is a value of an application, readable as an
item; lyrics keep the fallback to a described USLT); TCON "(255)" and "255" give no genre (255 is "no genre" in ID3v1).

## Not covered yet

Writing (M3), the image format and dimensions of a picture (M2.4, decision 4), the frames that stay opaque (SYLT, ETCO, RVA2, EQU2, OWNE, COMR,
LINK and the others; their values are kept byte for byte), the CRC-32 of the extended header (skipped, not checked), and encrypted frames.
