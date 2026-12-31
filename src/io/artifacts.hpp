// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The leftovers a rebuild can have: the temporary file ".<name>.ag4-<token>.tmp" and the backup ".<name>.ag4-<token>.bak" of a
// ReplaceFileW (concept 6.5).  Their names, their creation and the recovery that cleans them up.

#include "io/vfs.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

enum class ArtifactKind : uint8_t { Temp, Backup };

struct Artifact {
    std::string original;  // the file name this artifact belongs to
    ArtifactKind kind;
    std::string token;
};

// ".<original>.ag4-<token>.tmp" or ".bak"; the token is 1 to 32 characters of [0-9a-f].  The name adds 26 characters to the original
// when the token has 16 digits.
std::string artifact_name(const std::string& original, ArtifactKind kind, std::string_view token);
// The inverse; nullopt if the file name is not one of ours.  The LAST ".ag4-" counts, so originals may contain it.
std::optional<Artifact> parse_artifact(std::string_view file_name);

using TokenGenerator = std::function<std::string()>;  // 16 hex digits
TokenGenerator random_tokens();                       // from std::random_device, mixed with a counter

struct TempFile {
    Path path;
    std::unique_ptr<WritableFile> file;
};
// Creates the temporary file for `directory/original_name` exclusively.  A name that exists is retried with a new token (16 times, then
// IoError); access denied or a write protected file system is DirectoryNotWritable; a name that is too long is InvalidArgument (nothing is
// created and the original is not touched).
TempFile create_temp(Vfs& vfs, const Path& directory, const std::string& original_name, const TokenGenerator& tokens = random_tokens());

struct RecoverReport {
    std::vector<std::string> removed;   // "<file name>"
    std::vector<std::string> restored;  // "<backup name> -> <original name>"
    std::vector<std::string> kept;      // "<file name>: <reason>"
};

// Decides whether a file is a usable original.  The parsers come with M2/M3; until then the default is "a regular file that is not empty".
using IntactCheck = std::function<bool(Vfs&, const Path&)>;
bool default_intact(Vfs& vfs, const Path& path);

// Cleans up one directory (concept 6.5).  Nothing is deleted that may be the only copy of a file:
//  - the original is missing and exactly one backup is intact: the backup is renamed to the original name;
//  - the original is intact: its temporary files and backups are removed;
//  - anything else is kept and reported.
// A failure of a single file becomes a "kept" line; the function does not throw for it.  Running it twice is the same as running it once.
RecoverReport recover_directory(Vfs& vfs, const Path& directory, const IntactCheck& intact = default_intact);

}  // namespace ag4
