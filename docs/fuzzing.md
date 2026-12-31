# Fuzzing

Audio files come from anywhere, so every reader has to survive damaged and hostile input. Each reader, each tag codec and the write path has a fuzz target. All are libFuzzer
programs built with clang, AddressSanitizer and UndefinedBehaviorSanitizer. The entry functions are in `fuzz/fuzz_common.hpp`; a `Failure` is the expected answer to damaged
input, anything else is a finding.

## The targets

| Target | What it runs |
|---|---|
| `fuzz_open` | the whole public read path over custom I/O: `ag4_open`, every reading call, the digest in all three algorithms, `ag4_close` |
| `fuzz_write` | the write path: open, a set of changes, planner, verifier and executor on a simulated file system with one injected fault. A save must succeed completely or leave a file with the same audio |
| `fuzz_config` | the text of a configuration |
| `fuzz_mpeg`, `fuzz_mp4`, `fuzz_flac`, `fuzz_ogg`, `fuzz_wav`, `fuzz_aiff`, `fuzz_asf`, `fuzz_ape_audio`, `fuzz_wavpack`, `fuzz_aac` | the reader of the format. What is read must have a consistent layout that covers every byte, consistent tags and valid audio ranges |
| `fuzz_id3v2`, `fuzz_ape`, `fuzz_id3v1_lyrics3`, `fuzz_vorbis_comment`, `fuzz_flac_picture`, `fuzz_mp4_meta`, `fuzz_asf_attributes`, `fuzz_riff_tags` | the tag codecs |
| `fuzz_flac_frame`, `fuzz_mp4_codec`, `fuzz_asf_object` | the lower layers of these formats |
| `fuzz_inflate`, `fuzz_image_info`, `fuzz_text` | compressed ID3v2 frames, the heads of pictures, the text decoders |

TTA and Musepack files are covered by `fuzz_open` and `fuzz_write`.

## How to run them

On Linux (or WSL) with clang:

```sh
sh tools/build/build-fuzz.sh                       # builds the targets into ~/ag4-build-fuzz, writes the seeds and runs each target once over them
sh tools/build/run-fuzz.sh 60                      # every target for 60 seconds
sh tools/build/run-fuzz.sh 3600 fuzz_write         # one target for an hour
AG4_FUZZ_PARALLEL=6 sh tools/build/run-fuzz.sh 30  # six targets at the same time
```

The seeds are small synthetic files that `fuzz/make_seeds.cpp` builds. The corpus that libFuzzer grows is kept in `~/ag4-fuzz-corpus`, never in the source tree; inputs that make a
target fail go to `~/ag4-fuzz-crashes/<target>`. Seeds of your own, for example real files, are read from directories given behind `--`.

## Regression inputs

An input that made a target fail is minimized, rebuilt from synthetic bytes if it came from a real file, and stored in `tests/data/fuzz/<target>/`.
`tests/test_fuzz_regressions.cpp` runs all of them through the same entry functions on every platform, and each fix has a test of its own next to the code.

## Not covered

MemorySanitizer needs a C++ standard library built with it and is not used.
