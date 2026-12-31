# Performance

How fast AG4 opens, scans and saves files. The comparison with other libraries is in the [README](../README.md#performance).

All numbers were measured with 64-bit release builds on one machine: AMD Ryzen 7 7700 (8 cores, 16 hardware threads), Windows 11, an NVMe disk. *Warm* means that the
files were in the cache of the operating system, *cold* that they were not. Other machines and other files give other numbers; the relations between the rows matter more
than the absolute values.

## Scanning many files

`ag4_batch_analyze` over 22,666 MP3 files, warm, in calls of 1,000 paths, best of three:

| `BatchThreads` | Files per second | Times one thread |
|---|---:|---:|
| 1 | 8,153 | 1.0 |
| 2 | 12,333 | 1.5 |
| 4 | 23,074 | 2.8 |
| 8 | 39,904 | 4.9 |
| 16 | 50,986 | 6.3 |

Eight separate processes with one thread each take as long as one process with eight threads: the limit is the system (opening, reading and closing files), not a lock in
the library.

### Slow disks and network shares

Files per second, cold:

| `BatchThreads` | USB hard disk | USB SSD | Network share (SMB, NAS with a hard disk) |
|---|---:|---:|---:|
| 1 | 24 | 667 | 25 |
| 4 | 21 | 1,695 | 31 |
| 8 | 24 | 2,159 | 35 |
| 16 | 24 | 2,548 | 36 |
| 32 | 23 | 2,893 | 38 |
| 64 | - | 3,069 | 41 |

- A single hard disk does one thing at a time: more threads neither help nor harm.
- An SSD serves many requests at once and gains up to 64 threads.
- On a network share more threads overlap the round trips.

The default, `BatchThreads` 0, is the number of cores. More can pay off on an SSD or a share.

## Saving

`ag4_save_changes` of a title in an MP3 file, in seconds. *Rebuild* writes a new file and checks it completely (`Verify = Full`); the last column is a plain copy of the same file.

| Disk | File | In place | Rebuild | Plain copy |
|---|---|---:|---:|---:|
| NVMe | 5 MB | 0.005 | 0.012 | 0.003 |
| NVMe | 526 MB | 0.23 | 0.47 | 0.17 |
| USB hard disk | 5 MB | 0.14 | 0.31 | 0.13 |
| USB hard disk | 526 MB | 0.63 | 11.2 | 10.0 |

- **In place costs the tag, not the file.** About half of the time for the big file is the walk over all frames that proves which bytes are audio; a second save of the
  same handle does without it.
- **A rebuild costs the file.** It is needed only when the new tags do not fit into the free space of the old ones.
- Every save is synced to the disk (`SyncToDisk`), which is most of the time for a small file on a slow disk.

## The audio digest

MD5 through the API reads and hashes about 720 MB per second from the cache; from a slow disk the disk is the limit.

## Memory

An open handle to an MP3 file keeps about 7 KB (median) and needs about 100 KB while it is opened. Text values are kept in the handle; pictures and other binary values are
read from the file when they are asked for. `MaxMemoryPerHandle` (512 MiB by default) bounds both; a file that would need more is refused with `AG4_LIMIT_EXCEEDED`.
`tools/check/memory_peak.cpp` measures it.
