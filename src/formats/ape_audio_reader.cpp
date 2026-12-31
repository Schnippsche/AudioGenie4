// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/ape_audio_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/ape_audio.hpp"
#include "formats/container_tags.hpp"
#include "formats/tag_extents.hpp"
#include "io/block_cache.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

// Where the search for the tags at the end starts: behind the parts in front of the frames, or at the first of them that is cut (deviation 2).
uint64_t scan_start(const ApeHeader& h) { return h.cut_at.value_or(h.first_frame_offset); }

class ApeAudioReader {
public:
    ApeAudioReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run();

private:
    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    void info(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Info, position, path, std::move(text)); }
    void leaf(std::string name, uint64_t begin, uint64_t end, Understanding state = Understanding::Understood) {
        if (end > begin) children_.push_back(layout_node(budget_, std::move(name), {begin, end - begin}, state));
    }

    std::optional<uint64_t> find_magic(uint64_t from) const;
    void part(std::string name, const ByteRange& r, uint64_t region_end);
    void new_format_parts(uint64_t region_end);
    void old_format_parts(uint64_t region_end);
    void properties(uint64_t region_end);

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;
    FileModel m_;
    ApeHeader h_;
    std::vector<LayoutNode> children_;
    uint64_t frame_bytes_ = 0;   // the frame data inside the region (clamped): the base of the bit rate in the new format
};

// "MAC " directly at `from` (behind the tags at the start) is taken whatever its version: parse_ape_header reports a version outside 3800..3990
// (Decision 1).  Else the first "MAC " with such a version within limits.max_scan_without_structure bytes behind it (deviation 3; find_ape_magic).
std::optional<uint64_t> ApeAudioReader::find_magic(uint64_t from) const {
    const Chunk c = read_chunk(src_, from, 4);
    if (c.data.size() == 4 && std::memcmp(c.data.data(), "MAC ", 4) == 0) return from;
    return find_ape_magic(src_, from, limits_.max_scan_without_structure);
}

// A part in front of the frames, cut at the region (deviation 2: parse_ape_header cuts it at the end of the file, the tags at the end may lie in front).
void ApeAudioReader::part(std::string name, const ByteRange& r, uint64_t region_end) {
    leaf(std::move(name), std::min(r.offset, region_end), std::min(r.end(), region_end));
}

// The new format (digest, "The layout"): descriptor, header, seek table, header data, frames, terminating data.  The descriptor and the header are in the
// file (parse_ape_header throws otherwise); the other parts are clamped to the region and the clamping is reported.
void ApeAudioReader::new_format_parts(uint64_t region_end) {
    leaf("descriptor", h_.descriptor.offset, h_.descriptor.end());
    leaf("header", h_.header.offset, h_.header.end());
    part("seek table", h_.seek_table, region_end);
    part("header data", h_.header_data, region_end);
    const uint64_t first = std::min(h_.first_frame_offset, region_end);
    // an overflowing sum counts as past the file (ape_audio.hpp)
    const uint64_t frames_end = h_.frames_end ? std::min(*h_.frames_end, region_end) : region_end;
    const uint64_t term_end = h_.terminating_end ? std::min(*h_.terminating_end, region_end) : region_end;
    frame_bytes_ = frames_end - first;
    leaf("frames", first, frames_end);
    leaf("terminating data", frames_end, term_end);
    // the cross-check of the descriptor sizes against the tags at the end (deviation 1 of the plan is decided later; the range is concept 8's)
    if (!h_.terminating_end || *h_.terminating_end != region_end) {
        m_.audio_cut = m_.audio_cut || !h_.terminating_end || *h_.terminating_end > region_end;
        const std::string declared = h_.terminating_end ? std::to_string(*h_.terminating_end) : std::string("past 2^64");
        std::string text = "the descriptor sizes end at " + declared + ", the tags at the end (or the end of the file) start at " + std::to_string(region_end);
        if (!h_.frames_end || *h_.frames_end > region_end) text += ": the frame data are cut there";
        else if (!h_.terminating_end || *h_.terminating_end > region_end) text += ": the terminating data are cut there";
        else text += ": the bytes between them are not accounted for by the descriptor";
        text += "; the audio range runs to " + std::to_string(region_end);
        warn(h_.start, "descriptor", std::move(text));
    }
    leaf("unaccounted data", term_end, region_end, Understanding::Opaque);
}

// The old format (digest, "The old format"): the header with its extras, the WAV header, the seek table, the bit table below 3.81.  The header has no
// frame data size: the frames run to the tags at the end, the last nTerminatingBytes of that region are the terminating data when they fit.
void ApeAudioReader::old_format_parts(uint64_t region_end) {
    leaf("header", h_.header.offset, h_.header.end());
    part("header data", h_.header_data, region_end);
    part("seek table", h_.seek_table, region_end);
    part("bit table", h_.bit_table, region_end);
    const uint64_t first = std::min(h_.first_frame_offset, region_end);
    const uint64_t room = region_end - first;
    uint64_t frames_end = region_end;
    if (h_.terminating_bytes <= room) {
        frames_end = region_end - h_.terminating_bytes;
    } else {
        m_.audio_cut = true;
        warn(h_.start, "header", "the header counts " + std::to_string(h_.terminating_bytes) + " terminating bytes, " + std::to_string(room) +
                                     " bytes follow the header up to the tags at the end: they are taken as frames");
    }
    frame_bytes_ = frames_end - first;
    leaf("frames", first, frames_end);
    leaf("terminating data", frames_end, region_end);
}

FileModel ApeAudioReader::run() {
    const uint64_t size = src_.size();
    const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
    const uint64_t start = leading.audio_start;
    const std::optional<uint64_t> magic = find_magic(start);
    if (!magic)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "no \"MAC \" within " + std::to_string(limits_.max_scan_without_structure) + " bytes behind the tags at the start",
                      static_cast<int64_t>(start));

    std::vector<std::string> problems;
    h_ = parse_ape_header(src_, *magic, &problems);
    for (std::string& p : problems) {
        // the format flags of a new-format file are obsolete (digest): set, they change nothing the reader reports
        const bool obsolete_flags = p.rfind("obsolete format flags", 0) == 0;
        m_.diagnostics.add(obsolete_flags ? Severity::Info : Severity::Warning, h_.start, h_.new_format ? "descriptor" : "header", std::move(p));
    }

    for (const TagExtent& t : leading.leading) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    if (*magic > start) {
        warn(start, "junk", std::to_string(*magic - start) + " bytes in front of \"MAC \" are no tag: they are skipped (junk)");
        leaf("junk", start, *magic, Understanding::Opaque);
    }

    // The tags at the end, never inside the parts in front of the frames that are in the file; behind the first part that was cut at the end of the file
    // (deviation 2).  The region from "MAC " to the first of them is the audio range of concept 8.
    const TagExtents behind = find_trailing_tags(src_, scan_start(h_), limits_, m_.tags.size());
    const uint64_t region_end = behind.audio_end;
    m_.audio_cut = h_.cut_at.has_value();
    if (h_.new_format) new_format_parts(region_end);
    else old_format_parts(region_end);
    for (const TagExtent& t : behind.trailing) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));

    properties(region_end);
    m_.layout = layout_node(budget_, "file", {0, size}, Understanding::Understood, std::move(children_));
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

// Decisions 1 and 2 of the plan and the "Rules proposed from the sources": the values of the header, the duration from its block count (not exact),
// the audio range of concept 8.
void ApeAudioReader::properties(uint64_t region_end) {
    FormatInfo& f = m_.format;
    f.container = Container::MonkeysAudio;
    f.codec = Codec::Ape;
    f.raw_codec_id = 0;
    f.version = h_.version;
    f.profile = h_.compression_level;
    f.confidence = 100;

    AudioProperties& a = m_.audio;
    a.sample_rate = h_.sample_rate;
    if (h_.channels > 255) warn(h_.start, "header", "the file has " + std::to_string(h_.channels) + " channels, more than 255");
    else a.channels = static_cast<uint8_t>(h_.channels);
    a.mode = a.channels == 1 ? ChannelMode::Mono : (a.channels == 2 ? ChannelMode::Stereo : (a.channels > 2 ? ChannelMode::Multichannel : ChannelMode::Unknown));
    a.bits_per_sample = h_.bits_per_sample;
    // deviation 4 (owner 2026-10-17): values the header cannot have are warnings; a block count it cannot hold and a sample rate the C ABI cannot carry
    // (ag4_audio_properties.sample_rate is an int32_t) make the duration and the bit rate unknown (0), the other values stay
    if (a.bits_per_sample != 8 && a.bits_per_sample != 16 && a.bits_per_sample != 24 && a.bits_per_sample != 32)
        warn(h_.start, "header", std::to_string(a.bits_per_sample) + " bits per sample: not 8, 16, 24 or 32");
    const bool blocks_valid = h_.frame_blocks_valid();
    if (!blocks_valid)
        warn(h_.start, "header", "blocks per frame " + std::to_string(h_.blocks_per_frame) + ", final frame blocks " + std::to_string(h_.final_frame_blocks) +
                                     ": the final frame must hold 1 to blocks per frame blocks; the duration is unknown");
    const bool rate_valid = a.sample_rate <= static_cast<uint32_t>(INT32_MAX);
    if (!rate_valid) warn(h_.start, "header", "the sample rate " + std::to_string(a.sample_rate) + " is above 2147483647: the duration is unknown");
    a.samples = blocks_valid && rate_valid ? h_.total_blocks() : 0;   // 0 for zero frames: no audio (parse_ape_header reports it)
    a.samples_exact = false;
    a.vbr = true;

    // the average bit rate: the frame data (new format) or the audio range (old format, which has no frame data size) over the duration
    const uint64_t bytes = h_.new_format ? frame_bytes_ : region_end - h_.start;
    uint64_t bits = 0, scaled = 0;
    uint32_t rate = 0;
    if (a.samples > 0 && checked_mul(bytes, uint64_t{8}, bits) && checked_mul(bits, uint64_t{a.sample_rate}, scaled) && checked_narrow(scaled / a.samples, rate))
        a.bitrate_average = rate;
    a.bitrate_nominal = a.bitrate_average;

    // concept 8: everything between the tags at the start and the tags at the end, descriptor and seek table included; exact
    m_.audio_ranges.exact = true;
    m_.audio_ranges.in_sample_order = false;
    m_.audio_ranges.limit = region_end;
    m_.audio_ranges.ranges = {{h_.start, region_end - h_.start}};   // not empty: the header lies in front of region_end
}

}  // namespace

uint64_t ape_tag_scan_start(const ByteSource& file, uint64_t audio_start) { return scan_start(parse_ape_header(file, audio_start)); }

FileModel read_ape_audio(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return ApeAudioReader(src, options).run();
}

}  // namespace ag4
