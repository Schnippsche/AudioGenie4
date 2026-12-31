// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The executor of a save (concept 6.3 to 6.6, M3): carries out a verified WritePlan on a file, in place or as a rebuild, checks the result with the
// normal reader and gives the model and the identity of the written file.  One executor serves every format: the planners decide WHAT the new
// file is, the executor only HOW it reaches the disk.  Everything goes through the Vfs (src/io/vfs.hpp), so that the fault and crash sweeps
// (concept 6.7) reach every call; the executor keeps no state between calls (the token source of the temporary names is passed in).

#include "config/values.hpp"
#include "core/enums.hpp"
#include "io/artifacts.hpp"
#include "io/identity.hpp"
#include "io/vfs.hpp"
#include "model/model.hpp"
#include "write/plan.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ag4 {

class CallContext;

// What a save did; the values are those of AG4_SAVE_NONE, AG4_SAVE_IN_PLACE and AG4_SAVE_REBUILD of the C API (Task 8).
enum class SaveKind : uint8_t { None = 0, InPlace = 1, Rebuild = 2 };

struct SaveReport {
    SaveKind kind = SaveKind::None;
    // The strategy actually used, as a WriteStrategy value: InPlaceOnly for an in-place write, AlwaysRebuild for a rebuild, Auto when nothing was
    // written (kind None).  `kind` says the same in the words of the C API.
    WriteStrategy strategy = WriteStrategy::Auto;
    uint64_t bytes_written = 0;   // in place: the bytes of the Emit steps; rebuild: the size of the new file; nothing written: 0
    std::vector<std::string> warnings;   // the plan's, then what the Vfs could not keep (copy_metadata), then the executor's own
    std::vector<std::string> infos;      // the plan's, then the executor's own (the save worked on the target of a symbolic link)
};

struct ExecutorOptions {
    // The tokens of the temporary names ".<name>.ag4-<16 hex>.tmp" (concept 6.5).  Empty: random_tokens() (production); the tests and the sweeps
    // pass a fixed sequence so that every run makes the same calls.
    TokenGenerator tokens;
    // Replace with a backup name ".<name>.ag4-<token>.bak" (the ReplaceFileW form of Vfs::replace).  No platform needs it: ReplaceFileW and the
    // POSIX rename replace without one.  For the sweeps of the incomplete replacement (Task 7).
    bool use_backup = false;
};

// Carries out `plan` on the file `path` (concept 6.3 and 6.4).  The order:
//   1. verify_plan(plan, old_model, exact_audio, config.limits()) - always, before anything else: the executor never runs an unverified plan
//      (Failure(Internal) for a plan that loses a byte or touches the audio, Failure(LimitExceeded)).  For an MP4 file also verify_mp4_positions, on the
//      locked original and before the first byte is written.  A plan that claims InPlace without being
//      in-place capable is Failure(Internal).  `exact_audio` must be the exact audio ranges of the original (ranges_to_protect: for an MP4 file
//      without sound the payloads of its `mdat` boxes).
//   2. A plan of Copy steps only writes nothing: no Vfs call at all; kind None, model_out = old_model, identity_out = recorded.  (A plan that
//      only removes bytes has changed_bytes() == 0 but changes the file: it is written.)
//   3. The identity of the file at `path` (Vfs::open_read and its opened_stat) against `recorded`: Failure(FileChanged) - also for a file that is
//      gone.  plan.old_size must be the recorded size (Failure(Internal) otherwise).
//   4. precheck_inplace or precheck_rebuild (AllowBreakingHardLinks): NotFound, NotRegularFile, ReadOnlyFile, HardLinked (rebuild only).
//   5. The claim in the write registry (LockTimeoutMs): Failure(Locked).
//   6. The operating system lock: Vfs::open_readwrite on the target, held until the end (also during the rebuild and its replacement); Locked or
//      SharingViolation if another writer holds it.  The identity is checked again on the locked handle (concept 4.3).
//   7. plan.mode decides (never the configuration): InPlace or Rebuild.
//      In place (concept 6.4): the original bytes of every Emit region are read into memory; the payloads are written first (an ID3v2 tag from
//      byte 10 on, any other region whole), the 10-byte ID3v2 headers last; sync (SyncToDisk); the regions are read back and the file is parsed
//      and compared.  On any failure the original bytes are written back (payloads first, headers last) and synced, then Failure(WriteFailed)
//      for an I/O failure or Failure(VerificationFailed); the message says whether the restore succeeded.
//      Rebuild (concept 6.3): the temporary file ".<name>.ag4-<token>.tmp" in the directory of the target (create_temp: DirectoryNotWritable,
//      InvalidArgument for a name too long); the steps written (Copy in CopyBlockSize blocks read from the locked original, the audio of the
//      original hashed while it is copied); the new file synced always; verified; closed; copy_metadata (KeepModificationTime; what cannot be
//      kept is a warning); Vfs::replace; the lock released; sync_directory when SyncToDisk (a failure there is a warning: the new file is in
//      place).  Any failure before the replacement removes the temporary file and leaves the original untouched.  A failed replacement
//      removes the temporary file too, except after an incomplete replacement whose backup could not be renamed back (the recovery of concept
//      6.5 sorts that out); with a backup name the original is renamed back at once, and the failure stays ReplaceIncomplete.
//   Verification (Verify): the written file is parsed with the normal reader (read_model); container and codec and the audio properties must
//   equal those of old_model (without the encoder delay and padding when plan.gapless_changed).  Full: the exact audio ranges of the new file must be those of the original moved by the plan, the audio digest
//   (XXH3-128) of the new file's audio ranges must equal that of the original's, and every byte of the new file must be the plan's (the hash of
//   the whole file against the hash of the bytes written; in place: the Emit regions read back).  Structure: the start of the audio and the Emit
//   regions read back, no other audio read.  A difference is Failure(VerificationFailed).
//   Cancellation (context.progress, Failure(Cancelled)): rebuild: before the temporary file is created, after every copied block, before the
//   sync, during the verification and as the last thing before the replacement - never after it; in place: once before the first write.  A
//   cancelled save leaves the original byte-identical and no temporary file.
// After success model_out is the model of the written file (parsed for the verification, IDs from 1) and identity_out its identity, recorded from
// the file at its name after the lock is gone; if that file is not the one written (size or content sample differ) or cannot be read, identity_out
// is an empty Identity, which matches no file, so that the next reopen of the handle gives FileChanged, and a warning says why.  On a failure
// model_out and identity_out are untouched, the registry claim and the lock are released.
SaveReport execute_save(Vfs& vfs, const Path& path, const Identity& recorded, const FileModel& old_model, const AudioRanges& exact_audio,
                        const WritePlan& plan, const ConfigValues& config, CallContext& context, FileModel& model_out, Identity& identity_out,
                        const ExecutorOptions& options = {});

}  // namespace ag4
