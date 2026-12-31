#!/bin/sh
# Makes a disk image with a file system for the file system tests (CI, macOS runners; plan M1.8, Task 6).
# Usage: tools/build/ci-make-dmg.sh <APFS|HFS+|ExFAT|MS-DOS|"MS-DOS FAT32"> [size in MiB]      prints the directory for the tests on its last line
#        tools/build/ci-make-dmg.sh --detach <APFS|HFS+|ExFAT|MS-DOS|"MS-DOS FAT32">
set -eu
fs=${1:?usage: ci-make-dmg.sh <APFS|HFS+|ExFAT|MS-DOS|"MS-DOS FAT32"> [size in MiB]}
# The name of the volume.  FAT keeps 11 upper case characters at most, and hdiutil shortens a longer name, so that the volume would not be found
# under /Volumes/<name>: the FAT variants get short names.
volume_name() {
  case "$1" in
    "MS-DOS FAT32") echo "AG4FAT32" ;;
    "MS-DOS") echo "AG4DOS" ;;
    *) echo "AG4-$(echo "$1" | tr -d '+' | tr ' ' '-')" ;;
  esac
}
name=$(volume_name "$fs")
if [ "$fs" = "--detach" ]; then
  fs=$2
  name=$(volume_name "$fs")
  hdiutil detach "/Volumes/$name" > /dev/null 2>&1 || true
  exit 0
fi
size=${2:-128}
hdiutil create -size "${size}m" -fs "$fs" -volname "$name" -o "${RUNNER_TEMP:-/tmp}/$name" -attach > /dev/null
echo "ci-make-dmg: $(diskutil info "/Volumes/$name" | grep 'File System Personality' | sed 's/ *//')" >&2
mkdir -p "/Volumes/$name/ag4-roots"
echo "/Volumes/$name/ag4-roots"
