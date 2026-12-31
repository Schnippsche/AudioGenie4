// SPDX-License-Identifier: LGPL-2.1-or-later
// The tag codecs of RIFF and AIFF: LIST/INFO and CSET, the AIFF text chunks, bext, cart and DISP.  The inputs are built by the builder from the
// documents (riffmci: INFO/CSET; RIFFNEW: DISP; EBU Tech 3285: bext; AES46: cart; AIFF 1.3: text chunks and COMT); the expected values come from
// the builder's parameters, never from the code under test.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/limits.hpp"
#include "formats/riff.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/riff_builder.hpp"
#include "tags/riff_bwf.hpp"
#include "tags/riff_info.hpp"
#include "text/encoding.hpp"

#include <string>

namespace rb = testsupport::riffb;
using namespace ag4;

namespace {

const Item* find(const TagInstance& t, const char* key) {
    for (const Item& i : t.items)
        if (i.key == key) return &i;
    return nullptr;
}

const Item& need(const TagInstance& t, const char* key) {
    const Item* i = find(t, key);
    REQUIRE(i != nullptr);
    return *i;
}

// every item lies inside the range of its tag
void inside(const TagInstance& t) {
    for (const Item& i : t.items) {
        CHECK(i.raw.offset >= t.range.offset);
        CHECK(i.raw.end() <= t.range.end());
        if (i.payload) {
            CHECK(i.payload->offset >= t.range.offset);
            CHECK(i.payload->end() <= t.range.end());
        }
    }
}

bool has_warning(const Diagnostics& d, const std::string& needle = {}) {
    for (const Diagnostic& e : d.entries())
        if (e.severity == Severity::Warning && e.text.find(needle) != std::string::npos) return true;
    return false;
}

// The LIST chunk that the builder put at `at` as a RiffChunk (header 8 bytes, payload as built).
RiffChunk list_at(const rb::Chunk& built, uint64_t at) {
    RiffChunk c;
    c.id = {'L', 'I', 'S', 'T'};
    c.header = {at, 8};
    c.payload = {at + 8, built.payload.size()};
    c.declared = built.payload.size();
    return c;
}

constexpr uint64_t kListAt = 12 + 8 + 16;   // behind the form header and a 16-byte fmt chunk

struct InfoCase {
    rb::Bytes file;
    RiffChunk list;
};

InfoCase info_file(const rb::Chunk& list) {
    InfoCase c;
    c.file = rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), list});
    c.list = list_at(list, kListAt);
    return c;
}

TagInstance read_info(const InfoCase& c, Encoding e, Diagnostics& d, const Limits& l = Limits::defaults()) {
    const MemorySource src(c.file);
    ag4::Budget budget(l);
    return read_riff_info(src, c.list, ChunkOrder::Little, e, l, budget, d);
}

std::string utf8(const char* s) { return s; }

}  // namespace

TEST_CASE("code_page_encoding: the table of Decision 4", "[riff_tags]") {
    CHECK(code_page_encoding(0) == Encoding::Latin1);
    CHECK(code_page_encoding(28591) == Encoding::Latin1);
    CHECK(code_page_encoding(1252) == Encoding::Windows1252);
    CHECK(code_page_encoding(65001) == Encoding::Utf8);
    for (unsigned cp : {437u, 850u, 1250u, 1251u, 28592u, 932u, 65000u, 1u})
        CHECK_FALSE(code_page_encoding(static_cast<uint16_t>(cp)).has_value());
}

TEST_CASE("info_encoding: no CSET, a known and an unknown code page", "[riff_tags]") {
    Diagnostics d;
    CHECK(info_encoding(std::nullopt, 0, d) == Encoding::Fallback);   // none declared
    CHECK(info_encoding(uint16_t{0}, 0, d) == Encoding::Latin1);
    CHECK(info_encoding(uint16_t{1252}, 0, d) == Encoding::Windows1252);
    CHECK(info_encoding(uint16_t{65001}, 0, d) == Encoding::Utf8);
    CHECK(d.entries().empty());
    CHECK(info_encoding(uint16_t{437}, 99, d) == Encoding::Latin1);
    REQUIRE(d.entries().size() == 1);
    CHECK(d.entries()[0].severity == Severity::Warning);
    CHECK(d.entries()[0].position == 99);
    CHECK(d.entries()[0].text.find("437") != std::string::npos);
}

TEST_CASE("riff info: INAM, IART, ICMT with an odd value and its pad byte", "[riff_tags]") {
    // INAM "Title\0" = 6 bytes, chunk 14; IART "Ab\0" = 3 bytes, chunk 11 + pad; ICMT "odd\0" = 4 bytes
    const InfoCase c = info_file(rb::list("INFO", {rb::zstr("INAM", "Title"), rb::zstr("IART", "Ab"), rb::zstr("ICMT", "odd")}));
    Diagnostics d;
    const TagInstance t = read_info(c, Encoding::Latin1, d);
    CHECK(t.type == TagType::RiffInfo);
    CHECK(t.position == TagPosition::Inside);
    CHECK(t.range.offset == kListAt);
    CHECK(t.range.length == 8 + c.list.payload.length);
    CHECK_FALSE(t.damaged);
    REQUIRE(t.items.size() == 3);
    CHECK(t.items[0].key == "INAM");
    CHECK(t.items[0].kind == ItemKind::Text);
    CHECK(t.items[0].texts == std::vector<std::string>{"Title"});
    CHECK(t.items[0].raw.offset == kListAt + 12);
    CHECK(t.items[0].raw.length == 14);
    CHECK(t.items[1].key == "IART");
    CHECK(t.items[1].texts == std::vector<std::string>{"Ab"});
    CHECK(t.items[1].raw.offset == kListAt + 12 + 14);
    CHECK(t.items[1].raw.length == 11);   // without the pad byte
    CHECK(t.items[2].key == "ICMT");
    CHECK(t.items[2].texts == std::vector<std::string>{"odd"});
    CHECK(t.items[2].raw.offset == kListAt + 12 + 14 + 12);
    CHECK(t.items[2].raw.length == 12);
    CHECK(t.items[2].encoding == Encoding::Latin1);
    CHECK(d.entries().empty());
    inside(t);
}

TEST_CASE("riff info: the value ends at the first NUL", "[riff_tags]") {
    const InfoCase c = info_file(rb::list("INFO", {rb::zstr("INAM", std::string("ab\0cd", 5))}));
    Diagnostics d;
    const TagInstance t = read_info(c, Encoding::Latin1, d);
    REQUIRE(t.items.size() == 1);
    CHECK(t.items[0].texts == std::vector<std::string>{"ab"});
    CHECK(t.items[0].raw.length == 8 + 6);   // the item is the whole subchunk
}

TEST_CASE("riff info: an empty value is an item with the empty text", "[riff_tags]") {
    const InfoCase c = info_file(rb::list("INFO", {rb::zstr("INAM", ""), rb::zstr("IART", "x")}));
    Diagnostics d;
    const TagInstance t = read_info(c, Encoding::Latin1, d);
    REQUIRE(t.items.size() == 2);
    CHECK(t.items[0].key == "INAM");
    CHECK(t.items[0].texts == std::vector<std::string>{""});
    CHECK(t.items[0].raw.length == 8 + 1);
    CHECK(t.items[1].texts == std::vector<std::string>{"x"});
    CHECK_FALSE(t.damaged);
}

TEST_CASE("riff info: a value without NUL is read up to the end of the chunk (a deviation, no failure)", "[riff_tags]") {
    rb::Chunk raw{"INAM", {}, {}};
    for (char ch : std::string("Hello")) raw.payload.push_back(static_cast<std::byte>(ch));
    const InfoCase c = info_file(rb::list("INFO", {raw, rb::zstr("IART", "next")}));
    Diagnostics d;
    const TagInstance t = read_info(c, Encoding::Latin1, d);
    REQUIRE(t.items.size() == 2);
    CHECK(t.items[0].texts == std::vector<std::string>{"Hello"});
    CHECK(t.items[0].raw.length == 8 + 5);
    CHECK(t.items[1].texts == std::vector<std::string>{"next"});   // the pad byte was skipped
    CHECK_FALSE(t.damaged);
}

TEST_CASE("riff info: the text encodings", "[riff_tags]") {
    {   // "Mueller" with u-umlaut 0xFC in ISO 8859-1
        const InfoCase c = info_file(rb::list("INFO", {rb::zstr("IART", "M\xFC" "ller")}));
        Diagnostics d;
        const TagInstance t = read_info(c, Encoding::Latin1, d);
        REQUIRE(t.items.size() == 1);
        CHECK(t.items[0].texts[0] == utf8("M\xC3\xBC" "ller"));
        CHECK(t.items[0].encoding == Encoding::Latin1);
    }
    {   // 0x80: U+0080 in ISO 8859-1, the euro sign in Windows-1252 (CSET 1252)
        const InfoCase c = info_file(rb::list("INFO", {rb::zstr("ICMT", "\x80")}));
        Diagnostics d;
        CHECK(read_info(c, Encoding::Latin1, d).items.at(0).texts.at(0) == utf8("\xC2\x80"));
        const TagInstance t = read_info(c, info_encoding(uint16_t{1252}, 0, d), d);   // CSET 1252
        CHECK(t.items.at(0).texts.at(0) == utf8("\xE2\x82\xAC"));
        CHECK(t.items.at(0).encoding == Encoding::Windows1252);
    }
    {   // UTF-8 with CSET 65001
        const InfoCase c = info_file(rb::list("INFO", {rb::zstr("IART", "M\xC3\xBC" "ller")}));
        Diagnostics d;
        const TagInstance t = read_info(c, Encoding::Utf8, d);
        CHECK(t.items.at(0).texts.at(0) == utf8("M\xC3\xBC" "ller"));
        CHECK(t.items.at(0).encoding == Encoding::Utf8);
    }
    {   // CSET 437: ISO 8859-1 and a diagnostic that names the code page
        Diagnostics d;
        const Encoding e = info_encoding(uint16_t{437}, 0, d);
        const InfoCase c = info_file(rb::list("INFO", {rb::zstr("IART", "M\xFC" "ller")}));
        CHECK(read_info(c, e, d).items.at(0).texts.at(0) == utf8("M\xC3\xBC" "ller"));
        CHECK(has_warning(d, "437"));
    }
}

TEST_CASE("riff info: a subchunk past the list is clamped and the tag is damaged", "[riff_tags]") {
    rb::Chunk big = rb::zstr("IART", "abc");
    big.declared_size = 100;
    const InfoCase c = info_file(rb::list("INFO", {rb::zstr("INAM", "ok"), big}));
    Diagnostics d;
    const TagInstance t = read_info(c, Encoding::Latin1, d);
    REQUIRE(t.items.size() == 2);
    CHECK(t.items[0].texts == std::vector<std::string>{"ok"});
    CHECK(t.items[1].key == "IART");
    CHECK(t.items[1].texts == std::vector<std::string>{"abc"});
    CHECK(t.items[1].raw.end() == c.list.payload.end());   // clamped to the end of the list
    CHECK(t.damaged);
    CHECK(has_warning(d));
    inside(t);
}

TEST_CASE("riff info: bytes behind the last subchunk that are no chunk keep the items and damage the tag", "[riff_tags]") {
    rb::Chunk l = rb::list("INFO", {rb::zstr("INAM", "ok")});
    for (int i = 0; i < 3; ++i) l.payload.push_back(std::byte{'x'});
    const InfoCase c = info_file(l);
    Diagnostics d;
    const TagInstance t = read_info(c, Encoding::Latin1, d);
    REQUIRE(t.items.size() == 1);
    CHECK(t.damaged);
    CHECK(has_warning(d));
}

TEST_CASE("riff info: an INFO list without subchunks is an empty tag; too many subchunks fail", "[riff_tags]") {
    {
        const InfoCase c = info_file(rb::list("INFO", {}));
        Diagnostics d;
        const TagInstance t = read_info(c, Encoding::Latin1, d);
        CHECK(t.items.empty());
        CHECK_FALSE(t.damaged);
    }
    const InfoCase c = info_file(rb::list("INFO", {rb::zstr("INAM", "a"), rb::zstr("IART", "b"), rb::zstr("ICMT", "c")}));
    Diagnostics d;
    Limits l;
    l.max_items_per_tag = 2;
    try {
        read_info(c, Encoding::Latin1, d, l);
        FAIL("expected Failure");
    } catch (const Failure& e) {
        CHECK(e.status() == AG4_LIMIT_EXCEEDED);
    }
}

// ---- AIFF text

namespace {

struct AiffCase {
    rb::Bytes file;
    std::vector<RiffChunk> chunks;   // all chunks of the form behind the header
};

AiffCase aiff_file(const std::vector<rb::Chunk>& cs) {
    AiffCase a;
    a.file = rb::file(rb::Form::Aiff, cs);
    uint64_t at = 12;
    for (const rb::Chunk& c : cs) {
        RiffChunk r;
        r.id = {c.id[0], c.id[1], c.id[2], c.id[3]};
        r.header = {at, 8};
        r.payload = {at + 8, c.payload.size()};
        r.declared = c.payload.size();
        a.chunks.push_back(r);
        at += 8 + c.payload.size() + (c.payload.size() % 2);
    }
    return a;
}

TagInstance read_text(const AiffCase& a, TextFallback f, Diagnostics& d, const Limits& l = Limits::defaults()) {
    const MemorySource src(a.file);
    ag4::Budget budget(l);
    return read_aiff_text(src, a.chunks, f, l, budget, d);
}

}  // namespace

TEST_CASE("aiff text: NAME, AUTH, (c) and ANNO without NUL, with pad bytes", "[riff_tags]") {
    // COMM 8 + 18 at 12; NAME "Song" (4) at 38; AUTH "Abc" (3 + pad) at 50; "(c) " "2026 X" (6) at 62; ANNO "n" (1 + pad) at 76
    const AiffCase a = aiff_file({rb::comm(2, 0, 16, 44100), rb::text("NAME", "Song"), rb::text("AUTH", "Abc"), rb::text("(c) ", "2026 X"),
                                  rb::text("ANNO", "n")});
    Diagnostics d;
    const TagInstance t = read_text(a, TextFallback::Latin1, d);
    CHECK(t.type == TagType::AiffText);
    CHECK(t.position == TagPosition::Inside);
    CHECK_FALSE(t.damaged);
    CHECK(t.range.offset == 38);
    CHECK(t.range.end() == 76 + 8 + 1);   // up to the end of the payload of ANNO, not its pad byte
    REQUIRE(t.items.size() == 4);
    CHECK(t.items[0].key == "NAME");
    CHECK(t.items[0].kind == ItemKind::Text);
    CHECK(t.items[0].texts == std::vector<std::string>{"Song"});
    CHECK(t.items[0].raw.offset == 38);
    CHECK(t.items[0].raw.length == 12);
    CHECK(t.items[1].key == "AUTH");
    CHECK(t.items[1].texts == std::vector<std::string>{"Abc"});
    CHECK(t.items[1].raw.offset == 50);
    CHECK(t.items[1].raw.length == 11);
    CHECK(t.items[2].key == "(c) ");
    CHECK(t.items[2].texts == std::vector<std::string>{"2026 X"});
    CHECK(t.items[2].raw.offset == 62);
    CHECK(t.items[2].raw.length == 14);
    CHECK(t.items[3].key == "ANNO");
    CHECK(t.items[3].raw.offset == 76);
    inside(t);
}

TEST_CASE("aiff text: the text ends at the first NUL; bytes above 0x7F follow the fallback; empty chunks are items", "[riff_tags]") {
    const AiffCase a = aiff_file({rb::comm(1, 0, 8, 8000), rb::text("NAME", std::string("a\0b", 3)), rb::text("AUTH", "\x80"), rb::text("ANNO", "")});
    Diagnostics d;
    const TagInstance t1 = read_text(a, TextFallback::Latin1, d);
    REQUIRE(t1.items.size() == 3);
    CHECK(t1.items[0].texts == std::vector<std::string>{"a"});   // the text ends at the first NUL (A2)
    CHECK(t1.items[0].raw.length == 8 + 3);
    CHECK(t1.items[1].texts == std::vector<std::string>{utf8("\xC2\x80")});
    CHECK(t1.items[2].texts == std::vector<std::string>{""});
    const TagInstance t2 = read_text(a, TextFallback::Windows1252, d);
    CHECK(t2.items[1].texts == std::vector<std::string>{utf8("\xE2\x82\xAC")});
}

TEST_CASE("the texts of WAV and AIFF chunks that declare no encoding: valid UTF-8 is read as UTF-8, all else as before", "[riff_tags]") {
    const std::string sigur = "Sigur R\xC3\xB3s \xE2\x82\xAC";
    Diagnostics d;
    const InfoCase c = info_file(rb::list("INFO", {rb::zstr("INAM", sigur), rb::zstr("IART", "Sigur R\xF3s")}));
    const TagInstance none = read_info(c, info_encoding(std::nullopt, 0, d), d);
    REQUIRE(none.items.size() == 2);
    CHECK(none.items[0].texts == std::vector<std::string>{sigur});
    CHECK(none.items[0].encoding == Encoding::Utf8);
    CHECK(none.items[1].texts == std::vector<std::string>{utf8("Sigur R\xC3\xB3s")});
    CHECK(none.items[1].encoding == Encoding::Latin1);
    const TagInstance declared = read_info(c, info_encoding(uint16_t{28591}, 0, d), d);   // a CSET is a declaration: it is followed
    CHECK(declared.items[0].texts == std::vector<std::string>{utf8("Sigur R\xC3\x83\xC2\xB3s \xC3\xA2\xC2\x82\xC2\xAC")});

    const AiffCase a = aiff_file({rb::comm(1, 0, 8, 8000), rb::text("NAME", sigur), rb::text("AUTH", "Sigur R\xF3s")});
    const TagInstance text = read_text(a, TextFallback::Windows1252, d);
    REQUIRE(text.items.size() == 2);
    CHECK(text.items[0].texts == std::vector<std::string>{sigur});
    CHECK(text.items[1].texts == std::vector<std::string>{utf8("Sigur R\xC3\xB3s")});

    rb::BextSpec s;
    s.description = sigur;
    s.originator = std::string(29, 'x') + "\xC3\xB3" + "\xC3";   // 32 bytes: the field cuts the last character
    s.originator_reference = "R\xF3s";
    ag4::Budget budget{Limits::defaults()};
    const rb::Chunk bext = rb::bext(s);
    const TagInstance b = read_bext(bext.payload, 0, budget);
    const auto text_of = [&](const char* key) {
        for (const Item& i : b.items)
            if (i.key == key) return i.texts.at(0);
        return std::string("?");
    };
    CHECK(text_of("Description") == sigur);
    CHECK(text_of("Originator") == std::string(29, 'x') + "\xC3\xB3");
    CHECK(text_of("OriginatorReference") == "R\xC3\xB3s");

    rb::Bytes title;
    for (const char ch : sigur) title.push_back(static_cast<std::byte>(ch));
    const rb::Chunk disp = rb::disp(1, title);
    CHECK(read_disp(disp.payload, 0, budget).items.at(0).texts == std::vector<std::string>{sigur});
}

TEST_CASE("aiff text: COMT with two comments, odd text with a pad byte", "[riff_tags]") {
    const AiffCase a = aiff_file({rb::comm(1, 0, 8, 8000), rb::comt({{1000, 7, "odd"}, {2000, 65535, "even"}})});
    // COMT header at 38, payload at 46: numComments (2), comment 1 at 48 (8 + 3), pad, comment 2 at 60 (8 + 4)
    Diagnostics d;
    const TagInstance t = read_text(a, TextFallback::Latin1, d);
    CHECK_FALSE(t.damaged);
    REQUIRE(t.items.size() == 2);
    CHECK(t.items[0].key == "COMT");
    CHECK(t.items[0].kind == ItemKind::Comment);
    CHECK(t.items[0].numbers == std::vector<uint64_t>{1000, 7});
    CHECK(t.items[0].texts == std::vector<std::string>{"odd"});
    CHECK(t.items[0].raw.offset == 48);
    CHECK(t.items[0].raw.length == 11);
    CHECK(t.items[1].numbers == std::vector<uint64_t>{2000, 65535});   // the marker as the 16-bit value read
    CHECK(t.items[1].texts == std::vector<std::string>{"even"});
    CHECK(t.items[1].raw.offset == 60);
    CHECK(t.items[1].raw.length == 12);
    CHECK(t.range.offset == 38);
    CHECK(t.range.end() == 46 + a.chunks[1].payload.length);
    inside(t);
}

TEST_CASE("aiff text: a comment that runs past the chunk ends the comments", "[riff_tags]") {
    {   // the text is cut: 6 declared, 3 there
        rb::Chunk c = rb::comt({{1, 2, "abcdef"}});
        c.payload.resize(c.payload.size() - 3);
        const AiffCase a = aiff_file({rb::comm(1, 0, 8, 8000), c});
        Diagnostics d;
        const TagInstance t = read_text(a, TextFallback::Latin1, d);
        CHECK(t.items.empty());
        CHECK(t.damaged);
        CHECK(has_warning(d));
    }
    {   // the first comment is fine, the second is missing (numComments 2 declared, one there)
        rb::Chunk c = rb::comt({{1, 2, "ab"}});
        c.payload[1] = std::byte{2};
        const AiffCase a = aiff_file({rb::comm(1, 0, 8, 8000), c});
        Diagnostics d;
        const TagInstance t = read_text(a, TextFallback::Latin1, d);
        REQUIRE(t.items.size() == 1);
        CHECK(t.items[0].texts == std::vector<std::string>{"ab"});
        CHECK(t.damaged);
    }
}

TEST_CASE("aiff text: no text chunk is an empty tag", "[riff_tags]") {
    const AiffCase a = aiff_file({rb::comm(1, 0, 8, 8000)});
    Diagnostics d;
    const TagInstance t = read_text(a, TextFallback::Latin1, d);
    CHECK(t.items.empty());
    CHECK(t.range.length == 0);
}

// ---- bext

namespace {

rb::BextSpec full_bext(uint16_t version) {
    rb::BextSpec s;
    s.description = "A description";
    s.originator = "Orig";
    s.originator_reference = "REF-0001";
    s.origination_date = "2026:10:10";
    s.origination_time = "12:34:56";
    s.time_reference = 0x0000000200000003ull;   // high 2, low 3
    s.version = version;
    for (size_t i = 0; i < 64; ++i) s.umid[i] = static_cast<uint8_t>(0xA0 + i);
    s.loudness_value = -2300;   // -23.00 LUFS
    s.loudness_range = 750;
    s.max_true_peak = -100;
    s.max_momentary = -1800;
    s.max_short_term = 32767;
    s.coding_history = "A=PCM,F=48000,W=24,M=stereo\r\n";
    return s;
}

constexpr uint64_t kBextAt = 1000;

ag4::Budget& test_budget() {
    static ag4::Budget budget{Limits::defaults()};
    budget.memory.reset();
    return budget;
}

TagInstance read_bext_of(const rb::Chunk& c) { return read_bext(c.payload, kBextAt, test_budget()); }

uint64_t signed_as_u64(int64_t v) { return static_cast<uint64_t>(v); }

}  // namespace

TEST_CASE("bext version 2: every field", "[riff_tags]") {
    const TagInstance t = read_bext_of(rb::bext(full_bext(2)));
    CHECK(t.type == TagType::RiffBext);
    CHECK(t.position == TagPosition::Inside);
    CHECK(t.range.offset == kBextAt);
    CHECK(t.range.length == 602 + 29);
    CHECK_FALSE(t.damaged);
    CHECK(need(t, "Description").texts == std::vector<std::string>{"A description"});
    CHECK(need(t, "Description").kind == ItemKind::Text);
    CHECK(need(t, "Description").raw.offset == kBextAt);
    CHECK(need(t, "Description").raw.length == 256);
    CHECK(need(t, "Originator").texts == std::vector<std::string>{"Orig"});
    CHECK(need(t, "Originator").raw.offset == kBextAt + 256);
    CHECK(need(t, "OriginatorReference").texts == std::vector<std::string>{"REF-0001"});
    CHECK(need(t, "OriginatorReference").raw.offset == kBextAt + 288);
    CHECK(need(t, "OriginationDate").texts == std::vector<std::string>{"2026:10:10"});
    CHECK(need(t, "OriginationDate").raw.offset == kBextAt + 320);
    CHECK(need(t, "OriginationTime").texts == std::vector<std::string>{"12:34:56"});
    CHECK(need(t, "OriginationTime").raw.offset == kBextAt + 330);
    CHECK(need(t, "TimeReference").kind == ItemKind::Number);
    CHECK(need(t, "TimeReference").numbers == std::vector<uint64_t>{0x0000000200000003ull});
    CHECK(need(t, "TimeReference").raw.offset == kBextAt + 338);
    CHECK(need(t, "TimeReference").raw.length == 8);
    CHECK(need(t, "Version").numbers == std::vector<uint64_t>{2});
    CHECK(need(t, "Version").raw.offset == kBextAt + 346);
    CHECK(need(t, "Version").raw.length == 2);
    const Item& umid = need(t, "UMID");
    CHECK(umid.kind == ItemKind::Binary);
    REQUIRE(umid.payload.has_value());
    CHECK(umid.payload->offset == kBextAt + 348);
    CHECK(umid.payload->length == 64);
    CHECK(need(t, "LoudnessValue").numbers == std::vector<uint64_t>{signed_as_u64(-2300)});
    CHECK(need(t, "LoudnessValue").raw.offset == kBextAt + 412);
    CHECK(need(t, "LoudnessRange").numbers == std::vector<uint64_t>{750});
    CHECK(need(t, "MaxTruePeakLevel").numbers == std::vector<uint64_t>{signed_as_u64(-100)});
    CHECK(need(t, "MaxMomentaryLoudness").numbers == std::vector<uint64_t>{signed_as_u64(-1800)});
    CHECK(need(t, "MaxShortTermLoudness").numbers == std::vector<uint64_t>{32767});
    CHECK(need(t, "MaxShortTermLoudness").raw.offset == kBextAt + 420);
    CHECK(need(t, "CodingHistory").texts == std::vector<std::string>{"A=PCM,F=48000,W=24,M=stereo\r\n"});
    CHECK(need(t, "CodingHistory").raw.offset == kBextAt + 602);
    CHECK(need(t, "CodingHistory").raw.length == 29);
    inside(t);
}

TEST_CASE("bext: the version gates", "[riff_tags]") {
    {   // version 0: the UMID and the loudness bytes are in the chunk but not defined
        const TagInstance t = read_bext_of(rb::bext(full_bext(0)));
        CHECK(find(t, "UMID") == nullptr);
        CHECK(find(t, "LoudnessValue") == nullptr);
        CHECK(find(t, "MaxShortTermLoudness") == nullptr);
        CHECK(need(t, "Version").numbers == std::vector<uint64_t>{0});
        CHECK(need(t, "CodingHistory").raw.offset == kBextAt + 602);
    }
    {   // version 1: the UMID, no loudness
        const TagInstance t = read_bext_of(rb::bext(full_bext(1)));
        CHECK(find(t, "UMID") != nullptr);
        CHECK(find(t, "LoudnessValue") == nullptr);
        CHECK(find(t, "LoudnessRange") == nullptr);
    }
}

TEST_CASE("bext: empty text fields make no item; a text without NUL fills its field", "[riff_tags]") {
    rb::BextSpec s;   // description, originator, reference and history empty
    s.originator = std::string(32, 'O');   // fills the field: no NUL
    const TagInstance t = read_bext_of(rb::bext(s));
    CHECK(find(t, "Description") == nullptr);
    CHECK(find(t, "OriginatorReference") == nullptr);
    CHECK(find(t, "CodingHistory") == nullptr);
    CHECK(need(t, "Originator").texts == std::vector<std::string>{std::string(32, 'O')});
    CHECK(need(t, "OriginationDate").texts == std::vector<std::string>{"2026:10:10"});
}

TEST_CASE("bext: text is ISO 8859-1 up to the first NUL", "[riff_tags]") {
    rb::BextSpec s;
    s.description = std::string("M\xFC" "ller\0hidden", 12);
    const TagInstance t = read_bext_of(rb::bext(s));
    CHECK(need(t, "Description").texts == std::vector<std::string>{utf8("M\xC3\xBC" "ller")});
}

TEST_CASE("bext: a chunk of 100 bytes ends inside the description", "[riff_tags]") {
    rb::BextSpec s = full_bext(2);
    s.description = std::string(150, 'A');
    rb::Chunk c = rb::bext(s);
    c.payload.resize(100);
    const TagInstance t = read_bext_of(c);
    CHECK(t.range.length == 100);
    CHECK(need(t, "Description").texts == std::vector<std::string>{std::string(100, 'A')});
    CHECK(need(t, "Description").raw.length == 100);
    CHECK(t.items.size() == 1);
    inside(t);
}

TEST_CASE("bext: numbers that the chunk does not reach are absent, binary and text fields are cut", "[riff_tags]") {
    rb::Chunk c = rb::bext(full_bext(2));
    c.payload.resize(346 + 2 + 10);   // the version, then 10 bytes of the UMID
    TagInstance t = read_bext_of(c);
    CHECK(need(t, "Version").numbers == std::vector<uint64_t>{2});
    REQUIRE(find(t, "UMID") != nullptr);
    CHECK(need(t, "UMID").payload->length == 10);
    CHECK(find(t, "LoudnessValue") == nullptr);
    c.payload.resize(340);   // inside TimeReference
    t = read_bext_of(c);
    CHECK(find(t, "TimeReference") == nullptr);
    CHECK(find(t, "Version") == nullptr);
    CHECK(find(t, "UMID") == nullptr);
    CHECK(need(t, "OriginationTime").texts == std::vector<std::string>{"12:34:56"});
    c = rb::bext(full_bext(2));
    c.payload.resize(413);   // one byte of LoudnessValue: absent
    t = read_bext_of(c);
    CHECK(find(t, "LoudnessValue") == nullptr);
    CHECK(find(t, "UMID") != nullptr);
    c.payload.clear();
    t = read_bext_of(c);
    CHECK(t.items.empty());
}

// ---- cart

TEST_CASE("cart: every field", "[riff_tags]") {
    rb::CartSpec s;
    s.version = "0101";
    s.title = "Title";
    s.artist = "Artist";
    s.cut_id = "CUT1";
    s.client_id = "CLIENT";
    s.category = "CAT";
    s.classification = "CLASS";
    s.out_cue = "OUT";
    s.start_date = "2026/10/10";
    s.start_time = "01:02:03";
    s.end_date = "2027/01/02";
    s.end_time = "04:05:06";
    s.producer_app_id = "APPID";
    s.producer_app_version = "1.2";
    s.user_def = "user";
    s.level_reference = 0x01020304;
    s.post_timer[0] = {"MRK1", 55};
    s.url = "http://example.org/";
    s.tag_text = "free text";
    const rb::Chunk c = rb::cart(s);
    const TagInstance t = read_cart(c.payload, kBextAt, test_budget());
    CHECK(t.type == TagType::RiffCart);
    CHECK(t.position == TagPosition::Inside);
    CHECK(t.range.offset == kBextAt);
    CHECK(t.range.length == 2048 + 9);
    struct Expect { const char* key; const char* text; uint64_t at; };
    const Expect text_fields[] = {
        {"Version", "0101", 0},      {"Title", "Title", 4},         {"Artist", "Artist", 68},          {"CutID", "CUT1", 132},
        {"ClientID", "CLIENT", 196}, {"Category", "CAT", 260},      {"Classification", "CLASS", 324},  {"OutCue", "OUT", 388},
        {"StartDate", "2026/10/10", 452}, {"StartTime", "01:02:03", 462}, {"EndDate", "2027/01/02", 470}, {"EndTime", "04:05:06", 480},
        {"ProducerAppID", "APPID", 488}, {"ProducerAppVersion", "1.2", 552}, {"UserDef", "user", 616},
        {"URL", "http://example.org/", 1024}, {"TagText", "free text", 2048}};
    for (const Expect& e : text_fields) {
        INFO(e.key);
        const Item& i = need(t, e.key);
        CHECK(i.kind == ItemKind::Text);
        CHECK(i.texts == std::vector<std::string>{e.text});
        CHECK(i.raw.offset == kBextAt + e.at);
    }
    CHECK(need(t, "LevelReference").kind == ItemKind::Number);
    CHECK(need(t, "LevelReference").numbers == std::vector<uint64_t>{0x01020304});
    CHECK(need(t, "LevelReference").raw.offset == kBextAt + 680);
    CHECK(need(t, "LevelReference").raw.length == 4);
    CHECK(t.items.size() == 18);   // no PostTimer, no reserved bytes
    inside(t);
}

TEST_CASE("cart: a short chunk is read up to its end", "[riff_tags]") {
    rb::CartSpec s;
    s.title = "T";
    s.artist = std::string(40, 'a');
    rb::Chunk c = rb::cart(s);
    c.payload.resize(100);   // the artist field (68..132) is cut at 32 bytes
    const TagInstance t = read_cart(c.payload, kBextAt, test_budget());
    CHECK(need(t, "Version").texts == std::vector<std::string>{"0101"});
    CHECK(need(t, "Title").texts == std::vector<std::string>{"T"});
    CHECK(need(t, "Artist").texts == std::vector<std::string>{std::string(32, 'a')});
    CHECK(need(t, "Artist").raw.length == 32);
    CHECK(find(t, "CutID") == nullptr);
    CHECK(find(t, "LevelReference") == nullptr);
    CHECK(t.items.size() == 3);
    inside(t);
}

// ---- DISP

TEST_CASE("disp: type 1 is text, other types are one opaque item", "[riff_tags]") {
    {
        rb::Bytes text;
        for (char ch : std::string("Hello\0ignored", 13)) text.push_back(static_cast<std::byte>(ch));
        const rb::Chunk c = rb::disp(1, text);
        const TagInstance t = read_disp(c.payload, kBextAt, test_budget());
        CHECK(t.type == TagType::RiffDisp);
        CHECK(t.position == TagPosition::Inside);
        CHECK(t.range.offset == kBextAt);
        CHECK(t.range.length == 4 + 13);
        REQUIRE(t.items.size() == 1);
        CHECK(t.items[0].key == "DISP");
        CHECK(t.items[0].kind == ItemKind::Text);
        CHECK(t.items[0].texts == std::vector<std::string>{"Hello"});
        CHECK(t.items[0].raw.offset == kBextAt);
        CHECK(t.items[0].raw.length == 17);
    }
    {
        const rb::Bytes dib = {std::byte{1}, std::byte{2}, std::byte{3}};
        const rb::Chunk c = rb::disp(8, dib);
        const TagInstance t = read_disp(c.payload, kBextAt, test_budget());
        REQUIRE(t.items.size() == 1);
        CHECK(t.items[0].key == "DISP");
        CHECK(t.items[0].kind == ItemKind::Opaque);
        CHECK(t.items[0].numbers == std::vector<uint64_t>{8});
        REQUIRE(t.items[0].payload.has_value());
        CHECK(t.items[0].payload->offset == kBextAt + 4);
        CHECK(t.items[0].payload->length == 3);
        CHECK(t.items[0].value_size == 3);
        inside(t);
    }
    {   // fewer than 4 bytes: no type
        const rb::Bytes b = {std::byte{1}, std::byte{0}, std::byte{0}};
        const TagInstance t = read_disp(b, kBextAt, test_budget());
        REQUIRE(t.items.size() == 1);
        CHECK(t.items[0].kind == ItemKind::Opaque);
        CHECK(t.items[0].numbers.empty());
        CHECK(t.items[0].raw.length == 3);
        inside(t);
    }
    {   // type 1 with no text
        const rb::Chunk c = rb::disp(1, {});
        const TagInstance t = read_disp(c.payload, kBextAt, test_budget());
        REQUIRE(t.items.size() == 1);
        CHECK(t.items[0].texts == std::vector<std::string>{""});
    }
}
