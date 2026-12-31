// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of MPEG audio files (MP1, MP2, MP3): the FileModel of concept 5.2 with the tags (ID3v2, APE, ID3v1, Lyrics3), as a pure function
// of a ByteSource, the limits and the text fallback.  The decisions of the plan for M2.1 and M2.2: the audio ranges are defined by the walk over the frames (concept 8); the
// analysis gives their start exactly and their end as estimated as the head and the tail of the file allow, and compute_audio_ranges does
// the walk; the duration is frames * samples per frame.

#include "core/limits.hpp"
#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>
#include <string_view>

namespace ag4 {

// The confidence of a frame-sync result (concept 10.4): 100 if the extension is one of MPEG audio (mp3, mp2, mp1, mpa, mpga), 90 without a
// hint, 70 if the extension names something else.
uint8_t mpeg_confidence(std::string_view extension_hint);

// The MPEG audio frames of one region of a source, with the rules of an MP3 file: the first run of three frames in the first half of the
// region, the Xing/Info/VBRI header frame and the LAME tag, the decision whether the size tells the number of frames (the head and the tail
// of the region) or the frames are walked (ExactFrameScan, a rejected header, different bit rates, ...).  The region is the data between the
// tags of an MP3 file, or the payload of the data chunk of a WAV file with MPEG data (deviation 4 of M2.6a).
struct MpegStream {
    Codec codec = Codec::Unknown;     // Mp1, Mp2, Mp3 from the layer of the first frame
    uint8_t version = 0;              // 10, 20, 25
    uint8_t layer = 0;
    uint32_t sample_rate = 0;         // of the first audio frame
    ChannelMode mode = ChannelMode::Unknown;
    uint8_t channels = 0;
    uint64_t frames = 0;              // the audio frames (without the header frame)
    uint32_t samples_per_frame = 0;
    uint64_t samples = 0;             // frames x samples per frame (0 if it does not fit)
    bool samples_exact = false;
    uint32_t bitrate_nominal = 0;     // of the first audio frame
    uint32_t bitrate_average = 0;
    bool vbr = false;
    uint32_t encoder_delay = 0;       // from the LAME tag
    uint32_t encoder_padding = 0;
    uint64_t first_frame = 0;         // the first frame of the first run (the header frame, if there is one)
    uint64_t first_audio = 0;         // the first audio frame
    uint64_t end = 0;                 // behind the last audio frame, as far as the rules tell it (at least first_audio)
    bool header_frame = false;        // the first frame is a Xing/Info/VBRI frame
    bool walked = false;              // the frames were walked to the end of the region: `end` is exact (false when the walk stopped in a long gap)
    bool end_found = false;           // the frames were walked to the end or the last frames were found: bytes behind `end` are no frames
};

// The frames in [begin, region_end) of `src` (a BlockCache: the reads are small).  The frames are never followed behind region_end, except
// that the first run may reach behind it (as in an MP3 file, where it may reach into the trailing tags).  Throws Failure(UnsupportedFormat)
// if there is no run of three frames in the first half of the region, Failure(WorkBudgetExceeded) as the budget says.  Diagnostics: a header
// frame that does not describe the region, an encoder without padding bits, bytes of the walk that are no frames.
MpegStream read_mpeg_stream(const ByteSource& src, uint64_t begin, uint64_t region_end, const ReaderOptions& options, Diagnostics& diagnostics);

// Throws Failure(UnsupportedFormat) if there is no run of three frames in the first half of the audio data, Failure(WorkBudgetExceeded) and
// Failure(LimitExceeded) as the budgets and limits say (also for more pictures than limits.max_pictures_per_file, and for more memory than
// limits.max_memory_per_handle: the tags with their items and pictures, the layout nodes, the diagnostics; the frames keep nothing).  A tag that its codec
// cannot read stays an opaque layout leaf with a diagnostic.  Reads the head and the tail; the frames are walked only when the rules say that the
// size does not tell the number of frames.
FileModel read_mpeg_audio(const ByteSource& src, const ReaderOptions& options);

// The exact audio ranges (the walk from the first audio frame up to model.audio_ranges.limit); returns model.audio_ranges if they are exact.
AudioRanges compute_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits);

}  // namespace ag4
