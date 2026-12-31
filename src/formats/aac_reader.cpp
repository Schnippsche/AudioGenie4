// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/aac_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/aac.hpp"
#include "formats/container_tags.hpp"
#include "formats/tag_extents.hpp"
#include "io/block_cache.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr uint32_t kVersionMpeg2 = 20;   // the identity's version, in the manner of MPEG audio (10, 20, 25)
constexpr uint32_t kVersionMpeg4 = 40;
constexpr uint32_t kEstimateFrames = 100;   // the frames the estimate looks at (mutagen's number; aac.hpp)
constexpr size_t kReaderDiagnostics = 16;   // room in the diagnostics for the reader's own behind the walk's findings

ChannelMode mode_of(uint32_t channels) {
    return channels == 1 ? ChannelMode::Mono : (channels == 2 ? ChannelMode::Stereo : (channels > 2 ? ChannelMode::Multichannel : ChannelMode::Unknown));
}

// bytes * 8 * rate / samples in bit/s; 0 where it cannot be computed or does not fit.
uint32_t bit_rate(uint64_t bytes, uint32_t rate, uint64_t samples) {
    uint64_t bits = 0, scaled = 0;
    uint32_t out = 0;
    if (samples > 0 && checked_mul(bytes, uint64_t{8}, bits) && checked_mul(bits, uint64_t{rate}, scaled) && checked_narrow(scaled / samples, out)) return out;
    return 0;
}

const char* path_of(AacIssueKind k) {
    switch (k) {
        case AacIssueKind::FixedHeaderChange:
        case AacIssueKind::CutFrame: return "frame";
        case AacIssueKind::Id3v2Inside: return "id3v2";
        case AacIssueKind::DamagedRegion:
        case AacIssueKind::SearchLimit: break;
    }
    return "audio";
}

class AacReader {
public:
    AacReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run();

private:
    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    void info(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Info, position, path, std::move(text)); }
    LayoutNode node(std::string name, uint64_t begin, uint64_t end, Understanding state = Understanding::Understood, std::vector<LayoutNode> children = {}) {
        return layout_node(budget_, std::move(name), {begin, end - begin}, state, std::move(children));
    }
    void leaf(std::vector<LayoutNode>& to, std::string name, uint64_t begin, uint64_t end, Understanding state = Understanding::Understood) {
        if (end > begin) to.push_back(node(std::move(name), begin, end, state));
    }

    void adts(const AdtsHeader& h, uint64_t first, uint64_t region_end);
    void adts_channels(const AdtsHeader& h, uint64_t first, uint64_t region_end);
    void adts_walk(const AdtsHeader& h, uint64_t first, uint64_t region_end);
    AdifHeader adif_header(uint64_t first);
    void adif(const AdifHeader& h, uint64_t first, uint64_t region_end);

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;
    FileModel m_;
    std::vector<LayoutNode> children_;
};

// Decision 4: channel_configuration 0 takes the channels of the PCE at the start of the first raw data block, when the first frame has one block.
void AacReader::adts_channels(const AdtsHeader& h, uint64_t first, uint64_t region_end) {
    AudioProperties& a = m_.audio;
    a.channels = static_cast<uint8_t>(h.channels);   // at most 8 by the table
    if (h.channel_configuration != 0) return;
    if (h.raw_data_blocks != 1) {
        info(first, "frame", "channel configuration 0 and " + std::to_string(h.raw_data_blocks) +
                                 " raw data blocks in the first frame: the program config element is not read, the channels are unknown");
        return;
    }
    const uint64_t frame_end = std::min(first + h.frame_length, region_end);   // first + 8191 cannot overflow below the region end
    const uint64_t block = first + h.header_length;
    const Chunk c = block < frame_end ? read_chunk(src_, block, static_cast<size_t>(frame_end - block)) : Chunk{};
    budget_.scan_bytes.add(c.data.size());
    const AacPceParse p = parse_adts_raw_block_pce(c.data);
    if (p.fault == AacFault::None) {
        a.channels = static_cast<uint8_t>(p.pce.channels);   // at most 3 x 15 x 2 + 3 = 93
        return;
    }
    info(block, "frame", p.fault == AacFault::NotPce
                             ? "channel configuration 0 and the first raw data block does not start with a program config element: the channels are unknown"
                             : "channel configuration 0 and the program config element of the first raw data block is cut by the frame: the channels are unknown");
}

// Decision 1 with the walk: every frame of the audio range, exact; what the walk finds is reported and is a node.
void AacReader::adts_walk(const AdtsHeader& h, uint64_t first, uint64_t region_end) {
    AdtsWalkOptions o = AdtsWalkOptions::from(limits_);
    o.max_scan_total = budget_.scan_bytes.limit() - std::min(budget_.scan_bytes.limit(), budget_.scan_bytes.used());
    o.max_regions = kAacMaxRegionNodes;
    o.max_issues = static_cast<uint32_t>(Diagnostics::kMaxEntries - kReaderDiagnostics);
    const AdtsWalk w = walk_adts(src_, first, region_end, h.fixed(), o);
    // the regions and issues the walk keeps (bounded above) are held while they are used
    uint64_t held = memory_bytes<AdtsRegion>(w.regions.size()) + memory_bytes<AacIssue>(w.issues.size());
    for (const AacIssue& i : w.issues) held += i.text.size();
    const MemoryHold hold(budget_.memory, held);
    if (w.status == AdtsWalkStatus::ScanBudgetExceeded)
        throw Failure(AG4_WORK_BUDGET_EXCEEDED, "the walk over the ADTS frames searches more than " + std::to_string(limits_.max_scan_bytes_per_analysis) +
                                                    " bytes after damage", static_cast<int64_t>(w.stopped_at), "audio");
    budget_.scan_bytes.add(w.scanned);

    for (const AacIssue& i : w.issues) m_.diagnostics.add(i.severity, i.position, path_of(i.kind), i.text);
    if (w.issues_dropped > 0) info(first, "audio", std::to_string(w.issues_dropped) + " more findings of the walk are not kept");

    AudioProperties& a = m_.audio;
    a.samples = w.samples;
    a.samples_exact = w.status == AdtsWalkStatus::Complete;
    a.vbr = w.variable_rate;
    a.bitrate_nominal = bit_rate(w.frame_bytes, a.sample_rate, w.samples);

    // the layout: the runs of frames between the regions the walk lists
    const uint64_t walked_end = w.status == AdtsWalkStatus::Complete ? region_end : w.stopped_at;
    std::vector<LayoutNode> parts;
    uint64_t p = first;
    for (const AdtsRegion& r : w.regions) {
        leaf(parts, "frames", p, r.offset);
        const char* name = r.kind == AdtsRegionKind::Id3v2 ? "id3v2" : (r.kind == AdtsRegionKind::Cut ? "cut frame" : "damaged");
        leaf(parts, name, r.offset, r.offset + r.length, r.kind == AdtsRegionKind::Id3v2 ? Understanding::Opaque : Understanding::Damaged);
        p = r.offset + r.length;
    }
    if (w.regions_dropped > 0) {
        info(p, "audio", std::to_string(w.regions_dropped) + " more regions of the walk (damage, tags between frames) behind " + std::to_string(p) +
                             " are not listed in the layout");
        leaf(parts, "frames and gaps", p, walked_end, Understanding::Damaged);
    } else {
        leaf(parts, "frames", p, walked_end);
    }
    leaf(parts, "damaged", walked_end, region_end, Understanding::Damaged);   // not walked: the search limit (the walk warned)
    children_.push_back(node("audio", first, region_end, Understanding::Understood, std::move(parts)));
}

void AacReader::adts(const AdtsHeader& h, uint64_t first, uint64_t region_end) {
    FormatInfo& f = m_.format;
    f.container = Container::AacAdts;
    f.version = h.mpeg2 ? kVersionMpeg2 : kVersionMpeg4;
    f.profile = h.audio_object_type;

    AudioProperties& a = m_.audio;
    a.sample_rate = h.sample_rate;
    adts_channels(h, first, region_end);
    a.mode = mode_of(a.channels);

    if (options_.exact_frame_scan) {
        adts_walk(h, first, region_end);   // the walk reports a first frame that runs past the audio
    } else {
        if (h.frame_length > region_end - first)
            warn(first, "frame", "the first frame has a length of " + std::to_string(h.frame_length) + " bytes and runs past the end of the audio (" +
                                     std::to_string(region_end - first) + " bytes are left)");
        const AdtsEstimate e = estimate_adts_samples(src_, first, region_end, h.fixed(), kEstimateFrames);
        a.samples = e.samples;   // 0 without a whole first frame
        a.samples_exact = false;
        a.vbr = e.variable_rate;
        a.bitrate_nominal = bit_rate(e.bytes, a.sample_rate, e.blocks * kAacSamplesPerBlock);
        children_.push_back(node("audio", first, region_end, Understanding::Opaque));
    }
    a.bitrate_average = bit_rate(region_end - first, a.sample_rate, a.samples);
}

// The ADIF header of a file within `want` bytes; a cut header is Failure(Truncated).  `read`: the bytes read.
AdifHeader read_adif_header(const ByteSource& src, uint64_t first, size_t want, uint64_t& read) {
    const Chunk c = read_chunk(src, first, want);
    read = c.data.size();
    AdifParse p = parse_adif_header(c.data);
    if (p.fault != AacFault::None)
        throw Failure(AG4_TRUNCATED, "the ADIF header is cut: " + std::to_string(c.data.size()) + " bytes" +
                                         (c.data.size() < want ? " up to the end of the file" : " read") + " do not hold it",
                      static_cast<int64_t>(first), "header");
    return std::move(p.header);
}

// The header within kAdifMaxHeaderSize and limits.max_scan_without_structure bytes.
AdifHeader AacReader::adif_header(uint64_t first) {
    uint64_t read = 0;
    AdifHeader h = read_adif_header(src_, first, static_cast<size_t>(std::min<uint64_t>(kAdifMaxHeaderSize, limits_.max_scan_without_structure)), read);
    budget_.scan_bytes.add(read);
    return h;
}

void AacReader::adif(const AdifHeader& h, uint64_t first, uint64_t region_end) {
    FormatInfo& f = m_.format;
    f.container = Container::AacAdif;
    f.version = kVersionMpeg2;
    const AacProgramConfig& pce = h.pces.front();   // pce_count >= 1, all read
    f.profile = static_cast<uint16_t>(pce.object_type + 1);

    AudioProperties& a = m_.audio;
    a.sample_rate = aac_sample_rate(pce.sampling_frequency_index);
    if (a.sample_rate == 0)
        warn(first, "header", "the first program config element has the reserved sampling frequency index " + std::to_string(pce.sampling_frequency_index) +
                                  ": the sample rate is unknown");
    a.channels = static_cast<uint8_t>(pce.channels);   // at most 93
    a.mode = mode_of(a.channels);
    a.vbr = h.variable_rate();
    a.samples_exact = false;

    const uint64_t body_begin = first + h.header_size;   // inside the region: the tags at the end lie behind the header
    const uint64_t body = region_end - body_begin;
    if (h.bit_rate == 0) {
        info(first, "header", "the bit rate of the ADIF header is 0 (unknown): the duration is unknown");
    } else {
        // samples = body * 8 * rate / bit_rate, without overflow: (body / bit_rate) * 8 * rate + (body % bit_rate) * 8 * rate / bit_rate
        const uint64_t per = uint64_t{8} * a.sample_rate;   // below 2^20
        uint64_t whole = 0, samples = 0;
        if (checked_mul(body / h.bit_rate, per, whole) && checked_add(whole, (body % h.bit_rate) * per / h.bit_rate, samples)) a.samples = samples;
        a.bitrate_nominal = h.bit_rate;
        a.bitrate_average = h.bit_rate;
    }

    std::vector<LayoutNode> parts;
    parts.push_back(node("header", first, body_begin));
    leaf(parts, "raw data blocks", body_begin, region_end, Understanding::Opaque);
    children_.push_back(node("audio", first, region_end, Understanding::Understood, std::move(parts)));
}

FileModel AacReader::run() {
    const uint64_t size = src_.size();
    const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
    const uint64_t start = leading.audio_start;
    const AacStart s = find_first_adts_frame(src_, start, size, limits_.max_scan_without_structure);
    budget_.scan_bytes.add(s.scanned);
    if (s.kind == AacStartKind::None)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "no ADTS frame and no ADIF header within " + std::to_string(limits_.max_scan_without_structure) +
                                                  " bytes behind the tags at the start", static_cast<int64_t>(start));
    const uint64_t first = s.offset;
    std::optional<AdifHeader> adif_h;
    if (s.kind == AacStartKind::Adif) adif_h = adif_header(first);

    for (const TagExtent& t : leading.leading) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    if (first > start) {
        warn(start, "junk", std::to_string(first - start) + (adif_h ? " bytes in front of the ADIF header" : " bytes in front of the first frame") +
                                " are no tag: they are skipped (junk)");
        leaf(children_, "junk", start, first, Understanding::Opaque);
    }

    // The tags at the end, never inside the header of the first frame or the ADIF header; the region from the first frame to the first of them is the audio
    // range of concept 8.
    const uint64_t header_end = first + (adif_h ? adif_h->header_size : kAdtsHeaderSize);   // the rule of aac_tag_scan_start
    const TagExtents behind = find_trailing_tags(src_, header_end, limits_, m_.tags.size());
    const uint64_t region_end = behind.audio_end;

    m_.format.codec = Codec::Aac;
    m_.format.raw_codec_id = 0;
    m_.format.confidence = 100;
    if (adif_h) adif(*adif_h, first, region_end);
    else adts(*s.header, first, region_end);
    for (const TagExtent& t : behind.trailing) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));

    m_.audio_ranges.exact = true;
    m_.audio_ranges.in_sample_order = false;
    m_.audio_ranges.limit = region_end;
    m_.audio_ranges.ranges = {{first, region_end - first}};   // not empty: the first header lies in front of region_end
    m_.layout = layout_node(budget_, "file", {0, size}, Understanding::Understood, std::move(children_));
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

}  // namespace

bool is_aac_extension(std::string_view hint) {
    if (!hint.empty() && hint.front() == '.') hint.remove_prefix(1);
    std::string e(hint);
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == "aac" || e == "adts" || e == "adif";
}

uint64_t aac_tag_scan_start(const ByteSource& file, uint64_t audio_start) {
    const Chunk magic = read_chunk(file, audio_start, 4);
    if (parse_adif_header(magic.data).fault == AacFault::BadMagic) return audio_start + kAdtsHeaderSize;
    uint64_t read = 0;
    return audio_start + read_adif_header(file, audio_start, kAdifMaxHeaderSize, read).header_size;
}

FileModel read_aac(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return AacReader(src, options).run();
}

}  // namespace ag4
