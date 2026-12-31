// SPDX-License-Identifier: LGPL-2.1-or-later
// M4 WAV Task 3: the LIST/INFO serializer.  Expected bytes are written by hand from RIFF 1.0 ("Chunks", "INFO List Chunk": ZSTR values, pad bytes).
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/limits.hpp"
#include "formats/riff.hpp"
#include "model/model.hpp"
#include "support/riff_builder.hpp"
#include "tags/riff_info.hpp"
#include "support/write_checks.hpp"
#include "tags/riff_info_write.hpp"
#include "support/wav_write_checks.hpp"   // Task 3 creates the Wav fixture (Step 1b)

using namespace ag4;
using writecheck::Bytes;

namespace {

Bytes b(const std::string& s) {
    Bytes out;
    for (char c : s) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return out;
}

EditSet set(Field f, const std::string& v) {
    EditSet e;
    e.set(f, v);
    return e;
}

namespace rb = testsupport::riffb;

// A WAV file with an INFO list of the given subchunks.
Bytes wav_with_info(const std::vector<rb::Chunk>& subchunks) {
    return rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", subchunks), rb::Chunk{"data", Bytes(16), {}}});
}

InfoBuilt build(const wavwrite::Wav& w, const EditSet& e) {
    const TagInstance* info = w.info_tag();
    REQUIRE(info);
    const MemorySource src = w.source();
    return build_riff_info(info, src, e, Encoding::Latin1, ChunkOrder::Little, false);
}

}  // namespace

TEST_CASE("riff info write: a new list with one title - ZSTR, odd size padded", "[riffinfowrite]") {
    const MemorySource none{Bytes{}};
    const InfoBuilt r = build_riff_info(nullptr, none, set(Field::Title, "Ab"), Encoding::Latin1, ChunkOrder::Little, false);
    // "INAM", size 3 ("Ab" + NUL), "Ab\0", pad byte -> 12 bytes; LIST payload "INFO" + 12 = 16
    CHECK(r.chunk == b(std::string("LIST\x10\0\0\0INFOINAM\x03\0\0\0Ab\0\0", 24)));
    const InfoBuilt big = build_riff_info(nullptr, none, set(Field::Title, "Ab"), Encoding::Latin1, ChunkOrder::Big, false);
    CHECK(big.chunk == b(std::string("LIST\0\0\0\x10INFOINAM\0\0\0\x03" "Ab\0\0", 24)));
}

TEST_CASE("riff info write: unchanged subchunks are copied byte for byte, also unknown IDs; an edit replaces the first of its ID in place", "[riffinfowrite]") {
    // a list INAM "Old", ICMT "c", IXYZ "?", INAM "Second" as built by the riff builder, read by the WAV reader
    const Bytes file = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16),
                                                 rb::list("INFO", {rb::Chunk{"INAM", b(std::string("Old\0", 4)), {}}, rb::Chunk{"ICMT", b(std::string("c\0", 2)), {}},
                                                                   rb::Chunk{"IXYZ", b(std::string("?\0", 2)), {}}, rb::Chunk{"INAM", b(std::string("Second\0", 7)), {}}}),
                                                 rb::Chunk{"data", Bytes(16), {}}});
    wavwrite::Wav w(file);
    const TagInstance* info = w.info_tag();
    REQUIRE(info);
    const MemorySource src = w.source();
    const InfoBuilt r = build_riff_info(info, src, set(Field::Title, "New"), Encoding::Latin1, ChunkOrder::Little, false);
    // INAM "New\0" (8 + 4), ICMT copied (8 + 2), IXYZ copied (8 + 2); the second INAM dropped: LIST payload 4 + 32 = 36 = 0x24, 44 bytes in all
    CHECK(r.chunk == b(std::string("LIST\x24\0\0\0INFO" "INAM\x04\0\0\0New\0" "ICMT\x02\0\0\0c\0" "IXYZ\x02\0\0\0?\0", 44)));
}

TEST_CASE("riff info write: a missing field is appended, a removal drops every subchunk of its ID, no subchunk left gives an empty chunk", "[riffinfowrite]") {
    // a list INAM "T", IART "A"
    wavwrite::Wav w(wav_with_info({rb::Chunk{"INAM", b(std::string("T\0", 2)), {}}, rb::Chunk{"IART", b(std::string("A\0", 2)), {}}}));

    // Album set: IPRD "X" is appended behind the two subchunks; each subchunk is 10 bytes, LIST payload 4 + 30 = 34 = 0x22, 42 bytes in all
    EditSet add = set(Field::Album, "X");
    CHECK(build(w, add).chunk == b(std::string("LIST\x22\0\0\0INFO" "INAM\x02\0\0\0T\0" "IART\x02\0\0\0A\0" "IPRD\x02\0\0\0X\0", 42)));

    // Title removed: INAM is gone; LIST payload 4 + 10 = 14 = 0x0E, 22 bytes in all
    EditSet drop;
    drop.remove(Field::Title);
    CHECK(build(w, drop).chunk == b(std::string("LIST\x0E\0\0\0INFO" "IART\x02\0\0\0A\0", 22)));

    // Title and Artist removed: no subchunk is left, so the chunk is empty
    drop.remove(Field::Artist);
    const InfoBuilt none = build(w, drop);
    CHECK(none.chunk.empty());
    CHECK(none.warnings.empty());
}

TEST_CASE("riff info write: Year and Date share ICRD", "[riffinfowrite]") {
    // ICRD "1999-05-03" (10 characters + NUL = 11, odd: padded); each result below is the 32-byte chunk of one ICRD of 11 bytes:
    // LIST payload 4 + 8 + 12 = 24 = 0x18
    wavwrite::Wav full(wav_with_info({rb::Chunk{"ICRD", b(std::string("1999-05-03\0", 11)), {}}}));
    // Year "2001" replaces the year and keeps the rest of the date
    CHECK(build(full, set(Field::Year, "2001")).chunk == b(std::string("LIST\x18\0\0\0INFO" "ICRD\x0B\0\0\0" "2001-05-03\0\0", 32)));
    // Year "2001" and Date "2002-01-02": the date wins
    EditSet both;
    both.set(Field::Year, "2001");
    both.set(Field::Date, "2002-01-02");
    CHECK(build(full, both).chunk == b(std::string("LIST\x18\0\0\0INFO" "ICRD\x0B\0\0\0" "2002-01-02\0\0", 32)));

    // ICRD "May 1999" does not begin with a year: Year "2001" replaces it; "2001" + NUL = 5, padded: 8 + 6 = 14, LIST payload 18 = 0x12, 26 bytes
    wavwrite::Wav text(wav_with_info({rb::Chunk{"ICRD", b(std::string("May 1999\0", 9)), {}}}));
    CHECK(build(text, set(Field::Year, "2001")).chunk == b(std::string("LIST\x12\0\0\0INFO" "ICRD\x05\0\0\0" "2001\0\0", 26)));
}

TEST_CASE("riff info write: the encoding - Latin-1 and Windows-1252 bytes, UTF-8 as it is; an unrepresentable value refuses or is skipped", "[riffinfowrite]") {
    CHECK(*encode_info_text("\xC3\xA4", Encoding::Latin1) == Bytes{std::byte{0xE4}});             // ä
    CHECK(!encode_info_text("\xE2\x82\xAC", Encoding::Latin1));                                     // € is not in ISO 8859-1
    CHECK(*encode_info_text("\xE2\x82\xAC", Encoding::Windows1252) == Bytes{std::byte{0x80}});
    CHECK(*encode_info_text("\xE2\x82\xAC", Encoding::Utf8) == b("\xE2\x82\xAC"));
    // no CSET: ISO 8859-1 where it holds the text and reads back as it, else UTF-8, which the reader takes for what it is
    CHECK(*encode_info_text("\xC3\xA4", Encoding::Fallback) == Bytes{std::byte{0xE4}});
    CHECK(*encode_info_text("\xE2\x82\xAC", Encoding::Fallback) == b("\xE2\x82\xAC"));
    CHECK(*encode_info_text("\xC3\x83\xC2\xA4", Encoding::Fallback) == b("\xC3\x83\xC2\xA4"));   // as ISO 8859-1 these two characters are the bytes of a UTF-8 text
    const MemorySource none{Bytes{}};
    CHECK_THROWS_AS(build_riff_info(nullptr, none, set(Field::Title, "\xE2\x82\xAC"), Encoding::Latin1, ChunkOrder::Little, false), Failure);
    const InfoBuilt r = build_riff_info(nullptr, none, set(Field::Title, "\xE2\x82\xAC"), Encoding::Latin1, ChunkOrder::Little, true);
    CHECK(r.chunk.empty());
    CHECK(r.warnings.size() == 1);
}

TEST_CASE("riff info write: a comment with a line break is written as it is (O4); fields INFO lacks are ignored", "[riffinfowrite]") {
    const MemorySource none{Bytes{}};
    EditSet e;
    e.set(Field::Comment, "a\nb");
    e.set(Field::Disc, "5");
    const InfoBuilt r = build_riff_info(nullptr, none, e, Encoding::Latin1, ChunkOrder::Little, false);
    CHECK(r.chunk == b(std::string("LIST\x10\0\0\0INFOICMT\x04\0\0\0a\nb\0", 24)));
}

TEST_CASE("riff info write: the track is IPRT, or ITRK where the list has that; Track and TrackTotal are the two parts of n/total", "[riffinfowrite]") {
    const auto list = [](std::vector<std::pair<const char*, const char*>> items) {
        std::vector<rb::Chunk> chunks;
        for (const auto& [id, text] : items) chunks.push_back(rb::zstr(id, text));
        return wav_with_info(std::move(chunks));
    };
    const auto items_of = [](const Bytes& chunk) {   // "ID=text" of each subchunk, read as the reader reads them
        std::string out;
        if (chunk.empty()) return out;
        const wavwrite::Wav w(rb::file(rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), rb::Chunk{"LIST", Bytes(chunk.begin() + 8, chunk.end()), {}}, rb::Chunk{"data", Bytes(16), {}}}));
        for (const Item& i : w.info_tag()->items) out += i.key + "=" + i.texts.at(0) + ";";
        return out;
    };
    struct Case {
        std::vector<std::pair<const char*, const char*>> before;
        std::vector<std::pair<Field, std::optional<std::string>>> edits;
        const char* after;
    };
    const std::vector<Case> cases = {
        {{{"INAM", "T"}}, {{Field::Track, "5"}}, "INAM=T;IPRT=5;"},
        {{{"INAM", "T"}}, {{Field::Track, "5/12"}}, "INAM=T;IPRT=5/12;"},
        {{{"INAM", "T"}}, {{Field::TrackTotal, "12"}}, "INAM=T;IPRT=/12;"},
        {{{"ITRK", "3"}, {"INAM", "T"}}, {{Field::Track, "5"}}, "ITRK=5;INAM=T;"},
        {{{"IPRT", "3/12"}, {"INAM", "T"}}, {{Field::Track, "5"}}, "IPRT=5/12;INAM=T;"},
        {{{"IPRT", "3/12"}, {"INAM", "T"}}, {{Field::TrackTotal, "14"}}, "IPRT=3/14;INAM=T;"},
        {{{"IPRT", "3/12"}, {"INAM", "T"}}, {{Field::TrackTotal, std::nullopt}}, "IPRT=3;INAM=T;"},
        {{{"IPRT", "3/12"}, {"INAM", "T"}}, {{Field::Track, "5"}, {Field::TrackTotal, "14"}}, "IPRT=5/14;INAM=T;"},
        {{{"IPRT", "3"}, {"INAM", "T"}}, {{Field::Track, std::nullopt}}, "INAM=T;"},
        {{{"ITRK", "9"}, {"IPRT", "3"}, {"INAM", "T"}}, {{Field::Track, "5"}}, "IPRT=5;INAM=T;"},          // one of them stays, the one the field reads
        {{{"ITRK", "9"}, {"IPRT", "3"}, {"INAM", "T"}}, {{Field::Track, std::nullopt}}, "INAM=T;"},
    };
    for (const Case& c : cases) {
        CAPTURE(c.after);
        const wavwrite::Wav w(list(c.before));
        const TagInstance* tag = w.info_tag();
        REQUIRE(tag);
        const MemorySource src = w.source();
        EditSet edits;
        std::vector<TagChange> changes;
        ResolvedBatch batch;
        for (const auto& [field, value] : c.edits) {
            if (value) edits.set(field, *value);
            else edits.remove(field);
            changes.push_back(FieldEdit{field, value});
        }
        batch.edits = edits;
        batch.taken = edits;
        CHECK(items_of(build_riff_info(tag, src, edits, Encoding::Fallback, ChunkOrder::Little, false).chunk) == c.after);
        CHECK(items_of(build_riff_info_changes(tag, src, changes, Encoding::Fallback, true, ChunkOrder::Little, Limits{}).chunk) == c.after);
        CHECK(items_of(build_riff_info_changes(tag, src, {batch}, Encoding::Fallback, true, ChunkOrder::Little, Limits{}).chunk) == c.after);
    }
    const MemorySource none{Bytes{}};
    CHECK_THROWS_AS(build_riff_info(nullptr, none, set(Field::Track, "1/2/3"), Encoding::Fallback, ChunkOrder::Little, false), Failure);
    CHECK_THROWS_AS(build_riff_info(nullptr, none, set(Field::TrackTotal, "2/3"), Encoding::Fallback, ChunkOrder::Little, false), Failure);
}

// ---- writing per tag (step 4b, Task 4): the changes per tag against the vectors of tools/check/riff_reference.py (--vectors-wav-tags, the INFO cases)

namespace {

Bytes pt_hex(std::string_view h) {
    Bytes out;
    for (size_t i = 0; i + 1 < h.size(); i += 2) out.push_back(static_cast<std::byte>(std::stoi(std::string(h.substr(i, 2)), nullptr, 16)));
    return out;
}

// The INFO tag of a list chunk (the whole LIST chunk is the source); the items are numbered 1..n.
TagInstance pt_read(const Bytes& list, ChunkOrder order, Encoding enc = Encoding::Latin1) {
    const MemorySource src(list);
    RiffChunk c;
    c.id = {'L', 'I', 'S', 'T'};
    c.header = {0, 8};
    c.payload = {8, list.size() - 8};
    c.declared = list.size() - 8;
    const Limits l;
    ag4::Budget budget(l);
    Diagnostics d;
    TagInstance t = read_riff_info(src, c, order, enc, l, budget, d);
    uint64_t n = 0;
    for (Item& i : t.items) i.id = ++n;
    return t;
}

TagChange pt_field(Field f, const char* v) {
    FieldEdit e;
    e.field = f;
    e.value = std::string(v);
    return e;
}
TagChange pt_field_remove(Field f) {
    FieldEdit e;
    e.field = f;
    return e;
}
TagChange pt_set(const char* key, const char* text, uint64_t target = 0) {
    ItemChange c;
    c.op = ItemOp::SetText;
    c.target = target;
    c.key = key;
    c.text = text;
    return c;
}
TagChange pt_replace(uint64_t id, const char* text) {
    ItemChange c;
    c.op = ItemOp::ReplaceText;
    c.target = id;
    c.text = text;
    return c;
}
TagChange pt_remove(uint64_t id) {
    ItemChange c;
    c.op = ItemOp::Remove;
    c.target = id;
    return c;
}

InfoChangesBuilt pt_build(const Bytes& list, const std::vector<TagChange>& changes, ChunkOrder order = ChunkOrder::Little, Encoding enc = Encoding::Latin1,
                          bool supported = true, const Limits& limits = Limits{}) {
    const TagInstance tag = pt_read(list, order, enc);
    const MemorySource src(list);
    return build_riff_info_changes(&tag, src, changes, enc, supported, order, limits);
}

ag4_status pt_status(const Bytes& list, const std::vector<TagChange>& changes, ChunkOrder order = ChunkOrder::Little, Encoding enc = Encoding::Latin1,
                     bool supported = true, const Limits& limits = Limits{}) {
    try {
        (void)pt_build(list, changes, order, enc, supported, limits);
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

struct InfoVector {
    const char* name;
    std::vector<TagChange> changes;
    const char* input;    // `<name>_input` of --vectors-wav-tags: the LIST/INFO chunk, little endian
    const char* result;   // `<name>`: the list after the changes (the reference's `info_list`)
};

// The INFO_CASES of riff_reference.py; the items of every input are numbered 1..n in file order (an "index" of the reference is that number minus 1).
const std::vector<InfoVector>& pt_vectors() {
    static const std::vector<InfoVector> v = {
        {"set_new_id", {pt_set("IKEY", "x")}, "4c4953540e000000494e464f494e414d020000006100",
         "4c49535418000000494e464f494e414d020000006100494b4559020000007800"},
        {"set_first_of_two", {pt_set("IART", "c")}, "4c49535422000000494e464f49415254020000006100494e414d02000000740049415254020000006200",
         "4c49535422000000494e464f49415254020000006300494e414d02000000740049415254020000006200"},
        {"field_drops_others", {pt_field(Field::Artist, "c")}, "4c49535422000000494e464f49415254020000006100494e414d02000000740049415254020000006200",
         "4c49535418000000494e464f49415254020000006300494e414d020000007400"},
        {"field_remove_all", {pt_field_remove(Field::Artist)}, "4c49535422000000494e464f49415254020000006100494e414d02000000740049415254020000006200",
         "4c4953540e000000494e464f494e414d020000007400"},
        {"field_new_appended", {pt_field(Field::Title, "t")}, "4c4953540e000000494e464f49415254020000006100",
         "4c49535418000000494e464f49415254020000006100494e414d020000007400"},
        {"year_after_date", {pt_field(Field::Date, "2024-05-17"), pt_field(Field::Year, "2020")}, "4c49535412000000494e464f4943524405000000313939390000",
         "4c49535418000000494e464f494352440b000000323032302d30352d31370000"},
        {"date_after_year", {pt_field(Field::Year, "2020"), pt_field(Field::Date, "2024-05-17")}, "4c49535412000000494e464f4943524405000000313939390000",
         "4c49535418000000494e464f494352440b000000323032342d30352d31370000"},
        {"year_in_nondate", {pt_field(Field::Year, "2020")}, "4c49535416000000494e464f49435244090000004d617920313939390000",
         "4c49535412000000494e464f4943524405000000323032300000"},
        {"year_not_four_digits", {pt_field(Field::Year, "20x0")}, "4c49535418000000494e464f494352440b000000313939392d30312d30320000",
         "4c49535412000000494e464f4943524405000000323078300000"},
        {"year_alone_new", {pt_field(Field::Year, "2020")}, "4c4953540e000000494e464f494e414d020000007400",
         "4c4953541c000000494e464f494e414d0200000074004943524405000000323032300000"},
        {"empty_value", {pt_set("INAM", "")}, "4c4953540e000000494e464f494e414d020000007400", "4c4953540e000000494e464f494e414d010000000000"},
        {"replace_index", {pt_replace(2, "x")}, "4c49535422000000494e464f494e414d0200000061004941525402000000620049434d54020000006300",
         "4c49535422000000494e464f494e414d0200000061004941525402000000780049434d54020000006300"},
        {"remove_index", {pt_remove(1)}, "4c49535422000000494e464f494e414d0200000061004941525402000000620049434d54020000006300",
         "4c49535418000000494e464f4941525402000000620049434d54020000006300"},
        {"remove_last_two_indexes", {pt_remove(1), pt_remove(2)}, "4c49535418000000494e464f494e414d02000000610049415254020000006200",
         ""},   // the reference writes the empty list "LIST 4 INFO"; the codec returns no chunk: the planner removes the list (P2)
        {"replace_after_field_set", {pt_field(Field::Artist, "c"), pt_replace(1, "d")}, "4c49535418000000494e464f4941525402000000610049415254020000006200",
         "4c4953540e000000494e464f49415254020000006400"},
        {"remove_dropped_is_nothing", {pt_field(Field::Artist, "c"), pt_remove(2)}, "4c49535418000000494e464f4941525402000000610049415254020000006200",
         "4c4953540e000000494e464f49415254020000006300"},
        {"remove_after_field_remove_is_nothing", {pt_field_remove(Field::Artist), pt_remove(1)},
         "4c49535418000000494e464f49415254020000006100494e414d020000007400", "4c4953540e000000494e464f494e414d020000007400"},
        {"set_after_field_remove_makes_new", {pt_field_remove(Field::Artist), pt_set("IART", "n")},
         "4c49535418000000494e464f49415254020000006100494e414d020000007400", "4c49535418000000494e464f494e414d02000000740049415254020000006e00"},
    };
    return v;
}

}  // namespace

TEST_CASE("riff info changes: the INFO cases of the Python reference, byte for byte", "[riff-info-write]") {
    REQUIRE(pt_vectors().size() == 18);
    for (const InfoVector& v : pt_vectors()) {
        INFO(v.name);
        const InfoChangesBuilt r = pt_build(pt_hex(v.input), v.changes);
        CHECK(r.chunk == pt_hex(v.result));
    }
}

TEST_CASE("riff info changes: a RIFX list - every size big endian, new list and changed list", "[riff-info-write]") {
    using testsupport::riffb::detail::chunk_bytes;
    // IART "a", INAM "t" in a RIFX form; Artist "c" replaces the first, LIST payload 4 + 10 + 10 = 24 = 0x18
    const Bytes list = chunk_bytes(rb::list("INFO", {rb::zstr("IART", "a"), rb::zstr("INAM", "t")}, true), true);
    const InfoChangesBuilt r = pt_build(list, {pt_field(Field::Artist, "c")}, ChunkOrder::Big);
    CHECK(r.chunk == b(std::string("LIST\0\0\0\x18INFO" "IART\0\0\0\x02" "c\0" "INAM\0\0\0\x02" "t\0", 32)));
    // a subchunk that stays is copied as it is, sizes big endian
    const InfoChangesBuilt added = pt_build(list, {pt_set("IKEY", "x")}, ChunkOrder::Big);
    CHECK(added.chunk == b(std::string("LIST\0\0\0\x22INFO" "IART\0\0\0\x02" "a\0" "INAM\0\0\0\x02" "t\0" "IKEY\0\0\0\x02" "x\0", 42)));
    // a new list
    const MemorySource none{Bytes{}};
    const InfoChangesBuilt fresh = build_riff_info_changes(nullptr, none, {pt_field(Field::Title, "Ab")}, Encoding::Latin1, true, ChunkOrder::Big, Limits{});
    CHECK(fresh.chunk == b(std::string("LIST\0\0\0\x10INFOINAM\0\0\0\x03" "Ab\0\0", 24)));
}

TEST_CASE("riff info changes: a new list (no tag) and the odd size pad byte", "[riff-info-write]") {
    const MemorySource none{Bytes{}};
    const InfoChangesBuilt r = build_riff_info_changes(nullptr, none, {pt_set("INAM", "Ab")}, Encoding::Latin1, true, ChunkOrder::Little, Limits{});
    CHECK(r.chunk == b(std::string("LIST\x10\0\0\0INFOINAM\x03\0\0\0Ab\0\0", 24)));
    CHECK_FALSE(r.unchanged);
    CHECK(r.warnings.empty());
}

TEST_CASE("riff info changes: warnings - further subchunks of an ID, an unregistered ID", "[riff-info-write]") {
    const Bytes two = pt_hex("4c49535422000000494e464f49415254020000006100494e414d02000000740049415254020000006200");   // IART a, INAM t, IART b
    const InfoChangesBuilt more = pt_build(two, {pt_set("IART", "c")});
    REQUIRE(more.warnings.size() == 1);
    CHECK(more.warnings[0] == "the INFO list holds 1 further subchunks IART: only the first was changed");
    const Bytes one = pt_hex("4c4953540e000000494e464f494e414d020000006100");
    const InfoChangesBuilt unregistered = pt_build(one, {pt_set("IXYZ", "x")});
    REQUIRE(unregistered.warnings.size() == 1);
    CHECK(unregistered.warnings[0] == "the INFO ID IXYZ is not registered in RIFF 1.0");
    CHECK(pt_build(one, {pt_set("IKEY", "x")}).warnings.empty());   // registered
    CHECK(pt_build(one, {pt_set("INAM", "x")}).warnings.empty());   // an existing subchunk of an unregistered ID needs no warning of its own
}

TEST_CASE("riff info changes: P3 - a subchunk a field change dropped", "[riff-info-write]") {
    const Bytes two = pt_hex("4c49535418000000494e464f4941525402000000610049415254020000006200");   // IART a, IART b
    // the second IART is dropped by the Artist set: a replace by its ID is refused, a remove is nothing
    CHECK(pt_status(two, {pt_field(Field::Artist, "c"), pt_replace(2, "d")}) == AG4_UNSUPPORTED);
    CHECK(pt_status(two, {pt_field(Field::Artist, "c"), pt_remove(2)}) == AG4_OK);
    // both are dropped by a removal
    CHECK(pt_status(two, {pt_field_remove(Field::Artist), pt_replace(1, "d")}) == AG4_UNSUPPORTED);
    CHECK(pt_status(two, {pt_field_remove(Field::Artist), pt_remove(1)}) == AG4_OK);
    // a set by key afterwards makes a new subchunk
    CHECK(pt_build(two, {pt_field_remove(Field::Artist), pt_set("IART", "n")}).chunk == pt_hex("4c4953540e000000494e464f49415254020000006e00"));
}

TEST_CASE("riff info changes: the refusals of the reference", "[riff-info-write]") {
    const Bytes one = pt_hex("4c4953540e000000494e464f49415254020000006100");   // IART a
    CHECK(pt_status(one, {pt_remove(1), pt_replace(1, "d")}) == AG4_INTERNAL);   // replace_after_remove_refused: the item is gone, not dropped
    CHECK(pt_status(one, {pt_field(Field::Disc, "3")}) == AG4_UNSUPPORTED);     // field_without_subchunk_refused
    CHECK(pt_status(one, {pt_replace(6, "d")}) == AG4_INTERNAL);                 // replace_unknown_index_refused
    CHECK(pt_status(one, {pt_remove(6)}) == AG4_INTERNAL);
    CHECK(pt_status(one, {pt_field(Field::None, "x")}) == AG4_INVALID_ARGUMENT);
    ItemChange append;
    append.op = ItemOp::AppendText;
    append.target = 1;
    append.text = "x";
    CHECK(pt_status(one, {append}) == AG4_UNSUPPORTED);
    ItemChange bytes;
    bytes.op = ItemOp::SetBytes;
    bytes.key = "IART";
    CHECK(pt_status(one, {bytes}) == AG4_UNSUPPORTED);
    // a description or a language, a key that is no ID
    ItemChange described = std::get<ItemChange>(pt_set("IART", "x"));
    described.description = "d";
    CHECK(pt_status(one, {described}) == AG4_INVALID_ARGUMENT);
    described.description.clear();
    described.language = "eng";
    CHECK(pt_status(one, {described}) == AG4_INVALID_ARGUMENT);
    CHECK(pt_status(one, {pt_set("ABC", "x")}) == AG4_INVALID_ARGUMENT);
    CHECK(pt_status(one, {pt_set("A-CD", "x")}) == AG4_INVALID_ARGUMENT);   // a valid ID of the reader, but no ID for a new subchunk
}

TEST_CASE("riff info changes: unchanged - the new bytes equal the old chunk", "[riff-info-write]") {
    const Bytes list = pt_hex("4c4953540e000000494e464f494e414d020000007400");   // INAM t
    const InfoChangesBuilt same = pt_build(list, {pt_set("INAM", "t")});
    CHECK(same.unchanged);
    CHECK(same.chunk == list);
    CHECK(same.warnings.empty());
    CHECK(pt_build(list, {}).unchanged);
    CHECK(pt_build(list, {pt_field(Field::Title, "t")}).unchanged);
    CHECK_FALSE(pt_build(list, {pt_set("INAM", "u")}).unchanged);
    // changed and changed back
    CHECK(pt_build(list, {pt_set("INAM", "u"), pt_set("INAM", "t")}).unchanged);
    // a removed list is no unchanged one
    const InfoChangesBuilt gone = pt_build(list, {pt_remove(1)});
    CHECK(gone.chunk.empty());
    CHECK_FALSE(gone.unchanged);
}

TEST_CASE("riff info changes: provisional IDs name the subchunk a call made, and a field batch keeps the ID of the entry it replaced", "[riff-info-write]") {
    const Bytes list = pt_hex("4c4953540e000000494e464f494e414d020000007400");   // INAM t
    // the new IKEY is named by 77 for the next call
    CHECK(pt_build(list, {pt_set("IKEY", "x", 77), pt_replace(77, "y")}).chunk == pt_hex("4c49535418000000494e464f494e414d020000007400494b4559020000007900"));
    CHECK(pt_build(list, {pt_set("IKEY", "x", 77), pt_remove(77)}).chunk == list);
    // a SetText with a target that names a live subchunk changes that one, whatever the key says
    CHECK(pt_build(list, {pt_set("INAM", "u", 1)}).chunk == pt_hex("4c4953540e000000494e464f494e414d020000007500"));
    // a field set that rewrites the subchunk keeps its ID
    CHECK(pt_build(list, {pt_field(Field::Title, "u"), pt_replace(1, "v")}).chunk == pt_hex("4c4953540e000000494e464f494e414d020000007600"));
    // a set by key that finds a subchunk gives it the ID of the call
    CHECK(pt_build(list, {pt_set("INAM", "u", 55), pt_replace(55, "w")}).chunk == pt_hex("4c4953540e000000494e464f494e414d020000007700"));
    // the target of a call that made a subchunk: a removal that a later field removal repeats
    CHECK(pt_status(list, {pt_set("IKEY", "x", 77), pt_field_remove(Field::Title), pt_remove(77)}) == AG4_OK);
}

TEST_CASE("riff info changes: P5 - more subchunks or a bigger list than the limits refuse", "[riff-info-write]") {
    const Bytes three = pt_hex("4c49535422000000494e464f494e414d0200000061004941525402000000620049434d54020000006300");
    Limits l;
    l.max_items_per_tag = 2;
    CHECK(pt_status(three, {pt_set("INAM", "z")}, ChunkOrder::Little, Encoding::Latin1, true, l) == AG4_LIMIT_EXCEEDED);
    CHECK(pt_status(three, {pt_remove(1)}, ChunkOrder::Little, Encoding::Latin1, true, l) == AG4_OK);   // two are left
    l.max_items_per_tag = 3;
    CHECK(pt_status(three, {pt_set("INAM", "z")}, ChunkOrder::Little, Encoding::Latin1, true, l) == AG4_OK);
    CHECK(pt_status(three, {pt_set("IKEY", "z")}, ChunkOrder::Little, Encoding::Latin1, true, l) == AG4_LIMIT_EXCEEDED);   // a fourth
    Limits small;
    small.max_tag_size = 20;
    CHECK(pt_status(three, {pt_set("INAM", "z")}, ChunkOrder::Little, Encoding::Latin1, true, small) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("riff info changes: the ID checks", "[riff-info-write]") {
    CHECK(info_valid_id("INAM"));
    CHECK(info_valid_id("AB  "));
    CHECK(info_valid_id("IKEY"));
    CHECK(info_valid_id("A-CD"));
    CHECK_FALSE(info_valid_id(""));
    CHECK_FALSE(info_valid_id("ABC"));
    CHECK_FALSE(info_valid_id("A B "));
    CHECK_FALSE(info_valid_id(std::string_view("A\x7F  ", 4)));
    CHECK_FALSE(info_valid_id("\xC3\x84" "BCD"));   // UTF-8 ÄBCD: five bytes
    CHECK_FALSE(info_valid_id("    "));
    CHECK_FALSE(info_valid_id(" ABC"));
    CHECK_FALSE(info_valid_id(std::string_view("AB\0D", 4)));
    CHECK(info_new_id("INAM"));
    CHECK(info_new_id("AB  "));
    CHECK(info_new_id("IKEY"));
    CHECK(info_new_id("abc1"));
    CHECK_FALSE(info_new_id(""));
    CHECK_FALSE(info_new_id("ABC"));
    CHECK_FALSE(info_new_id("A B "));
    CHECK_FALSE(info_new_id(std::string_view("A\x7F  ", 4)));
    CHECK_FALSE(info_new_id("\xC3\x84" "BCD"));
    CHECK_FALSE(info_new_id("A-CD"));
    CHECK_FALSE(info_new_id("    "));
    for (const char* id : {"IARL", "IART", "ICMS", "ICMT", "ICOP", "ICRD", "ICRP", "IDIM", "IDPI", "IENG", "IGNR", "IKEY", "ILGT", "IMED", "INAM", "IPLT", "IPRD",
                           "ISBJ", "ISFT", "ISHP", "ISRC", "ISRF", "ITCH", "ISMP", "IDIT"}) {
        INFO(id);
        CHECK(info_registered_id(id));
    }
    CHECK_FALSE(info_registered_id("IXXX"));
    CHECK_FALSE(info_registered_id("inam"));
    CHECK_FALSE(info_registered_id(""));
}

TEST_CASE("riff info changes: the encoding - an unsupported code page refuses a set and allows a removal; Latin-1 cannot hold every value", "[riff-info-write]") {
    const Bytes list = pt_hex("4c49535418000000494e464f494e414d02000000610049415254020000006200");   // INAM a, IART b
    CHECK(pt_status(list, {pt_set("INAM", "x")}, ChunkOrder::Little, Encoding::Latin1, false) == AG4_UNSUPPORTED);
    CHECK(pt_status(list, {pt_field(Field::Title, "x")}, ChunkOrder::Little, Encoding::Latin1, false) == AG4_UNSUPPORTED);
    CHECK(pt_status(list, {pt_replace(1, "x")}, ChunkOrder::Little, Encoding::Latin1, false) == AG4_UNSUPPORTED);
    CHECK(pt_build(list, {pt_remove(1)}, ChunkOrder::Little, Encoding::Latin1, false).chunk == pt_hex("4c4953540e000000494e464f49415254020000006200"));
    CHECK(pt_build(list, {pt_field_remove(Field::Artist)}, ChunkOrder::Little, Encoding::Latin1, false).chunk == pt_hex("4c4953540e000000494e464f494e414d020000006100"));
    // the euro sign is no Latin-1 character, a NUL and a bad UTF-8 sequence are no value at all
    CHECK(pt_status(list, {pt_set("INAM", "\xE2\x82\xAC")}) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(pt_status(list, {pt_field(Field::Title, "\xE2\x82\xAC")}) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(pt_status(list, {pt_replace(1, "\xE2\x82\xAC")}) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(pt_status(list, {pt_set("INAM", "\xC3")}) == AG4_VALUE_NOT_REPRESENTABLE);
    ItemChange nul = std::get<ItemChange>(pt_set("INAM", ""));
    nul.text = std::string("a\0b", 3);
    CHECK(pt_status(list, {nul}) == AG4_VALUE_NOT_REPRESENTABLE);
    // Windows-1252 holds it, as a byte
    CHECK(pt_build(list, {pt_set("INAM", "\xE2\x82\xAC")}, ChunkOrder::Little, Encoding::Windows1252).chunk ==
          pt_hex("4c49535418000000494e464f494e414d02000000800049415254020000006200"));
    // Latin-1 and the umlaut
    CHECK(pt_build(list, {pt_set("INAM", "\xC3\xA4")}).chunk == pt_hex("4c49535418000000494e464f494e414d02000000e40049415254020000006200"));
}

TEST_CASE("riff info changes: a damaged list can be removed, not changed", "[riff-info-write]") {
    using testsupport::riffb::detail::chunk_bytes;
    rb::Chunk clamped = rb::zstr("INAM", "x");
    clamped.declared_size = 100;   // runs past the end of the list
    const Bytes list = chunk_bytes(rb::list("INFO", {rb::zstr("IART", "a"), clamped}), false);
    const TagInstance tag = pt_read(list, ChunkOrder::Little);
    REQUIRE(tag.damaged);
    CHECK(pt_status(list, {pt_set("IART", "b")}) == AG4_UNSUPPORTED);
    CHECK(pt_status(list, {pt_field(Field::Artist, "b")}) == AG4_UNSUPPORTED);
    CHECK(pt_status(list, {pt_remove(1)}) == AG4_UNSUPPORTED);
    CHECK_THROWS_AS(info_live_entries(&tag, {pt_set("IART", "b")}), Failure);
}

TEST_CASE("riff info changes: info_live_entries after a field set and a field removal", "[riff-info-write]") {
    const Bytes list = pt_hex("4c49535422000000494e464f49415254020000006100494e414d02000000740049415254020000006200");   // IART a, INAM t, IART b
    const TagInstance tag = pt_read(list, ChunkOrder::Little);

    const std::vector<InfoLiveEntry> plain = info_live_entries(&tag, {});
    REQUIRE(plain.size() == 3);
    CHECK(plain[0].id == "IART");
    CHECK(plain[0].ids == std::vector<uint64_t>{1});
    CHECK_FALSE(plain[0].dropped);
    CHECK(plain[1].id == "INAM");
    CHECK(plain[2].ids == std::vector<uint64_t>{3});

    const std::vector<InfoLiveEntry> set = info_live_entries(&tag, {pt_field(Field::Artist, "c")});
    REQUIRE(set.size() == 3);
    CHECK(set[0].ids == std::vector<uint64_t>{1});
    CHECK_FALSE(set[0].dropped);
    CHECK_FALSE(set[1].dropped);
    CHECK(set[2].id == "IART");
    CHECK(set[2].ids == std::vector<uint64_t>{3});
    CHECK(set[2].dropped);

    const std::vector<InfoLiveEntry> gone = info_live_entries(&tag, {pt_field_remove(Field::Artist)});
    REQUIRE(gone.size() == 3);
    CHECK(gone[0].dropped);
    CHECK_FALSE(gone[1].dropped);
    CHECK(gone[2].dropped);

    // an item removal takes the entry out; a SetText that made a subchunk names it; a SetText that found one adds its target
    const std::vector<InfoLiveEntry> items = info_live_entries(&tag, {pt_remove(2), pt_set("IKEY", "x", 90), pt_set("IART", "y", 91)});
    REQUIRE(items.size() == 3);
    CHECK(items[0].ids == (std::vector<uint64_t>{1, 91}));
    CHECK(items[1].ids == std::vector<uint64_t>{3});
    CHECK(items[2].id == "IKEY");
    CHECK(items[2].ids == std::vector<uint64_t>{90});

    // a new list
    const std::vector<InfoLiveEntry> fresh = info_live_entries(nullptr, {pt_field(Field::Title, "t"), pt_set("IKEY", "x", 5)});
    REQUIRE(fresh.size() == 2);
    CHECK(fresh[0].id == "INAM");
    CHECK(fresh[0].ids.empty());
    CHECK(fresh[1].ids == std::vector<uint64_t>{5});

    // the replay fails as the codec does for P3
    CHECK_THROWS_AS(info_live_entries(&tag, {pt_field(Field::Artist, "c"), pt_replace(3, "d")}), Failure);
}

// ---- the fix wave of the whole-branch review

TEST_CASE("riff info changes: a list with an odd declared size is copied when the changes change nothing (I1)", "[riff-info-write]") {
    // LIST 15: INFO, INAM 3 "xy\0", and no pad byte inside the list (the pad byte of the LIST lies behind it)
    const Bytes little = pt_hex("4c4953540f000000494e464f494e414d03000000787900");
    const Bytes big = pt_hex("4c495354" "0000000f" "494e464f" "494e414d" "00000003" "787900");
    for (const bool is_big : {false, true}) {
        INFO(std::string(is_big ? "RIFX" : "RIFF"));
        const Bytes& list = is_big ? big : little;
        const ChunkOrder order = is_big ? ChunkOrder::Big : ChunkOrder::Little;
        const InfoChangesBuilt same = pt_build(list, {pt_set("INAM", "xy")}, order);
        CHECK(same.unchanged);
        CHECK(same.warnings.empty());
        CHECK(pt_build(list, {pt_field(Field::Title, "xy")}, order).unchanged);
        CHECK(pt_build(list, {}, order).unchanged);
        CHECK(pt_build(list, {pt_set("INAM", "u"), pt_set("INAM", "xy")}, order).unchanged);   // changed and changed back
        CHECK_FALSE(pt_build(list, {pt_set("INAM", "xz")}, order).unchanged);
        CHECK_FALSE(pt_build(list, {pt_set("IKEY", "x")}, order).unchanged);
        CHECK_FALSE(pt_build(list, {pt_remove(1)}, order).unchanged);
        CHECK_FALSE(pt_build(list, {pt_field_remove(Field::Title)}, order).unchanged);
    }
    // bytes behind the NUL: the text is "xy", the subchunk holds 5 bytes; the same text leaves it as it is
    const Bytes behind = pt_hex("4c49535411000000494e464f494e414d050000007879007a7a");
    CHECK(pt_build(behind, {pt_set("INAM", "xy")}).unchanged);
    CHECK_FALSE(pt_build(behind, {pt_set("INAM", "xz")}).unchanged);
    // a field set that drops the second subchunk of its ID is a change, also with the text the first one has
    const Bytes two = pt_hex("4c49535418000000494e464f4941525402000000610049415254020000006200");
    CHECK_FALSE(pt_build(two, {pt_field(Field::Artist, "a")}).unchanged);
}

TEST_CASE("riff info changes: the warnings of the final state - a removal takes back what a set warned about (M3)", "[riff-info-write]") {
    const Bytes one = pt_hex("4c4953540e000000494e464f494e414d020000006100");                                             // INAM a
    const Bytes two = pt_hex("4c49535422000000494e464f49415254020000006100494e414d02000000740049415254020000006200");   // IART a, INAM t, IART b
    // not registered: the new subchunk is removed again by its ID
    CHECK(pt_build(one, {pt_set("IXYZ", "x", 77), pt_remove(77)}).warnings.empty());
    CHECK(pt_build(one, {pt_set("IXYZ", "x", 77), pt_remove(77)}).chunk == one);
    // still there at the end: one warning, whatever else was changed
    const InfoChangesBuilt kept = pt_build(one, {pt_set("IXYZ", "x"), pt_set("INAM", "b")});
    REQUIRE(kept.warnings.size() == 1);
    CHECK(kept.warnings[0] == "the INFO ID IXYZ is not registered in RIFF 1.0");
    // further subchunks: the field removal takes them away with the first
    CHECK(pt_build(two, {pt_set("IART", "c"), pt_field_remove(Field::Artist)}).warnings.empty());
    // a field set drops the others
    CHECK(pt_build(two, {pt_set("IART", "c"), pt_field(Field::Artist, "d")}).warnings.empty());
    // the subchunk the call changed is removed by its ID
    CHECK(pt_build(two, {pt_set("IART", "c", 77), pt_remove(77)}).warnings.empty());
    // the other one of the pair is removed by its ID: none is left beside the changed one
    CHECK(pt_build(two, {pt_set("IART", "c"), pt_remove(3)}).warnings.empty());
    // still two at the end: the warning stays, once
    const InfoChangesBuilt more = pt_build(two, {pt_set("IART", "c"), pt_set("INAM", "u")});
    REQUIRE(more.warnings.size() == 1);
    CHECK(more.warnings[0] == "the INFO list holds 1 further subchunks IART: only the first was changed");
}

// ---- pictures (step 5, P4, P18): an INFO list takes no AddPicture; the call layer excludes it, the codec refuses it as an internal error

TEST_CASE("riff info changes: an AddPicture is an internal error, a withdrawn one is skipped", "[riff-info-write][picture]") {
    const MemorySource none{Bytes{}};
    ItemChange add;
    add.op = ItemOp::AddPicture;
    add.target = 100;
    add.key = "APIC";
    add.bytes = {std::byte{1}};
    add.picture.mime = "image/png";
    add.picture.format = ImageFormat::Png;
    try {
        (void)build_riff_info_changes(nullptr, none, {add}, Encoding::Latin1, true, ChunkOrder::Little, Limits{});
        FAIL("an AddPicture is refused");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INTERNAL);
        CHECK(std::string(f.what()) == "a picture cannot be written into this tag");
    }
    add.withdrawn = true;
    const InfoChangesBuilt skipped = build_riff_info_changes(nullptr, none, {add}, Encoding::Latin1, true, ChunkOrder::Little, Limits{});
    const InfoChangesBuilt empty = build_riff_info_changes(nullptr, none, {}, Encoding::Latin1, true, ChunkOrder::Little, Limits{});
    CHECK(skipped.chunk == empty.chunk);
    // an existing list: refused, and with a withdrawn one the list is as it was
    using testsupport::riffb::detail::chunk_bytes;
    const Bytes list = chunk_bytes(rb::list("INFO", {rb::zstr("IART", "a")}, false), false);
    CHECK(pt_status(list, {TagChange(add)}) == AG4_OK);
    CHECK(pt_build(list, {TagChange(add)}).unchanged);
    add.withdrawn = false;
    CHECK(pt_status(list, {TagChange(add)}) == AG4_INTERNAL);
}

// ---- step 6c.1 (plan 2026-11-14): a batch of the resolver inside the replay writes with the rules of build_riff_info, so that a batch alone on the list as
// read equals build_riff_info byte for byte: over every case above that calls build_riff_info, strict (role Primary) and with skip_unrepresentable (role
// Secondary), the chunk, the warnings and a refusal's status and message are compared.

namespace {

struct InfoOutcome {
    Bytes chunk;
    std::vector<std::string> warnings;
    ag4_status status = AG4_OK;
    std::string message;
};

template <class F>
InfoOutcome info_outcome(F&& build) {
    InfoOutcome o;
    try {
        auto built = build();
        o.chunk = built.chunk;
        o.warnings = built.warnings;
    } catch (const Failure& f) {
        o.status = f.status();
        o.message = f.what();
    }
    return o;
}

// build_riff_info against the replay of one batch, in both roles; `what` names the case.
void same_as_build_riff_info(const TagInstance* tag, const ByteSource& src, const EditSet& edits, Encoding enc, ChunkOrder order, const std::string& what) {
    for (const bool skip : {false, true}) {
        INFO(what << (skip ? " (Secondary, skip_unrepresentable)" : " (Primary, strict)"));
        const InfoOutcome field = info_outcome([&] { return build_riff_info(tag, src, edits, enc, order, skip); });
        ResolvedBatch b;
        b.edits = edits;
        b.taken = edits;
        b.role = skip ? BatchRole::Secondary : BatchRole::Primary;
        const std::vector<TagChange> changes{b};
        const InfoOutcome batch = info_outcome([&] { return build_riff_info_changes(tag, src, changes, enc, true, order, Limits{}); });
        CHECK(batch.status == field.status);
        CHECK(batch.message == field.message);
        CHECK(batch.chunk == field.chunk);
        CHECK(batch.warnings == field.warnings);
    }
}

}  // namespace

TEST_CASE("riff info changes: a batch of the resolver alone equals build_riff_info byte for byte, over the cases of build_riff_info (6c.1)", "[riff-info-write][set-field]") {
    const MemorySource none{Bytes{}};
    // a new list with one title, little and big endian
    same_as_build_riff_info(nullptr, none, set(Field::Title, "Ab"), Encoding::Latin1, ChunkOrder::Little, "new list, Title");
    same_as_build_riff_info(nullptr, none, set(Field::Title, "Ab"), Encoding::Latin1, ChunkOrder::Big, "new list, Title, big endian");
    {   // unchanged subchunks copied, also unknown IDs; an edit replaces the first of its ID
        const Bytes file = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16),
                                                     rb::list("INFO", {rb::Chunk{"INAM", b(std::string("Old\0", 4)), {}}, rb::Chunk{"ICMT", b(std::string("c\0", 2)), {}},
                                                                       rb::Chunk{"IXYZ", b(std::string("?\0", 2)), {}}, rb::Chunk{"INAM", b(std::string("Second\0", 7)), {}}}),
                                                     rb::Chunk{"data", Bytes(16), {}}});
        wavwrite::Wav w(file);
        const MemorySource src = w.source();
        same_as_build_riff_info(w.info_tag(), src, set(Field::Title, "New"), Encoding::Latin1, ChunkOrder::Little, "INAM twice, Title");
        same_as_build_riff_info(w.info_tag(), src, set(Field::Title, "Old"), Encoding::Latin1, ChunkOrder::Little, "INAM twice, Title as it is");
    }
    {   // appended, removed, no subchunk left
        wavwrite::Wav w(wav_with_info({rb::Chunk{"INAM", b(std::string("T\0", 2)), {}}, rb::Chunk{"IART", b(std::string("A\0", 2)), {}}}));
        const MemorySource src = w.source();
        same_as_build_riff_info(w.info_tag(), src, set(Field::Album, "X"), Encoding::Latin1, ChunkOrder::Little, "Album appended");
        EditSet drop;
        drop.remove(Field::Title);
        same_as_build_riff_info(w.info_tag(), src, drop, Encoding::Latin1, ChunkOrder::Little, "Title removed");
        drop.remove(Field::Artist);
        same_as_build_riff_info(w.info_tag(), src, drop, Encoding::Latin1, ChunkOrder::Little, "Title and Artist removed");
        EditSet several;
        several.set(Field::Genre, "g");
        several.remove(Field::Title);
        several.set(Field::Artist, "B");
        several.set(Field::Comment, "c");
        same_as_build_riff_info(w.info_tag(), src, several, Encoding::Latin1, ChunkOrder::Little, "several");
    }
    {   // Year and Date share ICRD
        wavwrite::Wav full(wav_with_info({rb::Chunk{"ICRD", b(std::string("1999-05-03\0", 11)), {}}}));
        const MemorySource src = full.source();
        same_as_build_riff_info(full.info_tag(), src, set(Field::Year, "2001"), Encoding::Latin1, ChunkOrder::Little, "Year in front of a date");
        EditSet both;
        both.set(Field::Year, "2001");
        both.set(Field::Date, "2002-01-02");
        same_as_build_riff_info(full.info_tag(), src, both, Encoding::Latin1, ChunkOrder::Little, "Year and Date: Date wins");
        EditSet date_first;   // Date in front of Year in the batch: Date still wins (Year is left out, not written over it)
        date_first.set(Field::Date, "2002-01-02");
        date_first.set(Field::Year, "2001");
        same_as_build_riff_info(full.info_tag(), src, date_first, Encoding::Latin1, ChunkOrder::Little, "Date and Year: Date wins");
        EditSet removed;
        removed.set(Field::Year, "2001");
        removed.remove(Field::Date);
        same_as_build_riff_info(full.info_tag(), src, removed, Encoding::Latin1, ChunkOrder::Little, "Year and a Date removal");
        same_as_build_riff_info(full.info_tag(), src, set(Field::Year, "20011"), Encoding::Latin1, ChunkOrder::Little, "a Year of five digits");
        wavwrite::Wav text(wav_with_info({rb::Chunk{"ICRD", b(std::string("May 1999\0", 9)), {}}}));
        const MemorySource tsrc = text.source();
        same_as_build_riff_info(text.info_tag(), tsrc, set(Field::Year, "2001"), Encoding::Latin1, ChunkOrder::Little, "Year in front of a text");
    }
    // the encoding: an unrepresentable value refuses (strict) or is skipped with a warning
    same_as_build_riff_info(nullptr, none, set(Field::Title, "\xE2\x82\xAC"), Encoding::Latin1, ChunkOrder::Little, "a Euro sign in Latin-1");
    same_as_build_riff_info(nullptr, none, set(Field::Title, "\xE2\x82\xAC"), Encoding::Windows1252, ChunkOrder::Little, "a Euro sign in Windows-1252");
    same_as_build_riff_info(nullptr, none, set(Field::Title, "\xE2\x82\xAC"), Encoding::Utf8, ChunkOrder::Little, "a Euro sign in UTF-8");
    {
        EditSet e;
        e.set(Field::Title, "\xE2\x82\xAC");
        e.set(Field::Artist, "plain");
        e.set(Field::Album, "\xC3\xA4");
        same_as_build_riff_info(nullptr, none, e, Encoding::Latin1, ChunkOrder::Little, "one value Latin-1 cannot hold among others");
    }
    {   // a line break as it is; fields INFO lacks are ignored
        EditSet e;
        e.set(Field::Comment, "a\nb");
        e.set(Field::Track, "5");
        same_as_build_riff_info(nullptr, none, e, Encoding::Latin1, ChunkOrder::Little, "a comment with a line break and a Track");
    }
}

TEST_CASE("riff info changes: a batch of the resolver beside changes per tag, and the code page without an encoding (6c.1)", "[riff-info-write][set-field]") {
    using testsupport::riffb::detail::chunk_bytes;
    const Bytes list = chunk_bytes(rb::list("INFO", {rb::zstr("INAM", "t"), rb::zstr("ICRD", "1999-05-03")}, false), false);
    ResolvedBatch year;
    year.edits.set(Field::Year, "2001");
    year.taken = year.edits;
    year.role = BatchRole::Primary;
    // a set by key of ICRD before the batch: the batch's Year rule reads the value the set left
    const InfoChangesBuilt after_set = pt_build(list, {pt_set("ICRD", "1987-01-02"), TagChange(year)});
    CHECK(after_set.chunk == chunk_bytes(rb::list("INFO", {rb::zstr("INAM", "t"), rb::zstr("ICRD", "2001-01-02")}, false), false));
    // the batch, then a field change per tag: the later call wins
    const InfoChangesBuilt later = pt_build(list, {TagChange(year), pt_field(Field::Date, "2010")});
    CHECK(later.chunk == chunk_bytes(rb::list("INFO", {rb::zstr("INAM", "t"), rb::zstr("ICRD", "2010")}, false), false));
    // the moved values of `taken` are written with the batch (E1)
    ResolvedBatch moved;
    moved.edits.set(Field::Title, "T");
    moved.taken = moved.edits;
    moved.taken.set(Field::Artist, "from ID3v1");
    const InfoChangesBuilt with_moved = pt_build(list, {TagChange(moved)});
    CHECK(with_moved.chunk == chunk_bytes(rb::list("INFO", {rb::zstr("INAM", "T"), rb::zstr("ICRD", "1999-05-03"), rb::zstr("IART", "from ID3v1")}, false), false));
    // a code page without an encoding: a sync (Secondary) writes the removals alone and warns for each value set; the call per tag refuses the set
    ResolvedBatch sync;
    sync.edits.set(Field::Title, "x");
    sync.edits.remove(Field::Date);
    sync.taken = sync.edits;
    sync.role = BatchRole::Secondary;
    const InfoChangesBuilt unsupported = pt_build(list, {TagChange(sync)}, ChunkOrder::Little, Encoding::Latin1, false);
    CHECK(unsupported.chunk == chunk_bytes(rb::list("INFO", {rb::zstr("INAM", "t")}, false), false));
    CHECK(unsupported.warnings == std::vector<std::string>{"the INFO list keeps its old Title: the code page of its CSET chunk is not supported"});
    CHECK(pt_status(list, {pt_field(Field::Title, "x")}, ChunkOrder::Little, Encoding::Latin1, false) == AG4_UNSUPPORTED);
    // a batch rewrites a value set to what it was (build_riff_info has no set-back rule): the list is not "unchanged"
    ResolvedBatch same;
    same.edits.set(Field::Title, "t");
    same.taken = same.edits;
    CHECK(!pt_build(list, {TagChange(same)}).unchanged);
    CHECK(pt_build(list, {pt_field(Field::Title, "t")}).unchanged);
}