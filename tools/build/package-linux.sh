#!/bin/sh
# Builds, tests and packs the Linux library of a release inside a manylinux_2_28 container (AlmaLinux 8, glibc 2.28), so that it runs on every
# distribution since then.  From the root of the repository, x86_64 or aarch64:
#   docker run --rm -v "$PWD:/src:ro" -v "$PWD/dist:/out" quay.io/pypa/manylinux_2_28_x86_64:2026.12.26-1 sh /src/tools/build/package-linux.sh
set -eu
export PATH="/opt/python/cp312-cp312/bin:$PATH"
pip install --quiet --disable-pip-version-check --root-user-action=ignore 'cmake==3.31.*' 'ninja==1.*'
# the tests run as an ordinary user: root may write a read-only file, and the tests of AG4_READ_ONLY_FILE expect a user who may not
useradd -m ag4
export HOME=/home/ag4 AG4_BUILD_DIR=/home/ag4/build
as_user() { runuser -u ag4 -- env PATH="$PATH" LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-}" "$@"; }
library=$AG4_BUILD_DIR/bin/Release/libag4.so
as_user sh /src/tools/build/build-linux.sh release
as_user sh /src/tools/build/run-abi-callers.sh release
as_user python3 -I /src/bindings/test.py "$library"
case "$(uname -m)" in x86_64) architecture=x64 ;; aarch64) architecture=arm64 ;; *) echo "unknown architecture" >&2; exit 2 ;; esac
python3 -I /src/tools/build/package.py "linux-$architecture" "$library" /out
