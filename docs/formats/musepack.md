# Musepack files

Musepack (`.mpc`), stream versions 7 (`MP+`) and 8 (`MPCK`): read and written since 2026-12-29 (step 12). The sources are digested in `musepack-sources.md`.

## The file

Tags at the start, the stream, tags at the end. A stream of version 7 is a header of 24 bytes and frames that are not byte aligned. A stream of version 8 is a chain of packets (a key of two letters, a
size, the payload): `SH` with the properties, `RG` with the gain, `EI` with the encoder, `SO` with the way to the seek table, `AP` with the sound, `ST` (seek table), `CT` (chapters), and `SE` at the end.
No position in the file is absolute, so a tag in front moves the stream without a change.

## Reading

- `MPCK`, or `MP+` with version 7, stands directly behind the tags at the start. `MP+` with another version is refused by name (`AG4_UNSUPPORTED_FORMAT`). Versions 4 to 6 have no signature and are not
  recognised.
- **The end of a stream of version 8** is the end of `SE`. `SO` leads to `ST`, and from there it is a few reads, however long the file is. Where that way is broken, all packets are walked. Bytes
  between `SE` and the tags are reported, stay in every save, and belong to nothing.
- **The end of a stream of version 7** is the start of the tags at the end: the header does not say how long the frames are. When the file ends in what looks like an ID3v1 tag alone, the frames are
  walked: three bytes of sound can look like one.
- **A file that was cut.** Its audio ends at the tags or at the end of the file, with a warning. A tag that was written behind the cut is found. An `SE` that is not exactly 3 bytes long is the rest of a
  cut file: its size is then the first byte of the tag behind it.
- **A wrong checksum of `SH`**, a reserved sample rate or no samples is a warning; what is unknown is told as unknown.
- The profile is reported in eighths, as version 8 stores it (80 is "Standard"). The silence at the start is the encoder delay.
- **The chapters** (O1) are a tag of the kind `AG4_TAG_MUSEPACK_CHAPTERS` with one item per chapter: its times and its fields. A cover in a chapter is a picture of the file.
- **The gain in the stream** (O2) is a tag of the kind `AG4_TAG_MUSEPACK_GAIN` with up to four ReplayGain items. Version 8 stores the loudness, the item holds the adjustment: `64.82 - value / 256` dB.
- The general fields are read from APE, ID3v2, ID3v1, Lyrics3, in this order; the two ReplayGain fields from the stream last (`StreamGain`). `Musepack.Read` changes it.
- The digest covers everything from the signature to the end of the audio, chapters and seek table included.

## Writing

The tags stand around the audio, as in TTA files: ID3v2 in front, APE v2 (or v1) and ID3v1 behind, with pictures in ID3v2 and APE v2. The planner is `plan_musepack_tags` (`src/write/musepack_plan.*`)
over `plan_around_audio`. Not one byte of the stream changes: the chapters and the gain in it are read only, and every call that would change them says so (`AG4_UNSUPPORTED`).

- A new ID3v2 tag comes with an info: FFmpeg 8.1 does not open a Musepack file that begins with one (8.0.1 does).
- `ag4_set_field` without a list writes the APE, ID3v2 and ID3v1 tags that are there, and makes an APE v2 tag where there is none of them: the tag every program tried here writes.
  `Musepack.Write` and `Musepack.Remove` change that (`tag-rules.md`).
- A ReplayGain field goes into the tags. When the stream has a value of its own, an info says that it stays and that programs may use that one.
- A tag written behind audio that is cut off comes with a warning. The planned file is checked before the write: the reader has to find the tags where they were put.
- **Known refusal.** A file that was cut inside its header packets takes no tag at the end where the open packet would swallow the first bytes of the tag (`AG4_VALUE_NOT_REPRESENTABLE`, the file stays
  as it is). Such a file holds no sound. A tag at the start works.

## Tests

| What | Where |
|---|---|
| The reference, written from the digest, against files of `mpcenc`, `mpcchap`, `mpcgain`, and against `mpcdec`, ffprobe and mutagen | `tools/check/musepack_reference.py --selftest`, run by `tools/build/musepack-selftest.bat`; the Musepack tools run in WSL only |
| The files of the reader tests and what the reference reads in them | `tests/data/musepack/vectors.txt`, `tests/test_musepack_reader.cpp` |
| The saved files | kinds `musepack` and `musepack7` of `tools/check/around_audio_reference.py` (`tests/data/around_audio/vectors.txt`), `tests/test_musepack_save.cpp`; the rules in `tests/test_tag_rules_save.cpp`; faults and crashes in `tests/test_tag_edit_sweeps.cpp` |
| Fuzzing | the seeds `mpc_*` of `fuzz_open` and `fuzz_write`; 15 minutes of each with 6 processes on 2026-12-29: nothing found |

The run of 2026-12-29 over the 164 files, no problem: 11 files are refused at the open, as the reference says, 1,071 saves of the others. 729 of them were compared with the file of the reference and are
the same byte for byte; the reference does not make the other 342 (covers, a change of an ID3v2 tag the file holds, an APE tag at the start). Every save kept the bytes of the audio range and the digest.
8 saves were refused: 4 are the known refusal above, 2 a picture in an APE v1 tag, 2 a second front cover in an APE tag.

What the other programs do:

- `mpcdec` and FFmpeg take the tag behind a cut stream for sound and decode other samples there (17 answers). The key of an audio packet is `AP`, and an APE tag begins with `APETAGEX`.
- FFmpeg does not open a Musepack file with an APE tag at the start.
- mutagen takes bytes at the end of a cut header that look like an APE tag for a tag; AG4 reads them as a part of the header.
