// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/ogg_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/container_tags.hpp"
#include "formats/ogg_headers.hpp"
#include "formats/ogg_page.hpp"
#include "formats/tag_extents.hpp"
#include "io/block_cache.hpp"
#include "tags/flac_picture.hpp"
#include "tags/vorbis_comment.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

// The Vorbis channel order (Vorbis I 4.3.9, RFC 7845 5.1.1.2 for family 1, RFC 9639 9.1.3 for FLAC: the same order) as WAVEFORMATEXTENSIBLE masks.
constexpr std::array<uint32_t, 9> kVorbisOrderMasks{0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F};

constexpr size_t kMaxPageNodes = 1024;     // the pages of the head as nodes of their own; the rest as "pages"
constexpr size_t kIdentificationRead = 512;   // the identification headers have at most 21 + 255 bytes (OpusHead with a table)
constexpr uint64_t kWalkBlock = 64 * 1024; // the cache of the walk over every page

constexpr std::string_view kChannelMaskField = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK";

std::string hex32(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", static_cast<unsigned>(v));
    return b;
}

std::string stream_path(uint32_t serial) { return "stream " + hex32(serial); }

// D2: `samples` at `rate` last at most kOggMaxDurationSeconds (the one place of the rule; rate 0 is no duration either).
bool plausible_duration(uint64_t samples, uint32_t rate) {
    uint64_t bound = 0;
    return rate != 0 && checked_mul(kOggMaxDurationSeconds, uint64_t{rate}, bound) && samples <= bound;
}

Codec codec_of(OggCodec c) {
    switch (c) {
        case OggCodec::Vorbis: return Codec::Vorbis;
        case OggCodec::Opus: return Codec::Opus;
        case OggCodec::Flac: return Codec::Flac;
        case OggCodec::Speex: return Codec::Speex;
        case OggCodec::Unknown: break;
    }
    return Codec::Unknown;
}

// The codec of a logical stream that is not read, from the magic of its first packet, where it is one of the known ones; empty otherwise.
std::string foreign_codec(std::span<const std::byte> p) {
    struct Magic {
        std::string_view bytes;
        const char* name;
    };
    static constexpr Magic kMagics[] = {
        {std::string_view("fishead\0", 8), "Skeleton"}, {std::string_view("fisbone\0", 8), "Skeleton"},
        {std::string_view("\x80theora", 7), "Theora"},  {std::string_view("\x80kate\0\0\0", 8), "Kate"},
        {std::string_view("\x80" "daala", 6), "Daala"}, {std::string_view("BBCD\0", 5), "Dirac"},
        {std::string_view("OVP80", 5), "VP8"},          {std::string_view("CELT    ", 8), "CELT"},
        {std::string_view("PCM     ", 8), "PCM"},       {std::string_view("CMML\0\0\0\0", 8), "CMML"},
        {std::string_view("\x01video", 6), "OGM video"}, {std::string_view("\x01" "audio", 6), "OGM audio"},
        {std::string_view("\x01text", 5), "OGM text"},  {std::string_view("OggMIDI\0", 8), "MIDI"},
    };
    for (const Magic& m : kMagics)
        if (p.size() >= m.bytes.size() && std::memcmp(p.data(), m.bytes.data(), m.bytes.size()) == 0) return m.name;
    return {};
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool equal_nocase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

// The first packet of a bos page as far as the page holds it.
struct FirstPacket {
    uint64_t length = 0;
    bool ends = false;   // a lacing value below 255 ends it on the page
};

FirstPacket first_packet_of(const OggPage& p) {
    FirstPacket f;
    for (uint32_t i = 0; i < p.segment_count; ++i) {
        f.length += p.lacing[i];
        if (p.lacing[i] < 255) {
            f.ends = true;
            break;
        }
    }
    return f;
}

// What the identification header of a logical stream says.
struct StreamCodec {
    OggCodec codec = OggCodec::Unknown;   // the magic of the first packet
    std::string foreign;                  // the codec of a stream that is not read, if its magic is known
    bool audio = false;                   // one of the four codecs, its header read, its version read
    std::string refusal;                  // why a stream with the magic of one of the four codecs is not read
    std::vector<std::string> problems;    // what the header parser reports
    std::optional<VorbisIdentification> vorbis;
    std::optional<OpusHead> opus;
    std::optional<OggFlacIdentification> flac;
    std::optional<SpeexHeader> speex;
    uint32_t rate = 0;                    // the rate the granule counts in
    uint64_t pre_skip = 0;                // Opus
};

// The identification header of the stream that `bos` starts (its first packet must end on the page: Vorbis I 4.3.3, RFC 7845 3, the FLAC mapping).
StreamCodec identify_stream(const ByteSource& src, const OggPage& bos) {
    StreamCodec s;
    if (bos.continued) {
        s.refusal = "the bos page has the continued flag";
        return s;
    }
    const FirstPacket fp = first_packet_of(bos);
    const Chunk c = read_chunk(src, bos.body_offset(), static_cast<size_t>(std::min<uint64_t>(fp.length, kIdentificationRead)));
    const std::span<const std::byte> p(c.data);
    s.codec = identify_ogg_codec(p);
    if (s.codec == OggCodec::Unknown) {
        s.foreign = foreign_codec(p);
        return s;
    }
    if (!fp.ends) {
        s.refusal = "the identification header does not end on the bos page";
        return s;
    }
    switch (s.codec) {
        case OggCodec::Vorbis:
            s.vorbis = parse_vorbis_identification(p, &s.problems);
            if (!s.vorbis) s.refusal = "the Vorbis identification header has " + std::to_string(fp.length) + " bytes, 30 are needed";
            else s.rate = s.vorbis->sample_rate;
            break;
        case OggCodec::Opus:
            s.opus = parse_opus_head(p, &s.problems);
            if (!s.opus) {
                s.refusal = "OpusHead has " + std::to_string(fp.length) + " bytes, 19 are needed";
            } else if (!s.opus->version_supported) {
                // Decision 6: the major nibble 0 (versions 0 to 15) is read, a higher one is a format AG4 does not know
                s.refusal = "OpusHead version " + std::to_string(s.opus->version) + " (major version " + std::to_string(s.opus->version >> 4) +
                            "): only the major version 0 is read";
            } else {
                s.rate = 48000;
                s.pre_skip = s.opus->pre_skip;
            }
            break;
        case OggCodec::Flac:
            s.flac = parse_ogg_flac_identification(p, &s.problems);
            if (!s.flac) s.refusal = "the FLAC first packet is not 51 bytes with \"fLaC\" and a STREAMINFO block of 34 bytes";
            else s.rate = s.flac->streaminfo.sample_rate;
            break;
        case OggCodec::Speex:
            s.speex = parse_speex_header(p, &s.problems);
            if (!s.speex) s.refusal = "the Speex header has " + std::to_string(fp.length) + " bytes, 80 are needed";
            else s.rate = s.speex->rate;
            break;
        case OggCodec::Unknown: break;
    }
    s.audio = s.refusal.empty();
    return s;
}

// The first `n` bytes of a packet (fewer if it is shorter), read from its pieces.
std::vector<std::byte> packet_prefix(const ByteSource& src, const OggPacket& p, size_t n) {
    std::vector<std::byte> out;
    for (const OggPiece& piece : p.pieces) {
        if (out.size() >= n) break;
        const Chunk c = read_chunk(src, piece.offset, std::min<size_t>(piece.length, n - out.size()));
        out.insert(out.end(), c.data.begin(), c.data.end());
        if (c.data.size() < std::min<size_t>(piece.length, n)) break;   // cut by the end of the source
    }
    return out;
}

// What a header packet is for the comment of its stream.
enum class HeaderRole : uint8_t { Other, Comment, Picture, EndOfHeaders };

// Offsets in a packet mapped to offsets in the file through the pieces of the packet.
class PieceMap {
public:
    PieceMap(const OggPacket& p, Budget& budget) : p_(p), hold_(budget.memory, memory_bytes<uint64_t>(p.pieces.size())) {
        uint64_t at = 0;
        starts_.reserve(p.pieces.size());
        for (const OggPiece& piece : p.pieces) {
            starts_.push_back(at);
            at += piece.length;
        }
    }

    // The piece that holds the packet offset `o` (o < the packet size).
    size_t piece(uint64_t o) const {
        const auto it = std::upper_bound(starts_.begin(), starts_.end(), o);
        return static_cast<size_t>(it - starts_.begin()) - 1;
    }

    // The file offset of the packet offset `o`; the end of the last piece for the end of the packet.
    uint64_t at(uint64_t o) const {
        if (p_.pieces.empty()) return p_.end_page_offset;
        if (o >= p_.size) return p_.pieces.back().offset + p_.pieces.back().length;
        const size_t i = piece(o);
        return p_.pieces[i].offset + (o - starts_[i]);
    }

    // The hull of a range of the packet in the file; `crosses` tells whether it runs over more than one piece (a page header lies inside).
    ByteRange range(ByteRange r, bool* crosses = nullptr) const {
        if (crosses) *crosses = false;
        if (r.length == 0 || p_.pieces.empty()) return {at(r.offset), 0};
        const uint64_t last = r.offset + r.length - 1;   // inside the packet: the codecs give ranges of the bytes they were given
        const uint64_t a = at(r.offset);
        const uint64_t b = at(last) + 1;
        if (crosses) *crosses = piece(r.offset) != piece(last);
        return {a, b - a};
    }

private:
    const OggPacket& p_;
    MemoryHold hold_;
    std::vector<uint64_t> starts_;
};

void remap_item(Item& i, const PieceMap& m) {
    i.raw = m.range(i.raw);
    if (i.payload) {
        bool crosses = false;
        i.payload = m.range(*i.payload, &crosses);
        if (crosses) i.transform = static_cast<uint8_t>(i.transform | kTransformOggPages);
    }
    for (Item& c : i.children) remap_item(c, m);
}

void remap_picture(PictureInfo& pic, const PieceMap& m) {
    if (pic.linked || pic.data.length == 0) return;
    bool crosses = false;
    pic.data = m.range(pic.data, &crosses);
    if (crosses) pic.transform = static_cast<uint8_t>(pic.transform | kTransformOggPages);
}

// ---- the analysis

struct HeadStream {
    uint32_t serial = 0;
    uint64_t first_offset = 0;            // its bos page (an orphan: its first page)
    StreamCodec info;
    uint32_t target = 0;                  // the header packets the head waits for
    uint32_t packets = 0;                 // the packets finished so far
    bool done = true;                     // its header packets are there (a stream that is not audio needs none)
    bool comment_seen = false;
    bool eos = false;
    bool orphan = false;                  // its pages have no bos page
    bool has_sequence = false;
    uint32_t last_sequence = 0;
    uint64_t header_bytes = 0;            // the body bytes of its pages while its header packets are read
    std::unique_ptr<OggPacketAssembler> assembler;
};

struct KeptPacket {
    OggPacket packet;
    HeaderRole role = HeaderRole::Other;
    uint32_t index = 0;                   // the packet's index in its stream
};

struct HeadEvent {
    uint64_t begin = 0, end = 0;
    uint32_t header_size = 0;             // a page: its header
    size_t stream = 0;                    // a page: the index in streams_
    bool damaged = false;                 // a damaged region instead of a page
};

struct NamedPiece {
    uint64_t offset = 0, length = 0;
    const char* name = "";
};

class OggReader {
public:
    OggReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run();

private:
    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    void info(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Info, position, path, std::move(text)); }
    LayoutNode node(std::string name, uint64_t begin, uint64_t end, Understanding state = Understanding::Understood, std::vector<LayoutNode> children = {}) {
        return layout_node(budget_, std::move(name), {begin, end - begin}, state, std::move(children));
    }

    uint64_t first_page(uint64_t start);
    void head(uint64_t first, uint64_t region_end);
    void bos_page(const OggPage& page);
    void page_checks(HeadStream& s, const OggPage& page);
    void header_packet(size_t index, OggPacket&& packet);
    std::optional<size_t> first_audio() const;
    void report_streams();
    void comment_tag(const HeadStream& s, KeptPacket& kept);
    void picture_tags(std::vector<KeptPacket*>& run);
    void layout(std::optional<OggPage> last, uint64_t region_end);
    void properties(const HeadStream& s, std::optional<OggPage> last, uint64_t first, uint64_t audio_end);

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;                      // declared before everything that holds memory on it (the packets, the piece maps)
    FileModel m_;
    std::vector<LayoutNode> children_;
    std::vector<HeadStream> streams_;    // in the order of their bos pages (the orphans where their first page is)
    std::unordered_map<uint32_t, size_t> by_serial_;   // the latest stream of each serial number
    std::vector<HeadEvent> events_;      // the pages and damaged regions of the head, in file order
    std::vector<KeptPacket> kept_;       // the comment packet and the PICTURE header packets of the first audio stream
    bool seen_non_bos_ = false;
    std::optional<uint64_t> next_link_;  // a bos page behind the first group: the next link starts there
    bool next_link_early_ = false;       // ... while a stream of the first group has not ended
    uint64_t head_end_ = 0;
    bool head_reached_end_ = false;
    std::optional<OggPage> last_head_page_;
    std::optional<size_t> vorbis_tag_;   // the Vorbis comment in m_.tags
    OggPageFault first_fault_ = OggPageFault::None;   // the fault of the page at the start, when the reader went on behind it (D8)
};

// The first valid page at `start` (behind the tags at the start), else the next valid one within limits.max_scan_without_structure bytes.
uint64_t OggReader::first_page(uint64_t start) {
    const OggPageRead rd = read_ogg_page(src_, start, src_.size());
    if (rd.fault == OggPageFault::None) return start;
    if (rd.fault == OggPageFault::BadCapture)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "no Ogg page (\"OggS\") behind the tags at the start", static_cast<int64_t>(start));
    const OggPageSearch s = find_ogg_page(src_, start + 1, src_.size(), limits_.max_scan_without_structure);
    budget_.scan_bytes.add(s.scanned);
    if (!s.found) {
        const std::string text = std::string("the first page is not valid (") + ogg_page_fault_text(rd.fault) + ") and no valid page follows within " +
                                 std::to_string(limits_.max_scan_without_structure) + " bytes";
        throw Failure(rd.fault == OggPageFault::Truncated ? AG4_TRUNCATED : AG4_INVALID_STRUCTURE, text, static_cast<int64_t>(start), "page");
    }
    warn(start, "page", std::string("the first page is not valid (") + ogg_page_fault_text(rd.fault) + "): the " +
                            std::to_string(s.page.offset - start) + " bytes up to the next valid page at " + std::to_string(s.page.offset) + " are skipped");
    first_fault_ = rd.fault;
    return s.page.offset;
}

std::optional<size_t> OggReader::first_audio() const {
    for (size_t i = 0; i < streams_.size(); ++i)
        if (streams_[i].info.audio) return i;
    return std::nullopt;
}

void OggReader::bos_page(const OggPage& page) {
    const auto it = by_serial_.find(page.serial);
    if (it != by_serial_.end()) {
        const HeadStream& old = streams_[it->second];
        warn(page.offset, stream_path(page.serial),
             old.eos ? "a second bos page with the serial number " + hex32(page.serial) + " (serial numbers are unique in the file): a new logical stream"
                     : "a bos page with the serial number " + hex32(page.serial) + " while that stream is open: a new logical stream");
    }
    budget_.memory.add(memory_bytes<HeadStream>());
    HeadStream s;
    s.serial = page.serial;
    s.first_offset = page.offset;
    s.info = identify_stream(src_, page);
    if (s.info.audio) {
        s.done = false;
        switch (s.info.codec) {
            case OggCodec::Vorbis: s.target = 3; break;   // identification, comment, setup (Vorbis I 4.2)
            case OggCodec::Opus: s.target = 2; break;     // OpusHead, OpusTags (RFC 7845 3)
            case OggCodec::Speex: s.target = 2; break;    // the header, the comment (the extra headers are not waited for)
            case OggCodec::Flac:                          // the first packet and the count it gives (0: up to the first frame)
                s.target = s.info.flac->header_packets ? 1u + s.info.flac->header_packets : 0u;
                break;
            case OggCodec::Unknown: break;
        }
        s.assembler = std::make_unique<OggPacketAssembler>(budget_);
    }
    streams_.push_back(std::move(s));
    by_serial_[page.serial] = streams_.size() - 1;
    budget_.memory.add(memory_bytes<std::pair<uint32_t, size_t>>());
}

// The checks every page of the head gets (Decision 4): the sequence number, a page behind the eos page.
void OggReader::page_checks(HeadStream& s, const OggPage& page) {
    const std::string path = stream_path(page.serial);
    if (s.has_sequence && page.sequence != s.last_sequence + 1u)
        warn(page.offset, path, "page sequence number " + std::to_string(page.sequence) + " follows " + std::to_string(s.last_sequence) + " (a page is missing or repeated)");
    if (s.eos) warn(page.offset, path, "a page behind the eos page of the stream");
    s.has_sequence = true;
    s.last_sequence = page.sequence;
    if (page.eos) s.eos = true;
}

// A packet of an audio stream while its header packets are read.  The first audio stream keeps its comment packet and its PICTURE header packets.
void OggReader::header_packet(size_t index, OggPacket&& packet) {
    HeadStream& s = streams_[index];
    const uint32_t k = s.packets++;
    if (s.done || k == 0) return;   // the identification header was read from the bos page
    const std::optional<size_t> first = first_audio();
    const bool keep = first && *first == index;
    const std::string path = stream_path(s.serial);
    HeaderRole role = HeaderRole::Other;
    switch (s.info.codec) {
        case OggCodec::Vorbis:
        case OggCodec::Opus:
        case OggCodec::Speex:
            if (k == 1) role = HeaderRole::Comment;
            break;
        case OggCodec::Flac: {
            const std::vector<std::byte> b = packet_prefix(src_, packet, 1);
            if (b.empty() || b[0] == std::byte{0xFF}) {
                role = HeaderRole::EndOfHeaders;   // an empty packet or a frame (sync code 0xFF): the header packets have ended
                if (s.target != 0 && k < s.target)
                    warn(packet.end_page_offset, path, "the FLAC header packets end after " + std::to_string(k - 1) + " of the " +
                                                           std::to_string(s.target - 1) + " the first packet announces");
                break;
            }
            const unsigned type = static_cast<unsigned>(b[0]) & 0x7Fu;
            if (k == 1 && type != 4) warn(packet.end_page_offset, path, "the first FLAC header packet is block type " + std::to_string(type) + ", not VORBIS_COMMENT");
            if (type == 4) {
                if (s.comment_seen) warn(packet.end_page_offset, path, "a second VORBIS_COMMENT header packet: the first one counts");
                else role = HeaderRole::Comment;
            } else if (type == 6) {
                role = HeaderRole::Picture;
            }
            if ((static_cast<unsigned>(b[0]) & 0x80u) != 0 && s.target == 0) s.done = true;   // the last metadata block, when no count is given
            break;
        }
        case OggCodec::Unknown: break;
    }
    if (role == HeaderRole::Comment) s.comment_seen = true;
    if (role == HeaderRole::EndOfHeaders) s.done = true;
    if (s.target != 0 && s.packets >= s.target) s.done = true;
    if (keep && (role == HeaderRole::Comment || role == HeaderRole::Picture)) {
        budget_.memory.add(memory_bytes<KeptPacket>());
        kept_.push_back(KeptPacket{std::move(packet), role, k});
    }
}

// The head (Decision 3): the pages from the first one until every audio stream of the first group has its header packets.
void OggReader::head(uint64_t first, uint64_t region_end) {
    uint64_t pos = first;
    const auto all_done = [&] {
        for (const HeadStream& s : streams_)
            if (!s.done) return false;
        return true;
    };
    while (pos < region_end) {
        if (seen_non_bos_ && all_done()) break;
        const OggPageRead rd = read_ogg_page(src_, pos, region_end);
        OggPage page = rd.page;
        if (rd.fault != OggPageFault::None) {
            const OggPageSearch s = find_ogg_page(src_, pos + 1, region_end, limits_.max_scan_without_structure);
            budget_.scan_bytes.add(s.scanned);
            const std::string what = rd.fault == OggPageFault::BadCapture ? std::string("no page starts here")
                                                                           : std::string("the page is not valid (") + ogg_page_fault_text(rd.fault) + ")";
            budget_.memory.add(memory_bytes<HeadEvent>());
            if (!s.found) {
                warn(pos, "page", what + " and no valid page follows " +
                                      (s.exhausted ? "within " + std::to_string(limits_.max_scan_without_structure) + " bytes" : std::string("up to the end")) +
                                      ": the " + std::to_string(region_end - pos) + " bytes behind are damaged");
                events_.push_back(HeadEvent{pos, region_end, 0, 0, true});
                pos = region_end;
                break;
            }
            warn(pos, "page", what + ": the " + std::to_string(s.page.offset - pos) + " bytes up to the next valid page at " + std::to_string(s.page.offset) + " are skipped");
            events_.push_back(HeadEvent{pos, s.page.offset, 0, 0, true});
            pos = s.page.offset;   // a bos page of the next link ends the head here: head_end_ is behind the damaged region
            page = s.page;
        }
        budget_.ogg_pages.add(1);
        if (page.bos && seen_non_bos_) {
            // a bos page behind the pages of the first group: the next link (Decision 3), or a bos page after audio (Decision 4)
            next_link_ = page.offset;
            for (const HeadStream& s : streams_)
                if (!s.eos) next_link_early_ = true;
            break;
        }
        if (page.bos) {
            bos_page(page);
        } else {
            seen_non_bos_ = true;
            if (by_serial_.find(page.serial) == by_serial_.end()) {
                warn(page.offset, stream_path(page.serial), "a page of the serial number " + hex32(page.serial) + " without a bos page: the stream is not read");
                budget_.memory.add(memory_bytes<HeadStream>() + memory_bytes<std::pair<uint32_t, size_t>>());
                HeadStream s;
                s.serial = page.serial;
                s.first_offset = page.offset;
                s.orphan = true;
                streams_.push_back(std::move(s));
                by_serial_[page.serial] = streams_.size() - 1;
            }
        }
        const size_t index = by_serial_[page.serial];
        HeadStream& s = streams_[index];
        page_checks(s, page);
        if (!s.done && s.assembler) {
            if (!page.bos) {
                s.header_bytes += page.body_size;
                if (s.header_bytes > limits_.max_tag_size)
                    throw Failure(AG4_LIMIT_EXCEEDED, "the header packets of the stream " + hex32(s.serial) + " exceed the limit of " +
                                                          std::to_string(limits_.max_tag_size) + " bytes",
                                  static_cast<int64_t>(page.offset), stream_path(s.serial));
            }
            const OggPageAssembly a = s.assembler->add_page(page, [&](OggPacket&& p) { header_packet(index, std::move(p)); });
            const std::string path = stream_path(page.serial);
            if (a.continued_without_open) warn(page.offset, path, "the page continues a packet, but no packet is open: its first piece is dropped");
            if (a.open_packet_dropped) warn(page.offset, path, "the packet of the page before is not continued on this page: it is dropped");
            if (a.granule_without_packet) warn(page.offset, path, "the granule position is " + std::to_string(page.granule) + " although no packet ends on the page (-1 expected)");
            if (s.done) s.assembler.reset();
        }
        budget_.memory.add(memory_bytes<HeadEvent>());
        events_.push_back(HeadEvent{page.offset, page.end(), page.header_size, index, false});
        last_head_page_ = page;
        pos = page.end();
    }
    head_end_ = pos;
    head_reached_end_ = pos >= region_end;
}

// The informations and warnings about the streams of the head (Decisions 1 and 6).
void OggReader::report_streams() {
    const std::optional<size_t> first = first_audio();
    for (size_t i = 0; i < streams_.size(); ++i) {
        const HeadStream& s = streams_[i];
        const std::string path = stream_path(s.serial);
        if (s.orphan) continue;   // reported with its page
        const StreamCodec& c = s.info;
        for (const std::string& p : c.problems) warn(s.first_offset, path, p);
        if (c.codec == OggCodec::Unknown) {
            info(s.first_offset, path, "the logical stream " + hex32(s.serial) + (c.foreign.empty() ? std::string(" (an unknown codec)") : " (" + c.foreign + ")") +
                              (c.refusal.empty() ? std::string() : ": " + c.refusal) + " is not audio of Vorbis, Opus, FLAC or Speex: it is skipped");
            continue;
        }
        if (!c.audio) {
            warn(s.first_offset, path, std::string("the ") + ogg_codec_name(c.codec) + " stream " + hex32(s.serial) + " is not read: " + c.refusal);
            continue;
        }
        if (first && i != *first)
            info(s.first_offset, path, std::string("a further audio stream (") + ogg_codec_name(c.codec) + ", serial number " + hex32(s.serial) +
                              ") in the group: its properties and tags are not reported, its packets belong to the audio ranges");
    }
}

// The comment packet of the first audio stream (Decision 5): the frame of its codec, then the Vorbis comment codec on the payload; the ranges of the
// codec are offsets in the packet and are mapped into the file through the pieces.
void OggReader::comment_tag(const HeadStream& s, KeptPacket& kept) {
    const OggCodec codec = s.info.codec;
    const std::string path = stream_path(s.serial) + "/comment";
    const PieceMap map(kept.packet, budget_);
    const uint64_t at = map.at(0);
    const HeldPacket held = read_ogg_packet(src_, kept.packet, "the comment packet", limits_.max_tag_size, budget_);   // held while it is parsed
    const OggCommentPacket c = frame_ogg_comment_packet(codec, held.data);
    if (!c.recognised) {
        warn(at, path, codec == OggCodec::Vorbis ? "the second packet of the Vorbis stream is not a comment header (0x03 \"vorbis\"): there is no tag"
                                                 : "the second packet of the Opus stream is not \"OpusTags\": there is no tag");
        return;
    }
    if (c.fields_complete) {
        if (c.framing_bit_missing) warn(map.at(c.trailing_offset), path, "the comment header has no framing bit behind its fields: it is read as it is");
        if (c.framing_bit_clear) warn(map.at(c.trailing_offset - 1), path, "the framing bit of the comment header is not set: it is read as it is");
        if (c.trailing_size != 0)
            info(map.at(c.trailing_offset), path,
                 std::to_string(c.trailing_size) + (codec == OggCodec::Opus ? " bytes of data behind the comments of OpusTags (RFC 7845 5.2)"
                                                                            : " bytes behind the comment in its packet"));
    }
    if (codec == OggCodec::Flac && c.length_clamped)
        warn(at, path, "the VORBIS_COMMENT block declares " + std::to_string(c.declared_length) + " bytes, the packet holds " +
                           std::to_string(held.data.size() - 4) + ": it is read up to the end of the packet");
    Diagnostics found;
    VorbisCommentRead r = read_vorbis_comment(c.payload, c.payload_offset, options_.text_fallback, limits_, budget_, found);
    r.tag.range = map.range(r.tag.range);
    r.tag.opus = codec == OggCodec::Opus;
    for (Item& i : r.tag.items) remap_item(i, map);
    for (PictureInfo& p : r.pictures) remap_picture(p, map);
    for (const Diagnostic& d : found.entries()) {
        // the codec's note that RFC 9639 keeps pictures in PICTURE blocks holds for FLAC; in Vorbis, Opus and Speex streams the field is the place
        static constexpr std::string_view kFlacNote = ": RFC 9639 keeps pictures in PICTURE blocks";
        std::string text = d.text;
        if (codec != OggCodec::Flac && text.size() >= kFlacNote.size() && text.compare(text.size() - kFlacNote.size(), kFlacNote.size(), kFlacNote) == 0)
            text.erase(text.size() - kFlacNote.size());
        m_.diagnostics.add(d.severity, map.at(d.position), stream_path(s.serial) + "/" + d.structure_path, std::move(text));
    }
    if (found.dropped() > 0) info(at, path, std::to_string(found.dropped()) + " more diagnostics of the comment are not kept");
    add_tag(m_, TagRead{std::move(r.tag), std::move(r.pictures)}, limits_, budget_);
    vorbis_tag_ = m_.tags.size() - 1;
}

// One FlacPictures tag per run of adjacent PICTURE header packets (the rule of native FLAC, M2.6b Decision 7).
void OggReader::picture_tags(std::vector<KeptPacket*>& run) {
    if (run.empty()) return;
    TagInstance t;
    t.type = TagType::FlacPictures;
    t.position = TagPosition::Inside;
    std::vector<PictureInfo> pictures;
    for (KeptPacket* k : run) {
        const PieceMap map(k->packet, budget_);
        const uint64_t at = map.at(0);
        const std::string path = "PICTURE";
        const HeldPacket held = read_ogg_packet(src_, k->packet, "the PICTURE header packet", limits_.max_tag_size, budget_);
        const std::span<const std::byte> d(held.data);
        if (d.size() < 4) {   // cannot happen: the role was taken from the first byte, but the block header needs four
            warn(at, path, "the PICTURE header packet has only " + std::to_string(d.size()) + " bytes");
            t.damaged = true;
            continue;
        }
        const uint64_t declared = d.size() >= 4 ? (uint64_t{static_cast<uint8_t>(d[1])} << 16) | (uint64_t{static_cast<uint8_t>(d[2])} << 8) | static_cast<uint8_t>(d[3]) : 0;
        if (declared != d.size() - 4)
            warn(at, path, "the PICTURE block declares " + std::to_string(declared) + " bytes, its packet holds " + std::to_string(d.size() - 4) +
                               (declared > d.size() - 4 ? ": it is read up to the end of the packet" : ": the bytes behind it are not read"));
        const size_t length = static_cast<size_t>(std::min<uint64_t>(declared, d.size() - 4));
        try {
            FlacPictureRead r = read_flac_picture(d.subspan(4, length), 4, limits_, budget_);
            for (Diagnostic& g : r.diagnostics) m_.diagnostics.add(g.severity, map.at(g.position), path, std::move(g.text));
            remap_item(r.item, map);
            remap_picture(r.info, map);
            r.info.item_index = t.items.size();
            t.items.push_back(std::move(r.item));
            pictures.push_back(std::move(r.info));
        } catch (const Failure& e) {
            if (e.status() != AG4_INVALID_STRUCTURE) throw;
            warn(at, path, std::string("the picture cannot be read: ") + e.what());
            t.damaged = true;
        }
    }
    const PieceMap first(run.front()->packet, budget_);
    const PieceMap last(run.back()->packet, budget_);
    const uint64_t begin = first.at(0);
    t.range = {begin, last.at(run.back()->packet.size) - begin};
    run.clear();
    if (t.items.empty()) return;
    add_tag(m_, TagRead{std::move(t), std::move(pictures)}, limits_, budget_);
}

// The layout: the tags, the pages of the head, the pages not read, the last page, damaged regions.
void OggReader::layout(std::optional<OggPage> last, uint64_t region_end) {
    // the pieces of the kept packets, sorted by offset: they name the parts of the page bodies
    std::vector<NamedPiece> named;
    for (const KeptPacket& k : kept_)
        for (const OggPiece& p : k.packet.pieces) {
            budget_.memory.add(memory_bytes<NamedPiece>());
            named.push_back(NamedPiece{p.offset, p.length, k.role == HeaderRole::Comment ? "comment packet" : "picture packet"});
        }
    std::sort(named.begin(), named.end(), [](const NamedPiece& a, const NamedPiece& b) { return a.offset < b.offset; });

    size_t pages = 0;
    const auto add_summary = [&](uint64_t begin, uint64_t end) {
        if (!children_.empty() && children_.back().name == "pages" && children_.back().range.end() == begin) {
            children_.back().range.length = end - children_.back().range.offset;
            return;
        }
        children_.push_back(node("pages", begin, end));
    };
    for (const HeadEvent& e : events_) {
        if (e.damaged) {
            children_.push_back(node("damaged", e.begin, e.end, Understanding::Damaged));
            continue;
        }
        if (pages++ >= kMaxPageNodes) {
            add_summary(e.begin, e.end);
            continue;
        }
        const HeadStream& s = streams_[e.stream];
        std::vector<LayoutNode> parts;
        parts.push_back(node("header", e.begin, e.begin + e.header_size));
        const uint64_t body = e.begin + e.header_size;
        if (body < e.end) {
            if (!s.info.audio) {
                parts.push_back(node("data", body, e.end, Understanding::Opaque));
            } else {
                uint64_t cur = body;
                auto it = std::lower_bound(named.begin(), named.end(), body, [](const NamedPiece& p, uint64_t o) { return p.offset < o; });
                for (; it != named.end() && it->offset < e.end; ++it) {
                    if (it->offset > cur) parts.push_back(node("packets", cur, it->offset));
                    parts.push_back(node(it->name, it->offset, it->offset + it->length));
                    cur = it->offset + it->length;
                }
                if (cur < e.end) parts.push_back(node("packets", cur, e.end));
            }
        }
        children_.push_back(node("page", e.begin, e.end, Understanding::Understood, std::move(parts)));
    }
    if (head_reached_end_) return;
    if (last && last->offset >= head_end_) {
        if (last->offset > head_end_) children_.push_back(node("pages", head_end_, last->offset));   // not read
        std::vector<LayoutNode> parts;
        parts.push_back(node("header", last->offset, last->body_offset()));
        if (last->body_size != 0) parts.push_back(node("packets", last->body_offset(), last->end()));
        children_.push_back(node("page", last->offset, last->end(), Understanding::Understood, std::move(parts)));
        if (last->end() < region_end) {
            warn(last->end(), "page", std::to_string(region_end - last->end()) +
                                          " bytes behind the last valid page are no page (junk, or a page that is cut or damaged)");
            children_.push_back(node("damaged", last->end(), region_end, Understanding::Damaged));
        }
    } else if (head_end_ < region_end) {
        children_.push_back(node("pages", head_end_, region_end, Understanding::Opaque));   // not read, and no last page was found
    }
}

// The properties of the first audio stream (Decision 6) and its duration (Decisions 2 and 3).
void OggReader::properties(const HeadStream& s, std::optional<OggPage> last, uint64_t first, uint64_t audio_end) {
    const StreamCodec& c = s.info;
    const std::string path = stream_path(s.serial);
    FormatInfo& f = m_.format;
    f.container = Container::Ogg;
    f.codec = codec_of(c.codec);
    f.raw_codec_id = 0;
    f.version = c.opus ? c.opus->version : 0;
    f.profile = 0;
    f.confidence = 100;

    AudioProperties& a = m_.audio;
    a.sample_rate = c.rate;
    uint32_t channels = 0;
    switch (c.codec) {
        case OggCodec::Vorbis:
            channels = c.vorbis->channels;
            a.speaker_mask = channels < kVorbisOrderMasks.size() ? kVorbisOrderMasks[channels] : 0;
            a.vbr = !(c.vorbis->bitrate_nominal > 0 && c.vorbis->bitrate_min > 0 && c.vorbis->bitrate_min == c.vorbis->bitrate_max);
            if (c.vorbis->bitrate_nominal > 0) a.bitrate_nominal = static_cast<uint32_t>(c.vorbis->bitrate_nominal);
            break;
        case OggCodec::Opus: {
            const OpusHead& h = *c.opus;
            channels = h.channels;
            // RFC 7845 5.1.1: family 0 is mono or stereo, family 1 the Vorbis order; families 2 to 254 are treated as 255 (Decision 6): no order
            if ((h.mapping_family == 0 && channels <= 2) || (h.mapping_family == 1 && channels < kVorbisOrderMasks.size()))
                a.speaker_mask = kVorbisOrderMasks[channels];
            a.vbr = true;
            a.encoder_delay = h.pre_skip;
            a.output_gain_q8 = h.output_gain;
            a.input_sample_rate = h.input_rate;
            break;
        }
        case OggCodec::Flac: {
            const FlacStreamInfo& si = c.flac->streaminfo;
            channels = si.channels;
            a.bits_per_sample = si.bits;
            a.speaker_mask = channels < kVorbisOrderMasks.size() ? kVorbisOrderMasks[channels] : 0;
            if (vorbis_tag_) {
                const TagInstance& tag = m_.tags[*vorbis_tag_];
                if (const std::optional<uint32_t> mask = vorbis_channel_mask(tag)) {
                    a.speaker_mask = *mask;
                } else {
                    for (const Item& i : tag.items)
                        if (equal_nocase(i.key, kChannelMaskField)) {
                            warn(i.raw.offset, path + "/comment/" + i.key, "the channel mask is not \"0x\" and 1 to 8 hexadecimal digits: the default channel order is used");
                            break;
                        }
                }
            }
            a.vbr = true;
            break;
        }
        case OggCodec::Speex:
            channels = c.speex->channels;
            a.speaker_mask = channels <= 2 ? kVorbisOrderMasks[channels] : 0;
            a.vbr = c.speex->vbr != 0;
            if (c.speex->bitrate > 0) a.bitrate_nominal = static_cast<uint32_t>(c.speex->bitrate);
            break;
        case OggCodec::Unknown: break;
    }
    if (channels > 255) warn(s.first_offset, path, "the stream has " + std::to_string(channels) + " channels, more than 255");
    else a.channels = static_cast<uint8_t>(channels);
    a.mode = a.channels == 1 ? ChannelMode::Mono : (a.channels == 2 ? ChannelMode::Stereo : (a.channels > 2 ? ChannelMode::Multichannel : ChannelMode::Unknown));
    a.samples_exact = false;   // Decision 2: a granule, not a count

    // the duration: the last page of the file, when it is the first audio stream's and the head saw no second link (Decision 3)
    std::optional<uint64_t> samples;
    if (next_link_) {
        if (next_link_early_)
            warn(*next_link_, "page", "a bos page behind the pages of the first group while a stream of it has no eos page: it is taken as the start of "
                                      "a second link (Decision 4); the duration is unknown, the digest walk reads every link");
        else
            info(*next_link_, "page", "the file is chained: a second link starts at " + std::to_string(*next_link_) +
                                      "; the duration is unknown, the digest walk reads every link (Decision 3)");
    } else if (!last) {
        // reported where the tail is searched
    } else if (const size_t audio = static_cast<size_t>(std::count_if(streams_.begin(), streams_.end(), [](const HeadStream& h) { return h.info.audio; }));
               audio > 1) {
        // a group of several audio streams lasts as long as its longest one, and only the last page of one of them is read
        info(last->offset, "page", "the first link has " + std::to_string(audio) +
                                       " audio streams: the duration is that of the longest and unknown to the analysis (the digest walk reads every page)");
    } else if (last->serial != s.serial) {
        info(last->offset, "page", "the last page belongs to the logical stream " + hex32(last->serial) + ", not to the audio stream " + hex32(s.serial) +
                                       ": the file may be chained or multiplexed; the duration is unknown (the digest walk reads every link)");
    } else {
        if (!last->eos) warn(last->offset, path, "the last page of the stream is no eos page (the stream may be cut): the duration is that of its granule");
        const int64_t g = last->granule;
        if (g == -1) {
            warn(last->offset, path, "the last page has granule -1 (no packet ends on it): the duration is unknown");
        } else if (g < 0) {
            warn(last->offset, path, "the last page has the negative granule " + std::to_string(g) + ": the duration is unknown");
        } else if (c.codec == OggCodec::Opus && static_cast<uint64_t>(g) < c.pre_skip) {
            warn(last->offset, path, "the last granule " + std::to_string(g) + " is below the pre-skip of " + std::to_string(c.pre_skip) +
                                         " (RFC 7845 4): the duration is unknown");
        } else {
            samples = static_cast<uint64_t>(g) - (c.codec == OggCodec::Opus ? c.pre_skip : 0);
            if (c.codec == OggCodec::Flac && c.flac->streaminfo.total_samples != 0 && c.flac->streaminfo.total_samples != static_cast<uint64_t>(g))
                warn(last->offset, path, "the STREAMINFO total samples " + std::to_string(c.flac->streaminfo.total_samples) +
                                             " differ from the last granule " + std::to_string(g) + ": the granule is taken");
        }
    }
    if (samples && a.sample_rate == 0) {
        warn(s.first_offset, path, "the sample rate is 0: the duration is unknown");
        samples.reset();
    }
    if (samples && a.sample_rate > static_cast<uint32_t>(INT32_MAX)) {
        warn(s.first_offset, path, "the sample rate " + std::to_string(a.sample_rate) + " is above 2147483647: the duration is unknown");
        samples.reset();
    }
    if (samples && !plausible_duration(*samples, a.sample_rate)) {
        warn(last->offset, path, "the last granule " + std::to_string(last->granule) + " gives more than " + std::to_string(kOggMaxDurationSeconds) +
                                     " seconds, which is not plausible: the duration is unknown");
        samples.reset();
    }
    a.samples = samples.value_or(0);

    // the average bit rate over the pages from the first to the last (headers and other streams included: the pages between are not read)
    uint64_t bits = 0, scaled = 0;
    uint32_t rate = 0;
    if (a.samples > 0 && checked_mul(audio_end - first, uint64_t{8}, bits) && checked_mul(bits, uint64_t{a.sample_rate}, scaled) &&
        checked_narrow(scaled / a.samples, rate))
        a.bitrate_average = rate;
    if (a.bitrate_nominal == 0) a.bitrate_nominal = a.bitrate_average;
}

FileModel OggReader::run() {
    const uint64_t size = src_.size();
    const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
    const uint64_t start = leading.audio_start;
    const uint64_t first = first_page(start);

    for (const TagExtent& t : leading.leading) {
        info(t.range.offset, tag_name(t.kind), std::string("RFC 3533 has no place for a tag in front of the first page: the ") + tag_name(t.kind) +
                                                   " tag is read as a deviation");
        children_.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    }
    if (first > start) children_.push_back(node("damaged", start, first, Understanding::Damaged));
    const size_t leading_read = m_.tags.size();

    // the tags at the end, never inside the first page
    const OggPageRead first_read = read_ogg_page(src_, first, size);
    const TagExtents behind = find_trailing_tags(src_, first_read.page.end(), limits_, leading_read);
    const uint64_t region_end = behind.audio_end;

    head(first, region_end);
    const std::optional<size_t> audio = first_audio();
    if (!audio) {
        // D8: the file begins with "OggS" but its first page is damaged and no audio stream follows: the file is damaged, not of another format
        if (first_fault_ != OggPageFault::None)
            throw Failure(first_fault_ == OggPageFault::Truncated ? AG4_TRUNCATED : AG4_INVALID_STRUCTURE,
                          std::string("the first page is not valid (") + ogg_page_fault_text(first_fault_) + ") and no audio stream follows",
                          static_cast<int64_t>(start), "page");
        for (const HeadStream& s : streams_)
            if (s.info.codec != OggCodec::Unknown && !s.info.audio)
                throw Failure(AG4_UNSUPPORTED_FORMAT, std::string("the ") + ogg_codec_name(s.info.codec) + " stream " + hex32(s.serial) + " is not read: " + s.info.refusal,
                              static_cast<int64_t>(first), stream_path(s.serial));
        throw Failure(AG4_UNSUPPORTED_FORMAT, "no Vorbis, Opus, FLAC or Speex stream in the first link of the Ogg file", static_cast<int64_t>(first));
    }
    report_streams();
    const HeadStream& s = streams_[*audio];
    if (!s.done)
        warn(head_end_, stream_path(s.serial), "the header packets of the audio stream end early (the file ends, or the next link starts, before all are there)");

    // the tags of the first audio stream: the comment packet, then the runs of PICTURE header packets, in file order
    std::vector<KeptPacket*> run;
    uint32_t previous = 0;
    for (KeptPacket& k : kept_) {
        if (k.role == HeaderRole::Comment) {
            picture_tags(run);
            comment_tag(s, k);
        } else {
            if (!run.empty() && k.index != previous + 1) picture_tags(run);
            run.push_back(&k);
            previous = k.index;
        }
    }
    picture_tags(run);
    if (!s.comment_seen && s.info.codec != OggCodec::Flac && s.done)
        warn(head_end_, stream_path(s.serial), "the stream has no comment packet");
    if (!s.comment_seen && s.info.codec == OggCodec::Flac && s.done)
        warn(head_end_, stream_path(s.serial), "the FLAC stream has no VORBIS_COMMENT header packet (the mapping requires one)");

    // the tail: the last valid page in front of the tags at the end (Decision 3)
    std::optional<OggPage> last;
    if (head_reached_end_) {
        last = last_head_page_;
    } else {
        const OggPageSearch t = find_last_ogg_page(src_, head_end_, region_end, limits_.max_scan_without_structure);
        budget_.scan_bytes.add(t.scanned);
        if (t.found) last = t.page;
        else info(region_end, "page", "no valid page within " + std::to_string(limits_.max_scan_without_structure) +
                                          " bytes in front of the end (or the tags at the end): the last granule and the duration are unknown");
    }
    const uint64_t audio_end = last ? std::max(last->end(), first_read.page.end()) : region_end;

    layout(last, region_end);
    std::vector<LayoutNode> trailing;
    for (const TagExtent& t : behind.trailing) {
        info(t.range.offset, tag_name(t.kind), std::string("RFC 3533 has no place for a tag behind the last page: the ") + tag_name(t.kind) +
                                                   " tag is read as a deviation");
        children_.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));
    }

    properties(s, last, first, audio_end);
    m_.audio_ranges.exact = false;
    m_.audio_ranges.in_sample_order = false;
    m_.audio_ranges.limit = region_end;
    m_.audio_ranges.ranges = {{first, audio_end - first}};

    m_.layout = layout_node(budget_, "file", {0, size}, Understanding::Understood, std::move(children_));
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

// ---- the walk over every page

struct WalkStream {
    uint32_t serial = 0;
    size_t link = 0;
    StreamCodec info;
    bool seen = false;
    bool has_bos = false;
    bool eos = false;                           // an eos page of the stream was seen
    bool open = false;                          // its last page ended with a lacing value of 255: a packet goes on
    uint32_t last_sequence = 0;
    int64_t last_granule = 0;
    uint64_t last_offset = 0;                   // its last page
    uint64_t damage_seen = 0;                   // the count of damaged regions of the walk at its last page
    bool resolved = true;                       // the packets left out are known (or the stream is not audio)
    uint32_t packets = 0;
    std::vector<ByteRange> pending;             // the page bodies while they are not
    MemoryHold pending_hold;
    std::vector<OggPiece> left_out;             // the comment packet; FLAC: every metadata packet behind the first one, and the count of them in it
    std::unique_ptr<OggPacketAssembler> assembler;
};

// D3: what the walk finds, aggregated per kind (a count, the bytes where they matter, the first offsets), never one diagnostic per page.
enum class Finding : uint8_t { Damaged, SequenceGap, AfterEos, ContinuedWithoutOpen, NotContinued, LinkWhileOpen, SerialInUse, NoBos, Implausible, Count };

struct FindingCount {
    uint64_t count = 0;
    uint64_t bytes = 0;
    std::array<uint64_t, 5> first{};   // the offsets of the first five
};

class OggWalker {
public:
    OggWalker(const ByteSource& src, const Limits& limits) : src_(src), limits_(limits), budget_(limits) {}

    OggWalk run(uint64_t start, uint64_t limit);

private:
    void note(Finding f, uint64_t at, uint64_t bytes = 0) {
        FindingCount& c = findings_[static_cast<size_t>(f)];
        if (c.count < c.first.size()) c.first[static_cast<size_t>(c.count)] = at;
        ++c.count;
        c.bytes += bytes;   // at most the size of the file
    }
    void report();
    void emit(uint64_t begin, uint64_t end) {
        if (end <= begin) return;
        budget_.memory.add(memory_bytes<ByteRange>());
        out_.ranges.ranges.push_back({begin, end - begin});
    }
    // bytes of the packets that are tags, not sound; in file order
    void leave_out(WalkStream& s, const std::vector<OggPiece>& pieces) {
        budget_.memory.add(memory_bytes<OggPiece>(pieces.size()));
        s.left_out.insert(s.left_out.end(), pieces.begin(), pieces.end());
    }
    // the page bodies kept back, without the bytes left out
    void resolve(WalkStream& s) {
        s.resolved = true;
        size_t i = 0;
        for (const ByteRange& b : s.pending) {
            uint64_t cur = b.offset;
            for (; i < s.left_out.size() && s.left_out[i].offset < b.end(); ++i) {   // a piece lies in one body
                const OggPiece& p = s.left_out[i];
                emit(cur, p.offset);
                cur = std::max(cur, p.offset + p.length);
            }
            emit(cur, b.end());
        }
        s.pending.clear();
        s.pending_hold.release();
    }
    void packet(WalkStream& s, OggPacket&& p);

    const ByteSource& src_;
    const Limits& limits_;
    Budget budget_;
    OggWalk out_;
    std::array<FindingCount, static_cast<size_t>(Finding::Count)> findings_{};
};

void OggWalker::report() {
    static constexpr const char* kTexts[] = {
        "damaged regions (no page, a cut page, or a page whose checksum does not match) were skipped",
        "page sequence gaps (a page of the stream is missing or repeated)",
        "pages follow the eos page of their stream",
        "pages continue a packet while none is open (the first piece is dropped)",
        "packets are not continued on the next page of their stream (they are dropped)",
        "bos pages start a new link while a stream of the link before has no eos page",
        "bos pages have the serial number of a stream that is open",
        "pages belong to a serial number without a bos page (not audio)",
        "links have a last granule that gives more than the plausible duration (D2): their duration is unknown",
    };
    static_assert(std::size(kTexts) == static_cast<size_t>(Finding::Count));
    for (size_t k = 0; k < findings_.size(); ++k) {
        const FindingCount& c = findings_[k];
        if (c.count == 0) continue;
        std::string text = "the walk over every page: " + std::to_string(c.count) + " " + kTexts[k];
        if (static_cast<Finding>(k) == Finding::Damaged) text += ", " + std::to_string(c.bytes) + " bytes in all";
        if (static_cast<Finding>(k) == Finding::Implausible) text += " (" + std::to_string(kOggMaxDurationSeconds) + " seconds)";
        text += c.count == 1 ? "; at " : "; the first at ";
        for (size_t i = 0; i < std::min<uint64_t>(c.count, c.first.size()); ++i) text += (i ? ", " : "") + std::to_string(c.first[i]);
        out_.ranges.diagnostics.add(Severity::Warning, c.first[0], "walk", std::move(text));
    }
}

void OggWalker::packet(WalkStream& s, OggPacket&& p) {
    const uint32_t k = s.packets++;
    if (s.resolved || k == 0) return;
    switch (s.info.codec) {
        case OggCodec::Vorbis:
        case OggCodec::Opus: {
            if (k != 1) return;
            const std::vector<std::byte> b = packet_prefix(src_, p, 8);
            const char* magic = s.info.codec == OggCodec::Vorbis ? "\x03vorbis" : "OpusTags";
            const size_t n = s.info.codec == OggCodec::Vorbis ? 7 : 8;
            if (b.size() >= n && std::memcmp(b.data(), magic, n) == 0) leave_out(s, p.pieces);
            resolve(s);
            return;
        }
        case OggCodec::Speex:
            if (k != 1) return;
            leave_out(s, p.pieces);
            resolve(s);
            return;
        case OggCodec::Flac: {
            const uint16_t count = s.info.flac->header_packets;
            const std::vector<std::byte> b = count != 0 && k > count ? std::vector<std::byte>{} : packet_prefix(src_, p, 1);
            const bool metadata = !b.empty() && b[0] != std::byte{0xFF};   // else a frame: the metadata packets have ended
            if (metadata) leave_out(s, p.pieces);
            if (!metadata || (count != 0 ? k == count : (b[0] & std::byte{0x80}) != std::byte{0})) resolve(s);
            return;
        }
        case OggCodec::Unknown: return;
    }
}

OggWalk OggWalker::run(uint64_t start, uint64_t limit) {
    out_.ranges.exact = true;
    out_.ranges.limit = limit;
    std::vector<std::unique_ptr<WalkStream>> streams;
    std::unordered_map<uint32_t, WalkStream*> current;
    size_t groups = 0;
    size_t open_in_link = 0;   // the streams of the current link with a bos page and no eos page yet
    uint64_t damaged_regions = 0;
    bool prev_bos = false;
    uint64_t pos = start;
    while (pos < limit) {
        const OggPageRead rd = read_ogg_page(src_, pos, limit);
        OggPage page = rd.page;
        if (rd.fault != OggPageFault::None) {
            const OggPageSearch s = find_ogg_page(src_, pos + 1, limit, limits_.max_scan_without_structure);
            budget_.scan_bytes.add(s.scanned);
            if (!s.found) {
                note(Finding::Damaged, pos, limit - pos);
                break;
            }
            note(Finding::Damaged, pos, s.page.offset - pos);
            ++damaged_regions;
            page = s.page;
        }
        budget_.ogg_pages.add(1);
        ++out_.pages;
        WalkStream* s = nullptr;
        const auto found = current.find(page.serial);
        if (page.bos || found == current.end()) {
            if (page.bos && found != current.end() && !found->second->eos) note(Finding::SerialInUse, page.offset);
            if (page.bos && !prev_bos) {
                // a new link: every stream of the link before should have ended
                if (open_in_link > 0) note(Finding::LinkWhileOpen, page.offset);
                open_in_link = 0;
                ++groups;
            }
            if (groups == 0) groups = 1;   // a first page without the bos flag
            if (!page.bos) note(Finding::NoBos, page.offset);
            budget_.memory.add(memory_bytes<WalkStream>() + memory_bytes<std::pair<uint32_t, WalkStream*>>());
            auto w = std::make_unique<WalkStream>();
            w->serial = page.serial;
            w->link = groups - 1;
            w->has_bos = page.bos;
            if (page.bos) {
                w->info = identify_stream(src_, page);
                ++open_in_link;
            }
            if (w->info.audio) {
                w->resolved = false;
                w->assembler = std::make_unique<OggPacketAssembler>(budget_);
                if (w->info.codec == OggCodec::Flac) leave_out(*w, {OggPiece{page.body_offset() + 7, 2}});   // the count of the metadata packets
                ++out_.audio_streams;
            }
            s = w.get();
            streams.push_back(std::move(w));
            current[page.serial] = s;
        } else {
            s = current[page.serial];
        }
        prev_bos = page.bos;
        // the first page of a stream behind a damaged region: a gap and a broken packet there are the consequence of the region, not reported again
        const bool after_damage = s->seen && s->damage_seen != damaged_regions;
        if (s->seen) {
            if (!after_damage && page.sequence != s->last_sequence + 1u) note(Finding::SequenceGap, page.offset);
            if (s->eos) note(Finding::AfterEos, page.offset);
        }
        if (!after_damage && page.continued && !s->open) note(Finding::ContinuedWithoutOpen, page.offset);
        if (!after_damage && !page.continued && s->open) note(Finding::NotContinued, page.offset);
        s->damage_seen = damaged_regions;
        if (page.segment_count > 0) s->open = page.lacing[page.segment_count - 1] == 255;
        if (page.eos && !s->eos && s->has_bos && s->link == groups - 1 && open_in_link > 0) --open_in_link;
        if (page.eos) s->eos = true;
        s->last_sequence = page.sequence;
        s->last_offset = page.offset;
        s->seen = true;
        s->last_granule = page.granule;
        if (s->info.audio) {
            const ByteRange body{page.body_offset(), page.body_size};
            if (s->resolved) {
                emit(body.offset, body.end());
            } else {
                MemoryHold bigger(budget_.memory, s->pending_hold.bytes() + memory_bytes<ByteRange>());
                s->pending.push_back(body);
                s->pending_hold = std::move(bigger);
                s->assembler->add_page(page, [&](OggPacket&& p) { packet(*s, std::move(p)); });
                // an eos page alone ends nothing: the reader of the head takes header packets behind it too, and what it reads as a tag is no sound
                if (s->resolved) s->assembler.reset();
            }
        }
        pos = page.end();
    }
    for (const std::unique_ptr<WalkStream>& w : streams)
        if (!w->resolved) resolve(*w);
    std::sort(out_.ranges.ranges.begin(), out_.ranges.ranges.end(), [](const ByteRange& a, const ByteRange& b) { return a.offset < b.offset; });

    // the duration per link: its longest audio stream, by time; unknown if one of them gives none (the streams are in the order of their links: one pass)
    for (size_t i = 0; i < streams.size();) {
        const size_t link = streams[i]->link;
        OggLinkDuration d;
        bool any = false;
        bool known = true;
        for (; i < streams.size() && streams[i]->link == link; ++i) {
            const WalkStream& w = *streams[i];
            if (!w.info.audio) continue;
            any = true;
            const int64_t g = w.last_granule;
            if (g < 0 || static_cast<uint64_t>(g) < w.info.pre_skip || w.info.rate == 0) {
                known = false;
                continue;
            }
            const uint64_t samples = static_cast<uint64_t>(g) - w.info.pre_skip;
            if (!plausible_duration(samples, w.info.rate)) {   // D2, as in the analysis
                note(Finding::Implausible, w.last_offset);
                known = false;
                continue;
            }
            // longer by time: samples / rate > d.samples / d.rate, compared without a division
            const long double mine = static_cast<long double>(samples) * d.rate;
            const long double theirs = static_cast<long double>(d.samples) * w.info.rate;
            if (d.rate == 0 || mine > theirs) {
                d.samples = samples;
                d.rate = w.info.rate;
            }
        }
        if (!any) continue;
        d.known = known;
        out_.links.push_back(d);
    }
    report();
    return std::move(out_);
}

}  // namespace

FileModel read_ogg(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return OggReader(src, options).run();
}

OggStreamKind ogg_stream_kind(const ByteSource& src, const OggPage& bos) {
    const StreamCodec s = identify_stream(src, bos);
    return {s.codec, s.audio, s.flac ? uint32_t{s.flac->header_packets} : 0};
}

bool OggWalk::duration_known() const noexcept {
    if (links.empty()) return false;
    for (const OggLinkDuration& l : links)
        if (!l.known) return false;
    return true;
}

uint64_t OggWalk::duration_ms() const noexcept {
    if (!duration_known()) return 0;
    uint64_t total = 0;
    for (const OggLinkDuration& l : links) {
        uint64_t scaled = 0;
        if (!checked_mul(l.samples, uint64_t{1000}, scaled) || !checked_add(total, scaled / l.rate, total)) return UINT64_MAX;
    }
    return total;
}

OggWalk walk_ogg(const ByteSource& original, const FileModel& model, const Limits& limits) {
    if (model.audio_ranges.ranges.empty()) {
        OggWalk w;
        w.ranges = model.audio_ranges;
        return w;
    }
    const BlockCache src(original, kWalkBlock);
    return OggWalker(src, limits).run(model.audio_ranges.ranges.front().offset, model.audio_ranges.limit);
}

AudioRanges compute_ogg_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits) {
    if (model.audio_ranges.exact || model.audio_ranges.ranges.empty()) return model.audio_ranges;
    return walk_ogg(src, model, limits).ranges;
}

}  // namespace ag4
