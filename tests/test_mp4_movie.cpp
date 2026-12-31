// SPDX-License-Identifier: LGPL-2.1-or-later
// The movie structure of the MP4 family (docs/formats/mp4-sources.md sections 3 and 4.1, plan Decisions 4-7 and 14): the headers in version 0 and 1,
// the handler in both name forms, the references, the sound sample descriptions of ISO and QuickTime, the sample tables with their cross-checks and
// the location of the samples.  The files come from the test builder (written from the digest) or are laid out here byte by byte from the digest; the
// expected values are the ones put in, never taken from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/mp4_movie.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/mp4_builder.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>

namespace mb = testsupport::mp4b;
using ag4::Mp4Box;
using ag4::Mp4Issues;
using ag4::Mp4Sample;
using ag4::Mp4SampleProblem;
using ag4::Mp4Track;
using ag4::mp4_type;
using ag4::Severity;
using mb::Bytes;

namespace {

// ---- fixtures

// A file read to the end: the walk, the movie.  Not copyable: the source refers to the bytes.
struct Loaded {
    Bytes f;
    ag4::MemorySource src;
    ag4::Limits limits;
    ag4::Budget budget;
    ag4::Mp4Walk walk;
    ag4::Mp4Movie movie;
    bool qt = false;

    explicit Loaded(Bytes bytes, ag4::Limits lim = {}, bool read_movie = true) : f(std::move(bytes)), src(f), limits(lim), budget(lim) {
        walk = ag4::walk_boxes(src, {0, f.size()}, 0, 0, limits, budget);
        if (const Mp4Box* ftyp = ag4::find_box(walk.boxes, mp4_type("ftyp"))) qt = ag4::mp4_is_quicktime(src, *ftyp);
        if (read_movie) {
            const Mp4Box* moov = ag4::find_box(walk.boxes, mp4_type("moov"));
            REQUIRE(moov != nullptr);
            movie = ag4::read_mp4_movie(src, *moov, qt, budget);
        }
    }
    Loaded(const Loaded&) = delete;
    Loaded& operator=(const Loaded&) = delete;

    const Mp4Track& track(size_t i = 0) const {
        REQUIRE(i < movie.tracks.size());
        return movie.tracks[i];
    }
};

// A single box, walked at the top level.
struct Leaf {
    Bytes f;
    ag4::MemorySource src;
    ag4::Mp4Walk walk;
    explicit Leaf(Bytes b) : f(std::move(b)), src(f) {
        ag4::Limits l;
        ag4::Budget bu(l);
        walk = ag4::walk_boxes(src, {0, f.size()}, 0, 0, l, bu);
    }
    Leaf(const Leaf&) = delete;
    Leaf& operator=(const Leaf&) = delete;
    const Mp4Box& box() const {
        REQUIRE(!walk.boxes.empty());
        return walk.boxes[0];
    }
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

size_t pos_of(const Bytes& hay, const Bytes& needle) {
    const auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end());
    REQUIRE(it != hay.end());
    return static_cast<size_t>(it - hay.begin());
}

uint32_t be32_at(const Bytes& b, size_t at) {
    return (std::to_integer<uint32_t>(b[at]) << 24) | (std::to_integer<uint32_t>(b[at + 1]) << 16) | (std::to_integer<uint32_t>(b[at + 2]) << 8) | std::to_integer<uint32_t>(b[at + 3]);
}

// The payload range, in the file, of the first box of `type` inside `entry` (the entry bytes being somewhere in `file`): found by the type bytes and
// the size in front of them, independent of the walker.
ag4::ByteRange sub_box_payload(const Bytes& file, const Bytes& entry, std::string_view type, size_t from = 8) {
    const Bytes t = mb::text(type);
    const auto it = std::search(entry.begin() + static_cast<std::ptrdiff_t>(from), entry.end(), t.begin(), t.end());
    REQUIRE(it != entry.end());
    const size_t idx = static_cast<size_t>(it - entry.begin()) - 4;
    const size_t size = be32_at(entry, idx);
    return {pos_of(file, entry) + idx + 8, size - 8};
}

bool same_range(const std::optional<ag4::ByteRange>& got, const ag4::ByteRange& want) { return got && got->offset == want.offset && got->length == want.length; }

mb::MovieSpec movie_of(std::vector<mb::TrackSpec> tracks, const char* major = "M4A ", std::vector<std::string> compat = {"M4A ", "mp42", "isom"}) {
    mb::MovieSpec m;
    m.ftyp = mb::FtypSpec{major, 0, std::move(compat)};
    m.tracks = std::move(tracks);
    return m;
}
mb::MovieSpec qt_movie(std::vector<mb::TrackSpec> tracks) { return movie_of(std::move(tracks), "qt  ", {"qt  "}); }

// The ranges of the located samples, adjacent ones joined, as the manifest lists them.
std::vector<std::pair<uint64_t, uint64_t>> joined(const std::vector<Mp4Sample>& samples) {
    std::vector<std::pair<uint64_t, uint64_t>> r;
    for (const Mp4Sample& s : samples) {
        if (s.size == 0) continue;
        if (!r.empty() && r.back().first + r.back().second == s.offset) r.back().second += s.size;
        else r.push_back({s.offset, s.size});
    }
    return r;
}
std::vector<std::pair<uint64_t, uint64_t>> joined(const mb::ManifestTrack& t) {
    std::vector<std::pair<uint64_t, uint64_t>> r;
    for (const mb::Range& x : t.ranges) r.push_back({x.offset, x.size});
    return r;
}

ag4::Mp4SampleList located(const Loaded& L, size_t track = 0) {
    ag4::Budget b(L.limits);
    return ag4::locate_samples(L.src, L.track(track).table, b);
}

// ---- hand-made headers with a different value in every field (layouts from digest 3.1, 3.2, 3.4)

Bytes mvhd_custom(unsigned version) {
    Bytes p;
    if (version == 0) {
        mb::append(p, mb::cat({mb::u32(0x11223344), mb::u32(0x55667788), mb::u32(600), mb::u32(123456)}));
    } else {
        mb::append(p, mb::cat({mb::u64(0x0000000100000002ull), mb::u64(0x0000000300000004ull), mb::u32(600), mb::u64(0x0000000500000006ull)}));
    }
    mb::append(p, mb::cat({mb::u32(0x00018000), mb::u16(0x0080), mb::zeros(10), mb::matrix_identity(), mb::zeros(24), mb::u32(77)}));
    return mb::full_box("mvhd", version, 0, p);
}

Bytes tkhd_custom(unsigned version, uint32_t flags, uint32_t track_id = 5) {
    Bytes p;
    if (version == 0) {
        mb::append(p, mb::cat({mb::u32(0x11223344), mb::u32(0x55667788), mb::u32(track_id), mb::u32(0), mb::u32(98765)}));
    } else {
        mb::append(p, mb::cat({mb::u64(0x0000000100000002ull), mb::u64(0x0000000300000004ull), mb::u32(track_id), mb::u32(0), mb::u64(0x0000000700000008ull)}));
    }
    mb::append(p, mb::cat({mb::zeros(8), mb::u16(0xFFFF), mb::u16(2), mb::u16(0x0100), mb::u16(0), mb::matrix_identity(), mb::u32(0x01400000), mb::u32(0x00F00000)}));
    return mb::full_box("tkhd", version, flags, p);
}

Bytes mdhd_custom(unsigned version, uint16_t language, uint32_t timescale = 48000) {
    Bytes p;
    if (version == 0) {
        mb::append(p, mb::cat({mb::u32(0x11223344), mb::u32(0x55667788), mb::u32(timescale), mb::u32(222222)}));
    } else {
        mb::append(p, mb::cat({mb::u64(0x0000000100000002ull), mb::u64(0x0000000300000004ull), mb::u32(timescale), mb::u64(0x0000000900000001ull)}));
    }
    mb::append(p, mb::cat({mb::u16(language), mb::u16(0x0102)}));
    return mb::full_box("mdhd", version, 0, p);
}

// ---- a file with hand-laid sample tables: ftyp, mdat (40 bytes), moov{mvhd, trak{tkhd, mdia{mdhd, hdlr, minf{smhd, dinf, stbl}}}}

constexpr size_t kMdatPayload = 40;
constexpr size_t kStsdAt = 0, kSttsAt = 1, kStscAt = 2, kStszAt = 3, kStcoAt = 4;

uint64_t table_base() { return mb::ftyp("M4A ", 0, {"M4A ", "mp42", "isom"}).size() + 8; }   // the first byte of the mdat payload

Bytes table_file(const std::vector<Bytes>& stbl_children, std::string_view handler = "soun") {
    Bytes payload;
    for (size_t i = 0; i < kMdatPayload; ++i) payload.push_back(static_cast<std::byte>(i));
    const Bytes stbl = mb::box("stbl", mb::cat(stbl_children));
    const Bytes minf = mb::box("minf", mb::cat({mb::smhd(), mb::dinf(), stbl}));
    const Bytes mdia = mb::box("mdia", mb::cat({mb::mdhd(0, 44100, 1000, 0x55C4), mb::hdlr_iso(handler), minf}));
    const Bytes moov = mb::box("moov", mb::cat({mb::mvhd(0, 1000, 1000, 2), mb::box("trak", mb::cat({mb::tkhd(0, 3, 1, 1000), mdia}))}));
    return mb::cat({mb::ftyp("M4A ", 0, {"M4A ", "mp42", "isom"}), mb::box("mdat", payload), moov});
}

// Six samples (4, 6, 2 | 8, 5, 3 bytes) in two chunks of three, 20 bytes apart; durations 1024 for four samples and 512 for two.
std::vector<Bytes> good_tables() {
    const uint64_t base = table_base();
    return {mb::stsd({mb::audio_entry("twos", 2, 16, mb::rate_16_16(44100))}), mb::stts({{4, 1024}, {2, 512}}), mb::stsc({{1, 3, 1}}),
            mb::stsz_table({4, 6, 2, 8, 5, 3}), mb::stco({base, base + 20})};
}

struct Want {
    uint64_t offset;
    uint32_t size, duration, chunk;
};
std::vector<Want> good_samples() {
    const uint64_t b = table_base();
    return {{b + 0, 4, 1024, 1}, {b + 4, 6, 1024, 1}, {b + 10, 2, 1024, 1}, {b + 20, 8, 1024, 2}, {b + 28, 5, 512, 2}, {b + 33, 3, 512, 2}};
}

std::vector<Want> good_prefix(size_t n) {
    std::vector<Want> all = good_samples();
    all.resize(n);
    return all;
}

void check_samples(const std::vector<Mp4Sample>& got, const std::vector<Want>& want) {
    REQUIRE(got.size() == want.size());
    for (size_t i = 0; i < want.size(); ++i) {
        INFO("sample " << i);
        CHECK(got[i].offset == want[i].offset);
        CHECK(got[i].size == want[i].size);
        CHECK(got[i].duration == want[i].duration);
        CHECK(got[i].chunk == want[i].chunk);
    }
}

std::vector<Bytes> with(size_t at, const Bytes& replacement) {
    std::vector<Bytes> t = good_tables();
    t[at] = replacement;
    return t;
}

const Mp4Track& only_track(const Loaded& L) {
    REQUIRE(L.movie.tracks.size() == 1);
    return L.movie.tracks[0];
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// Languages
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 language: packed ISO 639-2 from 0x400, Macintosh codes below", "[mp4]") {
    for (const char* code : {"jpn", "und", "eng", "deu", "zxx"}) {
        const ag4::Mp4Language l = ag4::mp4_language(mb::pack_language(code));
        INFO(code);
        CHECK(l.kind == ag4::Mp4LanguageKind::Iso);
        CHECK(l.code == code);
    }
    CHECK(mb::pack_language("jpn") == 0x2A0E);   // the digest's example
    CHECK(ag4::mp4_language(0x2A0E).code == "jpn");
    CHECK(ag4::mp4_language(0x55C4).code == "und");

    const ag4::Mp4Language english = ag4::mp4_language(0);
    CHECK(english.kind == ag4::Mp4LanguageKind::Macintosh);
    CHECK(english.mac == 0);
    CHECK(std::string(ag4::mp4_mac_language_name(0)) == "English");
    CHECK(ag4::mp4_language(0x3FF).kind == ag4::Mp4LanguageKind::Macintosh);   // the last Macintosh code
    CHECK(ag4::mp4_language(0x400).kind == ag4::Mp4LanguageKind::Invalid);     // the first packed value: letters 1, 0, 0
    CHECK(ag4::mp4_language(0x7FFF).kind == ag4::Mp4LanguageKind::Unspecified);
    CHECK(ag4::mp4_language(0x8000 | 0x2A0E).kind == ag4::Mp4LanguageKind::Invalid);   // the pad bit
    CHECK(ag4::mp4_language(static_cast<uint16_t>((27 << 10) | (1 << 5) | 1)).kind == ag4::Mp4LanguageKind::Invalid);   // a letter above z
}

TEST_CASE("mp4 language: the Macintosh names of the digest", "[mp4]") {
    CHECK(std::string(ag4::mp4_mac_language_name(1)) == "French");
    CHECK(std::string(ag4::mp4_mac_language_name(2)) == "German");
    CHECK(std::string(ag4::mp4_mac_language_name(11)) == "Japanese");
    CHECK(std::string(ag4::mp4_mac_language_name(19)) == "Traditional Chinese");
    CHECK(std::string(ag4::mp4_mac_language_name(33)) == "Simplified Chinese");
    CHECK(std::string(ag4::mp4_mac_language_name(85)) == "Amharic");
    CHECK(std::string(ag4::mp4_mac_language_name(87)) == "Galla/Oromo");
    CHECK(std::string(ag4::mp4_mac_language_name(94)) == "Esperanto");
    CHECK(std::string(ag4::mp4_mac_language_name(128)) == "Welsh");
    CHECK(std::string(ag4::mp4_mac_language_name(138)) == "Javanese Roman");
    CHECK(ag4::mp4_mac_language_name(86) == nullptr);    // undefined in QTFF
    CHECK(ag4::mp4_mac_language_name(95) == nullptr);
    CHECK(ag4::mp4_mac_language_name(127) == nullptr);
    CHECK(ag4::mp4_mac_language_name(139) == nullptr);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// mvhd, tkhd, mdhd
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mvhd version 0: every field", "[mp4]") {
    const Leaf l(mvhd_custom(0));
    Mp4Issues issues;
    const auto h = ag4::read_mvhd(l.src, l.box(), "moov/mvhd", issues);
    REQUIRE(h);
    CHECK(h->version == 0);
    CHECK(h->creation_time == 0x11223344u);
    CHECK(h->modification_time == 0x55667788u);
    CHECK(h->timescale == 600);
    CHECK(h->duration == 123456);
    CHECK_FALSE(h->duration_unknown);
    CHECK(h->rate == 0x00018000);
    CHECK(h->volume == 0x0080);
    CHECK(h->next_track_id == 77);
    CHECK(issues.empty());
}

TEST_CASE("mvhd version 1: 64-bit times and duration", "[mp4]") {
    const Leaf l(mvhd_custom(1));
    Mp4Issues issues;
    const auto h = ag4::read_mvhd(l.src, l.box(), "moov/mvhd", issues);
    REQUIRE(h);
    CHECK(h->version == 1);
    CHECK(h->creation_time == 0x0000000100000002ull);
    CHECK(h->modification_time == 0x0000000300000004ull);
    CHECK(h->timescale == 600);
    CHECK(h->duration == 0x0000000500000006ull);
    CHECK(h->rate == 0x00018000);
    CHECK(h->volume == 0x0080);
    CHECK(h->next_track_id == 77);
    CHECK(issues.empty());
}

TEST_CASE("mvhd: the builder's header reads back (timescale, duration, next track id)", "[mp4]") {
    for (unsigned version : {0u, 1u}) {
        const Leaf l(mb::mvhd(version, 1000, 5000, 3));
        Mp4Issues issues;
        const auto h = ag4::read_mvhd(l.src, l.box(), "moov/mvhd", issues);
        REQUIRE(h);
        CHECK(h->timescale == 1000);
        CHECK(h->duration == 5000);
        CHECK(h->next_track_id == 3);
        CHECK(h->rate == 0x00010000);
        CHECK(h->volume == 0x0100);
    }
}

TEST_CASE("mvhd: an all-ones duration is unknown; timescale 0 is reported and kept", "[mp4]") {
    Bytes v0 = mb::mvhd(0, 0, 0xFFFFFFFFull, 2);
    const Leaf a(v0);
    Mp4Issues issues;
    const auto h = ag4::read_mvhd(a.src, a.box(), "moov/mvhd", issues);
    REQUIRE(h);
    CHECK(h->duration_unknown);
    CHECK(h->timescale == 0);
    CHECK(has_issue(issues, "timescale 0"));

    const Leaf b(mb::mvhd(1, 1000, UINT64_MAX, 2));
    Mp4Issues issues1;
    const auto h1 = ag4::read_mvhd(b.src, b.box(), "moov/mvhd", issues1);
    REQUIRE(h1);
    CHECK(h1->duration_unknown);
    CHECK(issues1.empty());
}

TEST_CASE("tkhd version 0: every field and the flags", "[mp4]") {
    const Leaf l(tkhd_custom(0, 0x000B));   // enabled, in movie, in poster
    Mp4Issues issues;
    const auto h = ag4::read_tkhd(l.src, l.box(), "moov/trak/tkhd", issues);
    REQUIRE(h);
    CHECK(h->version == 0);
    CHECK(h->flags == 0x000B);
    CHECK(h->enabled);
    CHECK(h->creation_time == 0x11223344u);
    CHECK(h->modification_time == 0x55667788u);
    CHECK(h->track_id == 5);
    CHECK(h->duration == 98765);
    CHECK(h->layer == -1);
    CHECK(h->alternate_group == 2);
    CHECK(h->volume == 0x0100);
    CHECK(h->width == 0x01400000);
    CHECK(h->height == 0x00F00000);
    CHECK(issues.empty());
}

TEST_CASE("tkhd version 1: 64-bit times and duration", "[mp4]") {
    const Leaf l(tkhd_custom(1, 0x0002));   // in movie, not enabled
    Mp4Issues issues;
    const auto h = ag4::read_tkhd(l.src, l.box(), "moov/trak/tkhd", issues);
    REQUIRE(h);
    CHECK(h->version == 1);
    CHECK(h->flags == 2);
    CHECK_FALSE(h->enabled);
    CHECK(h->creation_time == 0x0000000100000002ull);
    CHECK(h->modification_time == 0x0000000300000004ull);
    CHECK(h->track_id == 5);
    CHECK(h->duration == 0x0000000700000008ull);
    CHECK(h->layer == -1);
    CHECK(h->alternate_group == 2);
    CHECK(h->width == 0x01400000);
    CHECK(h->height == 0x00F00000);
}

TEST_CASE("tkhd: track ID 0 is reported; the builder's header reads back", "[mp4]") {
    const Leaf z(tkhd_custom(0, 1, 0));
    Mp4Issues issues;
    const auto h = ag4::read_tkhd(z.src, z.box(), "moov/trak/tkhd", issues);
    REQUIRE(h);
    CHECK(h->track_id == 0);
    CHECK(has_issue(issues, "track ID 0"));
    for (unsigned version : {0u, 1u}) {
        const Leaf l(mb::tkhd(version, 3, 9, 4321, 0x0100, 100u << 16, 50u << 16));
        Mp4Issues is;
        const auto t = ag4::read_tkhd(l.src, l.box(), "moov/trak/tkhd", is);
        REQUIRE(t);
        CHECK(t->track_id == 9);
        CHECK(t->duration == 4321);
        CHECK(t->width == 100 << 16);
        CHECK(t->height == 50 << 16);
        CHECK(t->enabled);
    }
}

TEST_CASE("mdhd version 0 and 1: every field and the language", "[mp4]") {
    {
        const Leaf l(mdhd_custom(0, 0x2A0E));
        Mp4Issues issues;
        const auto h = ag4::read_mdhd(l.src, l.box(), "moov/trak/mdia/mdhd", issues);
        REQUIRE(h);
        CHECK(h->version == 0);
        CHECK(h->creation_time == 0x11223344u);
        CHECK(h->modification_time == 0x55667788u);
        CHECK(h->timescale == 48000);
        CHECK(h->duration == 222222);
        CHECK(h->language_raw == 0x2A0E);
        CHECK(h->language.kind == ag4::Mp4LanguageKind::Iso);
        CHECK(h->language.code == "jpn");
        CHECK(h->quality == 0x0102);
        CHECK(issues.empty());
    }
    {
        const Leaf l(mdhd_custom(1, 0x55C4));
        Mp4Issues issues;
        const auto h = ag4::read_mdhd(l.src, l.box(), "moov/trak/mdia/mdhd", issues);
        REQUIRE(h);
        CHECK(h->version == 1);
        CHECK(h->creation_time == 0x0000000100000002ull);
        CHECK(h->modification_time == 0x0000000300000004ull);
        CHECK(h->timescale == 48000);
        CHECK(h->duration == 0x0000000900000001ull);
        CHECK(h->language.code == "und");
        CHECK(h->quality == 0x0102);
    }
}

TEST_CASE("mdhd: Macintosh language, invalid language, unknown duration, timescale 0", "[mp4]") {
    {
        const Leaf l(mdhd_custom(0, 11));   // Japanese
        Mp4Issues issues;
        const auto h = ag4::read_mdhd(l.src, l.box(), "x", issues);
        REQUIRE(h);
        CHECK(h->language.kind == ag4::Mp4LanguageKind::Macintosh);
        CHECK(h->language.mac == 11);
        CHECK(issues.empty());
    }
    {
        const Leaf l(mdhd_custom(0, 0x8001));
        Mp4Issues issues;
        const auto h = ag4::read_mdhd(l.src, l.box(), "x", issues);
        REQUIRE(h);
        CHECK(h->language.kind == ag4::Mp4LanguageKind::Invalid);
        CHECK(has_issue(issues, "language code 0x8001"));
    }
    {
        const Leaf l(mb::mdhd(0, 0, 0xFFFFFFFFull, 0x55C4));
        Mp4Issues issues;
        const auto h = ag4::read_mdhd(l.src, l.box(), "x", issues);
        REQUIRE(h);
        CHECK(h->duration_unknown);
        CHECK(has_issue(issues, "timescale 0"));
    }
    {
        const Leaf l(mb::mdhd(1, 44100, UINT64_MAX, 0x55C4));
        Mp4Issues issues;
        const auto h = ag4::read_mdhd(l.src, l.box(), "x", issues);
        REQUIRE(h);
        CHECK(h->duration_unknown);
        CHECK(h->timescale == 44100);
    }
}

TEST_CASE("headers: an unknown version or a short box is not read and is reported", "[mp4]") {
    for (const char* type : {"mvhd", "tkhd", "mdhd", "elst"}) {
        INFO(type);
        const Leaf v2(mb::full_box(type, 2, 0, mb::zeros(120)));
        Mp4Issues issues;
        std::optional<bool> got;
        const std::string t = type;
        if (t == "mvhd") got = ag4::read_mvhd(v2.src, v2.box(), "p", issues).has_value();
        if (t == "tkhd") got = ag4::read_tkhd(v2.src, v2.box(), "p", issues).has_value();
        if (t == "mdhd") got = ag4::read_mdhd(v2.src, v2.box(), "p", issues).has_value();
        if (t == "elst") got = ag4::read_elst(v2.src, v2.box(), "p", issues).has_value();
        REQUIRE(got.has_value());
        CHECK_FALSE(*got);
        CHECK(has_issue(issues, "version 2"));
    }
    // one byte short of the version 0 size, and of the version 1 size
    const struct { const char* type; size_t v0, v1; } sizes[] = {{"mvhd", 100, 112}, {"tkhd", 84, 96}, {"mdhd", 24, 36}};
    for (const auto& s : sizes) {
        for (unsigned version : {0u, 1u}) {
            INFO(s.type << " version " << version);
            const size_t need = version == 0 ? s.v0 : s.v1;
            const Leaf l(mb::full_box(s.type, version, 0, mb::zeros(need - 5)));   // payload = 4 + (need - 5) = need - 1
            Mp4Issues issues;
            std::optional<bool> got;
            const std::string t = s.type;
            if (t == "mvhd") got = ag4::read_mvhd(l.src, l.box(), "p", issues).has_value();
            if (t == "tkhd") got = ag4::read_tkhd(l.src, l.box(), "p", issues).has_value();
            if (t == "mdhd") got = ag4::read_mdhd(l.src, l.box(), "p", issues).has_value();
            REQUIRE(got.has_value());
            CHECK_FALSE(*got);
            CHECK(has_issue(issues, "are needed"));
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// elst
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("elst version 0 and 1: entries, empty edits, the sign of the media time", "[mp4]") {
    const std::vector<mb::Edit> edits = {{1000, -1, 0x00010000}, {5000, 1105, 0x00010000}, {200, 0x7FFFFFFF, 0x00008000}};
    for (unsigned version : {0u, 1u}) {
        INFO("version " << version);
        const Leaf l(mb::elst(version, edits));
        Mp4Issues issues;
        const auto e = ag4::read_elst(l.src, l.box(), "moov/trak/edts/elst", issues);
        REQUIRE(e);
        CHECK(e->version == version);
        CHECK(e->declared_entries == 3);
        REQUIRE(e->edits.size() == 3);
        for (size_t i = 0; i < 3; ++i) {
            CHECK(e->edits[i].segment_duration == edits[i].segment_duration);
            CHECK(e->edits[i].media_time == edits[i].media_time);
            CHECK(e->edits[i].media_rate == edits[i].rate);
        }
        CHECK(e->edits[0].empty());
        CHECK_FALSE(e->edits[1].empty());
        CHECK(issues.empty());
    }
}

TEST_CASE("elst version 1: 64-bit durations and media times", "[mp4]") {
    const std::vector<mb::Edit> edits = {{0x0000000100000005ull, 0x0000000200000006ll, 0x00010000}};
    const Leaf l(mb::elst(1, edits));
    Mp4Issues issues;
    const auto e = ag4::read_elst(l.src, l.box(), "x", issues);
    REQUIRE(e);
    REQUIRE(e->edits.size() == 1);
    CHECK(e->edits[0].segment_duration == 0x0000000100000005ull);
    CHECK(e->edits[0].media_time == 0x0000000200000006ll);
}

TEST_CASE("elst: a rate of zero or below, a last empty edit, wrong counts and extra bytes are reported", "[mp4]") {
    {
        const Leaf l(mb::elst(0, {{10, 0, 0}, {10, 0, static_cast<int32_t>(0xFFFF0000)}}));
        Mp4Issues issues;
        const auto e = ag4::read_elst(l.src, l.box(), "x", issues);
        REQUIRE(e);
        CHECK(e->edits.size() == 2);
        CHECK(has_issue(issues, "zero or negative"));
    }
    {
        const Leaf l(mb::elst(0, {{10, 0, 0x00010000}, {10, -1, 0x00010000}}));
        Mp4Issues issues;
        REQUIRE(ag4::read_elst(l.src, l.box(), "x", issues));
        CHECK(has_issue(issues, "last edit"));
    }
    {   // declares 3 entries, holds 2 and a half
        Bytes p = mb::cat({mb::u32(3), mb::u32(10), mb::u32(0), mb::u32(0x10000), mb::u32(20), mb::u32(5), mb::u32(0x10000), mb::zeros(6)});
        const Leaf l(mb::full_box("elst", 0, 0, p));
        Mp4Issues issues;
        const auto e = ag4::read_elst(l.src, l.box(), "x", issues);
        REQUIRE(e);
        CHECK(e->declared_entries == 3);
        CHECK(e->edits.size() == 2);
        CHECK(has_issue(issues, "declares 3 entries but the box holds 2"));
    }
    {   // declares 1, holds 1 and 4 more bytes
        Bytes p = mb::cat({mb::u32(1), mb::u32(10), mb::u32(0), mb::u32(0x10000), mb::zeros(4)});
        const Leaf l(mb::full_box("elst", 0, 0, p));
        Mp4Issues issues;
        const auto e = ag4::read_elst(l.src, l.box(), "x", issues);
        REQUIRE(e);
        CHECK(e->edits.size() == 1);
        CHECK(has_issue(issues, "4 bytes behind its entries", Severity::Info));
    }
    {   // no entries at all
        const Leaf l(mb::elst(0, {}));
        Mp4Issues issues;
        const auto e = ag4::read_elst(l.src, l.box(), "x", issues);
        REQUIRE(e);
        CHECK(e->edits.empty());
        CHECK(issues.empty());
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// hdlr
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("hdlr: the ISO layout has a NUL-terminated UTF-8 name", "[mp4]") {
    const Leaf l(mb::hdlr_iso("soun", "SoundHandler"));
    Mp4Issues issues;
    const auto h = ag4::read_hdlr(l.src, l.box(), false, "p", issues);
    REQUIRE(h);
    CHECK(h->component_type == 0);
    CHECK(h->handler_type == mp4_type("soun"));
    CHECK(h->name_form == ag4::Mp4NameForm::NulTerminated);
    CHECK(h->name == "SoundHandler");
    CHECK(issues.empty());

    const Leaf e(mb::hdlr_iso("vide", ""));   // the terminator only
    const auto he = ag4::read_hdlr(e.src, e.box(), false, "p", issues);
    REQUIRE(he);
    CHECK(he->handler_type == mp4_type("vide"));
    CHECK(he->name_form == ag4::Mp4NameForm::NulTerminated);
    CHECK(he->name.empty());

    const Leaf u(mb::hdlr_iso("soun", "Sound\xC3\xA4"));   // UTF-8 a-umlaut
    const auto hu = ag4::read_hdlr(u.src, u.box(), false, "p", issues);
    REQUIRE(hu);
    CHECK(hu->name == "Sound\xC3\xA4");
    CHECK(issues.empty());
}

TEST_CASE("hdlr: the QuickTime layout has a counted name, only in a QuickTime file", "[mp4]") {
    const Leaf l(mb::hdlr_qt("soun", "Apple Sound Media Handler"));
    Mp4Issues issues;
    const auto h = ag4::read_hdlr(l.src, l.box(), true, "p", issues);
    REQUIRE(h);
    CHECK(h->component_type == mp4_type("mhlr"));
    CHECK(h->handler_type == mp4_type("soun"));
    CHECK(h->name_form == ag4::Mp4NameForm::Counted);
    CHECK(h->name == "Apple Sound Media Handler");
    CHECK(issues.empty());

    const Leaf d(mb::hdlr_qt("alis", "x", "dhlr"));
    const auto hd = ag4::read_hdlr(d.src, d.box(), true, "p", issues);
    REQUIRE(hd);
    CHECK(hd->component_type == mp4_type("dhlr"));
    CHECK(hd->name == "x");

    const Leaf empty(mb::hdlr_qt("soun", ""));   // a count of 0
    const auto he = ag4::read_hdlr(empty.src, empty.box(), true, "p", issues);
    REQUIRE(he);
    CHECK(he->name_form == ag4::Mp4NameForm::Counted);
    CHECK(he->name.empty());
    CHECK(issues.empty());

    // the same bytes in a file without the brand: read as an ISO name (no terminator), reported
    Mp4Issues iso_issues;
    const auto hi = ag4::read_hdlr(l.src, l.box(), false, "p", iso_issues);
    REQUIRE(hi);
    CHECK(hi->name_form == ag4::Mp4NameForm::NulTerminated);
    CHECK(hi->name == std::string(1, static_cast<char>(25)) + "Apple Sound Media Handler");
    CHECK(has_issue(iso_issues, "QuickTime layout", Severity::Info));
    CHECK(has_issue(iso_issues, "not terminated"));
}

TEST_CASE("hdlr in a QuickTime file: an ISO-shaped box is read as ISO; odd component types and counts are reported", "[mp4]") {
    {
        const Leaf l(mb::hdlr_iso("soun", "ISO name"));   // component type 0
        Mp4Issues issues;
        const auto h = ag4::read_hdlr(l.src, l.box(), true, "p", issues);
        REQUIRE(h);
        CHECK(h->name_form == ag4::Mp4NameForm::NulTerminated);
        CHECK(h->name == "ISO name");
        CHECK(issues.empty());
    }
    {
        const Leaf l(mb::hdlr_qt("soun", "name", "abcd"));
        Mp4Issues issues;
        const auto h = ag4::read_hdlr(l.src, l.box(), true, "p", issues);
        REQUIRE(h);
        CHECK(h->name_form == ag4::Mp4NameForm::NulTerminated);
        CHECK(has_issue(issues, "neither 'mhlr' nor 'dhlr'"));
    }
    {   // a count of 10 with 3 bytes behind it
        Bytes p = mb::cat({mb::text("mhlr"), mb::text("soun"), mb::zeros(12), mb::u8(10), mb::text("abc")});
        const Leaf l(mb::full_box("hdlr", 0, 0, p));
        Mp4Issues issues;
        const auto h = ag4::read_hdlr(l.src, l.box(), true, "p", issues);
        REQUIRE(h);
        CHECK(h->name == "abc");
        CHECK(has_issue(issues, "counted name of 10 bytes but only 3 follow"));
    }
    {   // a count of 2 in a box with 5 bytes behind the count
        Bytes p = mb::cat({mb::text("mhlr"), mb::text("soun"), mb::zeros(12), mb::u8(2), mb::text("abcde")});
        const Leaf l(mb::full_box("hdlr", 0, 0, p));
        Mp4Issues issues;
        const auto h = ag4::read_hdlr(l.src, l.box(), true, "p", issues);
        REQUIRE(h);
        CHECK(h->name == "ab");
        CHECK(has_issue(issues, "counted name of 2 bytes in a box with 5", Severity::Info));
    }
}

TEST_CASE("hdlr: the metadata handler, the manufacturer, and a box without a name", "[mp4]") {
    const Leaf m(mb::hdlr_meta("mdir", true));
    Mp4Issues issues;
    const auto h = ag4::read_hdlr(m.src, m.box(), false, "p", issues);
    REQUIRE(h);
    CHECK(h->handler_type == mp4_type("mdir"));
    CHECK(h->manufacturer == mp4_type("appl"));
    CHECK(h->name_form == ag4::Mp4NameForm::NulTerminated);
    CHECK(h->name.empty());

    const Leaf n(mb::full_box("hdlr", 0, 0, mb::cat({mb::u32(0), mb::text("soun"), mb::zeros(12)})));   // exactly 24 bytes, no name at all
    const auto hn = ag4::read_hdlr(n.src, n.box(), false, "p", issues);
    REQUIRE(hn);
    CHECK(hn->name_form == ag4::Mp4NameForm::Empty);
    CHECK(issues.empty());

    const Leaf s(mb::full_box("hdlr", 0, 0, mb::zeros(16)));
    Mp4Issues short_issues;
    CHECK_FALSE(ag4::read_hdlr(s.src, s.box(), false, "p", short_issues));
    CHECK(has_issue(short_issues, "are needed"));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The movie: tracks, tref, dref, language, edits
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

mb::TrackSpec small_track(uint32_t id, std::string handler, unsigned header_version = 0) {
    mb::TrackSpec t;
    t.track_id = id;
    t.handler = std::move(handler);
    t.header_version = header_version;
    t.timescale = 8000;
    t.entries = {mb::audio_entry("twos", 1, 8, mb::rate_16_16(8000))};
    for (unsigned i = 0; i < 6; ++i) t.samples.push_back(mb::Sample{Bytes(i + 1, std::byte{0x40}), 100 + i});
    t.chunk_plan = {2};
    return t;
}

}  // namespace

TEST_CASE("movie: two tracks with headers of version 0 and 1, languages, flags, handlers", "[mp4]") {
    mb::TrackSpec a = small_track(1, "soun", 0);
    a.language = mb::pack_language("jpn");
    a.tkhd_flags = 3;
    mb::TrackSpec b = small_track(7, "soun", 1);
    b.language = 21;   // Hindi
    b.tkhd_flags = 2;
    b.timescale = 22050;
    mb::MovieSpec spec = movie_of({a, b});
    spec.header_version = 1;
    spec.timescale = 600;
    const mb::Built built = mb::file_of(spec);
    const Loaded L(built.bytes);
    REQUIRE(L.movie.header);
    CHECK(L.movie.header->version == 1);
    CHECK(L.movie.header->timescale == 600);
    CHECK(L.movie.header->next_track_id == 8);   // the builder: highest id + 1; checked against the manifest below
    REQUIRE(L.movie.tracks.size() == 2);

    const Mp4Track& t0 = L.track(0);
    REQUIRE(t0.header);
    CHECK(t0.track_id() == 1);
    CHECK(t0.enabled());
    CHECK(t0.header->version == 0);
    REQUIRE(t0.media);
    CHECK(t0.media->timescale == 8000);
    CHECK(t0.media->duration == 100 + 101 + 102 + 103 + 104 + 105);
    CHECK(t0.media->language.code == "jpn");
    REQUIRE(t0.handler);
    CHECK(t0.is_audio());
    CHECK(t0.handler->name_form == ag4::Mp4NameForm::NulTerminated);

    const Mp4Track& t1 = L.track(1);
    CHECK(t1.track_id() == 7);
    CHECK_FALSE(t1.enabled());
    REQUIRE(t1.header);
    CHECK(t1.header->version == 1);
    CHECK(t1.header->flags == 2);
    REQUIRE(t1.media);
    CHECK(t1.media->version == 1);
    CHECK(t1.media->timescale == 22050);
    CHECK(t1.media->language.kind == ag4::Mp4LanguageKind::Macintosh);
    CHECK(t1.media->language.mac == 21);
    CHECK(std::string(ag4::mp4_mac_language_name(t1.media->language.mac)) == "Hindi");

    // the manifest agrees
    CHECK(built.manifest.tracks[0].id == 1);
    CHECK(built.manifest.tracks[1].id == 7);
    CHECK(built.manifest.tracks[0].enabled);
    CHECK_FALSE(built.manifest.tracks[1].enabled);
}

TEST_CASE("movie: a text track and a QuickTime counted handler name", "[mp4]") {
    mb::tracks::Pcm p;
    p.frames = 100;
    p.chunk_frames = 50;
    mb::TrackSpec pcm = mb::tracks::pcm(p);   // qt_hdlr
    pcm.hdlr_name = "SoundHandler";
    mb::TrackSpec chap = mb::chapter_track(2, {{0, "One"}, {500, "Two"}}, 1000);
    chap.qt_hdlr = true;
    chap.hdlr_name = "Text";
    const Loaded L(mb::file_of(qt_movie({pcm, chap})).bytes);
    REQUIRE(L.qt);
    REQUIRE(L.movie.tracks.size() == 2);
    REQUIRE(L.track(0).handler);
    CHECK(L.track(0).handler->name_form == ag4::Mp4NameForm::Counted);
    CHECK(L.track(0).handler->name == "SoundHandler");
    CHECK(L.track(0).handler->component_type == mp4_type("mhlr"));
    CHECK(L.track(1).handler->handler_type == mp4_type("text"));
    CHECK(L.track(1).handler->name == "Text");
    CHECK_FALSE(L.track(1).is_audio());
    CHECK_FALSE(L.track(1).enabled());   // the chapter track is in the movie only
    // a text track's entries are not parsed as audio, but their data reference index is read
    REQUIRE(L.track(1).entries.size() == 1);
    CHECK_FALSE(L.track(1).entries[0].audio);
    CHECK(L.track(1).entries[0].data_reference_index == 1);
}

TEST_CASE("movie: the edit list of a track, versions 0 and 1", "[mp4]") {
    for (unsigned version : {0u, 1u}) {
        INFO("version " << version);
        mb::TrackSpec t = small_track(1, "soun");
        t.elst_version = version;
        t.edits = {{500, -1, 0x00010000}, {4000, 1105, 0x00010000}};
        const Loaded L(mb::file_of(movie_of({t})).bytes);
        const Mp4Track& tr = only_track(L);
        REQUIRE(tr.edit_list);
        CHECK(tr.edit_list->version == version);
        REQUIRE(tr.edit_list->edits.size() == 2);
        CHECK(tr.edit_list->edits[0].empty());
        CHECK(tr.edit_list->edits[0].segment_duration == 500);
        CHECK(tr.edit_list->edits[1].media_time == 1105);
        CHECK(tr.edit_list->edits[1].segment_duration == 4000);
        CHECK(tr.edit_list->edits[1].media_rate == 0x00010000);
    }
    const Loaded none(mb::file_of(movie_of({small_track(1, "soun")})).bytes);
    CHECK_FALSE(only_track(none).edit_list);
}

TEST_CASE("movie: track references, ids as stored", "[mp4]") {
    mb::TrackSpec t = small_track(1, "soun");
    t.tref = {{"chap", {2, 0, 9}}, {"sync", {4}}};
    const Loaded L(mb::file_of(movie_of({t})).bytes);
    const Mp4Track& tr = only_track(L);
    REQUIRE(tr.references.size() == 2);
    CHECK(tr.references[0].type == mp4_type("chap"));
    CHECK(tr.references[0].track_ids == std::vector<uint32_t>{2, 0, 9});
    CHECK(tr.references[1].type == mp4_type("sync"));
    CHECK(tr.references[1].track_ids == std::vector<uint32_t>{4});
    CHECK(tr.issues.empty());
}

TEST_CASE("tref: a payload that is not a multiple of four is reported", "[mp4]") {
    const Leaf l(mb::box("tref", mb::box("chap", mb::cat({mb::u32(3), mb::u16(0xAAAA)}))));
    Mp4Issues issues;
    const auto r = ag4::read_tref(l.src, l.box(), "moov/trak/tref", issues);
    REQUIRE(r.size() == 1);
    CHECK(r[0].track_ids == std::vector<uint32_t>{3});
    CHECK(has_issue(issues, "6 bytes, not a multiple of 4"));
}

TEST_CASE("dref: self-contained or external data (Decision 14)", "[mp4]") {
    {
        const Loaded L(mb::file_of(movie_of({small_track(1, "soun")})).bytes);
        const Mp4Track& t = only_track(L);
        CHECK(t.has_dref);
        REQUIRE(t.data_refs.size() == 1);
        CHECK(t.data_refs[0].type == mp4_type("url "));
        CHECK(t.data_refs[0].self);
        CHECK(t.data_refs[0].flags == 1);
        CHECK(t.data_refs[0].location.empty());
        CHECK(t.data_location() == ag4::Mp4DataLocation::ThisFile);
    }
    {
        mb::TrackSpec t = small_track(1, "soun");
        t.data_self = false;
        t.data_url = "other.bin";
        const Loaded L(mb::file_of(movie_of({t})).bytes);
        const Mp4Track& tr = only_track(L);
        REQUIRE(tr.data_refs.size() == 1);
        CHECK_FALSE(tr.data_refs[0].self);
        CHECK(tr.data_refs[0].flags == 0);
        CHECK(tr.data_refs[0].location == "other.bin");
        CHECK(tr.data_location() == ag4::Mp4DataLocation::External);
    }
    {   // no flag and no name: no other file is named, and other programs read the data from this one
        mb::TrackSpec t = small_track(1, "soun");
        t.data_self = false;
        t.data_url = "";
        const Loaded L(mb::file_of(movie_of({t})).bytes);
        const Mp4Track& tr = only_track(L);
        REQUIRE(tr.data_refs.size() == 1);
        CHECK_FALSE(tr.data_refs[0].self);
        CHECK_FALSE(tr.data_refs[0].elsewhere);
        CHECK(tr.data_location() == ag4::Mp4DataLocation::ThisFile);
    }
}

TEST_CASE("dref: several entries, the entry an sample description refers to, a wrong count", "[mp4]") {
    // two sample descriptions; the second refers to the second (external) data reference
    const Bytes entries = mb::stsd({mb::audio_entry("twos", 1, 8, mb::rate_16_16(8000), {}, 1), mb::audio_entry("twos", 1, 8, mb::rate_16_16(8000), {}, 2)});
    const Bytes dref = mb::box("dinf", mb::full_box("dref", 0, 0, mb::cat({mb::u32(2), mb::full_box("url ", 0, 1), mb::full_box("url ", 0, 0, mb::cstr("file:///x.wav"))})));
    auto movie_with_dref = [&](const Bytes& dinf_box) {
        const Bytes stbl = mb::box("stbl", mb::cat({entries, mb::stts({}), mb::stsc({}), mb::stsz_table({}), mb::stco({})}));
        const Bytes minf = mb::box("minf", mb::cat({mb::smhd(), dinf_box, stbl}));
        const Bytes mdia = mb::box("mdia", mb::cat({mb::mdhd(0, 8000, 0, 0x55C4), mb::hdlr_iso("soun"), minf}));
        return mb::cat({mb::ftyp("M4A ", 0, {"M4A "}), mb::box("moov", mb::cat({mb::mvhd(0, 1000, 0, 2), mb::box("trak", mb::cat({mb::tkhd(0, 3, 1, 0), mdia}))}))});
    };
    {
        const Loaded L(movie_with_dref(dref));
        const Mp4Track& t = only_track(L);
        REQUIRE(t.data_refs.size() == 2);
        CHECK(t.data_refs[0].self);
        CHECK_FALSE(t.data_refs[1].self);
        CHECK(t.data_refs[1].location == "file:///x.wav");
        REQUIRE(t.entries.size() == 2);
        CHECK(t.entries[0].data_reference_index == 1);
        CHECK(t.entries[1].data_reference_index == 2);
        CHECK(t.data_location() == ag4::Mp4DataLocation::External);
        CHECK(t.issues.empty());
    }
    {   // an `alis` entry with the self flag, a `urn `
        const Bytes d = mb::box("dinf", mb::full_box("dref", 0, 0, mb::cat({mb::u32(2), mb::full_box("alis", 0, 1, mb::zeros(8)), mb::full_box("urn ", 0, 0, mb::cat({mb::cstr("name"), mb::cstr("loc")}))})));
        const Loaded L(movie_with_dref(d));
        const Mp4Track& t = only_track(L);
        REQUIRE(t.data_refs.size() == 2);
        CHECK(t.data_refs[0].type == mp4_type("alis"));
        CHECK(t.data_refs[0].self);
        CHECK(t.data_refs[1].type == mp4_type("urn "));
        CHECK(t.data_refs[1].location == "name");
    }
    {   // the count says 3, two entries
        const Bytes d = mb::box("dinf", mb::full_box("dref", 0, 0, mb::cat({mb::u32(3), mb::full_box("url ", 0, 1), mb::full_box("url ", 0, 1)})));
        const Loaded L(movie_with_dref(d));
        CHECK(has_issue(only_track(L).issues, "'dref' declares 3 entries, 2 found"));
    }
    {   // no dref at all: where the data are is unknown, reported
        const Loaded L(movie_with_dref(mb::box("dinf")));
        const Mp4Track& t = only_track(L);
        CHECK_FALSE(t.has_dref);
        CHECK(t.data_location() == ag4::Mp4DataLocation::Unknown);
        CHECK(has_issue(t.issues, "no 'dref'"));
    }
    {   // an entry refers beyond the dref
        const Bytes d = mb::box("dinf", mb::full_box("dref", 0, 0, mb::cat({mb::u32(1), mb::full_box("url ", 0, 1)})));
        const Loaded L(movie_with_dref(d));
        CHECK(only_track(L).data_location() == ag4::Mp4DataLocation::Unknown);   // entry 2 refers to a dref entry that does not exist
    }
}

TEST_CASE("movie: a moov without mvhd, a trak without mdia or tkhd are reported", "[mp4]") {
    {
        const Loaded L(mb::cat({mb::ftyp("M4A ", 0, {"M4A "}), mb::box("moov", mb::box("free", mb::zeros(4)))}));
        CHECK_FALSE(L.movie.header);
        CHECK(has_issue(L.movie.issues, "no 'mvhd'"));
        CHECK(L.movie.tracks.empty());
    }
    {
        const Loaded L(mb::cat({mb::ftyp("M4A ", 0, {"M4A "}), mb::box("moov", mb::cat({mb::mvhd(0, 1000, 0, 2), mb::box("trak", mb::box("free", mb::zeros(4)))}))}));
        const Mp4Track& t = only_track(L);
        CHECK_FALSE(t.header);
        CHECK(has_issue(t.issues, "no 'tkhd'"));
        CHECK(has_issue(t.issues, "no 'mdia'"));
        CHECK_FALSE(t.table.usable);
    }
    {   // mdia without mdhd, hdlr, minf
        const Loaded L(mb::cat({mb::ftyp("M4A ", 0, {"M4A "}), mb::box("moov", mb::box("trak", mb::cat({mb::tkhd(0, 3, 1, 0), mb::box("mdia", mb::box("free", mb::zeros(4)))})))}));
        const Mp4Track& t = only_track(L);
        CHECK(has_issue(t.issues, "no 'mdhd'"));
        CHECK(has_issue(t.issues, "no 'hdlr'"));
        CHECK(has_issue(t.issues, "no 'minf'"));
    }
}

TEST_CASE("issues become diagnostics with their path and position", "[mp4]") {
    Mp4Issues issues;
    issues.push_back({Severity::Warning, 42, "moov/trak/mdia/mdhd", "something"});
    issues.push_back({Severity::Info, 7, "moov", "else"});
    ag4::Diagnostics d;
    ag4::mp4_issue_diagnostics(issues, d);
    REQUIRE(d.entries().size() == 2);
    CHECK(d.entries()[0].severity == Severity::Warning);
    CHECK(d.entries()[0].position == 42);
    CHECK(d.entries()[0].structure_path == "moov/trak/mdia/mdhd");
    CHECK(d.entries()[0].text == "something");
    CHECK(d.entries()[1].severity == Severity::Info);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The sample descriptions
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("stsd, ISO shape: the 36-byte AudioSampleEntry and the esds range", "[mp4]") {
    mb::tracks::Aac a;
    a.frames = 5;
    a.rate = 44100;
    const mb::TrackSpec spec = mb::tracks::aac(a);
    const mb::Built built = mb::file_of(movie_of({spec}));
    const Loaded L(built.bytes);
    const Mp4Track& t = only_track(L);
    REQUIRE(t.entries.size() == 1);
    const ag4::Mp4SampleEntry& e = t.entries[0];
    CHECK(e.format == mp4_type("mp4a"));
    CHECK(e.audio);
    CHECK(e.layout == ag4::Mp4EntryLayout::Iso);
    CHECK(e.data_reference_index == 1);
    CHECK(e.version == 0);
    CHECK(e.channels == 2);
    CHECK(e.sample_size == 16);
    CHECK(e.compression_id == 0);
    CHECK(e.packet_size == 0);
    CHECK(e.sample_rate_16_16 == (44100u << 16));
    CHECK(e.sample_rate == 44100.0);
    CHECK(same_range(e.esds, sub_box_payload(built.bytes, spec.entries[0], "esds")));
    CHECK_FALSE(e.has_wave);
    CHECK_FALSE(e.dac3);
    CHECK(t.issues.empty());
}

TEST_CASE("stsd, ISO shape: the codec configuration boxes are byte ranges", "[mp4]") {
    mb::Dac3 d3;
    mb::Dops dops;
    mb::AlacCookie cookie;
    const Bytes dec3 = mb::dec3(640, {mb::Dec3Sub{}});
    testsupport::flacb::Block streaminfo;
    streaminfo.payload = Bytes(34, std::byte{1});
    const Bytes dfla = mb::dfla({streaminfo});
    struct Case {
        const char* format;
        Bytes child;
        const char* type;
        std::optional<ag4::ByteRange> ag4::Mp4SampleEntry::*slot;
    };
    const Case cases[] = {{"ac-3", mb::dac3(d3), "dac3", &ag4::Mp4SampleEntry::dac3},
                          {"ec-3", dec3, "dec3", &ag4::Mp4SampleEntry::dec3},
                          {"Opus", mb::dops(dops), "dOps", &ag4::Mp4SampleEntry::dops},
                          {"fLaC", dfla, "dfLa", &ag4::Mp4SampleEntry::dfla},
                          {"alac", mb::alac_box(cookie), "alac", &ag4::Mp4SampleEntry::alac}};
    for (const Case& c : cases) {
        INFO(c.format);
        mb::TrackSpec t = small_track(1, "soun");
        t.entries = {mb::audio_entry(c.format, 2, 16, mb::rate_16_16(48000), c.child)};
        const mb::Built built = mb::file_of(movie_of({t}));
        const Loaded L(built.bytes);
        const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
        CHECK(e.format == mb::fourcc(c.format));
        CHECK(same_range(e.*(c.slot), ag4::ByteRange{pos_of(built.bytes, c.child) + 8, c.child.size() - 8}));
        // the others stay empty
        const int found = int(e.esds.has_value()) + int(e.dac3.has_value()) + int(e.dec3.has_value()) + int(e.dops.has_value()) + int(e.dfla.has_value()) + int(e.alac.has_value());
        CHECK(found == 1);
    }
}

TEST_CASE("stsd, ISO shape: a rate above 65535 is saturated in the entry; an entry version other than 0 is reported", "[mp4]") {
    mb::TrackSpec t = small_track(1, "soun");
    t.entries = {mb::audio_entry("fLaC", 2, 24, mb::rate_16_16(192000))};   // 65535 << 16
    const Loaded L(mb::file_of(movie_of({t})).bytes);
    const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
    CHECK(e.sample_rate_16_16 == (65535u << 16));
    CHECK(e.sample_rate == 65535.0);
    CHECK(e.sample_size == 24);

    // ISO entry_version 1 (bytes 8..9 of the entry payload) in an stsd of version 1 (ISO's AudioSampleEntryV1): the 36 bytes are read, the
    // version is kept and reported
    Bytes entry = mb::audio_entry("mp4a", 2, 16, 44100u << 16);
    entry[8 + 8 + 1] = std::byte{1};
    t.entries = {entry};
    Bytes file = mb::file_of(movie_of({t})).bytes;
    file[pos_of(file, mb::text("stsd")) + 4] = std::byte{1};   // the version of stsd
    const Loaded L1(file);
    const ag4::Mp4SampleEntry& e1 = only_track(L1).entries.at(0);
    CHECK(e1.version == 1);
    CHECK(e1.layout == ag4::Mp4EntryLayout::Iso);
    CHECK(e1.channels == 2);
    CHECK(has_issue(only_track(L1).issues, "entry version 1", Severity::Info));
}

// Decision 8 (owner, 2026-10-15; corpus bytewise_lpcm_without_qt_brand.mov read 1 Hz and 3 channels, bytewise_qt_v1_entry_isom_brand.mov codec other):
// FFmpeg's rule, a sound description of version 1 or 2 in an stsd of version 0 has the QuickTime layout without the brand qt as well.
TEST_CASE("stsd: a version 1 or 2 entry in an stsd of version 0 has the QuickTime layout in an ISO file too", "[mp4]") {
    {   // version 2 lpcm in an M4A-branded file: the float64 rate and the channel count of version 2
        mb::tracks::Pcm p;
        p.frames = 20;
        p.qt_version = 2;
        p.iso = true;   // the ISO hdlr
        const Loaded L(mb::file_of(movie_of({mb::tracks::pcm(p)})).bytes);
        const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
        CHECK(e.layout == ag4::Mp4EntryLayout::QuickTimeV2);
        CHECK(e.sample_rate == 44100.0);
        CHECK(e.v2_channels == 2);
    }
    {   // version 1 mp4a with wave/esds behind the 16 extra bytes
        const Bytes wave_atom = mb::wave({mb::frma("mp4a"), mb::box("esds", mb::zeros(6))});
        mb::TrackSpec t = small_track(1, "soun");
        t.entries = {mb::qt_audio_entry_v1("mp4a", 2, 16, -2, mb::rate_16_16(44100), 1024, 0, 0, 2, wave_atom)};
        const Loaded L(mb::file_of(movie_of({t})).bytes);
        const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
        CHECK(e.layout == ag4::Mp4EntryLayout::QuickTimeV1);
        CHECK(e.samples_per_packet == 1024);
        CHECK(e.has_wave);
        CHECK(e.esds.has_value());
    }
}

TEST_CASE("stsd, QuickTime version 0 and 1: the extra fields", "[mp4]") {
    mb::tracks::Pcm p;
    p.frames = 20;
    p.chunk_frames = 10;
    p.qt_version = 0;
    {
        const mb::Built built = mb::file_of(qt_movie({mb::tracks::pcm(p)}));
        const Loaded L(built.bytes);
        const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
        CHECK(e.format == mp4_type("twos"));
        CHECK(e.layout == ag4::Mp4EntryLayout::Iso);   // QuickTime version 0 has the 36 bytes
        CHECK(e.version == 0);
        CHECK(e.channels == 2);
        CHECK(e.sample_size == 16);
        CHECK(e.sample_rate == 44100.0);
    }
    p.qt_version = 1;
    p.bits = 24;
    p.format = "in24";
    {
        const mb::Built built = mb::file_of(qt_movie({mb::tracks::pcm(p)}));
        const Loaded L(built.bytes);
        const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
        CHECK(e.format == mp4_type("in24"));
        CHECK(e.layout == ag4::Mp4EntryLayout::QuickTimeV1);
        CHECK(e.version == 1);
        CHECK(e.revision == 0);
        CHECK(e.channels == 2);
        CHECK(e.sample_size == 24);
        CHECK(e.compression_id == 0);
        CHECK(e.sample_rate_16_16 == (44100u << 16));
        CHECK(e.samples_per_packet == 1);
        CHECK(e.bytes_per_packet == 3);
        CHECK(e.bytes_per_frame == 6);
        CHECK(e.bytes_per_sample == 3);
    }
}

TEST_CASE("stsd, QuickTime version 1 with the compression ID -2: one frame per sample", "[mp4]") {
    mb::TrackSpec t = small_track(1, "soun");
    t.entries = {mb::qt_audio_entry_v1("mp4a", 2, 16, -2, mb::rate_16_16(44100), 1024, 0, 0, 2)};
    const Loaded L(mb::file_of(qt_movie({t})).bytes);
    const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
    CHECK(e.layout == ag4::Mp4EntryLayout::QuickTimeV1);
    CHECK(e.compression_id == -2);
    CHECK(e.samples_per_packet == 1024);
    CHECK(e.bytes_per_packet == 0);
    CHECK(e.bytes_per_frame == 0);
    CHECK(e.bytes_per_sample == 2);
}

TEST_CASE("stsd, QuickTime version 2: float64 rate, channel count, lpcm flags", "[mp4]") {
    mb::tracks::Pcm p;
    p.format = "lpcm";
    p.qt_version = 2;
    p.rate = 96000;
    p.channels = 6;
    p.bits = 24;
    p.frames = 10;
    p.chunk_frames = 5;
    const mb::Built built = mb::file_of(qt_movie({mb::tracks::pcm(p)}));
    const Loaded L(built.bytes);
    const Mp4Track& t = only_track(L);
    const ag4::Mp4SampleEntry& e = t.entries.at(0);
    CHECK(e.format == mp4_type("lpcm"));
    CHECK(e.layout == ag4::Mp4EntryLayout::QuickTimeV2);
    CHECK(e.version == 2);
    CHECK(e.channels == 3);        // always3
    CHECK(e.sample_size == 16);    // always16
    CHECK(e.compression_id == -2);
    CHECK(e.packet_size == 0);
    CHECK(e.sample_rate_16_16 == 0x10000);
    CHECK(e.size_of_struct_only == 72);
    CHECK(e.sample_rate == 96000.0);
    CHECK(e.v2_channels == 6);
    CHECK(e.const_bits_per_channel == 24);
    CHECK((e.format_flags & 0x4) == 0x4);   // signed integer
    CHECK((e.format_flags & 0x2) == 0x2);   // big endian
    CHECK((e.format_flags & 0x8) == 0x8);   // packed
    CHECK(e.const_bytes_per_audio_packet == 18);
    CHECK(e.const_lpcm_frames_per_audio_packet == 1);
    CHECK(t.issues.empty());

    // a fractional rate survives as float64
    mb::TrackSpec ts = small_track(1, "soun");
    ts.entries = {mb::qt_audio_entry_v2("lpcm", 44100.5, 2, 16, 0x4, 4, 1)};
    const Loaded L2(mb::file_of(qt_movie({ts})).bytes);
    CHECK(only_track(L2).entries.at(0).sample_rate == 44100.5);

    // constants that QuickTime fixes but the file does not hold are reported
    Bytes entry = mb::qt_audio_entry_v2("lpcm", 48000.0, 2, 16, 0x4, 4, 1);
    entry[8 + 16 + 1] = std::byte{4};   // "always3" -> 4
    ts.entries = {entry};
    const Loaded L3(mb::file_of(qt_movie({ts})).bytes);
    CHECK(has_issue(only_track(L3).issues, "does not have the constant fields", Severity::Info));
}

TEST_CASE("stsd, QuickTime packaging: wave with frma, esds and the terminator; chan", "[mp4]") {
    mb::tracks::Aac a;
    a.frames = 4;
    a.quicktime_wave = true;
    const mb::TrackSpec spec = mb::tracks::aac(a);
    const mb::Built built = mb::file_of(qt_movie({spec}));
    const Loaded L(built.bytes);
    const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
    CHECK(e.layout == ag4::Mp4EntryLayout::QuickTimeV1);
    CHECK(e.compression_id == -2);
    CHECK(e.has_wave);
    CHECK(e.wave_terminated);
    REQUIRE(e.wave_format);
    CHECK(*e.wave_format == mp4_type("mp4a"));
    CHECK_FALSE(e.sinf_format);
    CHECK(same_range(e.esds, sub_box_payload(built.bytes, spec.entries[0], "esds")));

    // a wave without the terminator, with a channel layout atom after it
    mb::TrackSpec t = small_track(1, "soun");
    t.entries = {mb::qt_audio_entry_v1("mp4a", 6, 16, 0, mb::rate_16_16(48000), 1024, 0, 0, 2,
                                       mb::cat({mb::wave({mb::frma("mp4a")}, false), mb::chan(0x00780006, 0x3F)}))};
    const Loaded L2(mb::file_of(qt_movie({t})).bytes);
    const ag4::Mp4SampleEntry& e2 = only_track(L2).entries.at(0);
    CHECK(e2.has_wave);
    CHECK_FALSE(e2.wave_terminated);
    REQUIRE(e2.chan);
    CHECK(e2.chan->layout_tag == 0x00780006);
    CHECK(e2.chan->bitmap == 0x3F);
    CHECK(e2.chan->description_count == 0);
    CHECK_FALSE(e2.esds);
}

TEST_CASE("stsd, ALAC: the cookie box inside a wave (the compatibility form) and directly", "[mp4]") {
    mb::AlacCookie cookie;
    const Bytes alac = mb::alac_box(cookie);
    mb::TrackSpec t = small_track(1, "soun");
    t.entries = {mb::qt_audio_entry_v1("alac", 2, 16, 0xFFFE, mb::rate_16_16(44100), 4096, 0, 0, 2, mb::wave({mb::frma("alac"), alac}))};
    const mb::Built built = mb::file_of(qt_movie({t}));
    const Loaded L(built.bytes);
    const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
    CHECK(same_range(e.alac, ag4::ByteRange{pos_of(built.bytes, alac) + 8, alac.size() - 8}));
    CHECK(*e.wave_format == mp4_type("alac"));
    CHECK(e.wave_terminated);
}

TEST_CASE("stsd: an encrypted entry names its original format in sinf/frma", "[mp4]") {
    mb::TrackSpec t = small_track(1, "soun");
    t.entries = {mb::audio_entry("enca", 2, 16, mb::rate_16_16(44100), mb::box("sinf", mb::cat({mb::frma("mp4a"), mb::full_box("schm", 0, 0, mb::cat({mb::text("cenc"), mb::u32(0x10000)}))})))};
    const Loaded L(mb::file_of(movie_of({t})).bytes);
    const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
    CHECK(e.format == mp4_type("enca"));
    REQUIRE(e.sinf_format);
    CHECK(*e.sinf_format == mp4_type("mp4a"));
    CHECK_FALSE(e.wave_format);
}

// Found by fuzz_mp4 on 2026-12-23: the walk took a `dref` in an `stsd` for the data reference box, a container with 8 fixed bytes, and the audio fields were
// read past the end of its 20 bytes.  What lies directly in an `stsd` is a sample entry, whatever its type is called.
TEST_CASE("stsd: an entry with the name of a container box is a sample entry", "[mp4]") {
    const Bytes hdlr_child = mb::box("hdlr", mb::zeros(4));
    const std::pair<const char*, uint32_t> kTypes[] = {{"dref", mp4_type("dref")}, {"stsd", mp4_type("stsd")}, {"meta", mp4_type("meta")}, {"moov", mp4_type("moov")}};
    for (const auto& [type, code] : kTypes) {
        INFO(type);
        {   // 20 bytes: shorter than the 28 fixed bytes of a sound entry
            mb::TrackSpec t = small_track(1, "soun");
            t.entries = {mb::box(type, mb::cat({hdlr_child, mb::zeros(8)}))};
            const Loaded L(mb::file_of(movie_of({t})).bytes);
            const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
            CHECK(e.format == code);
            CHECK_FALSE(e.audio);
        }
        {   // long enough: read as a sound entry of an unknown format
            mb::TrackSpec t = small_track(1, "soun");
            t.entries = {mb::audio_entry(type, 2, 16, mb::rate_16_16(44100))};
            const Loaded L(mb::file_of(movie_of({t})).bytes);
            const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
            CHECK(e.format == code);
            CHECK(e.audio);
            CHECK(e.channels == 2);
        }
    }
}

TEST_CASE("stsd: several entries, a declared count that differs, a short entry", "[mp4]") {
    mb::TrackSpec t = small_track(1, "soun");
    t.entries = {mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100)), mb::audio_entry("alac", 1, 24, mb::rate_16_16(48000), {}, 1)};
    {
        const Loaded L(mb::file_of(movie_of({t})).bytes);
        const Mp4Track& tr = only_track(L);
        REQUIRE(tr.entries.size() == 2);
        CHECK(tr.entries[0].format == mp4_type("mp4a"));
        CHECK(tr.entries[1].format == mp4_type("alac"));
        CHECK(tr.entries[1].channels == 1);
        CHECK(tr.entries[1].sample_size == 24);
        CHECK(tr.entries[1].sample_rate == 48000.0);
    }
    {   // the count says 3, two entries follow
        Bytes stsd = mb::stsd(t.entries);
        stsd[15] = std::byte{3};   // box header 8, version and flags 4, then the u32 entry count
        const Bytes stbl = mb::box("stbl", mb::cat({stsd, mb::stts({}), mb::stsc({}), mb::stsz_table({}), mb::stco({})}));
        const Bytes minf = mb::box("minf", mb::cat({mb::smhd(), mb::dinf(), stbl}));
        const Bytes mdia = mb::box("mdia", mb::cat({mb::mdhd(0, 8000, 0, 0x55C4), mb::hdlr_iso("soun"), minf}));
        const Loaded L(mb::cat({mb::ftyp("M4A ", 0, {"M4A "}), mb::box("moov", mb::cat({mb::mvhd(0, 1000, 0, 2), mb::box("trak", mb::cat({mb::tkhd(0, 3, 1, 0), mdia}))}))}));
        CHECK(has_issue(only_track(L).issues, "'stsd' declares 3 entries, 2 found"));
    }
    {   // a sound entry too short for its fixed part: the walker reports it; here it is listed without audio fields
        mb::TrackSpec s = small_track(1, "soun");
        s.entries = {mb::box("mp4a", mb::cat({mb::zeros(6), mb::u16(1), mb::zeros(10)}))};
        const Loaded L(mb::file_of(movie_of({s})).bytes);
        const ag4::Mp4SampleEntry& e = only_track(L).entries.at(0);
        CHECK(e.format == mp4_type("mp4a"));
        CHECK(e.data_reference_index == 1);
        CHECK_FALSE(e.audio);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The sample tables
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("sample table: a consistent track, every number", "[mp4]") {
    const Loaded L(table_file(good_tables()));
    const Mp4Track& t = only_track(L);
    const ag4::Mp4SampleTable& tab = t.table;
    CHECK(tab.usable);
    CHECK(tab.sample_count == 6);
    CHECK(tab.stts_samples == 6);
    CHECK(tab.stsc_samples == 6);
    CHECK(tab.stsz_samples == 6);
    CHECK(tab.duration == 4 * 1024 + 2 * 512);
    CHECK(tab.stts_entries == 2);
    CHECK(tab.stsc_entries == 1);
    CHECK(tab.chunk_count == 2);
    CHECK(tab.constant_size == 0);
    CHECK(tab.size_field_bits == 32);
    CHECK_FALSE(tab.offsets_64);
    CHECK(t.issues.empty());
    const ag4::Mp4SampleList list = located(L);
    CHECK(list.problem == Mp4SampleProblem::None);
    CHECK(list.complete);
    check_samples(list.samples, good_samples());
}

TEST_CASE("sample table: the cursor delivers the same samples one by one and then ends", "[mp4]") {
    const Loaded L(table_file(good_tables()));
    ag4::Budget b(L.limits);
    ag4::Mp4SampleCursor c(L.src, L.track().table, b);
    Mp4Sample s;
    const std::vector<Want> want = good_samples();
    for (size_t i = 0; i < want.size(); ++i) {
        REQUIRE(c.next(s));
        CHECK(c.index() == i + 1);
        CHECK(s.offset == want[i].offset);
    }
    CHECK_FALSE(c.next(s));
    CHECK(c.problem() == Mp4SampleProblem::None);
    CHECK_FALSE(c.next(s));   // stays at the end
    CHECK(c.index() == 6);
    CHECK(b.mp4_sample_ranges.used() == 6);
}

TEST_CASE("sample table: co64 gives the same samples as stco", "[mp4]") {
    const uint64_t base = table_base();
    const Loaded L(table_file(with(kStcoAt, mb::co64({base, base + 20}))));
    const ag4::Mp4SampleTable& tab = L.track().table;
    CHECK(tab.usable);
    CHECK(tab.offsets_64);
    check_samples(located(L).samples, good_samples());
}

TEST_CASE("sample table: a constant sample size has no table", "[mp4]") {
    const uint64_t base = table_base();
    std::vector<Bytes> t = good_tables();
    t[kStszAt] = mb::stsz_constant(5, 6);
    t[kStcoAt] = mb::stco({base, base + 20});
    const Loaded L(table_file(t));
    const ag4::Mp4SampleTable& tab = L.track().table;
    CHECK(tab.usable);
    CHECK(tab.constant_size == 5);
    CHECK(tab.size_field_bits == 0);
    const auto s = located(L).samples;
    REQUIRE(s.size() == 6);
    for (const Mp4Sample& x : s) CHECK(x.size == 5);
    CHECK(s[1].offset == base + 5);
    CHECK(s[3].offset == base + 20);
    CHECK(s[5].offset == base + 30);
}

TEST_CASE("sample table: stsc with several runs and sample descriptions", "[mp4]") {
    // chunks of 2, 2, 1, 1 samples (6 in all): runs {1,2,1}, {3,1,2}
    const uint64_t b = table_base();
    std::vector<Bytes> t = good_tables();
    t[kStsdAt] = mb::stsd({mb::audio_entry("twos", 2, 16, mb::rate_16_16(44100)), mb::audio_entry("twos", 2, 16, mb::rate_16_16(44100))});
    t[kStscAt] = mb::stsc({{1, 2, 1}, {3, 1, 2}});
    t[kStcoAt] = mb::stco({b, b + 10, b + 20, b + 30});
    const Loaded L(table_file(t));
    const ag4::Mp4SampleTable& tab = L.track().table;
    REQUIRE(tab.usable);
    CHECK(tab.chunk_count == 4);
    const auto s = located(L).samples;
    REQUIRE(s.size() == 6);
    const uint64_t off[] = {b, b + 4, b + 10, b + 12, b + 20, b + 30};
    const uint32_t chunk[] = {1, 1, 2, 2, 3, 4};
    const uint32_t desc[] = {1, 1, 1, 1, 2, 2};
    const uint32_t size[] = {4, 6, 2, 8, 5, 3};
    for (size_t i = 0; i < 6; ++i) {
        INFO("sample " << i);
        CHECK(s[i].offset == off[i]);
        CHECK(s[i].chunk == chunk[i]);
        CHECK(s[i].description == desc[i]);
        CHECK(s[i].size == size[i]);
    }
}

TEST_CASE("sample table: runs of chunks without samples are skipped", "[mp4]") {
    // chunk 1 empty, chunks 2-3 two samples, then chunks 4.. none; runs {1,0}, {2,2}, {4,0}; stco has 5 chunks
    const uint64_t b = table_base();
    std::vector<Bytes> t = good_tables();
    t[kStscAt] = mb::stsc({{1, 0, 1}, {2, 3, 1}, {4, 0, 1}});
    t[kStcoAt] = mb::stco({b + 39, b, b + 20, b + 39, b + 39});
    const Loaded L(table_file(t));
    REQUIRE(L.track().table.usable);
    const auto s = located(L);
    CHECK(s.problem == Mp4SampleProblem::None);
    CHECK(s.complete);
    std::vector<Want> w = good_samples();
    for (size_t i = 0; i < w.size(); ++i) w[i].chunk = i < 3 ? 2 : 3;   // chunk 1 is empty
    check_samples(s.samples, w);
}

TEST_CASE("sample table: stz2 with field sizes 4, 8 and 16", "[mp4]") {
    const std::vector<std::pair<mb::SizeMode, const char*>> modes = {{mb::SizeMode::Stz2_4, "4"}, {mb::SizeMode::Stz2_8, "8"}, {mb::SizeMode::Stz2_16, "16"}};
    for (const auto& [mode, name] : modes) {
        for (unsigned count : {6u, 7u}) {   // an even and an odd number of nibbles
            INFO("field size " << name << ", " << count << " samples");
            mb::TrackSpec t = small_track(1, "soun");
            t.samples.clear();
            for (unsigned i = 0; i < count; ++i) t.samples.push_back(mb::Sample{Bytes((i * 5) % 16, std::byte{0x11}), 100 + i});   // sizes 0, 5, 10, 15, 4, 9, 14
            t.size_mode = mode;
            t.chunk_plan = {3};
            const mb::Built built = mb::file_of(movie_of({t}));
            const Loaded L(built.bytes);
            const ag4::Mp4SampleTable& tab = only_track(L).table;
            REQUIRE(tab.usable);
            CHECK(tab.size_field_bits == (mode == mb::SizeMode::Stz2_4 ? 4 : (mode == mb::SizeMode::Stz2_8 ? 8 : 16)));
            CHECK(tab.sample_count == count);
            const auto list = located(L);
            REQUIRE(list.complete);
            REQUIRE(list.samples.size() == count);
            for (unsigned i = 0; i < count; ++i) {
                CHECK(list.samples[i].size == t.samples[i].data.size());
                CHECK(list.samples[i].duration == t.samples[i].duration);
            }
            CHECK(joined(list.samples) == joined(built.manifest.tracks[0]));
        }
    }
}

TEST_CASE("sample table: stz2 sizes of 16 bit and a field size that is not 4, 8 or 16", "[mp4]") {
    const uint64_t b = table_base();
    std::vector<Bytes> t = good_tables();
    t[kStszAt] = mb::stz2(16, {1, 2, 3, 4, 5, 6});
    t[kStcoAt] = mb::stco({b, b + 20});
    {
        const Loaded L(table_file(t));
        REQUIRE(L.track().table.usable);
        CHECK(located(L).samples.at(5).size == 6);
    }
    {   // Decision 6 (owner, 2026-10-15; corpus bytewise_stz2_field_size_32): the field size 32 is read as the 32-bit sizes of stsz, with an Info
        Bytes sizes = mb::cat({mb::u24(0), mb::u8(32), mb::u32(6)});
        for (uint32_t v : {1u, 2u, 3u, 4u, 5u, 6u}) mb::append(sizes, mb::u32(v));
        t[kStszAt] = mb::full_box("stz2", 0, 0, sizes);
        const Loaded L(table_file(t));
        REQUIRE(L.track().table.usable);
        CHECK(L.track().table.size_field_bits == 32);
        const auto list = located(L);
        REQUIRE(list.complete);
        REQUIRE(list.samples.size() == 6);
        CHECK(list.samples[5].size == 6);
        CHECK(list.samples[5].offset == b + 20 + 4 + 5);
        CHECK(has_issue(L.track().issues, "field size 32, which is not defined", Severity::Info));
    }
    for (unsigned bad : {0u, 2u, 12u, 64u}) {
        INFO("field size " << bad);
        t[kStszAt] = mb::full_box("stz2", 0, 0, mb::cat({mb::u24(0), mb::u8(bad), mb::u32(6), mb::zeros(24)}));
        const Loaded L(table_file(t));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "field size " + std::to_string(bad)));
    }
    // 7 four-bit sizes need 4 bytes (the last nibble is padded); 3 bytes do not hold them
    t[kStszAt] = mb::full_box("stz2", 0, 0, mb::cat({mb::u24(0), mb::u8(4), mb::u32(7), mb::zeros(3)}));
    {
        const Loaded odd(table_file(t));
        CHECK_FALSE(odd.track().table.usable);
        CHECK(has_issue(odd.track().issues, "'stz2' declares 7 sizes that do not fit"));
    }
    // sizes that do not fit the box
    t[kStszAt] = mb::full_box("stz2", 0, 0, mb::cat({mb::u24(0), mb::u8(16), mb::u32(6), mb::zeros(10)}));
    const Loaded L(table_file(t));
    CHECK_FALSE(L.track().table.usable);
    CHECK(has_issue(L.track().issues, "'stz2' declares 6 sizes that do not fit"));
}

TEST_CASE("sample table: the tables must agree on one sample count", "[mp4]") {
    {   // stts counts 7
        const Loaded L(table_file(with(kSttsAt, mb::stts({{4, 1024}, {3, 512}}))));
        const ag4::Mp4SampleTable& tab = L.track().table;
        CHECK_FALSE(tab.usable);
        CHECK(tab.stts_samples == 7);
        CHECK(tab.stsz_samples == 6);
        CHECK(has_issue(L.track().issues, "disagree on the sample count: 'stts' 7, 'stsc' 6, sizes 6"));
        ag4::Budget b(L.limits);
        ag4::Mp4SampleCursor c(L.src, tab, b);
        Mp4Sample s;
        CHECK_FALSE(c.next(s));
        CHECK(c.problem() == Mp4SampleProblem::TableUnusable);
    }
    {   // stts counts 5
        const Loaded L(table_file(with(kSttsAt, mb::stts({{4, 1024}, {1, 512}}))));
        CHECK_FALSE(L.track().table.usable);
    }
    {   // stsc implies 4 samples (two chunks of two)
        const Loaded L(table_file(with(kStscAt, mb::stsc({{1, 2, 1}}))));
        const ag4::Mp4SampleTable& tab = L.track().table;
        CHECK_FALSE(tab.usable);
        CHECK(tab.stsc_samples == 4);
        CHECK(has_issue(L.track().issues, "'stsc' 4"));
    }
    {   // the size table has 5 entries, the others 6
        const Loaded L(table_file(with(kStszAt, mb::stsz_table({4, 6, 2, 8, 5}))));
        CHECK_FALSE(L.track().table.usable);
        CHECK(L.track().table.stsz_samples == 5);
    }
    {   // constant size with a count of 7
        const Loaded L(table_file(with(kStszAt, mb::stsz_constant(4, 7))));
        CHECK_FALSE(L.track().table.usable);
    }
}

TEST_CASE("sample table: the counts are added in 64 bits (no wrap at 2^32)", "[mp4]") {
    // two chunks of 0xFFFFFFFF samples imply 0x1FFFFFFFE samples; modulo 2^32 that is 0xFFFFFFFE, which stts and stsz say: all three agree only if the sum wraps
    const uint64_t b = table_base();
    std::vector<Bytes> t = good_tables();
    t[kSttsAt] = mb::stts({{0xFFFFFFFEu, 1}});
    t[kStscAt] = mb::stsc({{1, 0xFFFFFFFFu, 1}});
    t[kStszAt] = mb::stsz_constant(1, 0xFFFFFFFEu);
    t[kStcoAt] = mb::stco({b, b + 20});
    const Loaded L(table_file(t));
    const ag4::Mp4SampleTable& tab = L.track().table;
    CHECK(tab.stsc_samples == 0x1FFFFFFFEull);
    CHECK(tab.stts_samples == 0xFFFFFFFEull);
    CHECK_FALSE(tab.usable);
}

TEST_CASE("sample table: the duration is added in 64 bits and an overflow is reported", "[mp4]") {
    {   // 0xFFFFFFFF * 0xFFFFFFFF fits 64 bits
        const Loaded L(table_file(with(kSttsAt, mb::stts({{0xFFFFFFFFu, 0xFFFFFFFFu}}))));
        CHECK(L.track().table.duration == 0xFFFFFFFE00000001ull);
        CHECK(L.track().table.stts_samples == 0xFFFFFFFFull);
    }
    {   // twice does not
        const Loaded L(table_file(with(kSttsAt, mb::stts({{0xFFFFFFFFu, 0xFFFFFFFFu}, {0xFFFFFFFFu, 0xFFFFFFFFu}}))));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "overflows 64 bits"));
    }
}

TEST_CASE("sample table: stsc runs must start at chunk 1, ascend and stay inside the chunk count", "[mp4]") {
    {   // first_chunk 0
        const Loaded L(table_file(with(kStscAt, mb::stsc({{0, 3, 1}}))));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "first chunk 0"));
    }
    {   // the first run starts at 2
        const Loaded L(table_file(with(kStscAt, mb::stsc({{2, 3, 1}}))));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "does not start at chunk 1"));
    }
    {   // equal first chunks
        const Loaded L(table_file(with(kStscAt, mb::stsc({{1, 3, 1}, {1, 3, 1}}))));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "not in ascending order"));
    }
    {   // descending
        const Loaded L(table_file(with(kStscAt, mb::stsc({{1, 2, 1}, {2, 3, 1}, {1, 1, 1}}))));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "not in ascending order"));
    }
    {   // a run behind the last chunk (2 chunks)
        const Loaded L(table_file(with(kStscAt, mb::stsc({{1, 3, 1}, {3, 3, 1}}))));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "behind the last chunk (2 chunks)"));
    }
    {   // the run starting at the last chunk is inside
        const Loaded L(table_file(with(kStscAt, mb::stsc({{1, 3, 1}, {2, 3, 1}}))));
        CHECK(L.track().table.usable);
    }
    {   // no chunks, runs present
        const Loaded L(table_file(with(kStcoAt, mb::stco({}))));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "behind the last chunk (0 chunks)"));
    }
}

TEST_CASE("sample table: a sample description id outside stsd is reported but the table stays usable", "[mp4]") {
    for (uint32_t id : {0u, 2u}) {
        const Loaded L(table_file(with(kStscAt, mb::stsc({{1, 3, id}}))));
        CHECK(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "sample description that does not exist"));
    }
}

TEST_CASE("sample table: the tables must be complete", "[mp4]") {
    struct Case {
        size_t drop;
        const char* text;
    };
    for (const Case& c : {Case{kSttsAt, "no 'stts'"}, Case{kStscAt, "no 'stsc'"}, Case{kStszAt, "neither 'stsz' nor 'stz2'"}, Case{kStcoAt, "neither 'stco' nor 'co64'"}}) {
        INFO(c.text);
        std::vector<Bytes> t = good_tables();
        t.erase(t.begin() + static_cast<std::ptrdiff_t>(c.drop));
        const Loaded L(table_file(t));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, c.text));
    }
    {   // both size tables
        std::vector<Bytes> t = good_tables();
        t.push_back(mb::stz2(8, {4, 6, 2, 8, 5, 3}));
        const Loaded L(table_file(t));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "both 'stsz' and 'stz2'"));
    }
    {   // both offset tables
        const uint64_t b = table_base();
        std::vector<Bytes> t = good_tables();
        t.push_back(mb::co64({b, b + 20}));
        const Loaded L(table_file(t));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, "both 'stco' and 'co64'"));
    }
    {   // a second 'stts': the first is used, reported
        std::vector<Bytes> t = good_tables();
        t.push_back(mb::stts({{1, 5}}));
        const Loaded L(table_file(t));
        CHECK(L.track().table.usable);
        CHECK(L.track().table.duration == 4 * 1024 + 2 * 512);
        CHECK(has_issue(L.track().issues, "more than one 'stts'"));
    }
    {   // no stbl at all
        const Bytes minf = mb::box("minf", mb::cat({mb::smhd(), mb::dinf()}));
        const Bytes mdia = mb::box("mdia", mb::cat({mb::mdhd(0, 44100, 1000, 0x55C4), mb::hdlr_iso("soun"), minf}));
        const Loaded L(mb::cat({mb::ftyp("M4A ", 0, {"M4A "}), mb::box("moov", mb::box("trak", mb::cat({mb::tkhd(0, 3, 1, 0), mdia})))}));
        CHECK_FALSE(only_track(L).table.usable);
        CHECK(has_issue(only_track(L).issues, "no 'stbl'"));
    }
}

TEST_CASE("sample table: a table that does not fit its box is not read", "[mp4]") {
    struct Case {
        size_t at;
        Bytes box;
        const char* text;
    };
    const uint64_t b = table_base();
    const Case cases[] = {
        {kSttsAt, mb::full_box("stts", 0, 0, mb::cat({mb::u32(2), mb::u32(4), mb::u32(1024)})), "'stts' declares 2 entries that do not fit"},
        {kStscAt, mb::full_box("stsc", 0, 0, mb::cat({mb::u32(1), mb::u32(1), mb::u32(3)})), "'stsc' declares 1 entries that do not fit"},
        {kStszAt, mb::full_box("stsz", 0, 0, mb::cat({mb::u32(0), mb::u32(6), mb::u32(4), mb::u32(6), mb::u32(2)})), "'stsz' declares 6 entries that do not fit"},
        {kStcoAt, mb::full_box("stco", 0, 0, mb::cat({mb::u32(2), mb::u32(static_cast<uint32_t>(b))})), "'stco' declares 2 entries that do not fit"},
        {kStcoAt, mb::full_box("co64", 0, 0, mb::cat({mb::u32(2), mb::u64(b), mb::u32(0)})), "'co64' declares 2 entries that do not fit"},
        {kSttsAt, mb::full_box("stts", 0, 0, mb::cat({mb::u32(0xFFFFFFFFu)})), "'stts' declares 4294967295 entries that do not fit"},
        {kStscAt, mb::full_box("stsc", 0, 0, mb::u16(0)), "has 6 bytes, 8 are needed"},
    };
    for (const Case& c : cases) {
        INFO(c.text);
        const Loaded L(table_file(with(c.at, c.box)));
        CHECK_FALSE(L.track().table.usable);
        CHECK(has_issue(L.track().issues, c.text));
    }
}

TEST_CASE("sample table: empty tables (a fragmented file's moov) are usable and have no samples", "[mp4]") {
    std::vector<Bytes> t = {mb::stsd({mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100))}), mb::stts({}), mb::stsc({}), mb::stsz_table({}), mb::stco({})};
    const Loaded L(table_file(t));
    const ag4::Mp4SampleTable& tab = L.track().table;
    CHECK(tab.usable);
    CHECK(tab.sample_count == 0);
    CHECK(tab.duration == 0);
    CHECK(L.track().issues.empty());
    const auto list = located(L);
    CHECK(list.samples.empty());
    CHECK(list.complete);
    CHECK(list.problem == Mp4SampleProblem::None);
    // co64 and stz2 empty as well
    t[kStszAt] = mb::stz2(4, {});
    t[kStcoAt] = mb::co64({});
    const Loaded L2(table_file(t));
    CHECK(L2.track().table.usable);
    CHECK(located(L2).complete);
}

TEST_CASE("sample table: a chunk offset past the file ends the samples with a problem", "[mp4]") {
    const uint64_t size = table_file(good_tables()).size();
    const Loaded L(table_file(with(kStcoAt, mb::stco({table_base(), size + 100}))));
    REQUIRE(L.track().table.usable);   // the table is consistent; the file is too short
    const auto list = located(L);
    CHECK(list.problem == Mp4SampleProblem::PastFile);
    CHECK_FALSE(list.complete);
    check_samples(list.samples, good_prefix(3));   // the first chunk is fine
}

TEST_CASE("sample table: a sample that runs past the end of the file", "[mp4]") {
    const uint64_t size = table_file(good_tables()).size();
    // chunk 2 (8 + 5 + 3 bytes) starts 15 bytes before the end of the file: the third sample ends one byte past it
    const Loaded L(table_file(with(kStcoAt, mb::stco({table_base(), size - 15}))));
    const auto list = located(L);
    CHECK(list.problem == Mp4SampleProblem::PastFile);
    CHECK_FALSE(list.complete);
    REQUIRE(list.samples.size() == 5);
    CHECK(list.samples[4].offset == size - 15 + 8);
    CHECK(list.samples[4].offset + list.samples[4].size == size - 2);

    // up to the last byte of the file is inside
    const Loaded fits(table_file(with(kStcoAt, mb::stco({table_base(), size - 16}))));
    const auto ok = located(fits);
    CHECK(ok.problem == Mp4SampleProblem::None);
    CHECK(ok.complete);
    CHECK(ok.samples.back().offset + ok.samples.back().size == size);
}

TEST_CASE("sample table: offsets that overflow 64 bits", "[mp4]") {
    {   // the chunk starts 2 bytes below 2^64; the first sample has 4 bytes
        const Loaded L(table_file(with(kStcoAt, mb::co64({0xFFFFFFFFFFFFFFFEull, 0}))));
        REQUIRE(L.track().table.usable);
        const auto list = located(L);
        CHECK(list.problem == Mp4SampleProblem::OffsetOverflow);
        CHECK(list.samples.empty());
    }
    {   // fits 64 bits but not the file
        const Loaded L(table_file(with(kStcoAt, mb::co64({0xFFFFFFFFFFFFFFF0ull, 0}))));
        const auto list = located(L);
        CHECK(list.problem == Mp4SampleProblem::PastFile);
        CHECK(list.samples.empty());
    }
    {   // a chunk offset above 2^32 in co64 is read in full
        const Loaded L(table_file(with(kStcoAt, mb::co64({0x100000000ull + table_base(), 0}))));
        const auto list = located(L);
        CHECK(list.problem == Mp4SampleProblem::PastFile);
    }
    {   // sizes that add up past 2^64 within a chunk
        std::vector<Bytes> t = good_tables();
        t[kStszAt] = mb::stsz_table({0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 4, 4, 4});
        t[kStcoAt] = mb::co64({0xFFFFFFFFFFFFFFF0ull, 0});
        const Loaded L(table_file(t));
        const auto list = located(L);
        CHECK(list.problem != Mp4SampleProblem::None);
        CHECK(list.samples.empty());
    }
}

TEST_CASE("sample table: zero-size samples are located", "[mp4]") {
    const uint64_t b = table_base();
    const Loaded L(table_file(with(kStszAt, mb::stsz_table({4, 0, 2, 0, 5, 0}))));
    const auto list = located(L);
    REQUIRE(list.complete);
    CHECK(list.samples[1].size == 0);
    CHECK(list.samples[1].offset == b + 4);
    CHECK(list.samples[2].offset == b + 4);
    CHECK(list.samples[3].offset == b + 20);
    CHECK(list.samples[4].offset == b + 20);
    CHECK(list.samples[5].offset == b + 25);
}

TEST_CASE("sample table: truncated tables behind the header are the walker's business, the cursor stops on a source that delivers less", "[mp4]") {
    // a source that claims the size of the file but delivers nothing past the moov start: the table windows fail
    struct Short : ag4::ByteSource {
        const ag4::ByteSource& inner;
        uint64_t limit;
        Short(const ag4::ByteSource& i, uint64_t l) : inner(i), limit(l) {}
        uint64_t size() const override { return inner.size(); }
        size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
            if (offset >= limit) return 0;
            const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size(), limit - offset));
            return inner.read_at(offset, dst.first(n));
        }
    };
    std::vector<Bytes> order = good_tables();
    std::swap(order[kStszAt], order[kStcoAt]);   // the size table last
    const Loaded L(table_file(order));
    const ag4::Mp4SampleTable& tab = L.track().table;
    REQUIRE(tab.usable);
    const Short cut(L.src, tab.stsz.offset + 12 + 8);   // two sizes of the table, no more
    ag4::Budget b(L.limits);
    ag4::Mp4SampleCursor c(cut, tab, b);
    Mp4Sample s;
    CHECK(c.next(s));
    CHECK(c.next(s));
    CHECK_FALSE(c.next(s));
    CHECK(c.problem() == Mp4SampleProblem::TableTruncated);
}

TEST_CASE("sample table: the work budget bounds the walk of the tables and of the samples", "[mp4]") {
    {   // the parse walks 2 stts entries and 1 stsc entry: 3 units; the cursor takes one per sample
        ag4::Limits lim;
        lim.max_mp4_sample_ranges = 3 + 2;
        Loaded L(table_file(good_tables()), lim);
        REQUIRE(L.track().table.usable);
        ag4::Mp4SampleCursor c(L.src, L.track().table, L.budget);
        Mp4Sample s;
        CHECK(c.next(s));
        CHECK(c.next(s));
        CHECK(status_of([&] { (void)c.next(s); }) == AG4_WORK_BUDGET_EXCEEDED);
    }
    {   // locate_samples throws the same
        ag4::Limits lim;
        lim.max_mp4_sample_ranges = 3 + 5;
        Loaded L(table_file(good_tables()), lim);
        CHECK(status_of([&] { (void)ag4::locate_samples(L.src, L.track().table, L.budget); }) == AG4_WORK_BUDGET_EXCEEDED);
    }
    {   // exactly enough
        ag4::Limits lim;
        lim.max_mp4_sample_ranges = 3 + 6;
        Loaded L(table_file(good_tables()), lim);
        const auto list = ag4::locate_samples(L.src, L.track().table, L.budget);
        CHECK(list.complete);
    }
    {   // the tables themselves: 2 stts entries pass a limit of 2, the stsc entry makes it 3
        ag4::Limits lim;
        lim.max_mp4_sample_ranges = 2;
        const Bytes f = table_file(good_tables());
        CHECK(status_of([&] { const Loaded L(f, lim); }) == AG4_WORK_BUDGET_EXCEEDED);
    }
}

TEST_CASE("sample table: the rest of a chunk in one step gives what the samples one by one give", "[mp4]") {
    std::mt19937 rng(0x5A11);
    size_t stepped = 0, refused = 0;
    for (int round = 0; round < 300; ++round) {
        INFO("round " << round);
        // the model: chunks of samples with their sizes, one stsc entry per chunk, stts entries of any length
        const uint32_t chunks = 1 + rng() % 6;
        const uint32_t longest = round % 10 == 0 ? 6000 : 40;   // 6000 sizes are longer than a window of the size table
        std::vector<uint32_t> sizes, offsets, counts;
        for (uint32_t c = 0; c < chunks; ++c) {
            counts.push_back(1 + rng() % longest);
            offsets.push_back(rng() % 1000);
            const bool same = rng() % 2 == 0;
            for (uint32_t i = 0; i < counts.back(); ++i) sizes.push_back(same ? 7 : rng() % 9);   // 0 is a size, too
        }
        Bytes f(round % 3 == 0 ? 1100 + rng() % 200 : 100000);   // some samples lie behind the end of a short file
        ag4::Mp4SampleTable t;
        const auto table = [&](const Bytes& payload) {
            const ag4::ByteRange r{f.size(), payload.size()};
            mb::append(f, payload);
            return r;
        };
        const bool behind_the_tables = round % 3 == 0;
        Bytes stts = mb::zeros(8), stsc = mb::zeros(8), stsz = mb::zeros(12), stco = mb::zeros(8);
        for (size_t left = sizes.size(); left > 0;) {
            const uint32_t n = static_cast<uint32_t>(std::min<size_t>(left, 1 + rng() % 50));
            mb::append(stts, mb::cat({mb::u32(n), mb::u32(1024)}));
            ++t.stts_entries;
            left -= n;
        }
        for (const uint32_t s : sizes) mb::append(stsz, mb::u32(s));
        for (uint32_t c = 0; c < chunks; ++c) mb::append(stsc, mb::cat({mb::u32(c + 1), mb::u32(counts[c]), mb::u32(1)}));
        t.stts = table(stts);
        t.stsc = table(stsc);
        t.stsz = table(stsz);
        // the offsets of a short file count from close to its end, so that a chunk may run past it
        const uint64_t end = f.size() + stco.size() + 4 * chunks;
        for (uint32_t& o : offsets) o += behind_the_tables ? static_cast<uint32_t>(end - 1000) : 0;
        for (const uint32_t o : offsets) mb::append(stco, mb::u32(o));
        t.stco = table(stco);
        REQUIRE(f.size() == end);
        t.stsc_entries = t.chunk_count = chunks;
        t.size_field_bits = 32;
        t.sample_count = sizes.size();
        t.usable = true;

        // what the samples are, from the model: up to the first one that runs past the file
        uint64_t count = 0, bytes = 0;
        bool past = false;
        for (uint32_t c = 0, i = 0; c < chunks && !past; ++c) {
            uint64_t at = offsets[c];
            for (uint32_t k = 0; k < counts[c]; ++k, ++i) {
                if (at + sizes[i] > end) { past = true; break; }
                at += sizes[i];
                bytes += sizes[i];
                ++count;
            }
        }
        bool differ = false;
        for (size_t i = 1; i < count; ++i) differ = differ || sizes[i] != sizes[0];

        const ag4::MemorySource src(f);
        ag4::Budget b(ag4::Limits::defaults());
        ag4::Mp4SampleCursor cursor(src, t, b);
        Mp4Sample s;
        uint64_t got_count = 0, got_bytes = 0;
        bool got_differ = false;
        while (cursor.next(s)) {
            uint64_t n = 0;
            got_differ = got_differ || s.size != sizes[0];
            got_bytes += s.size + cursor.rest_of_chunk(sizes[0], n, got_differ);
            got_count += 1 + n;
            stepped += static_cast<size_t>(n);
        }
        CHECK(got_count == count);
        CHECK(got_bytes == bytes);
        CHECK(got_differ == differ);
        CHECK(cursor.index() == count);
        CHECK(cursor.problem() == (past ? Mp4SampleProblem::PastFile : Mp4SampleProblem::None));
        CHECK(b.mp4_sample_ranges.used() == count + (past ? 1 : 0));   // every sample is charged once, the refused one too
        refused += past ? 1 : 0;
    }
    CHECK(stepped > 10000);   // the step is taken at all, and both ends are met
    CHECK(refused > 10);
}

TEST_CASE("sample table: locate_samples is bounded by max_samples", "[mp4]") {
    const Loaded L(table_file(good_tables()));
    ag4::Budget b(L.limits);
    const auto cut = ag4::locate_samples(L.src, L.track().table, b, 4);
    CHECK(cut.samples.size() == 4);
    CHECK_FALSE(cut.complete);
    CHECK(cut.problem == Mp4SampleProblem::None);
    check_samples(cut.samples, good_prefix(4));
    ag4::Budget b2(L.limits);
    const auto none = ag4::locate_samples(L.src, L.track().table, b2, 0);
    CHECK(none.samples.empty());
    CHECK_FALSE(none.complete);
}

TEST_CASE("sample table: a track whose table is unusable has no complete list", "[mp4]") {
    const Loaded L(table_file(with(kSttsAt, mb::stts({{9, 1}}))));
    const auto list = located(L);
    CHECK(list.problem == Mp4SampleProblem::TableUnusable);
    CHECK(list.samples.empty());
    CHECK_FALSE(list.complete);
    CHECK(std::string(ag4::mp4_sample_problem_text(list.problem)).find("inconsistent") != std::string::npos);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The builder's files: the located samples are the manifest's ranges
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("located samples equal the manifest ranges of the builder files", "[mp4]") {
    struct Variant {
        const char* name;
        std::function<void(mb::MovieSpec&)> change;
    };
    const Variant variants[] = {
        {"plain", [](mb::MovieSpec&) {}},
        {"mdat first", [](mb::MovieSpec& m) { m.mdat_first = true; }},
        {"three mdats with free", [](mb::MovieSpec& m) { m.mdat_count = 3; m.free_between = true; }},
        {"large mdat", [](mb::MovieSpec& m) { m.mdat_large = true; }},
        {"co64", [](mb::MovieSpec& m) { m.tracks[0].use_co64 = true; }},
        {"stz2 nibbles", [](mb::MovieSpec& m) { m.tracks[0].size_mode = mb::SizeMode::Stz2_4; }},
        {"two tracks interleaved", [](mb::MovieSpec& m) {
             m.interleave = true;
             mb::TrackSpec b = small_track(2, "soun");
             b.chunk_plan = {1};
             m.tracks.push_back(b);
         }},
        {"mdat size 0", [](mb::MovieSpec& m) { m.last_mdat_size0 = true; }},
    };
    for (const Variant& v : variants) {
        INFO(v.name);
        mb::TrackSpec t = small_track(1, "soun");
        t.chunk_plan = {3, 2};
        mb::MovieSpec spec = movie_of({t});
        v.change(spec);
        const mb::Built built = mb::file_of(spec);
        const Loaded L(built.bytes);
        REQUIRE(L.movie.tracks.size() == built.manifest.tracks.size());
        for (size_t i = 0; i < L.movie.tracks.size(); ++i) {
            const auto list = located(L, i);
            REQUIRE(list.complete);
            CHECK(list.samples.size() == built.manifest.tracks[i].sample_count);
            CHECK(joined(list.samples) == joined(built.manifest.tracks[i]));
            CHECK(L.track(i).table.duration == built.manifest.tracks[i].media_duration);
            CHECK(L.track(i).issues.empty());
        }
    }
}

TEST_CASE("located samples of the codec tracks of the builder: PCM, AAC, ALAC, FLAC, MP3", "[mp4]") {
    mb::tracks::Pcm pcm;
    pcm.frames = 300;
    pcm.chunk_frames = 100;
    mb::tracks::Aac aac;
    aac.frames = 30;
    mb::tracks::Alac alac;
    alac.frames_total = 8192 * 3;
    const mb::TrackSpec specs[] = {mb::tracks::pcm(pcm), mb::tracks::aac(aac), mb::tracks::alac(alac)};
    for (const mb::TrackSpec& t : specs) {
        const mb::Built built = mb::file_of(movie_of({t}, "isom", {"isom"}));
        const Loaded L(built.bytes);
        const auto list = located(L);
        REQUIRE(list.complete);
        CHECK(list.samples.size() == t.samples.size());
        CHECK(joined(list.samples) == joined(built.manifest.tracks[0]));
        for (size_t i = 0; i < t.samples.size(); ++i) {
            REQUIRE(list.samples[i].size == t.samples[i].data.size());
            REQUIRE(list.samples[i].duration == t.samples[i].duration);
        }
    }
}

TEST_CASE("mp4 movie: each track is charged to the memory budget, up to MaxMemoryPerHandle exactly", "[mp4]") {
    // three empty `trak` boxes in a moov without mvhd: per track an Mp4Track with two issues, and the issue of the movie
    const Bytes f = mb::cat({mb::ftyp("M4A ", 0, {"M4A "}), mb::box("moov", mb::cat({mb::box("trak"), mb::box("trak"), mb::box("trak")}))});
    const uint64_t walk = 5 * ag4::memory_bytes<Mp4Box>();
    const std::string trak_path = "moov/trak";
    const uint64_t issue = ag4::memory_bytes<ag4::Mp4Issue>();
    const uint64_t track = ag4::memory_bytes<Mp4Track>() + 2 * (issue + trak_path.size()) + std::string("'trak' has no 'tkhd'").size() +
                           std::string("'trak' has no 'mdia'").size();
    const uint64_t movie = issue + std::string("moov").size() + std::string("'moov' has no 'mvhd'").size();
    const uint64_t total = walk + movie + 3 * track;
    ag4::Limits lim;
    lim.max_memory_per_handle = total;
    const Loaded l(f, lim);
    REQUIRE(l.movie.tracks.size() == 3);
    CHECK(l.track(0).issues.size() == 2);
    CHECK(ag4::mp4_track_memory(l.track(0)) == track);
    CHECK(l.budget.memory.used() == total);
    lim.max_memory_per_handle = total - 1;
    CHECK(status_of([&] { const Loaded x(f, lim); }) == AG4_LIMIT_EXCEEDED);
}
