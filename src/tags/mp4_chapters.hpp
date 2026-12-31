// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The chapters of the MP4 family (M2.6c, digest section 7, plan Decisions 9 and 13): Nero's `chpl` box and the QuickTime/3GPP chapter text track.
// Each source is one tag instance of type Mp4Chapters (position Inside) whose items are Chapter items: kind Chapter, texts = {the title as UTF-8},
// numbers = {start ms, end ms} (as the ID3v2 CHAP items carry them), raw = the chapter's bytes in the file (the `chpl` entry; the text sample),
// key = "chpl" or "chap" (the source).  The end of a chapter is the start of the next one in the list; the end of the last one is given by the
// caller (an end before the start is raised to the start).  Every chapter is charged to budget.chapter_nodes (Failure(LimitExceeded) beyond
// limits.max_chapter_nodes) and counted against limits.max_items_per_tag.  The keys and titles are charged to budget.memory before they are
// allocated (decode_text_charged), the title buffer of the chapter track is held while it is decoded: tag_memory counts none of them again.

#include "core/budget.hpp"
#include "core/limits.hpp"
#include "formats/mp4_box.hpp"
#include "formats/mp4_movie.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>
#include <span>

namespace ag4 {

// `chpl` (digest 7.2; no specification exists, the layout is that of FFmpeg's reader and writer and of mutagen): version u8, flags u24, four
// reserved bytes when the version is not 0 (Decision 13: FFmpeg's rule, the writers use version 1), the count u8, then per chapter {start u64 in
// units of 100 ns, title length u8, the title in UTF-8}.  When the chapters do not fill the box exactly in that layout but do in the other one
// (with the reserved bytes for version 0, without them for another version), the other one is read with an Info (Decision 9 of 2026-10-15).  The start in ms is the value / 10000 (rounded down).  `movie_duration_ms`: the end of
// the last chapter (the duration of the movie).  A box too short for its fixed fields, or an entry that does not fit the box (fewer chapters than
// the count says), ends the list and marks the tag damaged (warning); bytes behind the last chapter are reported (Info).  A title that is not valid
// UTF-8 has U+FFFD for the invalid bytes (warning).  Chapters whose starts are not ascending are reported (warning); the end is then the start.
// range = the `chpl` box.
TagInstance read_chpl(const ByteSource& src, const Mp4Box& chpl, uint64_t movie_duration_ms, const Limits& limits, Budget& budget,
                      Diagnostics& diagnostics);

// The chapter track (digest 7.1): `samples` are the located samples of the text track in sample order (Mp4Sample: offset, size, duration in the
// media timescale `timescale`).  The start of a chapter is the sum of the durations before its sample (the time of the sample in `stts`), converted
// to ms (rounded down); the end of the last chapter is `media_duration` (the duration of the text track in its timescale; 0 or less than the
// start of the last chapter: the end of the last sample).  A sample is the 16-bit length of the text in bytes (not counting these two) and the
// text, followed by modifier boxes that are ignored; the text is UTF-16 if it begins with a byte order mark 0xFEFF (0xFFFE honoured), else UTF-8.
// A sample too short for its length field or whose length runs past the sample (or the file) keeps its chapter without a title (texts empty), marks
// the tag damaged and warns.  `timescale` 0: no chapters, damaged, warning.  range = from the first byte of the first sample to the end of the
// last one in the file.
TagInstance read_chapter_track(const ByteSource& src, std::span<const Mp4Sample> samples, uint32_t timescale, uint64_t media_duration,
                               const Limits& limits, Budget& budget, Diagnostics& diagnostics);

}  // namespace ag4
