# xxHash

`xxhash.h` and `LICENSE` are xxHash 0.8.3 by Yann Collet (`https://github.com/Cyan4973/xxHash/tree/v0.8.3`), unchanged; the licence is the
BSD 2-Clause licence in `LICENSE` and in the header. AG4 uses XXH3-128 for the audio digest (`DigestAlgorithm` `XxHash3_128`, concept 8) through
`src/digest/xxh3.cpp`, which compiles the header once with `XXH_INLINE_ALL`. The 128-bit value is given in the canonical byte order of
`XXH128_canonicalFromHash` (the high 64 bits first, big-endian), as `xxhsum` prints it.

The tests check it against the sanity test vectors of the same release (`tests/sanity_test_vectors.h`, the entries of `XSUM_XXH128_testdata`
with seed 0), extracted into `tests/data/xxh3_128_vectors.inc` by `tools/check/gen_xxh3_cases.py`. The file is built without the warnings of
the project (it is not our code to change).
