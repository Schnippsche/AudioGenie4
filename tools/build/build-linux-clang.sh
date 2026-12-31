#!/bin/sh
# Builds and tests AG4 on Linux in Debug with clang, a second compiler besides gcc and MSVC: it evaluates the arguments of a call in another order
# than gcc on x86-64, which a test must not depend on (step 6e: on s390x this showed after 25 minutes, here it shows at once).  Prints "SKIP" and
# succeeds where clang++ is not installed.  The build tree is $HOME/ag4-build-clang.
if ! command -v clang++ > /dev/null 2>&1; then
  echo "SKIP clang: clang++ is not installed (apt-get install clang)"
  exit 0
fi
CC=clang CXX=clang++ AG4_BUILD_DIR="$HOME/ag4-build-clang" exec sh "$(dirname "$0")/build-linux.sh" debug
