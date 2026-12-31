// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The codec of raw AAC files (M2.6h, digest docs/formats/aac-sources.md, plan docs/formats/aac.md): the 7-byte ADTS header
// (9 with the CRC), the ADIF header, the program config element (PCE, shared with the MP4 AudioSpecificConfig parser), the walk over the frames of an
// ADTS stream with its resynchronisation, the search for the first frame and the duration estimate.  AG4 never decodes: this is all the AAC syntax
// it reads.
//
// Pure functions of byte spans and of a ByteSource region [begin, end): no model, no reader, no dispatch.  Every size from the file is combined in
// 64-bit checked arithmetic and checked against the region (L3); every walk has a linear bound (L11): a frame is at least 7 bytes, a search
// examines at most the bytes its options allow and a gap or the whole walk that needs more ends with a distinct status instead of an error.  The
// unit states facts and does not decide: what is wrong is reported as issues and in the result structures; the reader decides.

#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

class BitReader;

inline constexpr size_t kAdtsHeaderSize = 7;          // without the CRC
inline constexpr size_t kAdtsHeaderSizeCrc = 9;       // protection_absent 0: the 16-bit CRC follows
inline constexpr uint32_t kAdtsMaxFrameLength = 8191; // 13 bits
inline constexpr unsigned kAdtsVariableRate = 0x7FF;  // adts_buffer_fullness: variable bit rate
inline constexpr unsigned kAdtsMaxSamplingIndex = 12; // 13 to 15 are reserved
inline constexpr uint32_t kAacSamplesPerBlock = 1024;
// The longest ADIF header a file can have: 16 program config elements of at most 306 bytes (385 bits of lists, 255 bytes of comment) and 20 bits of
// buffer fullness each, and the fixed part with the copyright id.  A reader that reads this many bytes at the ADIF magic never sees a cut header
// that the file does not have.
inline constexpr size_t kAdifMaxHeaderSize = 6 * 1024;

// ---- the tables

// The sampling frequency of an index 0..12; 0 for the reserved 13..15 (and above).
uint32_t aac_sample_rate(unsigned index) noexcept;

// The channels of an ADTS channel_configuration 1..7 (7 is 8 channels); 0 for 0 (the layout is in a PCE).
uint32_t aac_channels_of_configuration(unsigned configuration) noexcept;

// ---- the program config element

struct AacPceElement {
    bool cpe = false;      // channel pair element (2 channels), else a single channel element
    uint8_t tag = 0;
};

// program_config_element(): the channel layout for channel configuration 0.
struct AacProgramConfig {
    uint8_t instance_tag = 0;
    uint8_t object_type = 0;                // AOT - 1
    uint8_t sampling_frequency_index = 0;
    std::vector<AacPceElement> front, side, back;
    std::vector<uint8_t> lfe;               // the element instance tags
    std::vector<uint8_t> assoc_data;
    std::vector<AacPceElement> coupling;    // cpe = is_ind_sw_cce
    std::optional<uint8_t> mono_mixdown, stereo_mixdown;
    std::optional<uint8_t> matrix_mixdown;  // matrix_mixdown_idx (2 bits)
    bool pseudo_surround = false;
    std::string comment;
    uint32_t channels = 0;                  // front + side + back (2 per pair) + lfe
};

// Reads a program_config_element() at the position of `r`; the byte alignment inside it is relative to the start of the span `r` reads (the
// AudioSpecificConfig in MP4, the ADIF header, the raw data block in ADTS).  false: ran out of bits (the elements read so far are in `pce`, the
// channels stay 0).  Written in the layout of mutagen.aac.ProgramConfigElement and the digest; widths: element_instance_tag 4, object_type 2,
// sampling_frequency_index 4, the counts front 4 / side 4 / back 4 / LFE 2 / associated data 3 / valid coupling channels 4, three mixdown flags
// (mono 4 bits, stereo 4, matrix 2 + 1), the lists (is_cpe 1 + tag 4 per front, side and back element; 4 bits per LFE and associated data; is_ind_sw
// 1 + tag 4 per coupling channel), the alignment, an 8-bit comment length and the comment.
bool read_aac_program_config(BitReader& r, AacProgramConfig& pce);

// What went wrong in a parse of a header (the codec states it; the reader decides).
enum class AacFault : uint8_t {
    None,
    Truncated,   // the bytes end inside the header or the PCE
    BadMagic,    // ADIF: the first four bytes are not "ADIF"
    NotPce,      // an ADTS raw data block: id_syn_ele is not 5 (the PCE)
};

struct AacPceParse {
    AacFault fault = AacFault::Truncated;
    AacProgramConfig pce;    // valid for None; for Truncated the elements read so far
};

// The PCE at the start of an ADTS raw data block (`block` begins at its first byte, behind the 7 or 9 header bytes): the three bits of id_syn_ele
// (5 = ID_PCE), then the element; the alignment counts from the first bit of the block.  NotPce for another element, Truncated if the bytes end.
AacPceParse parse_adts_raw_block_pce(std::span<const std::byte> block);

// ---- the ADTS header

// The part of the header that is the same in every frame of a stream (the plan's definition: ID, profile, rate index, channel configuration; a
// changed protection_absent or private bit is not a different stream).
struct AdtsFixedHeader {
    uint8_t id = 0;
    uint8_t profile = 0;
    uint8_t sampling_frequency_index = 0;
    uint8_t channel_configuration = 0;
    friend constexpr bool operator==(const AdtsFixedHeader&, const AdtsFixedHeader&) = default;
};

struct AdtsHeader {
    bool mpeg2 = false;                  // the ID bit: 1 = MPEG-2 AAC, 0 = MPEG-4
    bool protection_absent = true;       // false: a CRC follows the header
    uint8_t profile_bits = 0;            // as stored
    uint8_t audio_object_type = 0;       // profile_bits + 1: 1 Main, 2 LC, 3 SSR, 4 LTP
    uint8_t sampling_frequency_index = 0;   // 0..12
    uint32_t sample_rate = 0;
    bool private_bit = false;
    uint8_t channel_configuration = 0;   // as stored (0 = the layout is in a PCE)
    uint32_t channels = 0;               // 0 for configuration 0
    bool original_copy = false;
    bool home = false;
    bool copyright_id_bit = false;
    bool copyright_id_start = false;
    uint32_t frame_length = 0;           // bytes, header and CRC included; at least header_length
    uint32_t buffer_fullness = 0;        // 11 bits
    bool variable_rate = false;          // buffer_fullness is 0x7FF
    uint32_t raw_data_blocks = 1;        // the stored field + 1
    uint32_t header_length = 7;          // 7, or 9 with the CRC
    uint32_t samples = 1024;             // raw_data_blocks * 1024

    AdtsFixedHeader fixed() const noexcept { return {static_cast<uint8_t>(mpeg2 ? 1 : 0), profile_bits, sampling_frequency_index, channel_configuration}; }
};

// Parses the 7 bytes at the start of `bytes` (more are ignored).  nullopt (no frame): fewer than 7 bytes, a sync word that is not 0xFFF, a layer that
// is not 00, a sampling frequency index of 13 to 15, a frame length below the header length (7, or 9 with the CRC).  The CRC is not checked.
std::optional<AdtsHeader> parse_adts_header(std::span<const std::byte> bytes) noexcept;

// ---- the ADIF header

struct AdifHeader {
    bool copyright_id_present = false;
    std::array<uint8_t, 9> copyright_id{};   // 72 bits, zero without the flag
    bool original_copy = false;
    bool home = false;
    uint8_t bitstream_type = 0;              // 0 = constant rate, 1 = variable rate
    uint32_t bit_rate = 0;                   // 23 bits: CBR the rate, VBR the peak; 0 = unknown (Library of Congress)
    uint32_t pce_count = 0;                  // the stored field + 1
    std::vector<uint32_t> buffer_fullness;   // 20 bits per element, constant rate only (empty for variable rate)
    std::vector<AacProgramConfig> pces;      // pce_count of them
    uint64_t header_size = 0;                // bytes from the magic to the first byte of the raw data blocks (the bits end byte-aligned)

    bool variable_rate() const noexcept { return bitstream_type != 0; }
};

struct AdifParse {
    AacFault fault = AacFault::Truncated;
    AdifHeader header;       // valid for None; for Truncated the fields read so far
};

// Parses the header at the start of `bytes` (the magic included; more bytes are ignored; at most kAdifMaxHeaderSize are ever needed).  BadMagic if
// the bytes do not start with "ADIF" (fewer than four bytes that match as far as they go: Truncated); Truncated if they end inside the header or a
// PCE.  The byte alignment inside each PCE counts from the "A" of the magic.
AdifParse parse_adif_header(std::span<const std::byte> bytes);

// ---- the issues of the walk

enum class AacIssueKind : uint8_t {
    FixedHeaderChange,   // warning: a frame of another stream (rate, channels, profile or ID differs) where a frame of this one was expected
    DamagedRegion,       // warning: bytes that are no frame, no tag and no frame of another stream's header run
    CutFrame,            // warning: a frame whose length runs past the region; it is not counted
    Id3v2Inside,         // information: an ID3v2 tag between two frames (concatenated tagged files); it is no frame and not counted
    SearchLimit,         // warning: a gap needed more bytes than the options allow; the walk stops
};

struct AacIssue {
    Severity severity = Severity::Info;
    uint64_t position = 0;
    AacIssueKind kind = AacIssueKind::DamagedRegion;
    std::string text;
};

// ---- the ADTS walk

enum class AdtsRegionKind : uint8_t {
    Damaged,   // bytes that belong to no frame of the stream (junk, a frame of another stream, a few bytes at the end)
    Id3v2,     // an ID3v2 tag between frames
    Cut,       // the last frame, cut by the end of the region
};

struct AdtsRegion {
    AdtsRegionKind kind = AdtsRegionKind::Damaged;
    uint64_t offset = 0;
    uint64_t length = 0;
};

enum class AdtsWalkStatus : uint8_t {
    Complete,          // the walk reached the end of the region
    GapTooLong,        // a gap would need more than max_gap_scan bytes to resynchronise: the walk stopped at the gap (stopped_at)
    ScanBudgetExceeded // the bytes examined in all gaps would exceed max_scan_total: the walk stopped (stopped_at)
};

struct AdtsWalkOptions {
    uint64_t max_gap_scan = Limits{}.max_scan_without_structure;       // the bytes examined to resynchronise after one gap
    uint64_t max_scan_total = Limits{}.max_scan_bytes_per_analysis;    // the bytes examined to resynchronise in all gaps together
    uint32_t max_regions = 10000;     // the regions kept; further ones are counted in regions_dropped
    uint32_t max_issues = 1000;       // the issues kept; further ones are counted in issues_dropped

    static AdtsWalkOptions from(const Limits& limits) noexcept {
        AdtsWalkOptions o;
        o.max_gap_scan = limits.max_scan_without_structure;
        o.max_scan_total = limits.max_scan_bytes_per_analysis;
        return o;
    }
};

struct AdtsWalk {
    AdtsWalkStatus status = AdtsWalkStatus::Complete;
    uint64_t stopped_at = 0;          // not Complete: where the walk stopped (the start of the gap)
    uint64_t frames = 0;              // counted frames: those of the stream that fit the region
    uint64_t blocks = 0;              // raw data blocks of those frames
    uint64_t samples = 0;             // blocks * 1024
    uint64_t frame_bytes = 0;         // the bytes of those frames
    bool variable_rate = false;       // any counted frame has the buffer fullness 0x7FF
    bool has_frames = false;
    uint64_t first_frame = 0;         // the offset of the first counted frame (has_frames)
    uint64_t frames_end = 0;          // the end of the last counted frame
    uint64_t id3v2_bytes = 0;         // ID3v2 tags between frames: no frames, not counted
    uint64_t damaged_bytes = 0;       // Damaged regions
    uint64_t cut_bytes = 0;           // the cut last frame
    uint64_t scanned = 0;             // the bytes examined to resynchronise (the work beyond the hops)
    std::vector<AdtsRegion> regions;  // in order; the gaps and tags, never overlapping, the frames between them are not listed
    uint64_t regions_dropped = 0;
    std::vector<AacIssue> issues;
    uint64_t issues_dropped = 0;
};

// Walks the frames of the stream whose fixed header is `stream` (the first frame's) in [begin, end) (clipped to the source): each frame ends where the
// next begins (a hop of frame_length).  Where the next position is no frame of the stream the walk reports and resynchronises: an ID3v2 tag ("ID3",
// version 2 to 4, a synchsafe size, the tag inside the region) is an information and a region and is skipped; any other bytes are skipped up to the next
// position that starts a frame of the stream (a valid header with the stream's fixed header, whole inside the region) which is followed by another
// valid header with the stream's fixed header or ends exactly at the end of the region; they are a damaged region (a frame with another stream's
// fixed header gets a FixedHeaderChange warning).  An ID3v2 tag found while searching ends the gap as well.  A frame that runs past the end of the region is a warning, not counted; when no frame
// follows it, it is the cut last frame.  Fewer than 7 bytes at the end are damaged.  The work is bounded by the options (AdtsWalkStatus).
AdtsWalk walk_adts(const ByteSource& src, uint64_t begin, uint64_t end, const AdtsFixedHeader& stream, const AdtsWalkOptions& options);

// The estimate of the samples of an audio range of an ADTS stream from its size and the average frame of the first frames (the plan's Decision 1, the
// default; mutagen takes 100 frames): floor(size * blocks * 1024 / bytes) of the first `sample_frames` frames that follow each other from `begin`
// with the stream's fixed header (the sampled frames stop at the first position that is no frame).  `ok` is false without a frame at `begin`.
struct AdtsEstimate {
    bool ok = false;
    uint32_t frames = 0;          // the frames looked at
    uint64_t bytes = 0;           // their bytes
    uint64_t blocks = 0;          // their raw data blocks
    uint64_t samples = 0;         // the estimate for the region
    bool variable_rate = false;   // one of the frames looked at has the buffer fullness 0x7FF (Task 5: the reader's vbr without the walk)
};
AdtsEstimate estimate_adts_samples(const ByteSource& src, uint64_t begin, uint64_t end, const AdtsFixedHeader& stream, uint32_t sample_frames = 100);

// ---- the first frame

enum class AacStartKind : uint8_t { None, Adts, Adif };

struct AacStart {
    AacStartKind kind = AacStartKind::None;
    uint64_t offset = 0;                 // of the first frame, or of the ADIF magic
    std::optional<AdtsHeader> header;    // Adts: the header there
    uint64_t skipped = 0;                // offset - begin
    uint64_t scanned = 0;                // the positions examined
    bool exhausted = false;              // None: the search stopped at max_scan, the region goes on
};

// Directly at `begin` one valid frame header (the frame may run past the region) or the ADIF magic is enough.  Else the first position within
// begin + max_scan (inclusive) that starts the ADIF magic or a chain of three frames with the same fixed header, each whole inside [begin, end) (the
// last may end exactly at `end`).
AacStart find_first_adts_frame(const ByteSource& src, uint64_t begin, uint64_t end, uint64_t max_scan);

}  // namespace ag4
