// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of the WAVE forms (M2.6a): RIFF/WAVE (IBM/Microsoft 1991, the update of 1994), RIFX/WAVE (RIFF with big-endian numbers), RF64/WAVE
// (EBU Tech 3306) and BW64/WAVE (ITU-R BS.2088), as a pure function of a ByteSource and the ReaderOptions like read_mpeg_audio.  The rules
// it follows, and what it does with input the specifications do not define, are those of the plan for M2.6a ("The specifications", "Until a
// deviation is decided", Decisions 6 to 9, the deviations as decided): the leading tags are read; behind the form chunk the trailing tags
// (ID3v1, APE, Lyrics3) are read and the other bytes there are one opaque leaf (deviation 1); the properties of MPEG data (format tags 0x0050,
// 0x0055) in one data chunk come from its MPEG frames with the rules of an MP3 file, fact is a cross-check (deviation 4).

#include "formats/container_tags.hpp"
#include "formats/reader_options.hpp"
#include "formats/riff.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <optional>

namespace ag4 {

// RIFF/WAVE, RIFX/WAVE, RF64/WAVE, BW64/WAVE behind optional leading tags (deviation 1: the leading tags are read, the container starts
// behind them).  Failure(UnsupportedFormat) if the bytes there are none of them; Failure(InvalidStructure) without fmt, without wave data,
// with wave data in front of fmt, or with a fmt chunk that parse_wav_format refuses; Failure(LimitExceeded) for more chunks than
// limits.max_items_per_tag in the form or in one LIST, more pictures than limits.max_pictures_per_file, a ds64 table with more entries than
// limits.max_items_per_tag, more memory than limits.max_memory_per_handle (the estimate of what the reader keeps: the chunks of the walks, the
// layout nodes, the tags, the data ranges, the ds64 table, the diagnostics; core/budget.hpp memory_bytes); Failure(WorkBudgetExceeded) for
// more chunk headers (of the form and of every LIST together) than limits.max_scan_bytes_per_analysis / 8.
FileModel read_wav(const ByteSource& src, const ReaderOptions& options);

// An ID3v2 tag inside a chunk ('id3 '/'ID3 '): read_id3v2 over the payload, TagType::Id3v2InContainer, TagPosition::Inside, the version in
// version_major/minor; the range is the tag as its header gives it, from the start of the payload.  Nothing (a warning) if the payload does not
// start with an ID3v2 header, if the tag is larger than the payload, or if the codec cannot read it.
std::optional<TagRead> read_id3_chunk(const ByteSource& src, const RiffChunk& chunk, const ReaderOptions& options, Budget& budget,
                                       Diagnostics& diagnostics);

}  // namespace ag4
