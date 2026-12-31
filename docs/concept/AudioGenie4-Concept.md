# AudioGenie4 - Concept for a portable, thread-safe audio tagging library

Working title: **AudioGenie4** (AG4). Status: concept, revision 2 (2026-10-08, after an independent design review).

This document describes a new library that identifies audio files, reads their technical data, creates, changes and
deletes tags, and calculates a hash over the audio data alone. It is written from the experience of AudioGenie3 (AG3):
its review of every class in 2026 found the defects listed in chapter 2, and most of them come from a few architectural
decisions that AG4 avoids from the start.

The decisions the design rests on:

| Topic | Decision |
|---|---|
| Language | C++20 core, stable C ABI on top (opaque handles, status codes), bindings above the C ABI |
| Platforms | Windows x86/x64/ARM64, Linux x64/ARM64, macOS Intel and Apple Silicon |
| Operating systems | Windows 10 version 1809, Linux glibc 2.28 / kernel 4.18, macOS 11 |
| Scope | all formats of AG3, a new API; AG3 compatibility at most as a separate layer later |
| License | LGPL-2.1-or-later, like AG3 |
| Saving | in place into the padding of the existing tags; the file is rebuilt only if the padding is not large enough |
| Crash safety of in-place writes | the audio bytes are guaranteed; the tag region of an in-place write can be inconsistent after a crash or power loss (chapter 6.4); `AlwaysRebuild` gives all-or-nothing |
| Other files | only the analyzed file is written (`ag4_save_changes`); saving or copying tags into another file is not provided |
| Hard links | a save that would have to rebuild a file with more than one hard link is refused; an option allows it deliberately |
| Audio digest | the exact audio range of each format (chapter 8), not compatible with AG3; the algorithm is selectable |
| Links in files | followed only with an explicit option (`LinkPolicy`), off by default |
| Configuration | all settings in one central configuration object |
| Calling convention | `__stdcall` on 32-bit Windows (exports and callbacks), the platform default elsewhere |
| Bindings | C/C++, C#, VB.NET, Delphi, VB6, XProfan, Python and Java, in `bindings/`; small ABI test callers in C, C# and Python in `tests/abi` |

## 1. Goals and non-goals

### Goals, in this order

1. **The audio data are never damaged.** No write changes a single byte of the audio data, and no failure (full disk, I/O error,
   crash of the application, power loss, a bug of the library) can destroy or change them.
   - A **rebuild** is all-or-nothing: after any failure the original file is unchanged, byte for byte.
   - An **in-place write** (the default when the new tags fit into the padding) changes only the tag region. A detected error is
     repaired by writing the original bytes back. A crash or power loss in the middle of the write can leave the tag region
     inconsistent, and some players may then refuse the file, but the audio bytes are intact and the structure around them is
     kept as far as possible (chapter 6.4). Applications that need all-or-nothing for the tags as well use `AlwaysRebuild`.
2. **Security.** Files are untrusted input. No input file can make the library read or write outside of its buffers, allocate
   unbounded memory, run unbounded work, follow links to other files or network resources (unless the application allows it),
   or crash the process.
3. **Thread safety.** Any number of threads may analyze and write different files at the same time without locks in the application.
   One handle may be read by several threads at once (readers-writer rule, chapter 4).
4. **Performance.** At least as fast as AG3 3.1.0 (0.053 ms and 2.4 read calls per file on the reference library, warm cache), and
   faster on many files through parallel batch analysis.
5. **Correctness against the specifications**, verified with independent reference implementations and real files.
6. **Determinism and portability:** the same file gives the same values on every platform and under every load.

### The caller decides (principle, decided 2026-12-24)

AG4 is a library for developers. It carries out what the application says; it does not judge it.

1. **The caller names** the tag, the content and what is removed. "Write this cover into an APE tag and save" is done as said, also where other tags or other programs would suggest something else.
2. **AG4 refuses only what is technically impossible:** the format cannot store the value, the tag or the structure around it cannot be read, or the audio data would be damaged (goal 1). "The standard does not provide it"
   or "another tag is the better place" is no reason to refuse.
3. **Hints never block.** What AG4 knows about consequences stands in the messages of the save and in the documentation; the application may ignore it.

The principle holds for the calls per tag, per item and for pictures. `ag4_set_field` leaves the choice of the tag to rules, and the rules are the application's too: which tags are read, written and removed is set per format group in the
configuration (decided 2026-12-27; chapter 5.3, `docs/formats/tag-rules.md`). The rules AG4 has by itself are only the defaults.

### Non-goals

- No decoding or encoding of audio. Durations come from the containers and frame headers (as in AG3), not from decoding.
- No user interface, no message loop, no progress through window messages.
- No writing of structures that cannot be written safely (MP4 with external data references, damaged
  structures): they are refused with a precise status, never "best effort".
- No network access of its own: the library never fetches URLs.

## 2. Lessons from AudioGenie3

The 2026 review of AG3 (classes CFile, CBlob, CTools, ID3v2, APE, FLAC pictures, MP4, Ogg, WAV, WMA, MPEG and the save flow) found
these classes of defects. Each one is a requirement for AG4.

| # | Defect class in AG3 | Example | Consequence for AG4 |
|---|---|---|---|
| L1 | **Global state of the analysis** (`CTools::FileSize`, `ID3v2Size`, `APEHeadSize`, factory lists, static counters) | a save into another file used the tag sizes of the analyzed file; detecting the format of a file overwrote the values of the analysis; MP4 duration in static members | no mutable global state, with one documented exception: the process-wide registry of files being written (chapter 4.3) |
| L2 | **"The file I write is the file I analyzed"** assumption | `...SaveChangesToFileW` wrote the whole header of the analyzed WAV (its format chunk) into another file; ID3v1 sync looked at the analyzed file | a handle writes only the file it analyzed (`ag4_save_changes`); there is no `SaveChangesToFile`, and before a save the library checks that the file is still the one it analyzed (chapter 4.4) |
| L3 | **Trusting sizes from the file** | WAV `data` chunk longer than the file was dropped and the save wrote a file without audio; APE footer size 10,000 bytes too large cut audio; 32-bit sum of a WMA picture size wrapped | every size is checked against its container and the file, in 64-bit checked arithmetic; a size that does not fit is a defined case (clamp for audio data, refuse for writing) |
| L4 | **Tags around the container lost on rebuild** | ID3v2 in front of MP4/WAV/WMA, ID3v1 behind MP4/WAV dropped when the file was written again | a write copies every byte range it does not own, in order; the plan must account for 100 % of the original file |
| L5 | **Offsets that move with the data** | MP4 with several `mdat` boxes: all chunk offsets moved by the delta of the first; fragmented MP4 destroyed | offsets are rewritten from a map "old range -> new position", never from one delta; structures whose offsets are not fully understood are not written |
| L6 | **In-place writes without checks** | in-place save ignored write errors, no flush to the disk, `_flushall` | in-place writing only through the same checked sink as a rebuild, with sync, read-back and repair (chapter 6.4) |
| L7 | **Re-entrancy through the message loop** | `doEvents` let a window handler analyze another file while a save ran; the save then overwrote that file | no message loop; progress and cancellation through callbacks that cannot re-enter a handle that is in use |
| L8 | **Unbounded resources from the file** | 40 compressed ID3v2 frames of 60 MB each took 2.4 GB; one crashed the 32-bit DLL | every allocation and every scan driven by file content has a limit from the configuration |
| L9 | **Following references in files** | a FLAC picture with MIME `-->` made the library read any local file or log on to a network share (NTLM) | a path from file content is never opened by default; following links is an explicit option (`LinkPolicy`), restricted even when it is on (chapter 7.2) |
| L10 | **A test that shares the bug of the code** | LAME CRC: code and test both used the wrong CRC-16 variant; no real file was ever valid | every checksum and bit layout is tested against a published reference value or an independent implementation, and against real files |
| L11 | **Quadratic or byte-wise scans** | Ogg backward search advanced 741 bytes per 66 KB block; 1 MB of zeros behind a WAV became 131,072 chunk objects | every scan has a proven linear bound and a work budget; invalid data ends a structure instead of being parsed byte by byte |
| L12 | **Hash over the wrong range** | WAV MD5 covered the whole file, every tag save changed it | the audio digest is a normative, versioned definition per format (chapter 8), independent of tags and container metadata |
| L13 | **Settings as global state** | `SetConfigValueW` changed the behaviour of every file at once (`ANSICODEPAGE`, padding sizes, `MPEGEXACTREAD`); ID3v1 read with the system code page | all settings live in one configuration object (chapter 5.2) that a handle copies when it is opened; the API is UTF-8 only |
| L14 | **Synthetic tests only** | real files found bugs that the synthetic tests missed (Xing frames without CRC, iTunes ID3v2.3 with v2.2 frame IDs) | each release runs against a corpus of real files with differential checks (chapter 11) |
| L15 | **Non-atomic replacement leaves files behind** | `ReplaceFileW` can fail half way (`ERROR_UNABLE_TO_MOVE_REPLACEMENT`); AG3 3.1.0 handles the states, but a crash in between leaves `name~` files | a recognisable temporary name, detection on open, and `ag4_recover` (chapter 6.5) |

What worked in AG3 and is kept:

- reading only the head and the tail of a file (2 to 4 read calls), with a cache of the start that grows once to the end of the
  ID3v2 tag, and absolute positional reads instead of seeks;
- writing a new file next to the original and replacing it with `ReplaceFileW`, keeping attributes, ACLs and streams;
- refusing a write when the structure is not understood, and reporting a precise error;
- the per-field fallback for the general fields (ID3v2 -> APE -> ID3v1 -> Lyrics3) and the sync of existing secondary tags;
- the frame scan of MPEG data in large blocks, accepting a frame only when the next one follows.

## 3. Architecture

```
+------------------------------------------------------------------------------------+
| Bindings: C/C++, C#, VB.NET, Delphi, VB6, XProfan, Python, Java                     |
+------------------------------------------------------------------------------------+
| C ABI (ag4.h): AG4_CALL, opaque handles, fixed-width types, UTF-8, error objects     |
+------------------------------------------------------------------------------------+
| Session layer: ag4::File (model, edit set, state), Config, batch executor,          |
|                process-wide write registry, recovery                                |
+-----------------------+-------------------------------------+----------------------+
| Format probes         | Container readers                   | Tag codecs           |
| (signatures,          | MP3, MP4, FLAC, Ogg, WAV, RF64,     | ID3v1/v2, APE,       |
|  confidence)          | RIFX, BW64, AIFF, ASF, APE,         | Lyrics3, Vorbis,     |
|                       | WavPack, TTA, MPC, AAC              | iTunes, ASF, RIFF    |
+-----------------------+-------------------------------------+----------------------+
| Write planner: builds a WritePlan (copy ranges, new blocks, patched and derived      |
| fields); plan verifier: coverage, audio containment, offsets, limits                |
+------------------------------------------------------------------------------------+
| Executor: one implementation for all formats (rebuild, in place, verify, replace)   |
+------------------------------------------------------------------------------------+
| I/O layer: ByteSource, ByteSink, ReplacementSink; file identity; locks; platform     |
| backends (Win32, POSIX, Darwin); fault and crash injection for tests                |
+------------------------------------------------------------------------------------+
```

Principles:

- **Parsers are pure functions** of a `ByteSource` and a `Limits` value. They produce an immutable `FileModel`. They do not write,
  keep no state between calls and know no other file.
- **Writing is planning plus execution.** A writer never streams "whatever comes next" into a file. It produces a complete
  `WritePlan`, the plan is verified (chapter 6.2), then executed by one generic, tested executor.
- **One executor for all formats.** AG3 had a copy routine per format (MP4 `mdat`, WAV `data`, Ogg pages, FLAC, WMA, APE); each had
  its own error handling and its own bugs. AG4 has one.

## 4. Thread safety, file identity and locking

### 4.1 Global state

There is no mutable global state - no static caches, no global last error, no global configuration, no singletons with data. Lookup
tables are `constexpr`. The one exception is the **write registry** (chapter 4.3), a process-wide table that is needed because the
locks of the operating systems do not exclude two handles of the same process; it is small, guarded by a mutex and documented.

### 4.2 The contract of a handle

- A handle (`ag4_file`) owns its `FileModel` (immutable after the analysis), its `EditSet` (the changes) and its state.
- **Readers-writer rule:** functions that read (`const ag4_file *`) may run on any number of threads at the same time. A function that
  changes the handle (`ag4_set_*`, `ag4_add_*`, `ag4_remove_*`, `ag4_discard_changes`, `ag4_save_changes`) needs exclusive use: no
  other call on the same handle may run at the same time. The library enforces this with an atomic state word per handle; a
  violation returns `Busy` instead of corrupting memory (also in release builds).
- **Lazy values** (pictures, long items, audio ranges that need a scan) are computed once and published with `std::call_once`-style
  atomic publication, so concurrent readers see either nothing yet or the complete value.
- **`ag4_close`** may only be called when no other call on the handle runs; otherwise it returns `Busy`. Bindings for garbage-collected
  languages (C#, Java, Python) close from their finalizers only handles that are not in use, and offer deterministic disposal.
- **Callbacks** (progress, cancellation, logging, custom I/O) run on the thread that called the library. A callback may call reading
  functions of the handle in use; a changing call or `ag4_close` on that handle returns `Busy` (lesson L7). While the thread that runs
  a changing call is inside a callback of the application, that same thread may call reading functions of the handle (the model is
  stable during a save); every other thread gets `Busy`. A closed handle gives `WrongState`. Nothing in the library waits for a handle:
  a conflicting call fails at once.

### 4.3 States, open files and the write registry

```cpp
enum class FileState : uint8_t {
    Analyzed = 1,    // the model is valid, no changes
    Modified,        // changes in the EditSet
    Saving,          // ag4_save_changes runs
    Invalid          // the file changed on disk or a save failed after the replacement; only reading of the old model and close
};
```

- **Transitions.** `Analyzed` -> `Modified` (first change) or `Invalid`; `Modified` -> `Analyzed` (changes discarded), `Saving` or
  `Invalid`; `Saving` -> `Analyzed` (saved), `Modified` (the save failed before the replacement: the original is unchanged and the
  edits are kept) or `Invalid` (it failed after the replacement). `Invalid` is terminal. `Invalid` is also entered, from every other
  state and also by a reading call, when a reopen finds that the file changed. Any other transition is `WrongState`. The state can be
  read at any time, also during a save.
- **The file is closed after the analysis.** A handle does not keep the file open: 23,000 analyzed files in a batch would exceed the
  descriptor limit of Linux (1024 by default), and an open handle would block other programs on Windows (renaming in Explorer, tagging
  in a player). Lazy values, the digest and the save **reopen** the file and check its identity first (chapter 4.4).
- **After a successful save** the handle analyzes the written file again and returns to `Analyzed` with the new model; the
  `ag4_save_report` tells the strategy that was used.
- **The write registry** holds the identities (chapter 4.4) of the files that are being saved in this process. A second save of the same
  file - through another handle, or through a hard link or another path - waits up to `LockTimeoutMs` and then returns
  `Locked`. The registry key is the file id (volume and 128-bit id), so another path or a hard link to the same file collides;
  `LockTimeoutMs` 0 means that a second save does not wait. Across processes the operating system lock below applies.
- **Operating system locks** during the save. The write lock is taken by opening the file for writing (`Vfs::open_readwrite`) and held
  until the handle is closed. A file system that cannot give a lock gives none (`holds_lock()` is false) and the identity check of
  chapter 4.4 is the protection then; all file systems tried so far (NTFS, FAT32, ext4, tmpfs, 9p) give one, also against a second
  process (`docs/filesystems.md`). A refused lock is `Locked` (POSIX) or `SharingViolation` (Windows):
  - **Windows:** the original is opened without `FILE_SHARE_WRITE` but with `FILE_SHARE_READ | FILE_SHARE_DELETE` (needed for the own
    replacement) and kept open until the replacement is done; another writer gets a sharing violation (`SharingViolation`).
  - **Linux:** open file description locks (`F_OFD_SETLK`, kernel 3.15 and later), which belong to the open file and are not released
    when another descriptor of the process closes the file (unlike `fcntl` record locks).
  - **macOS:** `flock`, which also belongs to the open file.
  - On POSIX the locks are **advisory**: other taggers and players ignore them. Cross-process protection applies to programs that use
    AG4 (or the same lock); against other programs only the identity check of chapter 4.4 helps.
- **After taking the lock** the library checks that the path still names the same file (identity), because a lock on a file that was
  replaced meanwhile protects nothing.
- The exact sequence of share modes, locks, `ReplaceFileW` and POSIX renames per operating system and file system is prototyped and
  crash-tested in M1 before the executor is built on it.

### 4.4 File identity and `FileChanged`

The identity of a file is recorded at the analysis and checked before every reopen:

| Part | Windows | POSIX |
|---|---|---|
| file ID | volume serial number + 128-bit file ID (`GetFileInformationByHandleEx(FileIdInfo)`) | `st_dev` + `st_ino` |
| size | `EndOfFile` | `st_size` |
| change time (not settable by applications) | `ChangeTime` (`FileBasicInfo`) | `st_ctim` |
| modification time | `LastWriteTime` | `st_mtim` |
| content sample | hash (XXH3, 64 bit; FNV-1a in the first version, replaced on 2026-10-17 because its serial byte loop took a quarter of the time of `ag4_open`) of the first and the last 16 KiB of the file, one after the other (the whole file if it is up to 32 KiB); the analysis computes it from the bytes it has read anyway | same |

A difference in any part gives `FileChanged`; the handle becomes `Invalid` and the application analyzes the file again. Known limits:
FAT has a time resolution of 2 seconds, and NFS attribute caching (`actimeo`) can hide a change for some seconds; the content sample
covers most of these cases, not all.

### 4.5 Batch analysis

`ag4_batch_analyze` analyzes a list of paths with `BatchThreads` worker threads that take the next path from one atomic index (for
independent files this balances like work stealing, with a fraction of the code; decided 2026-10-10); every result is an independent handle
(or a status), in the order of the paths. The calling thread analyzes nothing: it waits, calls the progress callback after every finished
file and stops the batch on cancellation, so no callback runs on a worker (4.2). Parallelism is the main speed gain over AG3, on SSDs and even more on network shares (latency hiding). Because files are
closed after the analysis, the batch size is not limited by descriptors.

## 5. Data model, enums and configuration

### 5.1 Enums

All enums are `enum class` with a fixed underlying type in C++ and `int32_t` constants in C. Values are stable; new values are only
appended; a binding maps unknown values to "unknown". Every enum that can be passed to the library has a value 0 with a defined
meaning ("unknown", "none" or "from the configuration").

```cpp
enum class Container : uint16_t {
    Unknown = 0, MpegAudio, Mp4, Flac, Ogg, Wav, Rf64, Rifx, Asf, MonkeysAudio, WavPack, Tta, Musepack, AacAdts, AacAdif,
    Aiff,   // AIFF and AIFF-C: raw codec ID = the AIFF-C compression type as a big-endian fourcc, 0 for AIFF; version 1 / 2
    Bw64    // ITU-R BS.2088, the successor of RF64
};

enum class Codec : uint16_t {
    Unknown = 0, Other,  // Other: see the raw codec ID (WAV format tag, MP4 sample entry fourcc, ASF codec ID)
    Mp1, Mp2, Mp3, Aac, Alac, Flac, Vorbis, Opus, Pcm, PcmFloat, ALaw, MuLaw, Adpcm, Ac3,
    Wma, WmaPro, WmaLossless, Ape, WavPack, Tta, Musepack,
    Eac3,    // Enhanced AC-3 (MP4 `ec-3`, ETSI TS 102 366 Annex E/F); Ac3 stays AC-3 (`ac-3`)
    Speex    // Speex in Ogg (M2.6g)
};

enum class TagType : uint16_t {
    None = 0, Id3v1, Id3v2_2, Id3v2_3, Id3v2_4, Ape1, Ape2, Lyrics3v1, Lyrics3v2,
    VorbisComment, Mp4Ilst, AsfContent, AsfExtended, AsfMetadataLibrary,
    RiffInfo, RiffBext, RiffCart, RiffDisp,
    Id3v2InContainer,     // an ID3v2 tag inside a container: the WAV/RIFF 'id3 ' chunk, AIFF-style 'ID3 ' chunks
    AiffText,             // AIFF: NAME, AUTH, "(c) ", ANNO and the comments of COMT, one tag instance
    FlacPictures,         // FLAC: the PICTURE metadata blocks, one item each (they belong to no tag in RFC 9639; the instance lets the picture API address them)
    Mp4Mdta,              // MP4/QuickTime: the `mdta` metadata (`keys` + `ilst`), items keyed by reverse-DNS names
    Mp4Udta,              // QuickTime user data: the text items of `udta` (the (c) atoms)
    Asset3gpp,            // 3GPP asset boxes of `udta` (`titl`, `dscp`, `cprt`, `perf`, ...)
    Mp4Chapters,          // MP4 chapters (Nero `chpl`, the chapter track): Chapter items, one instance per source
    AsfMetadata           // ASF: the Metadata Object (AsfContent, AsfExtended, AsfMetadataLibrary are the other three attribute objects)
};

enum class TagPosition : uint8_t { Unknown = 0, Start, End, Inside };

enum class Field : uint16_t {     // the general fields, mapped per tag type
    None = 0, Title, Artist, Album, AlbumArtist, Composer, Genre, Year, Date, Track, TrackTotal, Disc, DiscTotal,
    Comment, Lyrics, Copyright, Encoder, Bpm, Isrc, Compilation, Rating, ReplayGainTrack, ReplayGainAlbum
};

enum class PictureType : uint8_t {    // ID3v2/FLAC/ASF picture types 0..20
    Other = 0, FileIcon32, OtherFileIcon, FrontCover, BackCover, Leaflet, Media, LeadArtist, Artist, Conductor,
    Band, Composer, Lyricist, RecordingLocation, DuringRecording, DuringPerformance, ScreenCapture,
    BrightFish, Illustration, BandLogo, PublisherLogo
};

enum class ImageFormat : uint8_t { Unknown = 0, Jpeg, Png, Gif, Bmp, Tiff, WebP, Avif, Heif, Link /* MIME "-->" */ };

enum class ChannelMode : uint8_t { Unknown = 0, Mono, Stereo, JointStereo, DualChannel, Multichannel };   // as coded (MPEG)
// the speaker layout is a separate 32-bit mask (WAVE_FORMAT_EXTENSIBLE bits; Vorbis/Opus/FLAC channel orders mapped to it)

enum class DigestAlgorithm : uint8_t { FromConfig = 0, Md5, Sha256, XxHash3_128 };

enum class WriteStrategy : uint8_t {
    Auto = 1,          // default: in place when the new tags fit into the padding and it is provably safe, else rebuild
    AlwaysRebuild,     // never write into the original; all-or-nothing also for the tags
    InPlaceOnly        // fail with NeedsRebuild instead of rebuilding (fast mass jobs on large files)
};

enum class SecondaryTagPolicy : uint8_t {
    SyncExisting = 1,  // keep ID3v1/APE/Lyrics3 that exist in the file in sync (AG3 behaviour)
    Leave,             // only the primary tag is written
    Remove             // remove secondary tags on save
};

enum class TextFallback : uint8_t { Windows1252 = 1, Latin1, Utf8Strict };   // legacy tags without a declared encoding

enum class Id3v2Encoding : uint8_t { Latin1 = 1, Utf16, Utf16Be /* v2.4 */, Utf8 /* v2.4 */ };

enum class LinkPolicy : uint8_t { Off = 1, LocalFiles, Any };                 // chapter 7.2

enum class VerifyLevel : uint8_t { Full = 1, Structure };                     // chapter 6.3

enum class LogLevel : uint8_t { Off = 0, Error, Warning, Info, Debug };
```

**Status codes** (`int32_t`, grouped; 0 is success, a positive warning range is reserved for "succeeded with warnings"):

| Group | Codes |
|---|---|
| success | `Ok = 0`, `OkWithWarnings = 1` (details in the error object) |
| input | `NotFound`, `AccessDenied`, `SharingViolation`, `Locked`, `FileChanged`, `NotRegularFile`, `UnsupportedFormat`, `InvalidStructure`, `Truncated`, `Unsupported` (writing external data references), `Encrypted`, `LimitExceeded`, `WorkBudgetExceeded`, `LinkRefused`, `IoError` |
| writing | `DiskFull`, `QuotaExceeded`, `WriteFailed`, `DirectoryNotWritable`, `ReadOnlyFile`, `HardLinked`, `ReplaceFailed` (original unchanged), `ReplaceIncomplete` (recovery needed, chapter 6.5), `NeedsRebuild`, `VerificationFailed`, `ValueTooLarge`, `ValueNotRepresentable` |
| usage | `InvalidArgument`, `BufferTooSmall`, `WrongState`, `Busy`, `Cancelled`, `Timeout`, `OutOfMemory`, `NotAvailable` (a capability that this build or system lacks), `AlreadyExists` (the place is taken: a picture with this description or cover key is in the tag; step 5 of the tag-level writing, owner 2026-11-13) |
| internal | `Internal` (a bug; the original is unchanged) |

### 5.2 The `FileModel`

| Part | Content |
|---|---|
| `Identity` | `Container`, `Codec` and the raw codec ID, format version (e.g. MPEG 1 Layer III, MP4 major brand), confidence (0-100), `profile` (MP4 `mp4a`: the MPEG-4 audio object type, 2 AAC LC, 5 SBR, 29 PS, ...; 0 elsewhere; in the C struct the field that was `reserved`) |
| `AudioProperties` | sample rate, channels, `ChannelMode`, speaker mask, bits per sample, duration as **samples and rate** (exact, no float), bit rate (average, nominal, VBR flag), encoder delay and padding (LAME, iTunes `iTunSMPB`, Opus pre-skip) |
| `AudioRanges` | the byte ranges of the audio data (chapter 8); structural description at the analysis, the explicit list computed lazily where it needs a scan |
| `Tags` | a list of `TagInstance` (stable ID, `TagType`, `TagPosition`, byte range, items with stable IDs) |
| `Pictures` | all pictures of all tags (stable ID, tag, `PictureType`, `ImageFormat`, MIME type, description, size, width/height/depth) |
| `Layout` | the container as a tree of byte ranges (boxes, chunks, pages, objects) with the flags "understood / opaque / damaged" |
| `Diagnostics` | warnings with position and structure path (data behind the audio, sizes that were clamped, headers that do not match, followed links) |

Large values (pictures, lyrics, binary items) are not copied at the analysis: the model holds their byte range, and the value is read
on demand after the identity check (AG3 read every picture of every file at the analysis; the 60 largest tags of the reference library
cost six times the analysis time). Of a large picture or object only the head with its fields is read. A compressed value (ID3v2 frames
with zlib) is decompressed at the analysis within `MaxDecompressedPerTag`, so that its fields (MIME type, description) are known; the model
then keeps the range of the stored stream and the position of the value in the decompressed data, and the value itself is again read on
demand (decided 2026-10-09, M2.3). Items that the library does not decode (unknown frames, and frames such as SYLT, ETCO or OWNE that have no
decoder yet) are opaque items with their ranges: they are not read at the analysis and are written back byte for byte.

**Stable IDs instead of indexes:** tags, items and pictures have IDs that stay valid until the next successful save of the handle, when the caller lists them again; an item that was removed
returns `NotFound`. An ID is never used twice in the life of a handle (the counter goes on after a save), so a stale ID always gives `NotFound` and can never hit another tag; a failed save leaves the IDs as they are (decided 2026-11-04). Indexes would shift with every edit.

### 5.3 Central configuration

All settings are in one configuration object, `ag4_config` (replaces the global `SetConfigValueW` of AG3, L13):

- A configuration is created with safe defaults and changed with typed setters. Each object has its own mutex, so it may be shared by
  threads; `ag4_open` copies it, and later changes never affect a file that is already open.
- Every option has a fixed type, a documented default and a valid range; a value outside of the range is refused with
  `InvalidArgument`, never clamped silently. Invalid combinations (`Id3v2Encoding::Utf8` with `Id3v2Version` 3) are refused when the
  value is set.
- There is **one source of truth**: functions take no parameter that duplicates an option, except where a value of 0 explicitly means
  "from the configuration" (`ag4_audio_digest` with `DigestAlgorithm::FromConfig`, to compute several digests of one file).
- A configuration can be loaded from and saved to a key/value text (UTF-8, `key = value`); unknown keys are reported.

| Group | Option (type, default) |
|---|---|
| Work budgets and limits (chapter 7) | `MaxTagSize` (256 MB; 64 MB in 32-bit builds), `MaxPictureSize` (64 MB), `MaxPicturesPerFile` (256), `MaxTagsPerFile` (32), `MaxItemsPerTag` (65,536), `MaxDecompressedPerTag` (64 MB), `MaxNestingDepth` (64), `MaxChapterNodes` (10,000), `MaxMemoryPerHandle` (512 MB; 128 MB in 32-bit builds), `MaxScanWithoutStructure` (1 MB), `MaxScanBytesPerAnalysis` (16 MB), `MaxMp4SampleRanges` (10 million), `MaxOggPages` (10 million), `CancelAfterMs` (0 = never; a cancellation, not a budget) |
| Links (L9) | `Links` (`LinkPolicy::Off`), `MaxLinkedFileSize` (64 MB), `LinkBaseDirectory` (empty = the directory of the audio file) |
| Reading | `TextFallback` (`Windows1252`), `ExactFrameScan` (false; the scan runs automatically when needed, as in AG3 3.0.1) |
| Writing | `Write` (`Auto`), `SecondaryTags` (`SyncExisting`), `Id3v2Version` (3), `Id3v2Encoding` (`Utf16`), `PaddingId3v2`, `PaddingMp4`, `PaddingFlac`, `PaddingAsf` (4 KB each), `PaddingOpusTags` (0), `PaddingRiff` (4 KB), `MaxPadding` (16 MB), `Verify` (`VerifyLevel::Full`), `SyncToDisk` (true; see chapter 6.3 for what it controls), `KeepModificationTime` (false), `AllowBreakingHardLinks` (false), `LockTimeoutMs` (0), `AlignForBlockCloning` (false) |
| Rules of the general fields | `<Group>.Read`, `<Group>.Write`, `<Group>.Remove` for `Mp3`, `Aac`, `Ape`, `WavPack`, `Flac`, `Ogg`, `Wav`, `Aiff`, `Mp4`, `Asf`, `Tta`, `Musepack` (empty: the rules AG4 has by itself), also for one field (`Mp3.Write.Comment`); `Map.<kind of tag>.<field>`: which entry a field is; `docs/formats/tag-rules.md` |
| Performance | `ReadBlockSize` (16 KB), `CopyBlockSize` (1 MB), `UseBlockCloning` (false), `BatchThreads` (0 = number of cores) |
| Digest and logging | `DigestAlgorithm` (`Md5`), `LogLevel` (`Off`), log callback (`ag4_config_set_log_callback`) |

**Ranges and combinations.** Every integer option has a range, listed in `src/config/options.cpp`; a value outside it is refused with
`InvalidArgument`. Size limits are 1 KiB to 4 GiB - 1 (memory per handle and total scan up to 1 TiB), counts 1 to 16,777,216 (nesting depth 1 to
256, tags per file 1 to 1024), paddings and `MaxPadding` 0 to 1 GiB, `ReadBlockSize` 512 B to 16 MiB, `CopyBlockSize` 4 KiB to 256 MiB,
`BatchThreads` 0 to 1024, `Id3v2Version` 3 or 4, times 0 to 2^31 - 1 ms. Combinations that are refused when a value is set: `Id3v2Version` 3
with `Id3v2Encoding` `Utf16Be` or `Utf8`; a `Padding*` option above `MaxPadding`.

**Text format.** `Key = Value`, one per line; keys are case-sensitive; integers decimal (bytes, milliseconds); booleans `true`/`false` (or
`1`/`0`); enums by name; `#` and `;` start a comment line; no inline comments and no escapes; a string value must not start or end with blanks or
contain line breaks. A load is all or nothing and checks the combination once for the whole text; keys that are not mentioned stay unchanged; the
last of a repeated key wins; an unknown key gives `OkWithWarnings` with one warning per key. Option ids and enum values are part of the ABI
(`ag4.h`).

```c
ag4_status AG4_CALL ag4_config_create(ag4_config **out, ag4_error **err);
ag4_status AG4_CALL ag4_config_set_int(ag4_config *config, int32_t option, int64_t value, ag4_error **err);
ag4_status AG4_CALL ag4_config_set_string(ag4_config *config, int32_t option, const char *value_utf8, ag4_error **err);
ag4_status AG4_CALL ag4_config_get_int(const ag4_config *config, int32_t option, int64_t *value, ag4_error **err);
ag4_status AG4_CALL ag4_config_get_string(const ag4_config *config, int32_t option, char *buf, int32_t buf_size,
                                          int32_t *needed, ag4_error **err);
ag4_status AG4_CALL ag4_config_set_log_callback(ag4_config *config, ag4_log_fn fn, void *user, ag4_error **err);
ag4_status AG4_CALL ag4_config_load(ag4_config *config, const char *text_utf8, int32_t length, ag4_error **err);
ag4_status AG4_CALL ag4_config_save(const ag4_config *config, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
ag4_status AG4_CALL ag4_config_free(ag4_config *config);
ag4_status AG4_CALL ag4_get_config(const ag4_file *file, ag4_config **copy, ag4_error **err);
```

No option can weaken the core safety rules: the coverage and audio-containment checks of the write plan cannot be switched off, a
rebuild always syncs the new file before it replaces the original, and the original is never touched by a rebuild before the new file
is complete.

## 6. The write path: "the audio data are never damaged"

### 6.1 WritePlan

A save produces a `WritePlan`, an ordered list of steps that together describe the complete new file (rebuild) or the changed regions
(in place):

```cpp
enum class RangeKind : uint8_t { Audio = 1, ContainerMeta, Tag, Padding, Opaque, Trailing };

struct CopyRange    { uint64_t srcOffset, length; RangeKind kind; };            // bytes of the original, unchanged
struct EmitBlock    { std::span<const std::byte> bytes; RangeKind kind; };      // new bytes (tags, headers)
struct PatchField   { size_t step; uint64_t at; uint8_t width; Endian endian; uint64_t value; size_t from_step, to_step; uint64_t skip; std::string what; };   // as built (`src/write/plan.hpp`): `width` bytes at `at` inside the Emit step `step` hold `value`, the length of the steps [from_step, to_step) less their first `skip` bytes; `what` names it in messages
struct DerivedField { uint64_t newOffset; Checksum kind; uint64_t rangeBegin, rangeEnd; };   // computed from the output while writing
```

`DerivedField` covers checksums over the output: Ogg page CRCs (over the page header and the copied audio data), ID3v2 frame CRCs,
the LAME tag CRC (it covers the frame header), FLAC header CRC-8 where a header is rewritten. The executor computes them from the bytes
it writes; a plan cannot know them in advance.

### 6.2 Verification before writing

Before a byte is written, the plan verifier proves:

1. **Coverage:** every byte of the original is either copied, or replaced by a step of the same structure (a rewritten tag, padding),
   or removed by the request or by the configured policy (a tag the user deleted, a secondary tag removed by
   `SecondaryTagPolicy::Remove`). Opaque and trailing data are copied, never dropped (L4). A byte not accounted for aborts the save with
   `Internal`: a bug in a writer cannot silently lose data.
2. **Audio containment:** every `Audio` range of the original is contained, unchanged and in the same order, in a `CopyRange` of the
   plan (in MP4 the audio ranges are parts of a copied `mdat`; the check is containment, not equality). Writers cannot emit audio bytes.
3. **Offset consistency:** every absolute offset in the new container metadata is computed from the final layout through `PatchField`,
   from a mapping "old range -> new position" (L5): MP4 `stco`/`co64` of all tracks (also chapter and text tracks), `saio` (CENC),
   `iloc`; Ogg page sequence numbers; ASF file size and data packet count; RIFF/RF64 (`ds64`) sizes; FLAC block sizes; ID3v2 sizes. (Checked since the WAV slice: `check_patches` in `verify_plan.cpp` recomputes the value of every `PatchField` from the steps; MP4 since step 8a: `verify_mp4.cpp` reads the planned file and compares every position of `stco`, `co64`, `saio` and `iloc` with the byte it named before, since step 8c also those of `moof`, `mfra` and `sidx`; Ogg since step 9: `verify_ogg.cpp`; ASF since step 10: `verify_asf.cpp`.)
   Structures whose offsets are not modelled completely make the plan invalid (`Unsupported`): several `moov` boxes, unknown chunks with internal offsets. ASF indexes are relative to
   the Data object and stay valid when only the header changes. (Decided 2026-12-25 for MP4: a save in place, which moves no byte, is allowed for such files too.
   Since step 8c the positions of the fragments are modelled; a position in another file, `dref` without the self-contained flag, keeps its target.)
4. **Limits:** every size field is checked against its width (24-bit FLAC block, 28-bit synchsafe ID3v2, 32-bit RIFF without RF64)
   before the write (AG3 wrote wrong sizes or failed late).
5. **Preconditions:** for a rebuild, enough free space (and quota) for the new file, a writable directory (`DirectoryNotWritable`
   otherwise), no read-only attribute (`ReadOnlyFile`), and the hard link rule (chapter 6.6).

### 6.3 Rebuild

1. The temporary file is created in the same directory, exclusively (`CREATE_NEW` / `O_CREAT | O_EXCL | O_NOFOLLOW`), with restrictive
   permissions first (owner only), under a recognisable name: `.<name>.ag4-<random>.tmp` (chapter 6.5).
2. The executor writes the plan. Audio ranges are copied with `CopyBlockSize` blocks, two reads in flight; the digest of the audio
   ranges of the **original** is computed while they are read (or taken from the analysis if it was computed then).
3. **Block cloning** (`UseBlockCloning`, off by default): `FSCTL_DUPLICATE_EXTENTS_TO_FILE` (ReFS), `FICLONERANGE` (btrfs, XFS) need
   cluster-aligned source and destination offsets. This is true for an audio range only if the new offset has the same remainder
   modulo the cluster size as the old one; with `AlignForBlockCloning` the planner chooses the padding so that it does. macOS has no
   public range clone (`clonefile` clones whole files only), `copy_file_range` is a copy, not a clone, and some file system versions had
   data-corruption bugs with it (OpenZFS 2.2, 2023). A cloned range is always followed by a full verification.
4. **The new file is synced** (`FlushFileBuffers`, `fsync`, on macOS `F_FULLFSYNC`) - always, independent of `SyncToDisk`: renaming
   an unsynced file over the original can leave an empty or garbage file after a power loss (XFS, btrfs, NTFS).
5. **Verification** (`Verify`):
   - `Full` (default): the new file is parsed with the normal reader, its audio ranges are **read again from the new file** and hashed,
     and identity, audio properties, audio digest and every requested change must match. This reads the audio data a second time:
     about one extra pass over the file. Reading from the page cache shows the bytes the system will write, not the media; a check of
     the media itself is not possible without bypassing the cache (`FILE_FLAG_NO_BUFFERING` / `O_DIRECT`), which is not done.
   - `Structure`: the new file is parsed and compared, the audio is not read again (for mass operations on large files). The audio must
     begin where the plan moved it, and in MPEG audio files it must end inside the limit the reader gives for the new file, so that no audio
     falls into a tag. That the reader finds the same audio ranges in the new file is promised only by `Full`.
6. **Metadata** of the original is applied to the new file before the replacement, by `Vfs::copy_metadata` on every platform (the new
   file must be complete and closed: a handle that wrote to it would set the modification time again). Windows: the file attributes
   (hidden, system, archive, not content indexed), every alternate data stream (up to 64 MiB each), the creation time, the modification time
   if requested, and **last** the DACL with its protected flag and the owner (an ACL that gives the user only read access would stop
   everything that follows; writing a stream sets the write time, so the times come after the streams); `ReplaceFileW` then merges the
   same attributes again, which is harmless. POSIX: owner and group (`fchown`, only where the process may), extended attributes including
   POSIX ACLs and `security.selinux`, the permission bits last (an ACL also sets bits), then the modification time if requested; macOS:
   `fcopyfile` and the birth time (`setattrlist`), written and not yet compiled. With `KeepModificationTime` the modification time of the
   original is set on the new file; FAT32 and exFAT round times up to the even second, so the result is compared with what the original
   reads back, and 9p refuses to set times at all. Whatever cannot be kept (owner, an ACL entry, a stream, an extended attribute, a time) is
   a line of `Vfs::take_diagnostics()` and ends up in `Diagnostics`; it never fails the save.
7. **Replacement:**
   - **Windows, NTFS/ReFS local:** `ReplaceFileW`. If the original is open in another program that does not share `FILE_SHARE_DELETE`
     (many players do not), the save returns `SharingViolation` and the original is unchanged. There is no fallback: measured on NTFS
     with six states of a second handle (also a memory mapped view), `ReplaceFileW` and a rename with
     `FILE_RENAME_FLAG_POSIX_SEMANTICS | FILE_RENAME_FLAG_REPLACE_IF_EXISTS` succeed and fail in exactly the same states, both succeed only
     if the other program shares delete (`docs/filesystems.md`, finding 11). ReFS was not available.
   - **Windows, FAT32/exFAT and SMB shares:** POSIX semantics do not exist there; `ReplaceFileW` only. On SMB the replacement is not
     atomic on the server.
   - **POSIX:** `renameat` into the directory that was opened at the analysis (no path lookup in between), then `fsync` of the directory
     (controlled by `SyncToDisk`).  *State of M1.7:* `PosixVfs::replace` renames by path (`rename`), not into a directory handle, and it
     looks at both names first (`rename` creates a missing target, `ReplaceFileW` does not). The `renameat` form needs the directory handle
     of the executor and is part of M3; until then a swap of a directory component between analysis and replacement is not excluded by
     the `Vfs`, only by the identity check of chapter 4.4.
   - `chflags uchg` (macOS) or the immutable attribute (Linux) make the replacement fail: `ReadOnlyFile`.
8. **After the replacement** the temporary file name is gone and nothing is left; a failure before the replacement removes the
   temporary file (`FILE_DISPOSITION_POSIX_SEMANTICS` on NTFS so it is removed even if a virus scanner has it open). A failure in the
   middle of a non-atomic `ReplaceFileW` gives `ReplaceIncomplete` and is handled by the recovery (chapter 6.5). After a failed
   `ReplaceFileW` the library does not rely on the error code, whose documented meaning differs between Windows versions: it looks at
   which of the original, the replacement and the backup name exist. Replacement still there and the original there too (or never
   there and no backup name): nothing changed (`NotFound`, `SharingViolation`, `AccessDenied` or `ReplaceFailed` from the error);
   original missing and backup there: `ReplaceIncomplete`; replacement name gone: `ReplaceIncomplete`.

### 6.4 In place

In place is the default (`WriteStrategy::Auto`) when the new tags fit into the room of the old ones with their padding; a tag that grows
beyond its padding makes the save a rebuild, which adds new padding (`Padding*` options) so that the next saves are in place again.
In place is allowed only if all of these hold:

- the changed regions contain no `Audio` range and keep their exact lengths (padding absorbs the difference);
- no offset elsewhere in the file depends on the content of a changed region (no `PatchField` outside of it);
- the file identity is unchanged and the write registry and operating system lock are held.

The execution:

1. The original bytes of the changed regions are kept in memory.
2. The regions are written in an order that keeps the container parseable as long as possible: first the new payload into the space
   that was padding, then the payload over the old one, the size and length fields last (an ID3v2 tag header, an FLAC block header, an
   MP4 `ilst`/`free` pair, an Ogg comment page and its CRC).
3. `FlushFileBuffers`/`fsync` (controlled by `SyncToDisk`).
4. The regions are read back and parsed. On a mismatch or an I/O error the original bytes are written back and synced, and the save
   returns `WriteFailed` or `VerificationFailed`.

What this guarantees: the audio bytes are never written. What it does not guarantee: after a crash or power loss between step 2 and 3
the tag region can be partly old and partly new; a strict demuxer may then refuse the file (for example an Ogg comment page with a wrong
CRC loses the header packets, a torn FLAC block header breaks the chain to the audio). This is the decided trade-off for in-place speed;
`AlwaysRebuild` avoids it.

### 6.5 Recovery

- Temporary files have the recognisable name `.<name>.ag4-<random>.tmp`, and `ReplaceFileW` backups `.<name>.ag4-<random>.bak`.
  Music managers can be told to ignore `*.ag4-*` files.
- `ag4_open` reports such files next to the opened file in the `Diagnostics`; `ag4_recover(directory)` checks them: a temporary file
  next to an intact original is removed; a backup without its original (an interrupted `ReplaceFileW`) is renamed back to the original
  name after a parse check of both; nothing is deleted that is the only copy of a file.
- The implementation is `recover_directory(Vfs&, directory, IntactCheck)`. Per original name: with the original missing and exactly one
  intact backup the backup is renamed back; with the original present and intact all its temporary files and backups are removed; in every
  other case the files are **kept and reported** (several backups of a missing original, a backup that is not intact, an original that is
  not intact, a temporary file without any original). An error on one file becomes a "kept" line, the function does not throw for it, and
  running it twice gives the same result. `ag4_recover` returns `OkWithWarnings` with one warning per kept file. "Intact" is a function
  that is passed in, because the parsers come with M2 and M3; until then the default is "a regular file that is not empty".
- A name needs room for the suffix: `.` + name + `.ag4-` + 16 hex digits + `.tmp` adds 26 characters, so a file name above 229 bytes
  (Linux) or UTF-16 units (Windows) cannot be rebuilt; the save fails with `InvalidArgument` before anything is written. Shortening the
  name would make the recovery ambiguous.

### 6.6 Links

- **Hard links:** an in-place write changes all names of the file. A rebuild would give this name a new file while the other names keep
  the old content, so a rebuild of a file with a link count above 1 is refused with `HardLinked`, unless `AllowBreakingHardLinks` is
  set (decided).
- **Symbolic links:** the save works on the target: the path is resolved at the analysis, the directory of the target is opened, and the
  temporary file and `renameat` work in that directory; the link itself stays a link. The identity check (chapter 4.4) prevents a swap of
  the target between analysis and save (TOCTOU).
- **The rules are one function** (`precheck_rebuild`, `precheck_inplace`): it resolves the link, refuses a directory (`NotRegularFile`), a
  read-only file (`ReadOnlyFile`: the read-only attribute on Windows, no write permission or the immutable flag on POSIX) and, for a
  rebuild only, a file with more than one name (`HardLinked`) unless `AllowBreakingHardLinks` is set; a link that leads nowhere is
  `NotFound`. An unwritable directory shows when the temporary file is created (`DirectoryNotWritable`). It reports whether a link was
  followed, for the `Diagnostics`. Tested with real links on Linux; on Windows creating a symbolic link needs a right that the test
  machine did not give the process (`docs/filesystems.md`, finding 15).

### 6.7 Fault and crash injection

- **Faults:** the I/O layer has a test backend that fails the n-th call (short write, error, disk full, short read, failed rename, the
  partial failure codes of `ReplaceFileW`), for every n of a save. Every writer runs through all failure points; the original must be
  byte-identical afterwards (rebuild) or repaired (in place), and no temporary file may be left.
- **Crashes:** a second backend simulates a crash after call n by dropping every write that was not synced, for every n; afterwards a
  rebuild must leave either the original or the new file, intact, and an in-place write must leave the audio bytes intact. On Linux the
  same is checked on real file systems with `dm-log-writes`.
- **Faults on real file systems:** `sweep_faults_real` runs the same fault sweep on the native backend on a real directory (the directory is
  reset before every run). It runs no crashes: a real file system cannot be stopped between two calls from inside the process, so a missing
  `sync` before the replacement is found by the crash sweeps on `SimFs` and later by `dm-log-writes`, not by these sweeps. Two sweeps with
  deliberately broken writers (no cleanup, no restore) must fail, so that a check that cannot fail is noticed.
- **Interfaces and backends.** All writing goes through `Vfs` and `WritableFile` (create, open, replace with or without a backup name,
  rename, remove, directory sync, positional read and write, truncate, sync). The real backends are Win32 and POSIX; the test backends
  are `SimFs` (an in-memory file system with a durability model) and `InjectingVfs` (fails or crashes at the n-th call). `SimFs` assumes
  the worst case of POSIX: file data is durable only after a sync of the file, a directory entry only after a sync of the directory, and a
  rename that became durable before the data of the renamed file leaves a file with whatever data was durable. A crash applies a prefix
  of the unsynced operations, a single write that overtook the others, or a torn write. After a simulated crash every later call fails,
  so cleanup code cannot change the frozen state. The fault kinds are error, short write, short read, incomplete replace and crash.
  Every check function is validated against deliberately broken writers (no sync before the rename, no cleanup, no restore, a write
  beyond the tag region), so that a check that cannot fail is noticed.

## 7. Parsing hardening

### 7.1 General rules

- **Checked arithmetic** for every offset and size (`ag4::checked<uint64_t>` that fails instead of wrapping); positions are `uint64_t`
  everywhere (RF64, large MP4).
- **Limits and work budgets** from the configuration (chapter 5.3). Results do not depend on time: an analysis that exceeds a work
  budget (bytes scanned, structures parsed) returns `WorkBudgetExceeded` deterministically on every machine; `CancelAfterMs` is only a
  cancellation for applications that need one.
  Status mapping: an overflow of a size or offset that comes from a file is `InvalidStructure`; a value that does not fit a target
  type is `ValueTooLarge`; exceeding a size or count limit (`Max*Size`, counts, depth, memory) is `LimitExceeded`; exceeding a work
  budget (bytes scanned, bytes scanned without a structure, MP4 sample ranges, Ogg pages) is `WorkBudgetExceeded`. Division and
  remainder of the smallest signed value by -1 are refused like a zero divisor. Sizes in this chapter are binary (MiB).
- **Memory per handle:** `MaxMemoryPerHandle` bounds the memory an analysis keeps and holds meanwhile (changed 2026-10-23: it bounded only
  what the analysis keeps, and a tag of 200 MiB of text reached a peak of 2.8 times the limit before the refusal). It is counted like the
  work budgets, deterministically, from estimates and never by measuring the heap (`Budget::memory`, `core/budget.hpp`): an object a
  reader keeps counts twice its size (`memory_bytes`: a vector that grows by appending may reserve as much again); the count depends on the
  file and the build (the object sizes), not on the allocator. Exceeding it is `LimitExceeded`. How the peak is bounded: a buffer whose size
  comes from the file is held before it is allocated (`read_held`: a `MemoryHold` is charged first and given back when the buffer goes away;
  the raw bytes of a tag, a metadata block, a chunk, an ASF object or an MP4 box, the copies of ID3v2 unsynchronisation and of inflated
  frames), and a text decoded from such a buffer is charged with its exact UTF-8 size before the string is allocated (`decoded_text_size`:
  the size of the decoding without making it, so a Windows-1252 byte of 0xE9 counts 2, an undecodable byte as UTF-8 counts 3). The strings
  of the model are charged where they are made, so the count of a tag (`tag_memory`) holds only its structure. The charged decoders
  reserve the size they charged, so a text does not grow by steps (`docs/performance.md`, the peak memory of an analysis). Charged by every reader (M2.6c, after the fuzz finding of `docs/fuzzing.md` and its review), where the structure is made
  and, for what the readers share, in the shared code: every chunk of a RIFF/FORM walk (WAV, RIFX, RF64, BW64, AIFF, AIFF-C, the LISTs and
  the INFO codec included) and every FLAC metadata block before it is kept; every layout node; every tag with its items and pictures when it
  is added to the model; the diagnostics when the reader has finished (at most 1,000 entries, but their texts may hold keys from the file);
  besides, the WAV data ranges, the ds64 table and the audio ranges, and in MP4 every box of the walk, every track with its issues, handler
  name, edits, references and sample entries, what the fragments keep (the `mdat` ranges, `mvex`, `moof` with `traf` and runs, `sidx`,
  `mfra` and its `tfra` entries, the issues), and the sample ranges of the audio tracks with their sorted copies (in the analysis and in the
  exact ranges). The MPEG frame scan keeps nothing per frame. The RIFF/FORM chunk walk also charges each chunk header it reads (8 bytes) to
  the bytes scanned, as the MP4 box walk does.
- **Bounded reads:** a parser asks the `ByteSource` for ranges; the source never returns more than exists; spans carry their absolute
  position for diagnostics. No allocation proportional to a size field before the bytes exist.
- **No unbounded recursion:** depth counters for nested structures, and cycle and node-count limits for structures that reference each
  other (ID3v2 `CTOC`/`CHAP` can form a graph whose expansion grows exponentially with only a depth limit).
- **Damaged structures** are reported in `Diagnostics` and in the `Layout` flags; reading continues where it is safe (a cut recording
  still reports its duration from the bytes that exist), writing refuses or keeps the damaged part as an opaque range.
- **Only regular files** are opened: the path is opened without blocking (`O_NONBLOCK` on POSIX, then `fstat` and `S_ISREG`; on Windows
  `GetFileType` and the reparse attributes); FIFOs, devices, volumes and directories give `NotRegularFile`.
- **Fuzzing:** one libFuzzer/AFL++ target per container reader and per tag codec, and one for the chain parse -> edit -> plan -> verify
  on damaged inputs (writing damaged files is the main path to data loss); run in CI (short) and continuously (long), seeded with the
  real-file corpus; AddressSanitizer, UndefinedBehaviorSanitizer and MemorySanitizer builds. As built in M2.5 (`docs/fuzzing.md`): eight
  libFuzzer targets for the read path (one over the whole public API), clang with ASan and UBSan, 30 s per target in `check-all`, 60 s in
  CI (started by hand), long runs by hand with the real files as local seeds (never committed); every crash input is kept in `tests/data/fuzz`
  and replayed on every platform. MemorySanitizer (it needs an instrumented C++ library) and the chain with the writers come later.

### 7.2 Links in files (L9)

References in files - linked pictures (MIME `-->`), CUE references, URLs - are reported as values. URLs are never fetched.

| `LinkPolicy` | Behaviour |
|---|---|
| `Off` (default) | nothing is opened |
| `LocalFiles` | a linked picture is loaded if, **checked on the opened handle**, it is a regular local file inside of `LinkBaseDirectory` (default: the directory of the audio file), not larger than `MaxLinkedFileSize` |
| `Any` | also network paths. **Warning in the documentation:** opening a UNC path (`\\server\share`) makes Windows log on to that server with the credentials of the user (NTLM); only for applications that trust their files |

With `LocalFiles` the following are refused (`LinkRefused`), checked after opening (`GetFinalPathNameByHandleW`, `GetFileType`, reparse
point attributes, `O_NOFOLLOW` and `fstat` on POSIX), not on the string: UNC and network paths, mapped network drives (`GetDriveType`),
WebDAV, device and volume paths (`\\?\`, `\\.\`, `\??\`, `\\?\GLOBALROOT`), reserved device names (`nul`, `con`, `nul.txt`, ...),
alternate data streams (`a.jpg:stream`), junctions, mount points and symbolic links that leave the base directory, SUBST drives
that map outside of it. A followed link is reported in the `Diagnostics`.

### 7.3 Paths

- The API takes UTF-8 paths. On Windows the library converts them, makes them absolute (`GetFullPathNameW`) and adds `\\?\` (or
  `\\?\UNC\`) itself for long paths, as AG3 does: a DLL cannot opt in to long paths through `longPathAware`, which is a setting of the
  application. For Windows names that are not valid UTF-16 (unpaired surrogates), `ag4_open_w` takes a UTF-16 path.
- UTF-8 is decoded strictly (no overlong forms, no surrogates, nothing above U+10FFFF); invalid UTF-8, an empty path and an embedded NUL
  are `InvalidArgument`. The `\\?\` prefix is always added on Windows, so reserved names inside a path (`C:\x\con`) name ordinary
  files. A path that resolves to a device or a volume (`\\.\...`, `\\?\GLOBALROOT`, `\\?\X:`, `\\?\Volume{...}`, a bare `con`, `nul`,
  `com1`) is refused with `NotRegularFile`, as is a directory. Names with an extension (`nul.txt`) are devices on older Windows versions
  and ordinary files on newer ones; both are safe because the prefix never reaches a device.
- On POSIX a path is passed through as bytes; names that are not valid UTF-8 work.

## 8. The audio digest (normative)

The digest covers exactly the bytes that carry the coded audio, so that a tag operation, a change of padding, renumbered Ogg pages or a
moved MP4 `mdat` box do not change it (L12), while any change of the coded audio does. The definition is versioned: the result carries a
`DigestScheme` number, and a change of a definition increments it; the ranges do not depend on `ExactFrameScan` or on the work budgets.

| Container | Audio ranges (scheme 1) |
|---|---|
| MPEG audio | from the first frame that starts a run of at least three valid frames to the end of the last valid frame; the Xing/Info/VBRI/LAME frame is excluded (taggers rewrite it); data in front of the first and behind the last frame are excluded and reported. "Valid" and "last" are defined by the walk over the frames in `docs/formats/mpeg-audio.md` (M2.2), which `tools/check/mpeg_reference.py` implements once more |
| MP4 | the samples of the audio (`soun`) tracks whose data are in the file, located with `stsc`, `stco`/`co64` and `stsz` (the runs of `moof`/`traf`/`trun` for fragmented files), in the order of the samples, tracks in the order of their track ID; adjacent sample ranges are joined into one range; the explicit list is computed lazily and bounded by `MaxMp4SampleRanges`. The list is in sample order, not sorted by offset, so for MP4 the model checks that the ranges are disjoint and inside the file (`ranges_valid`), not that they ascend; overlapping samples or samples outside the file make the digest `InvalidStructure`. The analysis gives the `mdat` payloads as the structural ranges (not exact) |
| FLAC | from the first frame header to the end of the last frame (computed lazily: the subframes of the last frame walked bit by bit as RFC 9639 9.2 defines them, the footer CRC-16 confirming the end), in front of trailing tags |
| WAV, RIFX, RF64, BW64 | the payload of the `data` chunk, or of every `data` chunk of a `LIST/wavl` in order (`slnt` has no bytes); for RF64/BW64 the `data` size from `ds64` where the chunk says 0xFFFFFFFF; clamped where a chunk runs past its container or the file (L3) |
| AIFF, AIFF-C | the sound data of the `SSND` chunk from its `offset` on, up to the end of the chunk, clamped likewise |
| ASF/WMA | the content of the Data object after its 50-byte header: all data packets with their packet and payload headers and their padding (they are not changed by tag operations) |
| Ogg | the packets of the logical audio streams in packet order, **without page headers** (they contain sequence numbers and CRCs that change when the header grows) and **without the comment packet**; the identification and setup packets are included (they change the decoded audio); of a FLAC stream without every metadata packet behind the first one, pictures included, and without the count of them in the first one (2 bytes); packet boundaries are not hashed (intentional); chained streams one after the other |
| Monkey's Audio, WavPack, TTA, Musepack, AAC | everything between the tags at the start and the tags at the end (including descriptors and seek tables) |

- The algorithm is selectable (`DigestAlgorithm`): `Md5` (128 bit, widely used), `Sha256` for integrity checks, `XxHash3_128` for fast
  duplicate detection. The values are not compatible with AG3 (decided).
- The digest reads with `CopyBlockSize` blocks, one after the other, and hashes them on the calling thread, per file on one core; several
  files are hashed in parallel by the batch executor. Throughput target: MD5 >= 700 MB/s per core (AG3: 745 MB/s). Measured in M2.4
  (`docs/formats/mpeg-audio.md`, finding 7): reading the next block while the last is hashed on a second thread gained nothing, neither with
  a warm cache (the reads are about 7 % of the time, the rest is the hash) nor from a USB disk (67 MB/s, the disk is the limit), and it was
  not kept; the hash itself was made faster.
- **Reference per format** for the tests: a Python reference implementation of every definition in this table, and external
  cross-checks where a tool gives the same bytes: FFmpeg packet data for MPEG, FLAC, Ogg, WAV, AIFF, MP4 and the APE-style formats; for ASF
  the Python reference only (FFmpeg reassembles ASF media objects, its packets are not the stored bytes).

## 9. Tag semantics

- **Two views of the same data, one on top of the other (decided 2026-11-04).** The base function is **writing per tag and per item**: the *native items* of each `TagInstance` (ID3v2 frames, APE items, Vorbis comments, MP4 atoms, ASF attributes, RIFF chunks) and a general field in one named tag. A save then changes the tags the caller named and nothing else; no priority, no primary tag and no `SecondaryTagPolicy` take part, and a value that does not fit the named tag is refused, never cut or moved. The *general fields* (`Field`) across all tags, for applications that do not care about the tag type, are an optional layer on this base. Both views edit the same set of changes; when both change the same value in one set, the later call wins, and a native item
  that a general field maps to is changed, not duplicated. The layer stands on the base in every writable container since step 6 (2026-12-23), so the two can be mixed on one handle before a save. The rules: `docs/formats/tag-level-writing.md`.
- **Writing the general fields in Monkey's Audio and WavPack files (decided 2026-12-23):** the APE tag at the end is the primary tag; an ID3v2 tag stays as it is, and the save names
  it when it still holds a removed field.
- **The rating is passed on as it stands (decided 2026-12-27):** the byte of `POPM` in ID3v2, the text in APE, Vorbis comments and ASF; AG4 converts no scale, the program that writes it answers for it. MP4 (iTunes), ID3v1, INFO and the
  AIFF text have no place for it.
- **Reading the general fields:** per field, in a defined priority per container: ID3v2 -> APE -> ID3v1 -> Lyrics3 for MPEG-style
  files, as in AG3; ID3v2 -> RIFF INFO / AIFF text -> APE -> ID3v1 -> Lyrics3 for WAV and AIFF files (decided 2026-10-10); Vorbis comment -> ID3v2 -> APE ->
  ID3v1 -> Lyrics3 for FLAC files (decided 2026-10-10; ID3v2, APE, ID3v1 exist in FLAC files only as a deviation). APE -> ID3v2 -> ID3v1 -> Lyrics3
  for Monkey's Audio files (decided 2026-10-17: the project asks to use the APE tag for all metadata). The Vorbis field names follow
  the Xiph list and Picard's tag map (RFC 9639 8.6.1 refers to MusicBrainz for them); the vendor string is the item with the empty key.
  ASF (decided 2026-10-16): Content Description -> Extended Content Description -> Metadata -> Metadata Library (only attributes of the whole
  file), then ID3v2 -> APE -> ID3v1 -> Lyrics3. The mapping: Title `Title`; Artist `Author`; Album `WM/AlbumTitle`; AlbumArtist `WM/AlbumArtist`;
  Composer `WM/Composer`; Genre `WM/Genre`, else `WM/GenreID`; Date and Year `WM/Year`; Track `WM/TrackNumber`, else `WM/Track` plus 1 (it counts
  from 0); TrackTotal the part behind the slash of `WM/TrackNumber`; Disc and DiscTotal `WM/PartOfSet`; Comment `Description`; Lyrics
  `WM/Lyrics`; Copyright `Copyright`; Encoder `WM/EncodingSettings`, else `WM/ToolName`; Bpm `WM/BeatsPerMinute`; Isrc `WM/ISRC`; Rating
  `WM/SharedUserRating`; no Compilation, no ReplayGain.
  MP4 (decided 2026-10-11): iTunes `ilst` -> `mdta` metadata -> QuickTime user data -> 3GPP asset boxes -> `ID32` (the tags around the
  container come later). The mapping: Title `©nam` / `com.apple.quicktime.title` / udta `©nam` / `titl`; Artist `©ART` / `...artist` /
  `©ART`, `©prf` / `perf`; Album `©alb` / `...album` / `albm`; AlbumArtist `aART` / `...album.artist`; Composer `©wrt`, else `©com` /
  `...composer` / `©com`; Genre `©gen`, else `gnre` (ID3v1 index + 1) / `...genre` / `gnre` of 3GPP; Date and Year `©day` /
  `...creationdate`, `...year` / `©day` / `yrrc`; Track and TrackTotal `trkn`; Disc and DiscTotal `disk`; Comment `©cmt` / `...comment` /
  `©cmt`, `©inf` / `dscp`; Lyrics `©lyr`; Copyright `cprt` / `...copyright` / `©cpy` / `cprt` of 3GPP; Encoder `©too`, else `©enc` /
  `...software` / `©swr`; Bpm `tmpo`; Isrc `----:com.apple.iTunes:ISRC` / `©isr`; Compilation `cpil`; ReplayGain
  `----:com.apple.iTunes:replaygain_track_gain` and `..._album_gain`; no Rating (`rtng` is the content advisory). Several values are a
  list, as for Vorbis.
- **Writing the general fields (the layer):** into the primary tag of the container; if the file has no primary tag, it is **created** with the
  configured type and version. Existing secondary tags follow the `SecondaryTagPolicy`. What becomes of these rules once the layer stands on the base is decided before that step (2026-11-04).
- **Creating and deleting tags explicitly:** `ag4_add_tag(tag_type)` creates a tag of a type that the container supports by its standard (as built; the principle of chapter 1 widens this to what is technically possible), at the place the format says
  (`Unsupported` otherwise, e.g. an APE tag in MP4, or an ID3v2 tag in FLAC), and refuses a second tag of a type the file holds (all ID3v2 versions count as one type); `ag4_remove_tag(tag_id)` removes one tag instance (a file can have two of a type,
  e.g. APE at the start and at the end), also a damaged one, except where the format needs the tag. A tag that would hold no item is not written, with an info; ID3v1 has fixed slots and can stay blank (decided 2026-11-04).
- **Empty values are values.** `ag4_set_field(field, "")` stores an empty value where the tag type allows it; `ag4_remove_field`
  removes the field.
- **Only the analyzed file is written** (decided). An application that wants to transfer fields opens the other file with its own
  handle, reads the values from the first handle and sets them on the second one.
- **Text:** the API is UTF-8. Each tag codec decodes its declared encodings; legacy tags without one (ID3v1, Lyrics3, old Vorbis
  comments in ANSI) use `TextFallback`. A value that cannot be represented in the encoding of the target tag gives
  `ValueNotRepresentable`; it is never replaced with `?`.
- **Unchanged items are written back byte-identically** (raw bytes kept), so a save of one field never normalizes other items of the
  same tag (AG3 did this for Vorbis comments only).
- **Pictures:** listed, read, added, replaced and removed through their own functions, with type, description, MIME type,
  `ImageFormat`, width, height and depth (detected from the bytes); pictures are never re-encoded. FLAC `PICTURE` blocks, ID3v2
  `APIC`/`PIC`, MP4 `covr`, ASF `WM/Picture` and Vorbis `METADATA_BLOCK_PICTURE` are all pictures in this sense.

## 10. C API

### 10.1 ABI rules (fixed in M1)

- **Calling convention:** every export and every callback type is declared with `AG4_CALL`, which is `__stdcall` on 32-bit Windows
  (needed by VB6 and XProfan, like AG3) and empty elsewhere (x64, ARM64, Linux, macOS have one convention).
- **Types:** only fixed-width integers (`int32_t`, `int64_t`, `uint8_t` buffers), no `size_t` (its width differs between 32 and 64 bit),
  no `bool`, no `long`. Buffer sizes are `int32_t` (values over 2 GB are read in parts); file positions and sizes are `int64_t`.
  VB6 has no 64-bit integer: its binding uses the `Currency` type (scaled by 10,000) for these values, documented in the binding.
- **Structures:** public structures contain only 32- and 64-bit fields, ordered so that no padding arises, start with
  `int32_t struct_size` (set by the caller, for forward compatibility), and have `static_assert` checks of size and offsets in the
  library and layout tests from each binding. Where a structure would be awkward for VB6 (strings, variable parts), accessor functions
  are used instead.
- **Strings:** UTF-8, NUL-terminated; output strings and buffers belong to the caller (call once with a size query, then with a buffer).
- **Errors:** every function returns `ag4_status`; an optional `ag4_error **err` parameter receives an error object (status, message,
  file position, structure path, warnings) that the caller frees with `ag4_error_free`. There is no "last error" on a handle or in a
  thread, and a failed `ag4_open` reports its details the same way.
- **No exceptions** cross the ABI; `std::bad_alloc` becomes `OutOfMemory`.
- **Versioning:** `ag4_version` (library version), `ag4_abi_version` (incremented on an incompatible change, which happens only with a new
  major version and a new library name), `ag4_capabilities` (formats, block cloning, OFD locks available).
- **Runtime:** the Windows builds link the C++ runtime statically (`/MT`); only the UCRT, which is part of Windows 10, is used.
- **These rules are exercised** by callers in C, C# and Python that walk through the whole C ABI and print one line per result, which must equal
  `tests/abi/expected.txt` (values from the header and this concept, not from the library); the C caller also checks the stack pointer around a
  call on x86 (`tests/abi/README.md`).

### 10.2 Functions (excerpt)

```c
typedef struct ag4_file ag4_file;
typedef struct ag4_config ag4_config;
typedef struct ag4_error ag4_error;
typedef int32_t ag4_status;

typedef int32_t (AG4_CALL *ag4_progress_fn)(void *user, int64_t done, int64_t total);   /* nonzero = cancel */

typedef struct {
    int32_t struct_size;
    int32_t reserved;
    const ag4_config *config;             /* the central configuration, copied; NULL = defaults */
    const ag4_io *io;                     /* custom I/O, chapter 10.3; NULL = file system */
    ag4_progress_fn progress;
    void *user;
} ag4_call_options;                       /* passed to every long operation: open, digest, save, batch */

/* identification and analysis */
ag4_status AG4_CALL ag4_probe(const char *path_utf8, const ag4_call_options *o, ag4_identity *out, ag4_error **err);
ag4_status AG4_CALL ag4_open(const char *path_utf8, const ag4_call_options *o, ag4_file **out, ag4_error **err);
ag4_status AG4_CALL ag4_open_w(const uint16_t *path_utf16, const ag4_call_options *o, ag4_file **out, ag4_error **err);
ag4_status AG4_CALL ag4_close(ag4_file *file);
ag4_status AG4_CALL ag4_get_state(const ag4_file *file, int32_t *state);
ag4_status AG4_CALL ag4_get_identity(const ag4_file *file, ag4_identity *out, ag4_error **err);
ag4_status AG4_CALL ag4_get_audio_properties(const ag4_file *file, ag4_audio_properties *out, ag4_error **err);
ag4_status AG4_CALL ag4_get_diagnostics(const ag4_file *file, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
ag4_status AG4_CALL ag4_get_audio_ranges(const ag4_file *file, const ag4_call_options *o, int64_t *pairs, int32_t max_pairs,
                                         int32_t *count, ag4_error **err);

/* general fields */
ag4_status AG4_CALL ag4_get_field(const ag4_file *file, int32_t field, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
ag4_status AG4_CALL ag4_set_field(ag4_file *file, int32_t field, const char *value_utf8, ag4_error **err);
ag4_status AG4_CALL ag4_remove_field(ag4_file *file, int32_t field, ag4_error **err);

/* tags and native items (stable IDs) */
ag4_status AG4_CALL ag4_list_tags(const ag4_file *file, int64_t *tag_ids, int32_t max, int32_t *count, ag4_error **err);
ag4_status AG4_CALL ag4_get_tag_info(const ag4_file *file, int64_t tag_id, ag4_tag_info *out, ag4_error **err);
ag4_status AG4_CALL ag4_add_tag(ag4_file *file, int32_t tag_type, int64_t *tag_id, ag4_error **err);
ag4_status AG4_CALL ag4_remove_tag(ag4_file *file, int64_t tag_id, ag4_error **err);
ag4_status AG4_CALL ag4_list_items(const ag4_file *file, int64_t tag_id, int64_t *item_ids, int32_t max, int32_t *count, ag4_error **err);
ag4_status AG4_CALL ag4_get_item_key(const ag4_file *file, int64_t item_id, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
ag4_status AG4_CALL ag4_read_item_value(const ag4_file *file, int64_t item_id, const ag4_call_options *o,
                                        uint8_t *buf, int32_t buf_size, int32_t *needed, int32_t *value_type, ag4_error **err);
/* set or create by the uniqueness rule of the tag type (decided 2026-11-04) */
ag4_status AG4_CALL ag4_set_item_text(ag4_file *file, int64_t tag_id, const char *key_utf8, const char *description_utf8, const char *language,
                                      const char *value_utf8, int64_t *item_id, ag4_error **err);
ag4_status AG4_CALL ag4_set_item_bytes(ag4_file *file, int64_t tag_id, const char *key_utf8, const char *description_utf8,
                                       const uint8_t *value, int32_t size, int64_t *item_id, ag4_error **err);
/* exactly this item */
ag4_status AG4_CALL ag4_append_item_text(ag4_file *file, int64_t item_id, const char *value_utf8, ag4_error **err);
ag4_status AG4_CALL ag4_replace_item_text(ag4_file *file, int64_t item_id, const char *value_utf8, ag4_error **err);
ag4_status AG4_CALL ag4_remove_item(ag4_file *file, int64_t item_id, ag4_error **err);

/* a general field in one tag: the map of that tag type, no priority (decided 2026-11-04) */
ag4_status AG4_CALL ag4_get_tag_field(const ag4_file *file, int64_t tag_id, int32_t field, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
ag4_status AG4_CALL ag4_get_tag_field_count(const ag4_file *file, int64_t tag_id, int32_t field, int32_t *count, ag4_error **err);
ag4_status AG4_CALL ag4_get_tag_field_value(const ag4_file *file, int64_t tag_id, int32_t field, int32_t index, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
ag4_status AG4_CALL ag4_set_tag_field(ag4_file *file, int64_t tag_id, int32_t field, const char *value_utf8, ag4_error **err);
ag4_status AG4_CALL ag4_remove_tag_field(ag4_file *file, int64_t tag_id, int32_t field, ag4_error **err);

/* pictures */
ag4_status AG4_CALL ag4_list_pictures(const ag4_file *file, int64_t *picture_ids, int32_t max, int32_t *count, ag4_error **err);
ag4_status AG4_CALL ag4_get_picture_info(const ag4_file *file, int64_t picture_id, ag4_picture_info *out, ag4_error **err);
ag4_status AG4_CALL ag4_read_picture(const ag4_file *file, int64_t picture_id, const ag4_call_options *o,
                                     uint8_t *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
ag4_status AG4_CALL ag4_add_picture(ag4_file *file, int64_t tag_id, int32_t picture_type,
                                    const char *description_utf8, const uint8_t *data, int32_t size,
                                    int64_t *picture_id, ag4_error **err);
ag4_status AG4_CALL ag4_remove_picture(ag4_file *file, int64_t picture_id, ag4_error **err);

/* changes */
ag4_status AG4_CALL ag4_has_changes(const ag4_file *file, int32_t *changed);
ag4_status AG4_CALL ag4_discard_changes(ag4_file *file, ag4_error **err);
ag4_status AG4_CALL ag4_save_changes(ag4_file *file, const ag4_call_options *o, ag4_save_report *report, ag4_error **err);
ag4_status AG4_CALL ag4_recover(const char *directory_utf8, const ag4_call_options *o, ag4_error **err);  /* OkWithWarnings: files were kept */

/* digest and batch */
ag4_status AG4_CALL ag4_audio_digest(const ag4_file *file, int32_t algorithm /* 0 = configuration */, const ag4_call_options *o,
                                     uint8_t *out, int32_t out_size, int32_t *scheme, ag4_error **err);
ag4_status AG4_CALL ag4_batch_analyze(const char *const *paths_utf8, int32_t count, const ag4_call_options *o,
                                      ag4_file **files, ag4_status *statuses, ag4_error **err);

/* errors and version */
ag4_status AG4_CALL ag4_error_get(const ag4_error *e, ag4_error_info *out);
ag4_status AG4_CALL ag4_error_message(const ag4_error *e, char *buf, int32_t buf_size, int32_t *needed);
void       AG4_CALL ag4_error_free(ag4_error *e);
int32_t    AG4_CALL ag4_version(void);
int32_t    AG4_CALL ag4_abi_version(void);
ag4_status AG4_CALL ag4_capabilities(ag4_capabilities_info *out);
```

- `ag4_save_changes` saves the changes into the analyzed file, the only file a handle can write. There is no `SaveChangesToFile` and no
  other function that writes into another path (decided). Afterwards the handle holds the model of the written file.
- **M3, first slice (implemented, MPEG audio files only).** `ag4_save_report` is `{struct_size, strategy, bytes_written, warning_count, info_count}` with
  the strategies `AG4_SAVE_NONE = 0` (nothing written: no changes, or they change no byte), `AG4_SAVE_IN_PLACE = 1` and `AG4_SAVE_REBUILD = 2`; the report
  may be `NULL`. A save that worked and left warnings returns `OkWithWarnings` with the warnings in the error object (as `ag4_recover` does);
  `ag4_get_save_messages(file, buf, size, &needed, &err)` gives the warnings and infos of the last save as text, one line `warning<TAB>text` or
  `info<TAB>text`. `ag4_set_field` and `ag4_remove_field` refuse a file type without a writer and a handle with custom I/O at once (`Unsupported`, the
  handle stays `Analyzed`), a value above `MaxTagSize` with `LimitExceeded`, and an invalid handle with `WrongState`; `ag4_save_changes` of a handle
  without changes is `Ok` with `AG4_SAVE_NONE` for every file type. The state after a failed save: `Modified` (nothing was replaced, the changes are
  kept) - also for `Cancelled`, `Locked`, `HardLinked`, `ReadOnlyFile` and a failure of a rebuild; `Invalid` when the file is not the one that was analyzed
  (`FileChanged`) and when an in-place write failed (`WriteFailed`, `VerificationFailed`: the bytes were touched and written back, the identity no
  longer matches). The progress callback of a save runs inside the exclusive scope of the handle: the same thread may read the handle from it
  (chapter 4.2), every other call, from any thread, finds it busy.
- `ag4_batch_analyze` fills the caller's arrays `files` and `statuses` (one entry per path); each handle is closed by the caller.
- `ag4_probe` identifies a file from its signatures without parsing the tags (chapter 10.4).
- `ag4_call_options` is passed to every long operation. The configuration in it is copied when the call starts. A progress callback that
  returns non-zero cancels the call, and so does `CancelAfterMs` (a deadline from the start of the call, steady clock); both give
  `Cancelled` at the next progress point of the operation, never asynchronously, and a cancelled call stays cancelled.
- `ag4_open` and the other functions that create or use the model are introduced with the first reader (M2); `ag4_close`,
  `ag4_get_state` and `ag4_get_config` exist from M1.6 on.

### 10.3 Custom I/O

`ag4_io` lets applications analyze memory buffers and their own streams. Its rules:

- The structure (version 1, read only) has the fields `struct_size`, `reserved`, `user`, `size(user, &out_size) -> status`,
  `read_at(user, offset, buf, length) -> bytes read or a negative status` and `extension_hint`. `size` returns through a pointer and
  `read_at` has a plain 32-bit result so that VB6 and Delphi callbacks can implement them. The replacement callbacks below are
  appended to the structure later and recognized by `struct_size`.
- The read callbacks (`size`, `read_at`) must be callable from several threads at once (the readers-writer rule of chapter 4.2), or the
  application uses the handle from one thread only. Their results are checked: a result larger than the request, a negative size or an
  unknown negative status is an `IoError` of the application's stream, never an overrun of the library's buffer.
- **Writing needs a replacement model:** a handle with custom I/O can be saved only if the application provides `begin_replacement`
  (returns a new sink for the complete new file), `commit` (the application replaces its stream atomically) and `abort`. The library
  never writes into the source stream; in-place writes are not possible with custom I/O. Without these callbacks the handle is
  read-only (`ag4_save_changes` returns `Unsupported`).

### 10.4 Identification

- Signatures with a confidence: unique magic numbers (`fLaC`, `OggS` + codec header, `ftyp`, `RIFF....WAVE`, `RIFX....WAVE`,
  `RF64....WAVE`, `BW64....WAVE`, `FORM....AIFF`/`FORM....AIFC`, ASF GUID, `MAC `, `wvpk`, `TTA1`, `MPCK`/`MP+`) give 100; MPEG and ADTS frame syncs need a chain of at least three frames with the same version, layer
  and sample rate, and get a lower confidence when the extension does not fit.
- The file extension is a **hint** only (`.mp3`, `.aac`): it raises the confidence of a frame-sync result, as AG3's extension check did,
  but a unique signature always wins. Custom I/O can pass an extension hint. With `.ape` or `.apl`, and nothing else recognised, the probe
  searches `MaxScanWithoutStructure` bytes for `MAC ` behind junk (confidence 90).
- `ag4_probe` reads at most the head (and behind a leading ID3v2/APE tag) and returns the `Identity`; it never reads tags or the end.

## 11. Testing and verification

| Level | What | Lesson |
|---|---|---|
| Unit | bit layouts, checksums (CRC-16/ARC, CRC-32 of Ogg, CRC-8/CRC-16 of FLAC, Adler-32), size encodings against **published reference values** and an independent implementation (Python, zlib) | L10 |
| Specification | synthetic files per container and tag type, built by test builders written from the specification, not from the library code | |
| Digest | the Python reference of chapter 8 and the external cross-checks per format | L12 |
| Property | random edit sequences on synthetic and real files: audio digest unchanged, file parses, every requested change visible, no unaccounted byte | L4 |
| Faults and crashes | every write fails at every I/O call once, and crashes after every call with unsynced data dropped (chapter 6.7), through the `Vfs` interface on the simulated file system (M1.5) and on the real backends (M1.7); `dm-log-writes` on Linux | L6, L15 |
| Concurrency | ThreadSanitizer: many threads analyzing, readers on one handle, saves of different files, two handles and two processes saving the same file, a file open in another process with every Windows share mode | L1, L7 |
| File systems | NTFS, ReFS, FAT32, exFAT, SMB (Windows server and Samba), NFS v3/v4, APFS, HFS+, ext4, XFS, btrfs: replacement, locking, metadata, recovery. Results and what was not yet available: `docs/filesystems.md` (M1.7a covered NTFS, FAT32, exFAT, ext4, tmpfs and 9p on the development machine; the CI workflows of M1.8 added ReFS, XFS, btrfs, the Linux drivers for FAT32 and exFAT, and APFS, HFS+, exFAT and FAT32 of macOS; SMB and NFS are not covered yet) | |
| Links and metadata | hard links, symbolic links, read-only files and directories, ACLs, extended attributes, alternate data streams, macOS resource forks, immutable flags | |
| ABI | layout and calling tests from C, C# and Python on x86, x64 and ARM64, Linux and macOS (M1.8, `tests/abi`) | |
| Fuzzing | per reader, per codec, and parse -> edit -> plan -> verify on damaged inputs, sanitizers on | L3, L8, L11 |
| Real files | the reference corpus (23,000+ files); every release: analysis compared with the previous release, with FFmpeg (durations, packet data) and with TagLib/mutagen; roundtrips on copies with packet comparison. Missing in the corpus today and to be added: Musepack, TTA, RF64, RIFX, Opus with chained streams | L14 |
| Minimum systems | Windows 10 1809, a glibc 2.28 distribution and macOS 11 in CI (macOS 11 on self-hosted hardware or a VM, as hosted runners no longer offer it) | |
| Performance | the AG3 benchmark harness (time per file, read calls per file, CPU time) on the corpus, cold and warm cache, as a CI gate with a tolerance | |

Every bug fix comes with a test that fails on the code before the fix (the AG3 practice of checking new tests against the old DLL).

## 12. Performance design

- **Read pattern of the analysis:** one read of the head, grown once to the end of a leading ID3v2/APE tag, one read of the tail for
  ID3v1/APE/Lyrics3 and the last MPEG frames (blocks of 32 KiB, the last one aligned to the end of the file; chosen by measurement,
  `docs/formats/mpeg-audio.md`); a frame behind a large picture costs one read more; one more for containers with an index at the end (MP4
  with `moov` behind `mdat`). Target: 2.5 read calls per file on average or less (AG3 3.1.0: 2.4; the MPEG reader of M2.2: 2.19, with the tags
  of M2.3: 2.42 over 22,666 files). Explicit audio range lists that need a scan (Ogg pages,
  MP4 sample tables of very long files) are computed lazily, not at the analysis.
- **Positional I/O only** (Windows: `ReadFile` with an `OVERLAPPED` offset on a synchronous handle, which needs no event per call;
  POSIX: `pread`/`pwrite`): no seeks, no shared file position, so concurrent readers of one handle do not serialize on the file position.
- **No copies of large data:** spans into the read buffers during the analysis, lazy values for pictures and long items, an arena
  allocator per analysis.
- **Text conversion at the analysis:** the text values of the tags are decoded to UTF-8 when the tag is read; the raw bytes stay in the
  file and every item keeps its range, so an unchanged item is still written back byte for byte. (The first concept converted on demand;
  decided 2026-10-09 after the measurement of M2.3: with the tags parsed the analysis is about 3 % faster than AG3 over the library, about
  5 % slower for tags of 8 to 64 KB, `docs/formats/id3v2.md`.)
- **Linear scans with skips:** frame and page searches jump by the length of a recognized structure; data without a structure ends the
  parse after `MaxScanWithoutStructure` (L11).
- **Batch executor:** worker threads on an atomic index (4.5); the order of the results follows the input. Measured in M2.5
  (`docs/performance.md`): warm, 8 threads give 5.25 times one thread and 16 (the second hardware thread of each core) 7 times; eight
  processes with one thread each take the same time as 8 threads, so the limit is the system, not the library. Cold on a single USB disk the
  number of threads makes no difference (about 23 files per second, the head movements); on a network share (SMB to a NAS with a
  spinning disk) more threads overlap the round trips: 25 files per second with one, 35 with 8, 40 with 64.
- **Large copies** for rebuilds: `CopyBlockSize` blocks, two reads in flight with plain positional reads (no `io_uring`: it is disabled in
  many containers and adds attack surface for little gain here), to be measured in M3 as the digest was (chapter 8); block cloning only as
  described in chapter 6.3. The digest reads its blocks one after the other (chapter 8).
- **Cost of safety:** a rebuild with `VerifyLevel::Full` reads the audio data twice (copy and verification); for a 500 MB file on an
  NVMe that is about 0.3 s more. In-place saves read back only the tag region.
- **Targets** on the reference machine (AMD Ryzen 7 7700, NVMe, warm cache): analysis 0.053 ms per file or less single-threaded, at least
  six times that throughput with all hardware threads (16 on the reference machine; 8 threads give 5.25 times, as much as 8 processes, so
  the limit is the system, `docs/performance.md`; changed 2026-10-10 from "with 8 threads"); digest MD5 >= 700 MB/s per core; rebuild
  throughput limited by the disk.

## 13. Build, packaging and platforms

- **CMake** with presets per platform and architecture; C++20 (MSVC 19.4x, clang 17+, gcc 13+); no dependencies besides the standard
  library and vendored, audited code: inflate (as AG3's `puff.c`), MD5, SHA-256, XXH3.
- **Minimum operating systems:**

  | Platform | Minimum | Consequences |
  |---|---|---|
  | Windows x86/x64/ARM64 | Windows 10 version 1809 (LTSC 2019, supported until January 2029) | POSIX rename and delete semantics on NTFS (`FILE_RENAME_FLAG_POSIX_SEMANTICS`, `FILE_DISPOSITION_POSIX_SEMANTICS`; not on FAT32, exFAT and SMB); the UCRT is part of the system; current MSVC toolsets; block cloning (ReFS) only when detected at run time; long paths through `\\?\` added by the library |
  | Linux x64/ARM64 | glibc 2.28, kernel 4.18 (RHEL 8, Debian 10, Ubuntu 20.04 and later) | OFD locks (kernel 3.15), `statx` (4.11); `FICLONERANGE` only when detected at run time; built on an old glibc in a container for broad compatibility |
  | macOS | macOS 11 | the first version for Apple Silicon; `F_FULLFSYNC`, `fcopyfile`, `setattrlist`, `flock` |

- Platform code only in the I/O layer (`io_win32.cpp`, `io_posix.cpp`, `io_darwin.cpp`), the locks and the replacement; everything above
  is portable.
- **Artifacts:** shared library (`ag4.dll`/`libag4.so`/`libag4.dylib`, macOS universal) and a static library; symbol visibility hidden
  except the C API; a versioned soname; reproducible builds; SBOM.
- **CI matrix:** Windows x86/x64/ARM64, Linux x64/ARM64, macOS universal; Debug with sanitizers, Release with tests and the benchmark
  gate; the file system and minimum-system tests of chapter 11 on dedicated runners.
  *As built in M1.8:* the routine check is `tools\build\check-all.bat` on the development machine (x64 and x86 Windows, Linux in WSL with the
  sanitizers, the ABI callers, the file system matrix). `.github/workflows/ci.yml` adds only what the development machine does not have: Linux x64
  and ARM64, Windows ARM64, macOS arm64 and Intel, 32-bit Python, C# on Linux and macOS, and the file systems XFS, btrfs, ReFS, APFS, HFS+ and the
  Linux and macOS drivers for FAT32 and exFAT (loop devices, virtual disks, disk images). A push to `main` and a pull request run Linux x64, Windows and the short fuzz run;
  everything else is started by hand. `.github/workflows/release.yml` builds, tests and packs a release for a version tag, as a draft
  (Linux in a container with glibc 2.28).
  *Added 2026-11-06:* big-endian Linux (s390x) is built and tested under QEMU in Docker (`tools\build\build-docker.bat`, `check-all -Docker`,
  the CI by hand with `which=bigendian`); it is a tested configuration, not a supported platform.
- **License:** LGPL-2.1-or-later.

## 14. Relation to AudioGenie3

- AG4 reuses the **knowledge** of AG3: the format rules, the specification tests, the real-file corpus and the scan and comparison
  tools. Code that is free of the problems of chapter 2 (MPEG frame header tables, LAME tag parsing with the corrected CRC, Opus/Vorbis
  header parsing, CRC tables) can be ported; everything that writes files is new.
- An **AG3 compatibility layer** (the 470 `...W` exports over AG4, single handle "last analyzed file") is possible later as a separate
  DLL for existing VB6/XProfan applications; it is not part of the core. It cannot offer `...SaveChangesToFileW`.
