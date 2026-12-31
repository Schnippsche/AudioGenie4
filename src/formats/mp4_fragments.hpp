// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The fragments of the MP4 family (M2.6c, digest docs/formats/mp4-sources.md section 8, plan Decision 8): `mvex` with `mehd` and `trex` in the movie;
// `moof` with `mfhd`, `traf`, `tfhd`, `tfdt` and `trun`; `sidx`; `mfra` with `tfra` and `mfro`; and the location of the samples of one track in all
// fragments.  Only `sidx` and `tfdt` have free primary texts (3GPP TS 26.244); the other layouts are the de facto ones of the digest ([D]).
//
// Use (the reader of Task 8): walk the file with walk_boxes, give the top level boxes and the track IDs of the movie to read_fragments (one call), then
// ask locate_fragment_samples (or an Mp4FragmentCursor) for the track the reader chose.  This unit does not choose the track and does not interpret
// codec configurations.  A pure function of a ByteSource: every size and offset from the file is checked in 64-bit arithmetic against its box and the
// file (L3); every walk is bounded (L11): the samples are charged to budget.mp4_sample_ranges, one unit each.
//
// The base data offset of a run (digest 8, tfhd):
//   1. flag 0x000001 (base-data-offset-present): the explicit u64 (it wins when 0x020000 is set as well: an Info issue);
//   2. else flag 0x020000 (default-base-is-moof): the first byte of the enclosing `moof`;
//   3. else (neither flag, the "implicit" rule of ISO 14496-12 and FFmpeg): per moof, the first byte of the `moof` for its first traf, and for each
//      later traf of the same moof the end of the data of the previous run (of whichever traf) in that moof.  Nothing carries over from one moof to the next.
// The first byte of the data of a run is the base plus the signed `data_offset` when the run has one, else the end of the previous run of the same
// traf, else (the first run of a traf) the base.
//
// Defaults of a sample (digest 8): the value in the `trun`, else the `tfhd` default, else the `trex` default of the track in `mvex`; if none exists
// the samples cannot be located (Mp4SampleProblem::MissingDefault).  `first_sample_flags` replace the flags of the first sample of a run.
//
// What does not fit becomes an `Mp4Issue` (mp4_movie.hpp) and the structure that is wrong is not used: a run whose box is too short for its sample
// count is "not usable" and ends the samples of its track with Mp4SampleProblem::RunInconsistent; a `traf` without a readable `tfhd` belongs to no
// track.  The samples must lie inside the file (Mp4SampleProblem::PastFile); a sample outside every `mdat` counts (Decision 17 of 2026-10-15: the
// reader warns, as for the sample tables).

#include "core/budget.hpp"
#include "core/limits.hpp"
#include "formats/mp4_box.hpp"
#include "formats/mp4_movie.hpp"
#include "io/source.hpp"
#include "model/range.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

// ---- the movie extends box (digest 8: mvex, mehd, trex)

struct Mp4Trex {
    uint32_t track_id = 0;
    uint32_t default_sample_description_index = 0;
    uint32_t default_sample_duration = 0;
    uint32_t default_sample_size = 0;
    uint32_t default_sample_flags = 0;
};

struct Mp4Mvex {
    bool has_mehd = false;
    uint8_t mehd_version = 0;
    uint64_t fragment_duration = 0;     // `mehd`: movie timescale, the whole file including the fragments
    std::vector<Mp4Trex> trex;          // in file order
    const Mp4Trex* find_trex(uint32_t track_id) const noexcept;
};

// A walked `mvex`.  `mehd` of an unknown version or too short, and a `trex` too short, are reported and skipped.
Mp4Mvex read_mvex(const ByteSource& src, const Mp4Box& mvex, const std::string& path, Mp4Issues& issues);

// ---- the movie fragment (moof, mfhd, traf, tfhd, tfdt, trun)

constexpr uint32_t kTfhdBaseDataOffset = 0x000001;
constexpr uint32_t kTfhdSampleDescriptionIndex = 0x000002;
constexpr uint32_t kTfhdDefaultSampleDuration = 0x000008;
constexpr uint32_t kTfhdDefaultSampleSize = 0x000010;
constexpr uint32_t kTfhdDefaultSampleFlags = 0x000020;
constexpr uint32_t kTfhdDurationIsEmpty = 0x010000;
constexpr uint32_t kTfhdDefaultBaseIsMoof = 0x020000;

constexpr uint32_t kTrunDataOffset = 0x000001;
constexpr uint32_t kTrunFirstSampleFlags = 0x000004;
constexpr uint32_t kTrunSampleDuration = 0x000100;
constexpr uint32_t kTrunSampleSize = 0x000200;
constexpr uint32_t kTrunSampleFlags = 0x000400;
constexpr uint32_t kTrunSampleCompositionOffset = 0x000800;

struct Mp4TrackFragmentHeader {
    uint32_t flags = 0;
    uint32_t track_id = 0;
    std::optional<uint64_t> base_data_offset;
    std::optional<uint32_t> sample_description_index;
    std::optional<uint32_t> default_sample_duration;
    std::optional<uint32_t> default_sample_size;
    std::optional<uint32_t> default_sample_flags;
    bool duration_is_empty = false;     // 0x010000
    bool default_base_is_moof = false;  // 0x020000
};

struct Mp4TrackRun {
    ByteRange range;                    // the `trun` box
    uint8_t version = 0;
    uint32_t flags = 0;
    uint32_t sample_count = 0;
    std::optional<int32_t> data_offset;
    std::optional<uint32_t> first_sample_flags;
    uint32_t entry_size = 0;            // bytes per sample in `entries`: 4 per per-sample field present
    ByteRange entries;                  // the per-sample fields behind the header of the run
    bool usable = false;                // version known, header complete, the entries hold sample_count samples
};

struct Mp4TrackFragment {
    ByteRange range;                    // the `traf` box
    std::optional<Mp4TrackFragmentHeader> header;   // absent: no readable `tfhd`; the traf belongs to no track
    std::optional<uint64_t> base_media_decode_time; // `tfdt`
    std::vector<Mp4TrackRun> runs;      // in file order
    uint32_t track_id() const noexcept { return header ? header->track_id : 0; }
};

struct Mp4MovieFragment {
    ByteRange range;                    // the `moof` box
    bool has_mfhd = false;
    uint32_t sequence_number = 0;
    std::vector<Mp4TrackFragment> trafs;
};

// A walked `moof` (its children are walked).  `path` is its structure path ("moof").
Mp4MovieFragment read_moof(const ByteSource& src, const Mp4Box& moof, const std::string& path, Mp4Issues& issues);
std::optional<Mp4TrackFragmentHeader> read_tfhd(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues);
std::optional<uint64_t> read_tfdt(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues);
// The header of a run (the per-sample fields are read when the samples are located).  Always returns a run; `usable` says whether it can be used.
Mp4TrackRun read_trun(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues);

// ---- the segment index (3GPP TS 26.244 13.4)

struct Mp4SidxReference {
    bool points_to_sidx = false;        // reference_type 1 (FFmpeg refuses it)
    uint32_t referenced_size = 0;       // 31 bits
    uint32_t subsegment_duration = 0;   // the timescale of the `sidx`
    bool starts_with_sap = false;
    uint8_t sap_type = 0;               // 3 bits
    uint32_t sap_delta_time = 0;        // 28 bits
    uint64_t offset = 0;                // absolute: anchor + first_offset + the sizes before it; valid when offset_ok
    bool offset_ok = false;
};

struct Mp4Sidx {
    ByteRange range;
    uint8_t version = 0;
    uint32_t reference_id = 0;
    uint32_t timescale = 0;
    uint64_t earliest_presentation_time = 0;
    uint64_t first_offset = 0;
    uint64_t anchor = 0;                // the first byte after the `sidx` box
    uint16_t declared_references = 0;
    std::vector<Mp4SidxReference> references;   // the whole references that fit the box, at most declared_references
};

std::optional<Mp4Sidx> read_sidx(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues);

// ---- the fragment random access box (digest 8: mfra, tfra, mfro)

struct Mp4TfraEntry {
    uint64_t time = 0;
    uint64_t moof_offset = 0;
    uint32_t traf_number = 0, trun_number = 0, sample_number = 0;
};

struct Mp4Tfra {
    uint8_t version = 0;
    uint32_t track_id = 0;
    uint8_t length_size_of_traf_num = 0, length_size_of_trun_num = 0, length_size_of_sample_num = 0;   // the stored 2 bit values; the field is that + 1 bytes
    uint32_t declared_entries = 0;
    std::vector<Mp4TfraEntry> entries;  // the whole entries that fit the box, at most declared_entries
};

struct Mp4Mfra {
    ByteRange range;
    std::vector<Mp4Tfra> tfra;
    bool has_mfro = false;
    uint32_t mfro_size = 0;             // as stored
    bool mfro_consistent = false;       // mfro is the last child, its size is the size of the `mfra`, and the `mfra` ends at the end of the file
};

// A walked `mfra`.  The entries of the `tfra` boxes are charged to budget.mp4_sample_ranges and their memory to budget.memory.
Mp4Mfra read_mfra(const ByteSource& src, const Mp4Box& mfra, const std::string& path, Mp4Issues& issues, Budget& budget);

// ---- all fragments of a file

struct Mp4Fragments {
    bool fragmented = false;                    // `moov` has an `mvex`
    std::optional<Mp4Mvex> mvex;                // of the first `moov`
    std::vector<Mp4MovieFragment> moofs;        // top level, in file order
    std::vector<ByteRange> mdats;               // the payloads of the top level `mdat` boxes (clamped, as the walk gives them), in file order
    std::vector<Mp4Sidx> sidx;                  // top level
    std::optional<Mp4Mfra> mfra;                // top level (the first)
    bool uses_implicit_base = false;            // some traf has neither base flag
    Mp4Issues issues;
};

// The fragment boxes of a walked top level.  `movie_track_ids`: the track IDs of the movie (a `traf` of another track is reported; empty: not
// checked).  Issues: a `moof` without `mvex` in `moov`; no `trex` for a track with fragments; a `traf` for an unknown track; sequence numbers that do
// not increase; a `tfra` entry that does not point at a `moof`; everything the readers of the single boxes report.  Throws only budget Failures.
// What it keeps (the mdat ranges, mvex, the moof with their traf and runs, sidx, mfra, the issues) is charged to budget.memory (memory_bytes):
// Failure(AG4_LIMIT_EXCEEDED) beyond limits.max_memory_per_handle.
Mp4Fragments read_fragments(const ByteSource& src, const std::vector<Mp4Box>& top_level, const std::vector<uint32_t>& movie_track_ids, Budget& budget);

// ---- locating the samples

// What the cursor knows besides the Mp4Sample about the sample it delivered last.
struct Mp4FragmentSampleInfo {
    uint32_t sample_flags = 0;          // per-sample flags, else first_sample_flags (first sample of a run), else the tfhd default, else the trex default
    bool sample_flags_known = false;    // false: none of them exists
    int64_t composition_offset = 0;     // 0 without the field (unsigned in version 0, signed in version 1)
    uint32_t run_index = 0;             // 0-based, in the traf
    uint32_t traf_index = 0;            // 0-based, in the moof
    bool first_in_run = false;
};

// The samples of one track in file order (the order of moof, traf, run, sample), one by one, in constant memory.  Mp4Sample: offset absolute in the
// file, size, duration (media timescale), `chunk` = the 1-based index of the `moof` in file order, `description` = the sample description index of the
// `tfhd`, else of the `trex`, else 0.  Each sample is charged to budget.mp4_sample_ranges (Failure(AG4_WORK_BUDGET_EXCEEDED) beyond the limit).
// next() returns false at the end (problem() == None) or at the first sample that cannot be located (problem() says why; the earlier samples were valid).
// The cursor refers to `src`, `fragments` and `budget`, which must outlive it.
class Mp4FragmentCursor {
public:
    Mp4FragmentCursor(const ByteSource& src, const Mp4Fragments& fragments, uint32_t track_id, Budget& budget);
    ~Mp4FragmentCursor();
    Mp4FragmentCursor(const Mp4FragmentCursor&) = delete;
    Mp4FragmentCursor& operator=(const Mp4FragmentCursor&) = delete;

    bool next(Mp4Sample& out);
    Mp4SampleProblem problem() const noexcept { return problem_; }
    uint64_t index() const noexcept { return index_; }              // samples delivered so far
    const Mp4FragmentSampleInfo& info() const noexcept { return info_; }

private:
    class Impl;
    const ByteSource& src_;
    const Mp4Fragments& fragments_;
    uint32_t track_id_;
    Budget& budget_;
    Mp4SampleProblem problem_ = Mp4SampleProblem::None;
    uint64_t index_ = 0;
    Mp4FragmentSampleInfo info_;
    std::unique_ptr<Impl> impl_;
};

// The first `max_samples` samples of the track (memory: 24 bytes each); `complete` is true when the list holds every sample of the track and no problem
// ended it.  A track without a traf has no samples: an empty complete list.
Mp4SampleList locate_fragment_samples(const ByteSource& src, const Mp4Fragments& fragments, uint32_t track_id, Budget& budget,
                                      uint64_t max_samples = UINT64_MAX);

}  // namespace ag4
