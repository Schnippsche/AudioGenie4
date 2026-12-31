// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mpeg_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/container_tags.hpp"
#include "formats/mpeg_frame.hpp"
#include "formats/mpeg_scan.hpp"
#include "formats/mpeg_vbr.hpp"
#include "formats/tag_extents.hpp"
#include "io/block_cache.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {
namespace {

using namespace mpeg;

constexpr uint64_t kHeadWindow = 16 * 1024;

std::optional<FrameHeader> header_at(const ByteSource& src, uint64_t pos) {
    std::byte h[4];
    if (src.read_at(pos, h) != 4) return std::nullopt;
    return parse_frame_header(h);
}

// The frames of one stream that follow each other from `start` inside one read of at most `window` bytes (and in front of `limit`).
struct Profile {
    uint32_t bitrate_mask = 0;   // one bit per bit rate index that occurred
    bool padded = false;         // a frame had the padding bit
    uint32_t frames = 0;
};

Profile profile_chain(const ByteSource& src, uint64_t start, uint64_t limit, const FrameHeader& stream, uint64_t window) {
    Profile p;
    if (start >= limit) return p;
    const Chunk c = read_chunk(src, start, static_cast<size_t>(std::min(window, limit - start)));
    size_t i = 0;
    while (i + 4 <= c.data.size()) {
        const auto h = parse_frame_header(std::span<const std::byte, 4>(c.data.data() + i, 4));
        if (!h || !same_stream(stream, *h)) break;
        p.bitrate_mask |= 1u << h->bitrate_index;
        p.padded = p.padded || h->padding;
        ++p.frames;
        i += h->length;
    }
    return p;
}

// The length of a frame without padding is coefficient * bitrate / sample_rate (Layer I: in slots of 4 bytes).
uint64_t length_numerator(const FrameHeader& h) {
    const uint64_t coefficient = h.layer == Layer::I ? 12 : ((h.layer == Layer::II || h.version == Version::Mpeg1) ? 144 : 72);
    return coefficient * h.bitrate;
}

// AG3 PaddingRequired: an encoder that keeps the average frame length of the bit rate has to set the padding bit in some of `count` frames
// (the fractional part of the length times the number of frames is at least 1.5 bytes).
bool padding_required(const FrameHeader& h, uint32_t count) {
    if (count < 2 || h.sample_rate == 0) return false;
    const uint64_t fraction = length_numerator(h) % h.sample_rate;   // in units of 1 / sample_rate (of a slot)
    const uint64_t slot = h.layer == Layer::I ? 4 : 1;
    return fraction * slot * count * 2 >= 3ull * h.sample_rate;
}

// frames = audio_bytes / (samples * bitrate / 8 / sample_rate), rounded to the nearest whole frame.
uint64_t estimate_frames(uint64_t audio_bytes, const FrameHeader& h) {
    uint64_t numerator = 0;
    const uint64_t denominator = static_cast<uint64_t>(h.samples) * h.bitrate;
    if (denominator == 0 || !checked_mul(audio_bytes, static_cast<uint64_t>(8) * h.sample_rate, numerator)) return 0;
    return (numerator + denominator / 2) / denominator;
}

// bytes * 8 * sample_rate / (frames * samples per frame): the average bit rate in bit/s; 0 if it cannot be computed.
uint32_t average_bitrate(uint64_t bytes, uint64_t frames, const FrameHeader& h) {
    uint64_t numerator = 0, denominator = 0;
    if (frames == 0 || !checked_mul(bytes, static_cast<uint64_t>(8) * h.sample_rate, numerator) ||
        !checked_mul(frames, static_cast<uint64_t>(h.samples), denominator) || denominator == 0)
        return 0;
    const uint64_t value = numerator / denominator;
    return value > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(value);
}

std::string lower_extension(std::string_view hint) {
    std::string e(hint);
    if (!e.empty() && e.front() == '.') e.erase(0, 1);
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

const char* vbr_name(VbrKind k) {
    switch (k) {
        case VbrKind::Xing: return "Xing";
        case VbrKind::Info: return "Info";
        case VbrKind::Vbri: return "VBRI";
        case VbrKind::None: break;
    }
    return "VBR";
}

}  // namespace

uint8_t mpeg_confidence(std::string_view extension_hint) {
    const std::string e = lower_extension(extension_hint);
    if (e.empty()) return 90;
    if (e == "mp3" || e == "mp2" || e == "mp1" || e == "mpa" || e == "mpga") return 100;
    return 70;   // the extension names something else
}

MpegStream read_mpeg_stream(const ByteSource& src, uint64_t begin, uint64_t region_end, const ReaderOptions& options, Diagnostics& diagnostics) {
    const uint64_t audio_end = std::max(begin, region_end);
    Budget budget(options.limits);

    // the first run of three frames, in the first half of the region (AG3: "only 50 % of the file")
    const uint64_t region = audio_end - begin;
    const auto run = find_first_run(src, begin, begin + region / 2 + 1, budget);
    if (!run) throw Failure(AG4_UNSUPPORTED_FORMAT, "no MPEG audio frames: no run of three frames in the first half of the data");
    const FrameHeader& first = run->first;

    // a Xing, Info or VBRI header in the first frame: that frame is not audio, whether its numbers are used or not
    const Chunk first_bytes = read_chunk(src, run->start, first.length);
    const auto header_frame = parse_header_frame(first_bytes.data, first);
    uint64_t first_audio = header_frame ? std::min(run->start + first.length, audio_end) : run->start;
    bool header_used = false;
    bool rejected_vbr = false;
    if (header_frame) {
        const uint64_t audio_bytes = audio_end > run->start ? audio_end - run->start : 0;
        header_used = header_is_plausible(header_frame->vbr, first, audio_bytes);
        if (!header_used) {
            rejected_vbr = header_frame->vbr.kind != VbrKind::Info;
            diagnostics.add(Severity::Warning, run->start, "header frame",
                            std::string("the ") + vbr_name(header_frame->vbr.kind) + " header says " + std::to_string(header_frame->vbr.frames) +
                                " frames and " + std::to_string(header_frame->vbr.bytes) + " bytes, but the audio data have " +
                                std::to_string(audio_bytes) + " bytes: it does not describe this file and is not used");
        }
    }
    FrameHeader audio = first;   // the header of the first audio frame
    if (header_frame) {
        if (const auto h = header_at(src, first_audio); h && same_stream(first, *h)) audio = *h;
    }

    // Without a usable header the size tells the number of frames, unless the head and the tail of the audio say otherwise (AG3 3.0.1).
    bool walk = options.exact_frame_scan || rejected_vbr;
    bool no_padding = false;
    std::optional<Run> tail;
    if (!header_used) {
        const Profile head = profile_chain(src, first_audio, audio_end, first, kHeadWindow);
        bool searched_all = false;
        for (const uint64_t window : {16 * 1024ull, 32 * 1024ull, 128 * 1024ull}) {
            const uint64_t from = audio_end > first_audio + window ? audio_end - window : first_audio;
            tail = last_run(src, first, from, audio_end);
            if (tail) break;
            if (from == first_audio) {
                searched_all = true;
                break;
            }
        }
        Profile tail_profile;
        if (tail) tail_profile = profile_chain(src, tail->start, audio_end, first, audio_end - tail->start);
        const uint32_t mask = head.bitrate_mask | tail_profile.bitrate_mask;
        if ((mask & (mask - 1)) != 0) walk = true;                        // different bit rates: a VBR file without a header
        if (!tail && !searched_all) walk = true;                          // no frames in the last 128 KB: the size says nothing
        no_padding = !head.padded && padding_required(audio, head.frames);
        if (no_padding ? tail_profile.padded : (head.padded && !tail_profile.padded && padding_required(audio, tail_profile.frames)))
            walk = true;                                                  // joined files of different encoders
        if (no_padding && !walk)
            diagnostics.add(Severity::Info, first_audio, "audio", "the encoder sets no padding bit: the frames are shorter than the bit rate says");
    }

    uint64_t frames = 0;
    bool exact = false;
    bool stopped = false;   // the walk gave up in a long gap: `end` is behind the last frame in front of it
    uint64_t end = audio_end;
    bool vbr = false;
    uint32_t average = audio.bitrate;
    if (walk) {
        const WalkResult w = walk_frames(src, *run, audio_end, budget, header_frame.has_value(),
                                         options.exact_frame_scan ? GapRule::StopAtTotal : GapRule::StopAtLimit);
        frames = w.frames;
        exact = !w.stopped;
        stopped = w.stopped;
        end = std::max(w.end, first_audio);
        vbr = w.bitrates_differ;
        if (const uint32_t a = average_bitrate(end - first_audio, frames, audio); a != 0) average = a;
        if (w.lost_bytes > 0 && w.end > first_audio) {
            diagnostics.add(Severity::Warning, first_audio, "audio",
                            std::to_string(w.lost_bytes) + " bytes between the first frame and the end of the audio data are not frames");
        }
        if (w.stopped)
            diagnostics.add(Severity::Warning, end, "audio",
                            "no frame within " + std::to_string(w.searched) +
                                " bytes behind this position: the " + std::to_string(audio_end - end) +
                                " bytes up to the end were not searched further, the number of frames is that in front of it");
        if (w.cut_bytes > 0)
            diagnostics.add(Severity::Warning, w.end, "audio", "the last frame is cut: " + std::to_string(w.cut_bytes) + " bytes are not audio");
    } else if (header_used) {
        const VbrHeader& v = header_frame->vbr;
        vbr = v.kind != VbrKind::Info;
        if (v.has_bytes && v.bytes > 0) end = std::min(audio_end, run->start + v.bytes);
        end = std::max(end, first_audio);
        if (v.has_frames && v.frames > 0) {
            frames = v.frames;
            exact = true;
        } else {
            frames = estimate_frames(end - first_audio, audio);
        }
        if (vbr) {
            if (const uint32_t a = average_bitrate(end - first_audio, frames, audio); a != 0) average = a;
        }
    } else {
        if (tail && !tail->open_end && tail->end < audio_end) end = std::max(tail->end, first_audio);
        const uint64_t audio_bytes = end - first_audio;
        frames = no_padding ? audio_bytes / audio.length : estimate_frames(audio_bytes, audio);
    }

    MpegStream s;
    s.codec = first.layer == Layer::I ? Codec::Mp1 : (first.layer == Layer::II ? Codec::Mp2 : Codec::Mp3);
    s.version = first.version == Version::Mpeg1 ? 10 : (first.version == Version::Mpeg2 ? 20 : 25);
    s.layer = static_cast<uint8_t>(first.layer);
    s.sample_rate = audio.sample_rate;
    s.mode = audio.mode;
    s.channels = audio.mode == ChannelMode::Mono ? 1 : 2;
    s.frames = frames;
    s.samples_per_frame = audio.samples;
    uint64_t samples = 0;
    s.samples = checked_mul(frames, static_cast<uint64_t>(audio.samples), samples) ? samples : 0;
    s.samples_exact = exact;
    s.bitrate_nominal = audio.bitrate;
    s.bitrate_average = average;
    s.vbr = vbr;
    if (header_frame && header_frame->lame.found) {
        s.encoder_delay = header_frame->lame.encoder_delay;
        s.encoder_padding = header_frame->lame.encoder_padding;
    }
    s.first_frame = run->start;
    s.first_audio = first_audio;
    s.end = end;
    s.header_frame = header_frame.has_value();
    s.walked = walk && !stopped;
    s.end_found = walk ? !stopped : tail.has_value();
    return s;
}

FileModel read_mpeg_audio(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    FileModel m;
    const uint64_t size = src.size();
    const TagExtents tags = find_tag_extents(src, options.limits, m.diagnostics);
    const uint64_t audio_end = tags.audio_end;
    const MpegStream s = read_mpeg_stream(src, tags.audio_start, audio_end, options, m.diagnostics);

    // ---- the model
    m.format.container = Container::MpegAudio;
    m.format.codec = s.codec;
    m.format.version = s.version;
    m.format.layer = s.layer;
    m.format.confidence = mpeg_confidence(options.extension_hint);

    AudioProperties& a = m.audio;
    a.sample_rate = s.sample_rate;
    a.mode = s.mode;
    a.channels = s.channels;
    a.samples = s.samples;
    a.samples_exact = s.samples_exact;
    a.bitrate_nominal = s.bitrate_nominal;
    a.bitrate_average = s.bitrate_average;
    a.vbr = s.vbr;
    a.encoder_delay = s.encoder_delay;
    a.encoder_padding = s.encoder_padding;

    m.audio_ranges.limit = audio_end;
    m.audio_ranges.exact = s.walked;
    if (s.end > s.first_audio) m.audio_ranges.ranges = {{s.first_audio, s.end - s.first_audio}};

    // the tags, in file order.  What the model keeps is charged to budget.memory (the stream keeps nothing per frame; its scan has its own
    // budget in read_mpeg_stream).
    Budget budget(options.limits);
    std::vector<LayoutNode> tag_nodes;
    for (const TagExtent& t : tags.leading) tag_nodes.push_back(add_extent_tag(m, src, t, TagPosition::Start, options, budget));
    for (const TagExtent& t : tags.trailing) tag_nodes.push_back(add_extent_tag(m, src, t, TagPosition::End, options, budget));
    assign_ids(m);

    // the layout: every byte of the file in exactly one leaf
    std::vector<LayoutNode> leaves;
    for (size_t i = 0; i < tags.leading.size(); ++i) leaves.push_back(std::move(tag_nodes[i]));
    if (s.first_frame > tags.audio_start) {
        leaves.push_back(layout_node(budget, "data in front of the audio", {tags.audio_start, s.first_frame - tags.audio_start}, Understanding::Damaged));
        m.diagnostics.add(Severity::Warning, tags.audio_start, "audio",
                          std::to_string(s.first_frame - tags.audio_start) + " bytes in front of the first frame are not audio");
    }
    if (s.header_frame && s.first_audio > s.first_frame)
        leaves.push_back(layout_node(budget, "header frame", {s.first_frame, s.first_audio - s.first_frame}, Understanding::Understood));
    if (s.end > s.first_audio) leaves.push_back(layout_node(budget, "audio", {s.first_audio, s.end - s.first_audio}, Understanding::Understood));
    if (audio_end > s.end) {
        leaves.push_back(layout_node(budget, "data behind the audio", {s.end, audio_end - s.end}, Understanding::Opaque));
        if (s.end_found)
            m.diagnostics.add(Severity::Warning, s.end, "audio", std::to_string(audio_end - s.end) + " bytes behind the last frame are not audio");
    }
    for (size_t i = tags.leading.size(); i < tag_nodes.size(); ++i) leaves.push_back(std::move(tag_nodes[i]));
    m.layout = layout_node(budget, "file", {0, size}, Understanding::Understood, std::move(leaves));
    charge_diagnostics(budget, m.diagnostics);
    return m;
}

AudioRanges compute_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits) {
    if (model.audio_ranges.exact || model.audio_ranges.ranges.empty()) return model.audio_ranges;
    AudioRanges r;
    r.exact = true;
    r.limit = model.audio_ranges.limit;
    // The walk of Decision 3 starts at the first frame of the first run; when that is a header frame, the first audio frame behind it is part of
    // the same run, so walking from the audio start gives the same end.
    const uint64_t start = model.audio_ranges.ranges.front().offset;
    Budget budget(limits);
    const auto run = find_first_run(src, start, start + 1, budget, 1);
    if (!run) return r;
    const WalkResult w = walk_frames(src, *run, r.limit, budget, false, GapRule::SearchAll);
    if (w.end > start) r.ranges = {{start, w.end - start}};
    return r;
}

}  // namespace ag4
