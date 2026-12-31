# SPDX-License-Identifier: LGPL-2.1-or-later
"""Extracts the XXH3-128 sanity vectors with seed 0 from xxHash's tests/sanity_test_vectors.h (of the release in third_party/xxhash) into
tests/data/xxh3_128_vectors.inc: {length, high 64 bits, low 64 bits} of the hash of the first `length` bytes of the sanity buffer, which
tests/test_hashes.cpp fills as xxHash's tests/sanity_test.c does (byte i = top byte of PRIME32 * PRIME64^i).  Run once when the release
changes; the result is committed.

Usage: python -I gen_xxh3_cases.py <sanity_test_vectors.h> <out.inc>
"""
import re
import sys


def main():
    text = open(sys.argv[1], encoding="utf-8").read()
    start = text.index("XSUM_XXH128_testdata[] = {")
    end = text.index("};", start)
    rows = re.findall(r"\{\s*(\d+),\s*0x([0-9A-F]+)ULL,\s*\{\s*0x([0-9A-F]+)ULL,\s*0x([0-9A-F]+)ULL\s*\}\s*\}", text[start:end])
    lines = ["// From xxHash 0.8.3 tests/sanity_test_vectors.h (XSUM_XXH128_testdata, seed 0): length, high 64 bits, low 64 bits."]
    for length, seed, low, high in rows:
        if int(seed, 16) == 0:
            lines.append("{%s, 0x%sull, 0x%sull}," % (length, high, low))
    with open(sys.argv[2], "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("%d vectors" % (len(lines) - 1))


if __name__ == "__main__":
    main()
