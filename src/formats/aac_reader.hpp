// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of raw AAC files (M2.6h): ADTS streams and ADIF files as digested in docs/formats/aac-sources.md, as a pure function of a ByteSource and the
// ReaderOptions like read_wavpack.  The codec unit (formats/aac) reads the ADTS header, the ADIF header and the program config element (PCE) and walks the
// frames; the tags are the codecs of M2.3 through container_tags.  The rules are the owner's Decisions 1 to 5 of the plan
// docs/formats/aac.md, its "Rules proposed from the sources":
//
// - The tags at the start (ID3v2, APE with a header) as for the other containers; then an ADTS frame or the ADIF magic must follow.  Where it does not, the
//   first position within limits.max_scan_without_structure bytes that starts the ADIF magic or a chain of three ADTS frames with the same fixed header is
//   taken (find_first_adts_frame; directly behind the tags one valid header is enough); the bytes skipped are junk, a warning and an opaque node.  Nothing
//   found: Failure(UnsupportedFormat).
// - The tags at the end (APEv2/APEv1, Lyrics3, ID3v1 in any order), never inside the first frame header (ADTS, 7 bytes) or the ADIF header.  The audio range
//   of concept 8 is from the first frame (or the ADIF magic) to the first tag at the end (or the end of the file), exact, without a walk.
// - ADTS: container AacAdts, codec Aac.  The properties come from the first frame: version 20 for the ID bit 1 (MPEG-2 AAC) and 40 for 0 (MPEG-4 AAC), in
//   the manner of MPEG audio's 10/20/25; profile = the audio object type (profile bits + 1: 1 Main, 2 LC, 3 SSR, 4 LTP); the sample rate of the table; the
//   channels of channel_configuration (7 = 8 channels); bits per sample 0.  For channel_configuration 0 (Decision 4) the channels come from the PCE at the
//   start of the first raw data block (id_syn_ele 5) when the first frame has one raw data block; a frame of several blocks, another element or a PCE that
//   does not fit the frame: the channels are 0 with an information.
// - The duration of ADTS (Decision 1).  Default: the estimate of estimate_adts_samples (the audio range times the samples per byte of the first 100 frames
//   that follow each other), samples_exact false; it equals the count when the audio range is frames of the stream only and has at most 100 frames, and is
//   proportional otherwise (an ID3v2 tag or damage inside counts as frames of the average length).  vbr is true when one of those frames has the buffer
//   fullness 0x7FF.  With options.exact_frame_scan: walk_adts over the whole audio range (a hop of frame_length, linear), samples = the raw data blocks of the
//   frames of the stream x 1024, samples_exact true, vbr true when any counted frame has the fullness 0x7FF; the walk's findings are diagnostics: an ID3v2
//   tag between frames (Decision 3: an information, an opaque node "id3v2", no tag of the model, not counted), a frame with another fixed header, bytes that
//   are no frame and a cut last frame (warnings, damaged nodes "damaged" and "cut frame").  A gap that needs more than limits.max_scan_without_structure
//   bytes to resynchronise ends the walk with a warning, the rest of the range is one damaged node and samples_exact is false (the frames behind it are
//   not counted); more bytes searched than are left of limits.max_scan_bytes_per_analysis: Failure(WorkBudgetExceeded), as for the Ogg walk.
// - The bit rates of ADTS: nominal = the bytes of the frames counted (or sampled) x 8 x rate / their samples; average = the bytes of the audio range x 8 x rate /
//   samples.  A first frame that runs past the audio range is a warning; without the walk its duration is unknown then.
// - ADIF: container AacAdif, codec Aac, version 20 (MPEG-2, the standard ADIF is defined in: ADIF has no ID bit); the header within kAdifMaxHeaderSize and
//   limits.max_scan_without_structure bytes (a cut header: Failure(Truncated)); profile, rate and channels from the first PCE; vbr from bitstream_type; the
//   duration (Decision 2) from the header bit rate and the bytes of the raw data blocks up to the audio range's end, samples_exact false always; a bit rate
//   of 0 is unknown (Library of Congress): the duration and the bit rates are 0 with an information, the file is read.  bitrate_nominal and bitrate_average
//   are the header bit rate (the peak for variable rate).
// - Fields: the priority of WavPack and Monkey's Audio (APE -> ID3v2 -> ID3v1 -> Lyrics3), the same codecs.
// - The layout accounts for every byte: the tags with their usual nodes, "junk", and "audio" (ADTS: opaque without the walk; with it its children "frames"
//   (the runs of frames), "id3v2", "damaged", "cut frame"; at most kAacMaxRegionNodes regions are listed, the rest of the range is one damaged node
//   "frames and gaps" with an information); ADIF: "header" and "raw data blocks" (opaque).
// - Memory: the tags are charged to the budget as by every reader; the walk's regions and issues (bounded by kAacMaxRegionNodes and
//   Diagnostics::kMaxEntries) are held on budget.memory while they are used; Failure(LimitExceeded) for more tags than limits.max_tags_per_file or more
//   memory than limits.max_memory_per_handle.

#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>
#include <string_view>

namespace ag4 {

// The extensions of the AAC scan of the probe (owner's decisions D1, D2 and D6 of M2.6h, 2026-10-25): "aac", "adts" and "adif", in any case, with or
// without a leading dot; each accepts both kinds (ADTS frames and the ADIF magic).  Anything else (also "adtsx", "mp4", "") is no AAC extension.
bool is_aac_extension(std::string_view hint);

// The regions of the ADTS walk that the layout lists (as the pages of the Ogg head).
inline constexpr uint32_t kAacMaxRegionNodes = 1024;

// A raw AAC file (ADTS or ADIF).  Failure(UnsupportedFormat) without an ADTS frame or ADIF header within limits.max_scan_without_structure bytes behind the
// tags at the start; Failure(Truncated) for an ADIF header cut by the end of the file (or by the bound of its read); Failure(LimitExceeded) for more tags
// than limits.max_tags_per_file, more pictures than limits.max_pictures_per_file or more memory than limits.max_memory_per_handle;
// Failure(WorkBudgetExceeded) when the exact walk would search more bytes than limits.max_scan_bytes_per_analysis allows.
FileModel read_aac(const ByteSource& src, const ReaderOptions& options);

// Where read_aac starts its search for the tags at the end, for the audio at `audio_start` (the first ADTS frame or the ADIF magic), for the writers: behind the
// 7 bytes of the first ADTS header, or behind the ADIF header.  An ADIF header cut by the end of the file: Failure(Truncated), as in the reader.
uint64_t aac_tag_scan_start(const ByteSource& file, uint64_t audio_start);

}  // namespace ag4
