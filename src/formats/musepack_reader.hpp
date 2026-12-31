// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The Musepack reader, stream versions 7 and 8 (step 12; the rules G1 to G9, O1 and O2 of docs/formats/musepack.md; docs/formats/musepack.md).
// - The file: tags at the start, the stream, tags at the end.  "MPCK" (SV8) or "MP+" (SV7) stands directly behind the tags at the start.
// - The audio range is the whole stream.  SV8: up to the end of the packet SE, which the packet SO leads to in a few reads; without that way every packet is walked.
//   Bytes between SE and the tags at the end are reported and belong to nothing.  SV7: up to the tags at the end; an ID3v1 tag that stands there alone is one only
//   when the frames do not reach over it.
// - The gain values of the stream are a tag that is only read (MusepackGain), the last source of the two gain fields; the chapters of SV8 are another (MusepackChapters).
// - The fields: APE, ID3v2, ID3v1, Lyrics3, the gain of the stream.

#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>

namespace ag4 {

// Failure(UnsupportedFormat) for another stream version and without a signature behind the tags at the start; Failure(Truncated) for a header that is cut;
// Failure(InvalidStructure) for an SV8 stream without SH in front of the audio; Failure(LimitExceeded) for more tags, pictures, chapters or memory than the limits.
FileModel read_musepack(const ByteSource& src, const ReaderOptions& options);

// Where the reader starts its search for the tags at the end, for the check of a planned file (check_tags_at_end).  The stream starts at `audio_start` of `file`.
uint64_t musepack_tag_scan_start(const ByteSource& file, uint64_t audio_start);

}  // namespace ag4
