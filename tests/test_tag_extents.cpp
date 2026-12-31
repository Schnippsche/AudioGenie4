// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/tag_extents.hpp"
#include "io/source.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

Bytes text(std::string_view s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}

Bytes filler(size_t n, unsigned char v = 0) { return Bytes(n, static_cast<std::byte>(v)); }

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes all;
    for (const Bytes& p : parts) all.insert(all.end(), p.begin(), p.end());
    return all;
}

// ID3v2 header with a synchsafe size, followed by `size` bytes (a footer, if the flag is set, comes on top of the size).
Bytes id3v2(uint8_t major, uint8_t flags, uint32_t size, bool bad_size_byte = false) {
    Bytes b = text("ID3");
    b.push_back(static_cast<std::byte>(major));
    b.push_back(std::byte{0});
    b.push_back(static_cast<std::byte>(flags));
    b.push_back(static_cast<std::byte>(bad_size_byte ? 0x80 : (size >> 21) & 0x7F));
    b.push_back(static_cast<std::byte>((size >> 14) & 0x7F));
    b.push_back(static_cast<std::byte>((size >> 7) & 0x7F));
    b.push_back(static_cast<std::byte>(size & 0x7F));
    b = cat({b, filler(size)});
    if (major == 4 && (flags & 0x10)) b = cat({b, text("3DI"), filler(7)});   // the footer exists in version 2.4 only
    return b;
}

void put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

// An APE tag: `payload` bytes of items, a footer, and a header when `with_header` (the size field counts the items and the footer).
Bytes ape(uint32_t payload, bool with_header, uint32_t version = 2000) {
    auto block = [&](bool is_header) {
        Bytes b = text("APETAGEX");
        put32(b, version);
        put32(b, payload + 32);
        put32(b, 1);
        put32(b, (with_header ? 0x80000000u : 0u) | (is_header ? 0x20000000u : 0u));
        b = cat({b, filler(8)});
        return b;
    };
    return with_header ? cat({block(true), filler(payload), block(false)}) : cat({filler(payload), block(false)});
}

Bytes id3v1() { return cat({text("TAG"), filler(125)}); }

// The size digits count "LYRICSBEGIN" and the `n` bytes of fields (the specification).
Bytes lyrics3v2(uint32_t n, std::string_view digits = {}) {
    const std::string size = std::to_string(11 + n);
    std::string d = digits.empty() ? std::string(6 - size.size(), '0') + size : std::string(digits);
    return cat({text("LYRICSBEGIN"), filler(n, 'x'), text(d), text("LYRICS200")});
}

Bytes lyrics3v1(uint32_t n) { return cat({text("LYRICSBEGIN"), filler(n, 'x'), text("LYRICSEND")}); }

TagExtents extents_of(const Bytes& data, const Limits& limits = Limits::defaults(), Diagnostics* diag = nullptr) {
    MemorySource src(data);
    Diagnostics local;
    return find_tag_extents(src, limits, diag ? *diag : local);
}

}  // namespace

TEST_CASE("tag extents: a file without tags") {
    const TagExtents e = extents_of(filler(1000));
    CHECK(e.leading.empty());
    CHECK(e.trailing.empty());
    CHECK(e.audio_start == 0);
    CHECK(e.audio_end == 1000);
}

TEST_CASE("tag extents: ID3v2 at the start (versions 2.2, 2.3, 2.4, with and without a footer)") {
    CHECK(extents_of(cat({id3v2(3, 0, 1000), filler(500)})).audio_start == 1010);
    CHECK(extents_of(cat({id3v2(2, 0, 100), filler(500)})).audio_start == 110);
    CHECK(extents_of(cat({id3v2(4, 0, 1000), filler(500)})).audio_start == 1010);
    // version 2.4 with the footer flag: 10 bytes more
    const TagExtents f = extents_of(cat({id3v2(4, 0x10, 1000), filler(500)}));
    CHECK(f.audio_start == 1020);
    REQUIRE(f.leading.size() == 1);
    CHECK(f.leading[0].kind == TagKind::Id3v2);
    CHECK(f.leading[0].range.offset == 0);
    CHECK(f.leading[0].range.length == 1020);
    // the footer flag has no meaning in version 2.3
    CHECK(extents_of(cat({id3v2(3, 0x10, 1000), filler(500)})).audio_start == 1010);
}

TEST_CASE("tag extents: several ID3v2 tags one behind the other are all skipped") {
    const TagExtents e = extents_of(cat({id3v2(3, 0, 100), id3v2(4, 0, 200), filler(500)}));
    REQUIRE(e.leading.size() == 2);
    CHECK(e.leading[1].range.offset == 110);
    CHECK(e.audio_start == 110 + 210);
}

TEST_CASE("tag extents: an ID3v2 look-alike is audio data, not a tag") {
    Diagnostics diag;
    const TagExtents e = extents_of(cat({id3v2(3, 0, 100, /*bad_size_byte=*/true), filler(500)}), Limits::defaults(), &diag);
    CHECK(e.leading.empty());
    CHECK(e.audio_start == 0);
    CHECK(diag.entries().empty());  // it is just data: no message
    // an unknown major version and revision 0xFF are no tags either
    Bytes b = id3v2(5, 0, 100);
    CHECK(extents_of(cat({b, filler(10)})).audio_start == 0);
    b = id3v2(3, 0, 100);
    b[4] = std::byte{0xFF};
    CHECK(extents_of(cat({b, filler(10)})).audio_start == 0);
}

TEST_CASE("tag extents: an ID3v2 size larger than the file is not skipped and is reported") {
    Diagnostics diag;
    Bytes b = id3v2(3, 0, 5000);
    b.resize(300);  // cut: the tag claims 5000 bytes, the file has 300
    const TagExtents e = extents_of(b, Limits::defaults(), &diag);
    CHECK(e.audio_start == 0);
    REQUIRE(diag.entries().size() == 1);
    CHECK(diag.entries()[0].severity == Severity::Warning);
    CHECK(diag.entries()[0].text.find("larger than the file") != std::string::npos);
}

TEST_CASE("tag extents: ID3v1 at the end") {
    const TagExtents e = extents_of(cat({filler(1000), id3v1()}));
    CHECK(e.audio_end == 1000);
    REQUIRE(e.trailing.size() == 1);
    CHECK(e.trailing[0].kind == TagKind::Id3v1);
    CHECK(e.trailing[0].range.offset == 1000);
    CHECK(e.trailing[0].range.length == 128);
    // the extended tag in front of it belongs to it
    const TagExtents x = extents_of(cat({filler(1000), text("TAG+"), filler(223), id3v1()}));
    CHECK(x.audio_end == 1000);
    CHECK(x.trailing[0].range.length == 355);
}

TEST_CASE("tag extents: an APE tag, with an ID3v1 tag behind it") {
    const TagExtents a = extents_of(cat({filler(1000), ape(300, true)}));
    CHECK(a.audio_end == 1000);
    REQUIRE(a.trailing.size() == 1);
    CHECK(a.trailing[0].kind == TagKind::Ape);
    CHECK(a.trailing[0].range.length == 32 + 300 + 32);

    const TagExtents b = extents_of(cat({filler(1000), ape(300, true), id3v1()}));
    CHECK(b.audio_end == 1000);
    REQUIRE(b.trailing.size() == 2);
    CHECK(b.trailing[0].kind == TagKind::Ape);
    CHECK(b.trailing[1].kind == TagKind::Id3v1);

    // an APE tag without a header (APEv1 style) is found from its footer
    const TagExtents c = extents_of(cat({filler(1000), ape(300, false, 1000)}));
    CHECK(c.audio_end == 1000);
    CHECK(c.trailing[0].range.length == 300 + 32);
}

TEST_CASE("tag extents: an ID3v1 look-alike that is not the last thing in the file is not an ID3v1 tag") {
    // ID3v1 is always the last 128 bytes; a block that starts with "TAG" in front of an APE tag is audio data
    const TagExtents e = extents_of(cat({filler(1000), id3v1(), ape(300, true)}));
    CHECK(e.audio_end == 1000 + 128);
    REQUIRE(e.trailing.size() == 1);
    CHECK(e.trailing[0].kind == TagKind::Ape);
}

namespace {

// Whether the bytes 128 in front of the end of `data` are "TAG": the layouts of the next test must hold one there.
bool tag_at_eof_128(const Bytes& data) { return data.size() >= 128 && data[data.size() - 128] == std::byte{'T'} && data[data.size() - 127] == std::byte{'A'} && data[data.size() - 126] == std::byte{'G'}; }

// The kinds of the trailing tags, in file order.
std::vector<TagKind> trailing_kinds(const Bytes& data) {
    std::vector<TagKind> kinds;
    for (const TagExtent& t : extents_of(data).trailing) kinds.push_back(t.kind);
    return kinds;
}

}  // namespace

TEST_CASE("tag extents: a TAG at EOF-128 inside an APE tag is no ID3v1 tag (the owner's decision of 2026-11-06)") {
    using K = TagKind;
    // Part 1, the APE order: a valid APE footer that ends the file means no ID3v1 tag behind it.
    // [audio][APE with a header, 131 bytes]: the header's "APETAGEX" at EOF-131 (a new tag, or an ID3v1 tag behind it removed)
    const Bytes one = cat({filler(1000), ape(67, true)});
    REQUIRE(tag_at_eof_128(one));
    CHECK(trailing_kinds(one) == std::vector<K>{K::Ape});
    CHECK(extents_of(one).audio_end == 1000);
    // [audio][APE without a header] whose items hold "TAG" at EOF-128
    Bytes two = cat({filler(1000), ape(100, false)});
    std::memcpy(two.data() + two.size() - 128, "TAG", 3);
    CHECK(trailing_kinds(two) == std::vector<K>{K::Ape});
    CHECK(extents_of(two).trailing[0].range.length == 132);

    // Part 2, mutagen's rule: the "TAG" of an "APETAGEX" at EOF-131 that is a valid APE header or footer.
    // [audio][APE with a header, 92 bytes][Lyrics3 v2, 39 bytes]
    const Bytes three = cat({filler(1000), ape(28, true), lyrics3v2(13)});
    REQUIRE(tag_at_eof_128(three));
    CHECK(trailing_kinds(three) == std::vector<K>{K::Ape, K::Lyrics3v2});
    CHECK(extents_of(three).audio_end == 1000);
    // [audio][APE with a header, 100 bytes][Lyrics3 v1, 31 bytes]
    const Bytes four = cat({filler(1000), ape(36, true), lyrics3v1(11)});
    REQUIRE(tag_at_eof_128(four));
    CHECK(trailing_kinds(four) == std::vector<K>{K::Ape, K::Lyrics3v1});
    // [audio][APE without a header][Lyrics3 v2, 99 bytes]: the footer's "APETAGEX" at EOF-131
    const Bytes five = cat({filler(1000), ape(100, false), lyrics3v2(73)});
    REQUIRE(tag_at_eof_128(five));
    CHECK(trailing_kinds(five) == std::vector<K>{K::Ape, K::Lyrics3v2});

    // An "APETAGEX" at EOF-131 that is no valid header or footer leaves the ID3v1 tag: a version that is neither 1000 nor 2000, a count the size
    // cannot hold, a header whose footer is missing, a footer whose tag would start in front of the file.
    Bytes bad_version = cat({filler(1000), ape(28, true, 3000), lyrics3v2(13)});
    REQUIRE(tag_at_eof_128(bad_version));
    CHECK(trailing_kinds(bad_version) == std::vector<K>{K::Id3v1});
    Bytes bad_count = cat({filler(1000), ape(28, true), lyrics3v2(13)});
    bad_count[1000 + 16] = std::byte{9};   // 9 items in 28 bytes
    CHECK(trailing_kinds(bad_count) == std::vector<K>{K::Id3v1});
    Bytes no_footer = cat({filler(1000), ape(28, true), lyrics3v2(13)});
    std::memcpy(no_footer.data() + 1000 + 32 + 28, "XXXXXXXX", 8);
    CHECK(trailing_kinds(no_footer) == std::vector<K>{K::Id3v1});
    Bytes big_footer = cat({filler(20), ape(100, false), lyrics3v2(73)});
    big_footer[20 + 100 + 12] = std::byte{0xFF};   // the size reaches in front of the file
    big_footer[20 + 100 + 13] = std::byte{0x0F};
    CHECK(trailing_kinds(big_footer) == std::vector<K>{K::Id3v1});

    // A "TAG" at EOF-128 without an APE tag stays an ID3v1 tag, and so does an ID3v1 tag behind an APE tag.
    CHECK(trailing_kinds(cat({filler(1000), filler(3, 'x'), id3v1()})) == std::vector<K>{K::Id3v1});
    CHECK(trailing_kinds(cat({filler(1000), ape(67, true), id3v1()})) == std::vector<K>{K::Ape, K::Id3v1});
    CHECK(trailing_kinds(cat({filler(1000), ape(28, true), lyrics3v2(13), id3v1()})) == std::vector<K>{K::Ape, K::Lyrics3v2, K::Id3v1});
}

TEST_CASE("tag extents: the footer of an ID3v2.4 tag is part of the tag, and a tag without the flag has none") {
    const Bytes with_footer = cat({id3v2(4, 0x10, 100), id3v2(3, 0, 50), filler(200)});
    const TagExtents e = extents_of(with_footer);
    REQUIRE(e.leading.size() == 2);
    CHECK(e.leading[0].range.length == 120);  // 10 + 100 + 10
    CHECK(e.leading[1].range.offset == 120);  // the second tag starts right behind the footer
    CHECK(e.audio_start == 120 + 60);
}

TEST_CASE("tag extents: an APE tag at the start") {
    const TagExtents e = extents_of(cat({ape(300, true), filler(500)}));
    REQUIRE(e.leading.size() == 1);
    CHECK(e.leading[0].kind == TagKind::Ape);
    CHECK(e.audio_start == 32 + 300 + 32);
}

TEST_CASE("tag extents: Lyrics3v2 in front of an ID3v1 tag") {
    const TagExtents e = extents_of(cat({filler(1000), lyrics3v2(200), id3v1()}));
    CHECK(e.audio_end == 1000);
    REQUIRE(e.trailing.size() == 2);
    CHECK(e.trailing[0].kind == TagKind::Lyrics3v2);
    CHECK(e.trailing[0].range.length == 11 + 200 + 15);
    // a size field that is not six digits is not a Lyrics3v2 tag
    const TagExtents bad = extents_of(cat({filler(1000), lyrics3v2(200, "00021x"), id3v1()}));
    CHECK(bad.audio_end == 1000 + 11 + 200 + 15);
    // a size that does not lead to "LYRICSBEGIN" is not a tag either
    const TagExtents wrong = extents_of(cat({filler(1000), lyrics3v2(200, "000200"), id3v1()}));   // the size without LYRICSBEGIN
    CHECK(wrong.audio_end == 1000 + 11 + 200 + 15);
}

TEST_CASE("tag extents: Lyrics3v1 is found within 5100 bytes of text") {
    CHECK(extents_of(cat({filler(1000), lyrics3v1(5000), id3v1()})).audio_end == 1000);
    CHECK(extents_of(cat({filler(1000), lyrics3v1(5200), id3v1()})).audio_end == 1000 + 11 + 5200 + 9);
}

TEST_CASE("tag extents: more tags than the limit give LimitExceeded") {
    Limits limits;
    limits.max_tags_per_file = 3;
    const Bytes four = cat({id3v2(3, 0, 10), id3v2(3, 0, 10), id3v2(3, 0, 10), id3v2(3, 0, 10), filler(100)});
    MemorySource src(four);
    Diagnostics diag;
    try {
        (void)find_tag_extents(src, limits, diag);
        FAIL("expected a Failure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
    const Bytes three = cat({id3v2(3, 0, 10), id3v2(3, 0, 10), id3v2(3, 0, 10), filler(100)});
    CHECK(extents_of(three, limits).leading.size() == 3);
}

TEST_CASE("tag extents: tiny and empty files") {
    CHECK(extents_of(Bytes{}).audio_end == 0);
    CHECK(extents_of(filler(3)).audio_end == 3);
    CHECK(extents_of(text("ID3")).audio_start == 0);
    CHECK(extents_of(text("TAG")).audio_end == 3);
    // an ID3v1 tag cannot reach in front of the end of a leading tag
    const TagExtents e = extents_of(cat({id3v2(3, 0, 10), text("TAG")}));
    CHECK(e.audio_start == 20);
    CHECK(e.audio_end == 23);
    CHECK(e.trailing.empty());
}

TEST_CASE("tag extents: the number of read calls") {
    {
        const Bytes data = filler(100000);
        MemorySource mem(data);
        CountingSource counting(mem);
        Diagnostics diag;
        (void)find_tag_extents(counting, Limits::defaults(), diag);
        CHECK(counting.calls() <= 2);
    }
    {
        const Bytes data = cat({id3v2(3, 0, 5000), filler(100000), ape(300, true), lyrics3v2(200), id3v1()});
        MemorySource mem(data);
        CountingSource counting(mem);
        Diagnostics diag;
        const TagExtents e = find_tag_extents(counting, Limits::defaults(), diag);
        CHECK(e.leading.size() == 1);
        CHECK(e.trailing.size() == 3);
        CHECK(counting.calls() <= 3);
    }
}

TEST_CASE("tag extents: the leading tags only") {
    const Bytes data = cat({id3v2(3, 0, 40), ape(64, true), filler(50000), ape(300, true), id3v1()});
    MemorySource mem(data);
    CountingSource counting(mem);
    Diagnostics diag;
    const TagExtents e = find_leading_tags(counting, Limits::defaults(), diag);
    REQUIRE(e.leading.size() == 2);
    CHECK(e.leading[0].kind == TagKind::Id3v2);
    CHECK(e.leading[0].range.offset == 0);
    CHECK(e.leading[0].range.length == 50);
    CHECK(e.leading[1].kind == TagKind::Ape);
    CHECK(e.leading[1].range.offset == 50);
    CHECK(e.leading[1].range.length == 64 + 64);
    CHECK(e.audio_start == 50 + 128);
    CHECK(e.trailing.empty());   // the APE and ID3v1 tags at the end are not looked for
    CHECK(e.audio_end == data.size());
    CHECK(diag.entries().empty());
    CHECK(counting.calls() == 3);   // 32 bytes at each tag and behind the last one: never the end of the file
    CHECK(counting.bytes() == 3 * 32);

    // the same rules as find_tag_extents: a size larger than the file, and the limit
    Diagnostics cut_diag;
    Bytes cut = id3v2(3, 0, 5000);
    cut.resize(300);
    MemorySource cut_src(cut);
    CHECK(find_leading_tags(cut_src, Limits::defaults(), cut_diag).audio_start == 0);
    REQUIRE(cut_diag.entries().size() == 1);
    CHECK(cut_diag.entries()[0].text.find("larger than the file") != std::string::npos);
    Limits limits;
    limits.max_tags_per_file = 1;
    const Bytes two = cat({id3v2(3, 0, 10), id3v2(3, 0, 10), filler(10)});
    MemorySource two_src(two);
    try {
        (void)find_leading_tags(two_src, limits, diag);
        FAIL("expected a Failure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
}

namespace {

TagExtents trailing_of(const Bytes& data, uint64_t region_begin, const Limits& limits = Limits::defaults(), uint64_t before = 0) {
    MemorySource src(data);
    return find_trailing_tags(src, region_begin, limits, before);
}

}  // namespace

TEST_CASE("tag extents: the trailing tags behind a region begin") {
    // the rules of the end of an MPEG file: APE, Lyrics3 v2 and ID3v1 one behind the other up to the end of the file
    const Bytes data = cat({filler(1000), ape(300, true), lyrics3v2(200), id3v1()});
    const TagExtents e = trailing_of(data, 1000);
    CHECK(e.leading.empty());
    REQUIRE(e.trailing.size() == 3);
    CHECK(e.trailing[0].kind == TagKind::Ape);
    CHECK(e.trailing[0].range.offset == 1000);
    CHECK(e.trailing[1].kind == TagKind::Lyrics3v2);
    CHECK(e.trailing[1].range.offset == 1000 + 364);
    CHECK(e.trailing[2].kind == TagKind::Id3v1);
    CHECK(e.trailing[2].range.offset == data.size() - 128);
    CHECK(e.audio_start == 1000);
    CHECK(e.audio_end == 1000);
    // the same as find_tag_extents over the whole file
    const TagExtents whole = extents_of(data);
    REQUIRE(whole.trailing.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        CHECK(whole.trailing[i].range.offset == e.trailing[i].range.offset);
        CHECK(whole.trailing[i].range.length == e.trailing[i].range.length);
    }

    // bytes in front of the tags that are no tag: the tags start behind them
    const TagExtents gap = trailing_of(cat({filler(1000), filler(77, 3), id3v1()}), 1000);
    REQUIRE(gap.trailing.size() == 1);
    CHECK(gap.trailing[0].range.offset == 1077);
    CHECK(gap.audio_end == 1077);
    // no tag: audio_end is the end of the file
    const TagExtents none = trailing_of(cat({filler(1000), filler(300, 3)}), 1000);
    CHECK(none.trailing.empty());
    CHECK(none.audio_end == 1300);
}

TEST_CASE("tag extents: a trailing tag that would start in front of the region begin is not accepted") {
    CHECK(trailing_of(cat({filler(1000), id3v1()}), 1001).trailing.empty());
    CHECK(trailing_of(cat({filler(1000), id3v1()}), 1000).trailing.size() == 1);
    CHECK(trailing_of(cat({filler(1000), ape(300, true)}), 1001).trailing.empty());
    CHECK(trailing_of(cat({filler(1000), ape(300, false, 1000)}), 1001).trailing.empty());
    CHECK(trailing_of(cat({filler(1000), lyrics3v2(200)}), 1001).trailing.empty());
    CHECK(trailing_of(cat({filler(1000), lyrics3v1(200)}), 1001).trailing.empty());
    CHECK(trailing_of(cat({filler(1000), lyrics3v1(200)}), 1000).trailing.size() == 1);
    // the extended ID3v1 part in front of the region is not part of the tag
    const TagExtents x = trailing_of(cat({filler(1000), text("TAG+"), filler(223), id3v1()}), 1001);
    REQUIRE(x.trailing.size() == 1);
    CHECK(x.trailing[0].range.offset == 1227);
    CHECK(x.trailing[0].range.length == 128);
    // the chain stops at the first tag that would cross the region begin: the ID3v1 tag behind it is still one
    const Bytes chain = cat({filler(1000), lyrics3v2(200), id3v1()});
    const TagExtents c = trailing_of(chain, 1001);
    REQUIRE(c.trailing.size() == 1);
    CHECK(c.trailing[0].kind == TagKind::Id3v1);
    CHECK(c.audio_end == chain.size() - 128);
}

TEST_CASE("tag extents: the trailing tags: reads, an empty region and the limit") {
    {
        const Bytes data = cat({filler(100000), ape(300, true), id3v1()});
        MemorySource mem(data);
        CountingSource counting(mem);
        const TagExtents e = find_trailing_tags(counting, 50000, Limits::defaults());
        CHECK(e.trailing.size() == 2);
        CHECK(counting.calls() == 1);   // the last 16 KB of the region
        CHECK(counting.bytes() == 16 * 1024);
    }
    {
        const Bytes data = cat({filler(1000), id3v1()});
        MemorySource mem(data);
        CountingSource counting(mem);
        const TagExtents e = find_trailing_tags(counting, data.size(), Limits::defaults());
        CHECK(e.trailing.empty());
        CHECK(e.audio_start == data.size());
        CHECK(e.audio_end == data.size());
        CHECK(counting.calls() == 0);   // nothing behind the region begin: nothing is read
    }
    Limits limits;
    limits.max_tags_per_file = 3;
    const Bytes two = cat({filler(1000), ape(300, true), id3v1()});
    CHECK(trailing_of(two, 1000, limits, 1).trailing.size() == 2);
    try {
        (void)trailing_of(two, 1000, limits, 2);   // two tags elsewhere and two at the end: four
        FAIL("expected a Failure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
}

namespace {

// An ID3v2.4 tag with a footer that repeats the header (structure document, chapter 3.4).
Bytes appended_id3v2(uint32_t size) {
    Bytes b = id3v2(4, 0x10, size);
    for (size_t i = 3; i < 10; ++i) b[b.size() - 10 + i] = b[i];
    return b;
}

// An APE tag of a header and `payload` bytes of items, without a footer (bit 30 of the flags); its size field counts the items alone.
Bytes ape_without_footer(uint32_t payload) {
    Bytes b = text("APETAGEX");
    put32(b, 2000);
    put32(b, payload);
    put32(b, 1);
    put32(b, 0xE0000000u);
    return cat({b, filler(8), filler(payload)});
}

}  // namespace

TEST_CASE("tag extents: an appended ID3v2.4 tag is found by its footer, alone and in front of the other tags of the end (A4)") {
    const Bytes audio = filler(5000, 0x55);
    const Bytes tag = appended_id3v2(300);
    REQUIRE(tag.size() == 320);
    for (const Bytes& behind : {Bytes{}, id3v1(), ape(40, true), cat({ape(40, true), id3v1()}), cat({lyrics3v2(30), id3v1()})}) {
        const TagExtents e = extents_of(cat({audio, tag, behind}));
        CHECK(e.audio_start == 0);
        CHECK(e.audio_end == 5000);
        REQUIRE(!e.trailing.empty());
        CHECK(e.trailing.front().kind == TagKind::Id3v2);
        CHECK(e.trailing.front().range.offset == 5000);
        CHECK(e.trailing.front().range.length == 320);
    }
    const TagExtents both = extents_of(cat({id3v2(3, 0, 100), audio, ape(40, false), tag}));   // behind an APE tag too
    REQUIRE(both.trailing.size() == 2);
    CHECK(both.leading.size() == 1);
    CHECK(both.trailing[1].kind == TagKind::Id3v2);
    // a "TAG" 128 bytes in front of the end that lies inside the tag is no ID3v1 tag
    Bytes inside = tag;
    inside[320 - 128] = std::byte{'T'};
    inside[320 - 127] = std::byte{'A'};
    inside[320 - 126] = std::byte{'G'};
    const TagExtents t = extents_of(cat({audio, inside}));
    REQUIRE(t.trailing.size() == 1);
    CHECK(t.trailing[0].kind == TagKind::Id3v2);
    // a file that is only a tag has it at the start
    const TagExtents alone = extents_of(tag);
    CHECK(alone.leading.size() == 1);
    CHECK(alone.trailing.empty());
}

TEST_CASE("tag extents: what only looks like the footer of an ID3v2 tag is audio (A4)") {
    const Bytes audio = filler(5000, 0x55);
    const Bytes tag = appended_id3v2(300);
    const auto none = [&](const Bytes& b) { return extents_of(cat({audio, b})).trailing.empty(); };
    const auto with = [&](size_t at, int v) {
        Bytes b = tag;
        b[at] = static_cast<std::byte>(v);
        return b;
    };
    CHECK_FALSE(none(tag));
    CHECK(none(with(0, 'X')));            // no header where the size says
    CHECK(none(with(310 + 3, 3)));        // only version 2.4 has a footer
    CHECK(none(with(310 + 5, 0)));        // the flag of the footer is not set
    CHECK(none(with(5, 0)));              // ... nor in the header
    CHECK(none(with(310 + 8, 0x80)));     // the size is not synchsafe
    CHECK(none(with(9, 1)));              // the header has another size
    CHECK(none(Bytes(tag.begin() + 5, tag.end())));   // cut off in front
}

TEST_CASE("tag extents: an APE tag at the start that has a header and no footer (A5)") {
    const Bytes tag = ape_without_footer(40);
    REQUIRE(tag.size() == 72);
    const TagExtents e = extents_of(cat({tag, filler(5000, 0x55)}));
    REQUIRE(e.leading.size() == 1);
    CHECK(e.leading[0].kind == TagKind::Ape);
    CHECK(e.leading[0].range.length == 72);
    CHECK(e.audio_start == 72);
}
