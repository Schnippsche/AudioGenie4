// SPDX-License-Identifier: LGPL-2.1-or-later
// The fragments of the MP4 family (docs/formats/mp4-sources.md section 8, plan Decision 8): mvex/mehd/trex, moof/mfhd/traf/tfhd/tfdt/trun with every
// flag, the three base data offset rules, the defaults of tfhd and trex, sidx, mfra/tfra/mfro, and the location of the samples of a track.  The files
// come from the test builder (written from the digest) or are laid out here byte by byte from the digest; the expected values are the ones put in
// (the sample bytes themselves are compared with the bytes found at the located offsets), never taken from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/mp4_fragments.hpp"
#include "io/source.hpp"
#include "support/mp4_builder.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace mb = testsupport::mp4b;
using ag4::Mp4Box;
using ag4::Mp4Issues;
using ag4::Mp4Sample;
using ag4::Mp4SampleProblem;
using ag4::mp4_type;
using ag4::Severity;
using mb::Bytes;

namespace {

// ---- fixtures

// A file read to the end: the walk and the fragments.  Not copyable: the source refers to the bytes.
struct Loaded {
    Bytes f;
    ag4::MemorySource src;
    ag4::Limits limits;
    ag4::Budget budget;
    ag4::Mp4Walk walk;
    ag4::Mp4Fragments fr;

    explicit Loaded(Bytes bytes, std::vector<uint32_t> track_ids = {1}, ag4::Limits lim = {})
        : f(std::move(bytes)), src(f), limits(lim), budget(lim) {
        walk = ag4::walk_boxes(src, {0, f.size()}, 0, 0, limits, budget);
        fr = ag4::read_fragments(src, walk.boxes, track_ids, budget);
    }
    Loaded(const Loaded&) = delete;
    Loaded& operator=(const Loaded&) = delete;
};

bool has_issue(const Mp4Issues& issues, std::string_view text, Severity severity = Severity::Warning) {
    return std::any_of(issues.begin(), issues.end(), [&](const ag4::Mp4Issue& i) { return i.severity == severity && i.text.find(text) != std::string::npos; });
}

ag4_status status_of(const std::function<void()>& f) {
    try {
        f();
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return AG4_OK;
}

uint32_t be32_at(const Bytes& b, size_t at) {
    return (std::to_integer<uint32_t>(b[at]) << 24) | (std::to_integer<uint32_t>(b[at + 1]) << 16) | (std::to_integer<uint32_t>(b[at + 2]) << 8) | std::to_integer<uint32_t>(b[at + 3]);
}
void put32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + static_cast<size_t>(i)] = static_cast<std::byte>((v >> (24 - 8 * i)) & 0xFF);
}
void put64(Bytes& b, size_t at, uint64_t v) {
    put32(b, at, static_cast<uint32_t>(v >> 32));
    put32(b, at + 4, static_cast<uint32_t>(v));
}

// The n-th (0-based) position of the four bytes `type` in the file, minus 4: the start of the box (the sample bytes are >= 0x80 and cannot hold one).
size_t box_start(const Bytes& hay, std::string_view type, size_t n = 0) {
    const Bytes t = mb::text(type);
    auto it = hay.begin();
    for (size_t k = 0;; ++k) {
        it = std::search(it, hay.end(), t.begin(), t.end());
        REQUIRE(it != hay.end());
        if (k == n) return static_cast<size_t>(it - hay.begin()) - 4;
        ++it;
    }
}

// The top level of a file by its sizes alone (independent of the walker).
struct Top {
    std::string type;
    size_t start = 0, size = 0;
};
std::vector<Top> top_boxes(const Bytes& f) {
    std::vector<Top> out;
    size_t at = 0;
    while (at + 8 <= f.size()) {
        Top t;
        t.start = at;
        t.size = be32_at(f, at);
        t.type = std::string(reinterpret_cast<const char*>(f.data()) + at + 4, 4);
        REQUIRE(t.size >= 8);
        REQUIRE(at + t.size <= f.size());
        out.push_back(t);
        at += t.size;
    }
    return out;
}

// ---- tracks and fragments from the builder

// Samples that differ in size, duration and content (bytes >= 0x80), so that a mixed up field or offset is seen.
mb::TrackSpec track_with(uint32_t id, size_t n, bool vary_size = true, bool vary_duration = true, unsigned seed = 0) {
    REQUIRE(n < 100);
    mb::tracks::Aac a;
    a.frames = static_cast<unsigned>(n);
    a.track_id = id;
    mb::TrackSpec t = mb::tracks::aac(a);
    for (size_t i = 0; i < n; ++i) {
        const size_t size = vary_size ? 5 + (i * 3) % 7 : 6;
        Bytes d;
        d.push_back(static_cast<std::byte>(0x80 + i));
        for (size_t j = 1; j < size; ++j) d.push_back(static_cast<std::byte>(0x80 + (i * 13 + j * 7 + seed) % 100));
        t.samples[i].data = d;
        t.samples[i].duration = vary_duration ? static_cast<uint32_t>(1000 + 17 * i) : 1024;
    }
    return t;
}

mb::MovieSpec isom(std::vector<mb::TrackSpec> tracks) {
    mb::MovieSpec m;
    m.ftyp = mb::FtypSpec{"isom", 512, {"isom", "iso2", "mp41"}};
    m.tracks = std::move(tracks);
    return m;
}

// One traf with one run per fragment for the track, `counts` samples in each fragment.
void add_fragments(mb::MovieSpec& m, size_t track, const std::vector<size_t>& counts, mb::BaseMode base, int tfdt = 0) {
    unsigned seq = static_cast<unsigned>(m.fragments.size()) + 1;
    for (size_t n : counts) {
        mb::FragmentSpec f;
        f.sequence = seq++;
        mb::TrafSpec tf;
        tf.track_index = track;
        tf.base = base;
        tf.tfdt_version = tfdt;
        mb::RunSpec r;
        r.count = n;
        tf.runs = {r};
        f.trafs = {tf};
        m.fragments.push_back(f);
    }
}

// Every sample of `t` located in `L`, equal to the sample put in: size, duration, the bytes at the offset; adjacent ranges joined as the manifest says.
void expect_track(const Loaded& L, const mb::Built& built, size_t track_index, const mb::TrackSpec& t) {
    ag4::Budget b(L.limits);
    const ag4::Mp4SampleList list = ag4::locate_fragment_samples(L.src, L.fr, t.track_id, b);
    REQUIRE(list.problem == Mp4SampleProblem::None);
    REQUIRE(list.complete);
    REQUIRE(list.samples.size() == t.samples.size());
    for (size_t i = 0; i < t.samples.size(); ++i) {
        const Mp4Sample& s = list.samples[i];
        REQUIRE(s.size == t.samples[i].data.size());
        REQUIRE(s.offset + s.size <= built.bytes.size());
        CHECK(s.duration == t.samples[i].duration);
        const Bytes at(built.bytes.begin() + static_cast<std::ptrdiff_t>(s.offset), built.bytes.begin() + static_cast<std::ptrdiff_t>(s.offset + s.size));
        CHECK(at == t.samples[i].data);
    }
    // adjacent ranges joined
    std::vector<std::pair<uint64_t, uint64_t>> joined, want;
    for (const Mp4Sample& s : list.samples) {
        if (!joined.empty() && joined.back().first + joined.back().second == s.offset) joined.back().second += s.size;
        else joined.push_back({s.offset, s.size});
    }
    REQUIRE(track_index < built.manifest.tracks.size());
    for (const mb::Range& r : built.manifest.tracks[track_index].ranges) want.push_back({r.offset, r.size});
    CHECK(joined == want);
    CHECK(b.mp4_sample_ranges.used() == t.samples.size());   // one unit per sample, when no other track has to be scanned
}

ag4::Mp4SampleList locate(const Loaded& L, uint32_t track, uint64_t max = UINT64_MAX) {
    ag4::Budget b(L.limits);
    return ag4::locate_fragment_samples(L.src, L.fr, track, b, max);
}

// ---- hand-made fragment boxes (layouts from digest 8)

Bytes tfhd_box(uint32_t flags, const Bytes& fields, uint32_t track = 1) { return mb::full_box("tfhd", 0, flags, mb::cat({mb::u32(track), fields})); }
Bytes trun_box(unsigned version, uint32_t flags, uint32_t count, const std::optional<int32_t>& data_offset, const std::optional<uint32_t>& first_flags, const Bytes& entries) {
    Bytes b = mb::u32(count);
    if (data_offset) mb::append(b, mb::u32(static_cast<uint32_t>(*data_offset)));
    if (first_flags) mb::append(b, mb::u32(*first_flags));
    mb::append(b, entries);
    return mb::full_box("trun", version, flags, b);
}
Bytes moof_with(const Bytes& traf_children, uint32_t sequence = 1, bool mfhd = true) {
    Bytes body = mfhd ? mb::full_box("mfhd", 0, 0, mb::u32(sequence)) : Bytes{};
    mb::append(body, mb::box("traf", traf_children));
    return mb::box("moof", body);
}
// moof (with the traf children made for the data offset of the payload relative to the moof start) and an mdat with `payload`.
Bytes hand_file(const std::function<Bytes(int32_t)>& traf_children, const Bytes& payload, uint32_t sequence = 1) {
    const size_t moof_size = moof_with(traf_children(0), sequence).size();
    const Bytes moof = moof_with(traf_children(static_cast<int32_t>(moof_size + 8)), sequence);
    REQUIRE(moof.size() == moof_size);
    return mb::cat({moof, mb::box("mdat", payload)});
}
Bytes patterned(size_t n, unsigned seed = 0) {
    Bytes b;
    for (size_t i = 0; i < n; ++i) b.push_back(static_cast<std::byte>(0x80 + (i * 5 + seed) % 100));
    return b;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// mvex
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mvex: trex defaults of every track and mehd in both versions", "[mp4][fragments]") {
    mb::TrackSpec a = track_with(1, 4), b = track_with(2, 4);
    a.trex_duration = 1024;
    a.trex_size = 6;
    a.trex_flags = 0x01010000;
    b.trex_duration = 2048;
    b.trex_size = 11;
    b.trex_flags = 0x02000000;
    for (int mehd : {0, 1}) {
        mb::MovieSpec m = isom({a, b});
        add_fragments(m, 0, {4}, mb::BaseMode::DefaultBaseIsMoof);
        add_fragments(m, 1, {4}, mb::BaseMode::DefaultBaseIsMoof);
        m.fragment_options.mehd_version = mehd;
        const mb::Built built = mb::file_of(m);
        Loaded L(built.bytes, {1, 2});
        REQUIRE(L.fr.fragmented);
        REQUIRE(L.fr.mvex.has_value());
        const ag4::Mp4Mvex& mv = *L.fr.mvex;
        CHECK(mv.has_mehd);
        CHECK(mv.mehd_version == mehd);
        // the movie duration in the movie timescale 1000: the longer track, rounded (put in by the builder; the sum of the durations is known here)
        uint64_t sum_a = 0, sum_b = 0;
        for (const mb::Sample& s : a.samples) sum_a += s.duration;
        for (const mb::Sample& s : b.samples) sum_b += s.duration;
        CHECK(mv.fragment_duration == (std::max(sum_a, sum_b) * 1000 + 22050) / 44100);
        REQUIRE(mv.trex.size() == 2);
        CHECK(mv.trex[0].track_id == 1);
        CHECK(mv.trex[0].default_sample_description_index == 1);
        CHECK(mv.trex[0].default_sample_duration == 1024);
        CHECK(mv.trex[0].default_sample_size == 6);
        CHECK(mv.trex[0].default_sample_flags == 0x01010000);
        CHECK(mv.trex[1].track_id == 2);
        CHECK(mv.trex[1].default_sample_duration == 2048);
        CHECK(mv.trex[1].default_sample_size == 11);
        CHECK(mv.trex[1].default_sample_flags == 0x02000000);
        REQUIRE(mv.find_trex(2) != nullptr);
        CHECK(mv.find_trex(2)->default_sample_size == 11);
        CHECK(mv.find_trex(3) == nullptr);
    }
    // no mehd
    mb::MovieSpec m = isom({a});
    add_fragments(m, 0, {4}, mb::BaseMode::DefaultBaseIsMoof);
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    REQUIRE(L.fr.mvex.has_value());
    CHECK_FALSE(L.fr.mvex->has_mehd);
}

TEST_CASE("mvex: boxes that do not fit are reported and skipped", "[mp4][fragments]") {
    auto mvex_of = [](const std::vector<Bytes>& children) {
        const Bytes f = mb::box("mvex", mb::cat(children));
        return f;
    };
    auto read = [&](const Bytes& f, Mp4Issues& issues) {
        ag4::MemorySource src(f);
        ag4::Limits lim;
        ag4::Budget bud(lim);
        const ag4::Mp4Walk w = ag4::walk_boxes(src, {0, f.size()}, 0, 0, lim, bud);
        REQUIRE(w.boxes.size() == 1);
        return ag4::read_mvex(src, w.boxes[0], "moov/mvex", issues);
    };
    const Bytes trex1 = mb::full_box("trex", 0, 0, mb::cat({mb::u32(1), mb::u32(1), mb::u32(10), mb::u32(20), mb::u32(30)}));
    {
        Mp4Issues issues;
        const ag4::Mp4Mvex m = read(mvex_of({mb::full_box("mehd", 2, 0, mb::u32(5)), trex1}), issues);
        CHECK_FALSE(m.has_mehd);
        CHECK(has_issue(issues, "version 2"));
        CHECK(m.trex.size() == 1);
    }
    {
        Mp4Issues issues;
        const ag4::Mp4Mvex m = read(mvex_of({mb::full_box("mehd", 1, 0, mb::u32(5))}), issues);   // a version 1 mehd needs 12 bytes
        CHECK_FALSE(m.has_mehd);
        CHECK(has_issue(issues, "'mehd' has 8 bytes, 12 are needed"));
    }
    {
        Mp4Issues issues;
        const ag4::Mp4Mvex m = read(mvex_of({mb::full_box("trex", 0, 0, mb::cat({mb::u32(1), mb::u32(1)}))}), issues);
        CHECK(m.trex.empty());
        CHECK(has_issue(issues, "'trex' has 12 bytes, 24 are needed"));
    }
    {
        Mp4Issues issues;
        const ag4::Mp4Mvex m = read(mvex_of({mb::full_box("mehd", 0, 0, mb::u32(5)), mb::full_box("mehd", 0, 0, mb::u32(9)), trex1, trex1}), issues);
        CHECK(m.fragment_duration == 5);   // the first mehd
        CHECK(m.trex.size() == 1);
        CHECK(has_issue(issues, "a second 'mehd'"));
        CHECK(has_issue(issues, "a second 'trex' for the track 1"));
    }
    {
        Mp4Issues issues;
        const Bytes trex0 = mb::full_box("trex", 0, 0, mb::cat({mb::u32(0), mb::u32(1), mb::u32(10), mb::u32(20), mb::u32(30)}));
        const ag4::Mp4Mvex m = read(mvex_of({trex0}), issues);
        CHECK(has_issue(issues, "track ID 0"));
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The base data offset rules
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("the three base data offset rules locate the same samples", "[mp4][fragments]") {
    for (mb::BaseMode base : {mb::BaseMode::Explicit, mb::BaseMode::DefaultBaseIsMoof, mb::BaseMode::Implicit}) {
        const mb::TrackSpec t = track_with(1, 10);
        mb::MovieSpec m = isom({t});
        add_fragments(m, 0, {4, 4, 2}, base);
        const mb::Built built = mb::file_of(m);
        Loaded L(built.bytes);
        REQUIRE(L.fr.moofs.size() == 3);
        expect_track(L, built, 0, t);
        // what tfhd says: explicit 0x1 (with the offset of the first sample's mdat), default-base-is-moof 0x20000, neither
        const ag4::Mp4TrackFragment& traf = L.fr.moofs[0].trafs.at(0);
        REQUIRE(traf.header.has_value());
        if (base == mb::BaseMode::Explicit) {
            CHECK(traf.header->flags == 0x1u);
            REQUIRE(traf.header->base_data_offset.has_value());
            CHECK(*traf.header->base_data_offset == built.manifest.tracks[0].ranges.at(0).offset);
            CHECK_FALSE(traf.header->default_base_is_moof);
            CHECK_FALSE(L.fr.uses_implicit_base);
        } else if (base == mb::BaseMode::DefaultBaseIsMoof) {
            CHECK(traf.header->flags == 0x20000u);
            CHECK(traf.header->default_base_is_moof);
            CHECK_FALSE(traf.header->base_data_offset.has_value());
            CHECK_FALSE(L.fr.uses_implicit_base);
        } else {
            CHECK(traf.header->flags == 0u);
            CHECK(L.fr.uses_implicit_base);
        }
        // the cursor reports the moof number in `chunk`
        const ag4::Mp4SampleList list = locate(L, 1);
        REQUIRE(list.samples.size() == 10);
        CHECK(list.samples[0].chunk == 1);
        CHECK(list.samples[3].chunk == 1);
        CHECK(list.samples[4].chunk == 2);
        CHECK(list.samples[9].chunk == 3);
    }
}

TEST_CASE("explicit base data offset wins over default-base-is-moof", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 6);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {3, 3}, mb::BaseMode::Explicit);
    mb::Built built = mb::file_of(m);
    // set the flag 0x020000 as well: the layout does not change, the explicit offset stays the base
    for (size_t n = 0; n < 2; ++n) {
        const size_t at = box_start(built.bytes, "tfhd", n);
        built.bytes[at + 9] = static_cast<std::byte>(0x02);   // the flags are the bytes 9..11 of the box (size, type, version, flags)
    }
    Loaded L(built.bytes);
    CHECK(has_issue(L.fr.issues, "both base-data-offset-present and default-base-is-moof", Severity::Info));
    REQUIRE(L.fr.moofs[0].trafs[0].header.has_value());
    CHECK(L.fr.moofs[0].trafs[0].header->flags == 0x20001u);
    expect_track(L, built, 0, t);
}

TEST_CASE("the implicit base restarts at the start of every moof", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 9);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {3, 3, 3}, mb::BaseMode::DefaultBaseIsMoof);
    mb::Built built = mb::file_of(m);
    // the same data offsets (relative to each moof) with the flag 0x020000 cleared: the base is whatever the implicit rule says
    for (size_t n = 0; n < 3; ++n) {
        const size_t at = box_start(built.bytes, "tfhd", n);
        built.bytes[at + 9] = std::byte{0};
    }
    {
        Loaded L(built.bytes);
        CHECK(L.fr.uses_implicit_base);
        expect_track(L, built, 0, t);
    }
    // a `free` box between the first fragment and the second: the end of the previous run is no longer the start of the moof, the base still is
    size_t first_mdat_end = 0;
    for (const Top& b : top_boxes(built.bytes))
        if (b.type == "mdat") {
            first_mdat_end = b.start + b.size;
            break;
        }
    REQUIRE(first_mdat_end != 0);
    const Bytes gap = mb::box("free", mb::zeros(8));   // 16 bytes
    mb::Built gapped = built;
    gapped.bytes.insert(gapped.bytes.begin() + static_cast<std::ptrdiff_t>(first_mdat_end), gap.begin(), gap.end());
    for (mb::Range& r : gapped.manifest.tracks[0].ranges)
        if (r.offset >= first_mdat_end) r.offset += gap.size();
    Loaded L(gapped.bytes);
    expect_track(L, gapped, 0, t);
}

TEST_CASE("data_offset: absent in the first run (explicit base) and in later runs, negative", "[mp4][fragments]") {
    // a run without data_offset follows the previous run of its traf; the first one starts at the base
    const mb::TrackSpec t = track_with(1, 9);
    mb::MovieSpec m = isom({t});
    mb::FragmentSpec f;
    mb::TrafSpec tf;
    tf.base = mb::BaseMode::Explicit;
    mb::RunSpec r1, r2, r3;
    r1.count = 3;
    r1.data_offset = false;
    r2.count = 4;
    r2.data_offset = false;
    r3.count = 2;
    tf.runs = {r1, r2, r3};
    f.trafs = {tf};
    m.fragments = {f};
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    expect_track(L, built, 0, t);
    REQUIRE(L.fr.moofs[0].trafs[0].runs.size() == 3);
    CHECK_FALSE(L.fr.moofs[0].trafs[0].runs[0].data_offset.has_value());
    CHECK(L.fr.moofs[0].trafs[0].runs[2].data_offset.has_value());
}

TEST_CASE("data_offset is signed: a base behind the data and a negative offset", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 6);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {6}, mb::BaseMode::Explicit);
    mb::Built built = mb::file_of(m);
    uint64_t total = 0;
    for (const mb::Sample& s : t.samples) total += s.data.size();
    const uint64_t data_start = built.manifest.tracks[0].ranges.at(0).offset;
    const size_t tfhd_at = box_start(built.bytes, "tfhd");
    const size_t trun_at = box_start(built.bytes, "trun");
    REQUIRE(be32_at(built.bytes, trun_at + 16) == 0u);   // the explicit base is the data: offset 0
    put64(built.bytes, tfhd_at + 16, data_start + total);                     // the base is now behind the data ...
    put32(built.bytes, trun_at + 16, static_cast<uint32_t>(-static_cast<int32_t>(total)));   // ... and the offset leads back
    Loaded L(built.bytes);
    expect_track(L, built, 0, t);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// trun: every flag
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("trun: every combination of the per-sample fields, first_sample_flags and data_offset", "[mp4][fragments]") {
    constexpr uint32_t kFirst = 0x02000000, kDefault = 0x01010101, kTrex = 0x77777777;
    for (unsigned mask = 0; mask < 16; ++mask) {
        for (int with_first = 0; with_first < 2; ++with_first) {
            for (int with_offset = 0; with_offset < 2; ++with_offset) {
                CAPTURE(mask, with_first, with_offset);
                const bool dur = (mask & 1) != 0, size = (mask & 2) != 0, flags = (mask & 4) != 0, cto = (mask & 8) != 0;
                mb::TrackSpec t = track_with(1, 6, size, dur);
                t.trex_flags = kTrex;
                mb::MovieSpec m = isom({t});
                mb::FragmentSpec f;
                mb::TrafSpec tf;
                tf.base = with_offset != 0 ? mb::BaseMode::DefaultBaseIsMoof : mb::BaseMode::Explicit;
                tf.default_flags = kDefault;
                if (!dur) tf.default_duration = 1024;
                if (!size) tf.default_size = 6;
                mb::RunSpec r;
                r.count = 6;
                r.data_offset = with_offset != 0;
                r.duration = dur;
                r.size = size;
                r.flags = flags;
                r.composition_offset = cto;
                r.version = cto ? 1 : 0;
                if (with_first != 0) r.first_sample_flags = kFirst;
                r.sample_flags = {0xA0000001, 0xA0000002, 0xA0000003, 0xA0000004, 0xA0000005, 0xA0000006};
                r.composition_offsets = {7, -8, 9, -10, 11, -12};
                tf.runs = {r};
                f.trafs = {tf};
                m.fragments = {f};
                const mb::Built built = mb::file_of(m);
                Loaded L(built.bytes);
                // the flags of the box as the digest defines them
                const uint32_t want_flags = (with_offset != 0 ? 0x1u : 0u) | (with_first != 0 ? 0x4u : 0u) | (dur ? 0x100u : 0u) | (size ? 0x200u : 0u) |
                                            (flags ? 0x400u : 0u) | (cto ? 0x800u : 0u);
                REQUIRE(L.fr.moofs.size() == 1);
                REQUIRE(L.fr.moofs[0].trafs.size() == 1);
                REQUIRE(L.fr.moofs[0].trafs[0].runs.size() == 1);
                const ag4::Mp4TrackRun& run = L.fr.moofs[0].trafs[0].runs[0];
                CHECK(run.flags == want_flags);
                CHECK(run.entry_size == 4u * ((dur ? 1 : 0) + (size ? 1 : 0) + (flags ? 1 : 0) + (cto ? 1 : 0)));
                CHECK(run.usable);
                CHECK(run.sample_count == 6);
                CHECK(run.version == (cto ? 1 : 0));
                CHECK(run.data_offset.has_value() == (with_offset != 0));
                CHECK(run.first_sample_flags.has_value() == (with_first != 0));
                // the samples, with the flags and composition offsets the cursor reports
                ag4::Budget b(L.limits);
                ag4::Mp4FragmentCursor cur(L.src, L.fr, 1, b);
                Mp4Sample s;
                size_t i = 0;
                while (cur.next(s)) {
                    REQUIRE(i < 6);
                    REQUIRE(s.size == t.samples[i].data.size());
                    CHECK(s.duration == t.samples[i].duration);
                    REQUIRE(s.offset + s.size <= built.bytes.size());
                    CHECK(Bytes(built.bytes.begin() + static_cast<std::ptrdiff_t>(s.offset), built.bytes.begin() + static_cast<std::ptrdiff_t>(s.offset + s.size)) ==
                          t.samples[i].data);
                    const ag4::Mp4FragmentSampleInfo& info = cur.info();
                    CHECK(info.sample_flags_known);
                    const uint32_t want = (i == 0 && with_first != 0) ? kFirst : flags ? r.sample_flags[i] : kDefault;
                    CHECK(info.sample_flags == want);
                    CHECK(info.composition_offset == (cto ? r.composition_offsets[i] : 0));
                    CHECK(info.first_in_run == (i == 0));
                    ++i;
                }
                CHECK(cur.problem() == Mp4SampleProblem::None);
                CHECK(i == 6);
            }
        }
    }
}

TEST_CASE("trun version 0: the composition offset is unsigned", "[mp4][fragments]") {
    mb::TrackSpec t = track_with(1, 2);
    mb::MovieSpec m = isom({t});
    mb::FragmentSpec f;
    mb::TrafSpec tf;
    mb::RunSpec r;
    r.count = 2;
    r.composition_offset = true;
    r.version = 0;
    r.composition_offsets = {5, -3};   // stored as 0x00000005 and 0xFFFFFFFD
    tf.runs = {r};
    f.trafs = {tf};
    m.fragments = {f};
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    ag4::Budget b(L.limits);
    ag4::Mp4FragmentCursor cur(L.src, L.fr, 1, b);
    Mp4Sample s;
    REQUIRE(cur.next(s));
    CHECK(cur.info().composition_offset == 5);
    REQUIRE(cur.next(s));
    CHECK(cur.info().composition_offset == 4294967293ll);
}

TEST_CASE("the defaults: tfhd wins over trex, trex fills what both leave out", "[mp4][fragments]") {
    // the samples have the tfhd values; the trex values differ and must not be used
    {
        mb::TrackSpec t = track_with(1, 5, false, false);
        t.trex_duration = 999;
        t.trex_size = 99;
        t.trex_flags = 0x55555555;
        mb::MovieSpec m = isom({t});
        add_fragments(m, 0, {5}, mb::BaseMode::DefaultBaseIsMoof);
        auto& tf = m.fragments[0].trafs[0];
        tf.default_duration = 1024;
        tf.default_size = 6;
        tf.default_flags = 0x33333333;
        tf.runs[0].duration = tf.runs[0].size = false;
        const mb::Built built = mb::file_of(m);
        Loaded L(built.bytes);
        expect_track(L, built, 0, t);
        ag4::Budget b(L.limits);
        ag4::Mp4FragmentCursor cur(L.src, L.fr, 1, b);
        Mp4Sample s;
        REQUIRE(cur.next(s));
        CHECK(cur.info().sample_flags == 0x33333333);
        CHECK(cur.info().sample_flags_known);
    }
    // only trex has them
    {
        mb::TrackSpec t = track_with(1, 5, false, false);
        t.trex_duration = 1024;
        t.trex_size = 6;
        t.trex_flags = 0x55555555;
        mb::MovieSpec m = isom({t});
        add_fragments(m, 0, {5}, mb::BaseMode::DefaultBaseIsMoof);
        m.fragments[0].trafs[0].runs[0].duration = m.fragments[0].trafs[0].runs[0].size = false;
        const mb::Built built = mb::file_of(m);
        Loaded L(built.bytes);
        expect_track(L, built, 0, t);
        ag4::Budget b(L.limits);
        ag4::Mp4FragmentCursor cur(L.src, L.fr, 1, b);
        Mp4Sample s;
        REQUIRE(cur.next(s));
        CHECK(cur.info().sample_flags == 0x55555555);
        CHECK(s.description == 1);   // the trex default_sample_description_index
    }
    // the sample description index of the tfhd (flag 0x2) wins over the one of the trex
    {
        mb::TrackSpec t = track_with(1, 3);
        mb::MovieSpec m = isom({t});
        add_fragments(m, 0, {3}, mb::BaseMode::DefaultBaseIsMoof);
        m.fragments[0].trafs[0].sample_description_index = true;
        mb::Built built = mb::file_of(m);
        const size_t at = box_start(built.bytes, "tfhd");
        REQUIRE(be32_at(built.bytes, at + 8) == 0x20002u);
        put32(built.bytes, at + 16, 7);   // the index follows the track ID
        Loaded L(built.bytes);
        REQUIRE(L.fr.moofs[0].trafs[0].header->sample_description_index.has_value());
        CHECK(*L.fr.moofs[0].trafs[0].header->sample_description_index == 7);
        const ag4::Mp4SampleList list = locate(L, 1);
        REQUIRE(list.samples.size() == 3);
        CHECK(list.samples[0].description == 7);
    }
    // the run's own values win over the defaults
    {
        mb::TrackSpec t = track_with(1, 4);
        t.trex_duration = 1;
        t.trex_size = 1;
        mb::MovieSpec m = isom({t});
        add_fragments(m, 0, {4}, mb::BaseMode::DefaultBaseIsMoof);
        m.fragments[0].trafs[0].default_duration = 2;
        m.fragments[0].trafs[0].default_size = 2;
        const mb::Built built = mb::file_of(m);
        Loaded L(built.bytes);
        expect_track(L, built, 0, t);
    }
}

TEST_CASE("a duration or size that nothing gives cannot be located", "[mp4][fragments]") {
    // no mvex, so no trex; the run leaves the duration out and the tfhd has no default
    mb::TrackSpec t = track_with(1, 4, true, false);
    for (auto& s : t.samples) s.duration = 0;   // the builder wants the omitted value to equal the default it knows (0 without trex)
    mb::MovieSpec m = isom({t});
    m.fragment_options.mvex = false;
    add_fragments(m, 0, {4}, mb::BaseMode::DefaultBaseIsMoof);
    m.fragments[0].trafs[0].runs[0].duration = false;
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    CHECK_FALSE(L.fr.fragmented);
    CHECK(has_issue(L.fr.issues, "has no 'mvex'"));
    const ag4::Mp4SampleList list = locate(L, 1);
    CHECK(list.problem == Mp4SampleProblem::MissingDefault);
    CHECK(list.samples.empty());
    CHECK_FALSE(list.complete);
    // the size the same way
    mb::TrackSpec t2 = track_with(1, 4, false, true);
    for (auto& s : t2.samples) s.data.resize(0);
    mb::MovieSpec m2 = isom({t2});
    m2.fragment_options.mvex = false;
    add_fragments(m2, 0, {4}, mb::BaseMode::DefaultBaseIsMoof);
    m2.fragments[0].trafs[0].runs[0].size = false;
    const mb::Built built2 = mb::file_of(m2);
    Loaded L2(built2.bytes);
    CHECK(locate(L2, 1).problem == Mp4SampleProblem::MissingDefault);
}

TEST_CASE("a moof without mvex in moov is reported and its samples are still located", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 8);
    mb::MovieSpec m = isom({t});
    m.fragment_options.mvex = false;
    add_fragments(m, 0, {4, 4}, mb::BaseMode::DefaultBaseIsMoof);
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    CHECK_FALSE(L.fr.fragmented);
    CHECK_FALSE(L.fr.mvex.has_value());
    CHECK(has_issue(L.fr.issues, "'moof' in a file whose 'moov' has no 'mvex'"));
    expect_track(L, built, 0, t);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Several tracks, several runs, empty trafs
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("two tracks per moof, in every base rule; the implicit base needs the run ends of the other track", "[mp4][fragments]") {
    for (mb::BaseMode base : {mb::BaseMode::Explicit, mb::BaseMode::DefaultBaseIsMoof, mb::BaseMode::Implicit}) {
        for (int defaults : {0, 1}) {   // 1: the first track leaves the sizes to its tfhd, so the other track's base needs count x default
            CAPTURE(static_cast<int>(base), defaults);
            const mb::TrackSpec a = track_with(1, 8, defaults == 0, true, 0);
            const mb::TrackSpec b = track_with(2, 8, true, true, 31);
            mb::MovieSpec m = isom({a, b});
            for (unsigned fi = 0; fi < 2; ++fi) {
                mb::FragmentSpec f;
                f.sequence = fi + 1;
                for (size_t k = 0; k < 2; ++k) {
                    mb::TrafSpec tf;
                    tf.track_index = k;
                    tf.base = base;
                    mb::RunSpec r;
                    r.count = 4;
                    if (k == 0 && defaults == 1) {
                        tf.default_size = 6;
                        r.size = false;
                    }
                    tf.runs = {r};
                    f.trafs.push_back(tf);
                }
                m.fragments.push_back(f);
            }
            const mb::Built built = mb::file_of(m);
            Loaded L(built.bytes, {1, 2});
            REQUIRE(L.fr.moofs.size() == 2);
            REQUIRE(L.fr.moofs[0].trafs.size() == 2);
            for (uint32_t id : {1u, 2u}) {
                ag4::Budget bud(L.limits);
                const ag4::Mp4SampleList list = ag4::locate_fragment_samples(L.src, L.fr, id, bud);
                const mb::TrackSpec& t = id == 1 ? a : b;
                REQUIRE(list.problem == Mp4SampleProblem::None);
                REQUIRE(list.samples.size() == 8);
                for (size_t i = 0; i < 8; ++i) {
                    REQUIRE(list.samples[i].size == t.samples[i].data.size());
                    REQUIRE(list.samples[i].offset + list.samples[i].size <= built.bytes.size());
                    CHECK(Bytes(built.bytes.begin() + static_cast<std::ptrdiff_t>(list.samples[i].offset),
                                built.bytes.begin() + static_cast<std::ptrdiff_t>(list.samples[i].offset + list.samples[i].size)) == t.samples[i].data);
                }
                if (base == mb::BaseMode::Implicit) {
                    // the ends of the other track's runs were read as well: 8 samples of the other track are charged on top of the own 8
                    CHECK(bud.mp4_sample_ranges.used() == 16);
                } else {
                    CHECK(bud.mp4_sample_ranges.used() == 8);
                }
            }
            // the cursor tells the traf of the samples
            ag4::Budget bud(L.limits);
            ag4::Mp4FragmentCursor cur(L.src, L.fr, 2, bud);
            Mp4Sample s;
            REQUIRE(cur.next(s));
            CHECK(cur.info().traf_index == 1);
            CHECK(cur.info().run_index == 0);
            CHECK(s.chunk == 1);
        }
    }
}

TEST_CASE("several runs of a traf and several trafs of one track in a moof", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 12);
    mb::MovieSpec m = isom({t});
    mb::FragmentSpec f;
    for (size_t k = 0; k < 2; ++k) {   // two trafs of the same track in one moof, two runs each
        mb::TrafSpec tf;
        tf.base = mb::BaseMode::DefaultBaseIsMoof;
        mb::RunSpec r1, r2;
        r1.count = 2;
        r2.count = 4;
        tf.runs = {r1, r2};
        f.trafs.push_back(tf);
    }
    m.fragments = {f};
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    expect_track(L, built, 0, t);
    ag4::Budget b(L.limits);
    ag4::Mp4FragmentCursor cur(L.src, L.fr, 1, b);
    Mp4Sample s;
    std::vector<std::pair<uint32_t, uint32_t>> where;   // traf, run
    while (cur.next(s)) where.push_back({cur.info().traf_index, cur.info().run_index});
    REQUIRE(where.size() == 12);
    CHECK(where[0] == std::make_pair(0u, 0u));
    CHECK(where[2] == std::make_pair(0u, 1u));
    CHECK(where[6] == std::make_pair(1u, 0u));
    CHECK(where[8] == std::make_pair(1u, 1u));
}

TEST_CASE("duration-is-empty: a traf without samples", "[mp4][fragments]") {
    mb::TrackSpec a = track_with(1, 8);
    mb::TrackSpec b = track_with(2, 0);
    mb::MovieSpec m = isom({a, b});
    for (unsigned fi = 0; fi < 2; ++fi) {
        mb::FragmentSpec f;
        f.sequence = fi + 1;
        mb::TrafSpec t0;
        mb::RunSpec r;
        r.count = 4;
        t0.runs = {r};
        mb::TrafSpec t1;
        t1.track_index = 1;
        t1.duration_is_empty = true;
        f.trafs = {t0, t1};
        m.fragments.push_back(f);
    }
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes, {1, 2});
    expect_track(L, built, 0, a);
    REQUIRE(L.fr.moofs[0].trafs.size() == 2);
    const ag4::Mp4TrackFragment& empty = L.fr.moofs[0].trafs[1];
    REQUIRE(empty.header.has_value());
    CHECK(empty.header->duration_is_empty);
    CHECK((empty.header->flags & ag4::kTfhdDurationIsEmpty) != 0);
    CHECK(empty.runs.empty());
    const ag4::Mp4SampleList list = locate(L, 2);
    CHECK(list.complete);
    CHECK(list.samples.empty());
    CHECK_FALSE(has_issue(L.fr.issues, "duration-is-empty"));
}

TEST_CASE("duration-is-empty with samples in the trun is reported", "[mp4][fragments]") {
    const Bytes payload = patterned(12);
    const Bytes file = hand_file(
        [&](int32_t offset) {
            return mb::cat({tfhd_box(ag4::kTfhdDurationIsEmpty | ag4::kTfhdDefaultBaseIsMoof | ag4::kTfhdDefaultSampleDuration | ag4::kTfhdDefaultSampleSize,
                                     mb::cat({mb::u32(10), mb::u32(4)})),
                            trun_box(0, ag4::kTrunDataOffset, 3, offset, std::nullopt, {})});
        },
        payload);
    Loaded L(file);
    CHECK(has_issue(L.fr.issues, "duration-is-empty"));
    // the samples are still located (nothing is guessed away, the run says what it says)
    const ag4::Mp4SampleList list = locate(L, 1);
    CHECK(list.complete);
    CHECK(list.samples.size() == 3);
}

TEST_CASE("a traf for a track the movie does not have", "[mp4][fragments]") {
    const mb::TrackSpec a = track_with(1, 4);
    const mb::TrackSpec b = track_with(2, 4);
    mb::MovieSpec m = isom({a, b});
    add_fragments(m, 0, {4}, mb::BaseMode::DefaultBaseIsMoof);
    add_fragments(m, 1, {4}, mb::BaseMode::DefaultBaseIsMoof);
    const mb::Built built = mb::file_of(m);
    {
        Loaded L(built.bytes, {1, 2});
        CHECK_FALSE(has_issue(L.fr.issues, "does not have"));
    }
    {
        Loaded L(built.bytes, {1});   // the movie lists track 1 only
        CHECK(has_issue(L.fr.issues, "'traf' for the track 2, which the movie does not have"));
        CHECK_FALSE(has_issue(L.fr.issues, "'traf' for the track 1"));
        expect_track(L, built, 0, a);
    }
    {
        Loaded L(built.bytes, {});   // empty: not checked
        CHECK_FALSE(has_issue(L.fr.issues, "does not have"));
        const ag4::Mp4SampleList none = locate(L, 99);   // a track without trafs: nothing, nothing wrong
        CHECK(none.complete);
        CHECK(none.samples.empty());
    }
    {
        // mvex without a trex for the track of the traf
        Bytes f = built.bytes;
        const size_t at = box_start(f, "trex", 1);   // the second trex: its track ID 2 becomes 5
        put32(f, at + 12, 5);
        Loaded L(f, {1, 2});
        CHECK(has_issue(L.fr.issues, "no 'trex' for the track 2"));
        expect_track(L, built, 1, b);   // the tfhd and the runs have everything
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// tfdt
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("tfdt in both versions is the sum of the earlier durations", "[mp4][fragments]") {
    for (int version : {0, 1}) {
        const mb::TrackSpec t = track_with(1, 9);
        mb::MovieSpec m = isom({t});
        add_fragments(m, 0, {3, 3, 3}, mb::BaseMode::DefaultBaseIsMoof, version);
        const mb::Built built = mb::file_of(m);
        Loaded L(built.bytes);
        REQUIRE(L.fr.moofs.size() == 3);
        uint64_t sum = 0;
        for (size_t fi = 0; fi < 3; ++fi) {
            REQUIRE(L.fr.moofs[fi].trafs.size() == 1);
            REQUIRE(L.fr.moofs[fi].trafs[0].base_media_decode_time.has_value());
            CHECK(*L.fr.moofs[fi].trafs[0].base_media_decode_time == sum);
            for (size_t i = fi * 3; i < fi * 3 + 3; ++i) sum += t.samples[i].duration;
        }
    }
    // none
    const mb::TrackSpec t = track_with(1, 3);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {3}, mb::BaseMode::DefaultBaseIsMoof, -1);
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    CHECK_FALSE(L.fr.moofs[0].trafs[0].base_media_decode_time.has_value());
}

TEST_CASE("tfdt: a version 1 time beyond 32 bits and a short or unknown one", "[mp4][fragments]") {
    const Bytes big = mb::full_box("tfdt", 1, 0, mb::u64(0x123456789ABCull));
    auto read = [&](const Bytes& box, Mp4Issues& issues) {
        ag4::MemorySource src(box);
        ag4::Limits lim;
        ag4::Budget bud(lim);
        const ag4::Mp4Walk w = ag4::walk_boxes(src, {0, box.size()}, 0, 0, lim, bud);
        REQUIRE(w.boxes.size() == 1);
        return ag4::read_tfdt(src, w.boxes[0], "moof/traf/tfdt", issues);
    };
    Mp4Issues issues;
    REQUIRE(read(big, issues).has_value());
    CHECK(*read(big, issues) == 0x123456789ABCull);
    CHECK_FALSE(read(mb::full_box("tfdt", 1, 0, mb::u32(5)), issues).has_value());
    CHECK(has_issue(issues, "'tfdt' has 8 bytes, 12 are needed"));
    CHECK_FALSE(read(mb::full_box("tfdt", 2, 0, mb::u64(5)), issues).has_value());
    CHECK(has_issue(issues, "version 2"));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Inconsistencies
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("trun data past the file, before the file, or outside every mdat", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 8);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {4, 4}, mb::BaseMode::DefaultBaseIsMoof);
    const mb::Built built = mb::file_of(m);
    const size_t second_trun = box_start(built.bytes, "trun", 1);
    const size_t offset_field = second_trun + 16;   // size, type, version/flags, count, data_offset
    REQUIRE(be32_at(built.bytes, second_trun + 8) == 0x000301u);   // data offset + duration + size
    {   // past the end of the file: the first fragment's samples are delivered, then the problem
        Bytes f = built.bytes;
        put32(f, offset_field, 0x7FFFFFF0);
        Loaded L(f);
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.problem == Mp4SampleProblem::PastFile);
        CHECK(list.samples.size() == 4);
        CHECK_FALSE(list.complete);
        ag4::Budget b(L.limits);
        ag4::Mp4FragmentCursor cur(L.src, L.fr, 1, b);
        Mp4Sample s;
        size_t n = 0;
        while (cur.next(s)) ++n;
        CHECK(n == 4);
        CHECK(cur.problem() == Mp4SampleProblem::PastFile);
        CHECK_FALSE(cur.next(s));   // stays ended
    }
    {   // samples without a byte are nowhere, so they are not missing either
        Bytes f = built.bytes;
        put32(f, offset_field, 0x7FFFFFF0);
        for (size_t i = 0; i < 4; ++i) put32(f, offset_field + 8 + 8 * i, 0);
        Loaded L(f);
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.problem == Mp4SampleProblem::None);
        CHECK(list.samples.size() == 8);
        CHECK(list.complete);
    }
    // Decision 17 (owner, 2026-10-15; corpus bytewise_frag_samples_before_moof, _frag_samples_outside_mdat): samples inside the file but outside
    // every mdat are located like any other (the reader warns); before, they ended the samples (OutsideMdat) and the file had no digest.
    {   // inside the file but in the moof: outside every mdat
        Bytes f = built.bytes;
        put32(f, offset_field, 0);
        Loaded L(f);
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.problem == Mp4SampleProblem::None);
        CHECK(list.complete);
        REQUIRE(list.samples.size() == 8);
        CHECK(list.samples[4].offset == box_start(f, "moof", 1));
    }
    {   // the last sample sticks out of the mdat by one byte (but stays in the file): another box follows
        Bytes f = built.bytes;
        const std::vector<Top> top = top_boxes(f);
        const Top& last_mdat = top.back();
        REQUIRE(last_mdat.type == "mdat");
        // move the second run 1 byte further: its last sample ends one byte behind the mdat; the file grows by one byte so the sample is inside the file
        f.push_back(std::byte{0x99});
        put32(f, offset_field, be32_at(f, offset_field) + 1);
        Loaded L(f);
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.problem == Mp4SampleProblem::None);
        REQUIRE(list.samples.size() == 8);
        CHECK(list.samples[7].offset + list.samples[7].size == f.size());
    }
    {   // a negative data offset: 16 bytes before the second moof, the tail of the first mdat; the run leaves the mdat through the moof
        Bytes f = built.bytes;
        put32(f, offset_field, 0xFFFFFFF0);
        Loaded L(f);
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.problem == Mp4SampleProblem::None);
        CHECK(list.samples.size() == 8);
    }
}

TEST_CASE("base data offset arithmetic never wraps", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 4);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {4}, mb::BaseMode::Explicit);
    const mb::Built built = mb::file_of(m);
    const size_t tfhd_at = box_start(built.bytes, "tfhd");
    const size_t trun_at = box_start(built.bytes, "trun");
    {   // base + data_offset overflows
        Bytes f = built.bytes;
        put64(f, tfhd_at + 16, 0xFFFFFFFFFFFFFFF0ull);
        put32(f, trun_at + 16, 0x100);
        Loaded L(f);
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.problem == Mp4SampleProblem::OffsetOverflow);
        CHECK(list.samples.empty());
    }
    {   // the start fits, start + size does not
        Bytes f = built.bytes;
        put64(f, tfhd_at + 16, 0xFFFFFFFFFFFFFFFEull);
        put32(f, trun_at + 16, 0);
        Loaded L(f);
        CHECK(locate(L, 1).problem == Mp4SampleProblem::OffsetOverflow);
    }
    {   // a negative data offset below zero
        Bytes f = built.bytes;
        put64(f, tfhd_at + 16, 4);
        put32(f, trun_at + 16, 0xFFFFFF00);
        Loaded L(f);
        CHECK(locate(L, 1).problem == Mp4SampleProblem::OffsetOverflow);
    }
}

TEST_CASE("trun that does not fit its box: sample count overflow, short entries, unknown version", "[mp4][fragments]") {
    const Bytes payload = patterned(64);
    const uint32_t both = ag4::kTrunDataOffset | ag4::kTrunSampleDuration | ag4::kTrunSampleSize;
    // a good run first, then the broken one: the samples of the first are delivered, then RunInconsistent
    auto entries = [](std::initializer_list<std::pair<uint32_t, uint32_t>> v) {
        Bytes b;
        for (auto [d, s] : v) mb::append(b, mb::cat({mb::u32(d), mb::u32(s)}));
        return b;
    };
    // the data offset is the same for every run here (the base is the moof start): build the file twice to learn the moof size
    auto build = [&](const std::function<Bytes(int32_t)>& second) {
        return hand_file(
            [&](int32_t offset) {
                return mb::cat({tfhd_box(ag4::kTfhdDefaultBaseIsMoof, {}), trun_box(0, both, 2, offset, std::nullopt, entries({{10, 4}, {11, 5}})), second(offset)});
            },
            payload);
    };
    {   // three samples declared, two present
        Loaded L(build([&](int32_t o) { return trun_box(0, both, 3, o, std::nullopt, entries({{1, 1}, {1, 1}})); }));
        CHECK(has_issue(L.fr.issues, "'trun' declares 3 samples of 8 bytes but holds 16 bytes"));
        REQUIRE(L.fr.moofs[0].trafs[0].runs.size() == 2);
        CHECK(L.fr.moofs[0].trafs[0].runs[0].usable);
        CHECK_FALSE(L.fr.moofs[0].trafs[0].runs[1].usable);
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.problem == Mp4SampleProblem::RunInconsistent);
        REQUIRE(list.samples.size() == 2);
        CHECK(list.samples[0].size == 4);
        CHECK(list.samples[1].size == 5);
        CHECK(list.samples[1].offset == list.samples[0].offset + 4);
    }
    {   // the largest sample count: the product with the entry size must not wrap
        Loaded L(build([&](int32_t o) { return trun_box(0, both, 0xFFFFFFFFu, o, std::nullopt, entries({{1, 1}})); }));
        CHECK(has_issue(L.fr.issues, "'trun' declares 4294967295 samples of 8 bytes"));
        CHECK(locate(L, 1).problem == Mp4SampleProblem::RunInconsistent);
    }
    {   // a version that is not defined
        Loaded L(build([&](int32_t o) { return trun_box(2, both, 1, o, std::nullopt, entries({{1, 1}})); }));
        CHECK(has_issue(L.fr.issues, "'trun' has version 2"));
        CHECK(locate(L, 1).problem == Mp4SampleProblem::RunInconsistent);
    }
    {   // a header that is cut: the flags promise a data offset, the box ends after the count
        Loaded L(build([&](int32_t) { return mb::full_box("trun", 0, ag4::kTrunDataOffset, mb::u32(1)); }));
        CHECK(has_issue(L.fr.issues, "'trun' has 8 bytes, 12 are needed"));
        CHECK(locate(L, 1).problem == Mp4SampleProblem::RunInconsistent);
    }
    {   // bytes behind the samples are reported and ignored
        Loaded L(build([&](int32_t o) { return trun_box(0, both, 1, o, std::nullopt, mb::cat({entries({{1, 2}}), mb::u32(0xDEADBEEF)})); }));
        CHECK(has_issue(L.fr.issues, "'trun' has 4 bytes behind its samples", Severity::Info));
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.complete);
        CHECK(list.samples.size() == 3);
    }
}

TEST_CASE("a huge sample count with defaults runs into the budget, not into memory or time", "[mp4][fragments]") {
    const Bytes payload = patterned(8);
    for (uint32_t count : {1000u, 0xFFFFFFFFu}) {
        const Bytes file = hand_file(
            [&](int32_t offset) {
                return mb::cat({tfhd_box(ag4::kTfhdDefaultBaseIsMoof | ag4::kTfhdDefaultSampleDuration | ag4::kTfhdDefaultSampleSize, mb::cat({mb::u32(1), mb::u32(0)})),
                                trun_box(0, ag4::kTrunDataOffset, count, offset, std::nullopt, {})});
            },
            payload);
        ag4::Limits lim;
        lim.max_mp4_sample_ranges = 500;
        Loaded L(file, {1}, lim);
        ag4::Budget b(lim);
        CHECK(status_of([&] { (void)ag4::locate_fragment_samples(L.src, L.fr, 1, b); }) == AG4_WORK_BUDGET_EXCEEDED);
        CHECK(b.mp4_sample_ranges.used() == 500);
    }
}

TEST_CASE("the budget counts one unit per sample", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 12);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {6, 6}, mb::BaseMode::DefaultBaseIsMoof);
    const mb::Built built = mb::file_of(m);
    ag4::Limits lim;
    lim.max_mp4_sample_ranges = 12;
    Loaded L(built.bytes, {1}, lim);
    {
        ag4::Budget b(lim);
        CHECK(status_of([&] { (void)ag4::locate_fragment_samples(L.src, L.fr, 1, b); }) == AG4_OK);
        CHECK(b.mp4_sample_ranges.used() == 12);
    }
    lim.max_mp4_sample_ranges = 11;
    {
        ag4::Budget b(lim);
        CHECK(status_of([&] { (void)ag4::locate_fragment_samples(L.src, L.fr, 1, b); }) == AG4_WORK_BUDGET_EXCEEDED);
        CHECK(b.mp4_sample_ranges.used() == 11);
    }
}

TEST_CASE("max_samples cuts the list and says so", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 10);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {5, 5}, mb::BaseMode::DefaultBaseIsMoof);
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    const ag4::Mp4SampleList cut = locate(L, 1, 5);
    CHECK(cut.samples.size() == 5);
    CHECK_FALSE(cut.complete);
    CHECK(cut.problem == Mp4SampleProblem::None);
    const ag4::Mp4SampleList exact = locate(L, 1, 10);
    CHECK(exact.samples.size() == 10);
    CHECK(exact.complete);
    const ag4::Mp4SampleList zero = locate(L, 1, 0);
    CHECK(zero.samples.empty());
    CHECK_FALSE(zero.complete);
}

TEST_CASE("tfhd that does not fit, a second tfhd, a traf without tfhd, undefined flags", "[mp4][fragments]") {
    const Bytes payload = patterned(16);
    {   // the flags promise a default duration, the box has no room for it
        const Bytes file = hand_file([&](int32_t o) { return mb::cat({tfhd_box(ag4::kTfhdDefaultSampleDuration, {}), trun_box(0, ag4::kTrunDataOffset, 0, o, std::nullopt, {})}); }, payload);
        Loaded L(file);
        CHECK(has_issue(L.fr.issues, "'tfhd' has 8 bytes, 12 are needed"));
        CHECK(has_issue(L.fr.issues, "without a usable 'tfhd'"));
        REQUIRE(L.fr.moofs.size() == 1);
        CHECK_FALSE(L.fr.moofs[0].trafs[0].header.has_value());
        const ag4::Mp4SampleList list = locate(L, 1);   // belongs to no track
        CHECK(list.complete);
        CHECK(list.samples.empty());
    }
    {   // the flags promise a sample description index, the box ends after the track ID
        const Bytes file = hand_file([&](int32_t o) { return mb::cat({tfhd_box(ag4::kTfhdSampleDescriptionIndex, {}), trun_box(0, ag4::kTrunDataOffset, 0, o, std::nullopt, {})}); }, payload);
        Loaded L(file);
        CHECK(has_issue(L.fr.issues, "'tfhd' has 8 bytes, 12 are needed"));
    }
    {   // no tfhd at all
        const Bytes file = hand_file([&](int32_t o) { return trun_box(0, ag4::kTrunDataOffset, 0, o, std::nullopt, {}); }, payload);
        Loaded L(file);
        CHECK(has_issue(L.fr.issues, "'traf' without 'tfhd'"));
    }
    {   // a second tfhd (another track) is ignored
        const Bytes file = hand_file(
            [&](int32_t o) {
                return mb::cat({tfhd_box(ag4::kTfhdDefaultBaseIsMoof | ag4::kTfhdDefaultSampleDuration | ag4::kTfhdDefaultSampleSize, mb::cat({mb::u32(1), mb::u32(4)}), 1),
                                tfhd_box(ag4::kTfhdDefaultBaseIsMoof, {}, 2), trun_box(0, ag4::kTrunDataOffset, 2, o, std::nullopt, {})});
            },
            payload);
        Loaded L(file);
        CHECK(has_issue(L.fr.issues, "a second 'tfhd'"));
        const ag4::Mp4SampleList list = locate(L, 1);
        CHECK(list.complete);
        CHECK(list.samples.size() == 2);
        CHECK(locate(L, 2).samples.empty());
    }
    {   // a trun in front of the tfhd, undefined flags, first_sample_flags together with per-sample flags
        const Bytes file = hand_file(
            [&](int32_t o) {
                return mb::cat({trun_box(0, ag4::kTrunDataOffset | ag4::kTrunFirstSampleFlags | ag4::kTrunSampleFlags | 0x80000, 1, o, 0x1234u, mb::u32(0x5678)),
                                tfhd_box(ag4::kTfhdDefaultBaseIsMoof | ag4::kTfhdDefaultSampleDuration | ag4::kTfhdDefaultSampleSize | 0x40000, mb::cat({mb::u32(1), mb::u32(4)}))});
            },
            payload);
        Loaded L(file);
        CHECK(has_issue(L.fr.issues, "'trun' in front of 'tfhd'", Severity::Info));
        CHECK(has_issue(L.fr.issues, "'tfhd' has the undefined flags 0x40000", Severity::Info));
        CHECK(has_issue(L.fr.issues, "'trun' has the undefined flags 0x80000", Severity::Info));
        CHECK(has_issue(L.fr.issues, "both first-sample-flags and per-sample flags", Severity::Info));
        ag4::Budget b(L.limits);
        ag4::Mp4FragmentCursor cur(L.src, L.fr, 1, b);
        Mp4Sample s;
        REQUIRE(cur.next(s));
        CHECK(cur.info().sample_flags == 0x1234u);   // the first sample takes the first_sample_flags
    }
    {   // track ID 0 and a tfhd of version 1
        const Bytes file = hand_file([&](int32_t o) { return mb::cat({tfhd_box(ag4::kTfhdDefaultBaseIsMoof, {}, 0), trun_box(0, ag4::kTrunDataOffset, 0, o, std::nullopt, {})}); }, payload);
        Loaded L(file);
        CHECK(has_issue(L.fr.issues, "track ID 0"));
        const Bytes v1 = hand_file([&](int32_t o) { return mb::cat({mb::full_box("tfhd", 1, 0, mb::u32(1)), trun_box(0, ag4::kTrunDataOffset, 0, o, std::nullopt, {})}); }, payload);
        Loaded L1(v1);
        CHECK(has_issue(L1.fr.issues, "'tfhd' has version 1"));
    }
}

TEST_CASE("moof: missing mfhd, no traf, sequence numbers", "[mp4][fragments]") {
    const Bytes payload = patterned(8);
    {
        const Bytes tr = mb::cat({tfhd_box(ag4::kTfhdDefaultBaseIsMoof, {}), trun_box(0, 0, 0, std::nullopt, std::nullopt, {})});
        const Bytes f = mb::cat({moof_with(tr, 1, false), mb::box("mdat", payload)});
        Loaded L(f);
        CHECK(has_issue(L.fr.issues, "'moof' without a usable 'mfhd'"));
        CHECK_FALSE(L.fr.moofs[0].has_mfhd);
    }
    {
        const Bytes f = mb::cat({mb::box("moof", mb::full_box("mfhd", 0, 0, mb::u32(4))), mb::box("mdat", payload)});
        Loaded L(f);
        CHECK(has_issue(L.fr.issues, "'moof' without 'traf'", Severity::Info));
        CHECK(L.fr.moofs[0].has_mfhd);
        CHECK(L.fr.moofs[0].sequence_number == 4);
    }
    {   // 5 then 3
        const Bytes tr = mb::cat({tfhd_box(ag4::kTfhdDefaultBaseIsMoof, {}), trun_box(0, 0, 0, std::nullopt, std::nullopt, {})});
        const Bytes f = mb::cat({moof_with(tr, 5), moof_with(tr, 3)});
        Loaded L(f);
        CHECK(has_issue(L.fr.issues, "sequence number 3 does not follow 5", Severity::Info));
    }
    {   // increasing numbers are fine
        const Bytes tr = mb::cat({tfhd_box(ag4::kTfhdDefaultBaseIsMoof, {}), trun_box(0, 0, 0, std::nullopt, std::nullopt, {})});
        const Bytes f = mb::cat({moof_with(tr, 3), moof_with(tr, 5)});
        Loaded L(f);
        CHECK_FALSE(has_issue(L.fr.issues, "does not follow", Severity::Info));
    }
}

TEST_CASE("the mdat payloads are collected", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 6);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {2, 2, 2}, mb::BaseMode::DefaultBaseIsMoof);
    const mb::Built built = mb::file_of(m);
    Loaded L(built.bytes);
    std::vector<std::pair<uint64_t, uint64_t>> want;
    for (const Top& b : top_boxes(built.bytes))
        if (b.type == "mdat") want.push_back({b.start + 8, b.size - 8});
    REQUIRE(L.fr.mdats.size() == want.size());
    REQUIRE(want.size() == 3);
    for (size_t i = 0; i < want.size(); ++i) {
        CHECK(L.fr.mdats[i].offset == want[i].first);
        CHECK(L.fr.mdats[i].length == want[i].second);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// sidx
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("sidx in both versions: the references point at the moofs", "[mp4][fragments]") {
    for (unsigned version : {0u, 1u}) {
        const mb::TrackSpec t = track_with(1, 12);
        mb::MovieSpec m = isom({t});
        add_fragments(m, 0, {4, 5, 3}, mb::BaseMode::DefaultBaseIsMoof);
        m.fragment_options.sidx = true;
        m.fragment_options.sidx_version = version;
        const mb::Built built = mb::file_of(m);
        Loaded L(built.bytes);
        REQUIRE(L.fr.sidx.size() == 1);
        const ag4::Mp4Sidx& s = L.fr.sidx[0];
        CHECK(s.version == version);
        CHECK(s.reference_id == 1);
        CHECK(s.timescale == 44100);
        CHECK(s.earliest_presentation_time == 0);
        CHECK(s.first_offset == 0);
        CHECK(s.declared_references == 3);
        // the anchor is the first byte behind the sidx: where the first moof starts
        std::vector<Top> moofs;
        size_t sidx_end = 0;
        for (const Top& b : top_boxes(built.bytes)) {
            if (b.type == "moof") moofs.push_back(b);
            if (b.type == "sidx") sidx_end = b.start + b.size;
        }
        REQUIRE(moofs.size() == 3);
        CHECK(s.anchor == sidx_end);
        REQUIRE(s.references.size() == 3);
        const std::vector<size_t> counts = {4, 5, 3};
        size_t first = 0;
        for (size_t i = 0; i < 3; ++i) {
            const ag4::Mp4SidxReference& r = s.references[i];
            CHECK_FALSE(r.points_to_sidx);
            CHECK(r.offset_ok);
            CHECK(r.offset == moofs[i].start);
            // moof + mdat
            const size_t next_start = i + 1 < 3 ? moofs[i + 1].start : built.bytes.size();
            CHECK(r.referenced_size == next_start - moofs[i].start);
            CHECK(r.referenced_size == built.manifest.sidx_refs.at(i).size);
            uint64_t dur = 0;
            for (size_t k = first; k < first + counts[i]; ++k) dur += t.samples[k].duration;
            first += counts[i];
            CHECK(r.subsegment_duration == dur);
            CHECK(r.starts_with_sap);
            CHECK(r.sap_type == 1);
            CHECK(r.sap_delta_time == 0);
        }
    }
}

TEST_CASE("sidx: every field of a hand-made box, a reference to a sidx, boxes that do not fit", "[mp4][fragments]") {
    // version 1: reference_ID 7, timescale 90000, earliest 2^33 + 5, first_offset 100, reserved, 2 references
    const Bytes body = mb::cat({mb::u32(7), mb::u32(90000), mb::u64((1ull << 33) + 5), mb::u64(100), mb::u16(0), mb::u16(2),
                                mb::u32(0x80000000u | 1234), mb::u32(555), mb::u32(0xB0000007u),    // type 1 (a sidx), size 1234, SAP: 1, type 3, delta 7
                                mb::u32(0x40001000u), mb::u32(666), mb::u32(0x00000000u)});   // type 0, size with bit 30 set
    const Bytes box = mb::full_box("sidx", 1, 0, body);
    const Bytes file = mb::cat({mb::box("free", mb::zeros(10)), box});
    Loaded L(file);
    REQUIRE(L.fr.sidx.size() == 1);
    const ag4::Mp4Sidx& s = L.fr.sidx[0];
    CHECK(s.reference_id == 7);
    CHECK(s.timescale == 90000);
    CHECK(s.earliest_presentation_time == (1ull << 33) + 5);
    CHECK(s.first_offset == 100);
    CHECK(s.anchor == file.size());
    REQUIRE(s.references.size() == 2);
    CHECK(s.references[0].points_to_sidx);
    CHECK(s.references[0].referenced_size == 1234);
    CHECK(s.references[0].subsegment_duration == 555);
    CHECK(s.references[0].starts_with_sap);
    CHECK(s.references[0].sap_type == 3);
    CHECK(s.references[0].sap_delta_time == 7);
    CHECK(s.references[0].offset == file.size() + 100);
    CHECK(s.references[1].offset == file.size() + 100 + 1234);
    CHECK_FALSE(s.references[1].points_to_sidx);
    CHECK(s.references[1].referenced_size == 0x40001000u);
    CHECK_FALSE(s.references[1].starts_with_sap);
    CHECK(s.references[1].sap_type == 0);
    // more references declared than the box holds
    {
        const Bytes b3 = mb::full_box("sidx", 0, 0, mb::cat({mb::u32(1), mb::u32(1000), mb::u32(0), mb::u32(0), mb::u16(0), mb::u16(3), mb::u32(10), mb::u32(1), mb::u32(0)}));
        Loaded L3(b3);
        REQUIRE(L3.fr.sidx.size() == 1);
        CHECK(L3.fr.sidx[0].declared_references == 3);
        CHECK(L3.fr.sidx[0].references.size() == 1);
        CHECK(has_issue(L3.fr.issues, "'sidx' declares 3 references but the box holds 1"));
    }
    // a first_offset that overflows 64 bits with the anchor
    {
        const Bytes bo = mb::full_box("sidx", 1, 0, mb::cat({mb::u32(1), mb::u32(1000), mb::u64(0), mb::u64(0xFFFFFFFFFFFFFFF0ull), mb::u16(0), mb::u16(1), mb::u32(10), mb::u32(1), mb::u32(0)}));
        Loaded Lo(bo);
        REQUIRE(Lo.fr.sidx.size() == 1);
        REQUIRE(Lo.fr.sidx[0].references.size() == 1);
        CHECK_FALSE(Lo.fr.sidx[0].references[0].offset_ok);
    }
    // too short, unknown version
    {
        Loaded Ls(mb::full_box("sidx", 0, 0, mb::u32(1)));
        CHECK(Ls.fr.sidx.empty());
        CHECK(has_issue(Ls.fr.issues, "'sidx' has 8 bytes, 24 are needed"));
        Loaded Lv(mb::full_box("sidx", 2, 0, mb::zeros(40)));
        CHECK(Lv.fr.sidx.empty());
        CHECK(has_issue(Lv.fr.issues, "version 2"));
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// mfra
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mfra: tfra in both versions point at the moofs, mfro closes the file", "[mp4][fragments]") {
    for (int version : {0, 1}) {
        const mb::TrackSpec a = track_with(1, 8);
        const mb::TrackSpec b = track_with(2, 8);
        mb::MovieSpec m = isom({a, b});
        for (unsigned fi = 0; fi < 2; ++fi) {
            mb::FragmentSpec f;
            f.sequence = fi + 1;
            for (size_t k = 0; k < 2; ++k) {
                mb::TrafSpec tf;
                tf.track_index = k;
                tf.tfdt_version = 1;
                mb::RunSpec r;
                r.count = 4;
                tf.runs = {r};
                f.trafs.push_back(tf);
            }
            m.fragments.push_back(f);
        }
        m.fragment_options.mfra_tfra_version = version;
        const mb::Built built = mb::file_of(m);
        Loaded L(built.bytes, {1, 2});
        REQUIRE(L.fr.mfra.has_value());
        const ag4::Mp4Mfra& mf = *L.fr.mfra;
        CHECK(mf.has_mfro);
        CHECK(mf.mfro_consistent);
        CHECK(mf.mfro_size == mf.range.length);
        CHECK(mf.range.offset + mf.range.length == built.bytes.size());
        CHECK(mf.mfro_size == be32_at(built.bytes, built.bytes.size() - 4));
        CHECK_FALSE(has_issue(L.fr.issues, "no 'moof' starts"));
        std::vector<Top> moofs;
        for (const Top& t : top_boxes(built.bytes))
            if (t.type == "moof") moofs.push_back(t);
        REQUIRE(moofs.size() == 2);
        REQUIRE(mf.tfra.size() == 2);
        for (size_t k = 0; k < 2; ++k) {
            const ag4::Mp4Tfra& t = mf.tfra[k];
            CHECK(t.version == version);
            CHECK(t.track_id == k + 1);
            CHECK(t.length_size_of_traf_num == 0);
            CHECK(t.length_size_of_trun_num == 0);
            CHECK(t.length_size_of_sample_num == 0);
            CHECK(t.declared_entries == 2);
            REQUIRE(t.entries.size() == 2);
            const mb::TrackSpec& ts = k == 0 ? a : b;
            uint64_t sum = 0;
            for (size_t fi = 0; fi < 2; ++fi) {
                CHECK(t.entries[fi].time == sum);
                CHECK(t.entries[fi].moof_offset == moofs[fi].start);
                CHECK(t.entries[fi].traf_number == k + 1);   // the builder numbers the trafs of a moof 1, 2
                CHECK(t.entries[fi].trun_number == 1);
                CHECK(t.entries[fi].sample_number == 1);
                for (size_t i = fi * 4; i < fi * 4 + 4; ++i) sum += ts.samples[i].duration;
            }
        }
    }
}

TEST_CASE("tfra: the widths of the traf, trun and sample numbers, 64-bit fields", "[mp4][fragments]") {
    // version 1, traf number 2 bytes (stored 1), trun number 3 bytes (stored 2), sample number 4 bytes (stored 3): 16 + 9 = 25 bytes an entry
    const Bytes entries = mb::cat({mb::u64(0x1122334455ull), mb::u64(0x66778899AAull), mb::u16(0x0102), mb::u24(0x030405), mb::u32(0x06070809),
                                   mb::u64(7), mb::u64(8), mb::u16(9), mb::u24(10), mb::u32(11)});
    const Bytes tfra = mb::full_box("tfra", 1, 0, mb::cat({mb::u32(3), mb::u32((1u << 4) | (2u << 2) | 3u), mb::u32(2), entries}));
    const Bytes mfro = mb::full_box("mfro", 0, 0, mb::u32(8 + tfra.size() + 16));
    const Bytes file = mb::cat({mb::box("free", mb::zeros(20)), mb::box("mfra", mb::cat({tfra, mfro}))});
    Loaded L(file);
    REQUIRE(L.fr.mfra.has_value());
    REQUIRE(L.fr.mfra->tfra.size() == 1);
    const ag4::Mp4Tfra& t = L.fr.mfra->tfra[0];
    CHECK(t.track_id == 3);
    CHECK(t.length_size_of_traf_num == 1);
    CHECK(t.length_size_of_trun_num == 2);
    CHECK(t.length_size_of_sample_num == 3);
    REQUIRE(t.entries.size() == 2);
    CHECK(t.entries[0].time == 0x1122334455ull);
    CHECK(t.entries[0].moof_offset == 0x66778899AAull);
    CHECK(t.entries[0].traf_number == 0x0102);
    CHECK(t.entries[0].trun_number == 0x030405);
    CHECK(t.entries[0].sample_number == 0x06070809);
    CHECK(t.entries[1].time == 7);
    CHECK(t.entries[1].moof_offset == 8);
    CHECK(t.entries[1].traf_number == 9);
    CHECK(t.entries[1].trun_number == 10);
    CHECK(t.entries[1].sample_number == 11);
    CHECK(L.fr.mfra->mfro_consistent);
    // no moof starts at 8 or 0x66778899AA
    CHECK(has_issue(L.fr.issues, "points at"));
}

TEST_CASE("mfra: an mfro that disagrees, no mfro, more entries declared than present", "[mp4][fragments]") {
    const Bytes e1 = mb::cat({mb::u32(0), mb::u32(0), mb::u8(1), mb::u8(1), mb::u8(1)});
    const Bytes tfra = mb::full_box("tfra", 0, 0, mb::cat({mb::u32(1), mb::u32(0), mb::u32(1), e1}));
    {   // the size in mfro is wrong
        const Bytes f = mb::box("mfra", mb::cat({tfra, mb::full_box("mfro", 0, 0, mb::u32(999))}));
        Loaded L(f);
        REQUIRE(L.fr.mfra.has_value());
        CHECK(L.fr.mfra->has_mfro);
        CHECK_FALSE(L.fr.mfra->mfro_consistent);
        CHECK(has_issue(L.fr.issues, "'mfro' is inconsistent"));
    }
    {   // mfra does not end the file
        const Bytes mfra = mb::box("mfra", mb::cat({tfra, mb::full_box("mfro", 0, 0, mb::u32(8 + tfra.size() + 16))}));
        Loaded L(mb::cat({mfra, mb::box("free", mb::zeros(8))}));
        CHECK_FALSE(L.fr.mfra->mfro_consistent);
        CHECK(has_issue(L.fr.issues, "does not end the file"));
    }
    {   // no mfro
        Loaded L(mb::box("mfra", tfra));
        CHECK_FALSE(L.fr.mfra->has_mfro);
        CHECK(has_issue(L.fr.issues, "'mfra' without a usable 'mfro'"));
    }
    {   // 5 entries declared, 1 present
        const Bytes t5 = mb::full_box("tfra", 0, 0, mb::cat({mb::u32(1), mb::u32(0), mb::u32(5), e1}));
        Loaded L(mb::box("mfra", mb::cat({t5, mb::full_box("mfro", 0, 0, mb::u32(8 + t5.size() + 16))})));
        REQUIRE(L.fr.mfra->tfra.size() == 1);
        CHECK(L.fr.mfra->tfra[0].declared_entries == 5);
        CHECK(L.fr.mfra->tfra[0].entries.size() == 1);
        CHECK(has_issue(L.fr.issues, "'tfra' declares 5 entries but the box holds 1"));
    }
    {   // the entries are charged to the budget
        const Bytes t = mb::full_box("tfra", 0, 0, mb::cat({mb::u32(1), mb::u32(0), mb::u32(3), e1, e1, e1}));
        ag4::Limits lim;
        lim.max_mp4_sample_ranges = 2;
        const Bytes f = mb::box("mfra", mb::cat({t, mb::full_box("mfro", 0, 0, mb::u32(8 + t.size() + 16))}));
        ag4::MemorySource src(f);
        ag4::Budget bud(lim);
        const ag4::Mp4Walk w = ag4::walk_boxes(src, {0, f.size()}, 0, 0, lim, bud);
        CHECK(status_of([&] { (void)ag4::read_fragments(src, w.boxes, {}, bud); }) == AG4_WORK_BUDGET_EXCEEDED);
    }
    {   // a tfra of an unknown version, a short one
        Loaded L(mb::box("mfra", mb::cat({mb::full_box("tfra", 2, 0, mb::zeros(20)), mb::full_box("tfra", 0, 0, mb::u32(1))})));
        CHECK(L.fr.mfra->tfra.empty());
        CHECK(has_issue(L.fr.issues, "'tfra' has version 2"));
        CHECK(has_issue(L.fr.issues, "'tfra' has 8 bytes, 16 are needed"));
    }
}

TEST_CASE("a tfra entry that points at no moof is reported", "[mp4][fragments]") {
    const mb::TrackSpec t = track_with(1, 4);
    mb::MovieSpec m = isom({t});
    add_fragments(m, 0, {4}, mb::BaseMode::DefaultBaseIsMoof);
    m.fragment_options.mfra_tfra_version = 0;
    mb::Built built = mb::file_of(m);
    {
        Loaded L(built.bytes);
        CHECK_FALSE(has_issue(L.fr.issues, "no 'moof' starts"));
    }
    const size_t tfra = box_start(built.bytes, "tfra");
    // size, type, version/flags, track, sizes, count, then time (4) and moof_offset (4)
    put32(built.bytes, tfra + 24 + 4, be32_at(built.bytes, tfra + 24 + 4) + 1);
    Loaded L(built.bytes);
    CHECK(has_issue(L.fr.issues, "where no 'moof' starts"));
}

TEST_CASE("mfra: many tfra entries against many moofs are checked in O((entries + moofs) log moofs)", "[mp4][fragments]") {
    // Every entry points at the LAST moof of the file, so a scan of the moofs per entry (the quadratic check) walks them all each time:
    // 65,536 entries (the most that are kept) x 400,000 moofs, about 40 s per file in a debug build; the sorted offsets take well under a second.
    constexpr uint32_t kMoofs = 400000;
    constexpr uint32_t kEntries = 65536;
    constexpr size_t kMoofSize = 24;   // box header, mfhd (full box header and the sequence number)
    Bytes file;
    file.reserve(kMoofs * kMoofSize + 11 * kEntries + 200);
    for (uint32_t k = 0; k < kMoofs; ++k) mb::append(file, mb::box("moof", mb::full_box("mfhd", 0, 0, mb::u32(k + 1))));
    REQUIRE(file.size() == kMoofs * kMoofSize);
    const auto entry = [&](uint32_t moof_offset) { return mb::cat({mb::u32(0), mb::u32(moof_offset), mb::u8(1), mb::u8(1), mb::u8(1)}); };
    for (const bool miss : {false, true}) {   // all entries hit, and the last one points at 7, where no moof starts
        Bytes body = mb::cat({mb::u32(1), mb::u32(0), mb::u32(kEntries)});
        for (uint32_t k = 0; k < kEntries - (miss ? 1 : 0); ++k) mb::append(body, entry((kMoofs - 1) * static_cast<uint32_t>(kMoofSize)));
        if (miss) mb::append(body, entry(7));
        const Bytes tfra = mb::full_box("tfra", 0, 0, body);
        Bytes f = file;
        mb::append(f, mb::box("mfra", mb::cat({tfra, mb::full_box("mfro", 0, 0, mb::u32(8 + tfra.size() + 16))})));
        const auto t0 = std::chrono::steady_clock::now();
        ag4::Limits lim;
        lim.max_memory_per_handle = 512 * ag4::Limits::kMiB;   // the same in the 32-bit build, whose default is 128 MiB
        Loaded L(std::move(f), {1}, lim);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        REQUIRE(L.fr.moofs.size() == kMoofs);
        REQUIRE(L.fr.mfra.has_value());
        REQUIRE(L.fr.mfra->tfra.size() == 1);
        CHECK(L.fr.mfra->tfra[0].entries.size() == kEntries);
        CHECK(has_issue(L.fr.issues, "no 'moof' starts") == miss);
        CHECK(seconds < 30.0);   // the fast check takes a fraction of a second even in a debug build
    }
}
