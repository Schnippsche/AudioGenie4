// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The FileModel of concept 5.2: what a reader found out about a file, as plain values.  A reader is a pure function of a ByteSource and a
// Limits value and returns one; nothing in here refers back to the file.  Tags and pictures come with the tag codecs (M2.3).

#include "core/enums.hpp"
#include "model/range.hpp"
#include "model/tags.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ag4 {

// What a file is (concept 5.2 "Identity"; the name Identity is the file identity of the I/O layer, io/identity.hpp).
struct FormatInfo {
    Container container = Container::Unknown;
    Codec codec = Codec::Unknown;
    uint32_t raw_codec_id = 0;  // WAV format tag, MP4 sample entry 4CC, ... where there is one
    uint32_t version = 0;       // MPEG audio: 10, 20, 25 (MPEG 1, 2, 2.5); MP4: the major brand (4CC, 0 without ftyp); Monkey's Audio: the version x 1000;
                                // WavPack: the stream version (0x402 to 0x410); Ogg Opus: the OpusHead version byte (0 for the other Ogg codecs);
                                // AAC: 20 (MPEG-2: the ADTS ID bit 1, and ADIF) or 40 (MPEG-4: the ID bit 0); Musepack: the stream version, 7 or 8
    uint8_t layer = 0;          // MPEG audio: 1 to 3
    uint16_t profile = 0;       // MP4 mp4a: the MPEG-4 audio object type (2 AAC LC, 5 SBR, 29 PS, ...); Monkey's Audio: the compression level
                                // (1000 fast, 2000 normal, 3000 high, 4000 extra high, 5000 insane, as stored); WavPack: 1 lossless or 2 hybrid, plus 0x10
                                // floating point and 0x20 DSD; AAC (ADTS, ADIF): the audio object type (1 Main, 2 LC, 3 SSR, 4 LTP); Musepack: the quality in eighths (80 is
                                // "Standard", 0 unknown); 0 elsewhere
    uint8_t confidence = 0;     // 0 to 100
};

struct AudioProperties {
    uint32_t sample_rate = 0;
    uint8_t channels = 0;
    ChannelMode mode = ChannelMode::Unknown;
    uint32_t speaker_mask = 0;
    uint16_t bits_per_sample = 0;    // 0 for coded formats
    uint64_t samples = 0;            // per channel; the duration is samples / sample_rate (exact, no float)
    bool samples_exact = false;      // false: estimated from the size
    uint32_t bitrate_average = 0;    // bit/s
    uint32_t bitrate_nominal = 0;    // bit/s
    bool vbr = false;
    uint32_t encoder_delay = 0;      // samples; 0 if unknown
    uint32_t encoder_padding = 0;    // samples; 0 if unknown
    uint32_t rate_multiplier = 0;    // WavPack DSD: 1 << shift of the sub-block 0x0e (1 without it), sample_rate is the header rate x this; 0 elsewhere
    int32_t output_gain_q8 = 0;      // Opus (M2.6g, Decision 6): the output gain of OpusHead in Q7.8 dB, a property, never applied; 0 elsewhere
    uint32_t input_sample_rate = 0;  // Opus (M2.6g, Decision 6): the input sample rate of OpusHead (informational, 0 = unspecified); 0 elsewhere
};

enum class Severity : uint8_t { Info = 1, Warning };

struct Diagnostic {
    Severity severity = Severity::Info;
    uint64_t position = 0;
    std::string structure_path;
    std::string text;
};

// A list that keeps the first kMaxEntries entries and counts the others, so that a damaged file cannot make the list grow without bound
// and the result does not depend on anything but the file.
class Diagnostics {
public:
    static constexpr size_t kMaxEntries = 1000;

    void add(Severity severity, uint64_t position, std::string structure_path, std::string text);
    const std::vector<Diagnostic>& entries() const noexcept { return entries_; }
    size_t dropped() const noexcept { return dropped_; }

private:
    std::vector<Diagnostic> entries_;
    size_t dropped_ = 0;
};

// The byte ranges of the audio data (concept 8).  `exact` is false for the structural description that the analysis gives.
struct AudioRanges {
    std::vector<ByteRange> ranges;  // sorted, disjoint, not empty (MP4: in sample order, disjoint and inside the file; concept 8)
    bool exact = false;
    bool in_sample_order = false;   // MP4 (concept 8, M2.6c Decision 7): the ranges are in the order of the samples, not sorted by offset
    uint64_t limit = 0;             // where the audio has to end at the latest (in front of the tags at the end): the bound of an exact computation
    // What the exact computation found that the analysis does not read (M2.6g Task 7, owner's decision D3: the Ogg walk over every page reports the
    // damage in the middle of the file, aggregated).  Empty in the ranges of a model.  The handle keeps them with its lazily computed ranges, and
    // ag4_get_diagnostics appends them to the analysis's once the ranges (or the digest) were computed.
    Diagnostics diagnostics;
};

enum class Understanding : uint8_t { Understood = 1, Opaque, Damaged };

// The container as a tree of byte ranges (boxes, chunks, pages, objects).
struct LayoutNode {
    std::string name;
    ByteRange range;
    Understanding state = Understanding::Understood;
    std::vector<LayoutNode> children;
};

struct FileModel {
    FormatInfo format;
    AudioProperties audio;
    AudioRanges audio_ranges;
    LayoutNode layout;
    Diagnostics diagnostics;
    std::vector<TagInstance> tags;      // in file order (MP4: the file level and the movie first, then the tracks; mp4_reader.hpp)
    std::vector<PictureInfo> pictures;  // the pictures of all tags, in file order
    // Monkey's Audio and WavPack (step 7a, B8): the audio should reach further than the tags at the end or the end of the file; a header part in front of the
    // frames that is cut counts too.  The other readers leave it false.
    bool audio_cut = false;
};

// Sorted, disjoint (touching ranges are fine), no empty range, every range inside [0, file_size], no overflow.  With in_sample_order (MP4) the
// ranges need not ascend: disjoint (touching is fine), not empty and inside the file is checked on a sorted copy.
bool ranges_valid(const AudioRanges& ranges, uint64_t file_size) noexcept;

// The root lies inside the file, every child inside its parent, the children sorted and disjoint.
bool layout_is_consistent(const LayoutNode& root, uint64_t file_size) noexcept;

// The sum of the lengths of the leaves (a node without children counts itself); a layout that accounts for every byte of the file has
// the size of the file.
uint64_t layout_covered_bytes(const LayoutNode& node) noexcept;

// samples * 1000 / sample_rate rounded down; 0 without a sample rate; UINT64_MAX if the product does not fit.
uint64_t duration_ms(const AudioProperties& audio) noexcept;

}  // namespace ag4
