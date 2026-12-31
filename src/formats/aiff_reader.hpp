// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of AIFF and AIFF-C (M2.6a): the EA IFF 85 FORM of Apple's "Audio Interchange File Format: AIFF, A Standard for Sampled Sound
// Files, Version 1.3" (1989) and the AIFF-C draft of 1991, as a pure function of a ByteSource and the ReaderOptions like read_wav.  The rules it
// follows, and what it does with input the specifications do not define, are those of the plan for M2.6a ("The specifications", "Until a
// deviation is decided", Decisions 1, 4, 5, 7, 8; the deviations as decided): the leading tags are read, behind the FORM chunk the trailing
// tags (ID3v1, APE, Lyrics3) are read and the other bytes there are one opaque leaf (deviation 1), the compression types after the 1991 draft are Codec::Other until deviation 6 is decided.

#include "formats/container_tags.hpp"
#include "formats/reader_options.hpp"
#include "formats/riff.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

namespace ag4 {

// FORM/AIFF and FORM/AIFC behind optional leading tags.  Failure(UnsupportedFormat) if the bytes there are no FORM of type AIFF or AIFC;
// Failure(InvalidStructure) without COMM, with a COMM shorter than 18 bytes (AIFF) or 23 bytes (AIFF-C: the 18, the compression type and the
// count byte of the compression name), with a sample rate that ext80_sample_rate refuses, or without a usable SSND while numSampleFrames > 0;
// Failure(LimitExceeded) for more chunks than limits.max_items_per_tag, more pictures than limits.max_pictures_per_file, more memory than
// limits.max_memory_per_handle (the estimate of what the reader keeps: the chunks of the walk, the layout nodes, the tags, the diagnostics;
// core/budget.hpp memory_bytes); Failure(WorkBudgetExceeded) for more chunk headers than limits.max_scan_bytes_per_analysis / 8.
//
// The model: container Aiff, version 1 (AIFF) or 2 (AIFF-C), raw_codec_id the compression type as a big-endian FOURCC (0 for AIFF); the codec
// is Pcm for AIFF and NONE, Other for every other type; samples = numSampleFrames (exact, as the specification says); the audio range is the
// sound data of SSND from `offset` on up to the end of the chunk.  Tags: the ID3v2 tag of an `ID3 `/`id3 ` chunk (Id3v2InContainer) and the
// text chunks NAME, AUTH, "(c) ", ANNO, COMT as AiffText, one instance per run of adjacent text chunks (chunks with another chunk between
// them are two instances, so that no two tags overlap).
FileModel read_aiff(const ByteSource& src, const ReaderOptions& options);

}  // namespace ag4
