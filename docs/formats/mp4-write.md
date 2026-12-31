# Writing the tags of MP4 files

What AudioGenie4 writes in MP4 files (`.m4a`, `.m4b`, `.mp4`, `.mov`, `.3gp`), as built in the steps 8a, 8b (2026-12-25) and 8c (2026-12-26). How the files are read: `mp4.md`.

## What can be written

| Tag | Calls |
|---|---|
| The iTunes metadata (`ilst`, `AG4_TAG_MP4_ILST`) of the movie, of a track or of the file | every call per tag and item, pictures, removal |
| New iTunes metadata of the movie | `ag4_add_tag(AG4_TAG_MP4_ILST)`, in `moov/udta/meta` |
| ID3v2, APE, ID3v1 (and Lyrics3: removal) in front of the first and behind the last box | as in raw AAC files |
| QuickTime user data (`AG4_TAG_MP4_UDTA`), 3GPP boxes (`AG4_TAG_3GPP_ASSET`), QuickTime metadata (`AG4_TAG_MP4_MDTA`), an ID3v2 tag in `ID32` (`AG4_TAG_ID3V2_IN_CONTAINER`), of the movie, of a track or (`mdta`, `ID32`) of the file | every call per tag and item, pictures where the tag has a place for them, removal |
| A new one of these four in the movie | `ag4_add_tag` with its type |
| Chapters | refused |

The general fields (`ag4_set_field`, `ag4_remove_field`) go into every kind of metadata the movie holds, or into the tags of `Mp4.Write` (`tag-rules.md`).

**A tag** is what the reader lists: one run of adjacent `©` boxes, one run of adjacent 3GPP boxes, one `mdta` metadata box, one `ID32` box. `udta` with a `meta` between two runs of `©` boxes holds two tags; a change goes to the one the caller named, and two runs never come to touch.

## The items of the iTunes metadata

- **Keys** are those the reader shows: four characters (`©` for the byte 0xA9), `0x` and eight hexadecimal digits, or `----:<mean>:<name>` (the mean ends at the next colon, the name may hold colons). `free` and `skip` are no keys. An item has no description and no language.
- **Fields.** The item a field is written as, and the one that goes with it because the reader takes it for the same field (with an info):

| Field | Item | Goes with it |
|---|---|---|
| Title, Artist, Album, AlbumArtist, Comment, Lyrics, Copyright | `©nam`, `©ART`, `©alb`, `aART`, `©cmt`, `©lyr`, `cprt` | |
| Composer, Encoder, Genre | `©wrt`, `©too`, `©gen` | `©com`, `©enc`, `gnre` |
| Year, Date | `©day`, the later call wins | |
| Track and TrackTotal, Disc and DiscTotal | `trkn` (8 bytes), `disk` (6 bytes); the other half stays | |
| Bpm, Compilation | `tmpo` (2 bytes), `cpil` (1 byte, "0" or "1") | |
| Isrc, ReplayGainTrack, ReplayGainAlbum | `----:com.apple.iTunes:` with `ISRC`, `replaygain_track_gain`, `replaygain_album_gain`; a spelling in other case that is there is kept (B4 of [tag-spec-audit.md](tag-spec-audit.md)) | |
| Rating | refused: `rtng` is the content advisory, no rating | |

- **Numbers as text.** `trkn` and `disk` take "n" or "n/total", each 0 to 65,535. An integer item takes a decimal number; an existing one keeps its type and width, a new one gets the width iTunes uses. What does not fit is `AG4_VALUE_NOT_REPRESENTABLE`, at the call.
- **One half of a pair.** `trkn` or `disk` stored as the text "3/12" or as an integer gives its halves too, and the item is written in the usual form. When the stored value is no pair of numbers and the change does not name both halves, the other one is empty, with a warning.
- **Zero bytes at the end** of a list or of an item (up to 7, some programs write four) stay the last bytes: a new item or value stands in front of them, because no program finds one behind them.
- **Text** is written as UTF-8 (type 1), also over an old UTF-16 value. `ag4_set_item_bytes` gives the value of one `data` atom: an existing item keeps its type, a new one gets type 0.
- **An item no change names keeps its bytes**, `free` boxes inside the list too. Changing the second of three values leaves the first and the third byte for byte.
- **An item without a value** (no `data` atom) that a change names is written anew, with an info: other programs read no value behind other boxes.
- **Covers.** `ag4_add_picture` puts a `data` atom behind the last one of `covr`, with the type number of its bytes (13 JPEG, 14 PNG, 27 BMP); another format gets none (type 0) and an info. `covr` has no field for a picture type, a description or a link: anything but a front cover without a
  description is `AG4_UNSUPPORTED`. `ag4_set_item_bytes` with the key `covr` changes the first cover. Removing one cover leaves the others byte for byte.
- **A damaged list** can be removed, not changed.

## The items of the other metadata

**QuickTime user data.** The key is `©` and three characters, or `0xA9` and six hexadecimal digits; the identity is key and language. A language is a packed ISO code (`eng`) or `mac:<n>`, as the reader shows it. Without one, a text goes to the first record of the key, which keeps its language; a new record is `und`.

- Text is UTF-8 for an ISO language, Mac OS Roman for a Macintosh language of the Roman script. What Mac OS Roman cannot hold becomes `und` and UTF-8 when the caller named no language (with an info), and is `AG4_VALUE_NOT_REPRESENTABLE` when they named the Macintosh one. More than 65,535 bytes are `AG4_VALUE_TOO_LARGE`.
- `ag4_set_item_bytes` gives the two bytes of the language code and the text behind them as it is, for every script. A language has one text: `ag4_append_item_text` is refused.

**3GPP boxes.** One box for each key and, where the box has one, language (three letters, new: `und`). `ag4_set_item_text`:

| Box | The text is |
|---|---|
| `titl`, `dscp`, `cprt`, `perf`, `auth`, `gnre`, `coll` | the text |
| `albm` | the title; the track number stays |
| `rtng`, `clsf`, `loci` | the text or the name; the other fields stay; a new one needs `ag4_set_item_bytes`, because the text says nothing of them |
| `kywd` | one keyword in place of all; `ag4_append_item_text` adds one (at most 254 bytes each, 255 of them) |
| `yrrc`, `urat` | a number, 0 to 65,535 and 0 to 255 |
| `thmb` | refused: a picture |

`ag4_set_item_bytes` gives the body behind version and flags; one too short for its fixed fields is refused. `ag4_add_picture` makes a `thmb`: a JPEG of the type Other without a description, because TS 26.244 has a place for nothing else.

**QuickTime metadata.** The key is the text of the reader (`com.apple.quicktime.title`); any text but an empty one and `#<n>`, which stands for an item without a key. `keys` and `ilst` are written together: a new key goes to the end, no entry goes or moves, so the index of every item stays. Numbers keep their type and width, floats too; a text that does not read back as
the same number is refused. New are `com.apple.quicktime.rating.user` as a float of 32 bits and `com.apple.quicktime.location.role` as a number of 4 bytes, everything else is UTF-8. Covers go into `com.apple.quicktime.artwork` by the rules of `covr`.

**ID3v2 in `ID32`.** Every call of an ID3v2 tag. The box keeps its language, a new one has `und`. The tag has no padding, because the room is the `free` box behind; a version 2.2 tag becomes the configured version. `AG4_TAG_ID3V2_3` and `AG4_TAG_ID3V2_4` still mean the tag in front of the boxes.

**Fields** (`ag4_set_tag_field`). The first name, or the one of the list the tag already holds; the others of the list go, and so do further languages and values, with an info. For one language there is `ag4_set_item_text`. A field without a name here is refused.

| Field | User data | 3GPP | `mdta` (`c.a.q.` = `com.apple.quicktime.`) |
|---|---|---|---|
| Title, Artist | `©nam`; `©ART`, `©prf` | `titl`; `perf` | `c.a.q.title`, `title`; `c.a.q.artist`, `artist` |
| Album, Genre | `©alb`; `©gen` | `albm`; `gnre` | `c.a.q.album`, `album`; `c.a.q.genre`, `genre` |
| AlbumArtist, Composer | -; `©com` | - | `album_artist`, `c.a.q.album.artist`; `composer`, `c.a.q.composer` |
| Year, Date (the later call wins) | `©day` | `yrrc`, a year alone | `c.a.q.creationdate`, `c.a.q.year`, `date` |
| Track, Disc and their totals | - | Track alone: the number in `albm`, 0 to 255 (B6 of [tag-spec-audit.md](tag-spec-audit.md)) | `track`, `disc` as the text "n/total" |
| Comment | `©cmt`, `©inf` | `dscp` | `c.a.q.comment`, `comment` |
| Copyright, Encoder | `©cpy`; `©swr` | `cprt`; - | `c.a.q.copyright`, `copyright`; `c.a.q.software`, `encoder` |
| Isrc | `©isr` | - | - |

**Damaged** tags can be removed, not changed, also when their last box has a wrong size: its bytes go up to the end of the box around it. An item the reader keeps unread in an undamaged tag can be removed or replaced.

## New and removed tags

- **New user data and 3GPP boxes** go to the end of `moov/udta`, which is made where it is missing. When a tag there ends in a box of a wrong size, they go in front of that tag: nothing behind such a box is found. In a file without a 3GPP brand an info tells that most programs do not look for the 3GPP boxes.
- **New `mdta` metadata** go to `moov/meta`, in the form Apple writes. In a file that is no QuickTime movie an info tells that many programs look only at the iTunes metadata.
- **A new `ID32`** goes to `moov/meta` too. `moov` holds one `meta` alone, so `mdta` and `ID32` exclude each other there.
- **A `meta` that holds nothing any more gives its place** to a new tag of another handler, also in the save that removes its last tag: it is replaced as a whole (owner, 2026-12-25). Nothing means its `hdlr`, `keys`, an `ilst` without an item and `free` boxes in which no sample lies. Anything else in it, also a box
  AG4 does not know, keeps it, and the new tag is refused.
- **A new tag beside one of its kind** in the movie is refused at the call, unless that one is removed in the same set: then the new one takes its place, in one write.
- **Removed `mdta` metadata** leave an empty `keys` and an empty `ilst`: the format requires both. A new tag takes them, whatever entries `keys` holds, because they name nothing.
- A removed run whose neighbours on both sides are of one kind leaves an empty `free` box, else two tags would become one. A damaged last box counts as a neighbour of its kind.
- **Several new things in one save** go behind each other: in `udta` the `©` boxes, the 3GPP boxes, then the `meta` with the iTunes metadata.

## Where the bytes go

The rules are written for the iTunes list; they hold for every run of boxes above.

A `free`, `skip` or `wide` box in which a sample chunk of any track, or an item of a `meta`, begins is no room: some programs keep chapter texts there. It keeps its bytes.

In this order; the first that fits is taken (strategy `AG4_WRITE_AUTO`):

1. **In place, inside `meta`:** the new list and one `free` box fill the old list and the `free` and `skip` boxes behind it, else also the `free` box directly in front of it. The rest is 0 bytes or at least 8, and its payload at most `MaxPadding`.
2. **In place, with the room behind `moov`:** when the list with its room ends `meta`, `udta` and `moov`, and `free`, `skip` or `wide` boxes follow `moov` directly, these go into `moov` as one `free` box behind the list. The sizes of the boxes above change, no sample moves. A new `meta` or `udta` at the end of `moov` goes there too. With several tags in one save, only the last one gets this room.
3. **Rebuild:** the list and a `free` box of `PaddingMp4` bytes; the headers above it keep their form. Everything behind it moves, so the positions are corrected.

Of a `free` box with more than 1 MiB of payload only the header is written, and zeros over the old list: a file with 300 MB of room costs neither memory nor writing.

Removing the list, or its last item, makes its bytes a `free` box; `meta` and `hdlr` stay, so a new list finds its place. A list without an item (FFmpeg writes one with `-fflags +bitexact`) is no tag for AG4: a new one takes its place.

## The positions

An MP4 file holds the places of its samples as offsets from the start of the file. A save that moves bytes corrects `stco`, `co64`, `saio` and `iloc` (the extents of construction method 0 that lie in this file) in all of `moov`, for every track, and in every other `meta` or `meco` box, also one in a `udta` outside `moov`. An `stco` whose
offsets no longer fit into 32 bits becomes `co64`; that makes `moov` larger, so the layout is made again until nothing grows any more. A track whose data lie in another file keeps its offsets. A data reference without the flag "in this file" that names no other file either is taken as this file, as other programs take it.

An offset that points into no byte the save keeps, or a table whose version or width cannot hold the new value, is `AG4_UNSUPPORTED`, and the message names the box. AG4 does not guess what an offset may have meant. A save in place changes no offset, so it is refused when it would write over a byte that one names; an offset behind the end of the file does not matter there.

**Two independent checks run before a byte is written:** `verify_mp4_positions` walks the boxes of the original and of the planned file with its own code and requires that every offset leads to the same bytes as before; and the planned file is refused when the sample tables place sound in bytes the save writes. After the
save the file is read again: its sound must be the same (for a video without sound, the media data of all tracks: O2).

## Fragmented files

A recording of a phone or a browser and a file for streaming hold their sound in fragments (`moof`, `mdat`, `moof`, `mdat`, ...). They are written as every other file (step 8c). When boxes move, AG4 corrects:

- **the runs of samples:** the explicit base in `tfhd`, else the `data_offset` of the `trun`. A base that counts from the `moof` moves with it, so those numbers change only when the samples move by another distance than their `moof`. When a base would become negative, it stays and the `data_offset` takes the difference;
- **`saio` in a `traf`:** it counts from the same base (encrypted files);
- **`tfra` and `mfro` in `mfra`,** the index at the end. An index with 32 bits gets 64 when a fragment passes 4 GiB;
- **`sidx`,** the index for streaming: the distance to the first fragment, and the length of a part in which boxes grow or shrink.

A recording that broke off is written too: the bytes its last box declares and never got move with that box, and a `moof` or an index that was cut stays as it is, because no reader takes it. Only the sound that the whole `moof` boxes name must be there.

A sample whose data lie in another file stays where it is there. An index entry that named no fragment before has no right value: it stays as it is, with an info (O6).

A file with an `sidx` whose boxes move gets the info that a streaming manifest that names byte ranges of this file has to be made again (O5): AG4 cannot know that manifest.

**When something that names data cannot be read** (a damaged header of a fragment, an `iloc` in a `moof`, a data reference to an `imda` box or of a wrong size, two tracks of one ID of which one has its data in another file), nobody can say which bytes hold sound. Boxes do not move then, and no `free` box is used either, because the sound could lie in it.
Only a change that keeps the length of the tag, or takes room inside the metadata itself, is written.

A run or a base without bytes names nothing. It keeps its number, or gets one inside the file. An `sidx` whose references do not end at the borders of boxes was wrong before: they are kept as near as possible, with the info of O6.

These saves are refused when boxes move, and written when the change fits in place: samples the save would tear apart or write over; a run without `data_offset` whose samples move by another distance than those in front of it; a `data_offset`, a first offset or a length that does not fit
its field; an `iloc` in a `moof`, because no source says from where it counts; parts of a `sidx` that change their length while an `ssix` divides them.

## Only in place

Files with several `moov` boxes (M7) are written in place only. When a change does not fit there, the save is `AG4_UNSUPPORTED` with the bytes that are free. `MaxPadding` does not bind in these files. A new ID3v2 tag in front would move the boxes: `ag4_add_tag` refuses it.

## The tags around the boxes

ID3v2 in front, APE and ID3v1 behind, by the rules of every other file with its tags around the audio (`tag-level-writing.md`). The MP4 family has no place for them; the caller decides, and the save tells what follows:

- a new ID3v2 tag in front: a warning, because many programs do not open such a file. Every offset moves with it;
- a new APE or ID3v1 tag behind: an info, because other programs may not find it. In a file with `mfra` the info also names the programs that look for this index at the end of the file;
- a tag behind a last box of size 0 ("to the end of the file") is refused: the box would swallow the tag; so is one behind a box that the end of the file cuts off, when its first bytes would be read as a further box.

## The gapless data

Without an edit list the encoder delay and the padding come from the item `----:com.apple.iTunes:iTunSMPB` of the list. A save that changes or removes it changes what AG4 and other programs know of them. It is done, with a warning (O1), and the check after the save leaves out these two values.

## What is still refused, with the technical reason

- A file whose audio cannot be located (contradictory sample tables, samples outside the file, a sound track in another file): the save could not be checked.
- A file whose sample tables place sound in the bytes the save would write.
- New iTunes metadata where `moov/udta` holds a `meta` box of another handler with content that stays, new `mdta` metadata or a new `ID32` where `moov` holds one: a second one is not allowed there.
- New iTunes metadata in a `meta` that is damaged in front of its handler (`hdlr`): there is no place for them.
- A box size above 32 bits in a header of 8 bytes.
- A file without an `mdat`, for example the initialization segment of a stream alone: it holds no sound.

These are refused at the call (`ag4_add_tag`), because no save could write them whatever the tag holds: new metadata without a place, an ID3v2 tag in front of a file that is only written in place, a tag behind a box of size 0. A change of a damaged tag is refused at the call too, and so is a new key in `mdta`
metadata (also that of a cover) where it would name an item that has none.

**Known limits.** Offsets from the start of the file in private boxes (`uuid`, for example `CTBO` of Canon cameras) are not known to AG4 and are not corrected when the boxes move. Every call on a tag replays the calls before it: many hundred calls on one tag before one save take seconds. The checks look at the first byte of a chunk or an extent, not at its length. A track with its data in another file whose sample table box (`stbl`) is damaged beyond recognition is taken for a track with its data in this file: the numbers of its fragments are changed when boxes move. No program can play such a track.

**The cost of many fragments** (release, x64, 2026-12-26, a rebuild of a file in the cache of the system, the structure checked): it grows in proportion to the fragments, about 0.13 ms each. An hour of sound with fragments of 6 seconds (599) takes 0.2 seconds, of 1 second (3,524) 0.6 seconds; with a fragment per AAC frame, half an hour (77,521) takes 10 seconds.
An hour of that last kind (155,041 fragments) needs more memory than `AG4_OPT_MAX_MEMORY_PER_HANDLE` allows by default (512 MiB), so it is refused when it is opened; with 4 GiB allowed its save takes 23 seconds. Most of the time goes into small reads.

## Checks

- `tools/check/mp4_reference.py --selftest-write` (`tools/build/mp4-write-selftest.bat`): the layouts and items in Python, written from the specifications, against FFmpeg (the hash of every stream, the decoder), ffprobe and mutagen; it writes `tests/data/mp4_write/vectors.txt`, which AG4 must match byte for byte.
- `tools/check/around_audio_reference.py`, kind `mp4`: the tags around the boxes; FFmpeg must find the same packets, also behind a new tag in front.
- `tests/test_mp4_ilst_write.cpp`, `test_mp4_layout.cpp`, `test_verify_mp4.cpp`, `test_mp4_save.cpp`, `test_mp4_pictures.cpp`; `fuzz_write` with MP4 files.
- `tests/test_tag_edit_sweeps.cpp`: a fault and a crash at every call, in place and with a rebuild that moves the sound.
- Nine saves per file (a title, a longer one, several items, a freeform item, the removal, new metadata, a cover and a forced rebuild among them), judged by the reference byte for byte, the hash of every stream, the
  decoder, mutagen, ffprobe and the position of every sample. On 2026-12-25: 263 files (11 of them no reader can open), 2,291 saves, 554 in place, 1,397 rebuilt, 340 refused with a documented reason and the file unchanged; 1,917 compared byte for byte, 55,808 positions, no fault. 34 saves are not compared byte for
  byte, because the reference cannot split those damaged files.

- `tests/test_mp4_fragment_save.cpp` and the fragment cases of `test_mp4_layout.cpp`: fragmented files against `tests/data/mp4_write/vectors_8c.txt` of the reference, byte for byte; in every rebuilt plan each changed field of a fragment or an index is made wrong, and left as it was, and the check must find it. The self-test
  writes 13 kinds of fragmented files with FFmpeg and compares the hash of every stream from the start and behind a jump.
- `tests/test_mp4_other_save.cpp`, `test_mp4_udta_write.cpp`, `test_mp4_mdta_write.cpp`: the other metadata against `tests/data/mp4_write/vectors_8b.txt` of the same reference, byte for byte. The reference has no codec for the ID3v2 tag in `ID32`; there it judges the layout, and mutagen reads the tag.
- The roundtrip has five further saves (`--only other`: user data, 3GPP boxes, `mdta`, `ID32`, all four removed) over 304 files, 41 of them for these kinds; ffprobe reads the user data and `mdta`, ExifTool (in WSL) the 3GPP titles. On 2026-12-25: 11 of the files cannot be opened by any reader; 1,235 saves, 1,073 accepted (153 in place, 920 rebuilt), 162 refused with a documented reason and the
  file unchanged; 1,055 compared byte for byte, 28,173 positions, 255 of 255 titles read by ExifTool, no fault. It had found that a tag whose last box has a wrong size could not be removed.
- Both parts again after step 8c, on 2026-12-26 in WSL over 335 files, 31 of them fragmented ones made for that step: 2,863 and 1,360 saves (754 in place, 3,123 rebuilt, 346 refused with a documented reason and the file unchanged), 3,825 compared byte for byte, 123,946 positions, no fault.

**The independent review before the merge of 8c** found, and tests hold since: a save in place wrote over samples in a `free` box that only a damaged fragment header named (the sound of that file was lost); the verifier took the track of a run from the wrong place when a `trak` was damaged; data in an `imda` box were
taken for data of the file; the memory for large indexes was not charged before it was used; the work grew with the square of the runs and rooms; and saves that are possible ended in an internal error where a run without bytes, an index over the end of the file or a base outside the file was involved. No file was damaged by those, because the
verifier stopped them. After the last correction 63,000 randomly built, cut and damaged files were saved without an internal error, and no sample was lost.

**The independent review before the merge of 8b** found no lost sample and no wrong position in 28,000 saves of damaged files. It found, and tests hold since: a save could join a whole run of boxes with a damaged one behind it, and new boxes could go into the middle of a damaged run; a cover was accepted for `mdta`
metadata that cannot take its key, and every later call failed; changes of a damaged `ID32` were refused only at the save; bytes for an unread `yrrc`, `urat` or `thmb` made a second box; a `©` box without a text went with the last item; a key set and removed again stayed in `keys`; the warning about further
values of a key was missing in the user data. A test for these found that a new tag was lost without a message when the damaged tag at the end of `udta` was removed in the same save. The layout now stops when a planned change has no place in the result.

**The independent review before the merge of 8a** found, and tests hold since: a data reference without flag and name was taken for another file, so its offsets stayed; a save in place could write over samples of another track that lay in a `free` box; a new item went behind zero bytes at the end of the list, where
no program finds it; the items of a `meco` were not corrected; hostile files with many tables were read in quadratic time; the other half of a pair stored as text became a wrong number.

**What the checks found and what was corrected:** a list without an item got a second list beside it; an item without a value got its value behind other boxes, where no other program reads it; a `meta` with a broken handler ended in an internal error. In the reader (since M2.6c): a file that gives fewer
bytes than its size promised let it read behind the end of a buffer; it is `AG4_TRUNCATED` now (`tests/test_short_reads.cpp`, every format).

`saio` and `iloc` are read by no other program at hand in a way that would show a wrong offset; their correction was compared with the specification and with FFmpeg's source only.
