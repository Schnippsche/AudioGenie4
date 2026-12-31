// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The pages of an Ogg file whose comment packet changes (step 9, plan docs/formats/ogg-write.md, G1 to G7).  Only the pages that hold
// the comment packet are built again; every other byte is copied.  What else stands on these pages (the setup packet of Vorbis, or a part of it) belongs to the
// audio ranges and is copied too: it follows the comment on its last page when that has room for it, else it gets a page of its own.  When the number of these
// pages changes, every later valid page of the same stream (up to a bos page with its serial number) gets a new sequence number and checksum.

#include "config/values.hpp"
#include "core/limits.hpp"
#include "formats/ogg_headers.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "write/plan.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace ag4 {

// The comment packet of the first audio stream, whole, as the reader takes it.  Failure(Unsupported) as for lay_out_ogg.
struct OggCommentBytes {
    OggCodec codec = OggCodec::Unknown;
    std::vector<std::byte> packet;
};
OggCommentBytes read_ogg_comment(const ByteSource& src, const FileModel& model, const Limits& limits);

struct OggSteps {
    std::vector<Step> steps;   // from the first page of the model up to audio_ranges.limit (the tags at the end, or the end of the file)
    bool in_place = false;     // every page keeps its place and its length
};

// `payload`: the vendor, the field count and the fields; the layout puts the frame of the codec around them, and the room or the kept data behind them (G5 to
// G7).  In place when the new packet, filled up with at most MaxPadding zero bytes, is as long as the old one (Vorbis, Opus, Speex; for FLAC an equal length
// only) and the strategy is not AlwaysRebuild; else with AG4_OPT_PADDING_OPUS_TAGS bytes of room.
// Failure(Unsupported): the comment packet of the first audio stream is not there or not whole, or InPlaceOnly and no in-place layout.
OggSteps lay_out_ogg(const ByteSource& src, const FileModel& model, const std::vector<std::byte>& payload, const ConfigValues& config);

// The metadata packets of a FLAC stream in Ogg behind its first packet, each one a metadata block (RFC 9639 8.1), as the reader counts them: as many as the
// first packet says, or up to the one with the flag of the last block where it says 0; a frame ends them in any case.
struct OggFlacPacket {
    std::vector<std::byte> bytes;
    std::vector<ByteRange> pieces;   // where they stand in the file
};
// Failure(Unsupported): a page between them is missing or damaged, or there is none.
std::vector<OggFlacPacket> read_ogg_flac_metadata(const ByteSource& src, const FileModel& model, const Limits& limits);

// A metadata packet.  Failure(LimitExceeded) for a payload above 24 bits.
std::vector<std::byte> ogg_flac_packet(uint8_t type, const std::vector<std::byte>& payload);

// `packets` in the place of all metadata packets: the last one, and only that one, gets the flag of the last block, and the count in the first packet follows (0,
// unknown, stays).  Always a rebuild; Failure(Unsupported) for InPlaceOnly and for no packet at all, Failure(LimitExceeded) for a count above 16 bits.
OggSteps lay_out_ogg_flac(const ByteSource& src, const FileModel& model, std::vector<std::vector<std::byte>> packets, const ConfigValues& config);

}  // namespace ag4
