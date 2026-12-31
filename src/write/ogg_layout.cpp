// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/ogg_layout.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/ogg_headers.hpp"
#include "formats/ogg_page.hpp"
#include "formats/ogg_reader.hpp"
#include "io/block_cache.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

constexpr size_t kWalkBlock = size_t{64} * 1024;

// The valid pages of [begin, end), as the reader finds them: from a place without one it goes on at the next.
class Pages {
public:
    Pages(const ByteSource& src, uint64_t begin, uint64_t end, const Limits& limits, Budget& budget) : src_(src), pos_(begin), end_(end), limits_(limits), budget_(budget) {}

    std::optional<OggPage> next() {
        if (pos_ >= end_) return std::nullopt;
        const OggPageRead r = read_ogg_page(src_, pos_, end_);
        OggPage page = r.page;
        if (r.fault != OggPageFault::None) {
            const OggPageSearch s = find_ogg_page(src_, pos_ + 1, end_, limits_.max_scan_without_structure);
            budget_.scan_bytes.add(s.scanned);
            if (!s.found) {
                pos_ = end_;
                return std::nullopt;
            }
            page = s.page;
        }
        budget_.ogg_pages.add(1);
        pos_ = page.end();
        return page;
    }

    // The same walk from another place on.
    Pages from(uint64_t offset) const { return Pages(src_, offset, end_, limits_, budget_); }

private:
    const ByteSource& src_;
    uint64_t pos_, end_;
    const Limits& limits_;
    Budget& budget_;
};

// The packets that are written again, which follow one another: the comment packet of the first audio stream, or the metadata packets of a FLAC stream; and the
// pages they stand on.
struct Window {
    OggCodec codec = OggCodec::Unknown;
    std::vector<OggPage> pages;       // the pages of the stream from the one it begins on to the one it ends on
    std::vector<MemoryHold> holds;
    size_t first_segment = 0;         // the index of its first lacing value on the first page
    size_t end_segment = 0;           // behind its last one on the last page
    uint64_t size = 0;

    uint64_t begin() const { return offset_of(pages.front(), first_segment); }
    uint64_t end() const { return offset_of(pages.back(), end_segment); }
    static uint64_t offset_of(const OggPage& p, size_t segment) {
        uint64_t at = p.body_offset();
        for (size_t i = 0; i < segment; ++i) at += p.lacing[i];
        return at;
    }
    // their bytes on the page `i`
    ByteRange piece(size_t i) const {
        const uint64_t from = i == 0 ? begin() : pages[i].body_offset();
        const uint64_t to = i + 1 == pages.size() ? end() : pages[i].end();
        return {from, to - from};
    }
};

[[noreturn]] void refuse(const char* why) { throw Failure(AG4_UNSUPPORTED, std::string("the comment of the Ogg stream cannot be written: ") + why); }

// Walks the packets of the first audio stream of the first group up to its comment packet (the rules of the reader).
Window find_comment(const ByteSource& src, Pages& pages, Budget& budget) {
    Window c;
    bool found_stream = false, behind_bos = false, open = false;
    uint32_t serial = 0, header_packets = 0, index = 0, last_number = 0;   // of the page before
    bool behind_gap = false;                                               // a page is missing between the first packet and the second
    while (const std::optional<OggPage> page = pages.next()) {
        if (page->bos) {
            if (behind_bos) break;   // the next link, or a bos page behind the headers
            if (!found_stream) {
                const OggStreamKind kind = ogg_stream_kind(src, *page);
                if (!kind.audio) continue;
                found_stream = true;
                serial = page->serial;
                c.codec = kind.codec;
                header_packets = kind.header_packets;
            } else if (page->serial == serial) {
                break;
            }
        } else {
            behind_bos = true;
        }
        if (!found_stream || page->serial != serial) continue;

        const auto keep = [&] {
            c.holds.emplace_back(budget.memory, memory_bytes<OggPage>());
            c.pages.push_back(*page);
        };
        const auto drop = [&] {
            c.pages.clear();
            c.holds.clear();
            c.size = 0;
        };
        if (index == 1 && !open && page->sequence != last_number + 1u) behind_gap = true;
        last_number = page->sequence;
        size_t i = 0;
        if (page->continued && !open) {   // the rest of a packet whose start is missing
            while (i < page->segment_count && page->lacing[i] == 255) ++i;
            if (i < page->segment_count) ++i;
        } else if (!page->continued && open) {
            drop();
            open = false;
        }
        if (open) keep();
        for (; i < page->segment_count; ++i) {
            if (!open) {
                open = true;
                drop();
                keep();
                c.first_segment = i;
            }
            c.size += page->lacing[i];
            if (page->lacing[i] == 255) continue;
            open = false;
            c.end_segment = i + 1;
            const uint32_t k = index++;
            if (k == 0) continue;
            bool is_comment = c.codec != OggCodec::Flac;
            if (!is_comment) {
                if (header_packets != 0 && k > header_packets) refuse("the FLAC stream has no comment packet");
                const Chunk type = c.size == 0 ? Chunk{} : read_chunk(src, c.begin(), 1);
                if (type.data.empty() || type.data[0] == std::byte{0xFF}) refuse("the FLAC stream has no comment packet");
                is_comment = (type.data[0] & std::byte{0x7F}) == std::byte{4};
            }
            if (!is_comment) continue;
            // a Speex comment has no magic, its place alone tells it: behind a gap the packet may be sound
            if (c.codec == OggCodec::Speex && behind_gap) refuse("a page in front of it is missing or damaged");
            if (c.size == 0) refuse("its packet is empty");
            for (size_t n = 1; n < c.pages.size(); ++n)
                if (c.pages[n].sequence != c.pages[n - 1].sequence + 1u) refuse("a page of its packet is missing or damaged");
            return c;
        }
    }
    refuse("its packet is not there or not whole");
}

// The bytes behind the old fields that stay behind the new ones (G7).
Bytes kept_behind(OggCodec codec, const OggCommentPacket& old, const Bytes& packet) {
    if (codec == OggCodec::Flac || !old.fields_complete || old.trailing_size == 0) return {};
    const auto from = packet.begin() + static_cast<std::ptrdiff_t>(old.trailing_offset);
    const bool keep = codec == OggCodec::Opus ? (*from & std::byte{1}) != std::byte{0}   // RFC 7845 5.2
                                              : std::any_of(from, packet.end(), [](std::byte b) { return b != std::byte{0}; });
    return keep ? Bytes(from, packet.end()) : Bytes();
}

// The metadata packets of a FLAC stream as a window, its first page, and where each packet ends.
struct FlacWindow {
    Window window;
    OggPage first;
    uint16_t count = 0;                 // in the first packet
    std::vector<uint64_t> sizes;
};

FlacWindow find_flac_metadata(const ByteSource& src, Pages& pages, Budget& budget) {
    FlacWindow w;
    Window& c = w.window;
    c.codec = OggCodec::Flac;
    bool found_stream = false, behind_bos = false, open = false, whole = false, ended = false, gap = false;
    uint32_t index = 0, last_number = 0;   // of the page before
    uint64_t size = 0, end_of_page = 0;   // of the open packet; the number of pages kept up to the end of the last whole one
    size_t end_segment = 0;
    while (!ended) {
        const std::optional<OggPage> page = pages.next();
        if (!page) break;
        if (page->bos) {
            if (behind_bos) {   // the metadata has not ended: what follows of it would not be seen
                if (found_stream) refuse("another stream begins among the metadata packets of the FLAC stream");
                break;
            }
            if (!found_stream) {
                const OggStreamKind kind = ogg_stream_kind(src, *page);
                if (!kind.audio) continue;
                if (kind.codec != OggCodec::Flac) throw Failure(AG4_INTERNAL, "metadata packets of a stream that is not FLAC");
                found_stream = true;
                w.first = *page;
                w.count = static_cast<uint16_t>(kind.header_packets);
            } else if (page->serial == w.first.serial) {
                break;
            }
        } else {
            behind_bos = true;
        }
        if (!found_stream || page->serial != w.first.serial) continue;
        gap = gap || page->continued != open || (!c.pages.empty() && page->sequence != last_number + 1u);
        const bool behind_first = c.pages.empty() && page->offset != w.first.offset && page->sequence != last_number + 1u;   // the numbers break behind the first page
        last_number = page->sequence;
        if (gap) {   // a page is missing: the next packet that begins tells whether the metadata had ended; fine when it is sound
            size_t i = 0;
            while (page->continued && i < page->segment_count && page->lacing[i] == 255) ++i;
            if (page->continued && i < page->segment_count) ++i;
            if (i == page->segment_count) continue;
            const Chunk type = page->lacing[i] == 0 ? Chunk{} : read_chunk(src, Window::offset_of(*page, i), 1);
            if (!type.data.empty() && type.data[0] != std::byte{0xFF}) refuse("a page between the metadata packets of the FLAC stream is missing or damaged");
            break;
        }
        const auto keep = [&] {
            c.holds.emplace_back(budget.memory, memory_bytes<OggPage>());
            c.pages.push_back(*page);
        };
        if (!c.pages.empty()) keep();
        uint64_t at = page->body_offset();
        for (size_t i = 0; i < page->segment_count && !ended; ++i) {
            if (!open) {
                open = true;
                size = 0;
                if (index > 0) {
                    const Chunk type = page->lacing[i] == 0 ? Chunk{} : read_chunk(src, at, 1);
                    if (type.data.empty() || type.data[0] == std::byte{0xFF}) {   // a frame
                        ended = true;
                        break;
                    }
                    whole = w.count == 0 && (type.data[0] & std::byte{0x80}) != std::byte{0};   // the last one, when it ends
                    if (c.pages.empty()) {
                        // files whose numbers are wrong from the start exist: the comment, which comes first, tells that nothing is missing
                        if (behind_first && (type.data[0] & std::byte{0x7F}) != std::byte{4})
                            refuse("a page between the first page of the FLAC stream and its metadata packets is missing or damaged");
                        keep();
                        c.first_segment = i;
                    }
                }
            }
            size += page->lacing[i];
            at += page->lacing[i];
            if (page->lacing[i] == 255) continue;
            open = false;
            if (index++ == 0) continue;
            budget.memory.add(memory_bytes<uint64_t>());
            w.sizes.push_back(size);
            c.size += size;
            end_segment = i + 1;
            end_of_page = c.pages.size();
            ended = whole || (w.count != 0 && index > w.count);
        }
    }
    if (w.sizes.empty()) refuse("the FLAC stream has no metadata packet that is whole");
    c.pages.resize(static_cast<size_t>(end_of_page));
    c.end_segment = end_segment;
    return w;
}

void append(Bytes& to, std::span<const std::byte> from) { to.insert(to.end(), from.begin(), from.end()); }

// The packet of the codec around the fields.
Bytes framed(OggCodec codec, std::byte first, const Bytes& payload) {
    Bytes b;
    const auto text = [&](const char* s) {
        for (; *s; ++s) b.push_back(static_cast<std::byte>(*s));
    };
    if (codec == OggCodec::Vorbis) text("\x03vorbis");
    if (codec == OggCodec::Opus) text("OpusTags");
    if (codec == OggCodec::Flac) return ogg_flac_packet(static_cast<uint8_t>(first), payload);   // the block type and the flag of the last block
    append(b, payload);
    if (codec == OggCodec::Vorbis) b.push_back(std::byte{1});
    return b;
}

void put_le(Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>(v >> (8 * i) & 0xFF));
}
void set_crc(Bytes& b, size_t page, uint32_t crc) {
    for (size_t i = 0; i < 4; ++i) b[page + 22 + i] = static_cast<std::byte>(crc >> (8 * i) & 0xFF);
}

// A page to write: its header, and its body as the parts in front of, inside and behind the comment.
struct NewPage {
    uint8_t flags = 0;
    int64_t granule = 0;
    uint32_t serial = 0, sequence = 0;
    std::vector<uint8_t> lacing;
    std::span<const std::byte> front, comment, tail;

    Bytes header() const {
        Bytes h;
        for (const char c : {'O', 'g', 'g', 'S', '\0'}) h.push_back(static_cast<std::byte>(c));
        h.push_back(static_cast<std::byte>(flags));
        put_le(h, static_cast<uint64_t>(granule), 8);
        put_le(h, serial, 4);
        put_le(h, sequence, 4);
        put_le(h, 0, 4);
        h.push_back(static_cast<std::byte>(lacing.size()));
        for (const uint8_t l : lacing) h.push_back(static_cast<std::byte>(l));
        uint32_t crc = ogg_crc_update(0, h);
        for (const std::span<const std::byte> part : {front, comment, tail}) crc = ogg_crc_update(crc, part);
        set_crc(h, 0, crc);
        return h;
    }
};

Bytes read_range(const ByteSource& src, ByteRange r) {
    Bytes b(static_cast<size_t>(r.length));
    if (!b.empty()) read_exact(src, r.offset, b);
    return b;
}

// Collects the steps; `at` is the end of what they cover.
struct Steps {
    std::vector<Step> out;
    uint64_t at = 0;

    void copy_to(uint64_t end, RangeKind kind) {
        if (end > at) out.push_back(copy_step({at, end - at}, kind));
        at = std::max(at, end);
    }
    void emit_to(uint64_t end, Bytes bytes, RangeKind kind = RangeKind::Tag) {
        if (end > at || !bytes.empty()) out.push_back(emit_step({at, end - at}, kind, std::move(bytes)));
        at = end;
    }
};

// Where the pages stand: from the first one of the model to the tags at the end.
ByteRange pages_range(const FileModel& model) {
    if (model.audio_ranges.ranges.empty()) throw Failure(AG4_INTERNAL, "an Ogg model without a first page");
    const uint64_t begin = model.audio_ranges.ranges.front().offset;
    return {begin, model.audio_ranges.limit - begin};
}

Bytes packet_of(const ByteSource& src, const Window& c, const Limits& limits) {
    if (c.size > limits.max_tag_size) throw Failure(AG4_LIMIT_EXCEEDED, "the comment packet exceeds the limit of " + std::to_string(limits.max_tag_size) + " bytes");
    Bytes b;
    b.reserve(static_cast<size_t>(c.size));
    for (size_t i = 0; i < c.pages.size(); ++i) append(b, read_range(src, c.piece(i)));
    return b;
}

// The count of the metadata packets in the first packet of a FLAC stream, which stands at the start of the page `p`.
constexpr uint64_t kFlacCount = 7;
void write_count(Steps& steps, const OggPage& p, uint16_t count) {
    steps.copy_to(p.body_offset() + kFlacCount, RangeKind::Audio);
    steps.emit_to(p.body_offset() + kFlacCount + 2, {static_cast<std::byte>(count >> 8), static_cast<std::byte>(count & 0xFF)}, RangeKind::ContainerMeta);
}

// The pages with `body`, packets of the lengths `sizes`, in the place of the window, and the new numbers of the pages behind them.  `front` and `tail`: what
// stands beside the window on its first and its last page, as the new file holds it.  `new_count`: when the first packet of a FLAC stream is in `front`.
void lay_out_pages(Pages& walk, Budget& budget, const Window& c, const Bytes& front, const Bytes& tail, const Bytes& body, const std::vector<size_t>& sizes, Steps& steps,
                   std::optional<uint16_t> new_count = std::nullopt) {
    const std::vector<OggPage>& window = c.pages;
    // the new pages: what stands in front of the packets on their first page, the packets, what follows them on their last page
    std::vector<NewPage> pages(1);
    size_t from = 0, done = 0;   // the bytes laid out: up to the current page, and in all
    pages[0].front = front;
    pages[0].lacing.assign(window.front().lacing.begin(), window.front().lacing.begin() + static_cast<std::ptrdiff_t>(c.first_segment));
    const auto close = [&] {
        pages.back().comment = std::span<const std::byte>(body).subspan(from, done - from);
        from = done;
    };
    for (const size_t size : sizes) {
        size_t left = size;
        for (bool open = false, complete = false; !complete; open = true) {
            if (pages.back().lacing.size() == kOggMaxSegments) {
                close();
                pages.emplace_back();
                if (open) pages.back().flags = kOggFlagContinued;
            }
            const size_t l = std::min<size_t>(left, 255);
            pages.back().lacing.push_back(static_cast<uint8_t>(l));
            left -= l;
            done += l;
            complete = l < 255;
        }
    }
    close();
    const std::vector<uint8_t> tail_lacing(window.back().lacing.begin() + static_cast<std::ptrdiff_t>(c.end_segment), window.back().lacing.begin() + window.back().segment_count);
    bool apart = false;   // something stands between the pages of the packets: it stays in front of the tail
    for (size_t i = 1; i < window.size(); ++i) apart = apart || window[i].offset != window[i - 1].end();
    const bool own_page = !tail_lacing.empty() && (apart || pages.back().lacing.size() + tail_lacing.size() > kOggMaxSegments);
    if (own_page) pages.emplace_back();
    pages.back().lacing.insert(pages.back().lacing.end(), tail_lacing.begin(), tail_lacing.end());
    pages.back().tail = tail;
    if (window.front().bos && pages.size() > 1) {   // the packets begin on the first page of the stream, where the codecs want the first packet alone
        const std::optional<OggPage> next = walk.from(window.front().end()).next();   // also behind bytes that are no page
        if (next && next->bos)
            refuse("it begins on the first page of its stream and needs a further one, which would stand in front of the first page of the next stream (RFC 3533 4)");
    }
    if (window.front().bos && pages.size() == 1 && window.size() > 1) {   // the other way round: without a further page the next piece would belong to this one
        const std::optional<OggPage> next = walk.from(window.back().end()).next();
        if (next && next->bos) refuse("it begins on the first page of its stream, and without a further page the next stream would begin beside this one (RFC 3533 4)");
    }

    pages.front().flags = static_cast<uint8_t>(window.front().flags & ~kOggFlagEos);
    bool granule_given = false;   // the granule of the old last page is that of the last packet that ends on these pages
    for (size_t i = pages.size(); i-- > 0;) {
        NewPage& p = pages[i];
        const bool ends = std::any_of(p.lacing.begin(), p.lacing.end(), [](uint8_t l) { return l < 255; });
        p.granule = !ends ? -1 : granule_given ? 0 : window.back().granule;
        granule_given = granule_given || ends;
        p.serial = window.front().serial;
        p.sequence = window.front().sequence + static_cast<uint32_t>(i);
    }
    pages.back().flags = static_cast<uint8_t>(pages.back().flags | (window.back().flags & kOggFlagEos));

    Bytes bytes;
    for (size_t i = 0; i < pages.size() - (own_page ? 1 : 0); ++i) {
        append(bytes, pages[i].header());
        if (i == 0 && !front.empty()) {
            steps.emit_to(window.front().body_offset(), std::move(bytes));
            if (new_count) write_count(steps, window.front(), *new_count);
            steps.copy_to(c.begin(), RangeKind::Audio);
            bytes.clear();
        }
        append(bytes, pages[i].comment);
    }
    if (!apart) {
        if (own_page) append(bytes, pages.back().header());
        steps.emit_to(c.end(), std::move(bytes));
    } else {
        steps.emit_to(window.front().end(), std::move(bytes));
        for (size_t i = 1; i < window.size(); ++i) {
            steps.copy_to(window[i].offset, RangeKind::Opaque);
            const bool last = i + 1 == window.size();
            if (last && own_page) steps.emit_to(c.end(), pages.back().header());
            else {
                steps.out.push_back(removed_step({window[i].offset, window[i].page_size}, RangeKind::Tag, "a page of the old packets"));
                steps.at = window[i].end();
            }
        }
    }

    const uint32_t delta = static_cast<uint32_t>(pages.size()) - static_cast<uint32_t>(window.size());
    if (delta != 0) {
        const uint32_t serial = window.front().serial;
        while (const std::optional<OggPage> p = walk.next()) {
            if (p->serial != serial) continue;
            if (p->bos) break;   // another stream with the same number
            budget.memory.add(memory_bytes<Step>(2) + 8);
            steps.copy_to(p->offset + 18, RangeKind::Audio);
            Bytes number;
            put_le(number, p->sequence + delta, 4);
            put_le(number, ogg_crc_after_renumbering(p->crc, p->sequence, p->sequence + delta, p->page_size), 4);
            steps.emit_to(p->offset + 26, std::move(number), RangeKind::ContainerMeta);
        }
    }
}

}  // namespace

OggCommentBytes read_ogg_comment(const ByteSource& original, const FileModel& model, const Limits& limits) {
    Budget budget(limits);
    const BlockCache src(original, kWalkBlock);
    const ByteRange where = pages_range(model);
    Pages walk(src, where.offset, where.end(), limits, budget);
    const Window c = find_comment(src, walk, budget);
    return {c.codec, packet_of(src, c, limits)};
}

OggSteps lay_out_ogg(const ByteSource& original, const FileModel& model, const Bytes& payload, const ConfigValues& config) {
    const Limits limits = config.limits();
    Budget budget(limits);
    const BlockCache src(original, kWalkBlock);
    const uint64_t begin = pages_range(model).offset, end = pages_range(model).end();
    Pages walk(src, begin, end, limits, budget);
    const Window c = find_comment(src, walk, budget);
    const std::vector<OggPage>& window = c.pages;
    const MemoryHold old_hold(budget.memory, c.size);
    const Bytes old = packet_of(src, c, limits);
    const OggCommentPacket frame = frame_ogg_comment_packet(c.codec, old);
    if (!frame.recognised) refuse("the packet in its place is no comment");
    const Bytes kept = kept_behind(c.codec, frame, old);
    const MemoryHold new_hold(budget.memory, uint64_t{2} * (payload.size() + kept.size()) + old.size());
    Bytes packet = framed(c.codec, old.front(), payload);
    append(packet, kept);

    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const uint64_t max_padding = static_cast<uint64_t>(config.get_int(AG4_OPT_MAX_PADDING));
    const bool may_pad = c.codec != OggCodec::Flac && kept.empty();
    const bool fits = packet.size() == old.size() || (may_pad && packet.size() < old.size() && old.size() - packet.size() <= max_padding);

    const Bytes front = read_range(src, {window.front().body_offset(), c.begin() - window.front().body_offset()});
    const Bytes tail = read_range(src, {c.end(), window.back().end() - c.end()});
    Steps steps;
    steps.at = begin;
    steps.copy_to(window.front().offset, RangeKind::Audio);

    if (fits && strategy != WriteStrategy::AlwaysRebuild) {   // the same pages, with other bytes in the packet
        packet.resize(old.size(), std::byte{0});
        size_t done = 0;
        for (size_t i = 0; i < window.size(); ++i) {
            const OggPage& p = window[i];
            const ByteRange piece = c.piece(i);
            NewPage page{p.flags, p.granule, p.serial, p.sequence, {p.lacing.begin(), p.lacing.begin() + p.segment_count}, {}, {}, {}};
            page.comment = std::span<const std::byte>(packet).subspan(done, static_cast<size_t>(piece.length));
            if (i == 0) page.front = front;
            if (i + 1 == window.size()) page.tail = tail;
            done += page.comment.size();
            steps.copy_to(p.offset, RangeKind::Opaque);
            Bytes bytes = page.header();
            if (piece.offset > p.body_offset()) {
                steps.emit_to(p.body_offset(), std::move(bytes));
                steps.copy_to(piece.offset, RangeKind::Audio);
                bytes.clear();
            }
            append(bytes, page.comment);
            steps.emit_to(piece.end(), std::move(bytes));
        }
        steps.copy_to(end, RangeKind::Audio);
        return {std::move(steps.out), true};
    }
    if (strategy == WriteStrategy::InPlaceOnly)
        throw Failure(AG4_UNSUPPORTED, "the new comment packet of " + std::to_string(packet.size()) + " bytes cannot be written in place of the old one of " + std::to_string(old.size()) +
                                           " bytes" + (may_pad && packet.size() < old.size() ? ": the room would be larger than MaxPadding" : ""));
    if (may_pad) packet.resize(packet.size() + static_cast<size_t>(std::min(static_cast<uint64_t>(config.get_int(AG4_OPT_PADDING_OPUS_TAGS)), max_padding)), std::byte{0});

    lay_out_pages(walk, budget, c, front, tail, packet, {packet.size()}, steps);
    steps.copy_to(end, RangeKind::Audio);
    return {std::move(steps.out), false};
}

std::vector<std::byte> ogg_flac_packet(uint8_t type, const std::vector<std::byte>& payload) {
    if (payload.size() > 0xFFFFFF) throw Failure(AG4_LIMIT_EXCEEDED, "the new block is larger than a FLAC metadata block can be (24 bits)");
    Bytes b(4 + payload.size());
    b[0] = static_cast<std::byte>(type);
    for (size_t i = 0; i < 3; ++i) b[1 + i] = static_cast<std::byte>(payload.size() >> (16 - 8 * i) & 0xFF);
    std::copy(payload.begin(), payload.end(), b.begin() + 4);
    return b;
}

std::vector<OggFlacPacket> read_ogg_flac_metadata(const ByteSource& original, const FileModel& model, const Limits& limits) {
    Budget budget(limits);
    const BlockCache src(original, kWalkBlock);
    const ByteRange where = pages_range(model);
    Pages walk(src, where.offset, where.end(), limits, budget);
    const FlacWindow w = find_flac_metadata(src, walk, budget);
    const MemoryHold hold(budget.memory, uint64_t{2} * w.window.size);
    const Bytes all = packet_of(src, w.window, limits);
    std::vector<OggFlacPacket> out;
    size_t page = 0;
    uint64_t taken = 0;   // of the piece on the page
    auto from = all.begin();
    for (const uint64_t size : w.sizes) {
        OggFlacPacket p;
        p.bytes.assign(from, from + static_cast<std::ptrdiff_t>(size));
        from += static_cast<std::ptrdiff_t>(size);
        for (uint64_t left = size; left > 0;) {
            const ByteRange piece = w.window.piece(page);
            const uint64_t n = std::min(left, piece.length - taken);
            if (n > 0) {
                budget.memory.add(memory_bytes<ByteRange>());
                p.pieces.push_back({piece.offset + taken, n});
            }
            left -= n;
            taken += n;
            if (taken == piece.length && left > 0) {
                ++page;
                taken = 0;
            }
        }
        out.push_back(std::move(p));
    }
    return out;
}

OggSteps lay_out_ogg_flac(const ByteSource& original, const FileModel& model, std::vector<Bytes> packets, const ConfigValues& config) {
    if (config.get_enum<WriteStrategy>(AG4_OPT_WRITE) == WriteStrategy::InPlaceOnly)
        throw Failure(AG4_UNSUPPORTED, "the metadata packets of a FLAC stream in Ogg cannot be written in place (WriteStrategy InPlaceOnly)");
    if (packets.empty()) refuse("the FLAC stream would have no metadata packet");
    const Limits limits = config.limits();
    Budget budget(limits);
    const BlockCache src(original, kWalkBlock);
    const ByteRange where = pages_range(model);
    Pages walk(src, where.offset, where.end(), limits, budget);
    const FlacWindow w = find_flac_metadata(src, walk, budget);
    const Window& c = w.window;

    std::optional<uint16_t> count;
    if (w.count != 0 && packets.size() != w.sizes.size()) {
        const uint64_t n = uint64_t{w.count} + packets.size() - w.sizes.size();
        if (n > 0xFFFF) throw Failure(AG4_LIMIT_EXCEEDED, "the count of the metadata packets of a FLAC stream in Ogg has 16 bits");
        count = static_cast<uint16_t>(n);
    }
    uint64_t total = 0;
    for (const Bytes& p : packets) total += p.size();
    const MemoryHold hold(budget.memory, total);
    Bytes body;
    body.reserve(static_cast<size_t>(total));
    std::vector<size_t> sizes;
    for (size_t i = 0; i < packets.size(); ++i) {
        Bytes& p = packets[i];
        p.front() = (p.front() & std::byte{0x7F}) | (i + 1 == packets.size() ? std::byte{0x80} : std::byte{0});
        append(body, p);
        sizes.push_back(p.size());
        Bytes().swap(p);
    }

    Bytes front = read_range(src, {c.pages.front().body_offset(), c.begin() - c.pages.front().body_offset()});
    const Bytes tail = read_range(src, {c.end(), c.pages.back().end() - c.end()});
    const bool on_first_page = c.pages.front().offset == w.first.offset;
    Steps steps;
    steps.at = where.offset;
    if (count && on_first_page) {
        front.at(kFlacCount) = static_cast<std::byte>(*count >> 8);
        front.at(kFlacCount + 1) = static_cast<std::byte>(*count & 0xFF);
    } else if (count) {
        Bytes page = read_range(src, {w.first.offset, w.first.page_size});
        const size_t at = w.first.header_size + static_cast<size_t>(kFlacCount);
        page.at(at) = static_cast<std::byte>(*count >> 8);
        page.at(at + 1) = static_cast<std::byte>(*count & 0xFF);
        Bytes crc;
        put_le(crc, ogg_page_crc(page), 4);
        steps.copy_to(w.first.offset + 22, RangeKind::Audio);
        steps.emit_to(w.first.offset + 26, std::move(crc), RangeKind::ContainerMeta);
        write_count(steps, w.first, *count);
    }
    steps.copy_to(c.pages.front().offset, RangeKind::Audio);
    Pages behind(src, c.pages.back().end(), where.end(), limits, budget);   // `walk` may have read on, to see that the metadata packets have ended
    lay_out_pages(behind, budget, c, front, tail, body, sizes, steps, on_first_page ? count : std::nullopt);
    steps.copy_to(where.end(), RangeKind::Audio);
    return {std::move(steps.out), false};
}

}  // namespace ag4
