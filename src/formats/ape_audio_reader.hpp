// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of Monkey's Audio (M2.6e): the headers of the reference implementation (MACLib.h, APEHeader.h) and FFmpeg's ape.c as digested in
// docs/formats/monkeys-audio-sources.md, as a pure function of a ByteSource and the ReaderOptions like read_flac.  The rules it follows are those of the
// plan for M2.6e ("Decisions" 1 and 2, "Rules proposed from the sources") and docs/formats/monkeys-audio.md:
// - the tags at the start (ID3v2, APE with a header) as for the other containers; then "MAC " must follow, else it is searched for within
//   limits.max_scan_without_structure bytes (the reference implementation's FindDescriptor scans for it); the bytes skipped are junk, a warning;
// - the header of both formats by parse_ape_header (ape_audio.hpp); versions outside 3.80..3.99 are UnsupportedFormat (Decision 1);
// - the tags at the end (APEv2/APEv1, ID3v1, Lyrics3) behind the parts in front of the frames;
// - the audio range of concept 8: from "MAC " to the first tag at the end (descriptor, header, seek table, header data, frames and terminating
//   data included), exact; the descriptor sizes of the new format are a cross-check (a warning where they end elsewhere), not the range;
// - the duration from the header's block count, not exact (Decision 2); the bit rate as the average over the frame data (new format) or the
//   audio range (old format, which has no frame data size);
// - a layout that accounts for every byte; sizes that run past the region are clamped there and reported (L3).
// The analysis never reads a seek table entry and never decodes or walks a frame.

#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

namespace ag4 {

// A Monkey's Audio file.  Failure(UnsupportedFormat) without "MAC " within limits.max_scan_without_structure bytes behind the tags at the start, or
// for a version outside 3800..3990; Failure(Truncated) or Failure(InvalidStructure) where parse_ape_header throws them (the descriptor, the header and
// the parts in front of the frames must be in the file); Failure(LimitExceeded) for more tags than limits.max_tags_per_file, more pictures than
// limits.max_pictures_per_file or more memory than limits.max_memory_per_handle.
FileModel read_ape_audio(const ByteSource& src, const ReaderOptions& options);

// Where the reader starts its search for the tags at the end, for the check of a planned file (check_tags_at_end): behind the parts in front of the frames, or at
// the first of them that is cut in this file.  "MAC " stands at `audio_start` of `file`; throws as parse_ape_header.
uint64_t ape_tag_scan_start(const ByteSource& file, uint64_t audio_start);

}  // namespace ag4
