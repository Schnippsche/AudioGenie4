#!/bin/sh
# Runs inside the container of tools/docker/*.Dockerfile: builds and tests AG4, then runs the callers of the C ABI.
# The source tree (/src) is mounted read-only; the build tree is $AG4_BUILD_DIR (a Docker volume).  Usage: docker-inside.sh [release|debug|both]
# What the emulation cannot do is left out with a SKIP line that says why (owner, 2026-11-06, F2 and F3); everything else must pass.
set -u
echo "machine $(uname -m), byte order $(printf '\001\002' | od -An -tu2 | tr -d ' ') (258 = big endian, 513 = little endian), user $(id -un)"
build=${AG4_BUILD_DIR:-$HOME/ag4-build}
# F2: QEMU's user emulation gives fstat's times without nanoseconds (stat has them), so a rewrite with the modification time restored keeps
# the change time the handle recorded; AG4 still sees the change, by the content.  Under QEMU only.
skip_case='verify_identity: same size, other bytes, restored modification time: the change time still gives it away'
# F3: on s390x, the ctypes callbacks of Python 3.12 (Ubuntu 24.04) leave the upper 32 bits of an int32 result undefined, which the s390x ABI
# requires the callee to extend; optimized code relies on it, so the custom I/O of the Python caller reads garbage lengths.
if [ "$(uname -m)" = "s390x" ]; then
  export AG4_SKIP_PY_CALLER="ctypes callbacks on s390x do not extend an int32 result to 64 bits (Python $(python3 -c 'import platform; print(platform.python_version())'))"
fi
which=${1:-release}
case "$which" in
  both) configs="debug release" ;;
  debug | release) configs=$which ;;
  *) echo "usage: $0 [release|debug|both]" >&2; exit 2 ;;
esac
fails=0
for config in $configs; do
  case "$config" in debug) Config=Debug ;; *) Config=Release ;; esac
  start=$(date +%s)
  ok=1
  cmake -S /src -B "$build" -G "Ninja Multi-Config" > /dev/null && cmake --build "$build" --config "$Config" || ok=0
  if [ "$ok" = 1 ]; then
    (cd "$build" && ctest -C "$Config" --output-on-failure -E '^ag4_tests_') || ok=0
    # where ctest runs it; a comma separates test specs in Catch2, so the commas of the name are escaped
    (cd "$build/tests" && "$build/bin/$Config/ag4_tests" "~$(printf '%s' "$skip_case" | sed 's/,/\\,/g')") || ok=0
    echo "SKIP test case under QEMU: $skip_case (fstat gives no nanoseconds in the emulation)"
  fi
  if [ "$ok" = 1 ]; then echo "PASS build and tests $config ($(( $(date +%s) - start )) s)"
  else echo "FAIL build and tests $config ($(( $(date +%s) - start )) s)"; fails=$((fails + 1)); fi
  start=$(date +%s)
  AG4_BUILD_DIR="$build" sh /src/tools/build/run-abi-callers.sh "$config" || fails=$((fails + 1))
  echo "callers $config: $(( $(date +%s) - start )) s"
done
exit "$fails"
