// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/flac_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/container_tags.hpp"
#include "formats/flac_frame.hpp"
#include "formats/flac_metadata.hpp"
#include "formats/tag_extents.hpp"
#include "io/block_cache.hpp"
#include "tags/flac_picture.hpp"
#include "tags/vorbis_comment.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr uint64_t kStreamInfoSize = 34;           // RFC 9639 8.2
constexpr uint64_t kBlockHeader = 4;               // type with the last flag, 24-bit size (8.1)

// The default channel order of RFC 9639 9.1.3 as WAVEFORMATEXTENSIBLE masks, by the number of channels.
constexpr std::array<uint32_t, 9> kDefaultMasks{0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F};

constexpr std::string_view kChannelMaskField = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK";

std::string block_name(uint8_t type) {
    switch (type) {
        case 0: return "STREAMINFO";
        case 1: return "PADDING";
        case 2: return "APPLICATION";
        case 3: return "SEEKTABLE";
        case 4: return "VORBIS_COMMENT";
        case 5: return "CUESHEET";
        case 6: return "PICTURE";
        default: return "block type " + std::to_string(type);   // 7-126 reserved
    }
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool equal_nocase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

// A block in the layout: header and payload as one node (charged to budget.memory).
LayoutNode block_leaf(const FlacBlock& b, Understanding state, Budget& budget) {
    return layout_node(budget, block_name(b.type), {b.header.offset, kBlockHeader + b.payload.length}, state);
}

// The Vorbis comment in the layout: the vendor, the field count behind it, the fields, and the bytes no item covers (charged to budget.memory).
LayoutNode vorbis_node(const TagInstance& tag, Budget& budget) {
    LayoutNode node = layout_node(budget, "vorbis comment", tag.range, tag.damaged ? Understanding::Damaged : Understanding::Understood);
    uint64_t p = tag.range.offset;
    bool after_vendor = false;
    const auto gap = [&](uint64_t to) {
        if (to <= p) return;
        const bool count = after_vendor && to - p == 4;
        node.children.push_back(layout_node(budget, count ? "field count" : "unused", {p, to - p}, count ? Understanding::Understood : Understanding::Opaque));
    };
    for (size_t index = 0; index < tag.items.size(); ++index) {
        const Item& i = tag.items[index];
        if (i.raw.length == 0 || i.raw.offset < p || i.raw.end() > tag.range.end()) continue;
        gap(i.raw.offset);
        const bool vendor = index == 0 && i.key.empty();
        node.children.push_back(layout_node(budget, vendor ? "vendor" : i.key, i.raw, i.kind == ItemKind::Opaque ? Understanding::Opaque : Understanding::Understood));
        p = i.raw.end();
        after_vendor = vendor;
    }
    if (node.children.empty()) return node;
    gap(tag.range.end());
    return node;
}

class FlacReader {
public:
    FlacReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run();

private:
    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    static std::string path(const FlacBlock& b) { return "fLaC/" + block_name(b.type); }
    void add_tag_checked(TagRead read);
    LayoutNode vorbis_block(const FlacBlock& b);
    LayoutNode seektable_block(const FlacBlock& b);
    LayoutNode cuesheet_block(const FlacBlock& b);
    void flush_pictures();
    void properties(uint64_t audio_start, uint64_t region_end);

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;                      // the memory the reader keeps (MaxMemoryPerHandle); the frame search has its own scan budget
    FileModel m_;
    std::vector<LayoutNode> children_;   // the children of the root, in file order
    FlacStreamInfo si_;
    std::optional<size_t> vorbis_;       // the Vorbis comment in m_.tags
    std::vector<FlacBlock> run_;         // the run of adjacent PICTURE blocks that becomes one FlacPictures instance
};

void FlacReader::add_tag_checked(TagRead read) {
    add_tag(m_, std::move(read), limits_, budget_);   // enforces limits.max_tags_per_file
}

// The first VORBIS_COMMENT block is the tag; the RFC allows one (8.6), a second is an opaque leaf.
LayoutNode FlacReader::vorbis_block(const FlacBlock& b) {
    if (vorbis_) {
        warn(b.header.offset, path(b), "a second VORBIS_COMMENT block: the first one counts");
        return block_leaf(b, Understanding::Opaque, budget_);
    }
    VorbisCommentRead read;
    {
        const HeldChunk bytes = read_held(src_, b.payload.offset, b.payload.length, "the Vorbis comment", limits_.max_tag_size, budget_);   // held while it is parsed
        read = read_vorbis_comment(bytes.chunk.data, b.payload.offset, options_.text_fallback, limits_, budget_, m_.diagnostics);
    }
    add_tag_checked(TagRead{std::move(read.tag), std::move(read.pictures)});
    vorbis_ = m_.tags.size() - 1;
    const TagInstance& tag = m_.tags.back();
    LayoutNode node = block_leaf(b, tag.damaged ? Understanding::Damaged : Understanding::Understood, budget_);
    node.children.push_back(layout_node(budget_, "header", b.header, Understanding::Understood));
    node.children.push_back(vorbis_node(tag, budget_));
    return node;
}

LayoutNode FlacReader::seektable_block(const FlacBlock& b) {
    const HeldChunk bytes = read_held(src_, b.payload.offset, b.payload.length, "the SEEKTABLE", limits_.max_tag_size, budget_);
    const MemoryHold points(budget_.memory, bytes.chunk.data.size() / 18 * sizeof(FlacSeekPoint));   // the parsed points live while the problems are reported
    std::vector<std::string> problems;
    parse_flac_seektable(bytes.chunk.data, &problems);
    for (std::string& p : problems) warn(b.header.offset, path(b), std::move(p));
    return block_leaf(b, Understanding::Understood, budget_);
}

LayoutNode FlacReader::cuesheet_block(const FlacBlock& b) {
    const HeldChunk bytes = read_held(src_, b.payload.offset, b.payload.length, "the CUESHEET", limits_.max_tag_size, budget_);
    std::vector<std::string> problems;
    const std::optional<FlacCueSheet> cue = parse_flac_cuesheet(bytes.chunk.data, &problems);
    for (std::string& p : problems) warn(b.header.offset, path(b), std::move(p));
    if (!cue) {
        warn(b.header.offset, path(b), "the tracks of the CUESHEET do not fit into the block");
        return block_leaf(b, Understanding::Damaged, budget_);
    }
    return block_leaf(b, Understanding::Understood, budget_);
}

// One FlacPictures instance per run of adjacent PICTURE blocks (Decision 7), so that the range of the instance holds no foreign block (the AIFF
// lesson of M2.6a: one AiffText instance per run of adjacent text chunks).  The range is the run, block headers included; each item is the
// payload of its block.  A block the picture codec refuses is a damaged leaf; a run without any picture gives no instance.
void FlacReader::flush_pictures() {
    if (run_.empty()) return;
    TagInstance t;
    t.type = TagType::FlacPictures;
    t.position = TagPosition::Inside;
    t.range = {run_.front().header.offset, run_.back().payload.end() - run_.front().header.offset};
    std::vector<PictureInfo> pictures;
    std::vector<LayoutNode> nodes;
    for (const FlacBlock& b : run_) {
        const HeldChunk bytes = read_held(src_, b.payload.offset, b.payload.length, "the FLAC picture", limits_.max_tag_size, budget_);   // held while it is parsed
        try {
            FlacPictureRead r = read_flac_picture(bytes.chunk.data, b.payload.offset, limits_, budget_);
            for (Diagnostic& d : r.diagnostics) m_.diagnostics.add(d.severity, d.position, std::move(d.structure_path), std::move(d.text));
            r.info.item_index = t.items.size();
            t.items.push_back(std::move(r.item));
            pictures.push_back(std::move(r.info));
            LayoutNode node = block_leaf(b, Understanding::Understood, budget_);
            node.children.push_back(layout_node(budget_, "header", b.header, Understanding::Understood));
            node.children.push_back(layout_node(budget_, "picture", b.payload, Understanding::Understood));
            nodes.push_back(std::move(node));
        } catch (const Failure& e) {
            if (e.status() != AG4_INVALID_STRUCTURE) throw;
            warn(b.header.offset, path(b), std::string("the picture cannot be read: ") + e.what());
            t.damaged = true;
            nodes.push_back(block_leaf(b, Understanding::Damaged, budget_));
        }
    }
    run_.clear();
    if (t.items.empty()) {
        for (LayoutNode& n : nodes) children_.push_back(std::move(n));
        return;
    }
    const ByteRange range = t.range;
    const Understanding state = t.damaged ? Understanding::Damaged : Understanding::Understood;
    add_tag_checked(TagRead{std::move(t), std::move(pictures)});
    children_.push_back(layout_node(budget_, "pictures", range, state, std::move(nodes)));
}

FileModel FlacReader::run() {
    const uint64_t size = src_.size();
    const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
    const uint64_t start = leading.audio_start;

    const Chunk marker = read_chunk(src_, start, 4);
    if (marker.data.size() < 4 || marker.data[0] != std::byte{'f'} || marker.data[1] != std::byte{'L'} || marker.data[2] != std::byte{'a'} ||
        marker.data[3] != std::byte{'C'})
        throw Failure(AG4_UNSUPPORTED_FORMAT, "no fLaC marker");

    const FlacBlockWalk walk = walk_flac_blocks(src_, start + 4, size, limits_.max_items_per_tag, budget_);
    // Deviation 3 decides more; until then the RFC's "the first block MUST be STREAMINFO" is a structure the stream cannot do without.
    if (walk.blocks.empty() || walk.blocks.front().type != static_cast<uint8_t>(FlacBlockType::StreamInfo))
        throw Failure(AG4_INVALID_STRUCTURE, "the first metadata block is not STREAMINFO", static_cast<int64_t>(start + 4));
    {
        const FlacBlock& b = walk.blocks.front();
        const Chunk bytes = read_chunk(src_, b.payload.offset, static_cast<size_t>(std::min(b.payload.length, kStreamInfoSize)));
        std::vector<std::string> problems;
        const std::optional<FlacStreamInfo> si = parse_flac_streaminfo(bytes.data, &problems);
        if (!si) throw Failure(AG4_INVALID_STRUCTURE, "the STREAMINFO block is shorter than 34 bytes", static_cast<int64_t>(b.header.offset));
        si_ = *si;
        for (std::string& p : problems) warn(b.header.offset, path(b), std::move(p));
    }

    for (const TagExtent& t : leading.leading) {
        // deviation 1 (owner, 2026-10-11): read as for WAV, with a note
        m_.diagnostics.add(Severity::Info, t.range.offset, tag_name(t.kind),
                           std::string("RFC 9639 has no place for a tag in front of fLaC: the ") + tag_name(t.kind) + " tag is read as a deviation");
        children_.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    }
    const size_t leading_read = m_.tags.size();
    children_.push_back(layout_node(budget_, "fLaC", {start, 4}, Understanding::Understood));

    bool seektable = false;
    for (size_t index = 0; index < walk.blocks.size(); ++index) {
        const FlacBlock& b = walk.blocks[index];
        if (b.type != static_cast<uint8_t>(FlacBlockType::Picture) || b.clamped) flush_pictures();
        if (b.clamped) {
            warn(b.header.offset, path(b), "the block runs past the end of the file and is cut there");
            children_.push_back(block_leaf(b, Understanding::Damaged, budget_));
            continue;
        }
        switch (b.type) {
            case 0:
                if (index == 0) {
                    children_.push_back(block_leaf(b, Understanding::Understood, budget_));
                } else {
                    warn(b.header.offset, path(b), "a second STREAMINFO block: the first one counts");
                    children_.push_back(block_leaf(b, Understanding::Opaque, budget_));
                }
                break;
            case 1:   // the zero bytes are not checked (deviation 6 decides)
                children_.push_back(block_leaf(b, Understanding::Understood, budget_));
                break;
            case 2:
                if (b.payload.length < 4) {
                    warn(b.header.offset, path(b), "the APPLICATION block is too short for its ID");
                    children_.push_back(block_leaf(b, Understanding::Damaged, budget_));
                } else {
                    children_.push_back(block_leaf(b, Understanding::Understood, budget_));
                }
                break;
            case 3:
                if (seektable) {
                    warn(b.header.offset, path(b), "a second SEEKTABLE block: the first one counts");
                    children_.push_back(block_leaf(b, Understanding::Opaque, budget_));
                } else {
                    seektable = true;
                    children_.push_back(seektable_block(b));
                }
                break;
            case 4: children_.push_back(vorbis_block(b)); break;
            case 5: children_.push_back(cuesheet_block(b)); break;
            case 6:
                budget_.memory.add(memory_bytes<FlacBlock>());   // the run keeps a copy of the block until it is read
                run_.push_back(b);
                break;
            default:
                m_.diagnostics.add(Severity::Info, b.header.offset, path(b), "a metadata block of the reserved type " + std::to_string(b.type));
                children_.push_back(block_leaf(b, Understanding::Opaque, budget_));
                break;
        }
    }
    flush_pictures();

    const bool clamped_end = !walk.blocks.empty() && walk.blocks.back().clamped;   // reported with the block
    if (walk.stopped_early && !clamped_end)
        warn(walk.audio_start, "fLaC", "the metadata blocks end here without a block marked as the last one");
    else if (!walk.last_seen && !walk.stopped_early)
        warn(walk.audio_start, "fLaC", "the metadata blocks reach the end of the file without a block marked as the last one");

    // Deviation 1 (owner, 2026-10-11): ID3v1, APE and Lyrics3 at the end of the file are read as for WAV (find_trailing_tags: one directly
    // behind the other up to the end of the file, none in front of the first frame), with a note: the specification has nothing behind the
    // last frame.  The audio region runs from the first frame to the first of them (or the end of the file); the exact end (Decision 5,
    // compute_flac_audio_ranges) finds where the frames end inside it, and the bytes behind them are no audio.
    const uint64_t audio_start = walk.audio_start;
    uint64_t region_end = size;
    std::vector<LayoutNode> trailing;
    if (audio_start < size) {
        const TagExtents behind = find_trailing_tags(src_, audio_start, limits_, leading.leading.size() + (m_.tags.size() - leading_read));
        region_end = behind.audio_end;
        for (const TagExtent& t : behind.trailing) {
            m_.diagnostics.add(Severity::Info, t.range.offset, tag_name(t.kind),
                               std::string("RFC 9639 has no place for a tag behind the last frame: the ") + tag_name(t.kind) +
                                   " tag is read as a deviation");
            trailing.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));
        }
    }
    if (region_end > audio_start) children_.push_back(layout_node(budget_, "audio", {audio_start, region_end - audio_start}, Understanding::Understood));
    for (LayoutNode& n : trailing) children_.push_back(std::move(n));

    properties(audio_start, region_end);

    m_.layout = layout_node(budget_, "file", {0, size}, Understanding::Understood, std::move(children_));
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

// Decision 4 (the duration and the bit rate), Decision 5 (the ranges of the analysis), RFC 9639 8.6.2 and 9.1.3 (the channels).
void FlacReader::properties(uint64_t audio_start, uint64_t region_end) {
    m_.format.container = Container::Flac;
    m_.format.codec = Codec::Flac;
    m_.format.raw_codec_id = 0;
    m_.format.confidence = 100;

    AudioProperties& a = m_.audio;
    a.sample_rate = si_.sample_rate;
    a.channels = si_.channels;
    a.bits_per_sample = si_.bits;
    a.mode = si_.channels == 1 ? ChannelMode::Mono : (si_.channels == 2 ? ChannelMode::Stereo : ChannelMode::Multichannel);
    a.speaker_mask = si_.channels < kDefaultMasks.size() ? kDefaultMasks[si_.channels] : 0;
    if (vorbis_) {
        const TagInstance& tag = m_.tags[*vorbis_];
        if (const std::optional<uint32_t> mask = vorbis_channel_mask(tag)) {
            a.speaker_mask = *mask;
        } else {
            for (const Item& i : tag.items)
                if (equal_nocase(i.key, kChannelMaskField)) {
                    warn(i.raw.offset, "VORBIS_COMMENT/" + i.key, "the channel mask is not \"0x\" and 1 to 8 hexadecimal digits: the default channel order is used");
                    break;
                }
        }
    }

    // the first frame: where the audio starts, and the blocking strategy the last frame has to have
    const FlacStreamValues values = stream_values(si_);
    std::optional<FlacFrameHeader> first;
    if (region_end > audio_start) {
        const Chunk h = read_chunk(src_, audio_start, kFlacMaxHeaderLength);
        first = parse_flac_frame_header(h.data, values);
        if (!first) warn(audio_start, "audio", "there is no valid frame header where the metadata blocks end");
    }
    std::optional<FlacFramePosition> last;
    if (first) {
        Budget budget(limits_);
        last = find_last_flac_frame(src_, audio_start, region_end, *first, values, limits_.max_scan_without_structure, budget);
    }

    // Deviation 9 (owner, 2026-10-11): RFC 9639 9 lets the frames change sample rate, channels and bit depth against STREAMINFO ("a decoder MAY
    // choose to stop decoding on such a change").  The first and the last frame are compared with STREAMINFO (a header that refers to
    // STREAMINFO for its rate or depth agrees by definition); a difference is one warning, the reported values stay those of STREAMINFO, and
    // a changed rate makes the duration inexact (the samples of STREAMINFO or the last frame count samples of different rates).  No walk over
    // every frame: a change between them is not seen.
    bool rate_changes = false;
    {
        std::string changes;
        const auto compare = [&](const FlacFrameHeader& h, const char* which) {
            std::string d;
            if (h.sample_rate != si_.sample_rate) {
                d += ", " + std::to_string(h.sample_rate) + " Hz";
                rate_changes = true;
            }
            if (h.channels != si_.channels) d += ", " + std::to_string(h.channels) + (h.channels == 1 ? " channel" : " channels");
            if (h.bits != si_.bits) d += ", " + std::to_string(h.bits) + " bits";
            if (!d.empty()) changes += std::string(changes.empty() ? "" : "; ") + "the " + which + " frame has" + d.substr(1);
        };
        if (first) compare(*first, "first");
        if (last && last->offset != audio_start) compare(last->header, "last");
        if (!changes.empty())
            warn(audio_start, "audio",
                 "the audio properties change in the stream: STREAMINFO has " + std::to_string(si_.sample_rate) + " Hz, " +
                     std::to_string(si_.channels) + (si_.channels == 1 ? " channel, " : " channels, ") + std::to_string(si_.bits) + " bits; " + changes +
                     " (the values of STREAMINFO are reported)");
    }

    if (si_.total_samples > 0) {
        a.samples = si_.total_samples;
        a.samples_exact = !rate_changes;
    } else if (first) {
        // total samples 0 = unknown (8.2): the last frame tells them
        if (last) {
            a.samples = last->header.first_sample + last->header.block_size;
            a.samples_exact = !rate_changes;
        } else {
            warn(region_end, "audio", "STREAMINFO does not give the total samples and no last frame is found: the duration is unknown");
        }
    } else if (region_end > audio_start) {
        warn(audio_start, "audio", "STREAMINFO does not give the total samples and the first frame is not valid: the duration is unknown");
    }

    // FLAC is variable by nature: every frame is as long as its samples compress, so the bit rate is the average over the audio region
    uint32_t bitrate = 0;
    uint64_t bits = 0, scaled = 0;
    if (a.samples > 0 && checked_mul(region_end - audio_start, uint64_t{8}, bits) && checked_mul(bits, uint64_t{si_.sample_rate}, scaled))
        if (!checked_narrow(scaled / a.samples, bitrate)) bitrate = 0;
    a.bitrate_average = bitrate;
    a.bitrate_nominal = bitrate;
    a.vbr = true;
    a.encoder_delay = 0;
    a.encoder_padding = 0;

    m_.audio_ranges.limit = region_end;
    if (region_end > audio_start) {
        m_.audio_ranges.ranges = {{audio_start, region_end - audio_start}};
        m_.audio_ranges.exact = false;
    } else {
        m_.audio_ranges.exact = true;   // no audio bytes: nothing to compute
    }
}

// The first STREAMINFO of a model read by read_flac (the first layout node of that name: its block header and its 34 bytes).
std::optional<FlacStreamInfo> streaminfo_of(const ByteSource& src, const FileModel& model) {
    for (const LayoutNode& n : model.layout.children)
        if (n.name == "STREAMINFO") {
            const Chunk bytes = read_chunk(src, n.range.offset + kBlockHeader, static_cast<size_t>(kStreamInfoSize));
            return parse_flac_streaminfo(bytes.data);
        }
    return std::nullopt;
}

}  // namespace

FileModel read_flac(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return FlacReader(src, options).run();
}

AudioRanges compute_flac_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits) {
    if (model.audio_ranges.exact || model.audio_ranges.ranges.empty()) return model.audio_ranges;
    const uint64_t start = model.audio_ranges.ranges.front().offset;
    const uint64_t limit = model.audio_ranges.limit;
    AudioRanges r;
    r.exact = true;
    r.limit = limit;
    // Without a last frame or a footer that holds, the range reaches up to the limit: the model is const here and cannot take a diagnostic,
    // and the analysis has reported the frame that does not parse already.
    r.ranges = {{start, limit - start}};

    const std::optional<FlacStreamInfo> si = streaminfo_of(src, model);
    if (!si) return r;
    const FlacStreamValues values = stream_values(*si);
    const Chunk h = read_chunk(src, start, kFlacMaxHeaderLength);
    const std::optional<FlacFrameHeader> first = parse_flac_frame_header(h.data, values);
    if (!first) return r;
    Budget budget(limits);
    const std::optional<FlacFramePosition> last = find_last_flac_frame(src, start, limit, *first, values, limits.max_scan_without_structure, budget);
    if (!last) return r;

    // Decision 5 (owner, 2026-10-11): the last frame ends where its subframes end, walked bit by bit, and its footer CRC-16 holds; the bytes
    // behind it are no audio.  A last frame that does not end so (damaged, or cut by the limit) leaves the range up to the limit.
    if (const std::optional<uint64_t> end = flac_frame_end(src, last->offset, last->header, limit, budget)) r.ranges = {{start, *end - start}};
    return r;
}

}  // namespace ag4
