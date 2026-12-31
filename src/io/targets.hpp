// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What a save may do with a name, before anything is written (concept 6.2 step 5 and 6.6): links, read-only files, the target of a
// symbolic link.

#include "io/vfs.hpp"

#include <string>

namespace ag4 {

struct PrecheckOptions {
    bool allow_breaking_hard_links = false;  // the AllowBreakingHardLinks option
};

struct SaveTarget {
    Path path;                   // the file that is written: the target of the link if the name is a link
    Path directory;              // its directory; the temporary file and the replacement work here
    std::string name;            // the file name of `path`
    bool followed_link = false;  // the name given is itself a symbolic link: for the Diagnostics "the save works on the target of a link"
};

// For a REBUILD.  The save works on the target of a symbolic link (the link stays a link) and its temporary file lives in the directory of
// the target.  NotFound (also a link that leads nowhere), NotRegularFile (a directory), ReadOnlyFile, HardLinked (more than one name and
// AllowBreakingHardLinks is not set: a rebuild would give this name a new file while the other names keep the old one).
SaveTarget precheck_rebuild(Vfs& vfs, const Path& path, const PrecheckOptions& options = {});

// For an IN PLACE write: the same, but hard links are fine (all names change together).  NotFound, NotRegularFile, ReadOnlyFile.
SaveTarget precheck_inplace(Vfs& vfs, const Path& path);

}  // namespace ag4
