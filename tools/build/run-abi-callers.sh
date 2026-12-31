#!/bin/sh
# Builds the callers of the C ABI against the Linux or macOS build, runs them and compares their output with tests/abi/expected.txt.
# Usage: tools/build/run-abi-callers.sh [debug|release]     (build the library first: tools/build/build-linux.sh)
# Prints "PASS <caller>", "FAIL <caller>" or "SKIP <caller> (reason)" per caller; the exit code is the number of FAILs.
set -u
case "${1:-debug}" in
  debug) config=Debug ;;
  release) config=Release ;;
  *) echo "usage: $0 [debug|release]" >&2; exit 2 ;;
esac
src=$(cd "$(dirname "$0")/../.." && pwd)
build=${AG4_BUILD_DIR:-$HOME/ag4-build}
bin="$build/bin/$config"
out="$build/abi-callers/$config"
expected="$src/tests/abi/expected.txt"
fails=0

# The library and the variable that lets a program find it: Linux libag4.so / LD_LIBRARY_PATH, macOS libag4.dylib / DYLD_LIBRARY_PATH.
if [ "$(uname -s)" = "Darwin" ]; then
  library="$bin/libag4.dylib"
  find_library="DYLD_LIBRARY_PATH"
else
  library="$bin/libag4.so"
  find_library="LD_LIBRARY_PATH"
fi
if [ ! -f "$library" ]; then
  echo "FAIL setup: $library does not exist, build the library first"
  exit 1
fi
rm -rf "$out"
mkdir -p "$out"

# Compares the output of one caller with the expected file and prints PASS or FAIL.  $1 name, $2 exit code of the caller.
judge() {
  echo "caller-$1 exit code $2" > "$out/caller-$1.exit.txt"
  if cmp -s "$expected" "$out/caller-$1.out"; then
    echo "PASS $1"
  else
    echo "FAIL $1"
    cat "$out/caller-$1.exit.txt" "$out/caller-$1.err"
    diff -u "$expected" "$out/caller-$1.out" | head -n 20
    fails=$((fails + 1))
  fi
}

# ---- the C caller
if cc -std=c11 -Wall -Wextra -Werror -I"$src/include" "$src/tests/abi/caller.c" -o "$out/caller-c" -L"$bin" -lag4 > "$out/caller-c.build.txt" 2>&1; then
  env "$find_library=$bin" "$out/caller-c" > "$out/caller-c.out" 2> "$out/caller-c.err"
  judge c $?
else
  echo "FAIL c: the caller does not build"
  cat "$out/caller-c.build.txt"
  fails=$((fails + 1))
fi

# ---- the C# caller (dotnet; Windows runs it through PowerShell, see run-abi-callers.bat).  DOTNET_ROLL_FORWARD=Major lets the net8.0
# caller run on a newer runtime where 8 is not installed (Ubuntu 26.04 in WSL packages .NET 10 only); with 8 installed (the CI) it runs on 8.
if command -v dotnet > /dev/null 2>&1; then
  if dotnet build "$src/tests/abi/Caller.csproj" -c Release -o "$out/cs" --nologo -v quiet > "$out/caller-cs.build.txt" 2>&1; then
    env "$find_library=$bin" DOTNET_ROLL_FORWARD=Major dotnet "$out/cs/caller-cs.dll" > "$out/caller-cs.out" 2> "$out/caller-cs.err"
    judge cs $?
  else
    echo "FAIL cs: the caller does not build"
    cat "$out/caller-cs.build.txt"
    fails=$((fails + 1))
  fi
else
  echo "SKIP cs: dotnet is not installed"
fi

# ---- the Python caller (ctypes); AG4_SKIP_PY_CALLER (the reason) leaves it out where ctypes itself is known to fail (docker-inside.sh: s390x)
if [ -n "${AG4_SKIP_PY_CALLER:-}" ]; then
  echo "SKIP py: $AG4_SKIP_PY_CALLER"
elif command -v python3 > /dev/null 2>&1; then
  python3 -I "$src/tests/abi/caller.py" "$library" > "$out/caller-py.out" 2> "$out/caller-py.err"
  judge py $?
else
  echo "SKIP py: python3 is not installed"
fi

exit "$fails"
