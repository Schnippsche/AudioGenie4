// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The header of a Monkey's Audio file (M2.6e, digest docs/formats/monkeys-audio-sources.md, plan Decisions 1 and 2): the new format of versions 3.98
// and later (APE_DESCRIPTOR, APE_HEADER, seek table, header data) and the old format of 3.80 to 3.97 (the 32-byte APE_HEADER_OLD with its optional
// peak level and seek element count, the WAV header, the seek table and, below 3.81, the bit table), and the values derived from them (blocks per
// frame of the old format, bits per sample, the number of blocks).
//
// A pure function of a ByteSource.  It reads the descriptor/header and the old format's extras only: never the seek table entries and never a frame.
// Every size from the file is combined in 64-bit checked arithmetic (L3) and compared with the file where the codec has to read or skip it.  What lies
// outside the rules but does not stop the parse is reported as text in `problems` and the value is kept; the reader decides.

#include "io/source.hpp"
#include "model/range.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

// Versions read (version x 1000; plan Decision 1) and the first version of the new format.
inline constexpr uint16_t kApeMinVersion = 3800;
inline constexpr uint16_t kApeMaxVersion = 3990;
inline constexpr uint16_t kApeNewFormatVersion = 3980;

// The format flags (MACLib.h); in the new format they are obsolete.
inline constexpr uint16_t kApeFlag8Bit = 1;
inline constexpr uint16_t kApeFlagCrc = 2;
inline constexpr uint16_t kApeFlagHasPeakLevel = 4;
inline constexpr uint16_t kApeFlag24Bit = 8;
inline constexpr uint16_t kApeFlagHasSeekElements = 16;
inline constexpr uint16_t kApeFlagCreateWavHeader = 32;

inline constexpr uint64_t kApeDescriptorFixed = 52;   // APE_DESCRIPTOR
inline constexpr uint64_t kApeHeaderFixed = 24;       // APE_HEADER
inline constexpr uint64_t kApeOldHeaderFixed = 32;    // APE_HEADER_OLD

struct ApeHeader {
    bool new_format = false;
    uint16_t version = 0;           // version x 1000
    uint64_t start = 0;             // the offset of "MAC "

    // new format: the fields of APE_DESCRIPTOR as stored (all zero in the old format, except header_bytes and terminating_bytes, see below)
    uint32_t descriptor_bytes = 0;
    uint32_t header_bytes = 0;      // new: nHeaderBytes; old: the header with its extras (32, + 4 for a peak level, + 4 for the seek element count)
    uint64_t seek_table_bytes = 0;  // new: as stored; old: 4 * entries
    uint32_t header_data_bytes = 0; // new: as stored; old: the WAV header that is stored (0 with CREATE_WAV_HEADER, whatever the field says)
    uint64_t frame_data_bytes = 0;  // new only: low | high << 32; the old header has no frame data size
    uint32_t terminating_bytes = 0; // new: nTerminatingDataBytes; old: nTerminatingBytes
    std::array<uint8_t, 16> md5{};  // new only

    // APE_HEADER / APE_HEADER_OLD
    uint16_t compression_level = 0;
    uint16_t format_flags = 0;
    uint32_t blocks_per_frame = 0;  // new: stored; old: derived from the version and the level (digest, "The old format")
    uint32_t final_frame_blocks = 0;
    uint32_t total_frames = 0;
    uint16_t bits_per_sample = 0;   // new: stored; old: 8 (flag 1), 24 (flag 8) else 16
    uint16_t channels = 0;
    uint32_t sample_rate = 0;

    // old format only
    std::optional<uint32_t> peak_level;       // with HAS_PEAK_LEVEL
    std::optional<uint32_t> seek_elements;    // with HAS_SEEK_ELEMENTS: the stored number of seek entries

    // The parts in the file.  Empty ranges (length 0) are absent; each sits at its offset even then (the offset where it would be).
    ByteRange descriptor;           // new only: [start, start + descriptor_bytes)
    ByteRange header;               // new: APE_HEADER at descriptor_bytes (nHeaderBytes long); old: the header with its extras at start
    ByteRange seek_table;
    uint64_t seek_entries = 0;      // seek_table.length / 4
    ByteRange header_data;          // the WAV header of the original file
    ByteRange bit_table;            // old format below 3.81 only: one byte per frame behind the seek table
    uint64_t first_frame_offset = 0;

    // The end of the frame data and of the terminating data.  New format: first_frame_offset + frame_data_bytes (+ terminating_bytes); absent if the
    // 64-bit sum overflows.  Old format: unknown (the header has no frame data size), both absent.
    std::optional<uint64_t> frames_end;
    std::optional<uint64_t> terminating_end;
    // New format: the frame data (the terminating data) do not end inside the file (an overflowing sum counts as past the file).  The codec does not
    // throw for them; the reader decides what to do.  False in the old format.
    bool frames_past_file = false;
    bool terminating_past_file = false;

    // The offset of the first part in front of the frames (seek table, header data, bit table) that does not end inside the file (deviation 2, owner
    // 2026-10-17): it and every part behind it are cut at the end of the file, the frames start there; absent when they all fit.  It lies inside the
    // file: the tags at the end are searched behind it.
    std::optional<uint64_t> cut_at;

    // (total_frames - 1) * blocks_per_frame + final_frame_blocks per channel; 0 for zero frames.  64-bit checked arithmetic.
    uint64_t total_blocks() const;

    // Whether the header can hold the block count (deviation 4): no frames, or a final frame of 1 to blocks_per_frame blocks (so blocks_per_frame is not 0).
    bool frame_blocks_valid() const noexcept {
        return total_frames == 0 || (final_frame_blocks >= 1 && final_frame_blocks <= blocks_per_frame);
    }
};

// The blocks per frame of the old format, which does not store them: 73728 x 4 from version 3950, 73728 from 3900 (and from 3800 with a compression
// level of 4000 or more), else 9216.
uint32_t ape_old_blocks_per_frame(uint16_t version, uint16_t compression_level) noexcept;

// The first "MAC " at `from` or up to `max_scan` bytes behind it that is followed by a version in 3800..3990 (M2.6e deviation 3, owner 2026-10-17: a
// magic with another version behind it is skipped); nullopt if there is none.  The reference implementation's FindDescriptor scans 1 MiB for the magic
// (digest, "The layout": "[junk] any bytes before the descriptor").  Reads at most max_scan + 6 bytes, in pieces.
std::optional<uint64_t> find_ape_magic(const ByteSource& src, uint64_t from, uint64_t max_scan);

// Parses the header of the file at `start` (where "MAC " must stand).  Throws Failure:
//   Truncated          the source ends inside the magic, the descriptor, the header or the old format's extras;
//   UnsupportedFormat  the magic is not "MAC " or the version is outside 3800..3990 (Decision 1: the reader reports it, the probe still says Monkey's Audio);
//   InvalidStructure   descriptor_bytes < 52 or header_bytes < 24.
// A seek table, header data or bit table that does not end inside the file is cut at the end of the file and reported (deviation 2, owner 2026-10-17;
// `cut_at`); the stored sizes are kept.
// `problems` (may be null): such a part, a seek table with fewer entries than frames (the entries in the file), zero frames, zero channels or sample
// rate, obsolete format flags in a new-format file, both bit flags in an old file, a frame data / terminating data size that runs past the file.
ApeHeader parse_ape_header(const ByteSource& src, uint64_t start, std::vector<std::string>* problems = nullptr);

}  // namespace ag4
