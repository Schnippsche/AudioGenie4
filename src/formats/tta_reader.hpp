// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The TTA reader (step 11; the rules G1 to G8, O2 and O3 of docs/formats/tta.md; docs/formats/tta.md).
// - The file: tags at the start, the 22-byte header, the seek table, the frames, tags at the end.  "TTA1" stands directly behind the tags at the start.
// - The audio range is the header, the seek table and the frames; it is exact.  It ends behind the last frame by the seek table when the checksum of the table holds
//   and nothing but tags is behind that end; bytes between it and the tags are reported and belong to nothing.  Otherwise it ends at the tags at the end.
// - A wrong checksum of the header or of the table is a warning; the checksums of the frames are not read.
// - The fields: APE, ID3v2, ID3v1, Lyrics3.

#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>

namespace ag4 {

// Failure(UnsupportedFormat) for a TTA2 file and without "TTA1" behind the tags at the start; Failure(Truncated) for a header that is cut;
// Failure(LimitExceeded) for more tags, pictures or memory than the limits.
FileModel read_tta(const ByteSource& src, const ReaderOptions& options);

// Where the reader starts its search for the tags at the end, for the check of a planned file (check_tags_at_end): behind the last frame, or behind the seek table
// or the header where the table does not say it (G5).  The header stands at `audio_start` of `file`.
uint64_t tta_tag_scan_start(const ByteSource& file, uint64_t audio_start);

}  // namespace ag4
