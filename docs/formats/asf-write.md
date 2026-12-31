# Writing the tags of ASF files

What AudioGenie4 writes in ASF files (`.wma`, `.asf`, `.wmv`), as built in step 10 (2026-12-26). How the files are read: `asf.md`; the format: `asf-sources.md`.

## What can be written

| Tag | Calls |
|---|---|
| Content Description (`AG4_TAG_ASF_CONTENT`): title, artist (`Author`), copyright, comment (`Description`), `Rating` | every call per tag and item but bytes, appended values and pictures; a text has at most 65,535 bytes |
| Extended Content Description (`AG4_TAG_ASF_EXTENDED`) and Metadata (`AG4_TAG_ASF_METADATA`) | every call, pictures too; a value has at most 65,535 bytes |
| Metadata Library (`AG4_TAG_ASF_METADATA_LIBRARY`) | every call, pictures too, with a language; the only one for a value above 65,535 bytes |
| ID3v2 in front, APE and ID3v1 behind the objects (and Lyrics3: removal) | as around MP4 boxes; new ones too: a warning for ID3v2, because many programs do not open such a file, an info for the others |

The general fields (`ag4_set_field`, `ag4_remove_field`) go into the Content Description and the Extended Content Description Object, or into the tags of `Asf.Write` (`tag-rules.md`).

## How it works

An ASF file begins with a header, a list of objects that each give their size. The objects the caller named are written again, everything else is copied. No position in the file counts from its start (`asf-sources.md`, chapter 10), so a longer header changes no index.

- **A window** is the run of adjacent tag objects and Padding Objects around a changed object. Only windows are written.
- **In place** when the new objects fit into every window. The rest of each becomes one Padding Object, at least 24 bytes; with 1 to 23 bytes left over the save is a rebuild.
- **Else a rebuild**, which leaves `AG4_OPT_PADDING_ASF` bytes (4 KB) in each window, so that the next change is in place. Files of Windows Media have their padding elsewhere: the first change of a title is a rebuild there.
- **What follows:** the size of the header, both sizes of a Header Extension Object, the number of objects (one that was wrong keeps its difference), and the size of the file in the File Properties Object, unless the Broadcast flag makes it invalid. The file ID stays: a new one would have to
  go into the Data Object too, and the same save would give other bytes every time.
- **New objects:** Content Description and Extended Content Description at the end of the header, Metadata and Metadata Library at the end of the first Header Extension Object, which is made where the file has none.

A crash during a save in place can leave a window half written; a strict program may then refuse the file (concept 6.4). The sound is not touched. `AlwaysRebuild` avoids it.

## Attributes

- An existing attribute keeps its type and its width; a text that is no such value is `AG4_VALUE_NOT_REPRESENTABLE`. A new one gets the type of Microsoft's attribute list (`IsVBR` a BOOL, `WM/SharedUserRating` a number), any other name a text. An attribute no change names keeps its bytes.
- **Names that belong together:** Track is `WM/TrackNumber` ("3/12" with a total) and takes `WM/Track` away, which counts from 0; Genre is `WM/Genre` and takes `WM/GenreID` away; both with an info.
- **A key** means the attribute of the whole file. That of a single stream changes through its item ID.
- **A language** goes to the end of the Language List. It is refused where a new entry would become the language of something nobody named: without a list, with an empty one that attributes point into, and where an attribute or a stream points behind the end of the list. 101 of the 128 files of the library have a list; FFmpeg writes none.
- **The same field in two objects,** of two kinds or of the same: when the reader takes the other one first, an info says so.
- **A number** whose width no reader takes (a DWORD of 2 bytes) is not changed by a text: only bytes and the removal work.
- **Pictures** are `WM/Picture`: type, media type, description, image. A picture above 65,535 bytes fits only into the Metadata Library; the refusal elsewhere names it.

## What is refused, with the technical reason

| Case | Reason |
|---|---|
| A change of a damaged object | what the rest means is not known; the removal works |
| A new object where the objects do not fill the header (or the Header Extension Object) | what stands there now hides everything behind it: no program would find the new one |
| A new tag behind a Data Object without an end by its size (an unfinished recording, a file that was cut) or behind another object that was cut | it would become a part of that object |
| `InPlaceOnly` without room | |
| A file without sound, a file with custom I/O | as in every format so far |

**Protected and signed files** are written (O1): protection and signature stay, and a warning says that a signature no longer matches the changed header, also when only the file size in it changes with a tag behind the objects.

## Checks

- `tools/check/asf_write_reference.py`: the rules once more in Python, written from the specification. `--selftest` (in WSL) changes files of FFmpeg and copies of library files eleven times in a row: FFmpeg must decode the same samples, mutagen, ExifTool and FFmpeg read the values and pictures. The
  property reader of Windows read title, artist, album, year, genre, track and duration of a result. `--vectors` writes `tests/data/asf_write/vectors.txt`: 23 files and 228 cases, which AG4 must match byte for byte through the C API (`tests/test_asf_save.cpp`).
- `verify_asf_header` (`src/write/verify_asf.*`) reads the planned file before anything is written, with a walk of its own: every object that is neither an attribute object nor padding is the same, in the same order; every attribute object the caller did not name (`WritePlan::named_objects`) is there byte for byte; sizes, count and file size follow; everything behind the header is copied. `tests/test_asf_verify.cpp`
  changes every single byte outside the tags of eight planned headers and expects each to be found (but the letters of a new language, which are content).
- `tests/test_tag_edit_sweeps.cpp`: a fault and a crash at every call. `fuzz_write` with ASF files (`add_asf_changes`).
- Ten saves per copy of 419 files (4,065 saves, no deviation), against the reference byte for byte, the digest, FFmpeg's samples and mutagen.
- The cost (SSD): a file of one hour (248 MB) 0.06 s in place and 0.2 s with a rebuild, one of four hours (992 MB) 0.2 s and 0.6 s; a plain copy takes 0.08 s and 0.3 s.

## Known limits

- With the Metadata Library in one Header Extension Object and the Language List in a later one, a language is written, but AG4 reads the attribute without it: the reader reaches the attributes before the list. No file of the library or the corpus is built so.
- Every call looks at the tag as it will be after the calls before it, so thousands of calls in one set take time (1,600 new attributes: 2.6 seconds).
