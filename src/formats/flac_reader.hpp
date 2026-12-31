// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of native FLAC (M2.6b): RFC 9639 (the stream, the metadata blocks, the frames), the Xiph Vorbis comment and the PICTURE block, as a
// pure function of a ByteSource and the ReaderOptions like read_wav.  The rules it follows, and what it does with input the specification does
// not define, are those of the plan for M2.6b ("The specifications", "Until a deviation is decided", Decisions 4 to 7): the leading tags are
// read as for WAV; the first metadata block must be STREAMINFO; the Vorbis comment is a tag and the PICTURE blocks are the items of
// FlacPictures tags; the duration comes from STREAMINFO or, when its total is unknown, from the last frame; the analysis gives the audio from
// the first frame to the end of the stream (not exact), compute_flac_audio_ranges finds where the last frame ends.

#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

namespace ag4 {

// A native FLAC stream ("fLaC" and its metadata blocks) behind optional leading tags.  Failure(UnsupportedFormat) without "fLaC" there;
// Failure(InvalidStructure) if the first metadata block is not a STREAMINFO of at least 34 bytes; Failure(LimitExceeded) for more metadata
// blocks than limits.max_items_per_tag, more pictures than limits.max_pictures_per_file, more tags than limits.max_tags_per_file or more memory
// than limits.max_memory_per_handle (the estimate of what the reader keeps: the blocks of the walk, the layout nodes, the tags with their items
// and pictures, the diagnostics; core/budget.hpp memory_bytes).
// Reads the head of the file; the tail only when STREAMINFO does not give the total samples (the last frame, at most
// limits.max_scan_without_structure bytes in front of the end).
FileModel read_flac(const ByteSource& src, const ReaderOptions& options);

// The exact audio ranges of a model read by read_flac (Decision 5): from the first frame to the end of the last frame.  The last frame header
// is searched backwards from model.audio_ranges.limit (at most limits.max_scan_without_structure bytes); its end is where its subframes end,
// walked bit by bit, behind the footer whose CRC-16 holds (flac_frame_end); the bytes behind it are no audio.  Without a last frame or such an
// end the range reaches up to the limit (exact = true: nothing better can be told; the model is const, so there is no diagnostic).  Returns
// model.audio_ranges if they are exact already.
AudioRanges compute_flac_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits);

}  // namespace ag4
