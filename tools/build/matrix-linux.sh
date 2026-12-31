#!/bin/sh
# Runs the file system tests on the Linux file systems of this machine: the home directory (ext4 in WSL), /dev/shm (tmpfs) and, if it exists, the
# Windows drive D: seen from WSL (9p).  Other roots: set AG4_CHECK_ROOTS_LINUX (separated by ;).
# Usage: tools/build/matrix-linux.sh [catch2 arguments, default: [fs]]
set -e
here=$(cd "$(dirname "$0")" && pwd)
if [ -z "${AG4_CHECK_ROOTS_LINUX:-}" ]; then
  roots="$HOME/ag4-roots;/dev/shm/ag4-roots"
  if [ -d /mnt/d/ag4-roots ]; then roots="$roots;/mnt/d/ag4-roots"; fi
else
  roots="$AG4_CHECK_ROOTS_LINUX"
fi
echo "$roots" | tr ';' '\n' | while read -r root; do mkdir -p "$root"; done
exec sh "$here/test-matrix.sh" "$roots" "$@"
