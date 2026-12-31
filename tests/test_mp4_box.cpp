// SPDX-License-Identifier: LGPL-2.1-or-later
// The box header and the walk of the MP4 family (docs/formats/mp4-sources.md section 1, plan Decision 6).  The files come from the test builder
// (tests/support/mp4_builder.hpp, written from the digest); the expected offsets are the sizes the builder put in, found in the bytes by search
// or by addition, never taken from the walker.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/mp4_box.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/mp4_builder.hpp"

#include <algorithm>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace mb = testsupport::mp4b;
using ag4::Mp4Box;
using ag4::Mp4Problem;
using ag4::mp4_type;
using ag4::Diagnostics;
using ag4::Severity;
using ag4::Understanding;
using mb::Bytes;

namespace {

bool has_diag(const Diagnostics& d, Severity severity, std::string_view part) {
    return std::any_of(d.entries().begin(), d.entries().end(), [&](const ag4::Diagnostic& e) { return e.severity == severity && e.text.find(part) != std::string::npos; });
}

ag4::Mp4Walk walk(const Bytes& f, const ag4::Limits& limits = {}) {
    const ag4::MemorySource src(f);
    ag4::Budget budget(limits);
    return ag4::walk_boxes(src, {0, f.size()}, 0, 0, limits, budget);
}

size_t pos_of(const Bytes& hay, const Bytes& needle) {
    const auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end());
    REQUIRE(it != hay.end());
    return static_cast<size_t>(it - hay.begin());
}

ag4_status status_of(const std::function<void()>& f) {
    try {
        f();
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return AG4_OK;
}

// The box reached through child indexes: at(w.boxes, {1, 0}) = the first child of the second top-level box.
const Mp4Box& at(const std::vector<Mp4Box>& boxes, std::initializer_list<size_t> path) {
    const std::vector<Mp4Box>* level = &boxes;
    const Mp4Box* b = nullptr;
    for (size_t i : path) {
        REQUIRE(i < level->size());
        b = &(*level)[i];
        level = &b->children;
    }
    REQUIRE(b != nullptr);
    return *b;
}

Bytes iso_ftyp() { return mb::ftyp("M4A ", 0, {"M4A ", "mp42", "isom"}); }
Bytes qt_ftyp() { return mb::ftyp("qt  ", 0x20040600, {"qt  "}); }

// A movie with one track of the given handler: mdia = mdhd, hdlr, minf = smhd, dinf, stbl = stsd, stts.
Bytes movie_with_entries(const Bytes& hdlr, const std::vector<Bytes>& entries) {
    const Bytes stbl = mb::box("stbl", mb::cat({mb::stsd(entries), mb::stts({{1, 1}})}));
    const Bytes minf = mb::box("minf", mb::cat({mb::smhd(), mb::dinf(), stbl}));
    const Bytes mdia = mb::box("mdia", mb::cat({mb::mdhd(0, 44100, 1000, 0x55C4), hdlr, minf}));
    return mb::box("moov", mb::box("trak", mdia));
}

}  // namespace

TEST_CASE("mp4 type: the big-endian value of the four bytes and its text", "[mp4]") {
    CHECK(mp4_type("ftyp") == 0x66747970u);
    CHECK(mp4_type("moov") == 0x6D6F6F76u);
    CHECK(mp4_type("qt  ") == 0x71742020u);
    CHECK(mp4_type("\xA9nam") == 0xA96E616Du);
    CHECK(ag4::mp4_type_name(mp4_type("moov")) == "moov");
    CHECK(ag4::mp4_type_name(mp4_type("\xA9nam")) == "\xC2\xA9nam");   // the (c) sign as UTF-8
    CHECK(ag4::mp4_type_name(1) == "0x00000001");                      // the index of an mdta item
    CHECK(ag4::mp4_type_name(0) == "0x00000000");
    CHECK(ag4::mp4_type_name(mp4_type("a ~z")) == "a ~z");              // the first and the last printable character
    CHECK(ag4::mp4_type_name(0x6D6F6F7F) == "0x6D6F6F7F");
    CHECK(ag4::mp4_type_name(0x6D6F6F1F) == "0x6D6F6F1F");
    CHECK(ag4::mp4_type_name(0xA96F6F1F) == "0xA96F6F1F");
}

TEST_CASE("mp4 box: 32-bit sizes give header, payload and range", "[mp4]") {
    const Bytes ftyp = iso_ftyp();
    const Bytes moov = mb::box("moov", mb::box("mvhd", mb::zeros(100)));
    const Bytes mdat = mb::box("mdat", mb::zeros(50));
    const Bytes f = mb::cat({ftyp, moov, mdat});
    const auto w = walk(f);
    REQUIRE(w.boxes.size() == 3);
    CHECK_FALSE(w.stopped_early);
    CHECK(w.end == f.size());
    CHECK(w.boxes[0].type == mp4_type("ftyp"));
    CHECK(w.boxes[0].range.offset == 0);
    CHECK(w.boxes[0].range.length == ftyp.size());
    CHECK(w.boxes[0].header_size == 8);
    CHECK(w.boxes[0].payload.offset == 8);
    CHECK(w.boxes[0].payload.length == ftyp.size() - 8);
    CHECK(w.boxes[0].declared == ftyp.size());
    CHECK_FALSE(w.boxes[0].large);
    CHECK_FALSE(w.boxes[0].to_end);
    CHECK(w.boxes[1].range.offset == ftyp.size());
    CHECK(w.boxes[1].range.length == moov.size());
    CHECK(w.boxes[2].range.offset == ftyp.size() + moov.size());
    CHECK(w.boxes[2].range.length == 58);
    CHECK(w.boxes[2].payload.length == 50);
    CHECK(w.boxes[2].state == Understanding::Understood);   // mdat is an understood leaf
    CHECK_FALSE(w.boxes[2].container);
}

TEST_CASE("mp4 box: the smallest box has 8 bytes and no payload", "[mp4]") {
    const auto w = walk(mb::cat({mb::box("free"), mb::box("free")}));
    REQUIRE(w.boxes.size() == 2);
    CHECK(w.boxes[0].range.length == 8);
    CHECK(w.boxes[0].payload.length == 0);
    CHECK(w.boxes[1].range.offset == 8);
    CHECK_FALSE(w.stopped_early);
}

TEST_CASE("mp4 box: size 1 reads the 64-bit size and the header has 16 bytes", "[mp4]") {
    const Bytes f = mb::cat({iso_ftyp(), mb::large_box("mdat", mb::zeros(20)), mb::box("free")});
    const size_t at_mdat = iso_ftyp().size();
    const auto w = walk(f);
    REQUIRE(w.boxes.size() == 3);
    CHECK(w.boxes[1].large);
    CHECK(w.boxes[1].header_size == 16);
    CHECK(w.boxes[1].declared == 36);
    CHECK(w.boxes[1].range.offset == at_mdat);
    CHECK(w.boxes[1].range.length == 36);
    CHECK(w.boxes[1].payload.offset == at_mdat + 16);
    CHECK(w.boxes[1].payload.length == 20);
    CHECK(w.boxes[2].range.offset == at_mdat + 36);
}

TEST_CASE("mp4 box: a 64-bit box of exactly 16 bytes is legal", "[mp4]") {
    const auto w = walk(mb::large_box("free", {}));
    REQUIRE(w.boxes.size() == 1);
    CHECK(w.boxes[0].problem == Mp4Problem::None);
    CHECK(w.boxes[0].payload.length == 0);
}

TEST_CASE("mp4 box: a 64-bit size under 16 is damaged and ends the walk", "[mp4]") {
    for (uint64_t size : {0ull, 1ull, 8ull, 15ull}) {
        const Bytes f = mb::cat({mb::box("free"), mb::u32(1), mb::text("mdat"), mb::u64(size), mb::zeros(8), mb::box("free")});
        const auto w = walk(f);
        INFO("64-bit size " << size);
        REQUIRE(w.boxes.size() == 2);
        CHECK(w.boxes[1].problem == Mp4Problem::ExtendedSizeTooSmall);
        CHECK(w.boxes[1].state == Understanding::Damaged);
        CHECK(w.boxes[1].declared == size);
        CHECK(w.boxes[1].range.offset == 8);
        CHECK(w.boxes[1].range.length == f.size() - 8);   // to the end of the container: the later box is not looked at
        CHECK(w.stopped_early);
        CHECK(w.end == 8);
    }
}

TEST_CASE("mp4 box: size 1 with fewer than 16 bytes left is a truncated header", "[mp4]") {
    const auto w = walk(mb::cat({mb::u32(1), mb::text("mdat"), mb::u32(0)}));
    REQUIRE(w.boxes.size() == 1);
    CHECK(w.boxes[0].problem == Mp4Problem::TruncatedHeader);
    CHECK(w.boxes[0].state == Understanding::Damaged);
    CHECK(w.boxes[0].range.length == 12);
    CHECK(w.stopped_early);
}

TEST_CASE("mp4 box: a 32-bit size of 2 to 7 is below the minimum", "[mp4]") {
    for (uint32_t size = 2; size <= 7; ++size) {
        const Bytes f = mb::cat({mb::box("free"), mb::u32(size), mb::text("free"), mb::zeros(12)});
        const auto w = walk(f);
        INFO("size " << size);
        REQUIRE(w.boxes.size() == 2);
        CHECK(w.boxes[1].problem == Mp4Problem::SizeTooSmall);
        CHECK(w.boxes[1].state == Understanding::Damaged);
        CHECK(w.boxes[1].declared == size);
        CHECK(w.boxes[1].header_size == 8);
        CHECK(w.boxes[1].range.length == 20);
        CHECK(w.stopped_early);
        CHECK(w.end == 8);
    }
}

TEST_CASE("mp4 box: size 0 at the top level extends to the end of the file", "[mp4]") {
    const Bytes f = mb::cat({iso_ftyp(), mb::box_to_end("mdat", mb::zeros(30))});
    const size_t at_mdat = iso_ftyp().size();
    const auto w = walk(f);
    REQUIRE(w.boxes.size() == 2);
    CHECK(w.boxes[1].to_end);
    CHECK_FALSE(w.boxes[1].large);
    CHECK(w.boxes[1].problem == Mp4Problem::None);
    CHECK(w.boxes[1].range.offset == at_mdat);
    CHECK(w.boxes[1].range.length == 38);
    CHECK(w.boxes[1].payload.offset == at_mdat + 8);
    CHECK(w.boxes[1].payload.length == 30);
    CHECK(w.boxes[1].declared == 38);   // the distance to the end
    CHECK(w.end == f.size());
}

TEST_CASE("mp4 box: a container with size 0 at the top level is walked", "[mp4]") {
    const auto w = walk(mb::box_to_end("moov", mb::box("mvhd", mb::zeros(20))));
    REQUIRE(w.boxes.size() == 1);
    CHECK(w.boxes[0].to_end);
    CHECK(w.boxes[0].container);
    REQUIRE(w.boxes[0].children.size() == 1);
    CHECK(w.boxes[0].children[0].type == mp4_type("mvhd"));
}

TEST_CASE("mp4 box: size 0 below the top level is damaged and ends the walk of the container only", "[mp4]") {
    const Bytes mvhd = mb::box("mvhd", mb::zeros(20));
    const Bytes moov = mb::box("moov", mb::cat({mvhd, mb::box_to_end("trak", mb::zeros(10)), mb::box("free")}));
    const Bytes mdat = mb::box("mdat", mb::zeros(4));
    const auto w = walk(mb::cat({moov, mdat}));
    REQUIRE(w.boxes.size() == 2);   // the container's size is fine: the box behind it is read
    CHECK(w.boxes[1].type == mp4_type("mdat"));
    const auto& kids = w.boxes[0].children;
    REQUIRE(kids.size() == 2);
    CHECK(kids[0].type == mp4_type("mvhd"));
    CHECK(kids[1].type == mp4_type("trak"));
    CHECK(kids[1].problem == Mp4Problem::SizeZeroNested);
    CHECK(kids[1].state == Understanding::Damaged);
    CHECK(kids[1].range.offset == 8 + mvhd.size());
    CHECK(kids[1].range.length == moov.size() - 8 - mvhd.size());   // to the end of moov
    CHECK_FALSE(kids[1].container);
}

TEST_CASE("mp4 box: a box past its parent is damaged, clamped to the parent", "[mp4]") {
    const Bytes mvhd = mb::box("mvhd", mb::zeros(20));
    const Bytes bad = mb::cat({mb::u32(100), mb::text("trak"), mb::zeros(10)});   // claims 100 bytes, 18 are there
    const Bytes moov = mb::box("moov", mb::cat({mvhd, bad}));
    const auto w = walk(mb::cat({moov, mb::box("mdat", mb::zeros(200))}));   // the file itself has room for the claimed 100 bytes
    REQUIRE(w.boxes.size() == 2);
    const Mp4Box& trak = at(w.boxes, {0, 1});
    CHECK(trak.problem == Mp4Problem::PastParent);
    CHECK(trak.state == Understanding::Damaged);
    CHECK(trak.declared == 100);
    CHECK(trak.range.offset == 8 + mvhd.size());
    CHECK(trak.range.length == 18);
    CHECK(trak.payload.offset == 8 + mvhd.size() + 8);
    CHECK(trak.payload.length == 10);
    CHECK(w.boxes[1].type == mp4_type("mdat"));
    CHECK_FALSE(w.stopped_early);   // the top level goes on
}

TEST_CASE("mp4 box: a box past the end of the file is damaged and its payload clamped", "[mp4]") {
    const Bytes head = mb::box("free");
    const Bytes f = mb::cat({head, mb::u32(1000), mb::text("mdat"), mb::zeros(20)});
    const auto w = walk(f);
    REQUIRE(w.boxes.size() == 2);
    CHECK(w.boxes[1].problem == Mp4Problem::PastFile);
    CHECK(w.boxes[1].state == Understanding::Damaged);
    CHECK(w.boxes[1].declared == 1000);
    CHECK(w.boxes[1].range.offset == 8);
    CHECK(w.boxes[1].range.length == 28);
    CHECK(w.boxes[1].payload.offset == 16);
    CHECK(w.boxes[1].payload.length == 20);   // what a reader may still use of a truncated mdat
    CHECK(w.stopped_early);
    CHECK(w.end == 8);
}

TEST_CASE("mp4 box: a 64-bit size near 2^64 does not overflow", "[mp4]") {
    const Bytes f = mb::cat({mb::u32(1), mb::text("mdat"), mb::u64(0xFFFFFFFFFFFFFFF0ull), mb::zeros(8)});
    const auto w = walk(f);
    REQUIRE(w.boxes.size() == 1);
    CHECK(w.boxes[0].problem == Mp4Problem::PastFile);
    CHECK(w.boxes[0].declared == 0xFFFFFFFFFFFFFFF0ull);
    CHECK(w.boxes[0].payload.length == 8);
}

TEST_CASE("mp4 box: fewer than 8 bytes at the end of a container are trailing bytes", "[mp4]") {
    const Bytes udta = mb::box("udta", mb::cat({mb::box("free"), mb::bytes_of({1, 2, 3, 4, 5})}));
    const auto w = walk(udta);
    REQUIRE(w.boxes.size() == 1);
    const auto& kids = w.boxes[0].children;
    REQUIRE(kids.size() == 2);
    CHECK(kids[1].problem == Mp4Problem::TrailingBytes);
    CHECK(kids[1].state == Understanding::Opaque);
    CHECK(kids[1].range.offset == 16);
    CHECK(kids[1].range.length == 5);
    CHECK(ag4::mp4_problem_severity(kids[1].problem) == ag4::Severity::Warning);
}

TEST_CASE("mp4 box: four zero bytes at the end of a user data list are the old terminator, reported as information", "[mp4]") {
    const Bytes udta = mb::box("udta", mb::cat({mb::box("free"), mb::zeros(4)}));
    const auto w = walk(udta);
    const auto& kids = w.boxes[0].children;
    REQUIRE(kids.size() == 2);
    CHECK(kids[1].problem == Mp4Problem::TrailingZeros);
    CHECK(kids[1].range.length == 4);
    CHECK(ag4::mp4_problem_severity(kids[1].problem) == ag4::Severity::Info);
}

TEST_CASE("mp4 box: a uuid box has a 16-byte user type behind its header", "[mp4]") {
    const Bytes user = mb::bytes_of({0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6, 0x07, 0x18, 0x29, 0x3A, 0x4B, 0x5C, 0x6D, 0x7E, 0x8F, 0x90});
    const auto w = walk(mb::cat({mb::box("free"), mb::box("uuid", mb::cat({user, mb::zeros(5)}))}));
    REQUIRE(w.boxes.size() == 2);
    const Mp4Box& u = w.boxes[1];
    CHECK(u.type == mp4_type("uuid"));
    CHECK(u.header_size == 24);
    CHECK(u.range.length == 29);
    CHECK(u.payload.offset == 8 + 24);
    CHECK(u.payload.length == 5);
    CHECK(mb::hex_of(Bytes(u.usertype.begin(), u.usertype.end())) == mb::hex_of(user));
    CHECK(u.state == Understanding::Opaque);
    CHECK(ag4::mp4_layout_node(u).name == "uuid:a1b2c3d4-e5f6-0718-293a-4b5c6d7e8f90");
}

TEST_CASE("mp4 box: a uuid box with a 64-bit size has 32 header bytes", "[mp4]") {
    const Bytes user(16, std::byte{0x42});
    const auto w = walk(mb::large_box("uuid", mb::cat({user, mb::zeros(3)})));
    REQUIRE(w.boxes.size() == 1);
    CHECK(w.boxes[0].large);
    CHECK(w.boxes[0].header_size == 32);
    CHECK(w.boxes[0].payload.offset == 32);
    CHECK(w.boxes[0].payload.length == 3);
    CHECK(w.boxes[0].usertype[0] == std::byte{0x42});
}

TEST_CASE("mp4 box: a uuid box smaller than its header is damaged", "[mp4]") {
    const Bytes f = mb::cat({mb::u32(20), mb::text("uuid"), mb::zeros(16), mb::zeros(12)});   // 20 < 24, bytes follow
    const auto w = walk(f);
    REQUIRE(w.boxes.size() == 1);
    CHECK(w.boxes[0].problem == Mp4Problem::SizeTooSmall);
    CHECK(w.boxes[0].header_size == 24);
    CHECK(w.boxes[0].state == Understanding::Damaged);
    // The same with a 64-bit size: 28 < 32.
    const Bytes g = mb::cat({mb::u32(1), mb::text("uuid"), mb::u64(28), mb::zeros(16), mb::zeros(8)});
    const auto v = walk(g);
    REQUIRE(v.boxes.size() == 1);
    CHECK(v.boxes[0].problem == Mp4Problem::ExtendedSizeTooSmall);
    CHECK(v.boxes[0].header_size == 32);
}

TEST_CASE("mp4 box: a uuid header that does not fit the container is truncated", "[mp4]") {
    const auto w = walk(mb::cat({mb::u32(24), mb::text("uuid"), mb::zeros(12)}));   // 20 bytes in the file
    REQUIRE(w.boxes.size() == 1);
    CHECK(w.boxes[0].problem == Mp4Problem::TruncatedHeader);
}

TEST_CASE("mp4 walk: containers are walked by type, leaves are not", "[mp4]") {
    const Bytes f = movie_with_entries(mb::hdlr_iso("soun"), {mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100))});
    const auto w = walk(mb::cat({iso_ftyp(), f}));
    const Mp4Box& moov = w.boxes[1];
    CHECK(moov.container);
    CHECK(moov.state == Understanding::Understood);
    const Mp4Box& mdia = at(w.boxes, {1, 0, 0});
    CHECK(mdia.type == mp4_type("mdia"));
    REQUIRE(mdia.children.size() == 3);
    CHECK(mdia.children[0].type == mp4_type("mdhd"));
    CHECK_FALSE(mdia.children[0].container);
    CHECK(mdia.children[0].state == Understanding::Understood);
    CHECK(mdia.children[1].type == mp4_type("hdlr"));
    const Mp4Box& minf = mdia.children[2];
    REQUIRE(minf.children.size() == 3);
    CHECK(minf.children[0].type == mp4_type("smhd"));
    CHECK(minf.children[1].type == mp4_type("dinf"));
    CHECK(minf.children[2].type == mp4_type("stbl"));
    CHECK(minf.children[2].children[0].type == mp4_type("stsd"));
    CHECK(minf.children[2].children[1].type == mp4_type("stts"));
}

TEST_CASE("mp4 walk: unknown types are opaque leaves, even with box-like bytes inside", "[mp4]") {
    const auto w = walk(mb::cat({mb::box("zzzz", mb::box("free")), mb::box("cmov", mb::zeros(8)), mb::box("rmra", mb::zeros(8))}));
    REQUIRE(w.boxes.size() == 3);
    for (const Mp4Box& b : w.boxes) {
        CHECK(b.state == Understanding::Opaque);
        CHECK_FALSE(b.container);
        CHECK(b.children.empty());
    }
}

TEST_CASE("mp4 walk: tref children, user data items and free space are understood leaves", "[mp4]") {
    const Bytes udta = mb::box("udta", mb::cat({mb::box(mb::cc("nam"), mb::zeros(8)), mb::box("free", mb::zeros(4)), mb::box("zzzz")}));
    const Bytes tref = mb::box("tref", mb::box("zzzz", mb::u32(2)));
    const auto w = walk(mb::box("moov", mb::cat({udta, tref})));
    const auto& u = w.boxes[0].children[0].children;
    CHECK(u[0].state == Understanding::Understood);
    CHECK(u[1].state == Understanding::Understood);
    CHECK(u[2].state == Understanding::Opaque);
    CHECK(w.boxes[0].children[1].children[0].state == Understanding::Understood);   // whatever the reference type: tref lists track IDs
}

TEST_CASE("mp4 walk: the terminator atom of type 0 is a box like any other", "[mp4]") {
    const auto w = walk(mb::box("wave", mb::cat({mb::frma("mp4a"), mb::terminator_atom()})));
    const auto& kids = w.boxes[0].children;
    REQUIRE(kids.size() == 2);
    CHECK(kids[1].type == 0);
    CHECK(kids[1].problem == Mp4Problem::None);
    CHECK(kids[1].range.length == 8);
    CHECK(ag4::mp4_layout_node(kids[1]).name == "terminator");
}

TEST_CASE("mp4 walk: stsd and dref skip version, flags and entry count and honour the size of each entry", "[mp4]") {
    const Bytes e1 = mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::cat({mb::box("esds", mb::zeros(6)), mb::zeros(4)}));   // 4 zero bytes in the entry
    const Bytes e2 = mb::audio_entry("alac", 2, 16, mb::rate_16_16(44100), mb::box("alac", mb::zeros(8)));
    const Bytes f = movie_with_entries(mb::hdlr_iso("soun"), {e1, e2});
    const auto w = walk(f);
    const Mp4Box& stsd = at(w.boxes, {0, 0, 0, 2, 2, 0});
    REQUIRE(stsd.type == mp4_type("stsd"));
    CHECK(stsd.body.offset == stsd.payload.offset + 8);
    REQUIRE(stsd.children.size() == 2);
    const size_t at_e1 = pos_of(f, e1);
    CHECK(stsd.children[0].range.offset == at_e1);
    CHECK(stsd.children[0].range.length == e1.size());
    CHECK(stsd.children[1].range.offset == at_e1 + e1.size());   // the second entry starts where the size of the first says
    CHECK(stsd.children[1].range.length == e2.size());
    // The unindicated zero bytes inside the first entry are its trailing bytes, not a box.
    REQUIRE(stsd.children[0].children.size() == 2);
    CHECK(stsd.children[0].children[0].type == mp4_type("esds"));
    CHECK(stsd.children[0].children[1].problem == Mp4Problem::TrailingZeros);
    CHECK(stsd.children[0].children[0].range.offset == at_e1 + 8 + 28);

    const Mp4Box& dinf = at(w.boxes, {0, 0, 0, 2, 1});
    REQUIRE(dinf.type == mp4_type("dinf"));
    const Mp4Box& dref = dinf.children[0];
    CHECK(dref.type == mp4_type("dref"));
    CHECK(dref.body.offset == dref.payload.offset + 8);
    REQUIRE(dref.children.size() == 1);
    CHECK(dref.children[0].type == mp4_type("url "));
    CHECK(dref.children[0].range.length == 12);
    CHECK(dref.children[0].state == Understanding::Understood);
}

TEST_CASE("mp4 walk: stsd or dref shorter than version, flags and count are damaged", "[mp4]") {
    for (const char* type : {"stsd", "dref"}) {
        const auto w = walk(mb::box(type, mb::zeros(7)));
        INFO(type);
        REQUIRE(w.boxes.size() == 1);
        CHECK(w.boxes[0].problem == Mp4Problem::ShortBody);
        CHECK(w.boxes[0].state == Understanding::Damaged);
        CHECK_FALSE(w.boxes[0].container);
    }
}

TEST_CASE("mp4 walk: only the entries of a soun track are walked into", "[mp4]") {
    const Bytes entry = mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::box("esds", mb::zeros(6)));
    const auto stsd_of = [](const std::vector<Mp4Box>& boxes) -> const Mp4Box& { return at(boxes, {0, 0, 0, 2, 2, 0}); };
    SECTION("soun: walked") {
        const auto w = walk(movie_with_entries(mb::hdlr_iso("soun"), {entry}));
        const Mp4Box& e = stsd_of(w.boxes).children[0];
        CHECK(e.container);
        CHECK(e.state == Understanding::Understood);
    }
    SECTION("vide: an opaque leaf") {
        const auto w = walk(movie_with_entries(mb::hdlr_iso("vide"), {entry}));
        const Mp4Box& e = stsd_of(w.boxes).children[0];
        CHECK_FALSE(e.container);
        CHECK(e.state == Understanding::Opaque);
        CHECK(e.problem == Mp4Problem::None);
    }
    SECTION("no hdlr before the entries: an opaque leaf") {
        const Bytes stbl = mb::box("stbl", mb::stsd({entry}));
        const auto w = walk(mb::box("moov", mb::box("trak", mb::box("mdia", mb::box("minf", stbl)))));
        const Mp4Box& e = at(w.boxes, {0, 0, 0, 0, 0, 0, 0});
        CHECK_FALSE(e.container);
    }
    SECTION("the handler of the QuickTime form counts as well") {
        const auto w = walk(movie_with_entries(mb::hdlr_qt("soun", "SoundHandler"), {entry}));
        CHECK(stsd_of(w.boxes).children[0].container);
    }
    SECTION("the handler of one track does not leak into the next") {
        const Bytes video_stbl = mb::box("stbl", mb::stsd({entry}));
        const Bytes video = mb::box("trak", mb::box("mdia", mb::box("minf", video_stbl)));
        const auto w = walk(mb::box("moov", mb::cat({mb::box("trak", mb::box("mdia", mb::cat({mb::hdlr_iso("soun"), mb::box("minf", mb::box("stbl", mb::stsd({entry})))}))), video})));
        CHECK(at(w.boxes, {0, 0, 0, 1, 0, 0, 0}).container);
        CHECK_FALSE(at(w.boxes, {0, 1, 0, 0, 0, 0, 0}).container);
    }
}

TEST_CASE("mp4 walk: an audio entry shorter than its fixed part is damaged, the next entry is still read", "[mp4]") {
    const Bytes ok = mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::box("esds", mb::zeros(6)));
    const Bytes shorter = mb::box("mp4a", mb::zeros(20));   // 28 are needed
    const auto w = walk(movie_with_entries(mb::hdlr_iso("soun"), {shorter, ok}));
    const Mp4Box& stsd = at(w.boxes, {0, 0, 0, 2, 2, 0});
    REQUIRE(stsd.children.size() == 2);
    CHECK(stsd.children[0].problem == Mp4Problem::ShortBody);
    CHECK(stsd.children[0].state == Understanding::Damaged);
    CHECK(stsd.children[1].container);
    CHECK(stsd.children[1].problem == Mp4Problem::None);
}

TEST_CASE("mp4 walk: QuickTime sound description version 1 has 16 more bytes, version 2 ends at sizeOfStructOnly", "[mp4]") {
    const Bytes wave_atom = mb::wave({mb::frma("mp4a"), mb::box("mp4a"), mb::box("esds", mb::zeros(6))});
    SECTION("version 1 with wave") {
        const Bytes e = mb::qt_audio_entry_v1("mp4a", 2, 16, -2, mb::rate_16_16(44100), 1024, 0, 0, 2, wave_atom);
        const Bytes f = mb::cat({qt_ftyp(), movie_with_entries(mb::hdlr_qt("soun"), {e})});
        const auto w = walk(f);
        const Mp4Box& entry = at(w.boxes, {1, 0, 0, 2, 2, 0, 0});
        REQUIRE(entry.container);
        CHECK(entry.body.offset == pos_of(f, e) + 8 + 44);
        REQUIRE(entry.children.size() == 1);
        const Mp4Box& wv = entry.children[0];
        CHECK(wv.type == mp4_type("wave"));
        CHECK(wv.container);
        REQUIRE(wv.children.size() == 4);
        CHECK(wv.children[0].type == mp4_type("frma"));
        CHECK(wv.children[1].type == mp4_type("mp4a"));
        CHECK(wv.children[2].type == mp4_type("esds"));
        CHECK(wv.children[3].type == 0);   // the terminator atom
        CHECK(wv.children[3].problem == Mp4Problem::None);
    }
    SECTION("version 2 with chan") {
        const Bytes e = mb::qt_audio_entry_v2("lpcm", 48000.0, 2, 16, 0xC, 4, 1, mb::chan(0x650002));
        const Bytes f = mb::cat({qt_ftyp(), movie_with_entries(mb::hdlr_qt("soun"), {e})});
        const auto w = walk(f);
        const Mp4Box& entry = at(w.boxes, {1, 0, 0, 2, 2, 0, 0});
        REQUIRE(entry.container);
        CHECK(entry.body.offset == pos_of(f, e) + 72);   // sizeOfStructOnly = 72 counts from the size field of the entry
        REQUIRE(entry.children.size() == 1);
        CHECK(entry.children[0].type == mp4_type("chan"));
    }
    SECTION("version 0 has the 28 bytes of the ISO entry") {
        const Bytes e = mb::audio_entry("twos", 2, 16, mb::rate_16_16(44100), mb::box("chan"));
        const Bytes f = mb::cat({qt_ftyp(), movie_with_entries(mb::hdlr_qt("soun"), {e})});
        const auto w = walk(f);
        const Mp4Box& entry = at(w.boxes, {1, 0, 0, 2, 2, 0, 0});
        CHECK(entry.body.offset == pos_of(f, e) + 8 + 28);
        CHECK(entry.children.size() == 1);
    }
    SECTION("a compatible brand qt is enough") {
        const Bytes e = mb::qt_audio_entry_v1("mp4a", 2, 16, -2, mb::rate_16_16(44100), 1024, 0, 0, 2, wave_atom);
        const Bytes f = mb::cat({mb::ftyp("mp42", 0, {"mp42", "qt  "}), movie_with_entries(mb::hdlr_iso("soun"), {e})});
        const auto w = walk(f);
        CHECK(at(w.boxes, {1, 0, 0, 2, 2, 0, 0}).children[0].type == mp4_type("wave"));
    }
}

TEST_CASE("mp4 walk: the QuickTime fields apply only to QuickTime files and to entries of version 1 or 2 in an stsd of version 0", "[mp4]") {
    const Bytes wave_atom = mb::wave({mb::frma("mp4a"), mb::box("esds", mb::zeros(6))});
    const Bytes e = mb::qt_audio_entry_v1("mp4a", 2, 16, -2, mb::rate_16_16(44100), 1024, 0, 0, 2, wave_atom);
    {   // Decision 8 (owner, 2026-10-15), FFmpeg's rule: version 1 in an stsd of version 0 has the 16 extra bytes in an ISO file too (an Info)
        const auto w = walk(mb::cat({iso_ftyp(), movie_with_entries(mb::hdlr_iso("soun"), {e})}));
        const Mp4Box& entry = at(w.boxes, {1, 0, 0, 2, 2, 0, 0});
        REQUIRE(entry.container);
        REQUIRE_FALSE(entry.children.empty());
        CHECK(entry.children[0].type == mp4_type("wave"));
        CHECK(entry.qt_entry_version == 1);
        Diagnostics d;
        ag4::box_diagnostics(w.boxes, "", d);
        CHECK(has_diag(d, Severity::Info, "in the QuickTime layout (as FFmpeg)"));
    }
    // In an stsd of version 1 (ISO's AudioSampleEntryV1) the entry has the ISO layout: the 16 extra bytes are read as the start of a box.
    Bytes iso_file = mb::cat({iso_ftyp(), movie_with_entries(mb::hdlr_iso("soun"), {e})});
    iso_file[pos_of(iso_file, mb::text("stsd")) + 4] = std::byte{1};
    const auto w = walk(iso_file);
    const Mp4Box& entry = at(w.boxes, {1, 0, 0, 2, 2, 0, 0});
    REQUIRE(entry.container);
    REQUIRE_FALSE(entry.children.empty());
    CHECK(entry.qt_entry_version == 0);
    CHECK(entry.children[0].state == Understanding::Damaged);   // samples_per_packet 1024 as a box size, past the entry
    CHECK(entry.children[0].problem == Mp4Problem::PastFile);   // 1024 is more than this small file holds
    // Without ftyp the caller says what the file is.
    const Bytes f = movie_with_entries(mb::hdlr_qt("soun"), {e});
    const ag4::MemorySource src(f);
    ag4::Limits limits;
    ag4::Budget budget(limits);
    ag4::Mp4WalkContext ctx;
    ctx.quicktime = true;
    const auto q = ag4::walk_boxes(src, {0, f.size()}, 0, 0, limits, budget, ctx);
    CHECK(at(q.boxes, {0, 0, 0, 2, 2, 0, 0}).children[0].type == mp4_type("wave"));
}

TEST_CASE("mp4 walk: a QuickTime sound description with an impossible structure is reported", "[mp4]") {
    const auto entry_of = [](const Bytes& e) {
        const Bytes f = mb::cat({qt_ftyp(), movie_with_entries(mb::hdlr_qt("soun"), {e})});
        const auto w = walk(f);
        return at(w.boxes, {1, 0, 0, 2, 2, 0, 0});
    };
    SECTION("version 1 shorter than 44 bytes") {
        Bytes e = mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::zeros(8));   // 36 bytes of fixed part and 8 more
        e[8 + 8 + 1] = std::byte{1};                                                         // the version u16 at payload offset 8
        const Mp4Box b = entry_of(e);
        CHECK(b.problem == Mp4Problem::ShortBody);
        CHECK(b.state == Understanding::Damaged);
    }
    SECTION("version 2 with sizeOfStructOnly below 72") {
        Bytes e = mb::qt_audio_entry_v2("lpcm", 48000.0, 2, 16, 0xC, 4, 1);
        e[8 + 28 + 3] = std::byte{50};
        CHECK(entry_of(e).problem == Mp4Problem::ShortBody);
    }
    SECTION("version 2 with sizeOfStructOnly past the entry") {
        Bytes e = mb::qt_audio_entry_v2("lpcm", 48000.0, 2, 16, 0xC, 4, 1);
        e[8 + 28 + 3] = std::byte{200};
        CHECK(entry_of(e).problem == Mp4Problem::ShortBody);
    }
    SECTION("version 3") {
        Bytes e = mb::audio_entry("mp4a", 2, 16, mb::rate_16_16(44100), mb::box("esds", mb::zeros(6)));
        e[8 + 8 + 1] = std::byte{3};
        const Mp4Box b = entry_of(e);
        CHECK(b.problem == Mp4Problem::EntryVersion);
        CHECK(b.state == Understanding::Opaque);
        CHECK_FALSE(b.container);
    }
}

TEST_CASE("mp4 walk: meta in the ISO form has version and flags in front of hdlr", "[mp4]") {
    const Bytes meta = mb::itunes_meta({mb::text_item(mb::cc("nam"), "Title")}).bytes;
    const Bytes f = mb::box("moov", mb::box("udta", meta));
    const auto w = walk(f);
    const Mp4Box& m = at(w.boxes, {0, 0, 0});
    REQUIRE(m.type == mp4_type("meta"));
    CHECK(m.meta_form == ag4::MetaForm::Iso);
    CHECK(m.container);
    CHECK(m.body.offset == m.payload.offset + 4);
    REQUIRE(m.children.size() == 2);
    CHECK(m.children[0].type == mp4_type("hdlr"));
    CHECK(m.children[0].range.offset == m.payload.offset + 4);
    CHECK(m.children[1].type == mp4_type("ilst"));
    // ilst: the item is a container with its data atom.
    const Mp4Box& item = m.children[1].children[0];
    CHECK(item.type == mp4_type("\xA9nam"));
    CHECK(item.container);
    CHECK(item.state == Understanding::Understood);
    REQUIRE(item.children.size() == 1);
    CHECK(item.children[0].type == mp4_type("data"));
    CHECK(item.children[0].state == Understanding::Understood);
}

TEST_CASE("mp4 walk: meta in the QuickTime form starts with hdlr and has no version and flags", "[mp4]") {
    const mb::Part meta = mb::mdta_meta({{"mdta", "com.apple.quicktime.title"}}, {mb::mdta_text(1, "com.apple.quicktime.title", "Hello")});
    const auto w = walk(mb::box("moov", meta.bytes));
    const Mp4Box& m = at(w.boxes, {0, 0});
    CHECK(m.meta_form == ag4::MetaForm::QuickTime);
    CHECK(m.container);
    CHECK(m.body.offset == m.payload.offset);
    REQUIRE(m.children.size() == 3);
    CHECK(m.children[0].type == mp4_type("hdlr"));
    CHECK(m.children[1].type == mp4_type("keys"));
    CHECK(m.children[2].type == mp4_type("ilst"));
    // The item of an mdta ilst is typed by the index of its key.
    const Mp4Box& item = m.children[2].children[0];
    CHECK(item.type == 1);
    CHECK(item.container);
    CHECK(item.children[0].type == mp4_type("data"));
    CHECK(ag4::mp4_layout_node(item).name == "0x00000001");
}

TEST_CASE("mp4 walk: the meta form follows the position of hdlr, not the kind of metadata", "[mp4]") {
    const mb::Part iso_mdta = mb::mdta_meta({{"mdta", "com.apple.quicktime.title"}}, {mb::mdta_text(1, "com.apple.quicktime.title", "Hello")}, true);
    CHECK(at(walk(mb::box("moov", iso_mdta.bytes)).boxes, {0, 0}).meta_form == ag4::MetaForm::Iso);
    const Bytes qt_itunes = mb::itunes_meta({mb::text_item(mb::cc("nam"), "T")}, 0, false).bytes;
    CHECK(at(walk(mb::box("moov", qt_itunes)).boxes, {0, 0}).meta_form == ag4::MetaForm::QuickTime);
    // The ID32 meta of 3GPP is an ISO full box.
    const mb::Part id32 = mb::id32_meta({});
    CHECK(at(walk(mb::box("moov", id32.bytes)).boxes, {0, 0}).meta_form == ag4::MetaForm::Iso);
}

// Decision 7 (owner, 2026-10-15; corpus bytewise_meta_hdlr_last, _meta_no_hdlr, _meta_qt_form_no_hdlr were not read before)
TEST_CASE("mp4 walk: a meta without hdlr in either place takes the form in which its children fill it, if exactly one does", "[mp4]") {
    const auto info_of = [](const ag4::Mp4Walk& w) {
        Diagnostics d;
        ag4::box_diagnostics(w.boxes, "", d);
        return d;
    };
    SECTION("QuickTime shape without hdlr") {
        const auto w = walk(mb::box("meta", mb::cat({mb::box("free"), mb::box("free")})));
        CHECK(w.boxes[0].problem == Mp4Problem::None);
        CHECK(w.boxes[0].container);
        CHECK(w.boxes[0].meta_form == ag4::MetaForm::QuickTime);
        CHECK(w.boxes[0].meta_form_by_fit);
        CHECK(w.boxes[0].children.size() == 2);
        CHECK(has_diag(info_of(w), Severity::Info, "fill the box only without version and flags"));
    }
    SECTION("ISO shape without hdlr") {
        const auto w = walk(mb::full_box("meta", 0, 0, mb::box("free")));
        CHECK(w.boxes[0].problem == Mp4Problem::None);
        CHECK(w.boxes[0].meta_form == ag4::MetaForm::Iso);
        CHECK(w.boxes[0].body.offset == w.boxes[0].payload.offset + 4);
        CHECK(has_diag(info_of(w), Severity::Info, "fill the box only behind version and flags"));
    }
    SECTION("ISO shape with a version other than 0 and hdlr") {
        const auto w = walk(mb::full_box("meta", 1, 0, mb::hdlr_meta("mdir")));
        CHECK(w.boxes[0].meta_form == ag4::MetaForm::Iso);
        REQUIRE(w.boxes[0].children.size() == 1);
        CHECK(w.boxes[0].children[0].type == mp4_type("hdlr"));
    }
    SECTION("hdlr behind the item list") {
        const Bytes ilst = mb::box("ilst", mb::text_item(mb::cc("nam"), "T").bytes);
        const auto w = walk(mb::full_box("meta", 0, 0, mb::cat({ilst, mb::hdlr_meta("mdir")})));
        CHECK(w.boxes[0].meta_form == ag4::MetaForm::Iso);
        REQUIRE(w.boxes[0].children.size() == 2);
        CHECK(w.boxes[0].children[1].type == mp4_type("hdlr"));
    }
    SECTION("neither form: opaque and reported") {
        const auto w = walk(mb::box("meta", mb::text("not boxes at all")));
        CHECK(w.boxes[0].problem == Mp4Problem::MetaForm);
        CHECK(w.boxes[0].state == Understanding::Opaque);
        CHECK_FALSE(w.boxes[0].container);
        CHECK(w.boxes[0].meta_form == ag4::MetaForm::None);
    }
    SECTION("both forms: opaque and reported") {
        // without version and flags: one box of 16 bytes (type 0x0000000C); behind them: one box of 12 bytes ('free')
        const auto w = walk(mb::box("meta", mb::cat({mb::u32(16), mb::u32(12), mb::text("free"), mb::u32(0)})));
        CHECK(w.boxes[0].problem == Mp4Problem::MetaForm);
        CHECK_FALSE(w.boxes[0].container);
    }
}

TEST_CASE("mp4 walk: an empty meta is not a problem", "[mp4]") {
    for (const Bytes& f : {mb::box("meta"), mb::full_box("meta", 0, 0)}) {
        const auto w = walk(f);
        REQUIRE(w.boxes.size() == 1);
        CHECK(w.boxes[0].problem == Mp4Problem::None);
        CHECK(w.boxes[0].state == Understanding::Understood);
        CHECK(w.boxes[0].children.empty());
    }
}

TEST_CASE("mp4 walk: free space in an ilst is a leaf, every other child an item", "[mp4]") {
    const Bytes ilst = mb::box("ilst", mb::cat({mb::box("free", mb::zeros(4)), mb::box("zzzz", mb::box("data", mb::zeros(8)))}));
    const auto w = walk(ilst);
    const auto& kids = w.boxes[0].children;
    REQUIRE(kids.size() == 2);
    CHECK_FALSE(kids[0].container);
    CHECK(kids[0].state == Understanding::Understood);
    CHECK(kids[1].container);   // an unknown item type is still an item
    CHECK(kids[1].children.size() == 1);
}

TEST_CASE("mp4 walk: the nesting limit stops a chain of containers", "[mp4]") {
    const Bytes f = mb::box("moov", mb::box("trak", mb::box("mdia", mb::box("minf", mb::box("free")))));   // the walks are at depth 0 to 4
    ag4::Limits limits;
    limits.max_nesting_depth = 5;
    CHECK_NOTHROW(walk(f, limits));
    limits.max_nesting_depth = 4;
    CHECK(status_of([&] { walk(f, limits); }) == AG4_LIMIT_EXCEEDED);
    limits.max_nesting_depth = 1;
    CHECK(status_of([&] { walk(f, limits); }) == AG4_LIMIT_EXCEEDED);
    // A hostile chain with the default limit.
    Bytes deep = mb::box("free");
    for (int i = 0; i < 1000; ++i) deep = mb::box("trak", deep);
    CHECK(status_of([&] { walk(deep); }) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("mp4 walk: an empty container does not need a deeper level", "[mp4]") {
    ag4::Limits limits;
    limits.max_nesting_depth = 1;
    const auto w = walk(mb::cat({mb::box("moov"), mb::box("mdat")}), limits);
    CHECK(w.boxes.size() == 2);
}

TEST_CASE("mp4 walk: every box header is charged to the scan budget", "[mp4]") {
    Bytes f;
    for (int i = 0; i < 4; ++i) mb::append(f, mb::box("free"));
    ag4::Limits limits;
    limits.max_scan_bytes_per_analysis = 32;   // 4 headers of 8 bytes
    CHECK_NOTHROW(walk(f, limits));
    limits.max_scan_bytes_per_analysis = 31;
    CHECK(status_of([&] { walk(f, limits); }) == AG4_WORK_BUDGET_EXCEEDED);
    // The budget is shared with the walks below: 2 boxes, one of them with 2 children.
    const Bytes g = mb::cat({mb::box("moov", mb::cat({mb::box("free"), mb::box("free")})), mb::box("free")});
    limits.max_scan_bytes_per_analysis = 31;
    CHECK(status_of([&] { walk(g, limits); }) == AG4_WORK_BUDGET_EXCEEDED);
    limits.max_scan_bytes_per_analysis = 32;
    CHECK_NOTHROW(walk(g, limits));
}

TEST_CASE("mp4 walk: many small boxes are read in windows, not one read each", "[mp4]") {
    Bytes f;
    for (int i = 0; i < 3000; ++i) mb::append(f, mb::box("free"));
    const ag4::MemorySource inner(f);
    const ag4::CountingSource src(inner);
    ag4::Limits limits;
    ag4::Budget budget(limits);
    const auto w = ag4::walk_boxes(src, {0, f.size()}, 0, 0, limits, budget);
    REQUIRE(w.boxes.size() == 3000);
    CHECK(w.boxes[2999].range.offset == 2999 * 8);
    CHECK(src.calls() <= 8);   // 24000 bytes in windows of 4096
}

TEST_CASE("mp4 walk: a range can be walked on its own, with the box it belongs to as parent", "[mp4]") {
    const Bytes moov = mb::box("moov", mb::cat({mb::box("mvhd", mb::zeros(8)), mb::box_to_end("trak", mb::zeros(4))}));
    const ag4::MemorySource src(moov);
    ag4::Limits limits;
    ag4::Budget budget(limits);
    const ag4::ByteRange body{8, moov.size() - 8};
    const auto nested = ag4::walk_boxes(src, body, mp4_type("moov"), 1, limits, budget);
    REQUIRE(nested.boxes.size() == 2);
    CHECK(nested.boxes[1].problem == Mp4Problem::SizeZeroNested);
    // At depth 0 the same bytes are a top-level walk, where size 0 is legal.
    ag4::Budget budget2(limits);
    const auto top = ag4::walk_boxes(src, body, 0, 0, limits, budget2);
    REQUIRE(top.boxes.size() == 2);
    CHECK(top.boxes[1].problem == Mp4Problem::None);
    CHECK(top.boxes[1].to_end);
}

TEST_CASE("mp4 walk: a range past the file is limited to the file, an empty or outside range gives nothing", "[mp4]") {
    const Bytes f = mb::cat({mb::box("free"), mb::box("free")});
    const ag4::MemorySource src(f);
    ag4::Limits limits;
    ag4::Budget budget(limits);
    const auto a = ag4::walk_boxes(src, {0, 1000}, 0, 0, limits, budget);
    CHECK(a.boxes.size() == 2);
    CHECK(a.end == 16);
    CHECK_FALSE(a.stopped_early);
    const auto b = ag4::walk_boxes(src, {16, 10}, 0, 0, limits, budget);
    CHECK(b.boxes.empty());
    CHECK(b.end == 16);
    const auto c = ag4::walk_boxes(src, {5000, 10}, 0, 0, limits, budget);
    CHECK(c.boxes.empty());
    const auto d = ag4::walk_boxes(src, {UINT64_MAX - 2, 10}, 0, 0, limits, budget);   // offset + length overflows
    CHECK(d.boxes.empty());
    const auto e = ag4::walk_boxes(src, {8, UINT64_MAX}, 0, 0, limits, budget);
    CHECK(e.boxes.size() == 1);
}

TEST_CASE("mp4 brands: QuickTime is the major or a compatible brand", "[mp4]") {
    const auto is_qt = [](const Bytes& ftyp) {
        const ag4::MemorySource src(ftyp);
        ag4::Limits limits;
        ag4::Budget budget(limits);
        const auto w = ag4::walk_boxes(src, {0, ftyp.size()}, 0, 0, limits, budget);
        REQUIRE(w.boxes.size() == 1);
        return ag4::mp4_is_quicktime(src, w.boxes[0]);
    };
    CHECK(is_qt(mb::ftyp("qt  ", 0, {})));
    CHECK(is_qt(mb::ftyp("isom", 0, {"isom", "qt  "})));
    CHECK(is_qt(mb::ftyp("isom", 0, {"qt  "})));   // the first compatible brand
    CHECK_FALSE(is_qt(mb::ftyp("M4A ", 0, {"M4A ", "mp42", "isom"})));
    CHECK_FALSE(is_qt(mb::ftyp("isom", 0x71742020, {"isom"})));   // the minor version is not a brand
    CHECK_FALSE(is_qt(mb::ftyp("3gp5", 0, {})));
}

TEST_CASE("mp4 find: the first and all boxes of a type, damaged ones left out", "[mp4]") {
    const Bytes f = mb::box("moov", mb::cat({mb::box("trak", mb::box("free")), mb::box("free"), mb::box("trak", mb::box("free")), mb::u32(500), mb::text("trak"), mb::zeros(4)}));
    const auto w = walk(f);
    const auto& kids = w.boxes[0].children;
    REQUIRE(kids.size() == 4);
    CHECK(ag4::find_box(kids, mp4_type("trak")) == &kids[0]);
    CHECK(ag4::find_box(kids, mp4_type("mdia")) == nullptr);
    const auto all = ag4::find_boxes(kids, mp4_type("trak"));
    REQUIRE(all.size() == 2);   // the third is the damaged one
    CHECK(all[0] == &kids[0]);
    CHECK(all[1] == &kids[2]);
}

TEST_CASE("mp4 layout: the nodes account for every byte, headers as children of containers", "[mp4]") {
    const Bytes udta = mb::box("udta", mb::cat({mb::box(mb::cc("nam"), mb::zeros(8)), mb::zeros(4)}));
    const Bytes moov = mb::box("moov", mb::cat({mb::box("mvhd", mb::zeros(20)), udta}));
    const Bytes f = mb::cat({iso_ftyp(), moov, mb::box("mdat", mb::zeros(30)), mb::box("free")});
    const auto w = walk(f);
    ag4::LayoutNode root{"file", {0, f.size()}, Understanding::Understood, ag4::mp4_layout_nodes(w.boxes)};
    CHECK(ag4::layout_is_consistent(root, f.size()));
    CHECK(ag4::layout_covered_bytes(root) == f.size());
    REQUIRE(root.children.size() == 4);
    CHECK(root.children[0].name == "ftyp");
    CHECK(root.children[1].name == "moov");
    const auto& m = root.children[1];
    REQUIRE(m.children.size() == 3);
    CHECK(m.children[0].name == "header");
    CHECK(m.children[0].range.offset == iso_ftyp().size());
    CHECK(m.children[0].range.length == 8);
    CHECK(m.children[1].name == "mvhd");
    CHECK(m.children[2].name == "udta");
    const auto& u = m.children[2];
    REQUIRE(u.children.size() == 3);
    CHECK(u.children[1].name == "\xC2\xA9nam");
    CHECK(u.children[2].name == "trailing bytes");
    CHECK(u.children[2].state == Understanding::Opaque);
    CHECK(root.children[3].children.empty());   // a leaf has no children
}

TEST_CASE("mp4 layout: a file with damaged boxes is still accounted for completely", "[mp4]") {
    const Bytes bad = mb::cat({mb::u32(100), mb::text("trak"), mb::zeros(10)});
    const Bytes f = mb::cat({mb::box("moov", mb::cat({mb::box("mvhd", mb::zeros(20)), bad})), mb::u32(2), mb::text("free"), mb::zeros(5)});
    const auto w = walk(f);
    ag4::LayoutNode root{"file", {0, f.size()}, Understanding::Understood, ag4::mp4_layout_nodes(w.boxes)};
    CHECK(ag4::layout_is_consistent(root, f.size()));
    CHECK(ag4::layout_covered_bytes(root) == f.size());
    CHECK(root.children.back().state == Understanding::Damaged);
}

TEST_CASE("mp4 diagnostics: one per problem, with the position and the path", "[mp4]") {
    const Bytes bad = mb::cat({mb::u32(100), mb::text("trak"), mb::zeros(10)});
    const Bytes udta = mb::box("udta", mb::cat({mb::box("free"), mb::zeros(4)}));
    const Bytes moov = mb::box("moov", mb::cat({udta, bad}));
    const Bytes f = mb::cat({moov, mb::u32(1000), mb::text("mdat"), mb::zeros(8)});
    const auto w = walk(f);
    ag4::Diagnostics d;
    ag4::box_diagnostics(w.boxes, "", d);
    REQUIRE(d.entries().size() == 3);
    CHECK(d.entries()[0].severity == ag4::Severity::Info);
    CHECK(d.entries()[0].structure_path == "moov/udta/trailing bytes");
    CHECK(d.entries()[0].position == 8 + 8 + 8);
    CHECK(d.entries()[1].severity == ag4::Severity::Warning);
    CHECK(d.entries()[1].structure_path == "moov/trak");
    CHECK(d.entries()[1].position == 8 + udta.size());
    CHECK(d.entries()[1].text.find("100") != std::string::npos);
    CHECK(d.entries()[2].structure_path == "mdat");
    CHECK(d.entries()[2].position == moov.size());
    CHECK(d.entries()[2].text.find("1000") != std::string::npos);
}

TEST_CASE("mp4 diagnostics: the path names every box above, also below a parent path and between boxes without a problem", "[mp4]") {
    const Bytes tail = mb::box("minf", mb::cat({mb::box("free"), mb::zeros(4)}));
    const Bytes mdia = mb::box("mdia", mb::cat({mb::box("free"), tail, mb::box("free")}));
    const Bytes trak = mb::box("trak", mb::cat({mdia, mb::zeros(5)}));
    const Bytes f = mb::cat({mb::box("moov", mb::cat({mb::box("trak", mb::box("free")), trak, trak})), mb::box("free")});
    const auto w = walk(f);
    for (const std::string parent : {"", "above"}) {
        ag4::Diagnostics d;
        ag4::box_diagnostics(w.boxes, parent, d);
        std::vector<std::string> paths;
        for (const ag4::Diagnostic& e : d.entries()) paths.push_back(e.structure_path);
        const std::string p = parent.empty() ? "" : parent + "/";
        CHECK(paths == std::vector<std::string>{p + "moov/trak/mdia/minf/trailing bytes", p + "moov/trak/trailing bytes", p + "moov/trak/mdia/minf/trailing bytes", p + "moov/trak/trailing bytes"});
    }
}

TEST_CASE("mp4 walk: a source that is shorter than it said does not crash the walk", "[mp4]") {
    // A source whose size() promises more than read_at() delivers.
    class Liar final : public ag4::ByteSource {
    public:
        explicit Liar(Bytes b) : b_(std::move(b)) {}
        uint64_t size() const override { return b_.size() + 100; }
        size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
            if (offset >= b_.size()) return 0;
            const size_t n = std::min<size_t>(dst.size(), static_cast<size_t>(b_.size() - offset));
            std::copy_n(b_.begin() + static_cast<std::ptrdiff_t>(offset), n, dst.begin());
            return n;
        }

    private:
        Bytes b_;
    };
    const Liar src(mb::box("free"));
    ag4::Limits limits;
    ag4::Budget budget(limits);
    const auto w = ag4::walk_boxes(src, {0, src.size()}, 0, 0, limits, budget);
    REQUIRE(w.boxes.size() == 2);
    CHECK(w.boxes[1].problem == Mp4Problem::TruncatedHeader);   // 100 bytes that cannot be read
}

TEST_CASE("mp4 walk: every box kept is charged to the memory budget, up to MaxMemoryPerHandle exactly", "[mp4]") {
    // 100 free boxes, a moov with two children (3 boxes) and 4 trailing bytes (a box of their own): 104 boxes
    Bytes f;
    for (int i = 0; i < 100; ++i) mb::append(f, mb::box("free"));
    mb::append(f, mb::box("moov", mb::cat({mb::box("free"), mb::box("free")})));
    mb::append(f, mb::zeros(4));
    const uint64_t charge = 104 * ag4::memory_bytes<Mp4Box>();
    const ag4::MemorySource src(f);
    ag4::Limits limits;
    limits.max_memory_per_handle = charge;
    ag4::Budget budget(limits);
    const ag4::Mp4Walk w = ag4::walk_boxes(src, {0, f.size()}, 0, 0, limits, budget);
    CHECK(w.boxes.size() == 102);
    CHECK(budget.memory.used() == charge);
    limits.max_memory_per_handle = charge - 1;
    CHECK(status_of([&] { (void)walk(f, limits); }) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("mp4 layout: the memory estimate of the layout nodes", "[mp4]") {
    // free, moov {header, free, uuid}: 5 nodes; the names "free" "moov" "header" "free" and the 41 characters of the uuid name
    Bytes uuid = mb::text("uuid");
    mb::append(uuid, mb::zeros(16));
    const Bytes f = mb::cat({mb::box("free"), mb::box("moov", mb::cat({mb::box("free"), mb::cat({mb::u32(24), uuid})}))});
    const ag4::Mp4Walk w = walk(f);
    REQUIRE(ag4::mp4_layout_nodes(w.boxes)[1].children.size() == 3);
    CHECK(ag4::mp4_layout_nodes(w.boxes)[1].children[2].name.size() == 41);
    CHECK(ag4::mp4_layout_memory(w.boxes) == 5 * ag4::memory_bytes<ag4::LayoutNode>() + 4 + 4 + 6 + 4 + 41);
}
