# The audit of all tags against their specifications (2026-12-26)

The question was: is every tag read and written as its specification says, for files of anyone, not for
the library that serves as test data? Every codec was read against the specification it names. The findings below were built on
2026-12-26, each with a test that fails without it. Decisions made before are superseded where this page says so.

The tests are `tests/test_tag_spec_audit.cpp` (B3 to B10), the cases marked `(A4)` and `(A5)` in `tests/test_tag_extents.cpp` and
`tests/test_outer_tags_save.cpp`, and the tests of the codecs (A1 to A3, B1, B2, B8). The references in `tools/check/` follow the same rules.

## Wrong before

| | Specification | Rule as built |
|---|---|---|
| A1, B8 | ID3v2.3.0 4.2.1: `TYER` the year, `TDAT` day and month, `TIME` hour and minute | A date in a v2.3 tag is written as the three frames and read from them (`2001-02-03T04:05`). What they cannot hold (`2001-05`, seconds) is `AG4_VALUE_TOO_LARGE` per tag; `ag4_set_field` writes what fits, with a warning. A year alone leaves day, month and time. |
| A2 | Vorbis comment: `DESCRIPTION` is no other name of `COMMENT`, `ENCODED-BY` none of `ENCODER` | A set of Comment or Encoder changes the name the field reads and leaves the others. The removal of the field takes all of them, with an info. |
| A3 | ID3v1, Lyrics3, APE v1, INFO without `CSET`, `bext`, `cart`, `DISP` and the AIFF text chunks declare no encoding of a text beyond ASCII | Bytes that are valid UTF-8 beyond ASCII are read as UTF-8, else with `AG4_OPT_TEXT_FALLBACK`. A text in a one-byte encoding is almost never valid UTF-8 by chance. |
| A4 | ID3v2.4.0 structure 3.4 and 5: a tag may stand at the end and has a footer there (`3DI`) | It is found by the footer, also in front of the other tags at the end, read, and written again with a footer and without padding. A new ID3v2 tag still goes in front of the audio, also beside such a tag. |
| A5 | APE v2: a tag at the start needs the header only (flag bit 30: no footer) | It is read, and written with a footer once it changes, with an info. |

## Values and names other programs write, or a field had no place for

| | Rule as built |
|---|---|
| B1 | INFO has a track: `IPRT` is read, else `ITRK`; the one that is there is changed, a new one is `IPRT`. RIFF 1.0 defines neither. |
| B2 | INFO without `CSET` takes any text: ISO 8859-1 where it can hold it, else UTF-8, which A3 reads. |
| B3 | MP4: the integer items (`tmpo`, `cpil`, `stik`, `rtng`, `tves`, ...) are numbers without a type too, in 1, 2, 3, 4 or 8 bytes. `trkn` has 8 or 6 bytes, as `disk`. |
| B4 | MP4: the names of the freeform items of Isrc and ReplayGain count in any case. The first spelling that is there is kept and changed, the others go. |
| B5 | ASF: Compilation is `WM/IsCompilation` (a BOOL, "0" or "1"), ReplayGain `REPLAYGAIN_TRACK_GAIN` and `REPLAYGAIN_ALBUM_GAIN`. Attribute names differ by case, these two do not. |
| B6 | 3GPP: Track is the byte behind the title of `albm` (TS 26.244 8.2), 0 to 255, without a total. It is the same in every language, so every `albm` gets it. A number without an album stands behind an empty title; a box that holds neither goes. |
| B7 | ID3v2: `IPLS`, and the frames `GRP1`, `MVNM` and `MVIN` of iTunes, are text frames (v2.2: `IPL`, `GP1`, `MVN`, `MVI`). `IPLS` is a list; writing ends it with a terminator (ID3v2.3.0 4.4). |
| B9 | ID3v2.4.0 frames 4.2.3: the genre keywords `RX` and `CR` stand without parentheses. |
| B10 | Opus, RFC 7845 5.2.1: the gain is `R128_TRACK_GAIN` and `R128_ALBUM_GAIN`, whole numbers in 1/256 dB against -23 LUFS. The ReplayGain fields give and take the value against -18 LUFS, 5 dB more, as "-6.50 dB". A set takes the `REPLAYGAIN_*` name away, which an Opus stream should not have. The item calls reach the stored number itself. |

## Left as it is

- `SYLT`, `ETCO`, `RVA2` and the other frames without a text form: bytes in, bytes out.
- `bext`, `cart` and `DISP`: read and removed, not changed.
- A `/` in a text of ID3v2.3 is not taken for a separator of several values: "AC/DC" is one artist.
- The text chunks of AIFF take ASCII only on writing, as AIFF 1.3 says; `ID3 ` holds any text.
- `SEEK` of ID3v2.4 is not followed. The tag it points to is found by its footer when it stands at the end.
