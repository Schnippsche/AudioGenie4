# MPEG audio (MP1, MP2, MP3): how AG4 reads it, and what the real files showed

The reader is `src/formats/mpeg_reader.cpp`. This document
holds the rules that the code follows and the findings of the comparison with FFmpeg over the library (22,666 MP3 files, read only).

## The rules

- **A frame header** is valid if it has eleven sync bits, a version other than `01`, a layer other than `00`, a bit rate index other than 0 (free
  format, not supported) and 15, a sample rate index other than 3, and an emphasis other than `10`. Frame length and samples per frame are the
  formulas of ISO 11172-3 and 13818-3 (`tools/check/gen_mpeg_cases.py` writes all 3024 valid combinations for the tests).
- **The first frame** is the first position behind the leading tags where a run of at least three frames of one stream (version, layer, sample
  rate) starts, searched in the first half of the data between the tags (as AG3). A Xing, Info or VBRI frame there is a header frame: it is not
  audio, whether its numbers are used or not.
- **The end of the audio** is the end of the last frame that the walk accepts: a frame is accepted if the next frame follows at the calculated
  distance, or it is the last one, or the frame in front of it confirmed it; one damaged header between two frames is skipped. A frame that the
  data or a tag cuts is not audio. This walk is the definition of the audio range of the digest (concept 8, scheme 1);
  `tools/check/mpeg_reference.py --ranges` implements it once more in Python.
- **The number of frames** comes from a Xing/Info/VBRI header that describes the file (AG3's plausibility rules: bytes within 0.5 % for Info and
  25 % for Xing/VBRI; for Info frames times the frame length within 2 %), else from the walk when the head and the tail of the file say that the
  size does not tell (different bit rates, no frames in the last 128 KB, padding patterns of the head and the tail that differ - joined files of
  different encoders; a file without any padding is estimated, with an info diagnostic -, a rejected VBR header, or `ExactFrameScan`), else it
  is estimated from the size and marked as estimated. The duration is frames times samples per frame; the LAME delay and padding are reported
  separately.
- **Read calls:** the analysis reads blocks of 32 KiB through a cache (chosen by measurement, finding 5); the last block ends at the end of the
  file, and the search for the first run reads 16 KiB at a time, so that the head and the tail are one read each for the usual file.

## Findings

1. **The CRC of the LAME tag covers the first 190 bytes of the frame**, the CRC field counted as zero ("CRC-16 of the first 190 bytes of the Info Tag
   frame", computed when the other fields are written). AG3 summed up to the CRC field, which is the same only for MPEG 1 stereo (the field is
   byte 190); for mono and MPEG 2 the field lies earlier (byte 167 in the mono fixture), and AG3 reported such tags as damaged.
2. **The size of a Lyrics3 v2 tag counts `LYRICSBEGIN`**: the six digits are the length of `LYRICSBEGIN` and the fields, without the digits and
   `LYRICS200` (real files: `000037` for 11 + 26 bytes). The first version of `tag_extents` (and its test helper) read it without `LYRICSBEGIN`;
   the corpus found it.
3. **The comparison with FFmpeg (PyAV 17) over 22,666 files** (sample rate, channels, frames against FFmpeg's
   packets, the exact audio range against the sum of FFmpeg's packet sizes):

   | Files | Class printed by the script | What it is (looked at in the bytes) |
   |---|---|---|
   | 20,082 | equal | sample rate, channels, frames and audio bytes are the same |
   | 676 | frames estimated (FFmpeg's duration differs), FFmpeg's last packet reaches into the tags | no header: both estimate from the size; FFmpeg returns a cut frame, a Lyrics3 tag or junk in front of the ID3v1 tag as its last packet |
   | 481 | header counts its own frame (FFmpeg's duration agrees) | the Xing/Info header gives one frame more than there are audio frames; FFmpeg uses the same number |
   | 470 | frames estimated (FFmpeg's duration within one frame), FFmpeg's last packet reaches into the tags | as the 676, the estimates agree |
   | 318 | frames exact -1, FFmpeg's last packet reaches into the tags | the header is right; FFmpeg's extra packet is the Lyrics3/ID3v1 tag or a cut frame |
   | 151 | FFmpeg's last packet reaches into the tags | as above |
   | 140 | frames estimated (FFmpeg's duration differs), range bytes fewer | FFmpeg's last packet is a frame cut by the end of the file or junk behind the audio |
   | 130 | frames estimated (FFmpeg's duration within one frame) | estimates that agree within one frame |
   | 104 | FFmpeg counts the header frame as audio | junk in front of the Xing/Info frame hides it from FFmpeg |
   | 58 | range bytes fewer | FFmpeg's last packet is a frame cut by the end of the file |
   | 25 | frames estimated (FFmpeg's duration differs) | estimates that differ |
   | 22 | frames estimated (within one frame), range bytes fewer | cut last frame, estimates agree |
   | 3 | frames exact -1, range bytes fewer | header right, cut last frame |
   | 2 | AG4 refuses (-112), FFmpeg reads | more than 1 MiB that is not frames behind the audio (3 MB in one file, 1.8 MB of 2 MB in the other); FFmpeg returns the junk as packets. Decided: stays `WorkBudgetExceeded` (concept 7.1). *Re-examined 2026-10-25 after the library had grown to 29,868 files:* 5 files refuse now, the two recordings again as a second copy each (other tag, byte-identical audio and tail: the damage is in the source) and one more recording from a damaged download. In all five, frames are followed by more than 1 MiB without structure: pure zero bytes in three files (1.83 MB in two copies of one, 1.26 MB in the new one, which also starts with 249,731 bytes of mostly zeros and holds 2.8 s of frames), non-empty data in the other two (2.96 MB, no chain of frame headers; ffprobe 8.1 finds no packet behind the frames of that file, so the remark above about junk returned as packets does not hold for it). FFmpeg's durations of the zero-tail files (199 s and 192 s) come from the file size and the bit rate; decoded they are 15.8 s and 2.8 s. The owner decided again (2026-10-25) to keep refusing; skipping pure zero runs without charge to the budget and reading the frames in front with a damage warning was offered and not taken. **Superseded 2026-12-30 (owner):** the directory scan of eleven libraries showed that AG4 withheld title and artist of files that nearly all others read. The walk now ends in a gap of more than `MaxScanWithoutStructure` instead of failing: the tags and the frames in front are read, the number of frames is not exact (`samples_exact` 0), a warning names the position. `ag4_get_audio_ranges`, `ag4_audio_digest` and `ExactFrameScan` search the whole file, so the ranges do not depend on that limit; only `MaxScanBytesPerAnalysis` (16 MiB of bytes that are no frames) ends them: the first two with `WorkBudgetExceeded`, the exact scan with the same warning. All five files are read, with the durations of AG3 and TagLib (187.0 s, 15.8 s, 2.8 s) and the ranges of the Python definition; the results of the other 34,928 files of the library are unchanged. A file without a run of frames in the first MiB is still refused |
   | 1 | frames exact -1, last packet into the tags, header frame as audio | both of the above |
   | 1 | frames estimated, range bytes more | a valid frame with an empty payload at the start, followed by a run of frames: audio by Decision 3, FFmpeg skips it |
   | 1 | frames exact fewer, last packet into the tags | a damaged VBR file without a header, walked: 314 bytes inside are not frames, the last frame is cut |
   | 1 | frames exact +1 | the Info header counts its own frame; FFmpeg's duration is two frames shorter; the audio bytes agree |

   Of the 18,251 files without a usable header, whose number of frames is estimated, AG4's estimate is closer to FFmpeg's packet count than FFmpeg's
   own duration in 17,576 (equal in 166); 99 % of AG4's estimates are within 0.022 % (FFmpeg: 0.24 %).

   One file (three copies) has 1.38 MB inside the audio that are not frames while its head and its tail look
   clean: the estimate is 34 % too long, as FFmpeg's is; the walk (`ExactFrameScan`) gives the true count. The rules that decide when to walk only
   look at the head and the tail, as in AG3.
4. **Read calls of the first version** (blocks of 64 KiB, the reader's own count): 2.19 per analysis on average (median 2; concept 12: 2.5, AG3
   2.4); the 38 files that are walked need up to 104.
5. **The block size of the cache** was chosen by measurement, AG4 against AG3 3.1.0 with the same program (the read operations and bytes of the operating system, the time per file). **AG4 reads only the
   audio part so far; AG3 also parses the tags. The AG4 numbers are a lower bound until M2.3.** The aim was a block size that serves the usual
   structure of a file, not the outliers of this library: a text-only ID3v2 tag (a few KB) and the first frames fit into the head block; the tail
   block holds ID3v1, APE or Lyrics3 and the 16 KB in front of them in which the last frames are searched; a tag with a large picture needs a
   second read behind it whatever the block size.

   *Warm cache* (the files on an SSD, 64-bit release, 5 passes, two rounds in reverse order; ms per file, read calls, KB per file):

   | Group (share of the library) | AG3 | AG4 8 KiB | AG4 16 KiB | AG4 32 KiB | AG4 64 KiB |
   |---|---|---|---|---|---|
   | no ID3v2 (6 %) | 0.042 · 2.0 · 16 | 0.035 · 5.0 · 40 | 0.033 · 2.8 · 45 | 0.034 · 2.0 · 64 | 0.038 · 2.0 · 128 |
   | ID3v2 under 8 KB (75 %) | 0.048 · 2.2 · 26 | 0.044 · 7.1 · 57 | 0.040 · 4.3 · 69 | 0.039 · 2.3 · 73 | 0.045 · 2.1 · 137 |
   | ID3v2 8 to 64 KB (14 %) | 0.052 · 3.1 · 51 | 0.042 · 8.1 · 65 | 0.039 · 4.8 · 77 | 0.039 · 3.0 · 95 | 0.040 · 2.3 · 145 |
   | ID3v2 over 64 KB (4 %) | 0.093 · 3.4 · 249 | 0.044 · 8.5 · 68 | 0.039 · 4.7 · 76 | 0.041 · 3.4 · 110 | 0.045 · 3.2 · 208 |

   *Cold cache* (600 MP3 files of a SATA disk in a USB 3 case, the cache emptied before every run by reading 40 GB of another disk; ms per file,
   two rounds): AG3 26.0 (its first run, 59.8, was the first access to the disk after it had been idle and is not counted); AG4 8 KiB 27.1 and 24.9,
   16 KiB 28.1 and 28.6, 32 KiB 26.9 and 26.8, 64 KiB 27.5 and 27.5. On a cold disk the time is the head movements (about three per file: the file
   record, the head, the tail), not the number of calls or bytes; 16 KiB was the slowest in both rounds, 32 KiB the most even.

   **Decision (owner, 2026-10-09): 32 KiB.** It is within 5 % of the best time in every group with a warm cache, the most even on a cold disk, and
   needs half the calls of 16 KiB, which counts on a network drive where every call is a round trip (not measured). 64 KiB copies too many bytes.
   Repeated with the tags parsed (M2.3, `id3v2.md` finding 5): 32 KiB is still the fastest for the tags under 8 KB (three quarters of the
   library) and within 5 % of the best size in the other groups; cold, all sizes are within the spread of two rounds. It stays 32 KiB.
6. **The audio digest over 22,666 files**: the digest of AG4 (`ag4_mpeg_dump --digest`, the exact
   audio ranges) against the Python definition (`tools/check/mpeg_reference.py --digest`: its own walk, sharing no code with the library, hashed
   with hashlib, MD5 and SHA-256) and against the MD5 of the data of FFmpeg's packets (PyAV 17):

   | Files | Class printed by the script | What it is (looked at in the bytes) |
   |---|---|---|
   | 20,719 | equal to the Python definition and to FFmpeg's packets | the same audio bytes in all three |
   | 1,945 | equal to the Python definition, FFmpeg's packets differ | all looked at by packet position: 1,838 FFmpeg returns a last packet behind the exact end (the frame the tags cut, or the data behind the audio, as in finding 3); 104 FFmpeg returns the Xing/Info frame as a packet; 1 both; 2 FFmpeg drops a first frame whose side information is all zero (a valid frame by the definition, which AG4 and the Python definition count) |
   | 2 | not read by AG4 | the two files of finding 3 whose work budget is exceeded |

   AG4 and the Python definition agree on every file AG4 reads. The first run found 5 files where they did not: a Lyrics3 v2 tag written over
   the end of the last frame (`...LYRICS200` in front of the ID3v1 tag). AG4 was right; the Python definition knew only ID3v1 and APE at the end
   and walked the cut frame. It knows Lyrics3 now, and the reference test of the exact ranges has the case (`lyrics3_over_the_last_frame`,
   which fails with the old definition). The first run also counted 26 files as different from FFmpeg because PyAV could not read their tags
   (Latin-1 bytes read as UTF-8); the script opens them with `metadata_errors="ignore"`.
7. **The throughput of the digest** (M2.4; AMD Ryzen 7 7700, 64-bit release, the concept's target MD5 >= 700 MB/s per core). With a warm
   cache, 600 files of the library (2,878 MB of audio), only a second `ag4_audio_digest` on the same handle timed (the ranges computed before),
   best of five:

   | | MD5 | SHA-256 | XXH3-128 |
   |---|---|---|---|
   | the hash alone, 1 MiB in memory (the `[benchmark]` test) | 749 MB/s, now 870 MB/s | 393 MB/s | 44,800 MB/s |
   | the digest through the API | 631 MB/s, now **719 MB/s** | 365 MB/s | 4,600 MB/s |

   The parts, measured alone over the same files: reading them in 1 MiB blocks 0.27 s, opening them twice (the identity checks) 0.06 s, the
   hash about 3.3 s; the rest of the difference to the hash alone is the cost per call (about 1 ms: reopen, content sample). OpenSSL's MD5
   (Python's `hashlib`) reaches 1,113 MB/s on the same machine. The MD5 block function was made faster: the 64 steps written out with the
   RFC's constants as immediates, F and I in forms with two operations after `b`, G as the sum of its disjoint parts, the words loaded with one
   load each (749 to 870 MB/s).

   **Reading and hashing overlapped** (the concept said "two reads in flight"): the calling thread read the next block while a second thread
   hashed the last one (the callbacks stay on the calling thread). It gained nothing: warm 690 MB/s with it, 689 without. Cold, from the USB
   disk E: (groups of 200 files read nowhere before, two rounds in reverse order): reading the files with Python 66.9 and 66.7 MB/s; the digest
   with the second thread 64.8 and 62.6 MB/s, without it 63.8 and 64.5 MB/s, the opening about 40 ms per file. The disk is the limit, ten
   times slower than MD5, and a file without exact ranges is read once by the walk over the frames before it is hashed from the cache.
   **Decision (owner, 2026-10-10):** the digest reads its blocks one after the other; the faster MD5 stays.

## Not covered yet

The tags are read since M2.3 (`id3v2.md`, `ape.md`, `id3v1-lyrics3.md`); not covered: free-format streams (bit rate index 0), MPEG 2.5 Layer I and II as real files (the tables accept them; no such file is
in the library), and files with mixed streams (a change of the sample rate in the middle ends the audio at the change).
