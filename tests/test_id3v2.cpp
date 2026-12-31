// SPDX-License-Identifier: LGPL-2.1-or-later
// The ID3v2 tag: header, extended header, unsynchronisation, footer and the walk over the frames.  The builders and the cases are those of
// AG3's specification tests (AudioGenie3, tests/test_id3v2_spec.cpp), ported; the tags are built by hand from the ID3v2 specifications.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "io/source.hpp"
#include "support/id3v2_builder.hpp"
#include "tags/id3v2.hpp"

#include <string>
#include <vector>

using namespace ag4;
using namespace id3v2_builder;

namespace {

Id3v2Tag parse(const Bytes& tag, const Limits& limits = Limits::defaults()) {
    MemorySource src(tag);
    Diagnostics diag;
    Budget budget(limits);
    Id3v2Tag t = parse_id3v2(src, 0, tag.size(), limits, budget, diag);
    for (Id3v2Frame& f : t.frames) f.bytes_hold.release();   // the holds point at `budget`, which ends here; the tag is returned
    return t;
}

Bytes cat2(Bytes a, const Bytes& b2) {
    put(a, b2);
    return a;
}

std::vector<std::string> ids(const Id3v2Tag& t) {
    std::vector<std::string> r;
    for (const Id3v2Frame& f : t.frames) r.push_back(f.id);
    return r;
}

}  // namespace

TEST_CASE("ID3v2: the frames of a v2.3 tag, their ranges and their data") {
    Bytes body = frame("TIT2", b({0, 'T', 'i'}), 0, 3);
    put(body, frame("TPE1", b({0, 'A'}), 0, 3));
    const Id3v2Tag t = parse(tag_bytes(3, 0, body, 20));
    CHECK(t.tag.type == TagType::Id3v2_3);
    CHECK(t.tag.version_major == 3);
    CHECK_FALSE(t.tag.damaged);
    REQUIRE(ids(t) == std::vector<std::string>{"TIT2", "TPE1"});
    CHECK(t.frames[0].raw.offset == 10);
    CHECK(t.frames[0].raw.length == 13);
    CHECK(t.frames[0].data.offset == 20);
    CHECK(t.frames[0].data.length == 3);
    CHECK(t.frames[0].bytes_read);
    CHECK(t.frames[0].bytes == b({0, 'T', 'i'}));
    CHECK(t.frames[1].raw.offset == 23);
}

TEST_CASE("ID3v2: the extended header is skipped") {
    {   // v2.4, 6 bytes
        Bytes body = b({0x00, 0x00, 0x00, 0x06, 0x01, 0x00});
        put(body, frame("TIT2", b({0x03, 'E', 'x', 't'})));
        const Id3v2Tag t = parse(tag_bytes(4, 0x40, body));
        REQUIRE(ids(t) == std::vector<std::string>{"TIT2"});
        CHECK(t.frames[0].bytes == b({0x03, 'E', 'x', 't'}));
    }
    {   // v2.4, 12 bytes with a CRC
        Bytes body = b({0x00, 0x00, 0x00, 0x0C, 0x01, 0x20, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00});
        put(body, frame("TIT2", b({0x03, 'C', 'r', 'c'})));
        CHECK(ids(parse(tag_bytes(4, 0x40, body))) == std::vector<std::string>{"TIT2"});
    }
    {   // v2.3: the size does not count its own 4 bytes
        Bytes body = b({0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
        put(body, frame("TIT2", b({0x00, 'E', 'x', 't'}), 0, 3));
        CHECK(ids(parse(tag_bytes(3, 0x40, body))) == std::vector<std::string>{"TIT2"});
    }
    {   // an extended header that does not fit the tag
        const Id3v2Tag t = parse(tag_bytes(4, 0x40, b({0x00, 0x00, 0x7F, 0x7F, 0x01, 0x00})));
        CHECK(t.tag.damaged);
        CHECK(t.frames.empty());
    }
}

TEST_CASE("ID3v2.4: the footer belongs to the tag, the frames end in front of it") {
    const Bytes body = frame("TIT2", b({0x03, 'F', 'o', 'o'}));
    Bytes footer = text("3DI");
    put(footer, b({4, 0, 0x10}));
    put(footer, synchsafe(static_cast<uint32_t>(body.size())));
    const Id3v2Tag t = parse(tag_bytes(4, 0x10, body, 0, footer));
    CHECK(t.tag.range.length == 10 + body.size() + 10);
    REQUIRE(ids(t) == std::vector<std::string>{"TIT2"});
    CHECK_FALSE(t.tag.damaged);
}

TEST_CASE("ID3v2.3: the unsynchronisation of the whole tag is undone, the ranges point into the file") {
    // TIT2 with the data 00 'a' FF FF 'b' (5 bytes), every FF followed by a stuffed 00; a last FF 00 at the end of the tag
    Bytes stuffed = text("TIT2");
    put(stuffed, b({0, 0, 0, 5, 0, 0}));
    put(stuffed, b({0x00, 'a', 0xFF, 0x00, 0xFF, 0x00, 'b'}));
    Bytes body = stuffed;
    body.resize(body.size() + 20, std::byte{0});
    put(body, b({0xFF, 0x00}));
    const Id3v2Tag t = parse(tag_bytes(3, 0x80, body));
    CHECK(t.whole_tag_unsynchronised);
    REQUIRE(ids(t) == std::vector<std::string>{"TIT2"});
    CHECK(t.frames[0].bytes == b({0x00, 'a', 0xFF, 0xFF, 'b'}));
    CHECK(t.frames[0].raw.offset == 10);
    CHECK(t.frames[0].raw.length == 10 + 7);       // the stuffed zeros are part of the frame in the file
    CHECK(t.frames[0].data.offset == 20);
    CHECK(t.frames[0].data.length == 7);
    CHECK((t.frames[0].transform & kTransformUnsync) != 0);
}

TEST_CASE("ID3v2.4: the unsynchronisation flag of the tag applies to every frame") {
    Bytes body = frame("TIT2", b({0x03, 'a', 0xFF, 0x00, 'b'}));
    put(body, frame("TPE1", b({0x03, 'x'})));
    const Id3v2Tag t = parse(tag_bytes(4, 0x80, body));
    CHECK_FALSE(t.whole_tag_unsynchronised);
    REQUIRE(t.frames.size() == 2);
    CHECK((t.frames[0].transform & kTransformUnsync) != 0);
    CHECK((t.frames[1].transform & kTransformUnsync) != 0);
    CHECK(t.frames[0].bytes == b({0x03, 'a', 0xFF, 0x00, 'b'}));   // the frame decoder undoes it
}

TEST_CASE("ID3v2.2: six-byte frame headers, and a tag with the compression flag is not read") {
    Bytes body = frame22("TT2", b({0x00, 'X'}));
    put(body, frame22("TP1", b({0x00, 'Y'})));
    const Id3v2Tag t = parse(tag_bytes(2, 0, body, 20));
    CHECK(t.tag.type == TagType::Id3v2_2);
    CHECK(ids(t) == std::vector<std::string>{"TT2", "TP1"});
    CHECK(t.frames[0].raw.length == 8);
    MemorySource src(tag_bytes(2, 0x40, frame22("TT2", b({0x00, 'X'})), 20));
    Diagnostics diag;
    Budget budget(Limits::defaults());
    const Bytes compressed = tag_bytes(2, 0x40, frame22("TT2", b({0x00, 'X'})), 20);
    MemorySource csrc(compressed);
    const Id3v2Tag c = parse_id3v2(csrc, 0, compressed.size(), Limits::defaults(), budget, diag);
    CHECK(c.frames.empty());
    REQUIRE_FALSE(diag.entries().empty());
}

TEST_CASE("ID3v2.3: three-character v2.2 frame IDs padded with a zero byte (old iTunes)") {
    auto old_frame = [](const std::string& id, const std::string& value) {
        Bytes data = b({0x00});
        put(data, text(value));
        Bytes f = frame(id + std::string(1, '\0'), data, 0, 3);
        return f;
    };
    Bytes body = old_frame("TT2", "Black Or White");
    put(body, old_frame("TP1", "Michael Jackson"));
    put(body, old_frame("TAL", "Dangerous"));
    put(body, frame("TRCK", b({0x00, '3'}), 0, 3));
    const Id3v2Tag t = parse(tag_bytes(3, 0, body, 20));
    CHECK(ids(t) == std::vector<std::string>{"TT2", "TP1", "TAL", "TRCK"});
    CHECK_FALSE(t.tag.damaged);
}

TEST_CASE("ID3v2.4: frame sizes written as plain numbers (old iTunes) are read") {
    auto utf8 = [](const std::string& s) {
        Bytes r = b({0x03});
        put(r, text(s));
        return r;
    };
    auto picture = [](size_t n) {
        Bytes r = b({0x00, 'i', 'm', 'a', 'g', 'e', '/', 'j', 'p', 'e', 'g', 0x00, 0x03, 0x00});
        for (size_t i = 0; i < n; ++i) r.push_back(static_cast<std::byte>((i * 7 + 1) % 200 + 1));
        return r;
    };
    const std::string long_text(300, 'A');   // capital letters: they look like a frame ID too
    {
        Bytes body = frame("TIT2", utf8("Title"), 0, 3);
        put(body, frame("TALB", utf8(long_text), 0, 3));
        put(body, frame("TPE1", utf8("Artist"), 0, 3));
        const Id3v2Tag t = parse(tag_bytes(4, 0, body));
        CHECK(ids(t) == std::vector<std::string>{"TIT2", "TALB", "TPE1"});
        CHECK(t.frames[1].data.length == 301);
    }
    {
        Bytes body = frame("TIT2", utf8("Title"), 0, 3);
        put(body, frame("APIC", picture(20000), 0, 3));
        put(body, frame("TPE1", utf8("Artist"), 0, 3));
        CHECK(ids(parse(tag_bytes(4, 0, body))) == std::vector<std::string>{"TIT2", "APIC", "TPE1"});
    }
    {   // a picture of 300000 bytes in front: its data are larger than the read limit and are not read
        Bytes body = frame("APIC", picture(300000), 0, 3);
        put(body, frame("TIT2", utf8("Title"), 0, 3));
        put(body, frame("TPE1", utf8("Artist"), 0, 3));
        const Bytes tag = tag_bytes(4, 0, body);
        MemorySource mem(tag);
        CountingSource counting(mem);
        Diagnostics diag;
        Budget budget(Limits::defaults());
        const Id3v2Tag t = parse_id3v2(counting, 0, tag.size(), Limits::defaults(), budget, diag);
        CHECK(ids(t) == std::vector<std::string>{"APIC", "TIT2", "TPE1"});
        CHECK_FALSE(t.frames[0].bytes_read);
        CHECK(t.frames[0].data.length == 300014);
        CHECK(t.frames[1].bytes_read);
        CHECK(counting.bytes() < 64 * 1024);   // the picture was skipped, not read
    }
}

TEST_CASE("ID3v2: the additional header fields of v2.3 and v2.4") {
    {   // v2.3 compression: 4 bytes of decompressed size; grouping: 1 byte
        Bytes data = be32(1234);
        put(data, b({7}));
        put(data, b({0x78, 0x9C, 1, 2, 3}));
        const Id3v2Tag t = parse(tag_bytes(3, 0, frame("TIT2", data, 0x00A0, 3)));
        REQUIRE(t.frames.size() == 1);
        CHECK((t.frames[0].transform & kTransformZlib) != 0);
        CHECK(t.frames[0].decompressed_size == 1234);
        CHECK(t.frames[0].group == 7);
        CHECK(t.frames[0].bytes == b({0x78, 0x9C, 1, 2, 3}));
        CHECK(t.frames[0].data.offset == 10 + 10 + 5);
    }
    {   // v2.4 grouping, compression with a data length indicator
        Bytes data = b({9});
        put(data, synchsafe(500));
        put(data, b({0x78, 0x9C, 4}));
        const Id3v2Tag t = parse(tag_bytes(4, 0, frame("TIT2", data, 0x0049)));
        REQUIRE(t.frames.size() == 1);
        CHECK(t.frames[0].group == 9);
        CHECK(t.frames[0].decompressed_size == 500);
        CHECK((t.frames[0].transform & kTransformZlib) != 0);
        CHECK(t.frames[0].bytes == b({0x78, 0x9C, 4}));
    }
    {   // v2.4 encryption: one byte of method
        const Id3v2Tag t = parse(tag_bytes(4, 0, frame("TIT2", b({0x80, 1, 2}), 0x0004)));
        REQUIRE(t.frames.size() == 1);
        CHECK(t.frames[0].encrypted);
        CHECK(t.frames[0].bytes == b({1, 2}));
    }
    {   // the additional fields do not fit the frame
        const Id3v2Tag t = parse(tag_bytes(3, 0, frame("TIT2", b({0, 0}), 0x0080, 3)));
        CHECK(t.tag.damaged);
        CHECK(t.frames.empty());
    }
}

TEST_CASE("ID3v2: a source that ends inside the tag ends the walk as damaged") {
    // the header gives 1000 bytes, the source has one frame and 5 more bytes; then one that ends inside a frame
    Bytes cut = tag_bytes(4, 0, frame("TIT2", b({3, 'a'})), 1000);
    cut.resize(10 + 12 + 5);
    const Id3v2Tag t = parse(cut);
    CHECK(ids(t) == std::vector<std::string>{"TIT2"});
    CHECK(t.tag.damaged);
    Bytes inside = tag_bytes(4, 0, cat2(frame("TIT2", b({3, 'a'})), frame("TPE1", b({3, 'b', 'c', 'd'}))), 100);
    inside.resize(10 + 12 + 12);
    const Id3v2Tag u = parse(inside);
    CHECK(ids(u) == std::vector<std::string>{"TIT2"});
    CHECK(u.tag.damaged);
}

TEST_CASE("ID3v2: damaged frames end the walk, the frames read so far stay") {
    {   // a frame that runs past the tag
        Bytes body = frame("TIT2", b({0, 'T'}), 0, 3);
        Bytes bad = frame("TPE1", b({0, 'A'}), 0, 3);
        bad[7] = std::byte{0x7F};   // the size becomes huge
        put(body, bad);
        const Id3v2Tag t = parse(tag_bytes(3, 0, body));
        CHECK(ids(t) == std::vector<std::string>{"TIT2"});
        CHECK(t.tag.damaged);
    }
    {   // an ID that is not letters and digits
        Bytes body = frame("TIT2", b({0, 'T'}), 0, 3);
        put(body, frame("T!T2", b({0, 'A'}), 0, 3));
        const Id3v2Tag t = parse(tag_bytes(3, 0, body));
        CHECK(ids(t) == std::vector<std::string>{"TIT2"});
        CHECK(t.tag.damaged);
    }
    {   // padding is no damage
        const Id3v2Tag t = parse(tag_bytes(3, 0, frame("TIT2", b({0, 'T'}), 0, 3), 100));
        CHECK_FALSE(t.tag.damaged);
    }
}

TEST_CASE("ID3v2: more frames than MaxItemsPerTag give LimitExceeded") {
    Bytes body;
    for (int i = 0; i < 3; ++i) put(body, frame("TXXX", b({0, 'k', 0, 'v'}), 0, 3));
    Limits limits;
    limits.max_items_per_tag = 2;
    try {
        (void)parse(tag_bytes(3, 0, body), limits);
        FAIL("expected LimitExceeded");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
    limits.max_items_per_tag = 3;
    CHECK(parse(tag_bytes(3, 0, body), limits).frames.size() == 3);
}
