// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The metadata blocks of a native FLAC stream (RFC 9639 section 8): the walk over the block headers and the parsers of STREAMINFO, SEEKTABLE,
// APPLICATION and CUESHEET.  The Vorbis comment and the picture have their own codecs (src/tags).  Pure functions of bytes or of a ByteSource;
// every size from the file is checked against the container (lessons L3, L11).  What a parser finds outside the rules of the RFC it reports as
// text in `problems`; the values are kept, the reader decides what to do with them.

#include "core/budget.hpp"
#include "formats/flac_frame.hpp"
#include "io/source.hpp"
#include "model/range.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {

enum class FlacBlockType : uint8_t { StreamInfo = 0, Padding = 1, Application = 2, SeekTable = 3, VorbisComment = 4, CueSheet = 5, Picture = 6 };   // 7-126 reserved, 127 forbidden

struct FlacBlock {
    uint8_t type = 0;          // as stored (0-127)
    bool last = false;
    ByteRange header;          // 4 bytes
    ByteRange payload;         // as declared, clamped to `end`
    uint32_t declared = 0;     // the 24-bit size
    bool clamped = false;
};

struct FlacBlockWalk {
    std::vector<FlacBlock> blocks;
    uint64_t audio_start = 0;     // behind the block with the last flag (or where the walk stopped)
    bool last_seen = false;       // a block with the last flag was found
    bool stopped_early = false;   // type 127, fewer than 4 bytes, or a block clamped by `end`
};

// The metadata blocks behind `fLaC` at `begin` (`begin` is the byte behind the marker) up to `end` (limited to the size of the source).  Type 127
// ends the walk (RFC 9639 8.1: forbidden; the block is not listed and `audio_start` is its position); a size past `end` is clamped and ends the
// walk (audio_start = end); fewer than 4 bytes for a header end it (audio_start = their position).  Reaching `end` exactly without a last flag
// leaves last_seen false and stopped_early false (audio_start = end).  More than `max_blocks` blocks: Failure(AG4_LIMIT_EXCEEDED).  Reads
// 4 bytes per block.  Each block kept is charged to budget.memory (memory_bytes<FlacBlock>(), before it is kept): Failure(AG4_LIMIT_EXCEEDED)
// beyond limits.max_memory_per_handle.
FlacBlockWalk walk_flac_blocks(const ByteSource& src, uint64_t begin, uint64_t end, uint32_t max_blocks, Budget& budget);

struct FlacStreamInfo {
    uint16_t min_block = 0, max_block = 0;
    uint32_t min_frame = 0, max_frame = 0;
    uint32_t sample_rate = 0;
    uint8_t channels = 0;
    uint8_t bits = 0;
    uint64_t total_samples = 0;
    std::array<std::byte, 16> md5{};
};

// The 34 bytes of STREAMINFO (8.2); nullopt if fewer than 34 bytes (later bytes are ignored).  `problems` gets one text per value outside the
// RFC's rules (a block size below 16, minimum above maximum, bits per sample below 4, sample rate 0); the values are kept.
std::optional<FlacStreamInfo> parse_flac_streaminfo(std::span<const std::byte> payload, std::vector<std::string>* problems = nullptr);

FlacStreamValues stream_values(const FlacStreamInfo& si) noexcept;   // for the frame header parser

struct FlacSeekPoint {
    uint64_t sample = 0;
    uint64_t offset = 0;
    uint16_t samples = 0;
    bool placeholder = false;   // the sample number is all ones
};

// The 18-byte points (8.5.1); a payload that is not a multiple of 18 gives the whole points and a problem; unsorted or duplicate non-placeholder
// points and a non-placeholder behind a placeholder are problems (each kind once).  The result never exceeds payload size / 18 points.
std::vector<FlacSeekPoint> parse_flac_seektable(std::span<const std::byte> payload, std::vector<std::string>* problems = nullptr);

struct FlacApplication {
    std::array<char, 4> id{};
    ByteRange data;   // absolute, behind the ID
};

// 8.4: nullopt below 4 bytes.  `offset` is the absolute position of the payload.
std::optional<FlacApplication> parse_flac_application(std::span<const std::byte> payload, uint64_t offset);

struct FlacCueSheet {
    std::string catalog;     // printable ASCII up to the first NUL
    uint64_t lead_in = 0;
    bool cd_da = false;
    struct Track {
        uint64_t offset = 0;
        uint8_t number = 0;
        std::string isrc;    // printable ASCII up to the first NUL (empty: no ISRC)
        bool audio = true;
        bool pre_emphasis = false;
        std::vector<std::pair<uint64_t, uint8_t>> indexes;   // offset, number
    };
    std::vector<Track> tracks;
};

// 8.7: nullopt if the structure does not fit the payload (below the 396 header bytes, or a track or index point past the end).  The MUSTs of the
// RFC are reported in `problems` (each kind once): no track, the lead-out (the last track) not 170 for a CD-DA or 255 otherwise, a lead-out with
// index points, another track without any, track number 0, a track number used twice, a CD-DA with more than 100 tracks or 100 index points per
// track, a CD-DA offset (track or index point) not divisible by 588, index point numbers that do not start with 0 or 1 and increase by 1, a
// non-printable character in the catalog number or an ISRC, reserved bits that are not zero, and bytes behind the last track.
std::optional<FlacCueSheet> parse_flac_cuesheet(std::span<const std::byte> payload, std::vector<std::string>* problems = nullptr);

}  // namespace ag4
