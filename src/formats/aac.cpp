// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/aac.hpp"

#include "core/checked.hpp"
#include "formats/bit_reader.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace ag4 {
namespace {

constexpr uint32_t kRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};

constexpr size_t kBlock = 64 * 1024;   // the blocks of the walk and of the searches
constexpr unsigned kIdPce = 5;         // id_syn_ele of the program config element

// ID3v2 inside the stream: the rule of tag_extents (id3v2_length): "ID3", a major version of 2 to 4, a revision other than 0xFF, a synchsafe size;
// the footer of a 2.4 tag counts.  nullopt: not a tag header (fewer than ten bytes, or another pattern).
std::optional<uint64_t> id3v2_total(std::span<const std::byte> h) noexcept {
    if (h.size() < 10 || std::memcmp(h.data(), "ID3", 3) != 0) return std::nullopt;
    const unsigned major = static_cast<unsigned>(h[3]);
    if (major < 2 || major > 4 || static_cast<unsigned>(h[4]) == 0xFF) return std::nullopt;
    uint64_t size = 0;
    for (size_t i = 6; i < 10; ++i) {
        const unsigned v = static_cast<unsigned>(h[i]);
        if (v >= 0x80) return std::nullopt;   // not a synchsafe size
        size = (size << 7) | v;
    }
    const bool footer = major == 4 && (static_cast<unsigned>(h[5]) & 0x10) != 0;
    return 10 + size + (footer ? 10 : 0);
}

// A block of the region held in memory, so that the walk reads through blocks and not byte by byte.  at() refills the block at the position
// asked for (the chain of frames moves forward, so the block moves with it); look() serves a small lookahead from the block or, when it is not
// in it, reads it on its own and keeps the block (a resynchronising scan looks ahead of the position it is examining).
class Window {
public:
    Window(const ByteSource& src, uint64_t end) : src_(src), end_(std::min(end, src.size())), buf_(kBlock) {}

    uint64_t end() const noexcept { return end_; }

    // The bytes at `pos`: up to `n`, fewer only at the end of the region.
    std::span<const std::byte> at(uint64_t pos, size_t n) {
        if (pos >= end_) return {};
        n = static_cast<size_t>(std::min<uint64_t>(n, end_ - pos));
        if (!covers(pos, n)) fill(pos);
        if (!covers(pos, 1)) return {};
        const size_t skip = static_cast<size_t>(pos - base_);
        return std::span<const std::byte>(buf_.data() + skip, std::min(n, len_ - skip));
    }

    // The cached bytes from `pos` on (refilled at `pos` if it is outside the block): at least one byte unless `pos` is at the end.
    std::span<const std::byte> from(uint64_t pos) {
        if (pos >= end_) return {};
        if (!covers(pos, 1)) fill(pos);
        if (!covers(pos, 1)) return {};
        const size_t skip = static_cast<size_t>(pos - base_);
        return std::span<const std::byte>(buf_.data() + skip, len_ - skip);
    }

    // Up to `n` (at most 16) bytes at `pos`, without moving the block.
    std::span<const std::byte> look(uint64_t pos, size_t n, std::array<std::byte, 16>& scratch) {
        if (pos >= end_) return {};
        n = static_cast<size_t>(std::min<uint64_t>(std::min<size_t>(n, scratch.size()), end_ - pos));
        if (covers(pos, n)) return std::span<const std::byte>(buf_.data() + (pos - base_), n);
        const size_t got = src_.read_at(pos, std::span<std::byte>(scratch.data(), n));
        return std::span<const std::byte>(scratch.data(), got);
    }

private:
    bool covers(uint64_t pos, size_t n) const noexcept { return len_ > 0 && pos >= base_ && pos - base_ < len_ && n <= len_ - static_cast<size_t>(pos - base_); }

    void fill(uint64_t pos) {
        const size_t want = static_cast<size_t>(std::min<uint64_t>(kBlock, end_ - pos));
        len_ = src_.read_at(pos, std::span<std::byte>(buf_.data(), want));
        base_ = pos;
    }

    const ByteSource& src_;
    uint64_t end_;
    std::vector<std::byte> buf_;
    uint64_t base_ = 0;
    size_t len_ = 0;
};

// ---- the search for the next frame after a gap

enum class Sync : uint8_t { Frame, Id3, End, GapLimit, TotalLimit };

struct SyncResult {
    Sync how = Sync::End;
    uint64_t pos = 0;
    uint64_t scanned = 0;
};

// Does a frame of the stream start at `pos`: a valid header with the stream's fixed header, the frame whole inside the region, and behind it either
// the end of the region or another valid header with the stream's fixed header (AG3's rule)?
bool confirmed_frame(Window& win, uint64_t pos, const AdtsFixedHeader& stream) {
    std::array<std::byte, 16> scratch;
    const auto h = parse_adts_header(win.look(pos, kAdtsHeaderSize, scratch));
    if (!h || h->fixed() != stream) return false;
    const uint64_t end = win.end();
    if (h->frame_length > end - pos) return false;
    const uint64_t next = pos + h->frame_length;
    if (next == end) return true;
    const auto n = parse_adts_header(win.look(next, kAdtsHeaderSize, scratch));
    return n && n->fixed() == stream;
}

// Scans the positions from `from` for the next confirmed frame or ID3v2 tag.  Examines at most `max_gap` positions, and at most `max_total` in
// all gaps together (what is left of the walk's budget).
SyncResult resync(Window& win, uint64_t from, const AdtsFixedHeader& stream, uint64_t max_gap, uint64_t max_total) {
    SyncResult r;
    const uint64_t end = win.end();
    uint64_t q = from;
    uint64_t done = 0;
    std::array<std::byte, 16> scratch;
    while (q < end) {
        if (done >= max_gap) return {Sync::GapLimit, q, done};
        if (done >= max_total) return {Sync::TotalLimit, q, done};
        const auto s = win.from(q);
        if (s.empty()) break;   // the source gave less than its size
        const uint64_t n = std::min<uint64_t>({s.size(), max_gap - done, max_total - done});
        for (uint64_t i = 0; i < n; ++i) {
            const unsigned c = static_cast<unsigned>(s[static_cast<size_t>(i)]);
            if (c == 0xFF) {
                if (confirmed_frame(win, q + i, stream)) return {Sync::Frame, q + i, done + i + 1};
            } else if (c == 'I') {
                const auto tag = id3v2_total(win.look(q + i, 10, scratch));
                if (tag && *tag <= end - (q + i)) return {Sync::Id3, q + i, done + i + 1};
            }
        }
        q += n;
        done += n;
    }
    r.how = Sync::End;
    r.pos = end;
    r.scanned = done;
    return r;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// tables
// ---------------------------------------------------------------------------------------------------------------------------------------

uint32_t aac_sample_rate(unsigned index) noexcept { return index <= kAdtsMaxSamplingIndex ? kRates[index] : 0u; }

uint32_t aac_channels_of_configuration(unsigned configuration) noexcept {
    if (configuration >= 1 && configuration <= 6) return configuration;
    if (configuration == 7) return 8;
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the program config element
// ---------------------------------------------------------------------------------------------------------------------------------------

bool read_aac_program_config(BitReader& r, AacProgramConfig& pce) {
    pce.instance_tag = static_cast<uint8_t>(r.read(4));
    pce.object_type = static_cast<uint8_t>(r.read(2));
    pce.sampling_frequency_index = static_cast<uint8_t>(r.read(4));
    const unsigned nf = r.read(4), ns = r.read(4), nb = r.read(4), nl = r.read(2), na = r.read(3), nc = r.read(4);
    if (r.read(1)) pce.mono_mixdown = static_cast<uint8_t>(r.read(4));
    if (r.read(1)) pce.stereo_mixdown = static_cast<uint8_t>(r.read(4));
    if (r.read(1)) {
        pce.matrix_mixdown = static_cast<uint8_t>(r.read(2));
        pce.pseudo_surround = r.read(1) != 0;
    }
    auto elements = [&](unsigned n, std::vector<AacPceElement>& out) {
        for (unsigned i = 0; i < n && !r.failed(); ++i) {
            AacPceElement e;
            e.cpe = r.read(1) != 0;
            e.tag = static_cast<uint8_t>(r.read(4));
            out.push_back(e);
        }
    };
    elements(nf, pce.front);
    elements(ns, pce.side);
    elements(nb, pce.back);
    for (unsigned i = 0; i < nl && !r.failed(); ++i) pce.lfe.push_back(static_cast<uint8_t>(r.read(4)));
    for (unsigned i = 0; i < na && !r.failed(); ++i) pce.assoc_data.push_back(static_cast<uint8_t>(r.read(4)));
    elements(nc, pce.coupling);
    r.align();   // byte_alignment(), relative to the start of the span r reads
    const unsigned comment = r.read(8);
    for (unsigned i = 0; i < comment && !r.failed(); ++i) pce.comment.push_back(static_cast<char>(r.read(8)));
    if (r.failed()) return false;
    pce.channels = static_cast<uint32_t>(pce.lfe.size());
    for (const auto* v : {&pce.front, &pce.side, &pce.back})
        for (const AacPceElement& e : *v) pce.channels += e.cpe ? 2 : 1;
    return true;
}

AacPceParse parse_adts_raw_block_pce(std::span<const std::byte> block) {
    AacPceParse out;
    BitReader r(block);
    const unsigned id = r.read(3);
    if (r.failed()) return out;   // Truncated
    if (id != kIdPce) {
        out.fault = AacFault::NotPce;
        return out;
    }
    out.fault = read_aac_program_config(r, out.pce) ? AacFault::None : AacFault::Truncated;
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the ADTS header
// ---------------------------------------------------------------------------------------------------------------------------------------

std::optional<AdtsHeader> parse_adts_header(std::span<const std::byte> b) noexcept {
    if (b.size() < kAdtsHeaderSize) return std::nullopt;
    const unsigned b0 = static_cast<unsigned>(b[0]), b1 = static_cast<unsigned>(b[1]), b2 = static_cast<unsigned>(b[2]), b3 = static_cast<unsigned>(b[3]),
                   b4 = static_cast<unsigned>(b[4]), b5 = static_cast<unsigned>(b[5]), b6 = static_cast<unsigned>(b[6]);
    if (b0 != 0xFF || (b1 & 0xF6) != 0xF0) return std::nullopt;   // the sync word 0xFFF and the layer 00
    AdtsHeader h;
    h.mpeg2 = ((b1 >> 3) & 1u) != 0;
    h.protection_absent = (b1 & 1u) != 0;
    h.profile_bits = static_cast<uint8_t>(b2 >> 6);
    h.audio_object_type = static_cast<uint8_t>(h.profile_bits + 1);
    const unsigned sfi = (b2 >> 2) & 15u;
    if (sfi > kAdtsMaxSamplingIndex) return std::nullopt;
    h.sampling_frequency_index = static_cast<uint8_t>(sfi);
    h.sample_rate = kRates[sfi];
    h.private_bit = ((b2 >> 1) & 1u) != 0;
    h.channel_configuration = static_cast<uint8_t>(((b2 & 1u) << 2) | (b3 >> 6));
    h.channels = aac_channels_of_configuration(h.channel_configuration);
    h.original_copy = ((b3 >> 5) & 1u) != 0;
    h.home = ((b3 >> 4) & 1u) != 0;
    h.copyright_id_bit = ((b3 >> 3) & 1u) != 0;
    h.copyright_id_start = ((b3 >> 2) & 1u) != 0;
    h.frame_length = ((b3 & 3u) << 11) | (b4 << 3) | (b5 >> 5);
    h.buffer_fullness = ((b5 & 0x1Fu) << 6) | (b6 >> 2);
    h.variable_rate = h.buffer_fullness == kAdtsVariableRate;
    h.raw_data_blocks = (b6 & 3u) + 1u;
    h.header_length = h.protection_absent ? static_cast<uint32_t>(kAdtsHeaderSize) : static_cast<uint32_t>(kAdtsHeaderSizeCrc);
    h.samples = h.raw_data_blocks * kAacSamplesPerBlock;
    if (h.frame_length < h.header_length) return std::nullopt;
    return h;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the ADIF header
// ---------------------------------------------------------------------------------------------------------------------------------------

AdifParse parse_adif_header(std::span<const std::byte> b) {
    AdifParse out;
    if (!b.empty() && std::memcmp(b.data(), "ADIF", std::min<size_t>(b.size(), 4)) != 0) {
        out.fault = AacFault::BadMagic;
        return out;
    }
    AdifHeader& h = out.header;   // fewer than four bytes that match the magic so far: the bit reader fails on the magic and the result stays Truncated
    BitReader r(b);
    r.read(32);   // the magic
    h.copyright_id_present = r.read(1) != 0;
    if (h.copyright_id_present)
        for (uint8_t& c : h.copyright_id) c = static_cast<uint8_t>(r.read(8));
    h.original_copy = r.read(1) != 0;
    h.home = r.read(1) != 0;
    h.bitstream_type = static_cast<uint8_t>(r.read(1));
    h.bit_rate = r.read(23);
    h.pce_count = r.read(4) + 1u;
    if (r.failed()) return out;
    for (uint32_t i = 0; i < h.pce_count; ++i) {
        if (h.bitstream_type == 0) {
            const uint32_t fullness = r.read(20);
            if (r.failed()) return out;
            h.buffer_fullness.push_back(fullness);
        }
        AacProgramConfig pce;
        const bool ok = read_aac_program_config(r, pce);
        h.pces.push_back(std::move(pce));   // the elements read so far if the bits ended
        if (!ok) return out;
    }
    h.header_size = (r.position() + 7) / 8;
    out.fault = AacFault::None;
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the walk
// ---------------------------------------------------------------------------------------------------------------------------------------

AdtsWalk walk_adts(const ByteSource& src, uint64_t begin, uint64_t end, const AdtsFixedHeader& stream, const AdtsWalkOptions& o) {
    AdtsWalk w;
    Window win(src, end);
    end = win.end();

    const auto issue = [&](Severity severity, uint64_t position, AacIssueKind kind, std::string text) {
        if (w.issues.size() < o.max_issues) w.issues.push_back({severity, position, kind, std::move(text)});
        else ++w.issues_dropped;
    };
    const auto region = [&](AdtsRegionKind kind, uint64_t offset, uint64_t length) {
        if (w.regions.size() < o.max_regions) w.regions.push_back({kind, offset, length});
        else ++w.regions_dropped;
    };

    uint64_t p = begin;
    while (p < end) {
        const uint64_t available = end - p;
        const auto v = win.at(p, 10);
        if (v.size() < kAdtsHeaderSize) {   // no room for a header: a few bytes at the end (fewer than ten cannot be a tag)
            region(AdtsRegionKind::Damaged, p, available);
            w.damaged_bytes += available;
            issue(Severity::Warning, p, AacIssueKind::DamagedRegion, std::to_string(available) + " bytes at the end are too few for a frame header");
            break;
        }
        if (const auto tag = id3v2_total(v); tag && *tag <= available) {
            region(AdtsRegionKind::Id3v2, p, *tag);
            w.id3v2_bytes = (checked<uint64_t>(w.id3v2_bytes) + *tag).value("AAC: ID3v2 bytes");
            issue(Severity::Info, p, AacIssueKind::Id3v2Inside, "an ID3v2 tag of " + std::to_string(*tag) + " bytes lies between two frames");
            p += *tag;   // checked above: *tag <= available
            continue;
        }
        const auto h = parse_adts_header(v);
        bool cut = false;
        if (h) {
            if (h->fixed() == stream) {
                if (h->frame_length <= available) {
                    w.frames = (checked<uint64_t>(w.frames) + 1u).value("AAC: frame count");
                    w.blocks = (checked<uint64_t>(w.blocks) + h->raw_data_blocks).value("AAC: block count");
                    w.frame_bytes = (checked<uint64_t>(w.frame_bytes) + h->frame_length).value("AAC: frame bytes");
                    if (h->variable_rate) w.variable_rate = true;
                    if (!w.has_frames) {
                        w.has_frames = true;
                        w.first_frame = p;
                    }
                    p += h->frame_length;   // checked above: frame_length <= available
                    w.frames_end = p;
                    continue;
                }
                cut = true;
            } else {
                issue(Severity::Warning, p, AacIssueKind::FixedHeaderChange,
                      "a frame at " + std::to_string(p) + " has another fixed header (rate " + std::to_string(h->sample_rate) + " Hz, channel configuration " +
                          std::to_string(h->channel_configuration) + ", object type " + std::to_string(h->audio_object_type) + ") than the stream");
            }
        }
        if (cut)
            issue(Severity::Warning, p, AacIssueKind::CutFrame,
                  "the frame at " + std::to_string(p) + " has a length of " + std::to_string(h->frame_length) + " bytes and runs past the end of the audio (" +
                      std::to_string(available) + " bytes are left)");

        const uint64_t total_left = o.max_scan_total > w.scanned ? o.max_scan_total - w.scanned : 0;
        const SyncResult s = resync(win, p + 1, stream, o.max_gap_scan, total_left);
        w.scanned = (checked<uint64_t>(w.scanned) + s.scanned).value("AAC: scanned bytes");
        if (s.how == Sync::GapLimit || s.how == Sync::TotalLimit) {
            w.status = s.how == Sync::GapLimit ? AdtsWalkStatus::GapTooLong : AdtsWalkStatus::ScanBudgetExceeded;
            w.stopped_at = p;
            issue(Severity::Warning, p, AacIssueKind::SearchLimit,
                  s.how == Sync::GapLimit ? "no frame found within " + std::to_string(o.max_gap_scan) + " bytes behind the damage at " + std::to_string(p) + "; the walk stops"
                                          : "the search for frames after damage exceeds the budget of " + std::to_string(o.max_scan_total) + " bytes; the walk stops at " + std::to_string(p));
            break;
        }
        if (s.how == Sync::End) {
            if (cut) {
                region(AdtsRegionKind::Cut, p, available);
                w.cut_bytes += available;
            } else {
                region(AdtsRegionKind::Damaged, p, available);
                w.damaged_bytes += available;
                issue(Severity::Warning, p, AacIssueKind::DamagedRegion, std::to_string(available) + " bytes at " + std::to_string(p) + " up to the end belong to no frame");
            }
            break;
        }
        const uint64_t gap = s.pos - p;   // s.pos > p
        region(AdtsRegionKind::Damaged, p, gap);
        w.damaged_bytes += gap;
        issue(Severity::Warning, p, AacIssueKind::DamagedRegion, std::to_string(gap) + " bytes at " + std::to_string(p) + " belong to no frame");
        p = s.pos;
    }
    w.samples = (checked<uint64_t>(w.blocks) * kAacSamplesPerBlock).value("AAC: sample count");
    return w;
}

AdtsEstimate estimate_adts_samples(const ByteSource& src, uint64_t begin, uint64_t end, const AdtsFixedHeader& stream, uint32_t sample_frames) {
    AdtsEstimate e;
    Window win(src, end);
    end = win.end();
    uint64_t p = begin;
    while (e.frames < sample_frames && p < end) {
        const auto h = parse_adts_header(win.at(p, kAdtsHeaderSize));
        if (!h || h->fixed() != stream || h->frame_length > end - p) break;
        e.bytes += h->frame_length;   // at most 100 frames of 8191 bytes by the default: no overflow; sample_frames is the caller's small number
        e.blocks += h->raw_data_blocks;
        if (h->variable_rate) e.variable_rate = true;
        p += h->frame_length;
        ++e.frames;
    }
    if (e.frames == 0) return e;
    const uint64_t size = end > begin ? end - begin : 0;
    const uint64_t per_block = e.blocks * kAacSamplesPerBlock;   // the samples of the frames looked at
    // floor(size * per_block / bytes) without a 128-bit product: (size / bytes) * per_block + (size % bytes) * per_block / bytes
    const uint64_t whole = (checked<uint64_t>(size / e.bytes) * per_block).value("AAC: estimated samples");
    const uint64_t rest = (checked<uint64_t>(size % e.bytes) * per_block).value("AAC: estimated samples") / e.bytes;
    e.samples = (checked<uint64_t>(whole) + rest).value("AAC: estimated samples");
    e.ok = true;
    return e;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the first frame
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// Three frames from `pos`, each a valid header with the first one's fixed header and whole inside the region.
bool chain_of_three(Window& win, uint64_t pos) {
    std::array<std::byte, 16> scratch;
    const uint64_t end = win.end();
    std::optional<AdtsFixedHeader> fixed;
    uint64_t q = pos;
    for (int n = 0; n < 3; ++n) {
        if (q >= end) return false;
        const auto h = parse_adts_header(win.look(q, kAdtsHeaderSize, scratch));
        if (!h) return false;
        if (!fixed) fixed = h->fixed();
        else if (h->fixed() != *fixed) return false;
        if (h->frame_length > end - q) return false;
        q += h->frame_length;
    }
    return true;
}

}  // namespace

AacStart find_first_adts_frame(const ByteSource& src, uint64_t begin, uint64_t end, uint64_t max_scan) {
    AacStart r;
    Window win(src, end);
    end = win.end();
    if (begin >= end) return r;
    // the last position examined: begin + max_scan, inside the region
    uint64_t last = end - 1;
    bool limited = false;
    if (max_scan < last - begin) {
        last = begin + max_scan;
        limited = true;
    }
    std::array<std::byte, 16> scratch;
    uint64_t p = begin;
    while (p <= last) {
        const auto s = win.from(p);
        if (s.empty()) break;
        const uint64_t n = std::min<uint64_t>(s.size(), last - p + 1);
        for (uint64_t i = 0; i < n; ++i) {
            const unsigned c = static_cast<unsigned>(s[static_cast<size_t>(i)]);
            const uint64_t pos = p + i;
            if (c == 'A') {
                const auto m = win.look(pos, 4, scratch);
                if (m.size() == 4 && std::memcmp(m.data(), "ADIF", 4) == 0) {
                    r.kind = AacStartKind::Adif;
                    r.offset = pos;
                    r.skipped = pos - begin;
                    r.scanned = pos - begin + 1;
                    return r;
                }
            } else if (c == 0xFF) {
                std::optional<AdtsHeader> direct;
                if (pos == begin) direct = parse_adts_header(win.look(pos, kAdtsHeaderSize, scratch));   // one valid frame directly at the start is enough
                if (direct || chain_of_three(win, pos)) {
                    r.kind = AacStartKind::Adts;
                    r.offset = pos;
                    r.header = direct ? direct : parse_adts_header(win.look(pos, kAdtsHeaderSize, scratch));
                    r.skipped = pos - begin;
                    r.scanned = pos - begin + 1;
                    return r;
                }
            }
        }
        p += n;
    }
    r.scanned = last - begin + 1;
    r.exhausted = limited;
    return r;
}

}  // namespace ag4
