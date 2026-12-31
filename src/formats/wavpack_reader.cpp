// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/wavpack_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/container_tags.hpp"
#include "formats/tag_extents.hpp"
#include "formats/wavpack.hpp"
#include "io/block_cache.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr size_t kScanStep = 64 * 1024;   // the block scan reads the file in pieces of this size

std::string hex(uint32_t v, int digits) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%0*x", digits, static_cast<unsigned>(v));
    return buf;
}

// The facts of the first block with audio: its header and the sub-blocks the analysis uses (the first of each id).
struct AudioBlock {
    uint64_t position = 0;
    WavpackBlockHeader header;
    bool has_wv_bitstream = false;    // 0x0a
    bool has_wvc_bitstream = false;   // 0x0b
    bool has_dsd_bitstream = false;   // 0x0e: the shift, then the DSD audio
    std::optional<WavpackChannelInfo> channel_info;
    std::optional<uint32_t> custom_rate;
    std::optional<uint32_t> dsd_shift;
};

class WavpackReader {
public:
    WavpackReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run();

private:
    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    void info(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Info, position, path, std::move(text)); }
    LayoutNode node(std::string name, uint64_t begin, uint64_t end, Understanding state = Understanding::Understood, std::vector<LayoutNode> children = {}) {
        return layout_node(budget_, std::move(name), {begin, end - begin}, state, std::move(children));
    }
    void leaf(std::string name, uint64_t begin, uint64_t end, Understanding state = Understanding::Understood) {
        if (end > begin) children_.push_back(node(std::move(name), begin, end, state));
    }

    std::optional<uint64_t> find_first(uint64_t from) const;
    WavpackBlockHeader first_header(uint64_t position);
    void walk(uint64_t first, uint64_t region_end);
    void audio_block(uint64_t position, uint64_t end, const WavpackBlockHeader& h);
    void last_block(uint64_t from, uint64_t region_end);
    void sub_block(const WavpackSubBlock& s, uint64_t position, AudioBlock& a);
    void properties(const WavpackBlockHeader& first, uint64_t first_position, uint64_t region_end);

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;
    FileModel m_;
    std::vector<LayoutNode> children_;
    std::optional<AudioBlock> audio_;
    std::optional<uint64_t> audio_end_;   // the end of the last block when data that is no block follows it (deviation 1)
};

// "wvpk" directly at `from` (behind the tags at the start) is taken whatever its version: the reader reports a version outside 0x402..0x410 (Decision 1).
// Else, for the extension "wv" only, the first block within limits.max_scan_without_structure bytes behind it (the rule of Monkey's Audio deviation 3).
std::optional<uint64_t> WavpackReader::find_first(uint64_t from) const {
    const Chunk c = read_chunk(src_, from, 4);
    if (c.data.size() == 4 && std::memcmp(c.data.data(), "wvpk", 4) == 0) return from;
    if (!wavpack_extension(options_.extension_hint)) return std::nullopt;
    return find_wavpack_block(src_, from, limits_.max_scan_without_structure);
}

// The header of the first block; its failures carry the position in the file.
WavpackBlockHeader WavpackReader::first_header(uint64_t position) {
    const Chunk c = read_chunk(src_, position, kWavpackHeaderSize);
    budget_.scan_bytes.add(c.data.size());
    try {
        return parse_wavpack_block_header(c.data);
    } catch (const Failure& f) {
        throw Failure(f.status(), f.what(), static_cast<int64_t>(position + static_cast<uint64_t>(std::max<int64_t>(f.position(), 0))), "block");
    }
}

// From the first block to the first block with audio, a hop of ckSize + 8 each (the blocks without audio in front of it hold metadata, such as the RIFF header
// of the original file); the blocks behind it are not read (Decision 2).  The hops are bounded by limits.max_scan_without_structure bytes behind the first block.
void WavpackReader::walk(uint64_t first, uint64_t region_end) {
    uint64_t pos = first;
    while (pos < region_end) {
        if (pos > first && pos - first > limits_.max_scan_without_structure) {
            warn(pos, "blocks", "no block with audio within " + std::to_string(limits_.max_scan_without_structure) +
                                    " bytes behind the first block: the format is unknown; the blocks behind are not read");
            leaf("blocks", pos, region_end);
            return;
        }
        const Chunk c = read_chunk(src_, pos, kWavpackHeaderSize);
        budget_.scan_bytes.add(c.data.size());
        std::optional<WavpackBlockHeader> h;
        std::string why;
        if (region_end - pos < kWavpackHeaderSize) {
            why = "only " + std::to_string(region_end - pos) + " bytes are left up to the tags at the end (or the end of the file)";
        } else {
            try {
                h = parse_wavpack_block_header(c.data);
            } catch (const Failure& f) {
                why = f.what();
            }
        }
        if (!h) {
            warn(pos, "blocks", "no block header at " + std::to_string(pos) + " (" + why + ") and no block with audio in front of it: the format is unknown; the " +
                                    std::to_string(region_end - pos) + " bytes behind are not accounted for");
            leaf("unaccounted data", pos, region_end, Understanding::Opaque);
            return;
        }
        uint64_t end = 0;
        if (!checked_add(pos, h->block_length, end) || end > region_end) {
            warn(pos, "block", "the block of " + std::to_string(h->block_length) + " bytes runs past the tags at the end (or the end of the file) at " +
                                   std::to_string(region_end) + ": it is cut there");
            end = region_end;
            m_.audio_cut = true;
        }
        if (h->block_samples > 0) {
            audio_block(pos, end, *h);
            last_block(end, region_end);
            return;
        }
        leaf("block", pos, end);
        pos = end;
    }
    warn(region_end, "blocks", "no block with audio up to the tags at the end (or the end of the file): the format is unknown");
}

// Deviation 1 (owner, 2026-10-22): the last block, found by a search backward from the tags at the end (or the end of the file) for a header that parses,
// within limits.max_scan_without_structure bytes in front of them; the blocks between `from` (the end of the first block with audio) and it are not read
// (Decision 2).  A last block that ends in front of the region leaves data that is no block: the audio range ends at the block.  One that runs past it is
// cut; the range keeps the region.
void WavpackReader::last_block(uint64_t from, uint64_t region_end) {
    if (from >= region_end) return;
    const uint64_t lowest = region_end - std::min(region_end - from, limits_.max_scan_without_structure);
    std::optional<uint64_t> found;
    std::optional<WavpackBlockHeader> header;   // empty for a header cut by the region
    for (uint64_t piece_end = region_end; piece_end > lowest && !found;) {
        const uint64_t piece_begin = piece_end - std::min<uint64_t>(piece_end - lowest, kScanStep);
        const Chunk c = read_chunk(src_, piece_begin, static_cast<size_t>(std::min<uint64_t>(region_end, piece_end + 3) - piece_begin));   // + 3: a magic across
        budget_.scan_bytes.add(c.data.size());
        for (size_t i = static_cast<size_t>(piece_end - piece_begin); i-- > 0 && !found;) {
            if (i + 4 > c.data.size() || std::memcmp(c.data.data() + i, "wvpk", 4) != 0) continue;
            const uint64_t pos = piece_begin + i;
            if (region_end - pos < kWavpackHeaderSize) {
                found = pos;
                continue;
            }
            const Chunk hc = read_chunk(src_, pos, kWavpackHeaderSize);
            budget_.scan_bytes.add(hc.data.size());
            try {
                header = parse_wavpack_block_header(hc.data);
                found = pos;
            } catch (const Failure&) {
                // no header: data in front of the end that is no block, or a block's bitstream
            }
        }
        piece_end = piece_begin;
    }

    if (!found) {
        if (lowest > from) {
            info(region_end, "blocks", "no block header within " + std::to_string(region_end - lowest) +
                                           " bytes in front of the tags at the end (or the end of the file): the end of the last block is not checked");
            leaf("blocks", from, region_end);   // not read
            return;
        }
        // nothing behind the first block with audio is a block
        warn(from, "blocks", std::to_string(region_end - from) + " bytes behind the block with audio are no block: they are not accounted for");
        leaf("unaccounted data", from, region_end, Understanding::Opaque);
        audio_end_ = from;
        return;
    }
    const uint64_t pos = *found;
    leaf("blocks", from, pos);   // not read
    uint64_t end = 0;
    const bool cut = !header || !checked_add(pos, header->block_length, end) || end > region_end;
    m_.audio_cut = m_.audio_cut || cut;
    if (!header) {
        warn(pos, "block", "the last block has only " + std::to_string(region_end - pos) + " bytes up to the tags at the end (or the end of the file): it is cut");
        leaf("block", pos, region_end, Understanding::Damaged);
    } else if (cut) {
        warn(pos, "block", "the last block of " + std::to_string(header->block_length) + " bytes runs past the tags at the end (or the end of the file) at " +
                               std::to_string(region_end) + ": it is cut");
        leaf("block", pos, region_end, Understanding::Damaged);
    } else {
        leaf("block", pos, end);
        if (end < region_end) {
            warn(end, "blocks", std::to_string(region_end - end) + " bytes behind the last block are no block: they are not accounted for");
            leaf("unaccounted data", end, region_end, Understanding::Opaque);
            audio_end_ = end;
        }
    }
}

// The first block with audio: the header and the sub-blocks up to the end of the block (or the region), at most limits.max_scan_without_structure bytes of
// them (the metadata sub-blocks lie in front of the bitstream; a block is at most about 1 MB by the format description).
void WavpackReader::audio_block(uint64_t position, uint64_t end, const WavpackBlockHeader& h) {
    AudioBlock a;
    a.position = position;
    a.header = h;
    const uint64_t payload_begin = position + kWavpackHeaderSize;
    const uint64_t payload_length = end - payload_begin;   // the walk cut the block at the region, which holds its header
    const uint64_t length = std::min(payload_length, limits_.max_scan_without_structure);
    const Chunk payload = read_chunk(src_, payload_begin, static_cast<size_t>(length));
    budget_.scan_bytes.add(payload.data.size());

    std::vector<LayoutNode> parts;
    parts.push_back(node("header", position, payload_begin));
    std::vector<WavpackSubBlock> subs;
    uint64_t walked = 0;
    std::optional<Failure> broken;
    try {
        walked = walk_wavpack_subblocks(payload.data, [&](const WavpackSubBlock& s) { subs.push_back(s); });
    } catch (const Failure& f) {
        walked = static_cast<uint64_t>(std::max<int64_t>(f.position(), 0));
        broken = f;
    }
    for (size_t i = 0; i < subs.size(); ++i) {
        const uint64_t sub_end = i + 1 < subs.size() ? subs[i + 1].offset : walked;
        parts.push_back(node("sub-block " + hex(subs[i].id, 2), payload_begin + subs[i].offset, payload_begin + sub_end));
        sub_block(subs[i], payload_begin + subs[i].offset, a);
    }
    if (walked < payload_length) {
        // a sub-block cut by the bound of the read, not by the block, is not damaged
        if (broken && !(broken->status() == AG4_TRUNCATED && length < payload_length)) {
            warn(payload_begin + walked, "block/sub-block", std::string(broken->what()) + ": the rest of the block is damaged");
            parts.push_back(node("damaged", payload_begin + walked, end, Understanding::Damaged));
        } else {
            info(payload_begin + walked, "block", "the sub-blocks behind " + std::to_string(length) + " bytes of the block are not read");
            parts.push_back(node("sub-blocks", payload_begin + walked, end));
        }
    }
    children_.push_back(node("block", position, end, Understanding::Understood, std::move(parts)));

    // Decision 6: a correction file holds the wvc bitstream instead of the wv bitstream
    if (a.has_wvc_bitstream && !a.has_wv_bitstream)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "a WavPack correction file (.wvc): the first block with audio holds the correction bitstream 0x0b and no bitstream 0x0a",
                      static_cast<int64_t>(position), "block");
    // Task 7 (owner, 2026-10-22): a block with samples and no bitstream at all (0x0a, 0x0b, or 0x0e of a DSD block), when every sub-block was walked
    if (!a.has_wv_bitstream && !a.has_wvc_bitstream && !(h.dsd && a.has_dsd_bitstream) && walked >= payload_length)
        info(position, "block", "the first block with audio has no bitstream 0x0a: its samples cannot be decoded");
    if (h.reserved_bit_27) info(position, "block", "the reserved flag bit 27 is set: it is ignored");
    audio_ = std::move(a);
}

// The sub-blocks the analysis uses, the first of each id; a sub-block that cannot be decoded is a warning and is not used.
void WavpackReader::sub_block(const WavpackSubBlock& s, uint64_t position, AudioBlock& a) {
    const std::string path = "block/sub-block " + hex(s.id, 2);
    try {
        switch (s.id) {
            case 0x0a: a.has_wv_bitstream = true; break;
            case 0x0b: a.has_wvc_bitstream = true; break;
            case kWavpackIdChannelInfo:
                if (!a.channel_info) a.channel_info = decode_wavpack_channel_info(s.data);
                break;
            case kWavpackIdSampleRate:
                if (!a.custom_rate) a.custom_rate = decode_wavpack_custom_rate(s.data);
                break;
            case kWavpackIdDsd:
                a.has_dsd_bitstream = true;
                if (!a.dsd_shift) a.dsd_shift = decode_wavpack_dsd_shift(s.data);
                break;
            case kWavpackIdMd5: {
                // a fact without a field of the model (plan, "Rules proposed from the sources")
                const std::array<uint8_t, 16> md5 = decode_wavpack_md5(s.data);
                std::string text = "the MD5 of the original audio data is ";
                for (const uint8_t b : md5) text += hex(b, 2).substr(2);
                info(position, path, std::move(text));
                break;
            }
            default: break;
        }
    } catch (const Failure& f) {
        warn(position, path, std::string(f.what()) + ": the sub-block is not used");
    }
}

FileModel WavpackReader::run() {
    const uint64_t size = src_.size();
    const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
    const uint64_t start = leading.audio_start;
    const std::optional<uint64_t> first = find_first(start);
    if (!first)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "no WavPack block (\"wvpk\") behind the tags at the start", static_cast<int64_t>(start));
    const WavpackBlockHeader h = first_header(*first);
    if (!h.version_supported)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "WavPack stream version " + hex(h.version, 3) + ": only 0x402 to 0x410 are read", static_cast<int64_t>(*first), "block");

    for (const TagExtent& t : leading.leading) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    if (*first > start) {
        warn(start, "junk", std::to_string(*first - start) + " bytes in front of the first block are no tag: they are skipped (junk)");
        leaf("junk", start, *first, Understanding::Opaque);
    }

    // The tags at the end, never inside the header of the first block; the region from the first block to the first of them is the audio range of concept 8.
    const TagExtents behind = find_trailing_tags(src_, wavpack_tag_scan_start(src_, *first), limits_, m_.tags.size());
    const uint64_t region_end = behind.audio_end;
    walk(*first, region_end);
    for (const TagExtent& t : behind.trailing) children_.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));

    properties(h, *first, region_end);
    m_.layout = layout_node(budget_, "file", {0, size}, Understanding::Understood, std::move(children_));
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

// The rules of docs/formats/wavpack.md: the format of the first block with audio, the duration from its total_samples (not exact), the audio range of
// concept 8.  Without a block with audio the identity alone is known.
void WavpackReader::properties(const WavpackBlockHeader& first, uint64_t first_position, uint64_t region_end) {
    FormatInfo& f = m_.format;
    f.container = Container::WavPack;
    f.codec = Codec::WavPack;
    f.raw_codec_id = 0;
    f.version = first.version;
    f.confidence = 100;

    // concept 8: everything between the tags at the start and the tags at the end, the blocks without audio included, up to the end of the last block
    // when data that is no block follows it (deviation 1); exact
    const uint64_t audio_end = audio_end_.value_or(region_end);
    m_.audio_ranges.exact = true;
    m_.audio_ranges.in_sample_order = false;
    m_.audio_ranges.limit = region_end;
    m_.audio_ranges.ranges = {{first_position, audio_end - first_position}};   // not empty: the first block with audio lies in front of audio_end
    if (!audio_) return;

    const WavpackBlockHeader& h = audio_->header;
    const uint64_t at = audio_->position;
    f.profile = static_cast<uint16_t>((h.hybrid ? 2 : 1) | (h.float_data ? 0x10 : 0) | (h.dsd ? 0x20 : 0));

    AudioProperties& a = m_.audio;
    // the rate: the table, or 0x27 for index 15; a DSD file multiplies it by 1 << shift of 0x0e, the "byte" rate of WavpackGetSampleRate in which
    // total_samples counts, and states the multiplier (owner, 2026-10-22)
    if (h.rate_index < kWavpackRateCustom) {
        a.sample_rate = wavpack_standard_sample_rate(h.rate_index);
        if (audio_->custom_rate)
            info(at, "block/sub-block 0x27", "a custom sample rate of " + std::to_string(*audio_->custom_rate) + " with the standard rate index " +
                                                 std::to_string(h.rate_index) + ": the table rate " + std::to_string(a.sample_rate) + " is taken");
    } else if (audio_->custom_rate) {
        a.sample_rate = *audio_->custom_rate;
    } else {
        warn(at, "block", "the rate index 15 (custom) without a usable sub-block 0x27: the sample rate is unknown");
    }
    if (h.dsd) {
        a.rate_multiplier = audio_->dsd_shift ? 1u << *audio_->dsd_shift : 1u;
        const uint64_t byte_rate = uint64_t{a.sample_rate} * a.rate_multiplier;   // both below 2^32: no overflow in 64 bits
        if (byte_rate > UINT32_MAX) {
            warn(at, "block/sub-block 0x0e", "the DSD rate " + std::to_string(a.sample_rate) + " x " + std::to_string(a.rate_multiplier) +
                                                 " is above 4294967295: the sample rate is unknown");
            a.sample_rate = 0;
        } else {
            a.sample_rate = static_cast<uint32_t>(byte_rate);
        }
    }

    // the channels (Decision 3): a block that is a sequence of its own is mono or stereo by its flag; the first block of a longer sequence takes 0x0d
    const bool single = h.initial_block && h.final_block;
    uint32_t channels = h.mono ? 1 : 2;
    if (audio_->channel_info) {
        const WavpackChannelInfo& ci = *audio_->channel_info;
        a.speaker_mask = ci.mask;
        if (single && ci.channels != channels) {
            info(at, "block/sub-block 0x0d", "the channel info says " + std::to_string(ci.channels) + " channels, the block (a sequence of its own) " +
                                                 std::to_string(channels) + ": the block's count is taken");
        } else if (!single) {
            if (ci.channels == 0) warn(at, "block/sub-block 0x0d", "the channel info says 0 channels: the count of the block, " + std::to_string(channels) + ", is taken");
            else channels = ci.channels;
        }
    } else if (!single) {
        warn(at, "block", "the first block with audio starts a sequence of several blocks and has no channel info 0x0d: the channel count is that of the block, " +
                              std::to_string(channels));
    }
    if (channels > 255) warn(at, "block/sub-block 0x0d", "the file has " + std::to_string(channels) + " channels, more than 255");
    else a.channels = static_cast<uint8_t>(channels);
    a.mode = a.channels == 1 ? ChannelMode::Mono : (a.channels == 2 ? ChannelMode::Stereo : (a.channels > 2 ? ChannelMode::Multichannel : ChannelMode::Unknown));
    a.bits_per_sample = static_cast<uint16_t>(h.dsd ? 0 : (h.float_data ? 32 : h.bytes_per_sample * 8));

    // the duration (Decision 2): total_samples of the first block with audio when it starts the file; the blocks are not summed
    const bool rate_valid = a.sample_rate <= static_cast<uint32_t>(INT32_MAX);
    if (!rate_valid) warn(at, "block", "the sample rate " + std::to_string(a.sample_rate) + " is above 2147483647: the duration is unknown");
    if (h.block_index != 0) {
        warn(at, "block", "the first block with audio starts at sample " + std::to_string(h.block_index) + ", not 0: the duration is unknown");
    } else if (h.total_samples_unknown) {
        warn(at, "block", "the total number of samples is unknown (all ones): the duration is unknown");
    } else if (rate_valid) {
        a.samples = h.total_samples;
    }
    a.samples_exact = false;
    a.vbr = true;

    // the average bit rate over the audio range
    const uint64_t bytes = audio_end - first_position;
    uint64_t bits = 0, scaled = 0;
    uint32_t rate = 0;
    if (a.samples > 0 && checked_mul(bytes, uint64_t{8}, bits) && checked_mul(bits, uint64_t{a.sample_rate}, scaled) && checked_narrow(scaled / a.samples, rate))
        a.bitrate_average = rate;
    a.bitrate_nominal = a.bitrate_average;
}

}  // namespace

bool wavpack_extension(std::string_view hint) {
    if (!hint.empty() && hint.front() == '.') hint.remove_prefix(1);
    return hint.size() == 2 && std::tolower(static_cast<unsigned char>(hint[0])) == 'w' && std::tolower(static_cast<unsigned char>(hint[1])) == 'v';
}

std::optional<uint64_t> find_wavpack_block(const ByteSource& src, uint64_t from, uint64_t max_scan) {
    const uint64_t size = src.size();
    if (size < 10 || from > size - 10) return std::nullopt;
    const uint64_t window_end = max_scan > size - from ? size : from + max_scan;   // checked: from + max_scan may not be representable
    const uint64_t last = std::min(window_end, size - 10);   // the last position that may start the magic, ckSize and the version
    for (uint64_t pos = from; pos <= last;) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(kScanStep, last - pos + 1));   // candidates in this piece
        const Chunk c = read_chunk(src, pos, n + 9);
        for (size_t i = 0; i < n && i + 10 <= c.data.size(); ++i) {
            if (std::memcmp(c.data.data() + i, "wvpk", 4) != 0) continue;
            uint32_t ck = 0;
            uint16_t version = 0;
            for (size_t k = 4; k-- > 0;) ck = (ck << 8) | static_cast<uint32_t>(c.data[i + 4 + k]);
            version = static_cast<uint16_t>(static_cast<uint32_t>(c.data[i + 8]) | static_cast<uint32_t>(c.data[i + 9]) << 8);
            if (ck >= 24 && version >= kWavpackMinVersion && version <= kWavpackMaxVersion) return pos + i;
        }
        pos += n;
    }
    return std::nullopt;
}

bool wavpack_correction_payload(std::span<const std::byte> payload) {
    bool wv = false, wvc = false;
    try {
        walk_wavpack_subblocks(payload, [&](const WavpackSubBlock& s) {
            wv = wv || s.id == 0x0a;
            wvc = wvc || s.id == 0x0b;
        });
    } catch (const Failure&) {
        // judged by the sub-blocks in front of the cut
    }
    return wvc && !wv;
}

uint64_t wavpack_tag_scan_start(const ByteSource&, uint64_t audio_start) { return audio_start + kWavpackHeaderSize; }

FileModel read_wavpack(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return WavpackReader(src, options).run();
}

}  // namespace ag4
