#!/bin/sh
# clang-tidy over the library sources (src/ without the Windows files) with the checks of .clang-tidy.  Usage: tools/build/tidy-linux.sh [name part ...]
# With name parts only the sources whose path contains one of them.  Prints what is new against tools/check/tidy_baseline.txt; exit 1 when there is something.
# The build tree is $HOME/ag4-build-tidy (configured only, for the compile commands).  SKIP where clang-tidy is not installed.
if ! command -v clang-tidy > /dev/null 2>&1; then
  echo "SKIP clang-tidy is not installed (apt-get install clang-tidy)"
  exit 0
fi
src=$(cd "$(dirname "$0")/../.." && pwd)
build=${AG4_BUILD_DIR:-$HOME/ag4-build-tidy}
CC=clang CXX=clang++ cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON > /dev/null || exit 1
list=$(cd "$src" && find src -name '*.cpp' ! -name '*win32*' | sort)
if [ $# -gt 0 ]; then
  all=$list
  list=""
  for part in "$@"; do list="$list
$(printf '%s\n' "$all" | grep -F -- "$part")"; done
  list=$(printf '%s\n' "$list" | sort -u | grep .)
fi
[ -n "$list" ] || { echo "no source has such a name"; exit 1; }
out=$build/findings.txt
raw=$build/raw
rm -rf "$raw" && mkdir -p "$raw"
cd "$src" || exit 1
printf '%s\n' "$list" | xargs -P "$(getconf _NPROCESSORS_ONLN)" -I{} sh -c 'clang-tidy -quiet -p "$1" "$2" > "$3/$(echo "$2" | tr / _).txt" 2>&1 || echo "clang-tidy failed: $2" >> "$3/$(echo "$2" | tr / _).txt"' sh "$build" {} "$raw"
cat "$raw"/*.txt | grep -E '(warning|error): |^clang-tidy failed' | sed "s|$src/||" | sort -u > "$out"
# The findings looked at and kept (a false alarm or a matter of style) are counted per file and check in tools/check/tidy_baseline.txt, without line numbers, so
# that moved code does not come back; a file and check with more findings than that is reported, with all its lines.  AG4_TIDY_BASELINE=<file> writes a new list.
keys=$build/keys.txt
sed -nE 's/^([^:]+):[0-9]+:[0-9]+: (warning|error): .* (\[[^]]+\])$/\1 \3/p; s/^(clang-tidy failed): (.*)$/\2 [failed]/p' "$out" | sort | uniq -c | awk '{print $1, $2, $3}' > "$keys"
if [ -n "${AG4_TIDY_BASELINE:-}" ]; then cp "$keys" "$AG4_TIDY_BASELINE"; echo "$(wc -l < "$keys") lines written to $AG4_TIDY_BASELINE"; exit 0; fi
awk 'NR == FNR { if ($1 !~ /^#/) known[$2 " " $3] = $1; next } $1 > known[$2 " " $3] + 0 { print $2, $3, "(" $1 ", known " known[$2 " " $3] + 0 ")" }' \
  "$src/tools/check/tidy_baseline.txt" "$keys" > "$build/new.txt"
while read -r file check rest; do
  echo "NEW $file $check $rest"
  grep -F -- "$file" "$out" | grep -F -- "$check"
done < "$build/new.txt"
echo "$(printf '%s\n' "$list" | wc -l) sources, $(wc -l < "$out") findings, $(wc -l < "$build/new.txt") new (file and check)"
[ ! -s "$build/new.txt" ]
