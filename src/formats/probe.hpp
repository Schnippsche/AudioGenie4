// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Identification from the signatures (concept 10.4): reads only the head of a file (behind leading ID3v2/APE tags), never the tags and
// never the end.  Unique magic numbers give a confidence of 100; MPEG audio and AAC ADTS need a chain of three frames, and the extension
// raises or lowers the confidence of an MPEG result but never overrides a unique signature.  MP4 is `ftyp` as the first box (100), or a chain of
// boxes that leads to a `moov` (90; QuickTime files without `ftyp`).  With the extension ape or apl and nothing else found, Monkey's Audio behind junk:
// "MAC " with a version of 3.80 to 3.99 within MaxScanWithoutStructure bytes (90; M2.6e deviation 3).

#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <string_view>

namespace ag4 {

// Container::Unknown and confidence 0 if nothing matches.  Throws only for I/O errors and Failure(LimitExceeded) for more leading tags than
// limits.max_tags_per_file.
FormatInfo probe(const ByteSource& src, std::string_view extension_hint, const Limits& limits);

// The extension of a path (the characters behind the last '.' of the last path component), or empty.
std::string_view extension_of(std::string_view path);

}  // namespace ag4
