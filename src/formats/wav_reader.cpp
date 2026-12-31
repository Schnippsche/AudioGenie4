// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/wav_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/mpeg_reader.hpp"
#include "formats/riff_layout.hpp"
#include "formats/tag_extents.hpp"
#include "formats/wav_format.hpp"
#include "io/block_cache.hpp"
#include "tags/riff_bwf.hpp"
#include "tags/riff_info.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr uint32_t kMinusOne = 0xFFFFFFFFu;   // RF64/BW64: "take the 64-bit value of ds64"
constexpr uint64_t kDs64Fixed = 28;           // riffSize, dataSize, sampleCount (dummy in BW64), tableLength
constexpr uint64_t kDs64Entry = 12;           // ChunkSize64: chunk ID, size low, size high
constexpr uint64_t kFmtMax = 18 + 65535;      // WAVEFORMATEX with the largest cbSize: the bytes behind it are ignored (RIFF 1.0)

using Id = std::array<char, 4>;

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }

uint32_t read32(const std::byte* p, ChunkOrder order) noexcept {
    const uint32_t a = u8(p[0]), b = u8(p[1]), c = u8(p[2]), d = u8(p[3]);
    return order == ChunkOrder::Little ? (a | (b << 8) | (c << 16) | (d << 24)) : ((a << 24) | (b << 16) | (c << 8) | d);
}

uint16_t read16(const std::byte* p, ChunkOrder order) noexcept {
    const unsigned a = u8(p[0]), b = u8(p[1]);
    return static_cast<uint16_t>(order == ChunkOrder::Little ? (a | (b << 8)) : ((a << 8) | b));
}

// RF64 and BW64 are little endian (EBU Tech 3306, ITU-R BS.2088): the 64-bit values of ds64 are low DWORD, then high DWORD.
uint64_t le64(const std::byte* p) noexcept {
    return static_cast<uint64_t>(read32(p, ChunkOrder::Little)) | (static_cast<uint64_t>(read32(p + 4, ChunkOrder::Little)) << 32);
}

// The ds64 chunk of RF64/BW64 (EBU Tech 3306 A.2, ITU-R BS.2088 4.1).
struct Ds64 {
    uint64_t form_size = 0;
    uint64_t data_size = 0;
    uint64_t sample_count = 0;   // RF64; the dummy of BW64, never used
    std::vector<std::pair<Id, uint64_t>> table;
};

// The ds64 chunk at `at` (the first chunk of the form), or nothing (a warning) if the chunk there is no ds64 chunk or too short for its fixed
// fields.  Table entries that the chunk does not hold are left out (a warning).  The entries are charged to budget.memory.
std::optional<Ds64> read_ds64(const ByteSource& src, uint64_t at, const std::string& form, const Limits& limits, Budget& budget, Diagnostics& diagnostics) {
    const Chunk h = read_chunk(src, at, 8);
    if (h.data.size() < 8 || !chunk_is(h.data, 0, "ds64")) {
        diagnostics.add(Severity::Warning, at, form, "the first chunk is not ds64: sizes of 0xFFFFFFFF are not replaced");
        return std::nullopt;
    }
    const uint64_t declared = read32(h.data.data() + 4, ChunkOrder::Little);
    const uint64_t room = src.size() - std::min(src.size(), at + 8);
    const uint64_t length = std::min(declared, room);
    if (length < kDs64Fixed) {
        diagnostics.add(Severity::Warning, at, form + "/ds64", "the ds64 chunk is too short for its fields and is not used");
        return std::nullopt;
    }
    const Chunk fixed = read_chunk(src, at + 8, static_cast<size_t>(kDs64Fixed));
    Ds64 d;
    d.form_size = le64(fixed.data.data());
    d.data_size = le64(fixed.data.data() + 8);
    d.sample_count = le64(fixed.data.data() + 16);
    const uint64_t declared_entries = read32(fixed.data.data() + 24, ChunkOrder::Little);
    const uint64_t entries = std::min(declared_entries, (length - kDs64Fixed) / kDs64Entry);
    if (entries < declared_entries)
        diagnostics.add(Severity::Warning, at, form + "/ds64",
                        "the table declares " + std::to_string(declared_entries) + " entries, the chunk holds " + std::to_string(entries));
    require_within(entries, limits.max_items_per_tag, "the table of the ds64 chunk");
    budget.memory.add(memory_bytes<std::pair<Id, uint64_t>>(entries));
    const HeldChunk table = read_held(src, at + 8 + kDs64Fixed, entries * kDs64Entry, "the table of the ds64 chunk", limits.max_tag_size, budget);
    for (uint64_t i = 0; i < entries; ++i) {
        const std::byte* e = table.chunk.data.data() + i * kDs64Entry;
        Id id{};
        for (size_t k = 0; k < 4; ++k) id[k] = static_cast<char>(u8(e[k]));
        d.table.emplace_back(id, le64(e + 4));
    }
    return d;
}

// The parts of a `data` chunk: its payload is audio.
std::vector<LayoutNode> data_parts(const RiffChunk& c, Budget& budget) {
    std::vector<LayoutNode> parts;
    if (c.payload.length > 0) parts.push_back(layout_node(budget, "audio", c.payload, Understanding::Understood));
    return parts;
}

class WavReader {
public:
    WavReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run();

private:
    using SizeOf = std::function<uint64_t(const Id&, uint32_t)>;

    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    std::string path(const RiffChunk& c) const { return form_name_ + "/" + chunk_name(c.id); }
    void report_clamped(const RiffChunk& c, const std::string& p) {
        if (c.clamped) warn(c.header.offset, p, "the chunk runs past its container and is cut there");
    }
    LayoutNode wave_list(const RiffChunk& list, const SizeOf& size_of);
    LayoutNode generic_list(const RiffChunk& list, Understanding state, const SizeOf& size_of);
    LayoutNode data_chunk(const RiffChunk& c);
    LayoutNode id3_chunk(const RiffChunk& c, uint64_t container_end);
    LayoutNode payload_tag(const RiffChunk& c, uint64_t container_end);
    void add_data(const ByteRange& payload);
    void properties(bool sixty_four);
    bool mpeg_properties(const std::optional<uint64_t>& fact);

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;                  // the budgets of the analysis; budget_.memory counts what the reader keeps (MaxMemoryPerHandle)
    FileModel m_;
    std::string form_name_;
    ChunkOrder order_ = ChunkOrder::Little;
    Container container_ = Container::Wav;
    std::optional<Ds64> ds64_;
    std::optional<WavFormat> fmt_;
    std::optional<uint32_t> fact_;   // the stored fact sample count
    uint64_t fact_position_ = 0;
    bool wave_data_ = false;         // a data chunk or a LIST/wavl was seen
    bool wavl_ = false;
    std::vector<ByteRange> data_;    // the payloads of the data chunks, in file order
    uint64_t silence_ = 0;           // the samples of the slnt chunks
    uint64_t start_ = 0;             // the form chunk, behind the leading tags
    uint64_t form_end_ = 0;
};

// The data and slnt chunks of a LIST/wavl (RIFF 1991: "<data-list> -> LIST('wavl' { <data-ck> | <silence-ck> }...)").
LayoutNode WavReader::wave_list(const RiffChunk& list, const SizeOf& size_of) {
    const uint64_t begin = list.payload.offset + 4;
    const uint64_t end = list.payload.end();
    const ChunkWalk walk = walk_chunks(src_, begin, end, order_, ChunkAlphabet::Iff, limits_.max_items_per_tag, budget_, size_of);
    std::vector<LayoutNode> parts;
    parts.push_back(layout_node(budget_, "list type", {list.payload.offset, 4}, Understanding::Understood));
    for (const RiffChunk& c : walk.chunks) {
        const std::string p = path(list) + "/wavl/" + chunk_name(c.id);
        report_clamped(c, p);
        if (chunk_is(c.id, "data")) {
            add_data(c.payload);
            parts.push_back(chunk_with_parts(c, end, Understanding::Understood, data_parts(c, budget_), budget_));
        } else if (chunk_is(c.id, "slnt")) {
            if (c.payload.length >= 4) {
                const Chunk b = read_chunk(src_, c.payload.offset, 4);
                if (b.data.size() < 4 || !checked_add(silence_, static_cast<uint64_t>(read32(b.data.data(), order_)), silence_))
                    throw Failure(AG4_INVALID_STRUCTURE, "the slnt chunk cannot be read");
                parts.push_back(chunk_leaf(c, end, Understanding::Understood, budget_));
            } else {
                warn(c.header.offset, p, "the slnt chunk is too short for its sample count and is not used");
                parts.push_back(chunk_leaf(c, end, Understanding::Damaged, budget_));
            }
        } else {
            parts.push_back(chunk_leaf(c, end, Understanding::Opaque, budget_));
        }
    }
    if (walk.stopped_early) {
        warn(walk.end, path(list) + "/wavl", "the bytes from here to the end of the list are no chunks");
        parts.push_back(layout_node(budget_, "unreadable chunks", {walk.end, end - walk.end}, Understanding::Damaged));
    }
    return chunk_with_parts(list, form_end_, Understanding::Understood, std::move(parts), budget_);
}

// A LIST other than wavl: the list type and its subchunks as leaves.
LayoutNode WavReader::generic_list(const RiffChunk& list, Understanding state, const SizeOf& size_of) {
    const uint64_t begin = list.payload.offset + 4;
    const uint64_t end = list.payload.end();
    const ChunkWalk walk = walk_chunks(src_, begin, end, order_, ChunkAlphabet::Iff, limits_.max_items_per_tag, budget_, size_of);
    std::vector<LayoutNode> parts;
    parts.push_back(layout_node(budget_, "list type", {list.payload.offset, 4}, Understanding::Understood));
    for (const RiffChunk& c : walk.chunks) parts.push_back(chunk_leaf(c, end, state == Understanding::Damaged ? Understanding::Understood : state, budget_));
    if (walk.stopped_early) parts.push_back(layout_node(budget_, "unreadable chunks", {walk.end, end - walk.end}, Understanding::Damaged));
    return chunk_with_parts(list, form_end_, state, std::move(parts), budget_);
}

// The payload of a data chunk with samples, charged to budget.memory.
void WavReader::add_data(const ByteRange& payload) {
    if (payload.length == 0) return;
    budget_.memory.add(memory_bytes<ByteRange>());
    data_.push_back(payload);
}

LayoutNode WavReader::data_chunk(const RiffChunk& c) {
    add_data(c.payload);
    return chunk_with_parts(c, form_end_, Understanding::Understood, data_parts(c, budget_), budget_);
}

LayoutNode WavReader::id3_chunk(const RiffChunk& c, uint64_t container_end) {
    std::optional<TagRead> r = read_id3_chunk(src_, c, options_, budget_, m_.diagnostics);
    if (!r) return chunk_leaf(c, container_end, Understanding::Opaque, budget_);
    add_tag(m_, std::move(*r), limits_, budget_);
    const TagInstance& tag = m_.tags.back();
    std::vector<LayoutNode> parts;
    parts.push_back(tag_node(TagExtent{TagKind::Id3v2, tag.range}, &tag, budget_));
    if (tag.range.end() < c.payload.end())
        parts.push_back(layout_node(budget_, "unused", {tag.range.end(), c.payload.end() - tag.range.end()}, Understanding::Opaque));
    return chunk_with_parts(c, container_end, tag.damaged ? Understanding::Damaged : Understanding::Understood, std::move(parts), budget_);
}

// bext, cart, DISP: the payload read by its codec, one tag.
LayoutNode WavReader::payload_tag(const RiffChunk& c, uint64_t container_end) {
    TagInstance t;
    {
        const HeldChunk held = read_held(src_, c.payload.offset, c.payload.length, "the " + chunk_name(c.id) + " chunk", limits_.max_tag_size, budget_);   // held while it is parsed
        const Chunk& b = held.chunk;
        t = chunk_is(c.id, "bext") ? read_bext(b.data, b.offset, budget_)
                                   : (chunk_is(c.id, "cart") ? read_cart(b.data, b.offset, budget_) : read_disp(b.data, b.offset, budget_));
    }
    if (c.clamped) t.damaged = true;
    add_tag(m_, TagRead{std::move(t), {}}, limits_, budget_);
    const TagInstance& tag = m_.tags.back();
    return chunk_leaf(c, container_end, tag.damaged ? Understanding::Damaged : Understanding::Understood, budget_);
}

FileModel WavReader::run() {
    const uint64_t size = src_.size();
    const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
    const uint64_t start = leading.audio_start;
    start_ = start;

    // ---- the form header: "RIFF"/"RIFX"/"RF64"/"BW64", the size, "WAVE"
    const Chunk header = read_chunk(src_, start, 12);
    if (header.data.size() < 12 || !chunk_is(header.data, 8, "WAVE")) throw Failure(AG4_UNSUPPORTED_FORMAT, "no RIFF/WAVE form");
    if (chunk_is(header.data, 0, "RIFF")) {
        container_ = Container::Wav;
    } else if (chunk_is(header.data, 0, "RIFX")) {
        container_ = Container::Rifx;
        order_ = ChunkOrder::Big;
    } else if (chunk_is(header.data, 0, "RF64")) {
        container_ = Container::Rf64;
    } else if (chunk_is(header.data, 0, "BW64")) {
        container_ = Container::Bw64;
    } else {
        throw Failure(AG4_UNSUPPORTED_FORMAT, "no RIFF/WAVE form");
    }
    form_name_.assign(reinterpret_cast<const char*>(header.data.data()), 4);
    const bool sixty_four = container_ == Container::Rf64 || container_ == Container::Bw64;

    std::vector<LayoutNode> file_children;
    for (const TagExtent& t : leading.leading) file_children.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    const size_t leading_read = m_.tags.size();

    // ---- the size of the form: RF64/BW64 take ds64's when the field says -1
    const uint32_t size32 = read32(header.data.data() + 4, order_);
    if (sixty_four) ds64_ = read_ds64(src_, start + 12, form_name_, limits_, budget_, m_.diagnostics);
    uint64_t form_size = size32;
    if (sixty_four && size32 == kMinusOne && ds64_) form_size = ds64_->form_size;
    uint64_t form_end = 0;
    bool past_file = false;
    if (!checked_add(start + 8, form_size, form_end) || form_end > size) {
        warn(start, form_name_, "the " + form_name_ + " chunk runs past the end of the file and is cut there");
        form_end = size;
        past_file = true;
    }
    if (form_end < start + 12) {
        warn(start, form_name_, "the size of the " + form_name_ + " chunk is smaller than its header");
        form_end = start + 12;
    }

    SizeOf size_of;
    if (sixty_four && ds64_) {
        size_of = [this](const Id& id, uint32_t declared) -> uint64_t {
            if (declared != kMinusOne) return declared;
            if (chunk_is(id, "data")) return ds64_->data_size;
            for (const auto& [chunk, value] : ds64_->table)
                if (chunk == id) return value;
            return declared;
        };
    }
    ChunkWalk walk = walk_chunks(src_, start + 12, form_end, order_, ChunkAlphabet::Iff, limits_.max_items_per_tag, budget_, size_of);
    if (const std::optional<uint64_t> tag = past_file ? id3v1_of_cut_form(src_, start, walk) : std::nullopt) {
        form_end = *tag;
        walk = walk_chunks(src_, start + 12, form_end, order_, ChunkAlphabet::Iff, limits_.max_items_per_tag, budget_, size_of);
    }
    form_end_ = form_end;

    // CSET applies to INFO wherever it lies in the form: the first one is read before the walk below.
    std::optional<uint16_t> code_page;
    uint64_t cset_position = 0;
    for (const RiffChunk& c : walk.chunks) {
        if (!chunk_is(c.id, "CSET")) continue;
        if (c.payload.length >= 2) {
            const Chunk b = read_chunk(src_, c.payload.offset, 2);
            if (b.data.size() == 2) code_page = read16(b.data.data(), order_);
        }
        cset_position = c.header.offset;
        break;
    }
    std::optional<Encoding> encoding;

    std::vector<LayoutNode> form_children;
    form_children.push_back(layout_node(budget_, "header", {start, 12}, Understanding::Understood));
    for (size_t i = 0; i < walk.chunks.size(); ++i) {
        const RiffChunk& c = walk.chunks[i];
        const std::string p = path(c);
        report_clamped(c, p);
        if (chunk_is(c.id, "ds64") && sixty_four && i == 0 && ds64_) {
            form_children.push_back(chunk_leaf(c, form_end, Understanding::Understood, budget_));
        } else if (chunk_is(c.id, "fmt ")) {
            if (fmt_) {
                warn(c.header.offset, p, "a second fmt chunk: the first one counts");
                form_children.push_back(chunk_leaf(c, form_end, Understanding::Opaque, budget_));
                continue;
            }
            const Chunk b = read_chunk(src_, c.payload.offset, static_cast<size_t>(std::min(c.payload.length, kFmtMax)));
            fmt_ = parse_wav_format(b.data, order_);
            if (!fmt_) throw Failure(AG4_INVALID_STRUCTURE, "the fmt chunk is not valid", static_cast<int64_t>(c.header.offset));
            form_children.push_back(chunk_leaf(c, form_end, Understanding::Understood, budget_));
        } else if (chunk_is(c.id, "fact")) {
            if (fact_ || c.payload.length < 4) {
                warn(c.header.offset, p, fact_ ? "a second fact chunk: the first one counts" : "the fact chunk is too short for its sample count");
                form_children.push_back(chunk_leaf(c, form_end, Understanding::Opaque, budget_));
                continue;
            }
            const Chunk b = read_chunk(src_, c.payload.offset, 4);
            if (b.data.size() < 4) throw Failure(AG4_INVALID_STRUCTURE, "the fact chunk cannot be read");
            fact_ = read32(b.data.data(), order_);
            fact_position_ = c.header.offset;
            form_children.push_back(chunk_leaf(c, form_end, Understanding::Understood, budget_));
        } else if (chunk_is(c.id, "data") || (chunk_is(c.id, "LIST") && c.payload.length >= 4 && chunk_is(read_chunk(src_, c.payload.offset, 4).data, 0, "wavl"))) {
            if (!fmt_) throw Failure(AG4_INVALID_STRUCTURE, "the wave data lie in front of the fmt chunk", static_cast<int64_t>(c.header.offset));
            if (wave_data_) {
                warn(c.header.offset, p, "a second data chunk or wavl list: the first one counts");
                form_children.push_back(chunk_leaf(c, form_end, Understanding::Opaque, budget_));
                continue;
            }
            wave_data_ = true;
            wavl_ = chunk_is(c.id, "LIST");
            form_children.push_back(wavl_ ? wave_list(c, size_of) : data_chunk(c));
        } else if (chunk_is(c.id, "LIST")) {
            if (c.payload.length < 4) {
                warn(c.header.offset, p, "the LIST chunk is too short for its list type");
                form_children.push_back(chunk_leaf(c, form_end, Understanding::Damaged, budget_));
                continue;
            }
            if (!chunk_is(read_chunk(src_, c.payload.offset, 4).data, 0, "INFO")) {
                form_children.push_back(generic_list(c, Understanding::Opaque, size_of));
                continue;
            }
            if (!encoding) encoding = info_encoding(code_page, cset_position, m_.diagnostics);
            add_tag(m_, TagRead{read_riff_info(src_, c, order_, *encoding, limits_, budget_, m_.diagnostics), {}}, limits_, budget_);
            const TagInstance& tag = m_.tags.back();
            form_children.push_back(generic_list(c, tag.damaged ? Understanding::Damaged : Understanding::Understood, size_of));
        } else if (chunk_is(c.id, "bext") || chunk_is(c.id, "cart") || chunk_is(c.id, "DISP")) {
            form_children.push_back(payload_tag(c, form_end));
        } else if (chunk_is(c.id, "id3 ") || chunk_is(c.id, "ID3 ")) {
            form_children.push_back(id3_chunk(c, form_end));
        } else {
            // "_PMX": the XMP packet in WAV (Adobe XMP Specification Part 3, "Storage in Files").  An understood layout leaf; no tag
            // until there is an XMP codec.
            const bool known = chunk_is(c.id, "CSET") || chunk_is(c.id, "JUNK") || chunk_is(c.id, "PAD ") || chunk_is(c.id, "_PMX");
            form_children.push_back(chunk_leaf(c, form_end, known ? Understanding::Understood : Understanding::Opaque, budget_));
        }
    }
    if (walk.stopped_early) {
        warn(walk.end, form_name_, "the bytes from here to the end of the " + form_name_ + " chunk are no chunks");
        form_children.push_back(layout_node(budget_, "unreadable chunks", {walk.end, form_end - walk.end}, Understanding::Damaged));
    }
    if (!fmt_) throw Failure(AG4_INVALID_STRUCTURE, "the WAVE form has no fmt chunk");
    if (!wave_data_) throw Failure(AG4_INVALID_STRUCTURE, "the WAVE form has no data chunk and no wavl list");

    properties(sixty_four);

    file_children.push_back(layout_node(budget_, form_name_, {start, form_end - start}, Understanding::Understood, std::move(form_children)));
    add_trailing_tags(m_, src_, form_end, form_name_, leading.leading.size() + (m_.tags.size() - leading_read), options_, budget_, file_children);
    m_.layout = layout_node(budget_, "file", {0, size}, Understanding::Understood, std::move(file_children));
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

// Decisions 6 to 8 of the plan for M2.6a.
void WavReader::properties(bool sixty_four) {
    const WavFormat& f = *fmt_;
    m_.format.container = container_;
    m_.format.codec = codec_of(f.effective_tag, f.mpeg_head_layer);
    m_.format.raw_codec_id = f.format_tag;
    m_.format.confidence = 100;

    AudioProperties& a = m_.audio;
    a.sample_rate = f.sample_rate;
    if (f.channels > std::numeric_limits<uint8_t>::max())
        warn(start_, form_name_ + "/fmt ", std::to_string(f.channels) + " channels: the model holds at most 255");
    a.channels = static_cast<uint8_t>(std::min<unsigned>(f.channels, std::numeric_limits<uint8_t>::max()));
    a.mode = f.channels == 1 ? ChannelMode::Mono : (f.channels == 2 ? ChannelMode::Stereo : ChannelMode::Multichannel);
    a.speaker_mask = f.channel_mask;
    const bool uncompressed = is_uncompressed(m_.format.codec);
    a.bits_per_sample = uncompressed ? f.valid_bits : 0;
    uint32_t bitrate = 0;
    if (!checked_narrow(static_cast<uint64_t>(f.avg_bytes_per_second) * 8, bitrate)) bitrate = 0;   // does not fit: unknown
    a.bitrate_nominal = bitrate;
    a.bitrate_average = bitrate;

    // the fact sample count; RF64: -1 = ds64's sample count; BW64: there it is a dummy
    std::optional<uint64_t> fact;
    if (fact_) {
        if (sixty_four && *fact_ == kMinusOne) {
            if (container_ == Container::Rf64 && ds64_)
                fact = ds64_->sample_count;
            else
                warn(fact_position_, form_name_ + "/fact",
                     container_ == Container::Bw64 ? "the fact sample count is -1 and BW64 has no sample count in ds64: the length is unknown"
                                                   : "the fact sample count is -1 and there is no ds64 chunk: the length is unknown");
        } else {
            fact = *fact_;
        }
    }
    uint64_t data_bytes = 0;
    for (const ByteRange& r : data_) {
        if (!checked_add(data_bytes, r.length, data_bytes)) throw Failure(AG4_INVALID_STRUCTURE, "the data chunks are too large");
    }
    const bool fact_missing = !fact_;
    const bool mpeg = f.effective_tag == 0x0050 || f.effective_tag == 0x0055;   // MPEG1WAVEFORMAT, MPEGLAYER3WAVEFORMAT
    if (uncompressed) {
        if (f.block_align == 0) {
            warn(start_, form_name_ + "/fmt ", "the block alignment is 0: the length is unknown");
        } else {
            uint64_t samples = data_bytes / f.block_align;
            if (!checked_add(samples, silence_, samples)) throw Failure(AG4_INVALID_STRUCTURE, "the sample count does not fit 64 bits");
            a.samples = samples;
            a.samples_exact = true;
            if (fact && *fact != samples)
                m_.diagnostics.add(Severity::Info, fact_position_, form_name_ + "/fact",
                                   "the fact chunk says " + std::to_string(*fact) + " samples, the data hold " + std::to_string(samples) +
                                       ": the data count");
        }
        if (wavl_ && fact_missing) warn(start_, form_name_, "the required fact chunk is missing (the wave data are a wavl list)");
    } else if (mpeg && !wavl_ && data_.size() == 1 && mpeg_properties(fact)) {
        // deviation 4: the frames of the data chunk give the properties.  A wavl list with MPEG data keeps fact (the specification): its
        // frames would have to be followed across data and slnt chunks, and no file shows such a list.
    } else if (fact) {
        a.samples = *fact;
        a.samples_exact = true;
    } else if (fact_missing) {
        warn(start_, form_name_, "the required fact chunk is missing: the length is unknown");
    }

    // the audio ranges: the payloads of the data chunks, adjacent ones joined (MPEG data too: the frames do not change them)
    m_.audio_ranges.exact = true;
    m_.audio_ranges.limit = form_end_;
    for (const ByteRange& r : data_) {
        if (!m_.audio_ranges.ranges.empty() && m_.audio_ranges.ranges.back().end() == r.offset) {
            m_.audio_ranges.ranges.back().length += r.length;
        } else {
            budget_.memory.add(memory_bytes<ByteRange>());
            m_.audio_ranges.ranges.push_back(r);
        }
    }
}

// Deviation 4 (owner, 2026-10-10): the properties of MPEG data come from the frames of the data chunk, with the rules of an MP3 file; fmt and
// fact are cross-checks (real files have a fact of about four times the samples: the bytes of the decoded 16-bit stereo PCM).  False (a
// warning) if the payload holds no run of frames: then the specification's values stay.
bool WavReader::mpeg_properties(const std::optional<uint64_t>& fact) {
    const WavFormat& f = *fmt_;
    const ByteRange data = data_.front();
    MpegStream s;
    try {
        s = read_mpeg_stream(src_, data.offset, data.end(), options_, m_.diagnostics);
    } catch (const Failure& e) {
        if (e.status() != AG4_UNSUPPORTED_FORMAT) throw;
        warn(data.offset, form_name_ + "/data", "the data chunk holds no MPEG frames: the values of fmt and fact are used");
        return false;
    }
    m_.format.codec = s.codec;
    m_.format.version = s.version;
    m_.format.layer = s.layer;
    AudioProperties& a = m_.audio;
    a.sample_rate = s.sample_rate;
    a.channels = s.channels;
    a.mode = s.mode;
    a.samples = s.samples;
    a.samples_exact = s.samples_exact;
    a.bitrate_nominal = s.bitrate_nominal;
    a.bitrate_average = s.bitrate_average;
    a.vbr = s.vbr;
    a.encoder_delay = s.encoder_delay;
    a.encoder_padding = s.encoder_padding;
    const std::string fmt_path = form_name_ + "/fmt ";
    if (f.sample_rate != s.sample_rate)
        warn(start_, fmt_path,
             "the fmt chunk says " + std::to_string(f.sample_rate) + " Hz, the MPEG frames " + std::to_string(s.sample_rate) + " Hz: the frames count");
    if (f.channels != s.channels)
        warn(start_, fmt_path,
             "the fmt chunk says " + std::to_string(f.channels) + " channels, the MPEG frames " + std::to_string(s.channels) + ": the frames count");
    if (fact) {
        const uint64_t difference = *fact > s.samples ? *fact - s.samples : s.samples - *fact;
        if (difference > s.samples_per_frame)
            m_.diagnostics.add(Severity::Info, fact_position_, form_name_ + "/fact",
                               "the fact chunk says " + std::to_string(*fact) + " samples, the MPEG frames " + std::to_string(s.samples) +
                                   ": the frames count");
    }
    return true;
}

}  // namespace

std::optional<TagRead> read_id3_chunk(const ByteSource& src, const RiffChunk& chunk, const ReaderOptions& options, Budget& budget,
                                       Diagnostics& diagnostics) {
    const std::string path = chunk_name(chunk.id);
    const Chunk head = read_chunk(src, chunk.payload.offset, static_cast<size_t>(std::min<uint64_t>(chunk.payload.length, 32)));
    TagKind kind = TagKind::Id3v2;
    const std::optional<uint64_t> length = leading_tag_length(head.data, &kind);
    if (!length || kind != TagKind::Id3v2) {
        diagnostics.add(Severity::Warning, chunk.payload.offset, path, "the chunk holds no ID3v2 tag");
        return std::nullopt;
    }
    if (*length > chunk.payload.length) {
        diagnostics.add(Severity::Warning, chunk.payload.offset, path,
                        "the ID3v2 tag of " + std::to_string(*length) + " bytes is larger than the chunk (" + std::to_string(chunk.payload.length) +
                            " bytes)");
        return std::nullopt;
    }
    std::optional<TagRead> r = read_tag(src, TagExtent{TagKind::Id3v2, {chunk.payload.offset, *length}}, TagPosition::Inside, options, budget, diagnostics);
    if (!r) return std::nullopt;
    r->tag.type = TagType::Id3v2InContainer;
    r->tag.position = TagPosition::Inside;
    return r;
}

FileModel read_wav(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return WavReader(src, options).run();
}

}  // namespace ag4
