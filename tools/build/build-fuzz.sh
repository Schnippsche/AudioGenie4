#!/bin/sh
# Builds the libFuzzer targets of fuzz/ with clang, AddressSanitizer and UndefinedBehaviorSanitizer, writes the seeds into fuzz/seeds/ of
# the build tree and runs every target once over its seeds (-runs=0: a smoke test).  SKIP (exit 0 with a note) when clang is missing.
# The build tree is $AG4_BUILD_DIR (default: ~/ag4-build-fuzz); the source tree is only read.
set -e
if ! command -v clang++ > /dev/null 2>&1; then
  echo "SKIP: clang++ is not installed"
  exit 0
fi
src=$(cd "$(dirname "$0")/../.." && pwd)
build=${AG4_BUILD_DIR:-$HOME/ag4-build-fuzz}
CC=clang CXX=clang++ cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DAG4_FUZZ=ON -DAG4_SANITIZE=address,undefined > /dev/null
cmake --build "$build" --target ag4_make_seeds fuzz_open fuzz_mpeg fuzz_id3v2 fuzz_ape fuzz_id3v1_lyrics3 fuzz_inflate fuzz_image_info fuzz_text fuzz_wav fuzz_aiff fuzz_riff_tags fuzz_flac fuzz_vorbis_comment fuzz_flac_picture fuzz_flac_frame fuzz_mp4 fuzz_mp4_meta fuzz_mp4_codec fuzz_asf fuzz_asf_attributes fuzz_asf_object fuzz_ape_audio fuzz_wavpack fuzz_ogg fuzz_aac fuzz_config fuzz_write
rm -rf "$build/seeds"
"$build/bin/RelWithDebInfo/ag4_make_seeds" "$build/seeds" "$src/tests/data/images"
export ASAN_OPTIONS=detect_leaks=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
for t in fuzz_open fuzz_mpeg fuzz_id3v2 fuzz_ape fuzz_id3v1_lyrics3 fuzz_inflate fuzz_image_info fuzz_text fuzz_wav fuzz_aiff fuzz_riff_tags fuzz_flac fuzz_vorbis_comment fuzz_flac_picture fuzz_flac_frame fuzz_mp4 fuzz_mp4_meta fuzz_mp4_codec fuzz_asf fuzz_asf_attributes fuzz_asf_object fuzz_ape_audio fuzz_wavpack fuzz_ogg fuzz_aac fuzz_config fuzz_write; do
  mkdir -p "$build/seeds/$t"
  "$build/bin/RelWithDebInfo/$t" -runs=0 "$build/seeds/$t" > "$build/$t.smoke.log" 2>&1 && echo "PASS $t (seeds)" || { echo "FAIL $t"; tail -30 "$build/$t.smoke.log"; exit 1; }
done
