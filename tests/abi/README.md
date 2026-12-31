# Callers of the C ABI

Callers that are not C++ load the library and walk through the whole C ABI of M1.
They all do the same steps and print one `name=value` line per result; the output must equal `expected.txt` byte for byte. The expected values come
from the header (status numbers, option ids, structure sizes) and from the concept (defaults of chapter 5.3, the text format, the size-query
protocol), **never from the output of the library**. If the library and the expectation disagree, that is a finding to look at (a bug in the library, in
the expectation or in the caller); the expected file is not adjusted to make a run pass.

| File | Language | Runs where |
|---|---|---|
| `caller.c` | C11 | Windows x86, x64 and ARM64 (MSVC, linked against the import library), Linux and macOS (gcc, clang) |
| `Caller.cs` | C# 5 | Windows x86 and x64, compiled in memory and run inside Windows PowerShell of the same architecture (`tools\build\run-cs-caller.ps1`); Linux and macOS: `dotnet` with `Caller.csproj` (only where a .NET SDK is installed, so in the CI, not on the development machine's WSL) |
| `caller.py` | Python 3, `ctypes` | Windows x64 (Python 3.13) here; Windows x86 (32-bit Python), Windows ARM64, Linux and macOS in the CI |

Run them with `tools\build\run-abi-callers.bat <x64|x86> <debug|release>` (Windows) or `tools/build/run-abi-callers.sh <debug|release>` (Linux, e.g.
in WSL); the library has to be built before. `tools\build\check-all.bat` runs them together with everything else.

## The scenario

Versions and status names (among them `AlreadyExists`, -308, of the picture calls); `ag4_capabilities` (also with a `struct_size` that is too small and with `NULL`); the configuration (defaults, a value outside
its range with the error object, the refused combination UTF-8 with ID3v2 version 3, a UTF-8 string with the size-query protocol, loading and saving the
text format, an unknown key as a warning); setting and clearing a log callback; `ag4_close(NULL)`; `ag4_recover` in a directory with a non-ASCII name
(a temporary file next to an intact original is removed, an orphan is kept and reported, a null directory and a too small `ag4_call_options` are refused);
`ag4_probe` in the same directory (a file of 200 MPEG 1 Layer III frames of 417 bytes with the header `FF FB 90 00`, which every caller writes itself,
is MPEG audio, MP3, version 10, layer 3, confidence 100 for the extension `.mp3`; a file of 4096 zeros is unknown with confidence 0; a missing file
gives `NotFound`; a too small `ag4_identity` is refused); the read path of M2.4 (an ID3v2.3 tag of 82 bytes that every caller builds by hand -
TIT2 "Title" and an APIC whose image is a PNG header of 2 x 3 pixels - in front of the same 200 frames, opened from the file and then from memory
through custom I/O: audio properties, identity, diagnostics, audio ranges, fields, tags, items, picture information and bytes, the MD5 digest of the
audio (the value of `tools/check/mpeg_reference.py --digest`, a too small buffer left untouched), a missing file); a batch (`ag4_batch_analyze`, M2.5)
of the tagged file and the missing path (`OkWithWarnings`, the handle with its title and `NotFound` with `NULL` at their indexes);
a WAV file (M2.6a) that every caller builds byte by byte next to the tagged MP3 - RIFF/WAVE of 4,086 bytes with `fmt ` (PCM, 2 channels, 8,000 Hz, 16 bit),
`data` (1,000 frames of silence, 4,000 zero bytes) and `LIST/INFO` with INAM "Title" and IART "Artist" (NUL-terminated, a pad byte behind IART) -
opened with `ag4_open` and printed as `wav.container=5` (WAV), `wav.codec=10` (PCM), `wav.samples=1000`, `wav.title=Title` and `wav.artist=Artist`;
then (M4) the title is set to "Saved title" and saved - the INFO list has no room behind it, so it is a rebuild with a new JUNK chunk and a patched form size - and a reopen reads it back: `wav.save.set_title=0`, `wav.save.status=0`, `wav.save.strategy=2`, `wav.save.reopen=0`, `wav.save.title=Saved title`, `wav.save.artist=Artist`; the rules of the general fields on it (`ag4_set_tag_rules`, `ag4_get_field_tag`): with `Wav.Read = None` the title is not found, a tag in Write and Remove is refused, with `Wav.Read = Info` the title comes from the INFO list (`wav.rules.*`); the file is then closed (`caps.formats=8191`: MPEG audio, WAV, RF64, RIFX, AIFF, BW64, FLAC, MP4, ASF, Monkey's Audio, WavPack, Ogg and AAC);
an AIFF file (M4) that every caller builds byte by byte next to the tagged MP3 - FORM/AIFF of 4,082 bytes with `COMM` (2 channels, 1,000 frames, 16 bit, 8,000 Hz), `NAME` "Title" (a pad byte), `AUTH` "Artist" and `SSND` (4,000 zero bytes) - opened with `ag4_open` and printed as `aiff.container=15` (AIFF), `aiff.codec=10`, `aiff.samples=1000`, `aiff.title=Title` and `aiff.artist=Artist`;
then the title is set to "Saved title" and saved - `NAME` has no room behind it, so it is a rebuild with a new JUNK chunk and a patched FORM size - and a reopen reads it back: `aiff.save.set_title=0`, `aiff.save.status=0`, `aiff.save.strategy=2`, `aiff.save.reopen=0`, `aiff.save.title=Saved title`, `aiff.save.artist=Artist`;
a native FLAC file (M2.6b) of 113 bytes that every caller builds byte by byte (the CRC-8 and CRC-16 of the frames are computed in each language from their
polynomials) - `fLaC`, STREAMINFO (not last; block sizes 16 / 16, frame sizes 0, 8,000 Hz, 1 channel, 16 bit, 32 samples, MD5 0), VORBIS_COMMENT (last; vendor
"ag4", `TITLE=Title`, `ARTIST=Artist`) and two frames of 16 samples (fixed block size, 8-bit uncommon block size 15, CONSTANT subframes of 0) - opened with
`ag4_open` and printed as `flac.container=3` (FLAC), `flac.codec=7` (FLAC), `flac.samples=32`, `flac.title=Title` and `flac.artist=Artist`; then (M4) the title is set to "Saved title" and saved - the tag has no padding, so it is a rebuild - and a reopen reads it back: `flac.save.set_title=0`, `flac.save.status=0`, `flac.save.strategy=2`, `flac.save.reopen=0`, `flac.save.title=Saved title`;
an MP4 file (M2.6c) of 2,653 bytes that every caller builds byte by byte (C and C# from the same table, Python from its boxes; the bytes were checked
with ffprobe, which reads `pcm_s16be`, 8,000 Hz, 1 channel, 1,000 samples, the title and the artist) - `ftyp` (major brand `M4A `), `moov` with `mvhd`,
one `trak` (`tkhd`, `mdia` with `mdhd` 8,000 Hz, `hdlr` `soun`, `minf` with `smhd`, `dinf`/`dref` and `stbl`: one ISO AudioSampleEntry `twos`, 1 channel,
16 bit, 1,000 samples of 2 bytes in one chunk) and `udta/meta` (handler `mdir`) with the iTunes items `©nam` "Title" and `©ART` "Artist", then `mdat` with
2,000 zero bytes - opened with `ag4_open` and printed as `mp4.container=2` (MP4), `mp4.codec=10` (PCM), `mp4.samples=1000`, `mp4.title=Title` and
`mp4.artist=Artist`;
an ASF file (M2.6d) of 908 bytes that every caller holds as the same byte table (C and C#; Python as hex; built by `tests/support/asf_builder.hpp` and checked with
`tools/check/asf_reference.py`, ffprobe and mutagen) - the Header Object with File Properties, one audio Stream Properties Object (WMA 0x0161, 1 channel, 8,000 Hz), an
empty Header Extension Object and a Content Description Object with Title "Title" and Author "Artist", then the Data Object with four data packets of 128 bytes
(100 ms each, no preroll) - opened with `ag4_open` and printed as `asf.container=8` (ASF), `asf.codec=16` (WMA), `asf.samples=3200`, `asf.title=Title` and
`asf.artist=Artist`;
a Monkey's Audio file (M2.6e) of 200 bytes that every caller holds as the same byte table (C and C#; Python as hex; built by `tests/support/ape_builder.hpp`,
its export `abi_caller`, and checked with `tools/check/ape_audio_reference.py`, ffprobe and mutagen) - version 3.99 with `APE_DESCRIPTOR`, `APE_HEADER`
(1 channel, 8,000 Hz, 16 bit, one frame with 4,000 blocks), a seek table of one entry and one frame of 16 bytes, then an APEv2 tag with Title "Title" and
Artist "Artist" - opened with `ag4_open` and printed as `ape.container=9` (Monkey's Audio), `ape.codec=19` (APE), `ape.sample_rate=8000`,
`ape.channels=1`, `ape.bits_per_sample=16`, `ape.samples=4000`, `ape.duration_ms=500`, `ape.title=Title` and `ape.artist=Artist`;
a WavPack file (M2.6f) of 154 bytes and a WavPack DSD file of 68 bytes, each held by every caller as the same byte table (C and C#; Python as hex; built by
`tests/support/wavpack_builder.hpp`, its exports `abi_caller` and `abi_caller_dsd`, and checked with `tools/check/wavpack_reference.py`, ffprobe and mutagen).
The first is one lossless stereo block (stream version 0x410, 16 bit, 44,100 Hz, 4,000 samples, a bitstream of 16 bytes) followed by an APEv2 tag with Title
"Title" and Artist "Artist"; it is printed as `wv.container=10` (WavPack), `wv.codec=20` (WavPack), `wv.version=1040` (0x410), `wv.profile=1` (lossless),
`wv.sample_rate=44100`, `wv.channels=2`, `wv.bits_per_sample=16`, `wv.samples=4000`, `wv.duration_ms=90`, `wv.audio_start=0`, `wv.audio_end=50` (the one
block; the tag is not audio), `wv.rate_multiplier=0`, `wv.title=Title` and `wv.artist=Artist`. The second is one DSD block (header rate 44,100 Hz, the DSD
flag, sub-block 0x0e with the shift 3, no tag) and gives `wvdsd.container=10`, `wvdsd.codec=20`, `wvdsd.profile=33` (lossless 1 + DSD 0x20),
`wvdsd.sample_rate=352800` (the rate of the header x the multiplier, the "byte" rate in which the sample count counts), `wvdsd.channels=2`,
`wvdsd.bits_per_sample=0`, `wvdsd.samples=4000` and `wvdsd.rate_multiplier=8` (1 << 3; the native 1-bit rate is 8 x `sample_rate`; ffprobe reports
352,800 Hz there too).
`ag4_audio_properties` grew by `rate_multiplier` and `reserved` (88 bytes); the callers declare them and print `rate_multiplier` for these two files only;
an Ogg Opus file (M2.6g) of 161 bytes, held by every caller as the same byte table (C and C#; Python as hex), built with the pages of
`tools/check/ogg_reference.py` and checked with it, ffprobe and mutagen: OpusHead (version 1, 1 channel, pre-skip 312, input rate 48,000 Hz, family 0)
alone on the bos page, OpusTags (vendor "ag4", TITLE=Title, ARTIST=Artist) on the second page, and two audio packets of 3 bytes on the eos page with
the granule 312 + 2 x 960; it is printed as `ogg.container=4` (Ogg), `ogg.codec=9` (Opus), `ogg.version=1` (the OpusHead version), `ogg.sample_rate=48000`,
`ogg.channels=1`, `ogg.samples=1920` (the last granule minus the pre-skip), `ogg.duration_ms=40`, `ogg.encoder_delay=312` (the pre-skip),
`ogg.title=Title` and `ogg.artist=Artist` (ffprobe gives 46.5 ms: it does not subtract the pre-skip);
a raw AAC (ADTS) file (M2.6h) of 202 bytes that every caller builds byte by byte from `docs/formats/aac-sources.md` (checked with
`tools/check/aac_reference.py`, ffprobe and mutagen): an ID3v2.3 tag of 26 bytes with TIT2 "Title", three ADTS frames of 16 bytes (`FF F1 50 80 02 1F FC`:
MPEG-4, LC, 44,100 Hz, channel configuration 2, no CRC, buffer fullness `0x7FF`, one raw data block of 9 zero bytes) and an ID3v1 tag (title "V1title", artist
"Artist"); it is printed as `aac.container=13` (ADTS), `aac.codec=5` (AAC), `aac.version=40` (MPEG-4 AAC), `aac.profile=2` (LC), `aac.sample_rate=44100`,
`aac.channels=2`, `aac.bits_per_sample=0`, `aac.vbr=1` (the fullness `0x7FF`), `aac.samples=3072` (3 x 1,024, the estimate of Decision 1 equals the count here),
`aac.samples_exact=0` (no `AG4_OPT_EXACT_FRAME_SCAN`), `aac.duration_ms=69`, `aac.audio_start=26`, `aac.audio_end=74` (the tags are not audio),
`aac.title=Title` (the ID3v2 tag comes before ID3v1) and `aac.artist=Artist` (from ID3v1: the ID3v2 tag has no artist); ffprobe reads the three packets,
LC and 2 channels (its sample rate is 0: the zero payload does not decode) and gives the ID3v1 title, mutagen 44,100 Hz, 2 channels and the TIT2;
then (step 7b, writing per tag in raw AAC) the lines `aac_write.*` on a fresh copy of the same bytes, `aac_write.aac`: `ag4_set_field` sets the title "New title" by the rules of `docs/formats/tag-rules.md`; of its two tags the ID3v2 tag is removed, a new `AG4_TAG_ID3V2_3` tag gets the title "Für AAC" and a new APE v2 tag the title "APE title"; the save is `Ok` and a rebuild (the tag in front grows), and the reopened file lists three tags - ID3v2.3 (3), APE v2 (6) and the ID3v1 tag that was there (1) - with the titles "Für AAC", "APE title" (the calls per tag came later) and "New title";
then (step 11) the lines `tta.*`: a TTA file of one frame, 70 bytes (`one_sample` of `tools/check/tta_reference.py`); its identity and properties, `ag4_set_field` for the title, which makes an APE v2 tag by the default rules, the save, and the tag and the title after a reopen;
then (step 12) the lines `mpc.*`: a Musepack file, 137 bytes (`sv8_small` of `tools/check/musepack_reference.py`); the same calls, and after the reopen all its tags - the gain in the stream (27), the chapters (26) and the new APE v2 tag (6) - and the gain of the stream as the general field;
20,000 calls of one function, then a check that the stack is still in order.

The expected values of the read path follow from the bytes and the documented rules: 200 frames of 1,152 samples are 230,400 samples and 5,224 ms
at 44.1 kHz; the audio begins behind the tag at 82 and is 83,400 bytes long; a file without any padding bit is counted from its size and marked
as estimated (`samples_exact=0`, with an info diagnostic that mentions the padding; `docs/formats/mpeg-audio.md`). The first expectation had
`samples_exact=1` - the documentation said "the padding pattern" makes the reader walk the frames; the code walks only where the head and the
tail differ, and the documentation now says so.

## The write path (M3, first slice)

After the AAC file every caller copies the tagged MP3 (82-byte ID3v2.3 tag without padding, then the 200 frames) to `saved.mp3`, opens it and prints the
lines `save.*`: a NULL value and `AG4_FIELD_NONE` are `InvalidArgument` (-300); `ag4_set_field` for Title ("Saved") and Track ("5"); `ag4_has_changes` is 1 and
the state 2 (Modified); the title still reads "Title" before the save; `ag4_save_changes` is `Ok` with `AG4_SAVE_REBUILD` (2: the tag has no padding and gets a
new frame, so it grows) and no warning; the state is 1 (Analyzed) and `ag4_has_changes` 0 afterwards; the handle and a reopen read "Saved" and "5"; the MD5
of the audio is still the value of `open.digest.md5` (the audio bytes are the same); a second save writes nothing (`AG4_SAVE_NONE`); `ag4_discard_changes`
and `ag4_close` are `Ok`. The expected values come from the concept (the planner's rule for a growing tag, the state machine of chapter 4) and from the
bytes of the copy, not from the library's output; the first run of the C caller agreed with them.

Behind them every caller writes a fresh copy of the same bytes, opens it and prints the lines `tagedit.*` (writing per tag and per item): `ag4_remove_tag` with
`NULL` is `InvalidArgument` (-300), with an unknown tag ID `NotFound` (-100); `ag4_add_tag` for `AG4_TAG_ID3V2_2` is `Unsupported` (-109); `ag4_set_tag_field`,
`ag4_set_item_text` and `ag4_remove_item` with an unknown ID are `NotFound`, and so is `ag4_get_tag_field` for an unknown tag. The numbers are those of `ag4.h`,
not the library's output. The x86 stack check of the C caller (`stdcall_leaves_the_stack_alone`) calls `ag4_status_name` and `ag4_remove_tag` (with a `NULL` handle and a 64-bit argument) through pointers declared `__stdcall` by hand and compares the stack pointer; the other new functions are only called through the header and `AG4_CALL`.

The picture calls (step 5 of writing per tag) are walked in two places, with the 33 bytes of the PNG head of 2 x 3 pixels that the tag of the MP3 holds: on a second fresh copy of the MP3 (`tagedit.pic.*`) the list shows one picture; `ag4_add_picture` into the ID3v2 tag with the description "" is `AlreadyExists` (-308, the old `APIC` holds ""), with "x" it is `Ok`, with "x" again `AlreadyExists`, with the picture type 21 `InvalidArgument` (-300), with 16 bytes that are no image `Ok` (removed again at once); `ag4_add_picture_as` with the width -2 is `InvalidArgument`, with a media type and four numbers `Ok` (removed again too); the picture ID of the added picture is `NotFound` for the reading calls (the file is shown as analysed until the save); `ag4_remove_picture` of the old picture is `Ok` and a second time `NotFound`; the save is `Ok`, and the reopened file lists one picture (type 3, 2 x 3 pixels, `image/png`, the description "x", the 33 bytes). On the FLAC file (`flac.pic.*`) `ag4_add_tag(AG4_TAG_FLAC_PICTURES)` is `Ok` and a second one `Unsupported` (a run is made while none is held), `ag4_add_picture` with the description "front" is `Ok`, the save is `Ok`, and the reopened file lists one picture of type 3, 2 x 3 pixels, with that description; removing it is `Ok` and a second time `NotFound`. The numbers are those of `ag4.h` and of the design, written before the first run.
The mixed set (step 6) is walked on a third fresh copy of the MP3 (`tagedit.mix.*`): `ag4_set_field` of the title and `ag4_set_item_text` of a `TXXX` with the description "d" go into one set of changes, the save is `Ok`, and the reopened file has the title "Mixed title" and three items in its ID3v2 tag (`TIT2`, `APIC`, and the `TXXX` behind them with "d" and "x"). The values are those of the header (one set, a new item behind the items of its tag), written before the first run.

## What the runs showed about the callers themselves

- **The calling convention on x86 is checked by the C caller only.** It calls `ag4_status_name` through a pointer that is declared `__stdcall` by hand (not by
  the header) and compares the stack pointer before and after. When the library was built with `cdecl` instead (a mutation of `AG4_CALL`), this check
  fails. The C# caller does **not** notice: the .NET runtime repairs the stack after a P/Invoke call, so the 20,000-call loop passes with the wrong
  convention too. The loop is kept (it still catches a crash or a drift), but a C# or Python pass says nothing about `stdcall`.
- **The C# caller does not run as an executable on this machine.** The antivirus program (Bitdefender) stopped a freshly built x64 `caller-cs.exe`
  (the file disappeared, and a rebuilt one could not be started: "used by another process"), while a trivial x64 program built the same way ran. A
  build of the same source for x86 passed once, and then the x64 one never did. Therefore the C# source is compiled in memory and run inside
  `powershell.exe` (System32 for x64, SysWOW64 for x86), which writes no new executable. The source must stay C# 5 and the types public (a non-public type
  makes `Add-Type` print a warning on stdout, which would be part of the output).
- **ctypes needs `argtypes` for every function.** Without them a Python integer is passed as a 32-bit value; the caller declares all of them.
- A caller that crashes inside the library is a hard failure of the process, not a failed line: the driver reports it as `FAIL` with the exit code.

## What is not covered

- **The library calls the `ag4_io` callbacks of every caller** (since M2.4: the analysis and the later reads of the read path go through them, also with
  `__stdcall` on x86 from C and C#). The log and progress callbacks are set and cleared, but nothing calls them yet.
- **Delphi, VB6, VB.NET, XProfan and Java**: see [bindings](../../bindings/README.md).
- **Python on x86 is not run here** (this machine has no 32-bit Python): the `windows-x64-x86` job of the CI runs it with a 32-bit Python. The same job
  and the other jobs run C# through `dotnet` on Linux and macOS and everything on ARM64 and macOS. These runs are by GitHub's hosted runners and need a push or a start by hand: `check-all` does not repeat them.
- **The expectation per platform is part of the scenario.** `caps.flags_match_platform` expects `AG4_CAP_OFD_LOCKS` on Linux only (macOS takes `flock`,
  Windows has no OFD locks); the first macOS run showed that the C caller had assumed "every POSIX system".
- Threads and several callers at the same time: the thread contract is tested in C++ with ThreadSanitizer, not across the ABI.
- Everything that writes beyond the first slice of M3 (see below): the callers save MP3, FLAC, WAV, AIFF, Monkey's Audio, WavPack, raw AAC, TTA and Musepack files only, and they do not call `ag4_get_save_messages`.
