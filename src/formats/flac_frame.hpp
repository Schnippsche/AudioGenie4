// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The frames of a native FLAC stream (RFC 9639 section 9): the two checksums, the frame header with its tables and the coded number, and the
// search for the last frame header from the end of the audio.  Pure functions of bytes or of a ByteSource; no state.

#include "core/budget.hpp"
#include "io/source.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ag4 {

// CRC-8, x^8 + x^2 + x + 1, initial value 0, most significant bit first (RFC 9639 9.1.8); table driven.
uint8_t flac_crc8(std::span<const std::byte> bytes) noexcept;
// CRC-16, x^16 + x^15 + x^2 + 1, initial value 0, most significant bit first (RFC 9639 9.3); table driven.
uint16_t flac_crc16(std::span<const std::byte> bytes) noexcept;
// Continues a CRC-16 over more bytes: flac_crc16(a + b) == flac_crc16_update(flac_crc16(a), b).
uint16_t flac_crc16_update(uint16_t crc, std::span<const std::byte> bytes) noexcept;

// The values of STREAMINFO that a frame header may refer to (sample rate code 0b0000, bit depth code 0b000) and that identify the block size of
// a fixed block size stream.  A field of 0 means "not known".
struct FlacStreamValues {
    uint32_t sample_rate = 0;
    uint8_t bits = 0;
    uint8_t channels = 0;
    uint16_t min_block = 0, max_block = 0;
};

struct FlacFrameHeader {
    bool variable = false;       // the blocking strategy bit
    uint32_t block_size = 0;     // 1-65535
    uint32_t sample_rate = 0;    // from the header or, for the code 0b0000, from STREAMINFO
    uint8_t channels = 0;        // 1-8
    uint8_t channel_code = 0;    // 0b0000-0b1010 (table 16)
    uint8_t bits = 0;            // from the header or, for the code 0b000, from STREAMINFO
    uint64_t number = 0;         // the frame number (fixed block size) or the sample number (variable block size)
    uint64_t first_sample = 0;   // the sample number of the first sample of the frame; see parse_flac_frame_header
    uint32_t length = 0;         // header bytes including the CRC-8 (at most 16)
};

// The longest frame header: 4 bytes, a 7-byte coded number, 2 bytes of uncommon block size, 2 of uncommon sample rate, the CRC-8.
inline constexpr uint32_t kFlacMaxHeaderLength = 16;

// The frame header at the start of `bytes` (at most kFlacMaxHeaderLength bytes are read), or nullopt.  Refused: a wrong sync code, the reserved
// or forbidden codes (block size 0b0000, sample rate 0b1111, channel assignment 0b1011-0b1111, bit depth 0b011, the reserved bit set), a coded
// number that is not extended UTF-8 (a stray continuation byte, 0xFF, a wrong continuation) or whose value does not fit (a frame number above 31
// bits, a sample number above 36 bits), an uncommon block size of 65536, a wrong CRC-8, bytes that end inside the header, and a code that
// refers to STREAMINFO (sample rate 0b0000, bit depth 0b000) when `stream` has no such value (0).  Coded numbers longer than needed (overlong
// UTF-8 forms) are accepted, as the reference decoder does; the CRC-8 guards them.
// `first_sample`: for a variable block size stream the sample number; for a fixed block size stream the frame number times the fixed block size,
// which is stream.min_block when it equals stream.max_block, else this frame's block size (only correct while every earlier frame had it).
std::optional<FlacFrameHeader> parse_flac_frame_header(std::span<const std::byte> bytes, const FlacStreamValues& stream) noexcept;

struct FlacFramePosition {
    uint64_t offset = 0;
    FlacFrameHeader header;
};

// The last frame header in [begin, end), searched backwards from `end` (clamped to the size of the source) over at most `max_scan` bytes: the last
// position whose header parses, has the blocking strategy of `first` (the header of the first frame; the only property RFC 9639 keeps constant:
// sample rate, channels and bit depth may change, deviation 9 of M2.6b) and lies entirely inside the range.  If the first frame at `begin` is the only match, it is the result.  Reads in blocks of 64 KiB and charges the examined
// bytes to `budget.scanned` (which throws Failure(AG4_WORK_BUDGET_EXCEEDED) beyond the limits); a find resets the unstructured count.
// nullopt if none lies within `max_scan` bytes.
std::optional<FlacFramePosition> find_last_flac_frame(const ByteSource& src, uint64_t begin, uint64_t end, const FlacFrameHeader& first,
                                                      const FlacStreamValues& stream, uint64_t max_scan, Budget& budget);

// Whether [frame_start, frame_end) is one frame: it starts with the sync code and its last two bytes are the CRC-16 of all bytes before them.
// Reads in blocks of 64 KiB and charges the length to `budget.scanned`.  false for a range that is shorter than 6 bytes or reaches past the source.
bool flac_frame_ends_at(const ByteSource& src, uint64_t frame_start, uint64_t frame_end, Budget& budget);

// The end of the frame at `offset` whose header is `h` (Decision 5 of M2.6b): its subframes are walked bit by bit as RFC 9639 9.2 defines them
// (the subframe header with the wasted bits, CONSTANT, VERBATIM, FIXED and LPC with the Rice coded residual and its escaped partitions; no
// sample is computed), then the zero bits to the byte boundary and the footer; the result is the position behind the footer, only if the
// CRC-16 over the frame holds.  nullopt for anything else: a reserved subframe type, a set padding bit, wasted bits that leave no bit of the
// sample, the LPC precision 0b1111, a negative LPC shift, a reserved residual coding method, a partition order that does not divide the block
// size or leaves the first partition fewer samples than the predictor order, a padding bit to the byte boundary that is not zero, or bits
// that run past `limit` (clamped to the size of the source; a unary code therefore ends at the limit at the latest).  The bytes read are charged
// to budget.scan_bytes (the walk follows a structure: the count of unstructured bytes is left alone).
std::optional<uint64_t> flac_frame_end(const ByteSource& src, uint64_t offset, const FlacFrameHeader& h, uint64_t limit, Budget& budget);

}  // namespace ag4
