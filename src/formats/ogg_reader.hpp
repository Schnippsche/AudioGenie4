// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of Ogg (M2.6g): RFC 3533, RFC 7845, the Vorbis I specification and the FLAC and Speex Ogg mappings as digested in
// docs/formats/ogg-sources.md, as a pure function of a ByteSource and the ReaderOptions like read_flac.  It puts together the page layer (ogg_page) and
// the codec headers (ogg_headers); the tags are the Vorbis comment codec (tags/vorbis_comment) and the FLAC PICTURE codec (tags/flac_picture).  The rules
// are the owner's Decisions 1 to 6 of the plan docs/formats/ogg.md and its "Rules proposed from the sources":
//
// - The tags at the start (ID3v2, APE with a header) and at the end (APE, ID3v1, Lyrics3, never inside the first page) are read as for FLAC, with an
//   information: RFC 3533 has no place for them.  The first page must start behind the tags at the start; if it is not valid there, the next valid page
//   within limits.max_scan_without_structure bytes is taken (the bytes in front of it are a damaged region, a warning).
// - The analysis reads the head and the tail, never every page (Decision 3): the head is the pages from the first one on until every audio stream of the
//   first group (link) has its header packets (Vorbis 3, Opus 2, Speex 2, FLAC 1 + the count of the first packet, or up to the first audio frame or the
//   block with the last-metadata-block flag), or until a bos page that starts the next link; the tail is the last valid page in front of the tags at the end
//   (find_last_ogg_page, at most limits.max_scan_without_structure bytes).  The pages between are not read.
// - Every page that is used has its CRC checked (Decision 4); a page that is not valid is skipped by a search for the next valid page one byte on (libogg),
//   with a warning and a damaged layout node.  A sequence gap, a page behind the eos page, a bos page with a serial number in use, a page of a serial
//   number without a bos page, a continued flag with no packet open and a packet that is not continued: read on, with a warning.
// - Scope (Decision 1): Vorbis, Opus, FLAC and Speex streams are audio.  Every other logical stream is skipped with an information that names its serial
//   number and, where its first packet tells it, its codec.  An Opus stream whose OpusHead version has a major nibble above 0 is not read (Decision 6); a
//   stream whose identification header is cut, or does not end on its bos page, neither.  No audio stream in the first link: Failure(UnsupportedFormat).
// - The first audio stream (in the order of the bos pages) gives the properties and the tags; further audio streams of the group are named in an
//   information, their packets belong to the audio ranges.
// - The duration (Decisions 2 and 3): the granule of the last page of the file when that page belongs to the first audio stream (Opus: minus the
//   pre-skip), samples_exact false; a last page without the eos flag is a warning (the granule is taken); a granule of -1, a negative one, (Opus) one
//   below the pre-skip or one that gives more than kOggMaxDurationSeconds (D2): unknown, with a warning; a last page of another stream, or a second link seen in the head: unknown, with an information (the
//   file may be chained or multiplexed: walk_ogg sums the links).  The start granule is not looked at (it needs decoding).
// - The comment packet (Decision 5): Vorbis (with the framing bit), Opus (OpusTags, no framing bit; trailing data an information), FLAC (the first
//   VORBIS_COMMENT header packet), Speex (the second packet) is the VorbisComment tag of the first audio stream; a missing or clear framing bit is a
//   warning, the comment is read.  It is assembled across pages and read within limits.max_tag_size, held on the memory budget before it is allocated.
//   Its item ranges are file offsets: a range over several pages is the hull, and a picture value there gets AG4_TRANSFORM_OGG_PAGES (the page headers
//   are taken out when it is read).  FLAC's PICTURE header packets are FlacPictures tags, one per run of adjacent ones.
// - The properties (Decision 6): the codec; the channels; the speaker mask of the Vorbis channel order (Vorbis I 4.3.9; RFC 7845 family 0 and 1; FLAC as
//   native FLAC, with its WAVEFORMATEXTENSIBLE_CHANNEL_MASK field; Speex 1 or 2 channels); Opus: the rate 48000, the input rate and the output gain as
//   additional facts, the pre-skip as the encoder delay, version = the OpusHead version byte; FLAC: the bits; vbr false only for Vorbis with
//   nominal > 0 and min = max > 0 and Speex with its vbr field 0; the nominal bit rate from the Vorbis nominal or the Speex bitrate field, else the average
//   over the pages from the first to the last.
// - The layout: the pages that were read are nodes ("page", with "header" and the body: "comment packet", "picture packet", "packets", or "data" for a
//   stream that is not audio, opaque), at most 1024 of them, then "pages" for the rest; the pages that were not read are one "pages" node; damaged regions
//   are damaged nodes; the tags are their usual nodes.
// - The audio ranges of the analysis: from the first page to the end of the last valid page, not exact; compute_ogg_audio_ranges gives the exact ones.

#include "formats/ogg_headers.hpp"
#include "formats/ogg_page.hpp"
#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>
#include <vector>

namespace ag4 {

// The bound of a plausible duration (M2.6g Task 7, owner's decision D2): a last granule that gives more than this many seconds (about 31.7 years; a
// muxer that wrote 2^62 or 2^63 - 1) is no duration: the analysis reports it unknown with a warning, and the walk takes the link's duration as unknown.
inline constexpr uint64_t kOggMaxDurationSeconds = 1'000'000'000;

// An Ogg file.  Failure(UnsupportedFormat) without "OggS" behind the tags at the start (D7: junk in front is not searched), or without an audio stream
// of the four codecs in the first link; when the first page behind the tags is not valid (owner's decision D8): Failure(Truncated) if the file ends inside
// it, Failure(InvalidStructure) for another fault (checksum, version) when no valid page follows or no audio stream does; Failure(LimitExceeded) for header packets of an audio stream above
// limits.max_tag_size, more tags than limits.max_tags_per_file, more pictures than limits.max_pictures_per_file or more memory than
// limits.max_memory_per_handle; Failure(WorkBudgetExceeded) for more pages than limits.max_ogg_pages or more bytes searched than
// limits.max_scan_bytes_per_analysis.
FileModel read_ogg(const ByteSource& src, const ReaderOptions& options);

// What the analysis and the walk take a logical stream for, from the bos page that starts it: `audio` when it is a stream of the four codecs whose
// identification header is read; for FLAC the count of header packets its first packet gives (0: unknown).
struct OggStreamKind {
    OggCodec codec = OggCodec::Unknown;
    bool audio = false;
    uint32_t header_packets = 0;
};
OggStreamKind ogg_stream_kind(const ByteSource& src, const OggPage& bos);

// The duration of one link (a group of logical streams; chained links follow one another): that of its longest audio stream, by time.
struct OggLinkDuration {
    bool known = false;      // every audio stream of the link has a last granule that gives a duration
    uint64_t samples = 0;    // of the longest audio stream (Opus: the last granule minus its pre-skip)
    uint32_t rate = 0;       // its rate (Opus: 48000)
};

// What the walk over every page finds (Decision 3).
struct OggWalk {
    AudioRanges ranges;                  // exact: the page bodies of the audio streams without the comment packet (FLAC: without the metadata packets behind the first one and the count of them in it), in file order
    uint64_t pages = 0;                  // the valid pages
    uint32_t audio_streams = 0;
    std::vector<OggLinkDuration> links;  // the links with an audio stream, in file order
    bool duration_known() const noexcept;
    uint64_t duration_ms() const noexcept;   // the sum over the links of samples * 1000 / rate (each rounded down); 0 if not known
};

// Every page from the first page of a model read by read_ogg up to model.audio_ranges.limit, each with its CRC (a page that is not valid is passed by a
// search one byte on, as in the analysis).  The audio streams are those of read_ogg's rules; their comment packet is the second packet of a Vorbis
// (with the magic 0x03 "vorbis"), Opus (with "OpusTags") and Speex stream, and the first header packet of block type 4 of a FLAC stream (within the
// count of the first packet, else up to the first frame).  The ranges are one per page body or part of it, sorted by offset (packet boundaries are not
// marked: the digest is their concatenation).  The links are counted by the bos pages that follow a page that is no bos page; a link whose last
// granule gives more than kOggMaxDurationSeconds has an unknown duration (D2).
// What the walk finds and the analysis does not read (owner's decision D3) is in ranges.diagnostics, one warning per kind (path "walk"), each with the
// count, the bytes where they matter and the first five offsets: damaged regions (no page, a cut page, a checksum that does not match), page
// sequence gaps, pages behind the eos page of their stream, continued flags with no packet open, packets not continued, bos pages that start a link while
// a stream of the link before has no eos page, bos pages with the serial number of an open stream, pages of a serial number without a bos page, and
// links with an implausible duration.  A gap or a broken packet on the first page of a stream behind a damaged region is the consequence of the region
// and not counted again.  A serial number used again after the eos page of its stream (FFmpeg's concatenation, D1) is a second link,
// not a finding.
// Failure(WorkBudgetExceeded) beyond limits.max_ogg_pages or limits.max_scan_bytes_per_analysis searched bytes; Failure(LimitExceeded) beyond
// limits.max_memory_per_handle.
OggWalk walk_ogg(const ByteSource& src, const FileModel& model, const Limits& limits);

// walk_ogg's ranges with their diagnostics; model.audio_ranges if they are exact already.
AudioRanges compute_ogg_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits);

}  // namespace ag4
