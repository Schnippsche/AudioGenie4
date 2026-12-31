// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/aiff_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/riff_layout.hpp"
#include "formats/tag_extents.hpp"
#include "formats/wav_reader.hpp"
#include "io/block_cache.hpp"
#include "tags/riff_info.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr uint64_t kCommAiff = 18;        // numChannels, numSampleFrames, sampleSize, sampleRate (AIFF 1.3)
constexpr uint64_t kCommAifc = 18 + 4 + 1;   // + compressionType and the count byte of the pstring compressionName (AIFF-C draft)
constexpr uint32_t kFverTimestamp = 0xA2805140u;   // AIFF-C version 1
constexpr uint32_t kNone = 0x4E4F4E45u;            // 'NONE': uncompressed big-endian PCM

constexpr uint64_t kIma4SamplesPerPacket = 64;   // 'ima4': one packet = 64 samples per channel in 34 bytes per channel

constexpr uint32_t fourcc(const char (&s)[5]) noexcept {
    return (static_cast<uint32_t>(static_cast<unsigned char>(s[0])) << 24) | (static_cast<uint32_t>(static_cast<unsigned char>(s[1])) << 16) |
           (static_cast<uint32_t>(static_cast<unsigned char>(s[2])) << 8) | static_cast<uint32_t>(static_cast<unsigned char>(s[3]));
}

// What a compression type means for the model (owner's decision on deviation 6, 2026-10-10; Apple's types after the 1991 draft).
// `bits`: the bits per sample of the model; 0 = the COMM sampleSize for Pcm, unknown for the coded types.  `stored_bytes`: the bytes one
// sample takes in the sound data where that is not sampleSize rounded up to bytes (0 = rounded sampleSize).
struct CompressionKind {
    Codec codec;
    uint16_t bits;
    uint16_t stored_bytes;
};

// Cross-check: FFmpeg libavformat/aiffdec.c with the table ff_codec_aiff_tags of libavformat/aiff.c ('NONE', 'twos', 'sowt', 'in24', 'in32',
// 'raw ' = PCM; 'fl32', 'fl64'; 'ulaw', 'alaw'; 'ima4' = ADPCM_IMA_QT with block_duration 64 and block_align 34 x channels).  The upper-case
// spellings ('FL32', 'FL64', 'ULAW', 'ALAW') are written by Apple tools and are part of the decision.
CompressionKind compression_kind(uint32_t type) noexcept {
    if (type == kNone || type == fourcc("twos") || type == fourcc("sowt") || type == fourcc("in24") || type == fourcc("in32")) return {Codec::Pcm, 0, 0};
    if (type == fourcc("raw ")) return {Codec::Pcm, 0, 1};
    if (type == fourcc("fl32") || type == fourcc("FL32")) return {Codec::PcmFloat, 32, 4};
    if (type == fourcc("fl64") || type == fourcc("FL64")) return {Codec::PcmFloat, 64, 8};
    if (type == fourcc("ulaw") || type == fourcc("ULAW")) return {Codec::MuLaw, 8, 1};
    if (type == fourcc("alaw") || type == fourcc("ALAW")) return {Codec::ALaw, 8, 1};
    if (type == fourcc("ima4")) return {Codec::Adpcm, 0, 0};
    return {Codec::Other, 0, 0};   // ACE2, ACE8, MAC3, MAC6 and every unknown type
}

using Id = std::array<char, 4>;

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }

uint32_t read32(const std::byte* p) noexcept {
    return (u8(p[0]) << 24) | (u8(p[1]) << 16) | (u8(p[2]) << 8) | u8(p[3]);
}

uint16_t read16(const std::byte* p) noexcept { return static_cast<uint16_t>((u8(p[0]) << 8) | u8(p[1])); }

// The COMM chunk (AIFF 1.3, AIFF-C draft).
struct Comm {
    uint16_t channels = 0;
    uint32_t frames = 0;
    uint16_t sample_size = 0;
    uint32_t sample_rate = 0;
    uint32_t compression = 0;   // the FOURCC; 0 for AIFF
};

// The SSND chunk: offset and blockSize, and where the sample frames lie.
struct Ssnd {
    ByteRange sound;   // the sample frames: `offset` bytes into the sound data, to the end of the chunk (clamped)
};

class AiffReader {
public:
    AiffReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run();

private:
    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    std::string path(const RiffChunk& c) const { return form_name_ + "/" + chunk_name(c.id); }
    Comm read_comm(const RiffChunk& c) const;
    LayoutNode ssnd_chunk(const RiffChunk& c);
    LayoutNode id3_chunk(const RiffChunk& c);
    void flush_text();
    void properties();

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;           // the budgets of the analysis; budget_.memory counts what the reader keeps (MaxMemoryPerHandle)
    FileModel m_;
    std::string form_name_ = "FORM";
    bool aifc_ = false;
    uint64_t start_ = 0;      // the FORM chunk, behind the leading tags
    uint64_t form_end_ = 0;
    std::optional<Comm> comm_;
    std::optional<Ssnd> ssnd_;
    bool ssnd_seen_ = false;
    std::vector<LayoutNode> form_children_;
    // the run of adjacent text chunks that is read as one AiffText instance, and where its leaves start in form_children_
    std::vector<RiffChunk> run_;
    size_t run_first_ = 0;
};

Comm AiffReader::read_comm(const RiffChunk& c) const {
    const uint64_t need = aifc_ ? kCommAifc : kCommAiff;
    if (c.payload.length < need)
        throw Failure(AG4_INVALID_STRUCTURE, "the COMM chunk is shorter than " + std::to_string(need) + " bytes", static_cast<int64_t>(c.header.offset));
    const Chunk b = read_chunk(src_, c.payload.offset, static_cast<size_t>(need));
    if (b.data.size() < need) throw Failure(AG4_INVALID_STRUCTURE, "the COMM chunk cannot be read", static_cast<int64_t>(c.header.offset));
    Comm r;
    r.channels = read16(b.data.data());
    r.frames = read32(b.data.data() + 2);
    r.sample_size = read16(b.data.data() + 6);
    const std::optional<uint32_t> rate = ext80_sample_rate(std::span<const std::byte, 10>(b.data.data() + 8, 10));
    if (!rate) throw Failure(AG4_INVALID_STRUCTURE, "the sample rate of the COMM chunk is not a valid number", static_cast<int64_t>(c.payload.offset + 8));
    r.sample_rate = *rate;
    if (aifc_) r.compression = read32(b.data.data() + 18);
    return r;
}

// SSND: offset (ulong), blockSize (ulong), then the sound data; the sample frames start `offset` bytes into the sound data.
LayoutNode AiffReader::ssnd_chunk(const RiffChunk& c) {
    if (c.payload.length < 8) {
        warn(c.header.offset, path(c), "the SSND chunk is too short for its offset and block size and is not used");
        return chunk_leaf(c, form_end_, Understanding::Damaged, budget_);
    }
    const Chunk b = read_chunk(src_, c.payload.offset, 8);
    if (b.data.size() < 8) throw Failure(AG4_INVALID_STRUCTURE, "the SSND chunk cannot be read", static_cast<int64_t>(c.header.offset));
    const uint64_t offset = read32(b.data.data());
    const uint64_t data_begin = c.payload.offset + 8;
    const uint64_t available = c.payload.length - 8;
    const uint64_t skipped = std::min(offset, available);
    if (offset > available) warn(c.header.offset, path(c), "the offset of the SSND chunk lies behind the sound data: the chunk holds no sample frames");
    ssnd_ = Ssnd{{data_begin + skipped, available - skipped}};
    std::vector<LayoutNode> parts;
    parts.push_back(layout_node(budget_, "sound header", {c.payload.offset, 8}, Understanding::Understood));
    if (skipped > 0) parts.push_back(layout_node(budget_, "offset data", {data_begin, skipped}, Understanding::Understood));
    if (ssnd_->sound.length > 0) parts.push_back(layout_node(budget_, "audio", ssnd_->sound, Understanding::Understood));
    return chunk_with_parts(c, form_end_, Understanding::Understood, std::move(parts), budget_);
}

LayoutNode AiffReader::id3_chunk(const RiffChunk& c) {
    std::optional<TagRead> r = read_id3_chunk(src_, c, options_, budget_, m_.diagnostics);
    if (!r) return chunk_leaf(c, form_end_, Understanding::Opaque, budget_);
    add_tag(m_, std::move(*r), limits_, budget_);
    const TagInstance& tag = m_.tags.back();
    std::vector<LayoutNode> parts;
    parts.push_back(tag_node(TagExtent{TagKind::Id3v2, tag.range}, &tag, budget_));
    if (tag.range.end() < c.payload.end())
        parts.push_back(layout_node(budget_, "unused", {tag.range.end(), c.payload.end() - tag.range.end()}, Understanding::Opaque));
    return chunk_with_parts(c, form_end_, tag.damaged ? Understanding::Damaged : Understanding::Understood, std::move(parts), budget_);
}

// The run of adjacent text chunks is one AiffText instance.  Its range ends with the payload of the last chunk; the pad byte of that chunk
// stays in the layout leaf of the chunk, which is where every chunk keeps its pad byte.
void AiffReader::flush_text() {
    if (run_.empty()) return;
    TagInstance t = read_aiff_text(src_, run_, options_.text_fallback, limits_, budget_, m_.diagnostics);
    add_tag(m_, TagRead{std::move(t), {}}, limits_, budget_);
    if (m_.tags.back().damaged)
        for (size_t i = 0; i < run_.size(); ++i) form_children_[run_first_ + i].state = Understanding::Damaged;
    run_.clear();
}

FileModel AiffReader::run() {
    const uint64_t size = src_.size();
    const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
    const uint64_t start = leading.audio_start;
    start_ = start;

    // ---- the form header: "FORM", the size, "AIFF" or "AIFC"
    const Chunk header = read_chunk(src_, start, 12);
    if (header.data.size() < 12 || !chunk_is(header.data, 0, "FORM") || !(chunk_is(header.data, 8, "AIFF") || chunk_is(header.data, 8, "AIFC")))
        throw Failure(AG4_UNSUPPORTED_FORMAT, "no FORM/AIFF or FORM/AIFC");
    aifc_ = chunk_is(header.data, 8, "AIFC");

    std::vector<LayoutNode> file_children;
    for (const TagExtent& t : leading.leading) file_children.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    const size_t leading_read = m_.tags.size();

    // ---- the size of the form
    const uint64_t form_size = read32(header.data.data() + 4);
    uint64_t form_end = 0;
    bool past_file = false;
    if (!checked_add(start + 8, form_size, form_end) || form_end > size) {
        warn(start, form_name_, "the FORM chunk runs past the end of the file and is cut there");
        form_end = size;
        past_file = true;
    }
    if (form_end < start + 12) {
        warn(start, form_name_, "the size of the FORM chunk is smaller than its header");
        form_end = start + 12;
    }

    ChunkWalk walk = walk_chunks(src_, start + 12, form_end, ChunkOrder::Big, ChunkAlphabet::Aiff, limits_.max_items_per_tag, budget_);
    if (const std::optional<uint64_t> tag = past_file ? id3v1_of_cut_form(src_, start, walk) : std::nullopt) {
        form_end = *tag;
        walk = walk_chunks(src_, start + 12, form_end, ChunkOrder::Big, ChunkAlphabet::Aiff, limits_.max_items_per_tag, budget_);
    }
    form_end_ = form_end;

    form_children_.push_back(layout_node(budget_, "header", {start, 12}, Understanding::Understood));
    bool name = false, auth = false, copyright = false, comt = false, mark = false, inst = false, fver = false;
    for (const RiffChunk& c : walk.chunks) {
        const std::string p = path(c);
        if (c.clamped) warn(c.header.offset, p, "the chunk runs past its container and is cut there");
        const bool is_name = chunk_is(c.id, "NAME"), is_auth = chunk_is(c.id, "AUTH"), is_copy = chunk_is(c.id, "(c) "), is_comt = chunk_is(c.id, "COMT");
        const bool text = is_name || is_auth || is_copy || is_comt || chunk_is(c.id, "ANNO");
        if (!text) flush_text();
        if (text) {
            // at most one NAME, AUTH, (c) , COMT: the first counts; a second chunk ends the run and is an opaque leaf
            bool& seen = is_name ? name : (is_auth ? auth : (is_copy ? copyright : comt));
            if ((is_name || is_auth || is_copy || is_comt) && seen) {
                flush_text();
                warn(c.header.offset, p, "a second " + chunk_name(c.id) + " chunk: the first one counts");
                form_children_.push_back(chunk_leaf(c, form_end, Understanding::Opaque, budget_));
                continue;
            }
            if (is_name || is_auth || is_copy || is_comt) seen = true;
            if (run_.empty()) run_first_ = form_children_.size();
            budget_.memory.add(memory_bytes<RiffChunk>());   // the run keeps a copy of the chunk until it is read
            run_.push_back(c);
            form_children_.push_back(chunk_leaf(c, form_end, Understanding::Understood, budget_));
        } else if (chunk_is(c.id, "COMM")) {
            if (comm_) {
                warn(c.header.offset, p, "a second COMM chunk: the first one counts");
                form_children_.push_back(chunk_leaf(c, form_end, Understanding::Opaque, budget_));
                continue;
            }
            comm_ = read_comm(c);
            form_children_.push_back(chunk_leaf(c, form_end, Understanding::Understood, budget_));
        } else if (chunk_is(c.id, "SSND")) {
            if (ssnd_seen_) {
                warn(c.header.offset, p, "a second SSND chunk: the first one counts");
                form_children_.push_back(chunk_leaf(c, form_end, Understanding::Opaque, budget_));
                continue;
            }
            ssnd_seen_ = true;
            form_children_.push_back(ssnd_chunk(c));
        } else if (chunk_is(c.id, "FVER")) {
            fver = true;
            bool good = false;
            if (c.payload.length >= 4) {
                const Chunk b = read_chunk(src_, c.payload.offset, 4);
                good = b.data.size() == 4 && read32(b.data.data()) == kFverTimestamp;
            }
            if (!good) warn(c.header.offset, p, "the FVER timestamp is not 0xA2805140 (AIFF-C version 1)");
            form_children_.push_back(chunk_leaf(c, form_end, good ? Understanding::Understood : Understanding::Damaged, budget_));
        } else if (chunk_is(c.id, "MARK") || chunk_is(c.id, "INST")) {
            bool& seen = chunk_is(c.id, "MARK") ? mark : inst;
            if (seen) {
                warn(c.header.offset, p, "a second " + chunk_name(c.id) + " chunk: the first one counts");
                form_children_.push_back(chunk_leaf(c, form_end, Understanding::Opaque, budget_));
                continue;
            }
            seen = true;
            form_children_.push_back(chunk_leaf(c, form_end, Understanding::Understood, budget_));
        } else if (chunk_is(c.id, "MIDI") || chunk_is(c.id, "APPL") || chunk_is(c.id, "AESD")) {
            form_children_.push_back(chunk_leaf(c, form_end, Understanding::Understood, budget_));
        } else if (chunk_is(c.id, "ID3 ") || chunk_is(c.id, "id3 ")) {
            form_children_.push_back(id3_chunk(c));
        } else if (chunk_is(c.id, "    ")) {   // the filler of IFF 85 (A1)
            form_children_.push_back(chunk_leaf(c, form_end, Understanding::Understood, budget_));
        } else {
            form_children_.push_back(chunk_leaf(c, form_end, Understanding::Opaque, budget_));
        }
    }
    flush_text();
    if (walk.stopped_early) {
        warn(walk.end, form_name_, "the bytes from here to the end of the FORM chunk are no chunks");
        form_children_.push_back(layout_node(budget_, "unreadable chunks", {walk.end, form_end - walk.end}, Understanding::Damaged));
    }
    if (!comm_) throw Failure(AG4_INVALID_STRUCTURE, "the FORM has no COMM chunk");
    if (comm_->frames > 0 && !ssnd_) throw Failure(AG4_INVALID_STRUCTURE, "the FORM has sample frames but no usable SSND chunk");
    if (aifc_ && !fver) warn(start, form_name_, "the required FVER chunk of AIFF-C is missing");

    properties();

    file_children.push_back(layout_node(budget_, form_name_, {start, form_end - start}, Understanding::Understood, std::move(form_children_)));
    add_trailing_tags(m_, src_, form_end, form_name_, leading.leading.size() + (m_.tags.size() - leading_read), options_, budget_, file_children);
    m_.layout = layout_node(budget_, "file", {0, size}, Understanding::Understood, std::move(file_children));
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

// Decisions 1, 7 and 8 of the plan for M2.6a.
void AiffReader::properties() {
    const Comm& f = *comm_;
    m_.format.container = Container::Aiff;
    m_.format.version = aifc_ ? 2 : 1;
    m_.format.raw_codec_id = f.compression;
    m_.format.confidence = 100;
    const CompressionKind kind = aifc_ ? compression_kind(f.compression) : CompressionKind{Codec::Pcm, 0, 0};
    m_.format.codec = kind.codec;

    AudioProperties& a = m_.audio;
    a.sample_rate = f.sample_rate;
    if (f.channels > std::numeric_limits<uint8_t>::max())
        warn(start_, form_name_ + "/COMM", std::to_string(f.channels) + " channels: the model holds at most 255");
    a.channels = static_cast<uint8_t>(std::min<unsigned>(f.channels, std::numeric_limits<uint8_t>::max()));
    a.mode = f.channels == 1 ? ChannelMode::Mono : (f.channels == 2 ? ChannelMode::Stereo : (f.channels > 2 ? ChannelMode::Multichannel : ChannelMode::Unknown));
    const bool by_size = kind.bits == 0 && (kind.codec == Codec::Pcm);   // plain AIFF and the PCM types: the stored sample size
    const uint16_t bits_per_sample = by_size ? f.sample_size : kind.bits;
    a.bits_per_sample = bits_per_sample;
    a.samples = f.frames;   // "the actual number of sample frames should always be obtained from numSampleFrames"
    if (kind.codec == Codec::Adpcm) {
        // ima4 counts packets: numSampleFrames packets of 64 samples (FFmpeg's aiffdec.c: block_duration 64, block_align 34 x channels)
        uint64_t samples = 0;
        if (!checked_mul(static_cast<uint64_t>(f.frames), kIma4SamplesPerPacket, samples))
            throw Failure(AG4_INVALID_STRUCTURE, "numSampleFrames x 64 does not fit", static_cast<int64_t>(start_));
        a.samples = samples;
    }
    a.samples_exact = true;

    const uint64_t sound = ssnd_ ? ssnd_->sound.length : 0;
    uint32_t bitrate = 0;
    if (kind.codec == Codec::Pcm || kind.codec == Codec::PcmFloat || kind.codec == Codec::MuLaw || kind.codec == Codec::ALaw) {
        uint64_t bits = 0;
        if (!checked_mul(static_cast<uint64_t>(f.sample_rate) * f.channels, static_cast<uint64_t>(bits_per_sample), bits) ||
            !checked_narrow(bits, bitrate))
            bitrate = 0;   // does not fit 32 bits: unknown
        // numSampleFrames x channels x stored bytes per sample larger than the sound data: the frames count stays, as the specification says
        const uint64_t per_sample = kind.stored_bytes != 0 ? kind.stored_bytes : (static_cast<uint64_t>(f.sample_size) + 7) / 8;
        const uint64_t need = static_cast<uint64_t>(f.frames) * f.channels * per_sample;
        if (need > sound)
            m_.diagnostics.add(Severity::Info, start_, form_name_ + "/COMM",
                               "numSampleFrames says " + std::to_string(f.frames) + " frames (" + std::to_string(need) + " bytes), the sound data hold " +
                                   std::to_string(sound) + " bytes: the numSampleFrames count");
    } else if (a.samples > 0) {
        // the sound data bytes x 8 / duration, duration = samples / rate
        uint64_t bits = 0, scaled = 0;
        if (checked_mul(sound, static_cast<uint64_t>(8), bits) && checked_mul(bits, static_cast<uint64_t>(f.sample_rate), scaled))
            if (!checked_narrow(scaled / a.samples, bitrate)) bitrate = 0;
        if (kind.codec == Codec::Adpcm) {
            // 34 bytes per channel per packet: the packets must fit the sound data
            const uint64_t need = static_cast<uint64_t>(f.frames) * 34 * f.channels;
            if (need > sound)
                m_.diagnostics.add(Severity::Info, start_, form_name_ + "/COMM",
                                   "numSampleFrames says " + std::to_string(f.frames) + " packets (" + std::to_string(need) + " bytes), the sound data hold " +
                                       std::to_string(sound) + " bytes: the numSampleFrames count");
        }
    }
    a.bitrate_nominal = bitrate;
    a.bitrate_average = bitrate;

    m_.audio_ranges.exact = true;
    m_.audio_ranges.limit = form_end_;
    if (ssnd_ && ssnd_->sound.length > 0) m_.audio_ranges.ranges.push_back(ssnd_->sound);
}

}  // namespace

FileModel read_aiff(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return AiffReader(src, options).run();
}

}  // namespace ag4
