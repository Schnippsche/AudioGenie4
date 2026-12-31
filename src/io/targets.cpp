// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/targets.hpp"

#include "abi/guard.hpp"

#include <tuple>
#include <utility>

namespace ag4 {
namespace {

// Directory and name of an absolute path with '/' separators (what Vfs::resolve returns).  The directory of "/a" is "/", that of "C:/a" is
// "C:/" (a bare "C:" would be the current directory of the drive).
std::pair<Path, std::string> split(const Path& p) {
    const size_t slash = p.rfind('/');
    if (slash == Path::npos) return {".", p};
    Path directory = slash == 0 ? Path("/") : p.substr(0, slash);
    if (directory.size() == 2 && directory[1] == ':') directory += '/';
    return {std::move(directory), p.substr(slash + 1)};
}

SaveTarget locate(Vfs& vfs, const Path& path, bool rebuild, const PrecheckOptions& options) {
    const FileFacts named = vfs.facts(path);  // NotFound
    const Path resolved = vfs.resolve(path);  // NotFound for a link that leads nowhere
    SaveTarget target;
    target.path = resolved;
    // A link was followed if the NAME is one.  Not a comparison of spellings: the resolved path of a plain file differs from the given one when
    // the given one has a short 8.3 name, another case or the other separator (the CI runner's %TEMP% is C:\\Users\\RUNNER~1\\...), and a link in a
    // directory part changes nothing for the file that is replaced.
    target.followed_link = named.is_symlink;
    std::tie(target.directory, target.name) = split(resolved);
    const FileFacts final_facts = vfs.facts(resolved);
    if (final_facts.is_directory) throw Failure(AG4_NOT_REGULAR_FILE, "'" + path + "' is a directory");
    if (final_facts.read_only) throw Failure(AG4_READ_ONLY_FILE, "'" + resolved + "' is read-only");
    if (rebuild && final_facts.link_count > 1 && !options.allow_breaking_hard_links)
        throw Failure(AG4_HARD_LINKED, "'" + resolved + "' has " + std::to_string(final_facts.link_count) +
                                           " names; a rebuild would give this name a new file and leave the others with the old one");
    return target;
}

}  // namespace

SaveTarget precheck_rebuild(Vfs& vfs, const Path& path, const PrecheckOptions& options) {
    return locate(vfs, path, true, options);
}

SaveTarget precheck_inplace(Vfs& vfs, const Path& path) {
    return locate(vfs, path, false, {});
}

}  // namespace ag4
