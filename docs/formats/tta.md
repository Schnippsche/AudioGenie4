# TTA files

True Audio, version 1 (`TTA1`): read and written since 2026-12-27 (step 11). The sources are digested in `tta-sources.md`.

## The file

Tags at the start, a header of 22 bytes, the seek table (4 bytes per frame and a CRC-32), the frames (each ends in a CRC-32), tags at the end. A frame holds `256 * rate / 245` samples, the last one
fewer. The table is the only place that says how long the frames are.

## Reading

- `TTA1` stands directly behind the tags at the start. Other bytes in front are not skipped. A `TTA2` file is refused by name (`AG4_UNSUPPORTED_FORMAT`): the format is a draft.
- Every number of channels and bits the header names is reported, and 0 with a warning; more than 255 channels are told as unknown, with a warning.
- No sample rate or no samples: the file opens, the duration is unknown, a warning says so, and the audio reaches to the tags at the end.
- **The end of the audio** is the end of the last frame by the seek table, when the checksum of the table holds. So bytes of a frame that look like a tag are none. Bytes between that end and the tags
  are reported, stay in every save, and belong to nothing.
- **A file that was cut.** Its audio ends at the tags or at the end of the file, with a warning. A tag that was written behind the cut is found: the end by the table then lies inside the tag, and the
  search starts behind the table instead.
- **A wrong checksum** of the header or of the table is a warning. With a wrong table its sizes are not used, and the audio reaches to the tags at the end. The checksums of the frames are not read.
- A table above 16 MiB (48 days of sound) is not read; the audio reaches to the tags at the end.
- An encrypted file (audio format 2) is read and written as every other one, with an info.
- The general fields are read from APE, ID3v2, ID3v1, Lyrics3, in this order. `Tta.Read` changes it.
- The digest covers the header, the table and the frames.

## Writing

The tags stand around the audio, as in raw AAC files: ID3v2 in front, APE v2 (or v1) and ID3v1 behind, with pictures in ID3v2 and APE v2. The planner is `plan_tta_tags` (`src/write/tta_plan.*`) over
`plan_around_audio`. Not one byte of the header, the table or the frames changes.

A tag written behind audio that is cut off comes with a warning. The planned file is checked before the write: the reader has to find the tags where they were put.

`ag4_set_field` without a list writes the APE, ID3v2 and ID3v1 tags that are there, and makes an APE tag where there is none of them. `Tta.Write` and `Tta.Remove` change that (`tag-rules.md`).
APE is the default because FFmpeg writes it and FFmpeg and foobar2000 prefer it. Programs that know ID3 alone in TTA files (Picard, every program over TagLib or mutagen) do not see it: for them
`docs/profiles/id3v2-only.txt` or `old-players.txt` fits better.

## Tests

| What | Where |
|---|---|
| The reference, written from the digest, against files of FFmpeg, ffprobe and mutagen | `tools/check/tta_reference.py --selftest`, run by `tools/build/tta-selftest.bat` |
| The files of the reader tests and what the reference reads in them | `tests/data/tta/vectors.txt`, `tests/test_tta_reader.cpp` |
| The saved files | kind `tta` of `tools/check/around_audio_reference.py` (`tests/data/around_audio/vectors.txt`), `tests/test_tta_save.cpp`; the rules in `tests/test_tag_rules_save.cpp`; faults and crashes in `tests/test_tag_edit_sweeps.cpp` |
| Fuzzing | the seeds `tta_*` of `fuzz_open` and `fuzz_write` |

The run of 2026-12-27 over the 91 files, no problem: 6 files are refused at the open, as the reference says (4 are no TTA1 files, 2 end inside the header), 595 saves of the others. 403 of them were compared with the
file of the reference and are the same byte for byte; the reference does not make the other 192 (covers, a change of an ID3v2 tag the file holds, an APE tag at the start). Every save kept the bytes of
the audio range and the digest. One save was refused, a picture in an APE v1 tag.

What the other programs do:

- FFmpeg does not open a TTA file with an APE tag at the start. When the tag is removed, it does.
- FFmpeg takes the tag behind a cut last frame for the rest of that frame and decodes other samples there (5 saves). With as many zero bytes in place of the tag the samples are the same.
- mutagen takes bytes at the end of the last frame that look like an APE tag for a tag. AG4 goes by the seek table.
