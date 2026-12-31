// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The movie structure of the MP4 family (M2.6c, digest docs/formats/mp4-sources.md sections 3 and 4.1, plan Decisions 4-7 and 14): the leaf boxes of an
// already walked tree (mp4_box.hpp) read into values.  `mvhd`, `tkhd`, `mdhd` and `elst` in version 0 and 1, `hdlr` in both name forms, `tref`, `dref`,
// the entries of `stsd` (the ISO AudioSampleEntry and the QuickTime sound descriptions of version 0, 1 and 2 with their `wave`, `frma` and `chan`
// extensions), the sample tables (`stts`, `stsc`, `stsz` or `stz2`, `stco` or `co64`) with their cross-checks, and the location of the samples.
//
// This unit does not choose the track (Decision 4 is the reader's) and does not interpret codec configurations: `esds`, `dac3`, `dec3`, `dOps`, `dfLa`
// and `alac` stay byte ranges for src/formats/mp4_codec.  A pure function of a ByteSource: every size and offset from the file is checked in 64-bit
// arithmetic against the box and the file (L3); every walk over a table is bounded by the budget (L11).
//
// What does not fit the rules of the digest becomes an `Mp4Issue` (a diagnostic with its structure path and position); the values that were read are
// kept and nothing is guessed.  Problems that the box walk already reports (a box past its parent, a short sound entry, an unknown sound description
// version) are not repeated here: such a box is skipped.  A sample table with any inconsistency is `usable == false`: the samples are not located
// (Mp4SampleCursor reports Mp4SampleProblem::TableUnusable); the reader turns that into InvalidStructure for the digest.

#include "core/budget.hpp"
#include "core/limits.hpp"
#include "formats/mp4_box.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/range.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

// A finding about the movie structure; `path` is the structure path of the box ("moov/trak/mdia/mdhd"), `position` its offset in the file.
struct Mp4Issue {
    Severity severity = Severity::Warning;
    uint64_t position = 0;
    std::string path;
    std::string text;
};
using Mp4Issues = std::vector<Mp4Issue>;

void mp4_issue_diagnostics(const Mp4Issues& issues, Diagnostics& out);

// ---- languages (digest 3.4)

enum class Mp4LanguageKind : uint8_t {
    Iso,           // packed ISO 639-2/T: `code` holds the three letters (>= 0x400, the pad bit clear, every letter a-z)
    Macintosh,     // a Macintosh language code (below 0x400): `mac` holds it, mp4_mac_language_name its name
    Unspecified,   // 0x7FFF
    Invalid,       // >= 0x400 but not three letters a-z (a set pad bit, a letter outside 1..26)
};
struct Mp4Language {
    Mp4LanguageKind kind = Mp4LanguageKind::Unspecified;
    uint16_t raw = 0;
    std::string code;      // Iso: "jpn"
    uint16_t mac = 0;      // Macintosh: the code
};
// Packed ISO 639-2/T at >= 0x400 whatever the container, a Macintosh code below (QTFF "Language code values", digest 3.4 and question 5).
Mp4Language mp4_language(uint16_t raw) noexcept;
// The English name QTFF gives a Macintosh language code ("English" for 0); nullptr for a code the table does not define (86, 95-127, above 138).
const char* mp4_mac_language_name(uint16_t mac) noexcept;

// ---- the headers (digest 3.1, 3.2, 3.4, 3.7)

struct Mp4MovieHeader {
    uint8_t version = 0;
    uint64_t creation_time = 0;       // seconds since 1904-01-01
    uint64_t modification_time = 0;
    uint32_t timescale = 0;           // 0 is kept (and reported); the reader decides
    uint64_t duration = 0;            // movie timescale
    bool duration_unknown = false;    // all ones in the stored width (FFmpeg treats it as unknown)
    int32_t rate = 0;                 // 16.16
    int16_t volume = 0;               // 8.8
    uint32_t next_track_id = 0;
};

struct Mp4TrackHeader {
    uint8_t version = 0;
    uint32_t flags = 0;               // 0x1 enabled, 0x2 in movie, 0x4 in preview, 0x8 in poster
    bool enabled = false;
    uint64_t creation_time = 0;
    uint64_t modification_time = 0;
    uint32_t track_id = 0;
    uint64_t duration = 0;            // movie timescale
    bool duration_unknown = false;
    int16_t layer = 0;
    int16_t alternate_group = 0;
    int16_t volume = 0;               // 8.8
    int32_t width = 0;                // 16.16
    int32_t height = 0;               // 16.16
};

struct Mp4MediaHeader {
    uint8_t version = 0;
    uint64_t creation_time = 0;
    uint64_t modification_time = 0;
    uint32_t timescale = 0;
    uint64_t duration = 0;            // media timescale
    bool duration_unknown = false;
    uint16_t language_raw = 0;
    Mp4Language language;
    uint16_t quality = 0;
};

enum class Mp4NameForm : uint8_t { Empty, Counted, NulTerminated };

struct Mp4Handler {
    uint32_t component_type = 0;      // QuickTime: 'mhlr' or 'dhlr'; ISO: the `pre_defined` field (0)
    uint32_t handler_type = 0;        // `soun`, `vide`, `text`, `sbtl`, `subt`, `meta`, `mdir`, ...
    uint32_t manufacturer = 0;
    uint32_t component_flags = 0, component_flags_mask = 0;   // QuickTime (the ISO reserved words: 0)
    Mp4NameForm name_form = Mp4NameForm::Empty;
    std::string name;                 // the bytes of the name as stored (UTF-8 for ISO; whatever the writer used for a counted name)
};

struct Mp4Edit {
    uint64_t segment_duration = 0;    // movie timescale
    int64_t media_time = 0;           // media timescale; -1 = an empty edit
    int32_t media_rate = 0;           // 16.16
    bool empty() const noexcept { return media_time == -1; }
};
struct Mp4EditList {
    uint8_t version = 0;
    uint32_t declared_entries = 0;    // entry_count as stored
    std::vector<Mp4Edit> edits;       // the whole entries that fit the box, at most declared_entries
};

struct Mp4TrackReference {
    uint32_t type = 0;                // `chap`, `sync`, ...
    std::vector<uint32_t> track_ids;  // as stored (0 = no reference)
};

enum class Mp4DataLocation : uint8_t { ThisFile, External, Unknown };

struct Mp4DataRef {
    uint32_t type = 0;                // `url `, `urn `, `alis`, `rsrc`
    uint32_t flags = 0;
    bool self = false;                // flag 0x000001: the data are in the file of the `moov` (digest 3.5)
    bool elsewhere = false;           // no such flag, and the entry names something: an entry without a name leaves the data in this file, as every program reads it
    std::string location;             // `url `: the URL; `urn `: the name; empty without one
};

// ---- the sample descriptions (digest 4.1)

// The channel layout atom `chan` (full box, Core Audio's AudioChannelLayout without the descriptions).
struct Mp4ChannelLayout {
    uint32_t layout_tag = 0;
    uint32_t bitmap = 0;
    uint32_t description_count = 0;
};

enum class Mp4EntryLayout : uint8_t {
    Iso,            // the 36-byte AudioSampleEntry (also QuickTime version 0)
    QuickTimeV1,    // 16 more bytes
    QuickTimeV2,    // sizeOfStructOnly, float64 rate, `lpcm` fields
};

struct Mp4SampleEntry {
    uint32_t format = 0;              // the 4CC of the entry
    ByteRange range;                  // the whole entry box
    uint16_t data_reference_index = 0;
    bool audio = false;               // the fields below are valid (handler `soun`, the entry was parsed)

    // The AudioSampleEntry / QuickTime sound description fields.
    Mp4EntryLayout layout = Mp4EntryLayout::Iso;
    uint16_t version = 0;             // as stored (ISO entry_version; QuickTime 0, 1, 2)
    uint16_t revision = 0;
    uint32_t vendor = 0;
    uint16_t channels = 0;
    uint16_t sample_size = 0;         // bits
    int16_t compression_id = 0;       // -2 (0xFFFE): one compressed frame per sample (QuickTime v1)
    uint16_t packet_size = 0;
    uint32_t sample_rate_16_16 = 0;   // as stored; the integer part has 16 bits
    double sample_rate = 0;           // v0/v1/ISO: the 16.16 value; v2: the float64 audioSampleRate
    // QuickTime v1
    uint32_t samples_per_packet = 0, bytes_per_packet = 0, bytes_per_frame = 0, bytes_per_sample = 0;
    // QuickTime v2
    uint32_t size_of_struct_only = 0;
    uint32_t v2_channels = 0;         // numAudioChannels
    uint32_t const_bits_per_channel = 0;
    uint32_t format_flags = 0;        // `lpcm`: 0x1 float, 0x2 big endian, 0x4 signed integer, 0x8 packed, 0x10 aligned high, 0x20 non-interleaved, 0x40 non-mixable
    uint32_t const_bytes_per_audio_packet = 0;
    uint32_t const_lpcm_frames_per_audio_packet = 0;

    // The extension boxes, directly below the entry or below its `wave` (the first of each); the payload ranges (full boxes include version and
    // flags): the codec configurations are read by src/formats/mp4_codec.
    std::optional<ByteRange> esds, dac3, dec3, dops, dfla, alac;
    std::optional<uint32_t> wave_format;    // `wave`/`frma`: the original format
    std::optional<uint32_t> sinf_format;    // `sinf`/`frma`: the format before encryption (`enca`)
    std::optional<Mp4ChannelLayout> chan;
    bool has_wave = false;
    bool wave_terminated = false;           // the terminator atom (type 0) ends the `wave`
};

// ---- the sample tables (digest 3.6)

struct Mp4SampleTable {
    // The payloads of the tables found (empty ranges: absent); the entry arrays start behind the counts.
    ByteRange stts, stsc, stsz, stco;
    uint32_t stts_entries = 0;
    uint32_t stsc_entries = 0;
    uint32_t chunk_count = 0;           // the entries of stco / co64
    uint32_t constant_size = 0;         // stsz: every sample has this size (0: a table follows)
    uint8_t size_field_bits = 0;        // 32 (stsz table; stz2 of the undefined field size 32, Decision 6 of 2026-10-15), 4, 8 or 16 (stz2); 0: constant size
    bool offsets_64 = false;            // co64
    // The sample count each table gives (valid when the table was read completely).
    uint64_t stts_samples = 0, stsc_samples = 0, stsz_samples = 0;
    uint64_t sample_count = 0;          // the agreed count (when usable)
    uint64_t duration = 0;              // the sum of the stts deltas, media timescale
    bool usable = false;                // all four tables present, complete and consistent
};

// ---- track and movie

struct Mp4Track {
    ByteRange range;                                // the trak box
    std::optional<Mp4TrackHeader> header;
    std::optional<Mp4MediaHeader> media;
    std::optional<Mp4Handler> handler;
    std::optional<Mp4EditList> edit_list;
    std::vector<Mp4TrackReference> references;
    bool has_dref = false;
    std::vector<Mp4DataRef> data_refs;
    std::vector<Mp4SampleEntry> entries;            // all stsd entries (audio fields only for `soun` tracks)
    Mp4SampleTable table;
    Mp4Issues issues;

    uint32_t track_id() const noexcept { return header ? header->track_id : 0; }
    bool enabled() const noexcept { return header && header->enabled; }
    bool is_audio() const noexcept { return handler && handler->handler_type == mp4_type("soun"); }
    // Where the data of the samples are, over all sample entries: External if any entry refers to a `dref` entry that names another file, Unknown
    // if there is no `dref` or an entry refers outside it (and none is external), else ThisFile.  Decision 14 / digest question on a missing `dref`.
    Mp4DataLocation data_location() const noexcept;
};

struct Mp4Movie {
    std::optional<Mp4MovieHeader> header;
    std::vector<Mp4Track> tracks;                   // in file order
    Mp4Issues issues;                               // the movie's own; the tracks have theirs
};

// ---- the readers of single boxes (each reports into `issues`, with `path` as structure path; nullopt: absent, too short or an unknown version)

std::optional<Mp4MovieHeader> read_mvhd(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues);
std::optional<Mp4TrackHeader> read_tkhd(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues);
std::optional<Mp4MediaHeader> read_mdhd(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues);
std::optional<Mp4EditList> read_elst(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues);
// `quicktime`: the file has the brand `qt  `; only then, and only when component_type is 'mhlr' or 'dhlr', is the name a counted (Pascal) string.
// Else the ISO shape: the name is NUL-terminated.
std::optional<Mp4Handler> read_hdlr(const ByteSource& src, const Mp4Box& box, bool quicktime, const std::string& path, Mp4Issues& issues);
std::vector<Mp4TrackReference> read_tref(const ByteSource& src, const Mp4Box& tref, const std::string& path, Mp4Issues& issues);
// The entries of a walked `dref` (its children); a declared entry count that differs from the entries found is reported.
std::vector<Mp4DataRef> read_dref(const ByteSource& src, const Mp4Box& dref, const std::string& path, Mp4Issues& issues);
// The entries of a walked `stsd`.  `soun`: the audio fields and the extension boxes of each entry are read as well.  The layout of an entry (ISO or
// QuickTime version 1 or 2) is the one the walk used: it is read from where the children of the entry start.
std::vector<Mp4SampleEntry> read_stsd(const ByteSource& src, const Mp4Box& stsd, bool soun, const std::string& path, Mp4Issues& issues);
// The tables below a walked `stbl`; `stsd_entries` is the entry count of the `stsd` (the bound of the sample description ids of `stsc`).  The walk over
// `stts` and `stsc` charges one unit per entry to budget.mp4_sample_ranges (Failure(AG4_WORK_BUDGET_EXCEEDED) beyond the limit).
Mp4SampleTable read_sample_table(const ByteSource& src, const Mp4Box& stbl, size_t stsd_entries, Budget& budget, const std::string& path, Mp4Issues& issues);

// ---- the movie

// `moov` (walked) and the brand: the tracks with everything above.  Tracks that are not `trak` boxes without problems are skipped.  The `moov` may be
// the one of a fragmented file (empty tables).  Throws only the Failures of the budget.  Each track is charged to budget.memory (mp4_track_memory)
// when it has been read, the issues of the movie with mp4_issues_memory: Failure(AG4_LIMIT_EXCEEDED) beyond limits.max_memory_per_handle.
Mp4Movie read_mp4_movie(const ByteSource& src, const Mp4Box& moov, bool quicktime, Budget& budget);
// One `trak` (walked).  `path` is the structure path of the box ("moov/trak").  Charges mp4_track_memory of the result to budget.memory.
Mp4Track read_mp4_track(const ByteSource& src, const Mp4Box& trak, bool quicktime, Budget& budget, const std::string& path = "moov/trak");

// The memory estimates for budget.memory (memory_bytes): the issues from index `from` on (each with its path and text), and a track with its issues,
// handler name, edits, references, data references and sample entries.
uint64_t mp4_issues_memory(const Mp4Issues& issues, size_t from = 0);
uint64_t mp4_track_memory(const Mp4Track& t);

// ---- locating the samples

struct Mp4Sample {
    uint64_t offset = 0;        // absolute in the file
    uint32_t size = 0;
    uint32_t duration = 0;      // media timescale (stts)
    uint32_t chunk = 0;         // 1-based
    uint32_t description = 0;   // the sample description id of the stsc run (1-based)
};

enum class Mp4SampleProblem : uint8_t {
    None = 0,
    TableUnusable,    // the table has inconsistencies (see its issues)
    TableTruncated,   // the source did not deliver bytes of a table that the box said it had
    OffsetOverflow,   // chunk offset plus the sizes before the sample, plus the size, does not fit 64 bits
    PastFile,         // the sample (or its chunk offset) lies outside the file
    // Fragments (mp4_fragments.hpp):
    MissingDefault,   // a duration or size that neither the run, the `tfhd` nor the `trex` gives
    RunInconsistent,  // a run that cannot be used (unknown version, its box too short for its sample count) or whose base offset is unknown
};

// The samples of a track in sample order, one by one, in constant memory.  Each sample is charged to budget.mp4_sample_ranges (the call throws
// Failure(AG4_WORK_BUDGET_EXCEEDED) beyond the limit).  next() returns false at the end (problem() == None) or at the first sample that cannot be
// located (problem() says why; the earlier samples were valid).  The samples are checked inside [0, src.size()): offset + size in 64-bit checked
// arithmetic.  The cursor refers to `src`, `table` and `budget`, which must outlive it.
class Mp4SampleCursor {
public:
    Mp4SampleCursor(const ByteSource& src, const Mp4SampleTable& table, Budget& budget);
    ~Mp4SampleCursor();
    Mp4SampleCursor(const Mp4SampleCursor&) = delete;
    Mp4SampleCursor& operator=(const Mp4SampleCursor&) = delete;

    bool next(Mp4Sample& out);
    // After next(): the samples behind it in the same chunk as far as the size table is in memory (32-bit sizes); returns the sum of their sizes.
    // Stops in front of a sample that next() would refuse.
    uint64_t rest_of_chunk(uint32_t first_size, uint64_t& samples, bool& sizes_differ);
    Mp4SampleProblem problem() const noexcept { return problem_; }
    uint64_t index() const noexcept { return index_; }   // samples delivered so far

private:
    class Impl;
    const ByteSource& src_;
    const Mp4SampleTable& table_;
    Budget& budget_;
    Mp4SampleProblem problem_ = Mp4SampleProblem::None;
    uint64_t index_ = 0;
    std::unique_ptr<Impl> impl_;
};

struct Mp4SampleList {
    std::vector<Mp4Sample> samples;
    Mp4SampleProblem problem = Mp4SampleProblem::None;
    bool complete = false;      // all sample_count samples are in the list
};
// The first `max_samples` samples (memory: 24 bytes each); `complete` is false when the list was cut or a problem ended it.
Mp4SampleList locate_samples(const ByteSource& src, const Mp4SampleTable& table, Budget& budget, uint64_t max_samples = UINT64_MAX);

const char* mp4_sample_problem_text(Mp4SampleProblem problem) noexcept;

}  // namespace ag4
