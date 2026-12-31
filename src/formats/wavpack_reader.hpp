// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of WavPack (M2.6f): the author's block format and the reference library as digested in docs/formats/wavpack-sources.md, as a pure function of a
// ByteSource and the ReaderOptions like read_ape_audio.  The rules it follows are those of the plan for M2.6f ("Decisions" 1 to 6, "Decided: the sample rate
// of DSD files", "Rules proposed from the sources"):
// - the tags at the start (ID3v2, APE with a header) as for the other containers; then "wvpk" must follow, else (extension "wv" only, as the probe) a block
//   is searched for within limits.max_scan_without_structure bytes; the bytes skipped are junk, a warning;
// - the first block's version must be 0x402..0x410 (Decision 1), else UnsupportedFormat;
// - the tags at the end (APEv2/APEv1, ID3v1, Lyrics3) behind the header of the first block;
// - the blocks are walked from the first one up to the first block with audio (a hop of ckSize + 8; the blocks without audio in front of it are metadata);
//   only that block's sub-blocks are read; the blocks behind it are never read (Decision 2: no sum over the blocks);
// - the format of the first audio block: the rate (the table, or 0x27 for index 15; a DSD file keeps it and states the multiplier 1 << shift of 0x0e as
//   rate_multiplier), the channels (the mono flag for a single-block sequence, 0x0d for a sequence of several blocks; Decision 3), the bits (bytes x 8, 32 for
//   floating point, 0 for DSD), the duration from total_samples (Decision 2, not exact), profile 1 lossless / 2 hybrid plus 0x10 float and 0x20 DSD;
// - a correction file (the first audio block carries the wvc bitstream 0x0b and no wv bitstream 0x0a) is UnsupportedFormat (Decision 6);
// - the audio range of concept 8: from the first block to the first tag at the end, exact;
// - a layout that accounts for every byte; sizes that run past the region are clamped there and reported (L3).

#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>
#include <optional>
#include <span>

namespace ag4 {

// The extension of the WavPack scan behind junk: "wv", in any case, with or without a leading dot ("wvc", the correction file, is not one).
bool wavpack_extension(std::string_view hint);

// The first position at or behind `from`, within `max_scan` bytes, where "wvpk" starts a block header with ckSize >= 24 and a version of 0x402..0x410
// (the probe and the reader search alike).
std::optional<uint64_t> find_wavpack_block(const ByteSource& src, uint64_t from, uint64_t max_scan);

// The sub-blocks of the first block of a correction file (.wvc): the payload (as far as it is given) holds the wvc bitstream 0x0b and no wv bitstream 0x0a.
// A payload cut inside a sub-block is judged by the sub-blocks in front of the cut.
bool wavpack_correction_payload(std::span<const std::byte> payload);

// A WavPack file.  Failure(UnsupportedFormat) without a block within limits.max_scan_without_structure bytes behind the tags at the start (with extension
// "wv"; directly behind them otherwise), for a first block whose version is outside 0x402..0x410, or for a correction file; Failure(Truncated) or
// Failure(InvalidStructure) where the header of the first block is cut or its ckSize is below 24; Failure(LimitExceeded) for more tags than
// limits.max_tags_per_file, more pictures than limits.max_pictures_per_file or more memory than limits.max_memory_per_handle.
FileModel read_wavpack(const ByteSource& src, const ReaderOptions& options);

// Where the reader starts its search for the tags at the end, for the check of a planned file (check_tags_at_end): behind the header of the first block, which
// stands at `audio_start` of `file`.
uint64_t wavpack_tag_scan_start(const ByteSource& file, uint64_t audio_start);

}  // namespace ag4
