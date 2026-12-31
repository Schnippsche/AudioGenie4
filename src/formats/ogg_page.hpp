// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The page layer of Ogg (M2.6g, digest docs/formats/ogg-sources.md: RFC 3533 section 6 and libogg's framing.c): the 27-byte page header with its
// segment table, the page CRC (not zlib's: polynomial 0x04c11db7, register 0, MSB first, no reflection, no final XOR), reading one page from a
// ByteSource with its CRC, the forward search for the next valid page and the backward search for the last valid page (both resynchronise one byte
// at a time, as libogg does, and are bounded by a byte budget argument: L11), and the assembly of packets across the pages of one logical stream.
//
// A packet is not copied: it is a list of pieces (offsets in the file, one piece per page it touches), so that a reader can build range lists.  A
// function that copies one packet under the memory limit is provided for the header packets (read_ogg_packet).  Every size from the file is combined
// in 64-bit checked arithmetic (L3).  The layer states facts and does not decide: what is wrong with a page or a packet is reported in the result
// structures; the reader decides what to do with it.

#include "core/budget.hpp"
#include "io/source.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ag4 {

inline constexpr size_t kOggPageHeaderSize = 27;
inline constexpr size_t kOggMaxSegments = 255;
inline constexpr uint32_t kOggMaxPageSize = 27 + 255 + 255 * 255;   // 65 307

inline constexpr uint8_t kOggFlagContinued = 0x01;
inline constexpr uint8_t kOggFlagBos = 0x02;
inline constexpr uint8_t kOggFlagEos = 0x04;

// ---- the CRC

// Feeds `bytes` into a running CRC (start with 0); the result of the last call is the CRC.  Can be fed in pieces: update(update(0, a), b) = update(0, a + b).
uint32_t ogg_crc_update(uint32_t crc, std::span<const std::byte> bytes) noexcept;

// The CRC of a whole page (`page` is the header, the segment table and the body) with the four checksum bytes (offsets 22-25) taken as zero.  Bytes of
// the checksum field that are not in `page` count as absent.
uint32_t ogg_page_crc(std::span<const std::byte> page) noexcept;

// The CRC of a page of `page_size` bytes (at least 22) whose sequence number becomes `new_sequence`, from its CRC `crc` alone: the CRC starts at 0 and has no
// final XOR, so it is linear, and the change is the CRC of the changed bits with zeros in front of and behind them.
uint32_t ogg_crc_after_renumbering(uint32_t crc, uint32_t old_sequence, uint32_t new_sequence, uint32_t page_size) noexcept;

// True if `page` starts with a page header whose page size is at most page.size() and the stored checksum equals the computed one (only the bytes of
// the page are used).
bool ogg_page_crc_ok(std::span<const std::byte> page) noexcept;

// ---- the page header

struct OggPage {
    uint64_t offset = 0;             // of the capture pattern in the file
    uint8_t flags = 0;               // as stored
    bool continued = false;          // 0x01
    bool bos = false;                // 0x02
    bool eos = false;                // 0x04
    int64_t granule = 0;             // signed; -1: no packet finishes on the page
    uint32_t serial = 0;
    uint32_t sequence = 0;
    uint32_t crc = 0;                // as stored
    uint32_t segment_count = 0;      // 0-255
    uint32_t header_size = 0;        // 27 + segment_count
    uint32_t body_size = 0;          // the sum of the lacing values
    uint32_t page_size = 0;          // header_size + body_size, at most 65 307
    std::array<uint8_t, kOggMaxSegments> lacing{};   // the first segment_count values

    uint64_t body_offset() const noexcept { return offset + header_size; }   // callers check the sum against the file where a file value is involved
    uint64_t end() const noexcept { return offset + page_size; }
};

enum class OggPageFault : uint8_t {
    None,
    Truncated,    // fewer bytes than the header, the segment table or (read_ogg_page) the page need
    BadCapture,   // the bytes are not "OggS"
    BadVersion,   // stream_structure_version is not 0
    BadCrc,       // read_ogg_page: the stored checksum is not the computed one
};

const char* ogg_page_fault_text(OggPageFault fault) noexcept;

// Parses the header at the start of `bytes` (`offset` is only stored in the result).  Fills `out` and returns None if the header and its segment table
// are complete in `bytes`; otherwise Truncated (fewer than 27 bytes after a matching prefix, or the segment table is cut), BadCapture or BadVersion and
// `out` is unchanged.  The body is not looked at.
OggPageFault parse_ogg_page_header(std::span<const std::byte> bytes, uint64_t offset, OggPage& out) noexcept;

// ---- reading and searching

struct OggPageRead {
    OggPageFault fault = OggPageFault::Truncated;
    bool header_ok = false;       // `page` holds a parsed header (also for Truncated when only the body is missing, and for BadCrc)
    OggPage page;
    uint64_t bytes_read = 0;      // the work of this call
};

// The page at `offset`, entirely inside [offset, end) (`end` is limited to the size of the source), with its CRC checked.  The body is read in slices
// of a few KiB and fed into the CRC: nothing is allocated.  fault None means a valid page.
OggPageRead read_ogg_page(const ByteSource& src, uint64_t offset, uint64_t end);

struct OggPageSearch {
    bool found = false;
    OggPage page;                 // valid (header and CRC), inside the searched region
    uint64_t skipped = 0;         // forward: the bytes between `from` and the page; backward: the bytes between the end of the page and `end`
    uint64_t scanned = 0;         // the work: bytes looked at while searching plus the bytes read to check the candidates (the caller charges it)
    uint32_t rejected = 0;        // candidates with a capture pattern that were not valid pages (bad CRC, version, truncated)
    bool exhausted = false;       // the search stopped because `max_scan` was reached; found is false then
};

// The first valid page at or after `from` that lies entirely before `end`: a bad capture pattern or a CRC mismatch moves the search one byte on
// (libogg).  The work is bounded: the search stops with exhausted = true when `scanned` has reached `max_scan` (it can exceed it by the check of
// the last candidate, at most kOggMaxPageSize bytes), so the total work is at most max_scan + kOggMaxPageSize bytes whatever the input.
OggPageSearch find_ogg_page(const ByteSource& src, uint64_t from, uint64_t end, uint64_t max_scan);

// The last valid page in [begin, end): the page with the highest offset whose capture pattern, version, size and CRC hold and that ends at or before
// `end`.  Scans backwards in blocks (a page cannot end behind `end`, so nothing is looked at behind it); bounded by `max_scan` as find_ogg_page.  A
// page with a bad CRC, a cut page and junk behind the last page are skipped, so the page before them is found.
OggPageSearch find_last_ogg_page(const ByteSource& src, uint64_t begin, uint64_t end, uint64_t max_scan);

// ---- the bytes of one stream across pages

// The bytes of the logical stream between the file offsets `offset` and `end` with the page headers taken out: the value of a tag item that the Ogg
// reader located in a packet over several pages (AG4_TRANSFORM_OGG_PAGES).  The page whose body holds `offset` is found by a backward search over at most
// one page size in front of it (each candidate checked with its CRC); its serial number is the stream's.  From there the bodies of the pages of that
// stream are copied up to `end`; the pages of other streams between them are skipped, and junk between pages is passed by find_ogg_page.  Every page
// search together reads at most `max_scan` bytes.  Failure(InvalidStructure) if no valid page holds `offset`, if `offset` lies in a page header, or if
// the pages of the stream do not reach `end`; Failure(Truncated) if `end` lies behind the source; Failure(WorkBudgetExceeded) beyond `max_scan`.  The
// caller bounds end - offset (the result has that size) before the call.
std::vector<std::byte> read_ogg_stream_bytes(const ByteSource& src, uint64_t offset, uint64_t end, uint64_t max_scan);

// ---- packets

struct OggPiece {
    uint64_t offset = 0;          // in the file
    uint32_t length = 0;          // at least 1
};

struct OggPacket {
    std::vector<OggPiece> pieces;      // in order, one per page the packet touches; empty for a zero-length packet
    uint64_t size = 0;                 // the sum of the lengths
    uint64_t end_page_offset = 0;      // the page on which the packet ends
    bool has_granule = false;          // the last packet that finishes on a page whose granule is not -1 carries it
    int64_t granule = 0;
    MemoryHold hold;                   // the memory of `pieces` on the budget, for as long as the packet lives (the Budget must outlive it)
};

// What add_page found on one page.
struct OggPageAssembly {
    uint32_t packets = 0;                  // packets finished on this page
    bool continued_without_open = false;   // the continued flag with no packet open: the first packet piece (up to its end) is dropped
    bool open_packet_dropped = false;      // a packet was open and the page has no continued flag: the open packet is discarded
    bool ends_open = false;                // the page ends with a lacing value of 255: a packet goes on on the next page
    bool granule_without_packet = false;   // the granule is not -1 but no packet finishes on the page
    bool sequence_gap = false;             // the sequence number is not the previous one plus 1 (wrapping)
    bool after_eos = false;                // the page follows an eos page of the stream
};

// Assembles the packets of ONE logical stream from its pages in file order.  The pages' bodies are not needed (the pieces are offsets).  The memory of
// the pieces of the packet being built and of every packet handed out is charged to budget.memory before the piece is stored.
class OggPacketAssembler {
public:
    using Sink = std::function<void(OggPacket&&)>;

    explicit OggPacketAssembler(Budget& budget) noexcept : budget_(budget) {}

    // Calls `sink` for every packet that finishes on the page, in order.  Failure(LimitExceeded) if the memory limit is reached.
    OggPageAssembly add_page(const OggPage& page, const Sink& sink);

    // True if a packet is open (the last page with segments ended with a lacing value of 255).
    bool open() const noexcept { return open_; }

    // The end of the stream: discards the open packet; returns true if there was one (the last packet is not finished).
    bool finish() noexcept;

private:
    void add_piece(uint64_t offset, uint32_t length);

    Budget& budget_;
    OggPacket cur_;
    bool open_ = false;
    bool seen_ = false;
    bool eos_seen_ = false;
    uint32_t last_sequence_ = 0;
};

// A packet copied into memory.
struct HeldPacket {
    MemoryHold hold;
    std::vector<std::byte> data;
};

// Copies the packet: Failure(LimitExceeded) if it is larger than `limit`, then the hold on budget.memory (before the allocation), then the reads.
// Failure(Truncated) if a piece is not inside the source.
HeldPacket read_ogg_packet(const ByteSource& src, const OggPacket& packet, std::string_view what, uint64_t limit, Budget& budget);

}  // namespace ag4
