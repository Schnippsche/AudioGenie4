// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Finding MPEG audio frames in a byte source: the first run of frames, the last run, and the walk over all frames (concept 7.1, 8, 10.4).
// A "run" is a chain of valid frame headers of one stream (version, layer, sample rate) that follow each other at the calculated distance.
// Bytes that are examined one by one (a search that finds no structure) count against the budget; jumping from frame to frame does not.

#include "core/budget.hpp"
#include "formats/mpeg_frame.hpp"
#include "io/source.hpp"

#include <cstdint>
#include <optional>

namespace ag4::mpeg {

struct Run {
    uint64_t start = 0;        // the position of the first frame
    FrameHeader first;         // its header
    uint32_t frames = 0;       // the frames of the chain that were followed (at least min_frames; last_run: all of them)
    uint64_t end = 0;          // the position behind the last followed frame (clipped to the end of the data)
    bool open_end = false;     // the last frame is cut by the end of the data
};

// The first position in [from, limit) where a run of at least `min_frames` frames starts.  Every position that is examined and does not start
// a run costs one byte of the budget (Budget::scanned), a run found resets the "without a structure" counter.  The frames of the run may lie
// behind `limit`.  A frame that is cut by the end of the file counts as a frame (open_end).
std::optional<Run> find_first_run(const ByteSource& src, uint64_t from, uint64_t limit, Budget& budget, uint32_t min_frames = 3);

// The last run of at least `min_frames` frames of the stream `stream` in the bytes [from, to) (one read; to - from is at most 16 MiB).  The run
// is followed to its end inside [from, to): open_end says that it reaches `to`.
std::optional<Run> last_run(const ByteSource& src, const FrameHeader& stream, uint64_t from, uint64_t to, uint32_t min_frames = 3);

struct WalkResult {
    uint64_t first_frame = 0;
    uint64_t end = 0;            // behind the last accepted frame
    uint64_t frames = 0;         // accepted frames (without the header frame if first_is_header_frame)
    uint64_t bitrate_sum = 0;    // the sum of the bit rates in kbit/s of the accepted frames
    uint64_t lost_bytes = 0;     // bytes between the first frame and the end that belong to no accepted frame (and are no cut frame)
    uint64_t cut_bytes = 0;      // a frame at the end that the data cuts: its bytes are not part of the audio
    bool bitrates_differ = false;
    bool stopped = false;        // the walk ended in a gap, in front of audio_end: what is behind `end` was not searched to its end
    uint64_t searched = 0;       // stopped: the bytes behind `end` that were searched
};

// What the walk does in a run of bytes that are no frames.
enum class GapRule {
    StopAtLimit,   // ends (stopped) when the gap exceeds MaxScanWithoutStructure or the analysis MaxScanBytesPerAnalysis: the analysis keeps what it has
    StopAtTotal,   // ends (stopped) only at MaxScanBytesPerAnalysis: the exact scan
    SearchAll      // Failure(WorkBudgetExceeded) at MaxScanBytesPerAnalysis: the exact ranges, which must not depend on a limit (concept 8)
};

// Walks the frames from `first` up to `audio_end`.  A frame is accepted if the next frame follows at the calculated distance, or it is the last
// one, or the frame before it has confirmed it.  A frame with a damaged header between two valid frames is skipped (the valid frame behind it
// follows at the length of a frame with or without the padding slot).  `first_is_header_frame`: the first frame is a Xing/Info/VBRI frame, it
// is not counted.
WalkResult walk_frames(const ByteSource& src, const Run& first, uint64_t audio_end, Budget& budget, bool first_is_header_frame, GapRule rule = GapRule::StopAtLimit);

}  // namespace ag4::mpeg
