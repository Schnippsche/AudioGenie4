# AudioGenie4

AudioGenie4 (AG4) is a library that identifies audio files, reads their technical data, and reads and writes their tags and pictures. It is written in C++20 and used through a plain C interface, so any language that can call a C
library can use it. It is the successor of AudioGenie3.

- **12 format families, read and written:** MP3, AAC, MP4/M4A, FLAC, Ogg, WAV, AIFF, WMA, Monkey's Audio, WavPack, TTA and Musepack.
- **The audio is never touched:** a save changes tags only, and it checks its result.
- **Fast:** 34,933 files scanned in 0.6 seconds with 16 threads ([comparison](#performance)).
- **Thread-safe:** any number of threads can work on different files, without locks in the application.
- **No dependencies** to install, no global settings, no network access.

**Status:** version 0.1.0, the first release. All formats are read and written. There are [bindings](bindings/README.md) for C#, VB.NET, Python, Java, Delphi, VB6 and XProfan. The libraries for Windows, Linux and macOS are on the [releases page](https://github.com/Schnippsche/AudioGenie4/releases); or [build](#build) it from source.

## What it does

### Formats

| Format | Files | Tags that are read and written |
|---|---|---|
| MPEG audio | MP1, MP2, MP3 | ID3v2, ID3v1, APE |
| AAC | raw AAC (ADTS, ADIF) | ID3v2, ID3v1, APE |
| MP4 | M4A, MP4, also fragmented files | iTunes metadata, QuickTime metadata and user data, 3GPP boxes, ID3v2 |
| FLAC | native FLAC | Vorbis comment, picture blocks |
| Ogg | Vorbis, Opus, FLAC, Speex | Vorbis comment with its pictures |
| WAV | RIFF, RIFX, RF64, BW64 | INFO list, ID3v2 chunk |
| AIFF | AIFF, AIFF-C | text chunks, ID3v2 chunk |
| ASF | WMA | the four attribute objects of ASF |
| Monkey's Audio, WavPack | APE, WV | APE, ID3v2, ID3v1 |
| TTA, Musepack | TTA, MPC (versions 7 and 8) | APE, ID3v2, ID3v1 |

ID3v2, ID3v1 and APE tags that stand around the audio of the other formats are found and can be changed too. ID3v2 is read in versions 2.2, 2.3 and 2.4, and written as 2.3 or 2.4.

Some tags can only be read or removed: Lyrics3, and `bext`, `cart` and `DISP` in WAV files. The chapters and the gain inside a Musepack stream, and MP4 chapters, are only read.

### Functions

- **Simple fields.** Ask for the title or the artist and get it, whichever tag holds it: 22 fields, among them title, artist, album, album artist, track, disc, year, genre, comment, lyrics, rating and ReplayGain. Set one, save,
  and AG4 writes it into the right tags. Any other field can be used by its name.
- **Your own rules.** Which tags are read, written and removed, and which entry of a tag a field belongs to, is configurable per format. Such settings can be kept as profiles; [examples](docs/profiles/README.md) are included.
- **Full control.** Every tag and every single entry can be listed, changed and removed on its own. All other tags stay as they are, byte for byte.
- **Pictures.** Covers and other pictures are read, added and removed, with type and description where the format has them. The image data are never re-encoded.
- **Technical data.** Container, codec, duration, bit rate, sample rate, channels, bits per sample, encoder delay.
- **Audio digest.** MD5, SHA-256 or XXH3-128 over the audio data alone. It stays the same when tags change, which helps to find duplicates and to prove that a file is intact.
- **Batch analysis.** One call analyzes a list of files on all cores.
- **Files in memory.** The reading functions also work on memory or on a stream of the application.

AG4 does not decode, play or convert audio.

### Safety

- **In place or rebuilt.** When the new tags fit into the free space of the old ones, only the tag area is written. Otherwise AG4 writes a new file next to the original, checks it, and only then replaces the original.
- **After a crash or power loss,** the audio data are intact in both cases. During an in-place write the tags themselves can be left incomplete; the option `Write = AlwaysRebuild` avoids that.
- **Changed files are noticed.** If another program changed the file after it was opened, the save is refused.
- **Damaged and hostile files** are expected: every reader works within limits for memory and work, and is tested by fuzzing.

## Performance

The task is what a music player does when it scans a folder: open every file, find its tags, and read title, artist, album artist, album, track, disc, year, genre, comment, codec, bit rate, sample rate and duration.

Times in seconds for 34,933 files, less is better. *Warm* means the files are in the cache of the operating system; *cold* means they are read from the disk.

### One thread

| Library | Language | Warm | Cold | Files per second, warm |
|---|---|---:|---:|---:|
| AudioGenie 3.1.0 | C++ | **2.8** | **14.0** | 12,590 |
| **AudioGenie4** | C++ | 3.8 | 16.0 | 9,090 |
| AudioGenie 2.0.4 (32-bit) | C++ | 4.4 | 16.5 | 8,030 |
| tagparser 12.5.3 | C++ | 5.7 | 17.0 | 6,100 |
| TagLib 2.3.2 | C++ | 7.2 | 18.6 | 4,880 |
| jaudiotagger 3.0.1 | Java | 9.6 | 26.2 | 3,640 |
| mutagen 1.48.1 | Python | 14.5 | 24.2 | 2,400 |
| tinytag 2.3.2 | Python | 16.1 | 26.6 | 2,170 |
| PyAV 17.0.1 (FFmpeg) | Python | 29.4 | 37.1 | 1,190 |
| music-metadata 12.0.0 | Node.js | 37.8 | 50.4 | 920 |
| MediaInfo 24.12 | C++ | 55.7 | 72.1 | 630 |

### 16 threads

| Library | Warm | Cold | Files per second, warm |
|---|---:|---:|---:|
| **AudioGenie4**, threads of the application | **0.6** | **1.5** | 59,700 |
| TagLib 2.3.2, threads of the application | 0.9 | 1.8 | 40,060 |
| **AudioGenie4**, one batch call | 0.8 | 1.9 | 43,500 |
| MediaInfo 24.12, threads of the application | 50.9 | 51.3 | 690 |

### How to read the numbers

- **AudioGenie3 is faster on one thread:** AG4 takes about 1.4 times as long with warm files. AudioGenie3 has one global "current file", so it was not measured with several threads.
- **The files:** a private music collection, mostly MP3 (about 85 %) and M4A (about 14 %), the rest FLAC, WMA, WAV and others. Another mix gives other numbers.
- **The libraries do not do the same work.** MediaInfo and FFmpeg examine far more than tags, and the times for Python, Java and Node.js include the cost of the language. Every library ran with its default settings.
- **The machine:** AMD Ryzen 7 7700 (8 cores, 16 threads), 32 GB of memory, NVMe SSD, Windows 11, 64-bit release builds except where noted.
- **The method:** measured on 2026-12-30, one program at a time. Listing the folder (0.07 s) is not included. For the cold runs the files were dropped from the cache of the system first; the directory entries stayed in memory.

More measurements, also for USB disks, network shares and the cost of a save: [docs/performance.md](docs/performance.md).

## Examples

All examples are C and use the same rules: text is UTF-8, a negative status is an error, and `AG4_OK_WITH_WARNINGS` means it worked and there is something to know. Changes are collected in the handle and written by `ag4_save_changes`;
until then the reading functions show the file as it was opened.

### A first program

Read the title and the technical data, then change the artist:

```c
#include <ag4/ag4.h>
#include <stdio.h>

int main(int argc, char **argv) {
    ag4_file *file = NULL;
    ag4_error *err = NULL;
    char title[256];
    ag4_audio_properties audio;
    if (argc < 2) return 2;
    audio.struct_size = sizeof audio;

    if (AG4_FAILED(ag4_open(argv[1], NULL, &file, &err))) goto failed;       /* UTF-8 path; ag4_open_w takes UTF-16 */

    if (ag4_get_field(file, AG4_FIELD_TITLE, title, sizeof title, NULL, NULL) == AG4_OK)
        printf("title: %s\n", title);
    if (AG4_SUCCEEDED(ag4_get_audio_properties(file, &audio, NULL)))
        printf("%d Hz, %d kbit/s, %lld ms\n", (int)audio.sample_rate, (int)(audio.bitrate_average / 1000), (long long)audio.duration_ms);

    if (AG4_FAILED(ag4_set_field(file, AG4_FIELD_ARTIST, "New artist", &err))) goto failed;
    if (AG4_FAILED(ag4_save_changes(file, NULL, NULL, &err))) goto failed;   /* the audio data stay as they are */

    ag4_error_free(err);                                                     /* a save with warnings gives an error object too */
    ag4_close(file);
    return 0;

failed:
    {
        char message[512] = "";
        ag4_error_message(err, message, sizeof message, NULL);
        fprintf(stderr, "%s\n", message);
        ag4_error_free(err);
        ag4_close(file);
        return 1;
    }
}
```

The examples below are functions for an open file. They use these headers, and their caller handles the errors as above:

```c
#include <ag4/ag4.h>
#include <stdio.h>
#include <stdlib.h>
```

### Fields, whichever tag holds them

AG4 finds the right tag for reading and writes into the right tags of each format. This code is the same for MP3, FLAC, M4A and all other formats.

```c
ag4_status edit_fields(ag4_file *file, ag4_error **err) {
    char text[1024];
    int32_t i, count = 0;
    ag4_status status;

    /* get: AG4_NOT_FOUND if the file has no value */
    if (ag4_get_field(file, AG4_FIELD_ALBUM, text, sizeof text, NULL, NULL) == AG4_OK) printf("album: %s\n", text);

    /* a field can have several values */
    ag4_get_field_count(file, AG4_FIELD_ARTIST, &count, NULL);
    for (i = 0; i < count; i++)
        if (ag4_get_field_value(file, AG4_FIELD_ARTIST, i, text, sizeof text, NULL, NULL) == AG4_OK) printf("artist %d: %s\n", (int)i + 1, text);

    /* set and remove */
    status = ag4_set_field(file, AG4_FIELD_TITLE, "New title", err);
    if (AG4_SUCCEEDED(status)) status = ag4_set_field(file, AG4_FIELD_TRACK, "3/12", err);
    if (AG4_SUCCEEDED(status)) status = ag4_remove_field(file, AG4_FIELD_COMMENT, err);

    /* a field without a constant, by its name */
    if (AG4_SUCCEEDED(status)) status = ag4_set_named_field(file, "MOOD", "Calm", err);

    /* what the field will be after the save */
    if (ag4_get_edited_field(file, AG4_FIELD_TITLE, text, sizeof text, NULL, NULL) == AG4_OK) printf("title will be: %s\n", text);

    if (AG4_SUCCEEDED(status)) status = ag4_save_changes(file, NULL, NULL, err);
    return status;
}
```

### List every tag and its entries

```c
void list_tags(const ag4_file *file) {
    int64_t tags[32], *items;
    int32_t t, i, tag_count = 0, item_count;
    if (AG4_FAILED(ag4_list_tags(file, tags, 32, &tag_count, NULL))) return;
    for (t = 0; t < tag_count; t++) {
        ag4_tag_info tag;
        tag.struct_size = sizeof tag;
        if (AG4_FAILED(ag4_get_tag_info(file, tags[t], &tag, NULL))) continue;
        printf("tag of type %d, version %d, %lld bytes at %lld\n", (int)tag.type, (int)tag.version_major, (long long)tag.length, (long long)tag.offset);

        ag4_list_items(file, tags[t], NULL, 0, &item_count, NULL);           /* the size first, then the list */
        items = malloc((size_t)(item_count + 1) * sizeof *items);
        if (items && AG4_SUCCEEDED(ag4_list_items(file, tags[t], items, item_count, &item_count, NULL)))
            for (i = 0; i < item_count; i++) {
                char key[256] = "", text[256] = "";                          /* a longer text is left out here */
                ag4_get_item_string(file, items[i], AG4_ITEM_KEY, key, sizeof key, NULL, NULL);
                ag4_get_item_text(file, items[i], 0, text, sizeof text, NULL, NULL);
                printf("  %s = %s\n", key, text);
            }
        free(items);
    }
}
```

### Read one particular tag

Say which tag you mean, for example the ID3v1 tag of an MP3 file that also has an ID3v2 tag:

```c
/* The ID of the first tag of a type (AG4_TAG_ID3V1, AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_VORBIS_COMMENT, ...), 0 if there is none. */
int64_t find_tag(const ag4_file *file, int32_t type) {
    int64_t tags[32];
    int32_t t, count = 0;
    if (AG4_FAILED(ag4_list_tags(file, tags, 32, &count, NULL))) return 0;
    for (t = 0; t < count; t++) {
        ag4_tag_info tag;
        tag.struct_size = sizeof tag;
        if (AG4_SUCCEEDED(ag4_get_tag_info(file, tags[t], &tag, NULL)) && tag.type == type) return tags[t];
    }
    return 0;
}

void print_id3v1_title(const ag4_file *file) {
    char title[256];
    const int64_t id3v1 = find_tag(file, AG4_TAG_ID3V1);
    if (id3v1 != 0 && ag4_get_tag_field(file, id3v1, AG4_FIELD_TITLE, title, sizeof title, NULL, NULL) == AG4_OK)
        printf("title in the ID3v1 tag: %s\n", title);
}
```

### Change one particular tag

Only the named tag changes. All others stay as they are, byte for byte.

```c
ag4_status edit_id3v2(ag4_file *file, ag4_error **err) {
    ag4_status status = AG4_OK;
    int64_t tag = find_tag(file, AG4_TAG_ID3V2_3);
    if (tag == 0) tag = find_tag(file, AG4_TAG_ID3V2_4);
    if (tag == 0) status = ag4_add_tag(file, AG4_TAG_ID3V2_4, &tag, err);    /* the file has none: make one */

    /* a field, or any entry by its native key: here the frames TPE4 and TXXX:MOOD */
    if (AG4_SUCCEEDED(status)) status = ag4_set_tag_field(file, tag, AG4_FIELD_TITLE, "Title in ID3v2", err);
    if (AG4_SUCCEEDED(status)) status = ag4_set_item_text(file, tag, "TPE4", NULL, NULL, "Somebody (Remix)", NULL, err);
    if (AG4_SUCCEEDED(status)) status = ag4_set_item_text(file, tag, "TXXX", "MOOD", NULL, "Calm", NULL, err);

    if (AG4_SUCCEEDED(status)) status = ag4_save_changes(file, NULL, NULL, err);
    return status;
}
```

### Add and remove whole tags

```c
ag4_status ape_instead_of_id3v1(ag4_file *file, ag4_error **err) {
    ag4_status status = AG4_OK;
    const int64_t id3v1 = find_tag(file, AG4_TAG_ID3V1);
    int64_t ape = find_tag(file, AG4_TAG_APE2);
    if (id3v1 != 0) status = ag4_remove_tag(file, id3v1, err);
    if (AG4_SUCCEEDED(status) && ape == 0) status = ag4_add_tag(file, AG4_TAG_APE2, &ape, err);
    if (AG4_SUCCEEDED(status)) status = ag4_set_tag_field(file, ape, AG4_FIELD_ARTIST, "Artist in APE", err);
    if (AG4_SUCCEEDED(status)) status = ag4_set_item_text(file, ape, "Catalog", NULL, NULL, "ABC-123", NULL, err);
    if (AG4_SUCCEEDED(status)) status = ag4_save_changes(file, NULL, NULL, err);
    return status;
}
```

### Pictures

```c
/* Writes the first picture of the file to a file of its own. */
int export_picture(const ag4_file *file, const char *target) {
    int64_t pictures[64];
    int32_t count = 0, size = 0;
    uint8_t *data;
    FILE *out;
    int ok = 0;
    if (AG4_FAILED(ag4_list_pictures(file, pictures, 64, &count, NULL)) || count == 0) return 0;
    if (AG4_FAILED(ag4_read_picture(file, pictures[0], NULL, NULL, 0, &size, NULL))) return 0;
    data = malloc((size_t)size);
    if (data && AG4_SUCCEEDED(ag4_read_picture(file, pictures[0], NULL, data, size, &size, NULL)) && (out = fopen(target, "wb")) != NULL) {
        ok = fwrite(data, 1, (size_t)size, out) == (size_t)size;
        ok = fclose(out) == 0 && ok;
    }
    free(data);
    return ok;
}

/* Replaces the front cover of a tag by a JPEG, PNG or other image; the bytes are stored as they are. */
ag4_status set_front_cover(ag4_file *file, int64_t tag, const uint8_t *image, int32_t size, ag4_error **err) {
    int64_t pictures[64];
    int32_t i, count = 0;
    ag4_status status = ag4_list_pictures(file, pictures, 64, &count, err);
    for (i = 0; i < count && AG4_SUCCEEDED(status); i++) {
        ag4_picture_info info;
        info.struct_size = sizeof info;
        status = ag4_get_picture_info(file, pictures[i], &info, err);
        if (AG4_SUCCEEDED(status) && info.tag_id == tag && info.type == AG4_PICTURE_FRONT_COVER) status = ag4_remove_picture(file, pictures[i], err);
    }
    if (AG4_SUCCEEDED(status)) status = ag4_add_picture(file, tag, AG4_PICTURE_FRONT_COVER, "", image, size, NULL, err);
    if (AG4_SUCCEEDED(status)) status = ag4_save_changes(file, NULL, NULL, err);
    return status;
}
```

In a FLAC file the pictures have a tag of their own, `AG4_TAG_FLAC_PICTURES`.

### Your own rules

Which tags the general fields read and write is a matter of configuration. This profile makes ID3v2 the leading tag of MP3 files, keeps an existing ID3v1 tag up to date and drops APE tags:

```c
ag4_status set_title_by_rules(const char *path, const char *title, ag4_error **err) {
    static const char rules[] =
        "Mp3.Read   = Id3v2, Ape, Id3v1\n"
        "Mp3.Write  = Id3v2:create, Id3v1:existing\n"
        "Mp3.Remove = Ape\n";
    ag4_config *config = NULL;
    ag4_file *file = NULL;
    ag4_call_options options = {0};
    ag4_status status = ag4_config_create(&config, err);
    if (AG4_SUCCEEDED(status)) status = ag4_config_load(config, rules, -1, err);

    options.struct_size = sizeof options;
    options.config = config;
    if (AG4_SUCCEEDED(status)) status = ag4_open(path, &options, &file, err);
    if (AG4_SUCCEEDED(status)) status = ag4_set_field(file, AG4_FIELD_TITLE, title, err);
    if (AG4_SUCCEEDED(status)) status = ag4_save_changes(file, NULL, NULL, err);
    ag4_close(file);
    ag4_config_free(config);
    return status;
}
```

### Many files at once

One call opens a list of files on all cores. Each file has its own status, so a damaged one does not stop the others.

```c
void scan(const char *const *paths, int32_t count) {
    ag4_file **files = calloc((size_t)count, sizeof *files);
    ag4_status *statuses = calloc((size_t)count, sizeof *statuses);
    int32_t i;
    if (files && statuses && AG4_SUCCEEDED(ag4_batch_analyze(paths, count, NULL, files, statuses, NULL)))
        for (i = 0; i < count; i++) {
            char artist[256] = "", title[256] = "";
            if (!files[i]) {
                printf("%s: %s\n", paths[i], ag4_status_name(statuses[i]));
                continue;
            }
            ag4_get_field(files[i], AG4_FIELD_ARTIST, artist, sizeof artist, NULL, NULL);
            ag4_get_field(files[i], AG4_FIELD_TITLE, title, sizeof title, NULL, NULL);
            printf("%s: %s - %s\n", paths[i], artist, title);
            ag4_close(files[i]);
        }
    free(files);
    free(statuses);
}
```

For large collections pass the paths in parts of a few hundred: every open file takes memory until it is closed.

### Is the audio the same?

The digest covers the audio data alone, so it does not change when tags change:

```c
int same_audio(const ag4_file *a, const ag4_file *b) {
    uint8_t x[32], y[32];
    int i, same = 1;
    if (AG4_FAILED(ag4_audio_digest(a, AG4_DIGEST_SHA256, NULL, x, sizeof x, NULL, NULL))) return 0;
    if (AG4_FAILED(ag4_audio_digest(b, AG4_DIGEST_SHA256, NULL, y, sizeof y, NULL, NULL))) return 0;
    for (i = 0; i < 32; i++) same = same && x[i] == y[i];
    return same;
}
```

The whole interface is documented in [include/ag4/ag4.h](include/ag4/ag4.h). For other languages see the [bindings](bindings/README.md).

## Build

You need CMake 3.25 or newer, Ninja, Python 3 for the tests, and a C++20 compiler: Visual Studio 2026 on Windows (it brings CMake and Ninja), or gcc 13 or clang 17 and newer.

Windows, builds and runs the tests:

```bat
tools\build\build.bat x64 release
```

The library is then in `build\win-x64\bin\Release\ag4.dll`, its import library in `build\win-x64\lib\Release\ag4.lib`. Use `x86` for 32-bit.

Linux, builds and runs the tests:

```sh
sh tools/build/build-linux.sh release
```

The build goes to `~/ag4-build`; set `AG4_BUILD_DIR` for another place. The library is `bin/Release/libag4.so.1` there, with the link `libag4.so` for the compiler and the bindings. The number is that of `ag4_abi_version()`; it changes only when the interface becomes incompatible. A C or C++ program linked with the library needs the file `libag4.so.1`.

### Platforms

| Platform | State |
|---|---|
| Windows x64 and x86, Linux x64 | built and tested with every change |
| Windows ARM64, Linux ARM64, macOS (Apple Silicon and Intel) | supported; built and tested before every release, so the newest changes on `main` may not have been tested there yet |

The packages of a release need at least Windows 10 version 1809, Linux with glibc 2.28 and kernel 4.18, or macOS 11. The libraries are not signed; `SHA256SUMS` holds the checksums of the packages.

## Documentation

| Topic | Where |
|---|---|
| Goals, architecture and decisions | [docs/concept/AudioGenie4-Concept.md](docs/concept/AudioGenie4-Concept.md) |
| Rules for simple fields, profiles and field names | [docs/formats/tag-rules.md](docs/formats/tag-rules.md) |
| Writing single tags, entries and pictures | [docs/formats/tag-level-writing.md](docs/formats/tag-level-writing.md) |
| Details of each format | [docs/formats/](docs/formats/) |
| Bindings for other languages | [bindings/README.md](bindings/README.md) |
| Measurements | [docs/performance.md](docs/performance.md) |
| Behaviour on the file systems | [docs/filesystems.md](docs/filesystems.md) |
| Fuzzing | [docs/fuzzing.md](docs/fuzzing.md) |
| Reporting problems, working on the code | [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md) |
| Changes | [CHANGELOG.md](CHANGELOG.md) |

## License

LGPL-2.1-or-later, see [LICENSE](LICENSE). Code of others that is included: puff by Mark Adler (zlib license) and xxHash by Yann Collet (BSD 2-Clause); the tests use Catch2 (Boost Software License). Their notices are in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
