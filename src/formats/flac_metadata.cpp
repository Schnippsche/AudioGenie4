// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/flac_metadata.hpp"

#include "abi/guard.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace ag4 {
namespace {

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }

uint64_t be(std::span<const std::byte> b, size_t at, size_t n) noexcept {
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v = (v << 8) | u8(b[at + i]);
    return v;
}

// One text per kind of problem: a damaged table does not produce a text per entry.
class Problems {
public:
    explicit Problems(std::vector<std::string>* sink) noexcept : sink_(sink) {}
    void add(const char* text) {
        if (!sink_) return;
        for (const std::string& s : *sink_)
            if (s == text) return;
        sink_->push_back(text);
    }

private:
    std::vector<std::string>* sink_;
};

constexpr size_t kStreamInfoSize = 34;
constexpr size_t kSeekPointSize = 18;
constexpr size_t kCueHeaderSize = 128 + 8 + 1 + 258 + 1;   // 396
constexpr size_t kCueTrackSize = 8 + 1 + 12 + 1 + 13 + 1;  // 36
constexpr size_t kCueIndexSize = 8 + 1 + 3;                // 12

// Printable ASCII (0x20-0x7E) up to the first NUL; anything else is skipped and reported.
std::string ascii_field(std::span<const std::byte> bytes, Problems& problems, const char* what) {
    std::string out;
    for (std::byte b : bytes) {
        const unsigned c = u8(b);
        if (c == 0) break;
        if (c < 0x20 || c > 0x7E) {
            problems.add(what);
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

bool all_zero(std::span<const std::byte> bytes) noexcept {
    return std::all_of(bytes.begin(), bytes.end(), [](std::byte b) { return b == std::byte{0}; });
}

}  // namespace

FlacBlockWalk walk_flac_blocks(const ByteSource& src, uint64_t begin, uint64_t end, uint32_t max_blocks, Budget& budget) {
    FlacBlockWalk walk;
    end = std::min(end, src.size());
    uint64_t pos = std::min(begin, end);
    for (;;) {
        walk.audio_start = pos;
        if (pos >= end) break;   // a source that ends exactly at a block boundary without a last flag
        if (end - pos < 4) {
            walk.stopped_early = true;
            break;
        }
        const Chunk h = read_chunk(src, pos, 4);
        if (h.data.size() < 4) {
            walk.stopped_early = true;
            break;
        }
        const unsigned type = u8(h.data[0]) & 0x7Fu;
        if (type == 127) {   // forbidden (8.1): it would look like a frame sync code
            walk.stopped_early = true;
            break;
        }
        if (walk.blocks.size() >= max_blocks)
            throw Failure(AG4_LIMIT_EXCEEDED, "more than " + std::to_string(max_blocks) + " FLAC metadata blocks", static_cast<int64_t>(pos));
        budget.memory.add(memory_bytes<FlacBlock>());   // every block of the walk is kept, the clamped last one included

        FlacBlock b;
        b.type = static_cast<uint8_t>(type);
        b.last = (u8(h.data[0]) & 0x80u) != 0;
        b.declared = static_cast<uint32_t>((u8(h.data[1]) << 16) | (u8(h.data[2]) << 8) | u8(h.data[3]));
        b.header = {pos, 4};
        const uint64_t payload_at = pos + 4;   // pos + 4 <= end <= size of the source
        const uint64_t room = end - payload_at;
        if (b.declared > room) {
            b.clamped = true;
            b.payload = {payload_at, room};
            walk.blocks.push_back(b);
            walk.last_seen = b.last;
            walk.audio_start = end;
            walk.stopped_early = true;
            break;
        }
        b.payload = {payload_at, b.declared};
        walk.blocks.push_back(b);
        pos = payload_at + b.declared;   // <= end
        if (b.last) {
            walk.last_seen = true;
            walk.audio_start = pos;
            break;
        }
    }
    return walk;
}

std::optional<FlacStreamInfo> parse_flac_streaminfo(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < kStreamInfoSize) return std::nullopt;
    Problems pr(problems);
    FlacStreamInfo si;
    si.min_block = static_cast<uint16_t>(be(p, 0, 2));
    si.max_block = static_cast<uint16_t>(be(p, 2, 2));
    si.min_frame = static_cast<uint32_t>(be(p, 4, 3));
    si.max_frame = static_cast<uint32_t>(be(p, 7, 3));
    // bytes 10-17: sample rate (20 bits), channels - 1 (3), bits per sample - 1 (5), total samples (36)
    const uint64_t packed = be(p, 10, 8);
    si.sample_rate = static_cast<uint32_t>(packed >> 44);
    si.channels = static_cast<uint8_t>(((packed >> 41) & 0x7u) + 1);
    si.bits = static_cast<uint8_t>(((packed >> 36) & 0x1Fu) + 1);
    si.total_samples = packed & ((1ull << 36) - 1);
    for (size_t i = 0; i < 16; ++i) si.md5[i] = p[18 + i];

    if (si.min_block < 16 || si.max_block < 16) pr.add("STREAMINFO: a block size below 16");
    if (si.min_block > si.max_block) pr.add("STREAMINFO: the minimum block size is above the maximum");
    if (si.bits < 4) pr.add("STREAMINFO: bits per sample below 4");
    if (si.sample_rate == 0) pr.add("STREAMINFO: the sample rate is 0");
    return si;
}

FlacStreamValues stream_values(const FlacStreamInfo& si) noexcept {
    FlacStreamValues v;
    v.sample_rate = si.sample_rate;
    v.bits = si.bits;
    v.channels = si.channels;
    v.min_block = si.min_block;
    v.max_block = si.max_block;
    return v;
}

std::vector<FlacSeekPoint> parse_flac_seektable(std::span<const std::byte> p, std::vector<std::string>* problems) {
    Problems pr(problems);
    std::vector<FlacSeekPoint> points;
    const size_t count = p.size() / kSeekPointSize;
    if (p.size() % kSeekPointSize != 0) pr.add("SEEKTABLE: the size is not a multiple of 18 bytes");
    points.reserve(count);
    bool placeholder_seen = false, have_previous = false;
    uint64_t previous = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t at = i * kSeekPointSize;
        FlacSeekPoint s;
        s.sample = be(p, at, 8);
        s.offset = be(p, at + 8, 8);
        s.samples = static_cast<uint16_t>(be(p, at + 16, 2));
        s.placeholder = s.sample == ~0ull;
        if (s.placeholder) {
            placeholder_seen = true;
        } else {
            if (placeholder_seen) pr.add("SEEKTABLE: a seek point behind a placeholder");
            if (have_previous && s.sample < previous) pr.add("SEEKTABLE: the seek points are not sorted by sample number");
            if (have_previous && s.sample == previous) pr.add("SEEKTABLE: two seek points have the same sample number");
            previous = s.sample;
            have_previous = true;
        }
        points.push_back(s);
    }
    return points;
}

std::optional<FlacApplication> parse_flac_application(std::span<const std::byte> p, uint64_t offset) {
    if (p.size() < 4) return std::nullopt;
    FlacApplication a;
    for (size_t i = 0; i < 4; ++i) a.id[i] = static_cast<char>(u8(p[i]));
    a.data = {offset + 4, p.size() - 4};
    return a;
}

std::optional<FlacCueSheet> parse_flac_cuesheet(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < kCueHeaderSize) return std::nullopt;
    Problems pr(problems);
    FlacCueSheet sheet;
    sheet.catalog = ascii_field(p.first(128), pr, "CUESHEET: a non-printable character in the media catalog number");
    sheet.lead_in = be(p, 128, 8);
    sheet.cd_da = (u8(p[136]) & 0x80u) != 0;
    if ((u8(p[136]) & 0x7Fu) != 0 || !all_zero(p.subspan(137, 258))) pr.add("CUESHEET: reserved bits are not zero");
    const size_t track_count = u8(p[395]);

    size_t pos = kCueHeaderSize;
    std::array<bool, 256> number_used{};
    sheet.tracks.reserve(track_count);
    for (size_t t = 0; t < track_count; ++t) {
        if (p.size() - pos < kCueTrackSize) return std::nullopt;
        FlacCueSheet::Track tr;
        tr.offset = be(p, pos, 8);
        tr.number = static_cast<uint8_t>(u8(p[pos + 8]));
        tr.isrc = ascii_field(p.subspan(pos + 9, 12), pr, "CUESHEET: a non-printable character in an ISRC");
        const unsigned flags = u8(p[pos + 21]);
        tr.audio = (flags & 0x80u) == 0;
        tr.pre_emphasis = (flags & 0x40u) != 0;
        if ((flags & 0x3Fu) != 0 || !all_zero(p.subspan(pos + 22, 13))) pr.add("CUESHEET: reserved bits are not zero");
        const size_t index_count = u8(p[pos + 35]);
        pos += kCueTrackSize;
        if ((p.size() - pos) / kCueIndexSize < index_count) return std::nullopt;
        tr.indexes.reserve(index_count);
        for (size_t i = 0; i < index_count; ++i) {
            tr.indexes.emplace_back(be(p, pos, 8), static_cast<uint8_t>(u8(p[pos + 8])));
            if (!all_zero(p.subspan(pos + 9, 3))) pr.add("CUESHEET: reserved bits are not zero");
            pos += kCueIndexSize;
        }

        // the rules of 8.7.1 and 8.7.1.1
        const bool lead_out = t + 1 == track_count;
        if (tr.number == 0) pr.add("CUESHEET: track number 0 is not allowed");
        if (number_used[tr.number]) pr.add("CUESHEET: a track number is used twice");
        number_used[tr.number] = true;
        if (lead_out) {
            if (tr.number != (sheet.cd_da ? 170 : 255)) pr.add("CUESHEET: the lead-out track number is not 170 (CD-DA) or 255");
            if (!tr.indexes.empty()) pr.add("CUESHEET: the lead-out track has index points");
        } else {
            if (tr.indexes.empty()) pr.add("CUESHEET: a track has no index point");
            if (sheet.cd_da && (tr.number < 1 || tr.number > 99)) pr.add("CUESHEET: a CD-DA track number outside 1-99");
        }
        if (sheet.cd_da) {
            if (tr.offset % 588 != 0) pr.add("CUESHEET: a CD-DA track offset is not divisible by 588");
            if (tr.indexes.size() > 100) pr.add("CUESHEET: a CD-DA track has more than 100 index points");
            for (const auto& x : tr.indexes)
                if (x.first % 588 != 0) pr.add("CUESHEET: a CD-DA index point offset is not divisible by 588");
        }
        for (size_t i = 0; i < tr.indexes.size(); ++i) {
            const unsigned expected = i == 0 ? tr.indexes[0].second : tr.indexes[i - 1].second + 1u;
            if (i == 0 ? tr.indexes[0].second > 1 : tr.indexes[i].second != expected)
                pr.add("CUESHEET: index point numbers do not start with 0 or 1 and increase by 1");
        }
        sheet.tracks.push_back(std::move(tr));
    }
    if (track_count == 0) pr.add("CUESHEET: no track (a lead-out track is required)");
    if (sheet.cd_da && track_count > 100) pr.add("CUESHEET: a CD-DA has more than 100 tracks");
    if (pos != p.size()) pr.add("CUESHEET: bytes behind the last track");
    return sheet;
}

}  // namespace ag4
