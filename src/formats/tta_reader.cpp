// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/tta_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/container_tags.hpp"
#include "formats/tag_extents.hpp"
#include "formats/tta.hpp"
#include "io/block_cache.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

// G5: the earliest byte a tag at the end may start at.  The end by the table holds when only tags are behind it, or when the bytes behind it that are no tag do not
// come from a cut: a file that was cut and tagged afterwards has that end inside its tags.
uint64_t scan_start(const ByteSource& src, const TtaTable& t, const Limits& limits) {
    if (t.state != TtaTableState::Ok) return t.begin;
    if (!t.frames_end || *t.frames_end > src.size()) return t.end;
    const uint64_t end = *t.frames_end;
    if (find_trailing_tags(src, end, limits).audio_end == end) return end;
    return find_trailing_tags(src, t.end, limits).audio_end >= end ? end : t.end;
}

class TtaReader {
public:
    TtaReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run() {
        const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
        start_ = leading.audio_start;
        const Chunk c = read_chunk(src_, start_, kTtaHeaderSize);
        budget_.scan_bytes.add(c.data.size());
        try {
            h_ = parse_tta_header(c.data);
        } catch (const Failure& f) {
            throw Failure(f.status(), f.what(), static_cast<int64_t>(start_), f.structure_path());
        }
        for (const TagExtent& t : leading.leading) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
        const TtaTable table = read_tta_table(src_, start_, h_, budget_);
        const TagExtents behind = find_trailing_tags(src_, scan_start(src_, table, limits_), limits_, m_.tags.size());
        const uint64_t end = parts(table, behind.audio_end);
        for (const TagExtent& t : behind.trailing) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));
        properties(end, behind.audio_end);
        m_.layout = layout_node(budget_, "file", {0, src_.size()}, Understanding::Understood, std::move(children_));
        charge_diagnostics(budget_, m_.diagnostics);
        assign_ids(m_);
        return std::move(m_);
    }

private:
    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    void leaf(std::string name, uint64_t begin, uint64_t end, Understanding state = Understanding::Understood) {
        if (end > begin) children_.push_back(layout_node(budget_, std::move(name), {begin, end - begin}, state));
    }

    // The nodes from the header up to `region_end` (the tags at the end, or the end of the file); returns the end of the audio.
    uint64_t parts(const TtaTable& t, uint64_t region_end) {
        leaf("header", start_, t.begin);
        const std::string limit = "the tags at the end (or the end of the file) at " + std::to_string(region_end);
        const uint64_t table_end = std::min(t.end, region_end);
        const bool whole = t.state == TtaTableState::Ok;
        leaf("seek table", t.begin, table_end, whole ? Understanding::Understood : Understanding::Damaged);
        if (t.state == TtaTableState::Cut || (t.state == TtaTableState::WrongCrc && t.end > region_end)) {
            m_.audio_cut = true;
            warn(t.begin, "seek table", "the seek table is cut: it should end at " + std::to_string(t.end) + ", behind " + limit);
        } else if (t.state == TtaTableState::WrongCrc) {
            warn(t.begin, "seek table", "the checksum of the seek table does not match: the audio reaches to " + limit);
        } else if (t.state == TtaTableState::TooLarge) {
            warn(t.begin, "seek table", "the seek table of " + std::to_string(t.end - t.begin) + " bytes is not read: the audio reaches to " + limit);
        }
        uint64_t end = region_end;
        if (whole && (!t.frames_end || *t.frames_end > region_end)) {
            m_.audio_cut = true;
            warn(t.begin, "frames", "the frames are cut: they should end at " + (t.frames_end ? std::to_string(*t.frames_end) : std::string("a position past 2^64")) + ", behind " + limit);
        } else if (whole) {
            end = *t.frames_end;
        }
        leaf("frames", table_end, end);
        if (end < region_end) {
            warn(end, "frames", std::to_string(region_end - end) + " bytes behind the last frame are neither audio nor a tag");
            leaf("unaccounted data", end, region_end, Understanding::Opaque);
        }
        return end;
    }

    void properties(uint64_t end, uint64_t region_end) {
        FormatInfo& f = m_.format;
        f.container = Container::Tta;
        f.codec = Codec::Tta;
        f.version = 1;
        f.profile = h_.format;
        f.confidence = 100;
        if (!h_.crc_ok) warn(start_, "header", "the checksum of the header does not match: its values may be wrong");
        if (h_.format == kTtaEncrypted) m_.diagnostics.add(Severity::Info, start_, "header", "the audio is encrypted: it plays with a password only");
        else if (h_.format != 1) warn(start_, "header", "audio format " + std::to_string(h_.format) + ": only 1 (plain) and 2 (encrypted) are known");

        AudioProperties& a = m_.audio;
        a.sample_rate = h_.rate;
        if (h_.channels == 0 || h_.channels > 255) warn(start_, "header", "the header has " + std::to_string(h_.channels) + " channels");
        else a.channels = static_cast<uint8_t>(h_.channels);
        a.mode = a.channels == 1 ? ChannelMode::Mono : (a.channels == 2 ? ChannelMode::Stereo : (a.channels > 2 ? ChannelMode::Multichannel : ChannelMode::Unknown));
        a.bits_per_sample = h_.bits;
        if (h_.bits == 0) warn(start_, "header", "the header has 0 bits per sample");
        const bool rate_valid = h_.rate <= static_cast<uint32_t>(INT32_MAX);
        if (!rate_valid) warn(start_, "header", "the sample rate " + std::to_string(h_.rate) + " is above 2147483647: the duration is unknown");
        else if (h_.rate == 0 || h_.samples == 0) warn(start_, "header", std::string("the header has no ") + (h_.rate == 0 ? "sample rate" : "samples") + ": the duration is unknown");
        else a.samples = h_.samples;
        a.samples_exact = a.samples > 0;   // the header counts them
        a.vbr = true;
        uint64_t scaled = 0;
        uint32_t rate = 0;
        if (a.samples > 0 && checked_mul(end - start_, uint64_t{8} * a.sample_rate, scaled) && checked_narrow(scaled / a.samples, rate)) a.bitrate_average = rate;
        a.bitrate_nominal = a.bitrate_average;

        m_.audio_ranges.exact = true;
        m_.audio_ranges.limit = region_end;
        m_.audio_ranges.ranges = {{start_, end - start_}};   // the header is in the file
    }

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;
    FileModel m_;
    TtaHeader h_;
    uint64_t start_ = 0;
    std::vector<LayoutNode> children_;
};

}  // namespace

uint64_t tta_tag_scan_start(const ByteSource& file, uint64_t audio_start) {
    const Limits limits;
    Budget budget(limits);
    const Chunk c = read_chunk(file, audio_start, kTtaHeaderSize);
    return scan_start(file, read_tta_table(file, audio_start, parse_tta_header(c.data), budget), limits);
}

FileModel read_tta(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return TtaReader(src, options).run();
}

}  // namespace ag4
