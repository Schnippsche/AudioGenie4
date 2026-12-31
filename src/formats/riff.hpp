// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The chunk walker of the RIFF forms (RIFF, RIFX, RF64, BW64) and of the EA IFF 85 FORM of AIFF, and the 80-bit extended sample rate of
// AIFF (M2.6a).  A pure function of a ByteSource: no state, every size from the file is checked against the container (lessons L3, L11).

#include "core/budget.hpp"
#include "io/source.hpp"
#include "model/range.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace ag4 {

enum class ChunkOrder : uint8_t { Little, Big };   // RIFF/RF64/BW64 little endian; RIFX and FORM big endian
// RIFF (Microsoft/IBM 1991): one to four ASCII alphanumerics, padded on the right with blanks, no embedded blank.  It documents the
// specification and has its tests, but no reader uses it any more: the RIFF forms read chunk IDs with Iff (owner's decision on deviation 8,
// 2026-10-10: real files and Adobe's "_PMX" chunk use IDs outside the 1991 alphabet).
// Iff (EA IFF 85, AIFF 1.3): four printable ASCII characters 0x20-0x7E, no blank in front of a printing character (trailing blanks allowed).
enum class ChunkAlphabet : uint8_t { Riff, Iff, Aiff };   // Aiff: the rules of Iff plus the filler ID "    " of IFF 85 (A1)

struct RiffChunk {
    std::array<char, 4> id{};
    ByteRange header;         // the 8 bytes of ID and size
    ByteRange payload;        // as declared, clamped to `end` (see clamped)
    uint64_t declared = 0;    // the size field (32 bit, or the value `size_of` returned for it)
    bool clamped = false;     // the declared size runs past `end`
};

struct ChunkWalk {
    std::vector<RiffChunk> chunks;
    // Where the walk stopped: the walk's `end` (also after a clamped chunk and when a last pad byte lies at or beyond `end`), or the first
    // byte that is no chunk (stopped_early).
    uint64_t end = 0;
    // true: the bytes from `end` on are no chunks (an ID outside the alphabet, or fewer than 8 bytes for a header).  A clamped last chunk
    // accounts for every byte up to `end`, so it does not set this flag: look at RiffChunk::clamped.
    bool stopped_early = false;
};

// The chunks from `begin` to `end` (the payload of a RIFF/FORM chunk behind its form type, or of a LIST behind its list type; `end` is
// limited to the size of the source).  An ID outside `alphabet` or fewer than 8 bytes for a header end the walk (stopped_early); a size
// past `end` is clamped to `end` and ends the walk behind that chunk; a chunk of odd size is followed by one pad byte (counted from the
// chunk itself, which equals the distance from the start of the form).  `size_of(id, declared)` lets RF64/BW64 replace a 0xFFFFFFFF size by
// its ds64 value (the identity if empty).  Failure(AG4_LIMIT_EXCEEDED) above `max_chunks`.  Reads 8 bytes per chunk.  Each chunk header read
// is charged to budget.scan_bytes (8 bytes, as the box walk of MP4 does), so that the walks of one analysis together end in
// Failure(AG4_WORK_BUDGET_EXCEEDED) beyond limits.max_scan_bytes_per_analysis / 8 chunks; each chunk kept is charged to budget.memory
// (memory_bytes<RiffChunk>(), before it is kept): Failure(AG4_LIMIT_EXCEEDED) beyond limits.max_memory_per_handle.
ChunkWalk walk_chunks(const ByteSource& src, uint64_t begin, uint64_t end, ChunkOrder order, ChunkAlphabet alphabet, uint32_t max_chunks,
                      Budget& budget, const std::function<uint64_t(const std::array<char, 4>&, uint32_t)>& size_of = {});

// Deviation 3 of wav.md (owner, 2026-12-30), for WAV and AIFF: the size of a form that runs past the end of the file says nothing about the last
// bytes.  The offset of the ID3v1 tag in the last 128 bytes of `src`, where such a form (at `start`, `walk`: its chunks up to the end of the file)
// ends then; nullopt if there is none or a chunk that lies in the file whole claims the bytes.
std::optional<uint64_t> id3v1_of_cut_form(const ByteSource& src, uint64_t start, const ChunkWalk& walk);

bool valid_chunk_id(std::span<const std::byte, 4> id, ChunkAlphabet alphabet) noexcept;

// The sample rate of an AIFF COMM chunk (IEEE 754 80-bit extended, big endian), rounded to the nearest integer; nullopt for 0, negative,
// NaN, infinity, denormals, unnormals and values of 2^32 and above.
std::optional<uint32_t> ext80_sample_rate(std::span<const std::byte, 10> bytes);

}  // namespace ag4
