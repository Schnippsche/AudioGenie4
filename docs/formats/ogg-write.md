# Writing the tags of Ogg files

What AudioGenie4 writes in Ogg files (`.ogg`, `.oga`, `.opus`, `.spx`: Vorbis, Opus, Speex and FLAC), as built in step 9 (2026-12-26). How the files are read: `ogg.md`; the format: `ogg-sources.md`.

## What can be written

| Tag | Calls |
|---|---|
| The comment of the stream (`AG4_TAG_VORBIS_COMMENT`) | every call per tag and item, pictures, removal |
| The `PICTURE` blocks of a FLAC stream (`AG4_TAG_FLAC_PICTURES`) | pictures added and removed, a new run of blocks |
| ID3v2, APE, ID3v1 (and Lyrics3: removal) in front of the first and behind the last page | as around a FLAC stream; new ones too, with an info that Ogg has no place for them |

The general fields (`ag4_set_field`, `ag4_remove_field`) go into the comment, or into the tags of `Ogg.Write` (`tag-rules.md`).

## How it works

The comment is one packet at the start of the stream. Its pages are written again, every other page is copied. When the comment then takes more or fewer pages than before, the later pages of the same stream get a new number, and with it a new checksum: 8 bytes per page. No packet of
sound, no time stamp (granule) and no page of another stream changes.

- **In place** when the new packet is as long as the old one, or shorter: zero bytes fill the room, up to `MaxPadding`. RFC 7845 5.2 allows them for Opus; for Vorbis and Speex no rule names them, FFmpeg and mutagen accept them, and mutagen writes them itself. A FLAC block has no room behind it, so there
  only an equal length is in place.
- **Else a rebuild.** `AG4_OPT_PADDING_OPUS_TAGS` (0 by default) leaves room behind the comment, in Vorbis and Speex too.
- **What shares a page with the comment** (the `setup` packet of Vorbis) keeps its bytes. It moves to a page of its own when it no longer fits.
- **Bytes behind the comments** that are not zeros stay (RFC 7845 5.2 for Opus, when the first one has bit 0 set; Vorbis and Speex: every one, because no rule names them).
- **A crash during a save in place** can leave the page of the comment half written, with a wrong checksum (concept 6.4). The sound is not touched.

## The rating

Rating is the field `RATING`, read and written as the text it is, as in a FLAC file ([flac-write.md](flac-write.md)).

## The gain of an Opus stream

ReplayGainTrack and ReplayGainAlbum are written as `R128_TRACK_GAIN` and `R128_ALBUM_GAIN` (RFC 7845 5.2.1), converted from dB; a `REPLAYGAIN_*` field of the same gain goes. A value that is no gain, or lies outside -123.00 to 132.99 dB, is `AG4_VALUE_NOT_REPRESENTABLE` at the call. The rule is B10 of [tag-spec-audit.md](tag-spec-audit.md).

## Removing the comment

The format requires the packet. So all fields go, the name of the encoder's library (vendor) stays, and an info says so. A damaged comment can be removed, not changed.

## Pictures

They are fields `METADATA_BLOCK_PICTURE` of the comment (the base64 of a FLAC picture block), in every codec.

**FLAC in Ogg has two places**, and the caller names the tag: the comment, and `PICTURE` blocks as in a FLAC file, each in a packet of its own. FFmpeg and mutagen read only the comment there (tried with both); `metaflac` lists the blocks. A new run of blocks says so in an info. With the blocks the count of
the metadata packets in the first packet follows (0, "unknown", stays 0), and the flag of the last block stands on the last one.

**The audio digest** of a FLAC stream in Ogg leaves out all metadata packets behind the first one and their count (owner, 2026-12-26). Before, a picture changed the digest though the sound was the same.

## Files with more than one stream

- **Several streams at once** (video, subtitles, an index): the comment of the first audio stream is written, the others are copied (O1). An index of Skeleton 4 holds byte positions, which no longer fit after a rebuild: a warning, players then search.
- **Several recordings one behind the other** (chains): the first one is changed, the one AG4 shows; an info says that the others have comments of their own (O2).

## What is refused, with the technical reason

| Case | Reason |
|---|---|
| The page of the comment is missing or damaged | the packet is not whole; what stands there now cannot be told |
| Speex: a page is missing in front of the comment | the comment has no magic, so the packet found there may be sound |
| A change of a damaged comment, a damaged run of pictures | what the rest means is not known; the removal works |
| `InPlaceOnly` for a longer comment, and for every change of `PICTURE` blocks | the pages have no room |
| The comment begins on the first page of its stream (which every codec forbids), another stream begins behind it, and the new comment needs one page more, or no further page any longer | all first pages stand in front of all other ones (RFC 3533 4) |
| A FLAC block above 24 bits, a count above 65,535 | the format has no larger number |
| FLAC pictures: a page is missing among the metadata packets, or another stream begins among them | where the metadata ends cannot be told |
| A file with custom I/O | as in every format so far |

## Checks

- `tools/check/ogg_write_reference.py`: the layout once more in Python, written from the sources. `--selftest` (in WSL) writes comments of 10 bytes to 5 MB into files of FFmpeg in the four codecs and back, and pictures into the FLAC ones: FFmpeg must decode the same samples without a message, mutagen read
  the title, `metaflac` list the pictures and `flac -t` accept the file. `--vectors` writes `tests/data/ogg_write/vectors.txt`: 58 files and 194 cases, which AG4 must match byte for byte.
- `verify_ogg_pages` (`src/write/verify_ogg.*`) reads the planned file before anything is written, with a walk of its own: every packet but the comment is the same, in the same order and with the same granules; every number, checksum and flag is right. `tests/test_ogg_layout.cpp` makes each of these wrong
  and expects it to be found.
- `tests/test_ogg_save.cpp`: the calls of the C API. `tests/test_tag_edit_sweeps.cpp`: a fault and a crash at every call. `fuzz_write` with Ogg files.
- Nine saves per copy of 698 files, against the reference byte for byte, both digests, FFmpeg's samples and mutagen. On 2026-12-26: 698 files, 59 of them no
  file AG4 can open; 5,118 saves, 1,335 in place, 3,440 rebuilt, 343 refused with a reason the reference gives too and the file unchanged; no deviation. 40 removals of damaged comments are not compared byte for byte, because the reference does not split those.
- The cost (SSD): a file of one hour (165 MB) 0.6 s in place and 0.7 s with a rebuild, one of four hours (658 MB) 2.3 s and 2.6 s; a plain copy takes 0.05 s and 0.2 s. The time goes into reading and checking the sound before and after the save.

**What the checks found:** behind a damaged comment page of a Speex stream AG4 took the next packet, which is sound, for the comment, and removing the comment wrote over it. Such a file is refused now. A new picture in a FLAC stream changed the audio digest (above).

**The independent review before the merge** found no changed byte of sound in 6,400 saves of random files. It found, and tests hold since: a comment on the first page of its stream pushed a further page in front of the first page of the next stream, and no player opened the file; a change of the speaker mask in the
comment of a FLAC stream counted as damage of the sound (in FLAC files too, since M4); a picture above 16 MB was refused in Vorbis, Opus and Speex, where no limit of 24 bits stands; and bytes that belong to no page on both sides of an old page ended in an internal error.

`fuzz_write` found on 2026-12-27: in a damaged file the bytes in front of and behind an old comment page, which are no page, can make a valid page as soon as the page between them goes. AG4 saw it before the
write and ended in an internal error; it is refused with `AG4_UNSUPPORTED` now, the file unchanged. On 2026-12-29 the same with a new comment: it can complete a
false page header in front of it, which then hides the comment; refused in the same way.

**A known limit:** when the last piece of a chain has the serial number of the first one, the info about further pieces is missing. The save is right.
