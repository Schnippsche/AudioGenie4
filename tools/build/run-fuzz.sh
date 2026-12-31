#!/bin/sh
# Runs the fuzz targets built by build-fuzz.sh for <seconds> each.  Usage: tools/build/run-fuzz.sh <seconds> [target ...] [-- extra seed dirs]
# The corpus that libFuzzer grows is kept in $AG4_FUZZ_CORPUS/<target> (default ~/ag4-fuzz-corpus), never in the source tree; crash inputs
# go to $AG4_FUZZ_CRASHES/<target> (default ~/ag4-fuzz-crashes).  Extra seed directories (the local seeds of real files, decision 8 of the
# plan) are read, not written.  Prints PASS/FAIL per target; exit 1 if a target found something.
# Speed: AG4_FUZZ_PARALLEL=N runs N targets at the same time (one process each; the lines are printed as the targets finish, not in order);
# AG4_FUZZ_FORK=N runs one target in N processes that share the corpus (libFuzzer -fork=N; the run count is then not printed).  Both default
# to 1 (one process after the other, as before).  Each process of fuzz_ogg needs about 0.5 GB.
set -e
seconds=${1:?usage: run-fuzz.sh <seconds> [target ...] [-- extra seed dirs]}
shift
targets=""
while [ $# -gt 0 ] && [ "$1" != "--" ]; do targets="$targets $1"; shift; done
[ "$1" = "--" ] && shift
extra="$*"
[ -n "$targets" ] || targets="fuzz_open fuzz_mpeg fuzz_id3v2 fuzz_ape fuzz_id3v1_lyrics3 fuzz_inflate fuzz_image_info fuzz_text fuzz_wav fuzz_aiff fuzz_riff_tags fuzz_flac fuzz_vorbis_comment fuzz_flac_picture fuzz_flac_frame fuzz_mp4 fuzz_mp4_meta fuzz_mp4_codec fuzz_asf fuzz_asf_attributes fuzz_asf_object fuzz_ape_audio fuzz_wavpack fuzz_ogg fuzz_aac fuzz_config fuzz_write"
build=${AG4_BUILD_DIR:-$HOME/ag4-build-fuzz}
corpus=${AG4_FUZZ_CORPUS:-$HOME/ag4-fuzz-corpus}
crashes=${AG4_FUZZ_CRASHES:-$HOME/ag4-fuzz-crashes}
parallel=${AG4_FUZZ_PARALLEL:-1}
fork=${AG4_FUZZ_FORK:-1}
if [ ! -x "$build/bin/RelWithDebInfo/fuzz_open" ]; then
  echo "SKIP: the fuzz targets are not built (tools/build/build-fuzz.sh)"
  exit 0
fi
if [ "$parallel" -gt 1 ]; then
  # one child per target, N at a time; a child fails if its target found something
  failed=0
  printf '%s\n' $targets | AG4_FUZZ_PARALLEL=1 xargs -P "$parallel" -I{} sh "$0" "$seconds" {} -- $extra || failed=1
  exit $failed
fi
export ASAN_OPTIONS=detect_leaks=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
forkopt=""
[ "$fork" -gt 1 ] && forkopt="-fork=$fork"
failed=0
for t in $targets; do
  mkdir -p "$corpus/$t" "$crashes/$t"
  dirs="$corpus/$t $build/seeds/$t"
  for e in $extra; do [ -d "$e/$t" ] && dirs="$dirs $e/$t"; done
  log="$crashes/$t/last-run.log"
  if "$build/bin/RelWithDebInfo/$t" $forkopt -max_total_time="$seconds" -timeout=10 -rss_limit_mb=2048 -print_final_stats=1 \
       -artifact_prefix="$crashes/$t/" $dirs > "$log" 2>&1; then
    echo "PASS $t ($(grep -m1 'stat::number_of_executed_units' "$log" | awk '{print $2}') runs, corpus $(ls "$corpus/$t" | wc -l))"
  else
    echo "FAIL $t: $(grep -m1 -E 'ERROR|SUMMARY|deadly signal|timeout' "$log")"
    echo "     inputs in $crashes/$t, log $log"
    failed=1
  fi
done
exit $failed
