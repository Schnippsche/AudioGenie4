#!/bin/sh
# Runs the file system tests on the directories given in the first argument (separated by ;) with the Linux build in ~/ag4-build.
# Usage: tools/build/test-matrix.sh "$HOME/fs-test;/dev/shm/ag4;/mnt/d/ag4-test" [catch2 arguments, default: [fs]]
set -e
export AG4_TEST_DIRS="$1"
shift
bin=${AG4_BUILD_DIR:-$HOME/ag4-build}/bin/Debug/ag4_tests
if [ $# -eq 0 ]; then
  "$bin" "[fs]"
else
  "$bin" "$@"
fi
