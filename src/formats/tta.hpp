// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The header and the seek table of a TTA1 file (step 11), written from docs/formats/tta-sources.md; the rules G3 to G5 are those of
// docs/formats/tta.md.  Nothing here decodes audio.

#include "core/budget.hpp"
#include "io/source.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ag4 {

inline constexpr size_t kTtaHeaderSize = 22;
inline constexpr uint64_t kTtaMaxTable = uint64_t{16} * 1024 * 1024;   // a seek table above that (48 days of sound) is not read
inline constexpr uint16_t kTtaEncrypted = 2;                 // the audio format of a file with a password

struct TtaHeader {
    uint16_t format = 0;      // 1 plain, 2 encrypted
    uint16_t channels = 0;
    uint16_t bits = 0;
    uint32_t rate = 0;
    uint32_t samples = 0;     // per channel
    bool crc_ok = false;
};

// The CRC-32 of zlib; `crc` is the result for the bytes in front.
uint32_t crc32_of(std::span<const std::byte> data, uint32_t crc = 0) noexcept;

// The header from its first byte on.  Failure(UnsupportedFormat) for "TTA2" and for anything but "TTA1", Failure(Truncated) for less than 22 bytes.
TtaHeader parse_tta_header(std::span<const std::byte> data);

// The number of frames of 256 * rate / 245 samples, the last one shorter; 0 for no rate or no samples.
uint64_t tta_frame_count(uint32_t rate, uint32_t samples) noexcept;

enum class TtaTableState : uint8_t { Ok, None, WrongCrc, Cut, TooLarge };

struct TtaTable {
    TtaTableState state = TtaTableState::None;
    uint64_t begin = 0;                  // behind the header
    uint64_t end = 0;                    // behind its CRC, as the header has it (it may lie behind the end of the file)
    std::optional<uint64_t> frames_end;  // state Ok: the end of the last frame by the table; nothing past 2^64
};

// The seek table of the header at `start`, read in pieces: the sizes are summed up, not kept.
TtaTable read_tta_table(const ByteSource& src, uint64_t start, const TtaHeader& header, Budget& budget);

}  // namespace ag4
