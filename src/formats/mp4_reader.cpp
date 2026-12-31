// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mp4_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/container_tags.hpp"
#include "formats/mp4_box.hpp"
#include "formats/mp4_codec.hpp"
#include "formats/mp4_fragments.hpp"
#include "formats/mp4_movie.hpp"
#include "io/block_cache.hpp"
#include "tags/mp4_chapters.hpp"
#include "tags/mp4_meta.hpp"
#include "tags/mp4_udta.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr uint32_t kFtyp = mp4_type("ftyp");
constexpr uint32_t kMoov = mp4_type("moov");
constexpr uint32_t kMdat = mp4_type("mdat");
constexpr uint32_t kMeta = mp4_type("meta");
constexpr uint32_t kUdta = mp4_type("udta");
constexpr uint32_t kHdlr = mp4_type("hdlr");
constexpr uint32_t kIlst = mp4_type("ilst");
constexpr uint32_t kKeys = mp4_type("keys");
constexpr uint32_t kId32 = mp4_type("ID32");
constexpr uint32_t kChpl = mp4_type("chpl");
constexpr uint32_t kTrak = mp4_type("trak");
constexpr uint32_t kMdia = mp4_type("mdia");
constexpr uint32_t kCmov = mp4_type("cmov");
constexpr uint32_t kRmra = mp4_type("rmra");
constexpr uint32_t kChap = mp4_type("chap");
constexpr uint32_t kText = mp4_type("text");
constexpr uint32_t kSbtl = mp4_type("sbtl");
constexpr uint32_t kMdir = mp4_type("mdir");
constexpr uint32_t kMdta = mp4_type("mdta");

constexpr size_t kWindow = 4096;
constexpr std::string_view kSmpbKey = "----:com.apple.iTunes:iTunSMPB";

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }
uint32_t rd32(const std::byte* p) noexcept { return (u8(p[0]) << 24) | (u8(p[1]) << 16) | (u8(p[2]) << 8) | u8(p[3]); }
uint64_t rd64(const std::byte* p) noexcept { return (static_cast<uint64_t>(rd32(p)) << 32) | rd32(p + 4); }

// Bytes of a table payload, read in windows.
class Window {
public:
    Window(const ByteSource& src, ByteRange range) noexcept : src_(src), range_(range) {}
    const std::byte* get(uint64_t rel, size_t n) {
        if (rel > range_.length || range_.length - rel < n) return nullptr;
        const uint64_t abs = range_.offset + rel;
        if (!have_ || abs < chunk_.offset || abs + n > chunk_.end()) {
            chunk_ = read_chunk(src_, abs, static_cast<size_t>(std::min<uint64_t>(range_.length - rel, kWindow)));
            have_ = true;
            if (chunk_.data.size() < n) return nullptr;
        }
        return chunk_.data.data() + (abs - chunk_.offset);
    }

private:
    const ByteSource& src_;
    ByteRange range_;
    Chunk chunk_;
    bool have_ = false;
};

// ---- the structure of a file: the walk, the movie, the fragments (shared by the analysis and the exact ranges)

struct Structure {
    // Decision 5 (owner, 2026-10-15): the tags around the boxes, found as for WAV and FLAC: in front of the first box (find_leading_tags), and
    // behind the last box that fits (find_trailing_tags from where the walk of the top level stopped at a box that does not fit).
    TagExtents leading;
    std::vector<TagExtent> trailing;
    uint64_t boxes_end = 0;           // the end of the boxes: the first trailing tag, or the bytes in front of it that are no tag; else the end of the file
    uint64_t tags_begin = 0;          // the first trailing tag (the end of the file if there is none)
    Mp4Walk walk;
    const Mp4Box* ftyp = nullptr;     // the first top level ftyp that fits
    bool ftyp_first = false;          // it is the first box of the file
    const Mp4Box* moov = nullptr;     // the first top level moov that fits
    size_t moov_count = 0;
    bool quicktime = false;           // the QuickTime shapes apply to the movie (the brand of the ftyp in front of it, or no ftyp)
    Mp4Movie movie;
    Mp4Fragments fragments;
};

// Point 3 of the task: a file whose first box is not `ftyp` is read as a QuickTime file (QTFF: files before 2004 have no `ftyp`; the walk switches to
// the brand of an `ftyp` when it meets one).
Structure read_structure(const ByteSource& src, const Limits& limits, Budget& budget, Diagnostics& diagnostics) {
    Structure s;
    s.leading = find_leading_tags(src, limits, diagnostics);
    const uint64_t start = s.leading.audio_start;
    const Chunk head = read_chunk(src, start, 8);
    const bool starts_with_ftyp = head.data.size() == 8 && rd32(head.data.data() + 4) == kFtyp;
    Mp4WalkContext ctx;
    ctx.quicktime = !starts_with_ftyp;
    s.walk = walk_boxes(src, {start, src.size() - start}, 0, 0, limits, budget, ctx);
    s.boxes_end = s.tags_begin = src.size();
    if (s.walk.stopped_early && s.walk.end < src.size()) {
        // the bad box that ended the walk: the header of a tag (ID3v1 "TAG", APE "APETAGEX", Lyrics3 "LYRICSBEGIN" read as a size past the file)?
        const TagExtents behind = find_trailing_tags(src, s.walk.end, limits, s.leading.leading.size());
        if (!behind.trailing.empty()) {
            s.walk.boxes.pop_back();
            s.boxes_end = s.walk.end;
            s.tags_begin = behind.audio_end;
            s.trailing = behind.trailing;
        }
    }

    bool quicktime = ctx.quicktime;
    for (size_t i = 0; i < s.walk.boxes.size(); ++i) {
        const Mp4Box& b = s.walk.boxes[i];
        if (b.problem != Mp4Problem::None) continue;
        if (b.type == kFtyp && s.ftyp == nullptr) {
            s.ftyp = &b;
            s.ftyp_first = i == 0;
            if (s.moov == nullptr) quicktime = mp4_is_quicktime(src, b);
        } else if (b.type == kMoov) {
            if (s.moov == nullptr) {
                s.moov = &b;
                s.quicktime = quicktime;
            }
            ++s.moov_count;
        }
    }
    if (s.moov == nullptr) throw Failure(AG4_INVALID_STRUCTURE, "the file has no 'moov' box that fits");
    for (const Mp4Box& c : s.moov->children) {
        if (c.type == kCmov) throw Failure(AG4_UNSUPPORTED, "the movie is compressed ('cmov'); compressed movies are not read", static_cast<int64_t>(c.range.offset));
        if (c.type == kRmra) throw Failure(AG4_UNSUPPORTED, "the movie is a reference movie ('rmra'); reference movies are not read", static_cast<int64_t>(c.range.offset));
    }
    s.movie = read_mp4_movie(src, *s.moov, s.quicktime, budget);
    std::vector<uint32_t> ids;
    for (const Mp4Track& t : s.movie.tracks) ids.push_back(t.track_id());
    s.fragments = read_fragments(src, s.walk.boxes, ids, budget);
    return s;
}

// The `soun` tracks in track ID order (stable for equal IDs).
std::vector<const Mp4Track*> audio_tracks(const Mp4Movie& movie) {
    std::vector<const Mp4Track*> v;
    for (const Mp4Track& t : movie.tracks)
        if (t.is_audio()) v.push_back(&t);
    std::stable_sort(v.begin(), v.end(), [](const Mp4Track* a, const Mp4Track* b) { return a->track_id() < b->track_id(); });
    return v;
}

// ---- the samples of a track

// Point 4 of the task: the pseudo samples of an uncompressed QuickTime sound description (version 0 or 1, compression ID not -2) whose `stsz` gives
// every sample the size 1.  A chunk of n samples holds n / samples_per_packet packets of bytes_per_frame bytes each.
struct Pseudo {
    uint32_t bytes_per_frame = 0;
    uint32_t samples_per_packet = 1;
};

uint32_t pcm_sample_bytes(const Mp4SampleEntry& e) noexcept {
    switch (e.format) {
        case mp4_type("in24"): return 3;
        case mp4_type("in32"): case mp4_type("fl32"): return 4;
        case mp4_type("fl64"): return 8;
        case mp4_type("ulaw"): case mp4_type("alaw"): return 1;
        default: return (static_cast<uint32_t>(e.sample_size) + 7) / 8;   // raw , twos, sowt, NONE: the sample size of the entry
    }
}

// The bits of an uncompressed sample: fixed by the format (QTFF "Sound sample descriptions"), else the sample size of the entry.
uint32_t pcm_bits(const Mp4SampleEntry& e) noexcept {
    switch (e.format) {
        case mp4_type("in24"): return 24;
        case mp4_type("in32"): case mp4_type("fl32"): return 32;
        case mp4_type("fl64"): return 64;
        case mp4_type("ulaw"): case mp4_type("alaw"): return 8;
        default: return e.sample_size;
    }
}

std::optional<Pseudo> pseudo_mode(const Mp4Track& t, bool quicktime) {
    if (t.entries.size() != 1) return std::nullopt;
    const Mp4SampleEntry& e = t.entries.front();
    if (!quicktime && e.layout == Mp4EntryLayout::Iso) return std::nullopt;   // a QuickTime entry by its version alone (Decision 8) counts too
    if (!e.audio || e.layout == Mp4EntryLayout::QuickTimeV2 || e.compression_id == -2) return std::nullopt;
    if (!t.table.usable || t.table.size_field_bits != 0 || t.table.constant_size != 1) return std::nullopt;
    const Codec c = mp4_codec_for_format(e.format, e.format_flags);
    if (c != Codec::Pcm && c != Codec::PcmFloat && c != Codec::MuLaw && c != Codec::ALaw) return std::nullopt;
    Pseudo p;
    if (e.layout == Mp4EntryLayout::QuickTimeV1 && e.samples_per_packet > 0 && e.bytes_per_frame > 0) {
        p.bytes_per_frame = e.bytes_per_frame;
        p.samples_per_packet = e.samples_per_packet;
    } else {
        p.bytes_per_frame = static_cast<uint32_t>(e.channels) * pcm_sample_bytes(e);
    }
    if (p.bytes_per_frame <= 1 && p.samples_per_packet == 1) return std::nullopt;   // one byte per frame: the tables are right as they are
    if (p.bytes_per_frame == 0) return std::nullopt;
    return p;
}

struct SamplePass {
    std::vector<ByteRange> ranges;           // the samples in sample order, adjacent ones joined
    uint64_t bytes = 0;                      // the sizes of the samples
    uint64_t count = 0;
    uint64_t fragment_duration = 0;          // the durations of the samples of the runs (media timescale)
    // Decision 4a (owner, 2026-10-15; ffprobe's rule): the end of the timeline of a fragmented track: the samples of the tables, then per traf
    // its tfdt (when it has one) plus the durations of its samples; the largest end.  Equal to the tables' duration plus fragment_duration
    // when no traf has a tfdt (and for every consistent file).
    uint64_t timeline_end = 0;
    bool timeline_overflow = false;
    uint64_t zero_durations = 0;             // samples of the runs whose duration is 0
    bool sizes_differ = false;
    std::optional<ByteRange> first;
    Mp4SampleProblem problem = Mp4SampleProblem::None;
    std::string problem_text;                // set for the pseudo samples; else mp4_sample_problem_text
    bool pseudo = false;
};

// A range that does not join the last one is charged to budget.memory.
void add_range(SamplePass& p, uint64_t offset, uint64_t size, Budget& budget) {
    if (size == 0) return;
    if (!p.ranges.empty() && p.ranges.back().end() == offset) {
        p.ranges.back().length += size;
    } else {
        budget.memory.add(memory_bytes<ByteRange>());
        p.ranges.push_back({offset, size});
    }
}

void take_sample(SamplePass& p, const Mp4Sample& s, Budget& budget) {
    if (!p.first) p.first = ByteRange{s.offset, s.size};
    else if (s.size != p.first->length) p.sizes_differ = true;
    p.bytes += s.size;
    ++p.count;
    add_range(p, s.offset, s.size, budget);
}

// The chunks of the pseudo samples, one budget unit per chunk.
void pseudo_chunks(const ByteSource& src, const Mp4SampleTable& t, const Pseudo& ps, Budget& budget, SamplePass& out) {
    Window stsc(src, t.stsc), stco(src, t.stco);
    const auto fail = [&](Mp4SampleProblem problem, std::string text) {
        out.problem = problem;
        out.problem_text = std::move(text);
    };
    uint64_t run = 0;
    uint32_t spc = 0;
    uint64_t next_first = 0;
    bool loaded = false;
    for (uint64_t chunk = 1; chunk <= t.chunk_count; ++chunk) {
        budget.mp4_sample_ranges.add(1);
        while (!loaded || (run + 1 < t.stsc_entries && chunk >= next_first)) {
            if (loaded) ++run;
            const std::byte* e = stsc.get(8 + run * 12, 12);
            if (e == nullptr) return fail(Mp4SampleProblem::TableTruncated, mp4_sample_problem_text(Mp4SampleProblem::TableTruncated));
            spc = rd32(e + 4);
            loaded = true;
            next_first = UINT64_MAX;
            if (run + 1 < t.stsc_entries) {
                const std::byte* n = stsc.get(8 + (run + 1) * 12, 4);
                if (n == nullptr) return fail(Mp4SampleProblem::TableTruncated, mp4_sample_problem_text(Mp4SampleProblem::TableTruncated));
                next_first = rd32(n);
            }
        }
        if (spc == 0) continue;
        if (spc % ps.samples_per_packet != 0)
            return fail(Mp4SampleProblem::TableUnusable, "chunk " + std::to_string(chunk) + " holds " + std::to_string(spc) + " samples, not a whole number of packets of " +
                                                             std::to_string(ps.samples_per_packet));
        const uint64_t width = t.offsets_64 ? 8 : 4;
        const std::byte* o = stco.get(8 + (chunk - 1) * width, static_cast<size_t>(width));
        if (o == nullptr) return fail(Mp4SampleProblem::TableTruncated, mp4_sample_problem_text(Mp4SampleProblem::TableTruncated));
        const uint64_t offset = t.offsets_64 ? rd64(o) : rd32(o);
        const uint64_t size = static_cast<uint64_t>(spc / ps.samples_per_packet) * ps.bytes_per_frame;   // < 2^64: both factors < 2^32
        if (!range_within(offset, size, src.size()))
            return fail(Mp4SampleProblem::PastFile, "chunk " + std::to_string(chunk) + " lies outside the file");
        if (!out.first) out.first = ByteRange{offset, ps.bytes_per_frame};
        out.bytes += size;
        out.count += spc;
        add_range(out, offset, size, budget);
    }
}

// The samples of one track: those of its sample tables, then (in a fragmented file) those of the runs of its fragments.  Each sample (each chunk of
// pseudo samples) is charged to budget.mp4_sample_ranges once.
SamplePass walk_samples(const ByteSource& src, const Mp4Track& t, const Mp4Fragments& fragments, bool quicktime, Budget& budget) {
    SamplePass p;
    if (const std::optional<Pseudo> ps = pseudo_mode(t, quicktime)) {
        p.pseudo = true;
        pseudo_chunks(src, t.table, *ps, budget, p);
        return p;
    }
    {
        Mp4SampleCursor cursor(src, t.table, budget);
        Mp4Sample s;
        while (cursor.next(s)) {
            take_sample(p, s, budget);
            uint64_t n = 0;
            const uint64_t bytes = cursor.rest_of_chunk(static_cast<uint32_t>(p.first ? p.first->length : s.size), n, p.sizes_differ);
            p.bytes += bytes;
            p.count += n;
            add_range(p, s.offset + s.size, bytes, budget);
        }
        p.problem = cursor.problem();
    }
    if (p.problem != Mp4SampleProblem::None || !fragments.fragmented) return p;
    Mp4FragmentCursor cursor(src, fragments, t.track_id(), budget);
    Mp4Sample s;
    uint64_t dts = t.table.duration;
    p.timeline_end = dts;
    uint32_t moof = 0, traf = UINT32_MAX;
    while (cursor.next(s)) {
        take_sample(p, s, budget);
        p.fragment_duration += s.duration;   // < 2^64: at most 2^32 durations below 2^32 per budget unit
        if (s.duration == 0) ++p.zero_durations;
        if (s.chunk != moof || cursor.info().traf_index != traf) {   // the first sample of a traf: its tfdt sets the time
            moof = s.chunk;
            traf = cursor.info().traf_index;
            const std::optional<uint64_t>& tfdt = fragments.moofs[moof - 1].trafs[traf].base_media_decode_time;
            if (tfdt) dts = *tfdt;
        }
        if (!checked_add<uint64_t>(dts, s.duration, dts)) p.timeline_overflow = true;
        p.timeline_end = std::max(p.timeline_end, dts);
    }
    p.problem = cursor.problem();
    return p;
}

// Decision 4: the track has samples in its tables or in the runs of the fragments.
bool has_samples(const Mp4Track& t, const Mp4Fragments& fragments) {
    if (t.table.usable && t.table.sample_count > 0) return true;
    if (!fragments.fragmented) return false;
    for (const Mp4MovieFragment& m : fragments.moofs)
        for (const Mp4TrackFragment& traf : m.trafs)
            if (traf.track_id() == t.track_id())
                for (const Mp4TrackRun& run : traf.runs)
                    if (run.usable && run.sample_count > 0) return true;
    return false;
}

std::string problem_of(const SamplePass& p) { return p.problem_text.empty() ? mp4_sample_problem_text(p.problem) : p.problem_text; }

// Two ranges of the list overlap (the list is copied and sorted; the copy is charged to budget.memory).
bool overlapping(const std::vector<ByteRange>& ranges, ByteRange& first, ByteRange& second, Budget& budget) {
    budget.memory.add(memory_bytes<ByteRange>(ranges.size()));
    std::vector<ByteRange> sorted = ranges;
    std::sort(sorted.begin(), sorted.end(), [](const ByteRange& a, const ByteRange& b) { return a.offset < b.offset; });
    for (size_t i = 1; i < sorted.size(); ++i)
        if (sorted[i].offset < sorted[i - 1].end()) {
            first = sorted[i - 1];
            second = sorted[i];
            return true;
        }
    return false;
}

bool inside_mdat(const std::vector<ByteRange>& mdats, const ByteRange& r) {
    return std::any_of(mdats.begin(), mdats.end(), [&](const ByteRange& m) { return r.offset >= m.offset && r.offset - m.offset <= m.length && r.length <= m.length - (r.offset - m.offset); });
}

// value (in `from` units per second) in `to` units per second: rounded to the nearest, `exact` when nothing was rounded.  nullopt on overflow.
std::optional<uint64_t> convert(uint64_t value, uint32_t from, uint32_t to, bool& exact) {
    exact = true;
    if (from == 0) return std::nullopt;
    if (from == to) return value;
    const uint64_t whole = value / from, part = value % from;
    uint64_t a = 0;
    if (!checked_mul(whole, static_cast<uint64_t>(to), a)) return std::nullopt;
    const uint64_t scaled = part * to;   // < 2^64: both below 2^32
    exact = scaled % from == 0;
    uint64_t r = 0;
    if (!checked_add(a, (scaled + from / 2) / from, r)) return std::nullopt;
    return r;
}


uint32_t clamp32(uint64_t v) { return v > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(v); }

// "00000000 00000840 000001CA 00000000003F31F6 ...": the priming (encoder delay) and the remainder (padding) of iTunes, hexadecimal (de facto: FFmpeg
// ff_itunes_parse_smpb).
bool parse_smpb(std::string_view s, uint32_t& delay, uint32_t& padding) {
    std::vector<uint64_t> values;
    size_t p = 0;
    while (p < s.size() && values.size() < 3) {
        while (p < s.size() && s[p] == ' ') ++p;
        if (p >= s.size()) break;
        uint64_t v = 0;
        size_t digits = 0;
        for (; p < s.size() && s[p] != ' '; ++p, ++digits) {
            const char c = s[p];
            unsigned d = 0;
            if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A' + 10);
            else return false;
            if (v > (UINT64_MAX >> 4)) return false;
            v = (v << 4) | d;
        }
        if (digits == 0) return false;
        values.push_back(v);
    }
    if (values.size() < 3 || values[1] > UINT32_MAX || values[2] > UINT32_MAX) return false;
    delay = static_cast<uint32_t>(values[1]);
    padding = static_cast<uint32_t>(values[2]);
    return true;
}

// ---- the reader

class Mp4Reader {
public:
    Mp4Reader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}
    FileModel run();

private:
    void warn(uint64_t at, std::string path, std::string text) { m_.diagnostics.add(Severity::Warning, at, std::move(path), std::move(text)); }
    void info(uint64_t at, std::string path, std::string text) { m_.diagnostics.add(Severity::Info, at, std::move(path), std::move(text)); }
    void add(TagRead read);
    void read_meta(const Mp4Box& meta, const std::string& path);
    void read_udta(const Mp4Box& udta, const std::string& path);
    void misplaced_ilst(const Mp4Box& box, const std::string& parent_path);
    void read_tags();
    void chapter_track();
    void properties();
    uint64_t movie_duration_ms() const;

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;
    FileModel m_;
    Structure s_;
    std::vector<ByteRange> mdats_;   // the payloads of the top level mdat boxes
};

void Mp4Reader::add(TagRead read) {
    if (read.tag.items.empty() && !read.tag.damaged) return;
    add_tag(m_, std::move(read), limits_, budget_);   // enforces limits.max_tags_per_file; charges the tag with its items and pictures (tag_memory)
}

// A `meta` box by the handler of its `hdlr` (Decision 9): mdir the iTunes items, mdta the QuickTime metadata, ID32 the ID3v2 tags.
void Mp4Reader::read_meta(const Mp4Box& meta, const std::string& path) {
    if (!meta.container || meta.problem != Mp4Problem::None) return;   // the walk reported it
    const Mp4Box* h = find_box(meta.children, kHdlr);
    if (h == nullptr) {
        // Decision 7 (owner, 2026-10-15): a `meta` whose children fill it as boxes is read; without a handler its item list is read as iTunes
        // metadata (as mutagen and AG3 read it)
        const Mp4Box* ilst = find_box(meta.children, kIlst);
        if (ilst == nullptr) {
            warn(meta.range.offset, path, "the 'meta' box has no 'hdlr': its content is not read");
            return;
        }
        info(meta.range.offset, path, "the 'meta' box has no 'hdlr': its 'ilst' is read as iTunes metadata");
        add(read_mp4_ilst(src_, *ilst, options_.text_fallback, limits_, budget_, m_.diagnostics));
        return;
    }
    Mp4Issues issues;
    const std::optional<Mp4Handler> handler = read_hdlr(src_, *h, false, path + "/hdlr", issues);
    mp4_issue_diagnostics(issues, m_.diagnostics);
    if (!handler) return;
    const uint32_t type = handler->handler_type;
    if (type == kMdir) {
        if (const Mp4Box* ilst = find_box(meta.children, kIlst)) add(read_mp4_ilst(src_, *ilst, options_.text_fallback, limits_, budget_, m_.diagnostics));
    } else if (type == kMdta) {
        if (const Mp4Box* ilst = find_box(meta.children, kIlst)) add(read_mp4_mdta(src_, find_box(meta.children, kKeys), *ilst, options_.text_fallback, limits_, budget_, m_.diagnostics));
    } else if (type == kId32) {
        for (const Mp4Box* b : find_boxes(meta.children, kId32)) add(read_id32(src_, *b, options_.text_fallback, limits_, budget_, m_.diagnostics).read);
    } else {
        info(meta.range.offset, path, "a 'meta' box of the handler '" + mp4_type_name(type) + "' is not read");
    }
}

// The user data of the movie or of a track: the text items and the asset boxes (one instance per run of adjacent boxes of the kind, so that the
// range of the instance holds only its own boxes), the `meta` boxes, `chpl`.
void Mp4Reader::read_udta(const Mp4Box& udta, const std::string& path) {
    size_t runs[3] = {0, 0, 0};
    const std::vector<Mp4Box>& c = udta.children;
    for (size_t i = 0; i < c.size();) {
        const Mp4UserKind kind = (c[i].container ? Mp4UserKind::Other : mp4_user_kind(c[i].type));
        if (kind == Mp4UserKind::Other) {
            if (c[i].type == kMeta) read_meta(c[i], path + "/meta");
            else if (c[i].type == kIlst) misplaced_ilst(c[i], path);
            else if (c[i].type == kChpl && c[i].problem == Mp4Problem::None)
                add(TagRead{read_chpl(src_, c[i], movie_duration_ms(), limits_, budget_, m_.diagnostics), {}});
            ++i;
            continue;
        }
        size_t j = i;
        while (j < c.size() && !c[j].container && mp4_user_kind(c[j].type) == kind) ++j;
        const std::span<const Mp4Box> run(c.data() + i, j - i);   // the run as the children of a udta, without a copy
        TagRead r = kind == Mp4UserKind::QtText ? read_qt_udta(src_, udta, run, limits_, budget_, m_.diagnostics) : read_3gpp_assets(src_, udta, run, limits_, budget_, m_.diagnostics);
        r.tag.range = {c[i].range.offset, c[j - 1].range.end() - c[i].range.offset};
        if (!r.tag.items.empty() || r.tag.damaged) ++runs[static_cast<size_t>(kind)];
        add(std::move(r));
        i = j;
    }
    for (const Mp4UserKind kind : {Mp4UserKind::QtText, Mp4UserKind::Asset})
        if (runs[static_cast<size_t>(kind)] > 1)
            info(udta.range.offset, path,
                 std::string(kind == Mp4UserKind::QtText ? "the QuickTime text items" : "the 3GPP asset boxes") + " of this 'udta' are interrupted by other boxes: " +
                     std::to_string(runs[static_cast<size_t>(kind)]) + " tags, one per run");
}

// Decision 15 (owner, 2026-10-15): an item list directly in `moov` or `udta`, or in a `meta` of `mdia`, is a writer's error: not read, an Info.
void Mp4Reader::misplaced_ilst(const Mp4Box& box, const std::string& parent_path) {
    const std::string where = box.type == kIlst ? "an 'ilst' directly in '" + parent_path.substr(parent_path.rfind('/') + 1) + "'" : "an 'ilst' in 'mdia/meta'";
    info(box.range.offset, parent_path + "/" + mp4_type_name(box.type),
         where + " is not read: iTunes metadata belong in 'moov/udta/meta' (QuickTime metadata in a 'meta' of 'moov' or 'trak')");
}

uint64_t Mp4Reader::movie_duration_ms() const {
    const Mp4Fragments& f = s_.fragments;
    const std::optional<Mp4MovieHeader>& h = s_.movie.header;
    if (!h || h->timescale == 0) return 0;
    uint64_t duration = h->duration_unknown ? 0 : h->duration;
    if (f.fragmented && f.mvex && f.mvex->has_mehd) duration = f.mvex->fragment_duration;
    bool exact = false;
    return convert(duration, h->timescale, 1000, exact).value_or(0);
}

// The tags (Decisions 9 to 12): the file level and the movie in file order, then the tracks.
void Mp4Reader::read_tags() {
    for (const Mp4Box& b : s_.walk.boxes) {
        if (b.type == kMeta) read_meta(b, "meta");
        if (&b != s_.moov) continue;
        for (const Mp4Box& c : b.children) {
            if (c.type == kMeta) read_meta(c, "moov/meta");
            else if (c.type == kUdta && c.problem == Mp4Problem::None) read_udta(c, "moov/udta");
            else if (c.type == kIlst) misplaced_ilst(c, "moov");
        }
    }
    for (const Mp4Box& t : s_.moov->children) {
        if (t.type != kTrak || t.problem != Mp4Problem::None) continue;
        for (const Mp4Box& c : t.children) {
            if (c.type == kMeta) read_meta(c, "moov/trak/meta");
            else if (c.type == kUdta && c.problem == Mp4Problem::None) read_udta(c, "moov/trak/udta");
            else if (c.type == kMdia)
                for (const Mp4Box& m : c.children)
                    if (m.type == kMeta && m.container && find_box(m.children, kIlst) != nullptr) misplaced_ilst(m, "moov/trak/mdia");
        }
    }
    chapter_track();
}

// Decision 13: the first enabled track (in file order, as QuickTime takes "the first list found") with a `tref` `chap` names the chapter track;
// its text samples are the chapters.
void Mp4Reader::chapter_track() {
    const Mp4Track* referrer = nullptr;
    const Mp4TrackReference* chap = nullptr;
    for (const Mp4Track& t : s_.movie.tracks) {
        if (!t.enabled()) continue;
        for (const Mp4TrackReference& r : t.references)
            if (r.type == kChap) {
                chap = &r;
                break;
            }
        if (chap) {
            referrer = &t;
            break;
        }
    }
    if (!chap) return;
    const Mp4Track* text = nullptr;
    for (const uint32_t id : chap->track_ids) {
        if (id == 0) continue;
        for (const Mp4Track& c : s_.movie.tracks)
            if (c.track_id() == id) {
                text = &c;
                break;
            }
        if (text) break;
    }
    if (!text) {
        warn(referrer->range.offset, "moov/trak/tref/chap", "the chapter track named by track " + std::to_string(referrer->track_id()) + " does not exist");
        return;
    }
    const std::string path = "moov/trak";
    const uint32_t handler = text->handler ? text->handler->handler_type : 0;
    if (handler != kText && handler != kSbtl) {
        info(text->range.offset, path, "the chapter track " + std::to_string(text->track_id()) + " has the handler '" + mp4_type_name(handler) +
                                           "', not 'text': no chapters are read from it");
        return;
    }
    if (!text->media || text->media->timescale == 0) {
        warn(text->range.offset, path, "the chapter track has no media timescale: no chapters are read from it");
        return;
    }
    const Mp4SampleList list = locate_samples(src_, text->table, budget_, static_cast<uint64_t>(limits_.max_chapter_nodes) + 1);
    if (!list.complete && list.samples.size() <= limits_.max_chapter_nodes) {
        warn(text->range.offset, path, std::string("the samples of the chapter track cannot be located (") + mp4_sample_problem_text(list.problem) +
                                           "): no chapters are read from it");
        return;
    }
    if (list.samples.empty()) return;
    // the chapters lie in one mdat (the hull of their samples is the range of the tag, which must not hold another tag)
    uint64_t lo = UINT64_MAX, hi = 0;
    for (const Mp4Sample& smp : list.samples) {
        lo = std::min(lo, smp.offset);
        hi = std::max(hi, smp.offset + smp.size);   // inside the file: the cursor checked it
    }
    if (!inside_mdat(mdats_, ByteRange{lo, hi - lo})) {
        warn(text->range.offset, path, "the samples of the chapter track do not lie in one 'mdat': no chapters are read from it");
        return;
    }
    const uint64_t media_duration = text->table.duration != 0 ? text->table.duration : (text->media->duration_unknown ? 0 : text->media->duration);
    add(TagRead{read_chapter_track(src_, list.samples, text->media->timescale, media_duration, limits_, budget_, m_.diagnostics), {}});
}

FileModel Mp4Reader::run() {
    const uint64_t size = src_.size();
    s_ = read_structure(src_, limits_, budget_, m_.diagnostics);
    box_diagnostics(s_.walk.boxes, "", m_.diagnostics);
    if (s_.ftyp && !s_.ftyp_first) warn(s_.ftyp->range.offset, "ftyp", "'ftyp' is not the first box of the file");
    if (!s_.ftyp) info(s_.leading.audio_start, "", "the file has no 'ftyp': it is read as a QuickTime movie");
    if (s_.moov_count > 1) warn(s_.moov->range.offset, "moov", "the file has " + std::to_string(s_.moov_count) + " 'moov' boxes; the first is read");
    mp4_issue_diagnostics(s_.movie.issues, m_.diagnostics);
    for (const Mp4Track& t : s_.movie.tracks) mp4_issue_diagnostics(t.issues, m_.diagnostics);
    mp4_issue_diagnostics(s_.fragments.issues, m_.diagnostics);
    for (const Mp4Box& b : s_.walk.boxes)
        if (b.type == kMdat && b.payload.length > 0) {
            budget_.memory.add(memory_bytes<ByteRange>());
            mdats_.push_back(b.payload);
        }

    m_.format.container = Container::Mp4;
    m_.format.confidence = 100;
    if (s_.ftyp) {
        const Chunk brand = read_chunk(src_, s_.ftyp->payload.offset, 4);
        if (brand.data.size() == 4) m_.format.version = rd32(brand.data.data());
    }

    read_tags();
    properties();

    // Decision 5 (owner, 2026-10-15): the tags around the boxes, read as for WAV and FLAC (after the tags of the movie: they come later in the
    // fields, plan Decision 11), each with a note
    const auto deviation = [&](const TagExtent& t, const char* where) {
        info(t.range.offset, tag_name(t.kind), std::string("the MP4 family has no place for a tag ") + where + ": the " + tag_name(t.kind) + " tag is read as a deviation");
    };
    std::vector<LayoutNode> children;
    for (const TagExtent& t : s_.leading.leading) {
        deviation(t, "in front of the first box");
        children.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    }

    // the layout (Decision 6); a moof in a file without mvex is damaged (Decision 8)
    budget_.memory.add(memory_bytes<LayoutNode>() + mp4_layout_memory(s_.walk.boxes));
    for (LayoutNode& n : mp4_layout_nodes(s_.walk.boxes)) children.push_back(std::move(n));
    if (!s_.fragments.fragmented)
        for (LayoutNode& n : children)
            if (n.name == "moof") {
                n.state = Understanding::Damaged;
                n.children.clear();
            }
    if (s_.tags_begin > s_.boxes_end) {
        info(s_.boxes_end, "", std::to_string(s_.tags_begin - s_.boxes_end) + " bytes behind the last box are no box and no tag and are not read");
        children.push_back(layout_node(budget_, "data behind the boxes", {s_.boxes_end, s_.tags_begin - s_.boxes_end}, Understanding::Opaque));
    }
    for (const TagExtent& t : s_.trailing) {
        deviation(t, "behind the last box");
        children.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));
    }
    m_.layout = LayoutNode{"file", {0, size}, Understanding::Understood, std::move(children)};
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

// Decisions 4, 5, 7 and 14.
void Mp4Reader::properties() {
    const std::vector<const Mp4Track*> sound = audio_tracks(s_.movie);
    m_.audio_ranges.in_sample_order = true;
    m_.audio_ranges.limit = s_.boxes_end;
    if (sound.empty()) {
        warn(s_.moov->range.offset, "moov", "the movie has no audio track ('soun'): there is no audio");
        m_.format.codec = Codec::Unknown;
        m_.audio_ranges.exact = true;
        return;
    }

    // every soun track once: what the digest would refuse is reported here
    std::vector<SamplePass> passes;
    std::vector<ByteRange> all;
    for (const Mp4Track* t : sound) {
        const std::string path = "moov/trak";
        if (t->data_location() == Mp4DataLocation::External) {
            warn(t->range.offset, path, "the data of the audio track " + std::to_string(t->track_id()) + " are in another file: there is no audio digest");
            passes.emplace_back();
            continue;
        }
        passes.push_back(walk_samples(src_, *t, s_.fragments, s_.quicktime, budget_));
        const SamplePass& p = passes.back();
        if (p.problem != Mp4SampleProblem::None)
            warn(t->range.offset, path, "the samples of the audio track " + std::to_string(t->track_id()) + " cannot all be located (" + problem_of(p) +
                                            "): there is no audio digest");
        for (const ByteRange& r : p.ranges)
            if (!inside_mdat(mdats_, r)) {
                warn(r.offset, path, "samples of the audio track " + std::to_string(t->track_id()) + " lie outside every 'mdat'");
                break;
            }
        budget_.memory.add(memory_bytes<ByteRange>(p.ranges.size()));
        all.insert(all.end(), p.ranges.begin(), p.ranges.end());
    }
    ByteRange a, b;
    if (overlapping(all, a, b, budget_))
        warn(b.offset, "moov/trak", "audio samples overlap (" + std::to_string(a.offset) + "+" + std::to_string(a.length) + " and " + std::to_string(b.offset) + "+" +
                                        std::to_string(b.length) + "): there is no audio digest");

    // Decision 4: the first enabled soun track with samples, else the first soun track
    size_t chosen = 0;
    for (size_t i = 0; i < sound.size(); ++i)
        if (sound[i]->enabled() && has_samples(*sound[i], s_.fragments)) {
            chosen = i;
            break;
        }
    for (size_t i = 0; i < sound.size(); ++i)
        if (i != chosen)
            info(sound[i]->range.offset, "moov/trak", "a further audio track (" + std::to_string(sound[i]->track_id()) + "): the properties are those of track " +
                                                          std::to_string(sound[chosen]->track_id()));
    const Mp4Track& t = *sound[chosen];
    const SamplePass& pass = passes[chosen];

    // the structural ranges of the analysis: the payloads of the mdat boxes
    budget_.memory.add(memory_bytes<ByteRange>(mdats_.size()));
    m_.audio_ranges.ranges = mdats_;
    m_.audio_ranges.exact = false;

    // Decisions 2, 3, 5: the codec and the properties
    if (t.entries.empty()) {
        warn(t.range.offset, "moov/trak", "the audio track has no sample description: the codec is unknown");
        return;
    }
    if (t.entries.size() > 1) info(t.range.offset, "moov/trak", "the audio track has " + std::to_string(t.entries.size()) + " sample descriptions; the first is read");
    const Mp4SampleEntry& e = t.entries.front();
    Mp4Issues issues;
    const std::string entry_path = "moov/trak/mdia/minf/stbl/stsd/" + mp4_type_name(e.format);
    const Mp4CodecInfo ci = read_codec_config(src_, e, entry_path, issues, pass.first);
    mp4_issue_diagnostics(issues, m_.diagnostics);
    m_.format.codec = ci.codec;
    m_.format.raw_codec_id = ci.raw_codec_id;
    m_.format.profile = static_cast<uint8_t>(std::min<uint32_t>(ci.profile, 255));

    AudioProperties& p = m_.audio;
    uint32_t rate = ci.sample_rate;
    if (rate == 0 && e.audio) {
        const double r = e.layout == Mp4EntryLayout::QuickTimeV2 ? e.sample_rate : static_cast<double>(e.sample_rate_16_16) / 65536.0;
        if (std::isfinite(r) && r >= 0.5 && r < 4294967295.0) rate = static_cast<uint32_t>(std::lround(r));
    }
    uint32_t channels = ci.channels;
    if (channels == 0 && e.audio) channels = e.layout == Mp4EntryLayout::QuickTimeV2 ? e.v2_channels : e.channels;
    uint32_t bits = ci.bits;
    const bool pcm = ci.codec == Codec::Pcm || ci.codec == Codec::PcmFloat || ci.codec == Codec::MuLaw || ci.codec == Codec::ALaw;
    if (bits == 0 && pcm && e.audio) bits = e.layout == Mp4EntryLayout::QuickTimeV2 ? e.const_bits_per_channel : pcm_bits(e);
    p.sample_rate = rate;
    p.channels = static_cast<uint8_t>(std::min<uint32_t>(channels, 255));
    p.mode = channels == 0 ? ChannelMode::Unknown : (channels == 1 ? ChannelMode::Mono : (channels == 2 ? ChannelMode::Stereo : ChannelMode::Multichannel));
    p.bits_per_sample = static_cast<uint16_t>(std::min<uint32_t>(bits, 65535));
    if (rate == 0) warn(e.range.offset, entry_path, "neither the codec configuration nor the sample entry gives a sample rate");

    // the duration: the stts deltas and the run durations (media timescale).  Decisions 4 and 4a (owner, 2026-10-15): in a fragmented file the
    // end of the timeline (tfdt), which is the sum of the durations without tfdt; mehd is only compared.
    const uint32_t timescale = t.media ? t.media->timescale : 0;
    uint64_t media_duration = t.table.duration + pass.fragment_duration;
    const Mp4Fragments& f = s_.fragments;
    bool timeline_ok = true;
    if (f.fragmented) {
        if (pass.timeline_overflow) {
            warn(t.range.offset, "moof/traf", "the timeline of the fragments ('tfdt' and the durations) overflows 64 bits: the duration is the sum of the durations");
            timeline_ok = false;
        } else if (pass.timeline_end != media_duration) {
            warn(t.range.offset, "moof/traf/tfdt",
                 "the timeline of the fragments ('tfdt' and the durations of the runs) ends at " + std::to_string(pass.timeline_end) +
                     ", the durations of the samples sum to " + std::to_string(media_duration) + " (media timescale): the end of the timeline counts");
            media_duration = pass.timeline_end;
        }
        if (pass.zero_durations > 0) {
            warn(t.range.offset, "moof/traf/trun",
                 std::to_string(pass.zero_durations) + " samples of the fragments have the duration 0: the duration does not count them");
            timeline_ok = false;
        }
    }
    std::optional<uint64_t> samples;
    bool exact = false;
    if (timescale != 0) {
        samples = convert(media_duration, timescale, rate, exact);
    } else {
        warn(t.range.offset, "moov/trak/mdia/mdhd", "the audio track has no media timescale: the duration is unknown");
    }
    p.samples = samples.value_or(0);
    p.samples_exact = samples.has_value() && exact && timeline_ok && t.table.usable && pass.problem == Mp4SampleProblem::None && rate != 0;
    // mehd: the duration of the movie with its fragments (movie timescale).  It agrees when it equals the duration of the track, with or without
    // the encoder delay of its edit (FFmpeg writes the presented duration), rounded to the movie timescale.
    if (f.fragmented && f.mvex && f.mvex->has_mehd && timescale != 0 && s_.movie.header && s_.movie.header->timescale != 0 && pass.problem == Mp4SampleProblem::None) {
        const uint32_t movie_ts = s_.movie.header->timescale;
        const auto in_movie = [&](uint64_t media) {
            bool ex = false;
            return convert(media, timescale, movie_ts, ex);
        };
        uint64_t presented = media_duration;
        if (t.edit_list && t.edit_list->edits.size() == 1 && t.edit_list->edits.front().media_time > 0 &&
            static_cast<uint64_t>(t.edit_list->edits.front().media_time) <= media_duration)
            presented = media_duration - static_cast<uint64_t>(t.edit_list->edits.front().media_time);
        const uint64_t mehd = f.mvex->fragment_duration;
        const auto near = [&](std::optional<uint64_t> v) { return v && (*v > mehd ? *v - mehd : mehd - *v) <= 1; };
        if (!near(in_movie(media_duration)) && !near(in_movie(presented)))
            warn(t.range.offset, "moov/mvex/mehd",
                 "'mehd' gives the duration " + std::to_string(mehd) + " (movie timescale " + std::to_string(movie_ts) + "), the samples of the audio track " +
                     std::to_string(in_movie(media_duration).value_or(0)) + ": the samples count");
    }

    // encoder delay and padding: a single edit with a media time above 0, else iTunSMPB, else the Opus pre-skip
    bool delay_set = false;
    if (t.edit_list && t.edit_list->edits.size() == 1 && !t.edit_list->edits.front().empty() && t.edit_list->edits.front().media_time > 0 && timescale != 0) {
        const Mp4Edit& ed = t.edit_list->edits.front();
        const uint64_t delay_mt = static_cast<uint64_t>(ed.media_time);
        bool ex = false;
        const uint32_t movie_ts = s_.movie.header ? s_.movie.header->timescale : 0;
        const std::optional<uint64_t> seg_mt = convert(ed.segment_duration, movie_ts, timescale, ex);
        p.encoder_delay = clamp32(convert(delay_mt, timescale, rate, ex).value_or(0));
        if (seg_mt && ed.segment_duration != 0) {   // a duration of 0: "to the end" (fragmented files), no padding
            uint64_t rest = 0, pad = 0;
            if (checked_sub(media_duration, delay_mt, rest) && checked_sub(rest, *seg_mt, pad))
                p.encoder_padding = clamp32(convert(pad, timescale, rate, ex).value_or(0));
            else
                info(t.range.offset, "moov/trak/edts/elst", "the edit ends behind the media: no padding");
        }
        delay_set = true;
    }
    if (!delay_set) {
        for (const TagInstance& tag : m_.tags) {
            if (tag.type != TagType::Mp4Ilst) continue;
            for (const Item& i : tag.items) {
                if (i.key != kSmpbKey || i.texts.empty()) continue;
                uint32_t d = 0, pad = 0;
                if (parse_smpb(i.texts.front(), d, pad)) {
                    if (uint64_t{d} + pad > p.samples) {   // Decision 12 (owner, 2026-10-15): values that cannot be right are not used
                        warn(i.raw.offset, "ilst/----",
                             "the iTunSMPB delay " + std::to_string(d) + " and padding " + std::to_string(pad) + " exceed the " + std::to_string(p.samples) +
                                 " samples of the track: not used");
                    } else {
                        p.encoder_delay = d;
                        p.encoder_padding = pad;
                        delay_set = true;
                    }
                } else {
                    info(i.raw.offset, "ilst/----", "the iTunSMPB value is not three hexadecimal numbers: not used");
                }
                break;
            }
            if (delay_set) break;
        }
    }
    if (!delay_set && ci.opus) p.encoder_delay = ci.opus->pre_skip;

    // the bit rate: the sizes of the samples over the duration; nominal from the configuration; VBR when the sizes differ
    uint64_t bits_total = 0, scaled = 0;
    if (p.samples > 0 && rate != 0 && checked_mul(pass.bytes, uint64_t{8}, bits_total) && checked_mul(bits_total, uint64_t{rate}, scaled))
        p.bitrate_average = clamp32(scaled / p.samples);
    p.bitrate_nominal = ci.nominal_bit_rate;
    p.vbr = pass.sizes_differ;
}

}  // namespace

FileModel read_mp4(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return Mp4Reader(src, options).run();
}

AudioRanges compute_mp4_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits) {
    if (model.audio_ranges.exact) return model.audio_ranges;
    Budget budget(limits);
    Diagnostics diagnostics;   // reported by the analysis
    const Structure s = read_structure(src, limits, budget, diagnostics);
    AudioRanges r;
    r.exact = true;
    r.in_sample_order = true;
    r.limit = s.boxes_end;
    const std::vector<const Mp4Track*> sound = audio_tracks(s.movie);
    for (const Mp4Track* t : sound)
        if (t->data_location() == Mp4DataLocation::External)
            throw Failure(AG4_UNSUPPORTED, "the data of the audio track " + std::to_string(t->track_id()) + " are in another file", static_cast<int64_t>(t->range.offset));
    for (const Mp4Track* t : sound) {
        SamplePass p = walk_samples(src, *t, s.fragments, s.quicktime, budget);
        if (p.problem != Mp4SampleProblem::None)
            throw Failure(AG4_INVALID_STRUCTURE, "the samples of the audio track " + std::to_string(t->track_id()) + " cannot be located: " + problem_of(p),
                          static_cast<int64_t>(t->range.offset));
        for (const ByteRange& x : p.ranges) {
            if (!r.ranges.empty() && r.ranges.back().end() == x.offset) {
                r.ranges.back().length += x.length;
            } else {
                budget.memory.add(memory_bytes<ByteRange>());
                r.ranges.push_back(x);
            }
        }
    }
    ByteRange a, b;
    if (overlapping(r.ranges, a, b, budget))
        throw Failure(AG4_INVALID_STRUCTURE, "audio samples overlap at " + std::to_string(b.offset), static_cast<int64_t>(b.offset));
    return r;
}

}  // namespace ag4
