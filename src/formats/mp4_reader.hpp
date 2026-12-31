// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of the MP4 family (M2.6c): ISO base media, QuickTime and 3GP files, fragmented ones included, read as the free sources of
// docs/formats/mp4-sources.md define them, as a pure function of a ByteSource and the ReaderOptions like read_flac.  It puts the units together:
// the box walk (mp4_box), the movie and its sample tables (mp4_movie), the fragments (mp4_fragments), the codec configuration (mp4_codec), the
// metadata (tags/mp4_meta, tags/mp4_udta) and the chapters (tags/mp4_chapters).  The decisions it implements are those of the plan
// docs/formats/mp4.md:
//
// - Identity (Decision 2): Container::Mp4; `version` = the major brand of `ftyp` (0 without); raw codec ID = the 4CC of the sample entry; `profile` =
//   the MPEG-4 audio object type of `mp4a`.  A file whose first box is not `ftyp` is a QuickTime file of the time before `ftyp` (QTFF): the
//   QuickTime shapes of the sound descriptions apply.  A `moov` is required (Failure(InvalidStructure) without one); a compressed (`cmov`) or
//   reference (`rmra`) movie is Failure(Unsupported) (Decision 14).
// - The audio track (Decision 4): the first track in track ID order with the handler `soun` that is enabled and has samples, else the first `soun`
//   track; every further `soun` track is an info diagnostic; without a `soun` track the codec is Unknown, there are no audio ranges and a warning
//   says so.
// - The properties (Decision 5): rate, channels and bits of the codec configuration, else of the sample entry; the samples are the sum of the
//   `stts` deltas (and the run durations of the fragments; `mehd` when there is one) converted from the media timescale to the rate (exact when it
//   divides); encoder delay and padding from a single edit whose media time is above 0, else from `iTunSMPB`, else from the pre-skip of `dOps`;
//   the average bit rate from the sizes of the samples, the nominal one from the configuration, VBR when the sizes differ.
//   QuickTime sound descriptions of version 0 and 1 with an uncompressed format (`twos`, `sowt`, `raw `, `NONE`, `in24`, `in32`, `fl32`, `fl64`,
//   `ulaw`, `alaw`) whose `stsz` gives every sample the size 1 count one pseudo sample per frame (QTFF: "the sample tables pretend 1-byte
//   uncompressed samples"): a chunk of n such samples holds n / samples_per_packet * bytes_per_frame bytes (version 1: the fields of the entry;
//   version 0: one sample per packet and the channels times the bytes of one sample), and the samples of the tables are the frames.
// - The tags (Decisions 9 to 12): one instance per location and kind: the `meta` boxes by their handler (`mdir` -> Mp4Ilst, `mdta` -> Mp4Mdta,
//   `ID32` -> Id3v2InContainer per `ID32` box) at the file level, in `moov`, `moov/udta`, `trak` and `trak/udta`; the QuickTime text items
//   (Mp4Udta) and the 3GPP asset boxes (Asset3gpp) of a `udta`, each as one instance per run of adjacent boxes of its kind (so that the range of
//   an instance holds no box of another tag; normally one run); `chpl` and the chapter track (Mp4Chapters, Decision 13).  The tags of the file
//   level and of the movie come first, in file order, then those of the tracks in file order, then the chapter track.  The chapter track is read
//   only when all its samples lie in the payload of one top level `mdat` (its tag range is the hull of its samples, which then holds no other
//   tag); its samples are bounded by limits.max_chapter_nodes.
// - The layout (Decision 6): every box a node (mp4_layout_nodes); a `moof` in a file whose `moov` has no `mvex` is a damaged leaf (Decision 8).
// - The audio ranges (Decision 7): the analysis gives the payloads of the top level `mdat` boxes (not exact, in_sample_order);
//   compute_mp4_audio_ranges gives the exact ones.  The analysis walks the samples of every `soun` track once (in track ID order) to report what
//   the digest would refuse: samples outside the file, samples that overlap, tables that cannot be used.

#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

namespace ag4 {

// An MP4-family file.  Failure(InvalidStructure) without a `moov` that fits; Failure(Unsupported) for `cmov` or `rmra` in it; Failure(LimitExceeded)
// for more tags than limits.max_tags_per_file, more pictures than limits.max_pictures_per_file, nesting deeper than limits.max_nesting_depth, more
// chapters than limits.max_chapter_nodes, more memory than limits.max_memory_per_handle (the estimate of what the reader keeps: the boxes of the
// walk, the tracks, the fragments, the tags, the layout nodes, the sample ranges, the diagnostics; core/budget.hpp memory_bytes); Failure(WorkBudgetExceeded) for more boxes than limits.max_scan_bytes_per_analysis / 8 or more sample
// table entries and samples than limits.max_mp4_sample_ranges.
FileModel read_mp4(const ByteSource& src, const ReaderOptions& options);

// The exact audio ranges of a model read by read_mp4 (Decision 7, concept 8): the samples of every `soun` track in sample order (the samples of the
// sample tables, then those of the runs of the fragments), the tracks in track ID order, adjacent ranges joined; in_sample_order.  The file is
// walked again (the model holds no sample tables).  Failure(Unsupported) when a `soun` track has its data in another file (Decision 14);
// Failure(InvalidStructure) when the samples of a `soun` track cannot be located (its tables are inconsistent, a sample lies outside the file, a
// run cannot be used) or two samples overlap; Failure(WorkBudgetExceeded) beyond limits.max_mp4_sample_ranges; Failure(LimitExceeded) beyond
// limits.max_memory_per_handle (as read_mp4).  Returns model.audio_ranges if they
// are exact already.
AudioRanges compute_mp4_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits);

}  // namespace ag4
