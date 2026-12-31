// SPDX-License-Identifier: LGPL-2.1-or-later
// The chapters of the MP4 family (docs/formats/mp4-sources.md section 7, plan M2.6c Decisions 9 and 13): Nero's chpl box and the QuickTime/3GPP
// chapter text track.  The boxes and samples come from the test builder (tests/support/mp4_builder.hpp, written from the digest and checked against
// ffprobe and mutagen); the expected starts and titles are the builder's chapter lists, never taken from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "support/mp4_builder.hpp"
#include "support/mp4_tree.hpp"
#include "tags/mp4_chapters.hpp"

#include <string>
#include <vector>

namespace mb = testsupport::mp4b;
namespace mt = testsupport::mp4t;
using ag4::Diagnostics;
using ag4::Item;
using ag4::ItemKind;
using ag4::Severity;
using ag4::TagInstance;
using mb::Bytes;
using mt::Tree;

namespace {

struct ChplFile {
    Tree tree;
    Diagnostics diag;
    ag4::Budget budget;
    TagInstance tag;
    ChplFile(const Bytes& chpl_box, uint64_t movie_ms, const ag4::Limits& limits = {})
        : tree(mb::box("moov", mb::box("udta", chpl_box)), limits),
          budget(limits),
          tag(ag4::read_chpl(tree.src, tree.need({"moov", "udta", "chpl"}), movie_ms, limits, budget, diag)) {}
};

const std::vector<mb::Chap> kChapters = {{0, "Intro"}, {61000, "Second"}, {125500, "Gr" "\xC3\xBC" "\xC3\x9F" "e"}};

void check_chapters(const TagInstance& tag, const std::vector<mb::Chap>& chapters, uint64_t last_end, const char* key) {
    REQUIRE(tag.items.size() == chapters.size());
    for (size_t k = 0; k < chapters.size(); ++k) {
        CAPTURE(k);
        const Item& i = tag.items[k];
        CHECK(i.kind == ItemKind::Chapter);
        CHECK(i.key == key);
        CHECK(i.texts == std::vector<std::string>{chapters[k].title});
        REQUIRE(i.numbers.size() == 2);
        CHECK(i.numbers[0] == chapters[k].start_ms);
        CHECK(i.numbers[1] == (k + 1 < chapters.size() ? chapters[k + 1].start_ms : last_end));
    }
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// chpl
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("chpl: version 1 has four reserved bytes; the end of a chapter is the next start, the last the movie duration", "[mp4]") {
    const mb::Part box = mb::chpl(1, kChapters);
    ChplFile f(box.bytes, 200000);
    CHECK(f.tag.type == ag4::TagType::Mp4Chapters);
    CHECK(f.tag.position == ag4::TagPosition::Inside);
    CHECK_FALSE(f.tag.damaged);
    CHECK(f.tag.range.offset == f.tree.need({"moov", "udta", "chpl"}).range.offset);
    CHECK(f.tag.range.length == box.bytes.size());
    check_chapters(f.tag, kChapters, 200000, "chpl");
    CHECK(f.diag.entries().empty());
    // each chapter's raw is its entry: start (8), length (1), title; the first one follows version, flags, reserved bytes and count
    const uint64_t payload = f.tree.need({"moov", "udta", "chpl"}).payload.offset;
    CHECK(f.tag.items[0].raw.offset == payload + 4 + 4 + 1);
    CHECK(f.tag.items[0].raw.length == 9 + 5);
    CHECK(f.tag.items[1].raw.offset == f.tag.items[0].raw.end());
    CHECK(f.tag.items[2].raw.length == 9 + 7);
    REQUIRE(f.tag.items[0].raw.end() <= f.tag.range.end());
    CHECK(f.tag.items[2].raw.end() == f.tag.range.end());
    CHECK(f.tag.items[0].encoding == ag4::Encoding::Utf8);
}

TEST_CASE("chpl: version 0 has no reserved bytes (Decision 13)", "[mp4]") {
    const mb::Part box = mb::chpl(0, kChapters);
    ChplFile f(box.bytes, 130000);
    check_chapters(f.tag, kChapters, 130000, "chpl");
    CHECK(f.diag.entries().empty());
    CHECK(f.tag.items[0].raw.offset == f.tree.need({"moov", "udta", "chpl"}).payload.offset + 4 + 1);
}

// Decision 9 (owner, 2026-10-15): corpus bytewise_chpl_v0_with_reserved and _v1_without_reserved read 0 chapters before (the version's layout only).
TEST_CASE("chpl: when the chapters fill the box only in the other layout, that layout is read (Info)", "[mp4]") {
    SECTION("version 0 with the reserved bytes (mutagen's reader)") {
        const mb::Part box = mb::chpl(0, kChapters, true);
        ChplFile f(box.bytes, 130000);
        check_chapters(f.tag, kChapters, 130000, "chpl");
        CHECK_FALSE(f.tag.damaged);
        CHECK(f.tag.items[0].raw.offset == f.tree.need({"moov", "udta", "chpl"}).payload.offset + 4 + 4 + 1);
        CHECK(mt::diag_has(f.diag, Severity::Info, "only with the four reserved bytes"));
        CHECK(mt::diag_count(f.diag, Severity::Warning) == 0);
    }
    SECTION("version 1 without the reserved bytes") {
        Bytes body = mb::u8(kChapters.size());
        for (const mb::Chap& c : kChapters) {
            mb::append(body, mb::u64(c.start_ms * 10000));
            mb::append(body, mb::u8(c.title.size()));
            mb::append(body, mb::text(c.title));
        }
        ChplFile f(mb::full_box("chpl", 1, 0, body), 130000);
        check_chapters(f.tag, kChapters, 130000, "chpl");
        CHECK(mt::diag_has(f.diag, Severity::Info, "only without the four reserved bytes"));
    }
    SECTION("neither layout fills the box: the layout of the version, as before") {
        const Bytes entry = mb::cat({mb::u64(10000), mb::u8(3), mb::text("abc")});
        ChplFile f(mb::full_box("chpl", 0, 0, mb::cat({mb::u8(1), entry, mb::bytes_of({9, 9})})), 9);
        REQUIRE(f.tag.items.size() == 1);
        CHECK(mt::diag_has(f.diag, Severity::Info, "2 bytes behind the last chapter"));
        CHECK_FALSE(mt::diag_has(f.diag, Severity::Info, "reserved bytes"));
    }
}

TEST_CASE("chpl: the start is in 100 ns units, rounded down to ms", "[mp4]") {
    Bytes body = mb::cat({mb::u32(0), mb::u8(3)});
    for (uint64_t units : {uint64_t{9999}, uint64_t{10000}, uint64_t{36000000000ull}}) {   // 0.9999 ms, 1 ms, 1 hour
        mb::append(body, mb::u64(units));
        mb::append(body, mb::u8(1));
        mb::append(body, mb::text("x"));
    }
    ChplFile f(mb::full_box("chpl", 1, 0, body), 5000000);
    REQUIRE(f.tag.items.size() == 3);
    CHECK(f.tag.items[0].numbers[0] == 0);
    CHECK(f.tag.items[1].numbers[0] == 1);
    CHECK(f.tag.items[2].numbers[0] == 3600000);
}

TEST_CASE("chpl: flags are ignored, a count of 0 and empty titles are fine", "[mp4]") {
    SECTION("flags") {
        ChplFile f(mb::full_box("chpl", 1, 0x123456, mb::cat({mb::u32(0), mb::u8(1), mb::u64(10000), mb::u8(1), mb::text("a")})), 9);
        REQUIRE(f.tag.items.size() == 1);
        CHECK(f.tag.items[0].numbers == std::vector<uint64_t>{1, 9});
    }
    SECTION("count 0") {
        ChplFile f(mb::full_box("chpl", 1, 0, mb::cat({mb::u32(0), mb::u8(0)})), 9);
        CHECK(f.tag.items.empty());
        CHECK_FALSE(f.tag.damaged);
        CHECK(f.diag.entries().empty());
    }
    SECTION("an empty title and the longest title") {
        const std::string longest(255, 'x');
        ChplFile f(mb::full_box("chpl", 1, 0,
                                mb::cat({mb::u32(0), mb::u8(2), mb::u64(0), mb::u8(0), mb::u64(20000), mb::u8(255), mb::text(longest)})), 9);
        REQUIRE(f.tag.items.size() == 2);
        CHECK(f.tag.items[0].texts == std::vector<std::string>{""});
        CHECK(f.tag.items[1].texts == std::vector<std::string>{longest});
        CHECK_FALSE(f.tag.damaged);
    }
}

TEST_CASE("chpl: a box or entry that does not fit ends the list", "[mp4]") {
    const Bytes entry = mb::cat({mb::u64(10000), mb::u8(3), mb::text("abc")});
    SECTION("no room for the count") {
        ChplFile f(mb::full_box("chpl", 0, 0, Bytes{}), 1);
        CHECK(f.tag.items.empty());
        CHECK(f.tag.damaged);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "shorter than its version, flags and count"));
    }
    SECTION("version 1 without room for the reserved bytes and the count") {
        ChplFile f(mb::full_box("chpl", 1, 0, mb::bytes_of({0, 0, 0})), 1);
        CHECK(f.tag.items.empty());
        CHECK(f.tag.damaged);
    }
    SECTION("the count says more than the box holds") {
        ChplFile f(mb::full_box("chpl", 1, 0, mb::cat({mb::u32(0), mb::u8(5), entry, entry})), 9);
        CHECK(f.tag.damaged);
        REQUIRE(f.tag.items.size() == 2);
        CHECK(mt::diag_has(f.diag, Severity::Warning, "holds 2 of the 5 chapters"));
    }
    SECTION("an entry cut off before its title length") {
        ChplFile f(mb::full_box("chpl", 1, 0, mb::cat({mb::u32(0), mb::u8(2), entry, mb::zeros(8)})), 9);
        CHECK(f.tag.damaged);
        REQUIRE(f.tag.items.size() == 1);
    }
    SECTION("a title that runs past the box") {
        ChplFile f(mb::full_box("chpl", 1, 0, mb::cat({mb::u32(0), mb::u8(2), entry, mb::u64(20000), mb::u8(50), mb::text("zz")})), 9);
        CHECK(f.tag.damaged);
        REQUIRE(f.tag.items.size() == 1);
        CHECK(f.tag.items[0].texts == std::vector<std::string>{"abc"});
        CHECK(f.tag.items[0].numbers == std::vector<uint64_t>{1, 9});
        CHECK(mt::diag_has(f.diag, Severity::Warning, "runs past the end of the chpl box"));
    }
    SECTION("bytes behind the last chapter are information") {
        ChplFile f(mb::full_box("chpl", 1, 0, mb::cat({mb::u32(0), mb::u8(1), entry, mb::bytes_of({1, 2, 3})})), 9);
        CHECK_FALSE(f.tag.damaged);
        REQUIRE(f.tag.items.size() == 1);
        CHECK(mt::diag_has(f.diag, Severity::Info, "3 bytes behind"));
    }
}

TEST_CASE("chpl: a title that is not valid UTF-8 has U+FFFD for the invalid bytes", "[mp4]") {
    ChplFile f(mb::full_box("chpl", 1, 0, mb::cat({mb::u32(0), mb::u8(1), mb::u64(0), mb::u8(3), mb::bytes_of({'a', 0xFF, 'b'})})), 9);
    REQUIRE(f.tag.items.size() == 1);
    CHECK(f.tag.items[0].texts == std::vector<std::string>{"a\xEF\xBF\xBD" "b"});
    CHECK(mt::diag_has(f.diag, Severity::Warning, "not valid UTF-8"));
}

TEST_CASE("chpl: starts that are not ascending end a chapter where it starts", "[mp4]") {
    const std::vector<mb::Chap> chapters = {{5000, "late"}, {1000, "early"}, {3000, "mid"}};
    ChplFile f(mb::chpl(1, chapters).bytes, 10000);
    REQUIRE(f.tag.items.size() == 3);
    CHECK(f.tag.items[0].numbers == std::vector<uint64_t>{5000, 5000});   // the next start (1000) is before it
    CHECK(f.tag.items[1].numbers == std::vector<uint64_t>{1000, 3000});
    CHECK(f.tag.items[2].numbers == std::vector<uint64_t>{3000, 10000});
    CHECK(mt::diag_has(f.diag, Severity::Warning, "not ascending"));
}

TEST_CASE("chpl: the last chapter ends at the movie duration, or where it starts without one", "[mp4]") {
    ChplFile f(mb::chpl(1, kChapters).bytes, 0);
    REQUIRE(f.tag.items.size() == 3);
    CHECK(f.tag.items[2].numbers == std::vector<uint64_t>{125500, 125500});
    ChplFile g(mb::chpl(1, kChapters).bytes, 100000);   // a movie shorter than the last start
    CHECK(g.tag.items[2].numbers == std::vector<uint64_t>{125500, 125500});
}

TEST_CASE("chpl: chapters are charged to MaxChapterNodes and MaxItemsPerTag", "[mp4]") {
    const Bytes box = mb::chpl(1, kChapters).bytes;
    ag4::Limits limits;
    limits.max_chapter_nodes = 3;
    CHECK(mt::status_of([&] { ChplFile f(box, 9, limits); }) == AG4_OK);
    limits.max_chapter_nodes = 2;
    CHECK(mt::status_of([&] { ChplFile f(box, 9, limits); }) == AG4_LIMIT_EXCEEDED);
    limits = ag4::Limits{};
    limits.max_items_per_tag = 3;
    CHECK(mt::status_of([&] { ChplFile f(box, 9, limits); }) == AG4_OK);
    limits.max_items_per_tag = 2;
    CHECK(mt::status_of([&] { ChplFile f(box, 9, limits); }) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("chpl: 255 chapters fit", "[mp4]") {
    std::vector<mb::Chap> many;
    for (unsigned k = 0; k < 255; ++k) many.push_back({k * 1000ull, "c" + std::to_string(k)});
    ChplFile f(mb::chpl(1, many).bytes, 300000);
    check_chapters(f.tag, many, 300000, "chpl");
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The chapter track
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// The text samples laid out behind 100 bytes of other data; the Mp4Sample list in sample order.
struct TrackSamples {
    Bytes file = mb::zeros(100);
    std::vector<ag4::Mp4Sample> samples;
    void add(const Bytes& sample, uint32_t duration) {
        ag4::Mp4Sample s;
        s.offset = file.size();
        s.size = static_cast<uint32_t>(sample.size());
        s.duration = duration;
        samples.push_back(s);
        mb::append(file, sample);
        mb::append(file, mb::zeros(3));   // other data between the samples
    }
};

struct TrackFile {
    ag4::MemorySource src;
    Diagnostics diag;
    ag4::Budget budget;
    TagInstance tag;
    TrackFile(const TrackSamples& t, uint32_t timescale, uint64_t media_duration, const ag4::Limits& limits = {})
        : src(t.file), budget(limits), tag(ag4::read_chapter_track(src, t.samples, timescale, media_duration, limits, budget, diag)) {}
};

}  // namespace

TEST_CASE("chapter track: the start of a chapter is the time of its sample, the end the next start", "[mp4]") {
    TrackSamples t;
    t.add(mb::text_sample(kChapters[0].title), 61000);
    t.add(mb::text_sample(kChapters[1].title), 64500);
    t.add(mb::text_sample(kChapters[2].title), 74500);
    TrackFile f(t, 1000, 200000);
    CHECK(f.tag.type == ag4::TagType::Mp4Chapters);
    CHECK(f.tag.position == ag4::TagPosition::Inside);
    CHECK_FALSE(f.tag.damaged);
    check_chapters(f.tag, kChapters, 200000, "chap");
    CHECK(f.diag.entries().empty());
    // raw = the sample; the tag spans the samples
    for (size_t k = 0; k < 3; ++k) {
        CHECK(f.tag.items[k].raw.offset == t.samples[k].offset);
        CHECK(f.tag.items[k].raw.length == t.samples[k].size);
    }
    CHECK(f.tag.range.offset == t.samples[0].offset);
    CHECK(f.tag.range.end() == t.samples[2].offset + t.samples[2].size);
    CHECK(f.tag.items[0].encoding == ag4::Encoding::Utf8);
}

TEST_CASE("chapter track: the end of the last chapter", "[mp4]") {
    TrackSamples t;
    t.add(mb::text_sample("a"), 60000);
    t.add(mb::text_sample("b"), 65000);
    t.add(mb::text_sample("c"), 75000);   // the samples add up to 200000 ticks; the last chapter starts at 125000
    SECTION("the duration of the track") {
        TrackFile f(t, 1000, 250000);
        CHECK(f.tag.items[2].numbers == std::vector<uint64_t>{125000, 250000});
    }
    SECTION("no duration: the end of the last sample") {
        TrackFile f(t, 1000, 0);
        CHECK(f.tag.items[2].numbers == std::vector<uint64_t>{125000, 200000});
    }
    SECTION("a duration before the last start: the end of the last sample") {
        TrackFile f(t, 1000, 100000);
        CHECK(f.tag.items[2].numbers == std::vector<uint64_t>{125000, 200000});
    }
    SECTION("a duration that does not fit in ms: the end of the last sample") {
        TrackFile f(t, 1, UINT64_MAX);
        REQUIRE(f.tag.items.size() == 3);
        CHECK(f.tag.items[2].numbers[1] >= f.tag.items[2].numbers[0]);
    }
}

TEST_CASE("chapter track: times in another timescale are rounded down to ms", "[mp4]") {
    TrackSamples t;
    t.add(mb::text_sample("a"), 1);   // 1 tick of 600 per second
    t.add(mb::text_sample("b"), 6);
    t.add(mb::text_sample("c"), 593);
    TrackFile f(t, 600, 0);
    REQUIRE(f.tag.items.size() == 3);
    CHECK(f.tag.items[0].numbers == std::vector<uint64_t>{0, 1});        // 1 tick = 1.67 ms
    CHECK(f.tag.items[1].numbers == std::vector<uint64_t>{1, 11});       // 7 ticks = 11.67 ms
    CHECK(f.tag.items[2].numbers == std::vector<uint64_t>{11, 1000});    // 600 ticks = 1000 ms
}

TEST_CASE("chapter track: UTF-16 text with a byte order mark, modifier boxes behind the text, empty text", "[mp4]") {
    TrackSamples t;
    t.add(mb::text_sample_utf16(u"Caf\u00e9 \u2603"), 1000);
    Bytes with_styl = mb::text_sample("Styled");
    mb::append(with_styl, mb::box("styl", mb::cat({mb::u16(1), mb::zeros(12)})));
    t.add(with_styl, 1000);
    t.add(mb::text_sample(""), 1000);
    // a little-endian mark
    Bytes le = mb::bytes_of({0, 6, 0xFF, 0xFE, 'x', 0, 'y', 0});
    t.add(le, 1000);
    TrackFile f(t, 1000, 4000);
    REQUIRE(f.tag.items.size() == 4);
    CHECK(f.tag.items[0].texts == std::vector<std::string>{"Caf\xC3\xA9 \xE2\x98\x83"});
    CHECK(f.tag.items[0].encoding == ag4::Encoding::Utf16Bom);
    CHECK(f.tag.items[1].texts == std::vector<std::string>{"Styled"});
    CHECK(f.tag.items[2].texts == std::vector<std::string>{""});
    CHECK(f.tag.items[3].texts == std::vector<std::string>{"xy"});
    CHECK_FALSE(f.tag.damaged);
    CHECK(f.diag.entries().empty());
}

TEST_CASE("chapter track: a text that is not valid UTF-8 has U+FFFD for the invalid bytes", "[mp4]") {
    TrackSamples t;
    t.add(mb::cat({mb::u16(3), mb::bytes_of({'a', 0xFF, 'b'})}), 1000);
    TrackFile f(t, 1000, 0);
    REQUIRE(f.tag.items.size() == 1);
    CHECK(f.tag.items[0].texts == std::vector<std::string>{"a\xEF\xBF\xBD" "b"});
    CHECK(mt::diag_has(f.diag, Severity::Warning, "not valid"));
}

TEST_CASE("chapter track: samples that do not fit keep their chapter without a title", "[mp4]") {
    TrackSamples t;
    t.add(mb::text_sample("ok"), 1000);
    t.add(mb::bytes_of({7}), 1000);                                // shorter than the length field
    t.add(mb::cat({mb::u16(50), mb::text("short")}), 1000);       // the length runs past the sample
    t.add(mb::text_sample("after"), 1000);
    TrackFile f(t, 1000, 4000);
    CHECK(f.tag.damaged);
    REQUIRE(f.tag.items.size() == 4);
    CHECK(f.tag.items[0].texts == std::vector<std::string>{"ok"});
    CHECK(f.tag.items[1].texts.empty());
    CHECK(f.tag.items[2].texts.empty());
    CHECK(f.tag.items[3].texts == std::vector<std::string>{"after"});
    CHECK(f.tag.items[1].numbers == std::vector<uint64_t>{1000, 2000});
    CHECK(f.tag.items[3].numbers == std::vector<uint64_t>{3000, 4000});
    CHECK(mt::diag_count(f.diag, Severity::Warning) == 2);
    CHECK(mt::diag_has(f.diag, Severity::Warning, "shorter than its length field"));
    CHECK(mt::diag_has(f.diag, Severity::Warning, "longer than the sample"));
}

TEST_CASE("chapter track: a sample outside the file keeps its chapter without a title and is not part of the range", "[mp4]") {
    TrackSamples t;
    t.add(mb::text_sample("ok"), 1000);
    ag4::Mp4Sample out;
    out.offset = t.file.size() - 2;   // 2 bytes inside the file, the sample is 10
    out.size = 10;
    out.duration = 1000;
    t.samples.push_back(out);
    ag4::Mp4Sample distant;
    distant.offset = UINT64_MAX - 3;      // offset + size overflows
    distant.size = 10;
    distant.duration = 1000;
    t.samples.push_back(distant);
    TrackFile f(t, 1000, 0);
    CHECK(f.tag.damaged);
    REQUIRE(f.tag.items.size() == 3);
    CHECK(f.tag.items[0].texts == std::vector<std::string>{"ok"});
    CHECK(f.tag.items[1].texts.empty());
    CHECK(f.tag.items[2].texts.empty());
    CHECK(f.tag.range.offset == t.samples[0].offset);
    CHECK(f.tag.range.length == t.samples[0].size);
    for (const Item& i : f.tag.items) {
        CHECK(i.raw.offset >= f.tag.range.offset);
        CHECK(i.raw.end() <= f.tag.range.end());
    }
    CHECK(mt::diag_count(f.diag, Severity::Warning) == 2);
}

TEST_CASE("chapter track: no samples, no timescale", "[mp4]") {
    TrackSamples none;
    TrackFile a(none, 1000, 5000);
    CHECK(a.tag.items.empty());
    CHECK_FALSE(a.tag.damaged);
    CHECK(a.tag.range.length == 0);

    TrackSamples one;
    one.add(mb::text_sample("x"), 1000);
    TrackFile b(one, 0, 5000);
    CHECK(b.tag.items.empty());
    CHECK(b.tag.damaged);
    CHECK(mt::diag_has(b.diag, Severity::Warning, "timescale"));
}

TEST_CASE("chapter track: chapters are charged to MaxChapterNodes and MaxItemsPerTag", "[mp4]") {
    TrackSamples t;
    for (int k = 0; k < 3; ++k) t.add(mb::text_sample("c"), 1000);
    ag4::Limits limits;
    limits.max_chapter_nodes = 3;
    CHECK(mt::status_of([&] { TrackFile f(t, 1000, 0, limits); }) == AG4_OK);
    limits.max_chapter_nodes = 2;
    CHECK(mt::status_of([&] { TrackFile f(t, 1000, 0, limits); }) == AG4_LIMIT_EXCEEDED);
    limits = ag4::Limits{};
    limits.max_items_per_tag = 2;
    CHECK(mt::status_of([&] { TrackFile f(t, 1000, 0, limits); }) == AG4_LIMIT_EXCEEDED);
}
