# SPDX-License-Identifier: LGPL-2.1-or-later
# Big-endian Linux for the tests: Ubuntu 24.04 on s390x (run under QEMU on x64), gcc 13 as the CI's Linux jobs.
# Built by tools/build/build-docker.bat; the digest is the multi-architecture index of ubuntu:24.04 (looked up 2026-11-06).
# The tests run as the image's user `ubuntu`, not as root: root may write a read-only file, and the tests of AG4_READ_ONLY_FILE expect a
# user who may not (owner, 2026-11-06, F1).  /build belongs to that user, so a new named volume mounted there does too.
FROM --platform=linux/s390x ubuntu:24.04@sha256:fe81560990fae86dc4743202b2cb4d3df98d0bcf949173cecef15ce1127ef852
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends cmake ninja-build g++ python3 \
 && rm -rf /var/lib/apt/lists/* \
 && mkdir /build && chown ubuntu:ubuntu /build
USER ubuntu
