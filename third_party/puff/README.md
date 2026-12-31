# puff

`puff.c` and `puff.h` are Mark Adler's inflate, version 2.3 (21 Jan 2013), from `contrib/puff` of zlib 1.3.1
(`https://github.com/madler/zlib/tree/v1.3.1/contrib/puff`), unchanged; the licence is the zlib licence in `puff.h`.

AG3 had the same version; the only difference to AG3's copy is a comment (zlib fixed the words "as as" in it). AG4 uses it for the compressed
frames of ID3v2 tags through `src/tags/inflate.cpp`, which checks the zlib header and the Adler-32 checksum (RFC 1950) and limits the output.
The file is built without the warnings of the project (it is not our code to change).
