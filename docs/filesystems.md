# File systems: what AG4 observed

Measured on 2026-10-08 with the tests tagged `[fs]` (`tools\build\test-matrix.bat`, `tools/build/test-matrix.sh`). Windows 11 (build 26200), MSVC x64 and x86;
Ubuntu 26.04 in WSL2 (kernel 6.6.87.2), g++ 15.2. Every line below comes from a `[finding]` line of the tests or from an assertion of
the conformance suite (`tests/vfs_conformance.hpp`); nothing is assumed.

## Tested

| | NTFS | FAT32 (USB stick) | exFAT (the same stick) | ext4 | tmpfs | 9p (NTFS drive seen from WSL) |
|---|---|---|---|---|---|---|
| where | `C:` (temp), `D:` | `F:` | `F:` | WSL home directory | `/dev/shm` (and `/tmp` in this WSL) | `/mnt/d` |
| `Vfs` conformance suite | passes | passes | passes | passes | passes | passes |
| write lock (`holds_lock`) | held | held | held | held | held | held |
| lock refuses a second process | yes | yes | yes | yes | yes | yes |
| names | case-insensitive | case-insensitive | case-insensitive | case-sensitive | case-sensitive | case-insensitive |
| modification time granularity | finer than 100 ms | **2 s, rounded up** (access time: date only) | **2 s, rounded up** (creation time keeps 10 ms) | finer than 100 ms | finer than 100 ms | finer than 100 ms |
| change time = modification time | yes | **no: there is no change time** (the value is 0) | **no: there is no change time** (the value is 0) | yes | yes | yes |
| modification time can be set | yes | yes | yes | yes | yes | **no** (`Operation not permitted`) |
| resize a file to 4 GiB | Ok | **`DiskFull`** | Ok, but **closing the handle takes minutes** (about 11 MiB/s on this stick, see 9) | Ok | Ok | Ok |
| directory sync | Ok | Ok | Ok | Ok | Ok | Ok |
| removed file that is still open | name gone at once (POSIX delete semantics) | **name stays reserved**, a new file with that name gets `AccessDenied` until the last handle is closed | **name stays reserved** (`AccessDenied`) | (POSIX: name gone at once; not part of the Windows-only test) | (same) | (same) |

## Not tested (no way to get one on this machine yet)

SMB and NFS, network and FUSE file systems. XFS, btrfs, ReFS, the Linux drivers for FAT32 and exFAT, and APFS, HFS+, exFAT and FAT32 of macOS were
measured on the hosted runners (below, findings 19 to 26); Linux ARM64, Windows ARM64 and macOS (arm64 and Intel) ran the tests too.

## Findings and what was decided

1. **The write lock works everywhere that was tried**, also on FAT32 (share mode) and on the 9p mount (open file description lock); the
   test with a second process (`ag4_lockprobe`) confirms it on all five. A file system without lock support would give `holds_lock() ==
   false` and the identity check of concept 4.4 would have to protect (decision 3 of the plan); none of the tested ones is like that.
2. **FAT32 has no change time** (`ChangeTime` is 0, see 10) and a 2 second resolution of the modification time. Change
   detection therefore rests on size, the (coarse) modification time and the content sample of 16 KiB at each end. The matrix test
   `change detection on every file system` shows that a same-size rewrite with a restored modification time is still detected (as
   "change time" or "content"). By construction (not measured) a rewrite of the middle of a
   file larger than 32 KiB with the same size and a restored modification time escapes the sample on any file system without a usable
   change time; this is the known limit of concept 4.4 and cannot be improved without reading the whole file.
3. **FAT32 cannot hold 4 GiB**, and Windows reports it as `ERROR_DISK_FULL` (112), the same code as a full disk. AG4 therefore returns
   `DiskFull` for it; the status `ValueTooLarge` is used where the file system says "file too large" (`ERROR_FILE_TOO_LARGE` 223, `EFBIG`).
4. **FAT32 defers the deletion of a file that is still open elsewhere** and keeps the name reserved. Temporary names are random
   (`.<name>.ag4-<random>.tmp`), so a new temporary file never needs a name that is pending deletion; the recovery (M1.7b) must not assume
   that `remove()` makes a name reusable at once on FAT.
5. **The 9p mount does not allow setting the modification time.** Tests that restore a time stamp report it and go on. A tagger that
   keeps the modification time (`KeepModificationTime`) cannot do so on such a mount; the option then reports a diagnostic instead of
   failing the save (to be done with the metadata handling in M1.7b).
6. **NTFS gives POSIX delete semantics** for `remove()` (`FILE_DISPOSITION_FLAG_POSIX_SEMANTICS`): the name is free at once even if a
   scanner or player has the file open.
7. **A path longer than 260 characters** needs the `\\?\` prefix also for removal. The library adds it (concept 7.3); test helpers that
   remove directory trees must do the same, which they now do (`testsupport::remove_tree`). Before this was fixed, the long-path test of
   M1.4 had left 120 directories in the temp directory.
8. **A device name with an extension** (`nul.txt`) is an ordinary file name on Windows 11 build 26200 and a device on older versions
   (plan M1.4, decision 5).
9. **exFAT: extending a file is cheap to ask for and expensive to close.** Measured with a small script on the stick
   (`SetLength` on a new file, then `Close`): 16 MiB 15 ms and 1.4 s, 256 MiB 11 ms and 23 s, 1 GiB 11 ms and 90 s. `SetLength` returns at
   once; the zeros of the new range are written when the handle is closed, at about 11 MiB/s here. On NTFS the same steps take 0 ms for
   4 GiB (sparse). That is why the first run on the stick took 12.5 minutes (4 GiB twice, x64 and x86). The 4 GiB probe is therefore
   no longer run on exFAT (the finding says "not tried") and prints its duration on every other file system. For AG4 this means: never
   extend a file ahead of the data by `truncate`; write the bytes that are needed, in order (M1.7b).
10. **exFAT keeps no change time and rounds the write time up to 2 seconds.** Probed through `GetFileInformationByHandleEx`: the change
    time is 0 (the year 1601) on every file, the creation time keeps its 10 ms, but the write time and the access time are rounded **up**
    to the next even second (a time set to `10:00:01.370` reads back as `10:00:02.000`, `10:00:02.370` as `10:00:04.000`, `10:00:03.0001` as
    `10:00:04.000`; files written at `:25.9` carried `:26.000`). So the write time can lie up to 2 seconds in the future, a restored time
    stamp reads back different from the value that was set, and the change time gives no protection: `identity.cpp` compares the two zeros
    as equal. Change detection rests on size, the coarse write time and the content sample. The same probes on the stick formatted as
    FAT32 gave the same results: write time rounded up to the even second (the same four values as above), change time 0, creation time
    with 10 ms, and the access time is a date only (it reads as midnight). Closing a handle after `SetLength` also zero-fills there
    (16 MiB: 23 ms and 1.8 s, 256 MiB: 118 ms and 22.8 s), so finding 9 holds for FAT32 as well, where a 4 GiB file does not fit anyway.

11. **Replacing a file that another program has open: `ReplaceFileW` and the rename with POSIX semantics behave the same.** Measured on
    NTFS (`C:` and `D:`) with six holder states (`tests/test_replace_facts.cpp`, the original opened by a second handle; "unchanged" means
    the original had its old content afterwards):

    | holder opens the original with | `ReplaceFileW` | rename with `FILE_RENAME_FLAG_POSIX_SEMANTICS` | `MoveFileEx` (replace) |
    |---|---|---|---|
    | read, share read | error 32, unchanged | error 32, unchanged | error 5, unchanged |
    | read, share read+write | error 32, unchanged | error 32, unchanged | error 5, unchanged |
    | read, share read+write+delete | **ok** | **ok** | error 5, unchanged |
    | read+write, share read+write+delete | **ok** | **ok** | error 5, unchanged |
    | read, share all, memory mapped | **ok** | **ok** | error 5, unchanged |
    | read, share read+write, memory mapped | error 32, unchanged | error 32, unchanged | error 5, unchanged |

    Both operations succeed exactly when the holder shares `FILE_SHARE_DELETE`, also with a memory-mapped view, and both fail with 32
    (`ERROR_SHARING_VIOLATION`) otherwise; the original was never damaged. There is **no state among these in which `ReplaceFileW` fails and
    the POSIX rename succeeds**, so the fallback of concept 6.3 step 7 would never run; it is not built (plan M1.7b, Task 4 skipped). Not
    covered: a failure of `ReplaceFileW` for other reasons (a read-only attribute, an ACL that denies delete, `ERROR_UNABLE_TO_REMOVE_REPLACED`
    after a half done replace) - those are handled by the state classification of M1.7a. On FAT32 the POSIX rename is refused with error 87
    (`ERROR_INVALID_PARAMETER`) in every state, `ReplaceFileW` behaves as on NTFS. `MoveFileEx` with `MOVEFILE_REPLACE_EXISTING` fails with
    error 5 whenever the target is open, even when it shares delete, so it is no alternative. A player that does not share delete (the
    usual case) makes the save fail with `SharingViolation`, with the original unchanged, and nothing in Win32 changes that.
12. **What a new file can keep (POSIX roots), measured by `chmod`, `setxattr`, `chown` and `utimensat` on a second file:** ext4 and tmpfs keep
    everything (mode 0640 reads back, user xattr accepted, chown to the own owner accepted, modification time set to the nanosecond). On the
    9p mount of `D:` the mode cannot be changed (`chmod` is refused and the mode reads 0777), `chown` is refused, setting the modification time
    is refused (`Operation not permitted`, the time stays the current one), and a user xattr was accepted. So `copy_metadata` on 9p can keep
    nothing but extended attributes; mode, owner and time become diagnostics.
13. **The suffix of the temporary name and the 255 character limit.** The file name limit is 255 on NTFS, FAT32, ext4, tmpfs and 9p (a name
    of 255 characters can be created everywhere; on Linux the limit counts UTF-8 bytes, on Windows UTF-16 units). With the 26 characters of
    `.` + name + `.ag4-` + 16 hex digits + `.tmp` a name of 200 characters still has a temporary name and one of 230 has not on every root, as
    255 - 26 = 229 predicts; the exact edge was not probed. A name above 229 bytes (Linux) or units (Windows) cannot be rebuilt; the save
    fails with `InvalidArgument` before anything is written (plan M1.7b, decision 6).

14. **Hard links** can be created on NTFS, ext4, tmpfs and the 9p mount, not on FAT32 (`ERROR_INVALID_FUNCTION`) and not on exFAT
    (the same error). `facts().link_count` reports them on every file system that has them, and
    `precheck_rebuild` refuses a rebuild of such a file with `HardLinked` unless `AllowBreakingHardLinks` is set (plan M1.7b, Task 5).
15. **Symbolic links** can be created on ext4, tmpfs and the 9p mount. **On Windows the process needs the right to create them** (on the
    test machine the creation fails on NTFS with "Dem Client fehlt ein erforderliches Recht"; whether developer mode or an elevated process
    would allow it was not tried), so the rules for a save through a
    link are tested on Linux only; the Windows code (`GetFinalPathNameByHandleW`, reparse tag `IO_REPARSE_TAG_SYMLINK`) is exercised for
    plain files and by the conformance suite, not for a real link. FAT32 and exFAT have no symbolic links.
16. **Read-only files and unwritable directories:** the read-only attribute works on NTFS and FAT32 (`ReadOnlyFile`). On ext4 and tmpfs the
    permissions are enforced (`access(W_OK)`), and a temporary file in a directory without write permission is `DirectoryNotWritable`. The
    9p mount ignores `chmod` (finding 12), so neither case can be made there and the tests record that. The Windows case "directory not
    writable" (an ACL that denies creating files) was not tested (plan M1.7b, decision 8).

17. **Fault sweeps on the real file systems** (`tests/test_real_sweeps.cpp`): the toy rebuild (7 calls, 18 cases), the rebuild with a backup
    name and the in place write survive an error, a short write, a short read and an incomplete replace at every call on NTFS, FAT32, ext4,
    tmpfs and 9p: afterwards the original or the complete new file is there and no file is left behind. **What this does not show:** a crash
    (the process cannot be stopped between two calls, so a missing `sync` before the replacement is not found here; that is what the
    crash sweeps on `SimFs` and, later, `dm-log-writes` on a Linux runner are for), and the sweeps use the toy writers, not the executor
    of M3.

18. **exFAT with the M1.7b tests** (the stick formatted as exFAT, x64 debug, all `[fs]` tests, 15 seconds without the 4 GiB probe): everything
    passes. The behavior is that of FAT32 in every respect these tests look at: `ReplaceFileW` behaves as on NTFS in the six holder states
    (finding 11) while the rename with POSIX semantics is refused in every state with error 87; no hard links, no symbolic links, no ACLs, no data
    streams (`copy_metadata` has nothing to copy and says nothing); the longest name that still has a temporary name is between 200 and 229
    here too; the toy rebuild sweep has the same 7 calls and 18 cases and passes. Not run on exFAT: x86, and the Linux side (WSL cannot mount
    the stick).

19. **XFS and btrfs behave like ext4 in everything the tests look at** (measured by the `linux file systems` job of the CI, run 37816490236, loop
    devices of 512 MiB on `ubuntu-24.04`, kernel 6.17): the write lock is held, names are case-sensitive, the modification time has nanoseconds, a file
    can be resized to 4 GiB at once (sparse), directory sync works, mode, extended attributes, owner and modification time can be kept, hard links and
    symbolic links work, the longest name that still has a temporary name is between 200 and 229. All 25 test cases pass on both (148 assertions).
20. **The Linux kernel drivers for FAT32 and exFAT differ from the Windows drivers.** On **vfat** (mounted with `uid`, `gid`, `umask`, `shortname=mixed`,
    `utf8`): the modification time has a 2 second step like on Windows, but the change time equals the modification time (no separate field); a file of
    4 GiB gives `ValueTooLarge` (`EFBIG`), where Windows says `DiskFull` (this is why `EFBIG` maps to `ValueTooLarge`, finding 3); `chmod` is accepted but
    the mode that reads back is the one of the mount options (0755, not 0640), extended attributes are not supported (`Operation not supported`), hard
    links and symbolic links are refused (`Operation not permitted`), names are case-insensitive. On **exFAT** (kernel driver from
    `linux-modules-extra`, mounted with `uid`, `gid`, `umask`): the modification time is **finer than 100 ms** (it reads back `120000000` ns for a time
    that was set to `123000000`: 10 ms steps), **not** rounded up to 2 seconds as the Windows driver does (finding 10); everything else as on vfat.
    The 4 GiB probe was not tried on exFAT. All 25 test cases pass on both (121 and 123 assertions).
21. **ReFS** (a 4096 MiB virtual disk formatted by diskpart on `windows-2025`): the write lock is held, a removed file that is still open frees its name
    **at once** (like NTFS: POSIX delete semantics, finding 6; FAT32 and exFAT do not), the modification time is finer than 100 ms, the change time
    equals the modification time, hard links and symbolic links work (the runner may create symbolic links), ACLs and data streams are there (the
    "no ACL" and "no data streams" notes did not appear), names are case-insensitive, a 4 GiB file does not fit on the 4 GiB disk (`DiskFull`, the disk
    is the limit here, not ReFS). All 26 test cases pass (201 assertions).
22. **FAT32 and exFAT on the Windows runner** show exactly what the stick showed (findings 4 and 10): the removed-but-open name stays reserved
    (`AccessDenied`), the write time is rounded up to 2 seconds, the change time is 0, no hard links, no symbolic links, no ACLs, no streams. All 26 test
    cases pass (183 and 181 assertions). The sweeps of the toy writers (7 calls, 18 cases) pass on all eight file systems.

23. **APFS** (the disk of the `macos-15` runner, default setup): the write lock (`flock`) is held, the modification time is finer than 100 ms, the change
    time equals the modification time, **names are case-insensitive** (the default of macOS, `names are case-insensitive`), a file of 4 GiB can be resized
    at once, hard links and symbolic links work, mode, extended attributes, owner and time can be kept. 25 test cases pass (149 assertions).
24. **HFS+ and the exFAT and FAT32 drivers of macOS store file names decomposed (NFD).** A file made as `Künstler - Ünïcode` (precomposed) is listed as
    `Ku` + U+0308 `nstler ...`: the bytes differ, the characters look the same. `exists`, `open` and `remove` find the file with either spelling
    (the file system normalises on lookup); only `list()` returns what is stored. APFS keeps the bytes (it is normalisation-insensitive, not normalising).
    The consequence for the library is that a name that comes from `list()` must be used as it is, and that two names must not be compared as bytes
    when they come from different sources (the comparison for the scanner is an M2 question). Also: **APFS and HFS+ refuse a file name that is not valid
    UTF-8** (`EILSEQ` when it is created), so there is nothing to open there; the test for such a name is skipped on macOS.
25. **HFS+** keeps the modification time to **1 second**, the change time equals the modification time, a 4 GiB file does not fit on the 128 MiB image
    (`DiskFull`, the image is the limit), hard links and symbolic links work. **exFAT and FAT32 of macOS**: the mode reads back 0700 (the mount's
    mask) although `chmod` reports success, the mode cannot make a file read-only, hard links are not supported (`Operation not supported`),
    **symbolic links are available** (unlike the Linux and Windows drivers), a user extended attribute can be set, the modification time is finer than 100 ms on exFAT (10 ms steps, like the Linux driver) and 2 s on FAT32.
    A 4 GiB file gives `ValueTooLarge` on FAT32. 25 test cases pass on each (149 and 139 assertions).
26. **On FAT32 under macOS the file id follows the first cluster:** after a file is rewritten with the same size and the same modification time, the file id
    (`st_ino`) is another one, because rewriting allocates new clusters. The identity check therefore finds such a change as "file identity" before the
    time or the sample could. That is a detection (and the property "never undetected" holds), but it also means that on this file system the file id of
    an unchanged name is **not** stable across a rewrite by another program, so "same file id" must not be used as proof that the content is the same.

## How to repeat

```
tools\build\build.bat x64 debug
tools\build\test-matrix.bat x64 %TEMP% D:/ag4-roots F:/ag4-roots
tools\build\build-wsl.bat debug
wsl -d Ubuntu -- bash <script that calls tools/build/test-matrix.sh with the roots separated by ;>
```

The tests create `ag4-test-<unique>` directories below each root and remove them; the roots themselves must exist or can be created.
