// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/musepack_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/container_tags.hpp"
#include "formats/musepack.hpp"
#include "formats/tag_extents.hpp"
#include "io/block_cache.hpp"
#include "tags/musepack_tags.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr uint64_t kLongestStart = 11;   // what a step of the walk reads

// ---- SV8: the packets

struct Sv8Stream {
    struct Run {   // packets of one key, one directly behind the other
        std::string key;
        ByteRange range;
    };
    std::optional<Sv8Packet> sh, rg, ei, so;   // the first of each in front of the audio
    std::vector<Sv8Packet> chapters;           // CT
    std::vector<Run> runs;
    uint64_t audio = 0;        // the first AP, or SE; the end of the walk where there is neither
    bool has_audio = false;
    bool whole = false;        // SE was found
    Sv8Step why = Sv8Step::Packet;   // why the walk ended without it
    uint64_t end = 0;          // behind SE, or where the walk ended
};

class Sv8Walk {
public:
    Sv8Walk(const ByteSource& src, uint64_t start, const Limits& limits, Budget& budget) : src_(src), limits_(limits), budget_(budget) { s_.end = start + 4; }

    Sv8Stream run() {
        Sv8Packet p;
        while (step(p)) {
            if (p.is("AP") || p.is("SE")) {
                s_.audio = p.at;
                s_.has_audio = true;
                break;
            }
            const auto first = [&](const char* key, std::optional<Sv8Packet>& place) {
                if (p.is(key) && !place) place = p;
            };
            first("SH", s_.sh);
            if (s_.chapters.empty()) first("RG", s_.rg);   // a gain among the chapters would stand inside their tag
            first("EI", s_.ei);
            first("SO", s_.so);
            take(p);
        }
        if (!s_.has_audio) {
            s_.audio = s_.end;
            return std::move(s_);
        }
        if (by_seek_table()) return std::move(s_);
        walk();
        return std::move(s_);
    }

private:
    bool step(Sv8Packet& p) {
        budget_.scan_bytes.add(kLongestStart);
        s_.why = read_sv8_packet(src_, s_.end, p);
        if (s_.why == Sv8Step::Packet && p.is("SE") && p.end - p.at != 3) s_.why = Sv8Step::Cut;   // it has exactly 3 bytes: here its size is the first byte of a tag behind a cut file
        return s_.why == Sv8Step::Packet;
    }
    void take(const Sv8Packet& p) {
        const std::string key(p.key.data(), p.key.size());
        if (!s_.runs.empty() && s_.runs.back().key == key) {
            s_.runs.back().range.length = p.end - s_.runs.back().range.offset;
        } else {
            budget_.memory.add(memory_bytes<Sv8Stream::Run>());
            s_.runs.push_back({key, {p.at, p.end - p.at}});
        }
        if (p.is("CT")) {
            budget_.memory.add(memory_bytes<Sv8Packet>());
            s_.chapters.push_back(p);
        }
        s_.end = p.end;
    }
    void walk() {   // up to SE
        Sv8Packet p;
        while (!s_.whole && step(p)) {
            take(p);
            s_.whole = p.is("SE");
        }
    }
    // G4: SO leads to ST, and from there it is not far to SE.  Bytes of the sound can look like both: the way holds only when nothing but tags stands behind SE.
    bool by_seek_table() {
        if (!s_.so) return false;
        const Chunk c = read_chunk(src_, s_.so->payload, 9);
        const auto offset = sv8_number(std::span<const std::byte>(c.data).first(std::min(c.data.size(), static_cast<size_t>(std::min<uint64_t>(9, s_.so->end - s_.so->payload)))));
        uint64_t at = 0;
        if (!offset || !checked_add(s_.so->at, offset->first, at) || at <= s_.audio) return false;
        Sv8Packet p;
        budget_.scan_bytes.add(kLongestStart);
        if (read_sv8_packet(src_, at, p) != Sv8Step::Packet || !p.is("ST")) return false;
        const Sv8Stream before = s_;
        s_.runs.push_back({"AP", {s_.audio, at - s_.audio}});
        s_.end = at;
        walk();
        if (s_.whole && find_trailing_tags(src_, s_.end, limits_).audio_end == s_.end) return true;
        s_ = before;
        s_.end = s_.audio;
        return false;
    }

    const ByteSource& src_;
    const Limits& limits_;
    Budget& budget_;
    Sv8Stream s_;
};

// The earliest byte a tag at the end may start at: behind SE; in a file without it, which was cut and may have been tagged afterwards, behind what stands in front of the audio.
uint64_t scan_start(const Sv8Stream& s) { return s.whole ? s.end : s.audio; }

// G5: three bytes of the sound can look like an ID3v1 tag.  Only a file that ends in one, with no other tag in front of it, is walked.
uint64_t sv7_scan_start(const ByteSource& src, uint64_t start, uint32_t frames, const Limits& limits) {
    const uint64_t header_end = start + kSv7HeaderSize;
    const TagExtents behind = find_trailing_tags(src, header_end, limits);
    const bool alone = behind.trailing.size() == 1 && behind.trailing.front().kind == TagKind::Id3v1;
    return alone && sv7_frames_end_at(src, start, frames, src.size()) ? src.size() : header_end;
}

bool is_sv8(std::span<const std::byte> data) { return data.size() >= 4 && std::memcmp(data.data(), "MPCK", 4) == 0; }

class MusepackReader {
public:
    MusepackReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run() {
        const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
        start_ = leading.audio_start;
        const Chunk c = read_chunk(src_, start_, kSv7HeaderSize);
        budget_.scan_bytes.add(c.data.size());
        for (const TagExtent& t : leading.leading) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
        FormatInfo& f = m_.format;
        f.container = Container::Musepack;
        f.codec = Codec::Musepack;
        f.confidence = 100;
        if (is_sv8(c.data)) sv8();
        else sv7(c.data);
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
    // A failure of a header with its place in the file.
    template <class Parse>
    auto at_position(uint64_t position, Parse parse) {
        try {
            return parse();
        } catch (const Failure& f) {
            throw Failure(f.status(), f.what(), static_cast<int64_t>(position), f.structure_path());
        }
    }
    void trailing(const TagExtents& behind) {
        for (const TagExtent& t : behind.trailing) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));
    }

    void sv7(std::span<const std::byte> data) {
        const Sv7Header h = at_position(start_, [&] { return parse_sv7_header(data); });
        if (!h.gain.empty()) add_tag(m_, {musepack_gain_tag(h.gain, 7, {start_ + 12, 8}, {start_ + 14, start_ + 12, start_ + 18, start_ + 16}, budget_), {}}, limits_, budget_);
        const uint64_t header_end = start_ + kSv7HeaderSize;
        const TagExtents behind = find_trailing_tags(src_, sv7_scan_start(src_, start_, h.frames, limits_), limits_, m_.tags.size());
        leaf("header", start_, header_end);
        leaf("frames", header_end, behind.audio_end);
        trailing(behind);
        m_.format.version = 7;
        m_.format.profile = static_cast<uint16_t>(h.profile * 8);   // in eighths, as SV8 has it
        if (h.gapless && h.last_samples > kMpcFrameSamples)
            warn(start_ + 20, "header", "the last frame should hold " + std::to_string(h.last_samples) + " samples, more than a frame has: it counts as a full one");
        properties(h.rate, 2, h.samples(), 0, behind.audio_end, behind.audio_end);
    }

    void sv8() {
        const Sv8Stream s = Sv8Walk(src_, start_, limits_, budget_).run();
        if (!s.sh)
            throw Failure(!s.has_audio && s.why == Sv8Step::Cut ? AG4_TRUNCATED : AG4_INVALID_STRUCTURE, "the Musepack stream has no stream header (SH) in front of the audio",
                          static_cast<int64_t>(start_), "SH");
        const Chunk head = read_chunk(src_, s.sh->payload, static_cast<size_t>(s.sh->end - s.sh->payload > kMaxHead ? kMaxHead : s.sh->end - s.sh->payload));
        const Sv8Header h = at_position(s.sh->at, [&] { return parse_sv8_header(head.data); });
        if (!h.crc_ok) warn(s.sh->at, "SH", "the checksum of the header does not match: its values may be wrong");
        if (h.rate == 0) warn(s.sh->at, "SH", "the header has the reserved sample rate code " + std::to_string(h.rate_code) + ": the sample rate is unknown");
        if (h.silence > h.samples) warn(s.sh->at, "SH", "the silence at the start is longer than the sound");
        gain(s);
        if (s.ei) {
            const Chunk c = read_chunk(src_, s.ei->payload, 1);
            if (s.ei->end > s.ei->payload && !c.data.empty()) m_.format.profile = static_cast<uint16_t>(static_cast<unsigned>(c.data[0]) >> 1);
        }
        m_.format.version = 8;

        const TagExtents behind = find_trailing_tags(src_, scan_start(s), limits_, m_.tags.size() + (s.chapters.empty() ? 0 : 1));
        const uint64_t end = s.whole ? s.end : behind.audio_end;
        const uint64_t samples = h.samples > h.silence ? h.samples - h.silence : 0;
        properties(h.rate, h.channels, samples, h.silence, end, behind.audio_end);
        if (!s.chapters.empty()) {
            MusepackChapters chapters = read_musepack_chapters(src_, s.chapters, m_.audio, options_.text_fallback, limits_, budget_, m_.diagnostics);
            // a file that was cut inside its chapters: what lies in the tags at the end is theirs
            if (chapters.tag.range.end() <= behind.audio_end) add_tag(m_, {std::move(chapters.tag), std::move(chapters.pictures)}, limits_, budget_);
        }

        leaf("MPCK", start_, start_ + 4);
        for (const Sv8Stream::Run& r : s.runs) leaf(r.key == "AP" ? "frames" : r.key, r.range.offset, std::min(r.range.end(), end));
        if (!s.whole) {
            m_.audio_cut = true;
            leaf("cut packet", std::min(s.end, end), end, Understanding::Damaged);
            warn(s.end, "SE",
                 "the stream has no end packet (SE): " + (s.why == Sv8Step::Cut ? std::string("the file is cut inside a packet at ") : std::string("no packet stands at ")) + std::to_string(s.end) +
                     ", the audio reaches to the tags at the end (or the end of the file) at " + std::to_string(end));
        } else if (end < behind.audio_end) {
            warn(end, "SE", std::to_string(behind.audio_end - end) + " bytes behind the end packet are neither audio nor a tag");
            leaf("unaccounted data", end, behind.audio_end, Understanding::Opaque);
        }
        trailing(behind);
    }

    void gain(const Sv8Stream& s) {
        if (!s.rg) return;
        const uint64_t at = s.rg->payload;
        const Chunk c = read_chunk(src_, at, static_cast<size_t>(std::min<uint64_t>(9, s.rg->end - at)));
        const std::vector<std::byte>& d = c.data;
        const auto u16 = [&](size_t i) { return static_cast<uint16_t>(static_cast<unsigned>(d[i]) << 8 | static_cast<unsigned>(d[i + 1])); };
        if (!d.empty() && d[0] != std::byte{1}) return warn(s.rg->at, "RG", "the gain packet has version " + std::to_string(static_cast<unsigned>(d[0])) + ", only 1 is known: it is not read");
        if (d.size() < 9) return warn(s.rg->at, "RG", "the gain packet is too short: it is not read");
        const MpcGain g{u16(1), u16(3), u16(5), u16(7)};
        if (!g.empty()) add_tag(m_, {musepack_gain_tag(g, 8, {s.rg->at, s.rg->end - s.rg->at}, {at + 1, at + 3, at + 5, at + 7}, budget_), {}}, limits_, budget_);
    }

    void properties(uint32_t rate, uint8_t channels, uint64_t samples, uint64_t silence, uint64_t end, uint64_t region_end) {
        AudioProperties& a = m_.audio;
        a.sample_rate = rate;
        a.channels = channels;
        a.mode = channels == 1 ? ChannelMode::Mono : (channels == 2 ? ChannelMode::Stereo : ChannelMode::Multichannel);
        a.samples = samples;
        a.samples_exact = samples > 0;
        a.vbr = true;
        a.encoder_delay = static_cast<uint32_t>(std::min<uint64_t>(silence, UINT32_MAX));
        if (samples == 0 || rate == 0) warn(start_, "header", std::string("the header has no ") + (rate == 0 ? "sample rate" : "samples") + ": the duration is unknown");
        uint64_t scaled = 0;
        uint32_t bits = 0;
        if (samples > 0 && checked_mul(end - start_, uint64_t{8} * rate, scaled) && checked_narrow(scaled / samples, bits)) a.bitrate_average = bits;
        a.bitrate_nominal = a.bitrate_average;
        m_.audio_ranges.exact = true;
        m_.audio_ranges.limit = region_end;
        m_.audio_ranges.ranges = {{start_, end - start_}};   // the signature is in the file
    }

    static constexpr uint64_t kMaxHead = uint64_t{64} * 1024;   // SH has 11 to 28 bytes; its checksum goes over all of them

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;
    FileModel m_;
    uint64_t start_ = 0;
    std::vector<LayoutNode> children_;
};

}  // namespace

uint64_t musepack_tag_scan_start(const ByteSource& file, uint64_t audio_start) {
    const Limits limits;
    Budget budget(limits);
    const Chunk c = read_chunk(file, audio_start, kSv7HeaderSize);
    if (is_sv8(c.data)) return scan_start(Sv8Walk(file, audio_start, limits, budget).run());
    return sv7_scan_start(file, audio_start, parse_sv7_header(c.data).frames, limits);
}

FileModel read_musepack(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return MusepackReader(src, options).run();
}

}  // namespace ag4
