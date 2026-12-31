#!/bin/sh
# Builds and tests AG4 on Linux.  Usage: tools/build/build-linux.sh [debug|release] [asan|tsan]
# The build tree is $AG4_BUILD_DIR (default: ~/ag4-build, with -asan or -tsan appended); the source tree is only read.
set -e
case "${1:-debug}" in
  debug) config=Debug ;;
  release) config=Release ;;
  *) echo "usage: $0 [debug|release] [asan|tsan]" >&2; exit 2 ;;
esac
sanitize=""
suffix=""
case "${2:-}" in
  "") ;;
  asan) sanitize="address,undefined"; suffix="-asan" ;;
  tsan) sanitize="thread"; suffix="-tsan" ;;
  *) echo "usage: $0 [debug|release] [asan|tsan]" >&2; exit 2 ;;
esac
src=$(cd "$(dirname "$0")/../.." && pwd)
build=${AG4_BUILD_DIR:-$HOME/ag4-build}$suffix
cmake -S "$src" -B "$build" -G "Ninja Multi-Config" -DAG4_SANITIZE="$sanitize" > /dev/null
cmake --build "$build" --config "$config"
export ASAN_OPTIONS=detect_leaks=1
export UBSAN_OPTIONS=print_stacktrace=1
export TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1
# the parts of the suite side by side: one per processor, at most 8 (the memory of the ASan build)
cpus=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
[ "$cpus" -gt 8 ] && cpus=8
# ThreadSanitizer stops before the first test ("unexpected memory mapping") where the kernel randomizes addresses more widely than it knows (Debian 13):
# the tests of that build run without the randomization where this is allowed
wrap=""
if [ "${2:-}" = tsan ] && setarch -R true 2>/dev/null; then wrap="setarch -R"; fi
cd "$build" && $wrap ctest -C "$config" --output-on-failure -j "${AG4_TEST_JOBS:-$cpus}"
