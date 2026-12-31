// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/ogg_page.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>

namespace ag4 {
namespace {

// The table of libogg's framing.c: crc = (crc << 1) ^ ((crc & 0x80000000) ? 0x04c11db7 : 0), eight times per index.
constexpr std::array<uint32_t, 256> make_crc_table() {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t r = i << 24;
        for (int k = 0; k < 8; ++k) r = (r & 0x80000000u) ? ((r << 1) ^ 0x04C11DB7u) : (r << 1);
        t[i] = r;
    }
    return t;
}
constexpr std::array<uint32_t, 256> kCrcTable = make_crc_table();

// The product of two polynomials modulo that of the CRC (bit 31 is x^31).
constexpr uint32_t multiply(uint32_t a, uint32_t b) {
    uint32_t r = 0;
    for (int i = 31; i >= 0; --i) {
        r = (r & 0x80000000u) ? ((r << 1) ^ 0x04C11DB7u) : (r << 1);
        if (b >> i & 1) r ^= a;
    }
    return r;
}
// x^(8 * 2^k): what 2^k zero bytes multiply the register by.
constexpr std::array<uint32_t, 32> make_zero_bytes() {
    std::array<uint32_t, 32> t{};
    t[0] = 0x100;
    for (size_t k = 1; k < t.size(); ++k) t[k] = multiply(t[k - 1], t[k - 1]);
    return t;
}
constexpr std::array<uint32_t, 32> kZeroBytes = make_zero_bytes();

constexpr size_t kBlock = 16 * 1024;     // the blocks of the searches
constexpr size_t kSlice = 8 * 1024;      // the slices of the body fed into the CRC
constexpr size_t kMaxHeader = kOggPageHeaderSize + kOggMaxSegments;

// `at` is a position inside the span: the callers read exactly the bytes they index
uint64_t le(std::span<const std::byte> b, size_t at, size_t n) noexcept {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | static_cast<unsigned>(b[at + i]);
    return v;
}

bool is_capture(const std::byte* p) noexcept { return std::memcmp(p, "OggS", 4) == 0; }

}  // namespace

uint32_t ogg_crc_update(uint32_t crc, std::span<const std::byte> bytes) noexcept {
    for (const std::byte b : bytes) crc = (crc << 8) ^ kCrcTable[((crc >> 24) ^ static_cast<uint32_t>(b)) & 0xFFu];
    return crc;
}

uint32_t ogg_page_crc(std::span<const std::byte> page) noexcept {
    static constexpr std::byte kZeros[4] = {};
    const size_t n = page.size();
    uint32_t crc = ogg_crc_update(0, page.first(std::min<size_t>(n, 22)));
    if (n > 22) crc = ogg_crc_update(crc, std::span<const std::byte>(kZeros, std::min<size_t>(n, 26) - 22));
    if (n > 26) crc = ogg_crc_update(crc, page.subspan(26));
    return crc;
}

uint32_t ogg_crc_after_renumbering(uint32_t crc, uint32_t old_sequence, uint32_t new_sequence, uint32_t page_size) noexcept {
    std::array<std::byte, 4> changed{};
    for (size_t i = 0; i < changed.size(); ++i) changed[i] = static_cast<std::byte>((old_sequence ^ new_sequence) >> (8 * i) & 0xFF);
    uint32_t change = ogg_crc_update(0, changed);
    // the bytes behind the number, taken as zeros: n of them multiply the register by x^(8n), one factor per bit of n
    for (uint32_t n = page_size - 22, k = 0; n != 0; n >>= 1, ++k)
        if (n & 1) change = multiply(change, kZeroBytes[k]);
    return crc ^ change;
}

bool ogg_page_crc_ok(std::span<const std::byte> page) noexcept {
    OggPage h;
    if (parse_ogg_page_header(page, 0, h) != OggPageFault::None || h.page_size > page.size()) return false;
    return ogg_page_crc(page.first(h.page_size)) == h.crc;
}

const char* ogg_page_fault_text(OggPageFault fault) noexcept {
    switch (fault) {
        case OggPageFault::None: return "no fault";
        case OggPageFault::Truncated: return "the page is cut";
        case OggPageFault::BadCapture: return "no capture pattern \"OggS\"";
        case OggPageFault::BadVersion: return "stream_structure_version is not 0";
        case OggPageFault::BadCrc: return "the checksum does not match";
    }
    return "unknown fault";
}

OggPageFault parse_ogg_page_header(std::span<const std::byte> b, uint64_t offset, OggPage& out) noexcept {
    // an empty span has no data pointer to compare (memcmp needs one even for 0 bytes): it is cut, not wrong
    if (!b.empty() && std::memcmp(b.data(), "OggS", std::min<size_t>(b.size(), 4)) != 0) return OggPageFault::BadCapture;
    if (b.size() < kOggPageHeaderSize) return OggPageFault::Truncated;
    if (le(b, 4, 1) != 0) return OggPageFault::BadVersion;
    const size_t segments = static_cast<size_t>(le(b, 26, 1));
    if (b.size() < kOggPageHeaderSize + segments) return OggPageFault::Truncated;
    OggPage p;
    p.offset = offset;
    p.flags = static_cast<uint8_t>(le(b, 5, 1));
    p.continued = (p.flags & kOggFlagContinued) != 0;
    p.bos = (p.flags & kOggFlagBos) != 0;
    p.eos = (p.flags & kOggFlagEos) != 0;
    p.granule = static_cast<int64_t>(le(b, 6, 8));
    p.serial = static_cast<uint32_t>(le(b, 14, 4));
    p.sequence = static_cast<uint32_t>(le(b, 18, 4));
    p.crc = static_cast<uint32_t>(le(b, 22, 4));
    p.segment_count = static_cast<uint32_t>(segments);
    p.header_size = static_cast<uint32_t>(kOggPageHeaderSize + segments);
    uint32_t body = 0;   // at most 255 * 255
    for (size_t i = 0; i < segments; ++i) {
        p.lacing[i] = static_cast<uint8_t>(b[kOggPageHeaderSize + i]);
        body += p.lacing[i];
    }
    p.body_size = body;
    p.page_size = p.header_size + body;
    out = p;
    return OggPageFault::None;
}

OggPageRead read_ogg_page(const ByteSource& src, uint64_t offset, uint64_t end) {
    OggPageRead r;
    end = std::min(end, src.size());
    if (offset >= end) return r;   // Truncated
    std::array<std::byte, kMaxHeader> head{};
    const size_t want = static_cast<size_t>(std::min<uint64_t>(head.size(), end - offset));
    const size_t got = src.read_at(offset, std::span<std::byte>(head.data(), want));
    r.bytes_read = got;
    r.fault = parse_ogg_page_header(std::span<const std::byte>(head.data(), got), offset, r.page);
    if (r.fault != OggPageFault::None) return r;
    r.header_ok = true;
    const OggPage& p = r.page;
    if (p.page_size > end - offset) {
        r.fault = OggPageFault::Truncated;
        return r;
    }
    // the CRC over the header with the checksum taken as zero, then over the body in slices
    std::byte zeroed[kMaxHeader];
    std::memcpy(zeroed, head.data(), p.header_size);
    std::memset(zeroed + 22, 0, 4);
    uint32_t crc = ogg_crc_update(0, std::span<const std::byte>(zeroed, p.header_size));
    uint64_t done = 0;   // body bytes fed
    const uint64_t prefix = std::min<uint64_t>(got - p.header_size, p.body_size);   // already in `head`
    crc = ogg_crc_update(crc, std::span<const std::byte>(head.data() + p.header_size, static_cast<size_t>(prefix)));
    done = prefix;
    std::array<std::byte, kSlice> slice;
    while (done < p.body_size) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(kSlice, p.body_size - done));
        const size_t g = src.read_at(offset + p.header_size + done, std::span<std::byte>(slice.data(), n));
        r.bytes_read += g;
        if (g < n) {
            r.fault = OggPageFault::Truncated;
            return r;
        }
        crc = ogg_crc_update(crc, std::span<const std::byte>(slice.data(), n));
        done += n;
    }
    r.fault = crc == p.crc ? OggPageFault::None : OggPageFault::BadCrc;
    return r;
}

OggPageSearch find_ogg_page(const ByteSource& src, uint64_t from, uint64_t end, uint64_t max_scan) {
    OggPageSearch r;
    end = std::min(end, src.size());
    std::array<std::byte, kBlock> buf;
    uint64_t pos = from;
    while (pos < end && end - pos >= 4) {
        if (r.scanned >= max_scan) {
            r.exhausted = true;
            return r;
        }
        const uint64_t want = std::min<uint64_t>({kBlock, end - pos, max_scan - r.scanned});
        if (want < 4) {
            r.exhausted = true;
            return r;
        }
        const size_t got = src.read_at(pos, std::span<std::byte>(buf.data(), static_cast<size_t>(want)));
        r.scanned += got;
        if (got < 4) break;
        // the candidates in this block: every position where "OggS" fits in the bytes read
        const std::byte* at = buf.data();
        const std::byte* const last = buf.data() + (got - 4);   // the last position where four bytes fit
        while (at <= last) {
            at = static_cast<const std::byte*>(std::memchr(at, 'O', static_cast<size_t>(last - at) + 1));
            if (!at) break;
            if (is_capture(at)) {
                if (r.scanned >= max_scan) {
                    r.exhausted = true;
                    return r;
                }
                const uint64_t candidate = pos + static_cast<uint64_t>(at - buf.data());
                const OggPageRead rd = read_ogg_page(src, candidate, end);
                r.scanned += rd.bytes_read;
                if (rd.fault == OggPageFault::None) {
                    r.found = true;
                    r.page = rd.page;
                    r.skipped = candidate - from;
                    return r;
                }
                ++r.rejected;
            }
            ++at;
        }
        if (got < want || pos + got >= end) break;
        pos += got - 3;   // a pattern that straddles the end of this block is seen whole in the next one
    }
    return r;
}

OggPageSearch find_last_ogg_page(const ByteSource& src, uint64_t begin, uint64_t end, uint64_t max_scan) {
    OggPageSearch r;
    end = std::min(end, src.size());
    std::array<std::byte, kBlock> buf;
    uint64_t hi = end;      // the block ends here
    uint64_t limit = end;   // candidates start below this; those at or above it have been examined
    while (hi > begin && hi - begin >= 4) {
        if (r.scanned >= max_scan) {
            r.exhausted = true;
            return r;
        }
        const uint64_t want = std::min<uint64_t>({kBlock, hi - begin, max_scan - r.scanned});
        if (want < 4) {
            r.exhausted = true;
            return r;
        }
        const uint64_t lo = hi - want;
        const size_t got = src.read_at(lo, std::span<std::byte>(buf.data(), static_cast<size_t>(want)));
        r.scanned += got;
        if (got < want) break;
        for (size_t i = static_cast<size_t>(want) - 3; i-- > 0;) {   // descending, the last position where four bytes fit first
            if (buf[i] != std::byte{'O'} || !is_capture(buf.data() + i)) continue;
            const uint64_t candidate = lo + i;
            if (candidate >= limit) continue;
            if (r.scanned >= max_scan) {
                r.exhausted = true;
                return r;
            }
            const OggPageRead rd = read_ogg_page(src, candidate, end);
            r.scanned += rd.bytes_read;
            if (rd.fault == OggPageFault::None) {
                r.found = true;
                r.page = rd.page;
                r.skipped = end - rd.page.end();
                return r;
            }
            ++r.rejected;
        }
        limit = lo;
        if (lo == begin) break;
        hi = lo + 3;   // a pattern that straddles the start of this block is seen whole in the next one
    }
    return r;
}

// ---- the bytes of one stream across pages

std::vector<std::byte> read_ogg_stream_bytes(const ByteSource& src, uint64_t offset, uint64_t end, uint64_t max_scan) {
    if (end < offset) throw Failure(AG4_INVALID_ARGUMENT, "Ogg: the end of the value lies in front of its start", static_cast<int64_t>(offset));
    if (end > src.size()) throw Failure(AG4_TRUNCATED, "Ogg: the value runs past the end of the file", static_cast<int64_t>(offset));
    uint64_t scanned = 0;
    const auto charge = [&](uint64_t n) {
        scanned += n;
        if (scanned > max_scan)
            throw Failure(AG4_WORK_BUDGET_EXCEEDED, "Ogg: the pages of the value are not found within " + std::to_string(max_scan) + " bytes",
                          static_cast<int64_t>(offset));
    };
    // the page that holds `offset`: its header starts at least 27 bytes and at most one page size in front of it
    std::optional<OggPage> holder;
    if (offset >= kOggPageHeaderSize) {
        const uint64_t hi = offset - kOggPageHeaderSize;   // the last possible start of the header
        const uint64_t lo = offset >= kOggMaxPageSize ? offset - kOggMaxPageSize + 1 : 0;
        std::vector<std::byte> window(static_cast<size_t>(hi - lo + 4));
        const size_t got = src.read_at(lo, std::span<std::byte>(window));
        charge(got);
        for (uint64_t c = hi + 1; c-- > lo && !holder;) {
            const size_t i = static_cast<size_t>(c - lo);
            if (i + 4 > got || !is_capture(window.data() + i)) continue;
            const OggPageRead rd = read_ogg_page(src, c, src.size());
            charge(rd.bytes_read);
            if (rd.fault == OggPageFault::None && rd.page.body_offset() <= offset && offset < rd.page.end()) holder = rd.page;
        }
    }
    if (!holder) throw Failure(AG4_INVALID_STRUCTURE, "Ogg: no valid page holds the value", static_cast<int64_t>(offset));
    const uint32_t serial = holder->serial;
    std::vector<std::byte> out(static_cast<size_t>(end - offset));   // at most: the page headers between are taken out
    size_t at = 0;
    const auto copy = [&](uint64_t from, uint64_t to) {   // [from, to) lies in a page body of the stream and in [offset, end)
        if (to <= from) return;
        read_exact(src, from, std::span<std::byte>(out.data() + at, static_cast<size_t>(to - from)));
        at += static_cast<size_t>(to - from);
    };
    copy(offset, std::min(holder->end(), end));
    uint64_t pos = holder->end();
    while (pos < end) {
        // the last page may reach behind `end` (the value ends inside its body): the pages are read up to the end of the source
        const OggPageRead rd = read_ogg_page(src, pos, src.size());
        charge(kOggPageHeaderSize);   // the header of a page of the walk; its body is the value or another stream's
        OggPage page = rd.page;
        if (rd.fault != OggPageFault::None) {
            const OggPageSearch s = find_ogg_page(src, pos + 1, src.size(), max_scan - scanned);
            charge(s.scanned);
            if (!s.found || s.page.offset >= end)
                throw Failure(AG4_INVALID_STRUCTURE, "Ogg: the pages of the stream end before the value does", static_cast<int64_t>(pos));
            page = s.page;
        }
        if (page.serial == serial) {
            if (page.body_offset() > end) throw Failure(AG4_INVALID_STRUCTURE, "Ogg: the value ends in a page header", static_cast<int64_t>(page.offset));
            copy(page.body_offset(), std::min(page.end(), end));
        }
        pos = page.end();
    }
    out.resize(at);
    return out;
}

// ---- packets

void OggPacketAssembler::add_piece(uint64_t offset, uint32_t length) {
    // charge first (a second hold, then the move releases the first), then store
    MemoryHold bigger(budget_.memory, cur_.hold.bytes() + memory_bytes<OggPiece>(1));
    cur_.pieces.push_back(OggPiece{offset, length});
    cur_.hold = std::move(bigger);
    cur_.size += length;   // at most the sum of the pieces: a packet has as many pieces as pages, each below 65 307 bytes
}

OggPageAssembly OggPacketAssembler::add_page(const OggPage& page, const Sink& sink) {
    OggPageAssembly r;
    if (seen_ && page.sequence != last_sequence_ + 1u) r.sequence_gap = true;   // uint32 arithmetic wraps by definition
    if (eos_seen_) r.after_eos = true;
    seen_ = true;
    last_sequence_ = page.sequence;
    if (page.eos) eos_seen_ = true;

    bool skipping = false;   // the first packet piece belongs to a packet we never saw the start of
    if (page.continued) {
        if (!open_) {
            r.continued_without_open = true;
            skipping = true;
        }
    } else if (open_) {
        r.open_packet_dropped = true;
        cur_ = OggPacket();
        open_ = false;
    }

    // the last packet finished so far: it is the one that gets the granule of the page (a flag, not std::optional: GCC 13 to 15 at -O3 report the
    // moved-into optional as maybe uninitialized)
    OggPacket pending;
    bool has_pending = false;
    uint64_t at = page.body_offset();
    uint64_t run_start = at;
    uint32_t run = 0;   // the bytes of the current packet on this page
    for (uint32_t i = 0; i < page.segment_count; ++i) {
        const uint32_t len = page.lacing[i];
        if (len != 0 && run == 0) run_start = at;
        run += len;
        at += len;
        if (len == 255) continue;
        // the packet ends here
        if (!skipping) {
            if (run != 0) add_piece(run_start, run);
            cur_.end_page_offset = page.offset;
            if (has_pending) sink(std::move(pending));
            pending = std::move(cur_);
            has_pending = true;
            cur_ = OggPacket();
            ++r.packets;
        }
        skipping = false;
        run = 0;
    }
    if (page.segment_count != 0 && page.lacing[page.segment_count - 1] == 255) {
        if (run != 0 && !skipping) add_piece(run_start, run);
        r.ends_open = true;
        open_ = !skipping;
        if (skipping) cur_ = OggPacket();
    } else if (page.segment_count != 0) {   // a page without segments ends no packet: an open one stays open
        open_ = false;
    }
    if (has_pending) {
        if (page.granule != -1) {
            pending.has_granule = true;
            pending.granule = page.granule;
        }
        sink(std::move(pending));
    } else if (page.granule != -1) {
        r.granule_without_packet = true;
    }
    return r;
}

bool OggPacketAssembler::finish() noexcept {
    const bool was = open_;
    cur_ = OggPacket();
    open_ = false;
    return was;
}

HeldPacket read_ogg_packet(const ByteSource& src, const OggPacket& packet, std::string_view what, uint64_t limit, Budget& budget) {
    if (packet.size > limit) {
        throw Failure(AG4_LIMIT_EXCEEDED, std::string("Ogg: ") + std::string(what) + " of " + std::to_string(packet.size) + " bytes exceeds the limit of " +
                                              std::to_string(limit),
                      static_cast<int64_t>(packet.pieces.empty() ? packet.end_page_offset : packet.pieces.front().offset));
    }
    HeldPacket h;
    h.hold = MemoryHold(budget.memory, packet.size);   // before the allocation
    h.data.resize(static_cast<size_t>(packet.size));
    size_t at = 0;
    for (const OggPiece& p : packet.pieces) {
        if (!(checked<uint64_t>(p.offset) + p.length).ok() || p.offset + p.length > src.size())
            throw Failure(AG4_TRUNCATED, std::string("Ogg: ") + std::string(what) + " runs past the end of the file", static_cast<int64_t>(p.offset));
        read_exact(src, p.offset, std::span<std::byte>(h.data.data() + at, p.length));
        at += p.length;
    }
    return h;
}

}  // namespace ag4
