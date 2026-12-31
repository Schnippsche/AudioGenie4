#!/bin/sh
# Builds and tests AG4 on Linux in Release with gcc 13, the compiler of the CI's Linux job (ubuntu-24.04): newer local compilers do not report
# every warning it reports (a false -Warray-bounds of gcc 13 at -O3 stopped the CI once).  Prints "SKIP" and succeeds where g++-13 is not
# installed (Ubuntu: apt-get install g++-13).  The build tree is $HOME/ag4-build-gcc13.
if ! command -v g++-13 > /dev/null 2>&1 || ! command -v gcc-13 > /dev/null 2>&1; then
  echo "SKIP gcc 13: g++-13 is not installed (apt-get install g++-13)"
  exit 0
fi
CC=gcc-13 CXX=g++-13 AG4_BUILD_DIR="$HOME/ag4-build-gcc13" exec sh "$(dirname "$0")/build-linux.sh" release
