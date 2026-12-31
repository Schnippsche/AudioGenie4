// SPDX-License-Identifier: LGPL-2.1-or-later
// M4 AIFF Task 2: the bytes of the text chunks and of COMT, by hand from AIFF 1.3.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "support/aiff_write_checks.hpp"
#include "tags/aiff_text_write.hpp"
#include "write/aiff_plan.hpp"

#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {
Bytes h(std::initializer_list<int> v) {
    Bytes o;
    for (int x : v) o.push_back(static_cast<std::byte>(x));
    return o;
}
}  // namespace

TEST_CASE("aiff text: the IDs of the general fields (A6: a new Comment is an ANNO)", "[aifftext]") {
    CHECK(*aiff_text_id(Field::Title) == "NAME");
    CHECK(*aiff_text_id(Field::Artist) == "AUTH");
    CHECK(*aiff_text_id(Field::Copyright) == "(c) ");
    CHECK(*aiff_text_id(Field::Comment) == "ANNO");
    CHECK_FALSE(aiff_text_id(Field::Album));
    CHECK_FALSE(aiff_text_id(Field::Year));
}

TEST_CASE("aiff text: only 0x01 to 0x7F is written (A5)", "[aifftext]") {
    CHECK(aiff_text_holds("Plain ~ text\n"));
    CHECK(aiff_text_holds(""));
    CHECK_FALSE(aiff_text_holds("M\xC3\xBCller"));
    CHECK_FALSE(aiff_text_holds(std::string("a\0b", 3)));
}

TEST_CASE("aiff text: an even value has no pad byte and no terminator, an odd one has a pad byte outside its size (S1, S6)", "[aifftext]") {
    CHECK(aiff_text_chunk("NAME", "ab") == h({'N', 'A', 'M', 'E', 0, 0, 0, 2, 'a', 'b'}));
    CHECK(aiff_text_chunk("(c) ", "abc") == h({'(', 'c', ')', ' ', 0, 0, 0, 3, 'a', 'b', 'c', 0}));
}

TEST_CASE("aiff text: the first comment changes, its time stamp and marker and everything behind it stay (S8)", "[aifftext]") {
    // numComments 2; comment 1: time 0x01020304, marker 5, "abc" + pad; comment 2: time 9, marker 0, "xy"
    const Bytes payload = h({0, 2, 1, 2, 3, 4, 0, 5, 0, 3, 'a', 'b', 'c', 0, 0, 0, 0, 9, 0, 0, 0, 2, 'x', 'y'});
    CHECK(aiff_comt_comments(payload) == 2);
    CHECK(aiff_comt_with_first(payload, "n") == h({'C', 'O', 'M', 'T', 0, 0, 0, 22, 0, 2, 1, 2, 3, 4, 0, 5, 0, 1, 'n', 0, 0, 0, 0, 9, 0, 0, 0, 2, 'x', 'y'}));
}

TEST_CASE("aiff text: a COMT without a readable first comment is refused and counts no comment when too short", "[aifftext]") {
    CHECK(aiff_comt_comments(h({0})) == 0);
    const Bytes cut = h({0, 1, 0, 0, 0, 0, 0, 0, 0, 9, 'a'});
    REQUIRE_THROWS_AS(aiff_comt_with_first(cut, "n"), Failure);
}

TEST_CASE("aiff text: a COMT too short for the head of its first comment is refused as unsupported", "[aifftext]") {
    // numComments 1 and 7 of the 8 bytes of timeStamp, marker and count: 9 bytes, one short of the 10 of AIFF 1.3
    const Bytes nine = h({0, 1, 0, 0, 0, 0, 0, 0, 0});
    ag4_status status = AG4_OK;
    try {
        (void)aiff_comt_with_first(nine, "n");
    } catch (const Failure& f) {
        status = f.status();
    }
    CHECK(status == AG4_UNSUPPORTED);
    // ten bytes are a comment of no text
    CHECK(aiff_comt_with_first(h({0, 1, 0, 0, 0, 1, 0, 2, 0, 0}), "ab") == h({'C', 'O', 'M', 'T', 0, 0, 0, 12, 0, 1, 0, 0, 0, 1, 0, 2, 0, 2, 'a', 'b'}));
}

TEST_CASE("aiff text: the pad byte of an odd first comment goes with it, the next comment keeps its place behind the new text (S8)", "[aifftext]") {
    // numComments 2; comment 1: time 1, marker 0, "abc" + pad; comment 2: time 2, marker 0, "z" + pad
    const Bytes payload = h({0, 2, 0, 0, 0, 1, 0, 0, 0, 3, 'a', 'b', 'c', 0, 0, 0, 0, 2, 0, 0, 0, 1, 'z', 0});
    // an even value has no pad byte: 24 bytes of payload
    CHECK(aiff_comt_with_first(payload, "wxyz") ==
          h({'C', 'O', 'M', 'T', 0, 0, 0, 24, 0, 2, 0, 0, 0, 1, 0, 0, 0, 4, 'w', 'x', 'y', 'z', 0, 0, 0, 2, 0, 0, 0, 1, 'z', 0}));
    // the same length with its pad byte: the bytes behind are where they were
    CHECK(aiff_comt_with_first(payload, "def") ==
          h({'C', 'O', 'M', 'T', 0, 0, 0, 24, 0, 2, 0, 0, 0, 1, 0, 0, 0, 3, 'd', 'e', 'f', 0, 0, 0, 0, 2, 0, 0, 0, 1, 'z', 0}));
}

// ---- writing per tag (step 4c, Task 4): the changes per tag against the vectors of tools/check/riff_reference.py (--vectors-aiff-tags, the text cases)

namespace {

namespace rb = testsupport::riffb;
using aiffwrite::Aiff;
using aiffwrite::ParsedChunk;
using aiffwrite::parse_form;

Bytes tt_hex(std::string_view hex) {
    Bytes out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<std::byte>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
    return out;
}

struct TextVector {
    const char* name;
    const char* input;    // `<name>_input`: the run as stored (aiff_run_bytes)
    const char* result;   // `<name>`: the run after the changes (aiff_run_bytes of apply_aiff_text_changes)
};

// The output of `riff_reference.py --vectors-aiff-tags`: the text cases.
const TextVector kTextVectors[] = {
    {"title_set", "4e414d4500000001740041555448000000016100414e4e4f000000017800414e4e4f000000017900", "4e414d45000000016e0041555448000000016100414e4e4f000000017800414e4e4f000000017900"},
    {"title_new_at_end", "41555448000000016100", "415554480000000161004e414d45000000016e00"},
    {"title_remove", "4e414d4500000001740041555448000000016100414e4e4f000000017800414e4e4f000000017900", "41555448000000016100414e4e4f000000017800414e4e4f000000017900"},
    {"title_empty", "4e414d4500000001740041555448000000016100414e4e4f000000017800414e4e4f000000017900", "4e414d450000000041555448000000016100414e4e4f000000017800414e4e4f000000017900"},
    {"two_new_in_call_order", "414e4e4f000000017800", "414e4e4f000000017800415554480000000161004e414d45000000017400"},
    {"comment_anno_drops_others", "4e414d4500000001740041555448000000016100414e4e4f000000017800414e4e4f000000017900", "4e414d4500000001740041555448000000016100414e4e4f000000016300"},
    {"comment_comt_drops_others", "4e414d45000000017400434f4d5400000016000200000064000000026331000000c8000300026332414e4e4f000000017800", "4e414d45000000017400434f4d540000000c000100000064000000017600"},
    {"comment_first_nonempty_anno", "414e4e4f00000000414e4e4f000000017800", "414e4e4f000000016300"},
    {"comment_empty_comt_stays", "434f4d54000000020000414e4e4f000000017800", "434f4d54000000020000414e4e4f000000016300"},
    {"comment_new_anno", "4e414d45000000017400", "4e414d45000000017400414e4e4f000000016300"},
    {"comment_empty_value", "4e414d4500000001740041555448000000016100414e4e4f000000017800414e4e4f000000017900", "4e414d4500000001740041555448000000016100414e4e4f00000000"},
    {"comment_remove", "4e414d45000000017400434f4d5400000016000200000064000000026331000000c8000300026332414e4e4f000000017800", "4e414d45000000017400"},
    {"comment_remove_drops_empty_comt", "4e414d45000000017400434f4d54000000020000", "4e414d45000000017400"},
    {"set_anno_first", "4e414d4500000001740041555448000000016100414e4e4f000000017800414e4e4f000000017900", "4e414d4500000001740041555448000000016100414e4e4f000000017a00414e4e4f000000017900"},
    {"set_anno_new", "4e414d45000000017400", "4e414d45000000017400414e4e4f000000017a00"},
    {"set_comt_first_keeps_stamp", "4e414d45000000017400434f4d5400000016000200000064000000026331000000c8000300026332414e4e4f000000017800", "4e414d45000000017400434f4d5400000016000200000064000000017a00000000c8000300026332414e4e4f000000017800"},
    {"set_comt_into_empty", "4e414d45000000017400434f4d54000000020000", "4e414d45000000017400434f4d540000000c0001e0a1b2c3000000017a00"},
    {"set_comt_new_at_end", "4e414d45000000017400414e4e4f000000017800", "4e414d45000000017400414e4e4f000000017800434f4d540000000c0001e0a1b2c3000000017a00"},
    {"append_comt", "4e414d45000000017400434f4d5400000016000200000064000000026331000000c8000300026332414e4e4f000000017800", "4e414d45000000017400434f4d5400000020000300000064000000026331000000c8000300026332e0a1b2c3000000026333414e4e4f000000017800"},
    {"append_anno_behind_last_anno", "414e4e4f0000000178004e414d45000000017400414e4e4f00000001790041555448000000016100", "414e4e4f0000000178004e414d45000000017400414e4e4f000000017900414e4e4f00000001770041555448000000016100"},
    {"replace_comment_keeps_stamp", "4e414d45000000017400434f4d5400000016000200000064000000026331000000c8000300026332414e4e4f000000017800", "4e414d45000000017400434f4d5400000016000200000064000000026331000000c8000300017100414e4e4f000000017800"},
    {"remove_comment", "4e414d45000000017400434f4d5400000016000200000064000000026331000000c8000300026332414e4e4f000000017800", "4e414d45000000017400434f4d540000000c0001000000c8000300026332414e4e4f000000017800"},
    {"remove_last_comment_drops_chunk", "4e414d45000000017400434f4d540000000c000100000001000000016300", "4e414d45000000017400"},
    {"remove_all", "4e414d45000000017400", ""},
    {"comt_trailing_bytes_kept", "434f4d5400000018000200000001000000016100000000020000000262620102", "434f4d5400000018000200000001000000016100000000020000000163000102"},
    {"comt_without_last_pad_copied", "4e414d45000000017400434f4d540000000d0001000000010000000361626300", "4e414d45000000016e00434f4d540000000d0001000000010000000361626300"},
    {"set_back_to_value_before_nul", "4e414d4500000006616263007a7a", "4e414d4500000006616263007a7a"},
    {"remove_dropped_is_nothing", "4e414d4500000001740041555448000000016100414e4e4f000000017800414e4e4f000000017900", "4e414d4500000001740041555448000000016100414e4e4f000000016300"},
    {"set_after_field_remove_makes_new", "4e414d4500000001740041555448000000016100414e4e4f000000017800414e4e4f000000017900", "41555448000000016100414e4e4f000000017800414e4e4f0000000179004e414d45000000016e00"},

    // stamp_epoch_1904 00000000
    // stamp_unix_epoch 7c25b080
    // stamp_before_overflow fffffffe
    // stamp_last_second ffffffff
    // stamp_overflow ffffffff
    // stamp_after_overflow ffffffff

};

constexpr uint32_t kStamp = 0xE0A1B2C3u;

const TextVector& tt_vector(std::string_view name) {
    for (const TextVector& v : kTextVectors)
        if (name == v.name) return v;
    throw std::runtime_error("no such vector");
}

// A run (chunks with their pad bytes) split into builder chunks.
std::vector<rb::Chunk> tt_chunks_of(const Bytes& run) {
    std::vector<rb::Chunk> out;
    size_t at = 0;
    while (at + 8 <= run.size()) {
        rb::Chunk c{std::string(reinterpret_cast<const char*>(run.data()) + at, 4), {}, std::nullopt};
        size_t size = 0;
        for (size_t i = 0; i < 4; ++i) size = (size << 8) | static_cast<size_t>(run[at + 4 + i]);
        c.payload.assign(run.begin() + static_cast<std::ptrdiff_t>(at + 8), run.begin() + static_cast<std::ptrdiff_t>(at + 8 + size));
        out.push_back(std::move(c));
        at += 8 + size + (size & 1u);
    }
    return out;
}

struct TextRun {
    Bytes file;
    std::unique_ptr<Aiff> aiff;
    const TagInstance* tag = nullptr;
    std::vector<AiffRunChunk> chunks;
};

// [COMM][run][SSND], or [COMM][SSND][run] with `at_end`; `strip_pad` cuts the pad byte of an odd last chunk off the file and the form size (D1).
TextRun tt_open(const Bytes& run, bool at_end = false, bool strip_pad = false) {
    std::vector<rb::Chunk> chunks = {rb::comm(1, 4, 8, 8000)};
    const std::vector<rb::Chunk> mine = tt_chunks_of(run);
    if (at_end) chunks.push_back(rb::ssnd(Bytes(4)));
    chunks.insert(chunks.end(), mine.begin(), mine.end());
    if (!at_end) chunks.push_back(rb::ssnd(Bytes(4)));
    TextRun r;
    r.file = rb::file(rb::Form::Aiff, chunks);
    if (strip_pad) {
        r.file.pop_back();
        const uint32_t size = static_cast<uint32_t>(r.file.size() - 8);
        for (size_t i = 0; i < 4; ++i) r.file[4 + i] = static_cast<std::byte>((size >> (24 - 8 * i)) & 0xFF);
    }
    r.aiff = std::make_unique<Aiff>(r.file);
    r.tag = r.aiff->text_tag();
    if (!r.tag) return r;
    for (const ParsedChunk& c : parse_form(r.aiff->bytes()).chunks)
        if (c.offset >= r.tag->range.offset && c.offset < r.tag->range.end()) r.chunks.push_back(AiffRunChunk{c.id, c.offset, c.size});
    return r;
}

// An item as the reader numbered it: chunk k of the run, and for a COMT its comment j.
struct Ref {
    size_t chunk = 0;
    std::optional<size_t> comment;
};

uint64_t tt_item(const TextRun& r, Ref ref) {
    if (ref.chunk >= r.chunks.size()) return 0xF00000;
    const uint64_t at = r.chunks[ref.chunk].offset;
    const uint64_t next = ref.chunk + 1 < r.chunks.size() ? r.chunks[ref.chunk + 1].offset : ~uint64_t{0};
    size_t seen = 0;
    for (const Item& i : r.tag->items) {
        if (!ref.comment) {
            if (i.key != "COMT" && i.raw.offset == at) return i.id;
        } else if (i.key == "COMT" && i.raw.offset > at && i.raw.offset < next) {
            if (seen++ == *ref.comment) return i.id;
        }
    }
    return 0xF00000;
}

struct TStep {
    enum class Kind { Field, FieldRemove, Set, Append, Replace, Remove };
    Kind kind = Kind::Set;
    Field field = Field::None;
    std::string key;
    std::string text;
    Ref ref;
    uint64_t target = 0;
};

TStep fld(Field f, const char* v) { return TStep{TStep::Kind::Field, f, {}, v, {}, 0}; }
TStep fld_rm(Field f) { return TStep{TStep::Kind::FieldRemove, f, {}, {}, {}, 0}; }
TStep set(const char* key, std::string text, uint64_t target = 0) { return TStep{TStep::Kind::Set, Field::None, key, std::move(text), {}, target}; }
TStep app(Ref r, const char* v) { return TStep{TStep::Kind::Append, Field::None, {}, v, r, 0}; }
TStep rep(Ref r, const char* v) { return TStep{TStep::Kind::Replace, Field::None, {}, v, r, 0}; }
TStep rm(Ref r) { return TStep{TStep::Kind::Remove, Field::None, {}, {}, r, 0}; }
// by the provisional ID of an item this set made
TStep rep_id(uint64_t id, const char* v) { return TStep{TStep::Kind::Replace, Field::None, {}, v, {}, id}; }
TStep rm_id(uint64_t id) { return TStep{TStep::Kind::Remove, Field::None, {}, {}, {}, id}; }

ItemChange item_set(const char* key, std::string text) {
    ItemChange c;
    c.op = ItemOp::SetText;
    c.key = key;
    c.text = std::move(text);
    return c;
}

std::vector<TagChange> tt_changes(const TextRun& r, const std::vector<TStep>& steps) {
    std::vector<TagChange> out;
    for (const TStep& s : steps) {
        switch (s.kind) {
            case TStep::Kind::Field: {
                FieldEdit e;
                e.field = s.field;
                e.value = s.text;
                out.emplace_back(e);
                break;
            }
            case TStep::Kind::FieldRemove: {
                FieldEdit e;
                e.field = s.field;
                out.emplace_back(e);
                break;
            }
            case TStep::Kind::Set: {
                ItemChange c;
                c.op = ItemOp::SetText;
                c.target = s.target;
                c.key = s.key;
                c.text = s.text;
                out.emplace_back(c);
                break;
            }
            case TStep::Kind::Append:
            case TStep::Kind::Replace:
            case TStep::Kind::Remove: {
                ItemChange c;
                c.op = s.kind == TStep::Kind::Append ? ItemOp::AppendText : s.kind == TStep::Kind::Replace ? ItemOp::ReplaceText : ItemOp::Remove;
                c.target = s.target != 0 ? s.target : tt_item(r, s.ref);
                c.text = s.text;
                out.emplace_back(c);
                break;
            }
        }
    }
    return out;
}

AiffTextBuilt tt_build(const TextRun& r, const std::vector<TStep>& steps, const Limits& limits = Limits{}) {
    const MemorySource src = r.aiff ? r.aiff->source() : MemorySource(std::span<const std::byte>());
    return build_aiff_text_changes(r.tag, r.chunks, src, tt_changes(r, steps), kStamp, limits);
}

ag4_status tt_status(const TextRun& r, const std::vector<TStep>& steps, const Limits& limits = Limits{}) {
    try {
        (void)tt_build(r, steps, limits);
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

// The status of the Failure that `call` throws, AG4_OK when it returns.
template <class F>
ag4_status status_of(F&& call) {
    try {
        (void)call();
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

struct TextCase {
    const char* name;
    std::vector<TStep> steps;
};

// The AIFF_TEXT_CASES of riff_reference.py with the items named by (chunk, comment) of the input.
const std::vector<TextCase>& tt_cases() {
    static const std::vector<TextCase> v = {
        {"title_set", {fld(Field::Title, "n")}},
        {"title_new_at_end", {fld(Field::Title, "n")}},
        {"title_remove", {fld_rm(Field::Title)}},
        {"title_empty", {fld(Field::Title, "")}},
        {"two_new_in_call_order", {fld(Field::Artist, "a"), fld(Field::Title, "t")}},
        {"comment_anno_drops_others", {fld(Field::Comment, "c")}},
        {"comment_comt_drops_others", {fld(Field::Comment, "v")}},
        {"comment_first_nonempty_anno", {fld(Field::Comment, "c")}},
        {"comment_empty_comt_stays", {fld(Field::Comment, "c")}},
        {"comment_new_anno", {fld(Field::Comment, "c")}},
        {"comment_empty_value", {fld(Field::Comment, "")}},
        {"comment_remove", {fld_rm(Field::Comment)}},
        {"comment_remove_drops_empty_comt", {fld_rm(Field::Comment)}},
        {"set_anno_first", {set("ANNO", "z")}},
        {"set_anno_new", {set("ANNO", "z")}},
        {"set_comt_first_keeps_stamp", {set("COMT", "z")}},
        {"set_comt_into_empty", {set("COMT", "z")}},
        {"set_comt_new_at_end", {set("COMT", "z")}},
        {"append_comt", {app({1, 0}, "c3")}},
        {"append_anno_behind_last_anno", {app({0, std::nullopt}, "w")}},
        {"replace_comment_keeps_stamp", {rep({1, 1}, "q")}},
        {"remove_comment", {rm({1, 0})}},
        {"remove_last_comment_drops_chunk", {rm({1, 0})}},
        {"remove_all", {rm({0, std::nullopt})}},
        {"comt_trailing_bytes_kept", {rep({0, 1}, "c")}},
        {"comt_without_last_pad_copied", {fld(Field::Title, "n")}},
        {"set_back_to_value_before_nul", {set("NAME", "abc")}},
        {"remove_dropped_is_nothing", {fld(Field::Comment, "c"), rm({3, std::nullopt})}},
        {"set_after_field_remove_makes_new", {fld_rm(Field::Title), set("NAME", "n")}},
    };
    return v;
}

const Bytes& tt_r1() {
    static const Bytes b = tt_hex(tt_vector("title_set").input);   // NAME t, AUTH a, ANNO x, ANNO y
    return b;
}
const Bytes& tt_r2() {
    static const Bytes b = tt_hex(tt_vector("set_comt_first_keeps_stamp").input);   // NAME t, COMT (100,0,c1) (200,3,c2), ANNO x
    return b;
}

}  // namespace

TEST_CASE("aiff text changes: the text cases of the Python reference, byte for byte", "[aiff-text-tags]") {
    REQUIRE(tt_cases().size() == 29);
    REQUIRE(sizeof(kTextVectors) / sizeof(kTextVectors[0]) == 29);
    for (const TextCase& c : tt_cases()) {
        INFO(c.name);
        const TextVector& v = tt_vector(c.name);
        const TextRun r = tt_open(tt_hex(v.input));
        REQUIRE(r.tag != nullptr);
        const AiffTextBuilt built = tt_build(r, c.steps);
        CHECK(built.run == tt_hex(v.result));
        // the IDs are those of the chunks of the run
        size_t n = 0;
        for (const rb::Chunk& k : tt_chunks_of(built.run)) {
            REQUIRE(n < built.ids.size());
            CHECK(built.ids[n] == k.id);
            ++n;
        }
        CHECK(built.ids.size() == n);
        CHECK((built.unchanged) == (std::string_view(c.name) == "set_back_to_value_before_nul"));
    }
}

TEST_CASE("aiff text changes: the refusals of the reference, with their statuses", "[aiff-text-tags]") {
    const TextRun r1 = tt_open(tt_r1());
    const TextRun r2 = tt_open(tt_r2());
    REQUIRE(r1.tag != nullptr);
    REQUIRE(r2.tag != nullptr);
    CHECK(tt_status(r1, {fld(Field::Comment, "c"), rep({3, std::nullopt}, "d")}) == AG4_UNSUPPORTED);   // replace_dropped_refused (P3)
    CHECK(tt_status(r2, {fld(Field::Comment, "v"), app({1, 1}, "d")}) == AG4_UNSUPPORTED);              // append_dropped_refused (P3)
    CHECK(tt_status(r1, {fld(Field::Album, "x")}) == AG4_UNSUPPORTED);                                  // field_album_refused
    CHECK(tt_status(r1, {set("APPL", "x")}) == AG4_INVALID_ARGUMENT);                                   // key_refused
    CHECK(tt_status(r1, {set("(c)", "x")}) == AG4_INVALID_ARGUMENT);                                    // key_without_blank_refused
    CHECK(tt_status(r1, {set("NAME", "caf\xC3\xA9")}) == AG4_VALUE_NOT_REPRESENTABLE);                  // non_ascii_refused
    CHECK(tt_status(r1, {set("NAME", std::string("a\0b", 3))}) == AG4_VALUE_NOT_REPRESENTABLE);         // nul_refused
    CHECK(tt_status(r2, {set("COMT", std::string(65536, 'x'))}) == AG4_VALUE_TOO_LARGE);                // comment_too_long_refused
    CHECK(tt_status(r2, {set("COMT", std::string(65535, 'x'))}) == AG4_OK);
    CHECK(tt_status(r1, {app({0, std::nullopt}, "x")}) == AG4_UNSUPPORTED);                             // append_on_name_refused
    CHECK(tt_status(r1, {rep({9, std::nullopt}, "x")}) == AG4_INTERNAL);                                // replace_unknown_refused: an item that names nothing
    // a comment above 65,535 bytes by every way that reaches a comment
    CHECK(tt_status(r2, {rep({1, 0}, "")}) == AG4_OK);
    CHECK(tt_status(r2, {fld(Field::Comment, "")}) == AG4_OK);
    ItemChange big = item_set("COMT", std::string(65536, 'x'));
    big.op = ItemOp::ReplaceText;
    big.target = tt_item(r2, {1, 0});
    const std::vector<TagChange> big_replace = {big};
    CHECK(status_of([&] { return build_aiff_text_changes(r2.tag, r2.chunks, r2.aiff->source(), big_replace, kStamp, Limits{}); }) == AG4_VALUE_TOO_LARGE);
    // SetBytes holds no text
    ItemChange bytes;
    bytes.op = ItemOp::SetBytes;
    bytes.key = "NAME";
    CHECK(status_of([&] { return build_aiff_text_changes(r1.tag, r1.chunks, r1.aiff->source(), std::vector<TagChange>{bytes}, kStamp, Limits{}); }) == AG4_UNSUPPORTED);
    // a description or a language
    ItemChange described = item_set("NAME", "x");
    described.description = "d";
    CHECK(status_of([&] { return build_aiff_text_changes(r1.tag, r1.chunks, r1.aiff->source(), std::vector<TagChange>{described}, kStamp, Limits{}); }) ==
          AG4_INVALID_ARGUMENT);
}

TEST_CASE("aiff text changes: the time stamp of Q10 for the six instants of the reference", "[aiff-text-tags]") {
    using namespace std::chrono;
    const auto at = [](int y, unsigned mo, unsigned d, int h, int mi, int s) {
        return system_clock::time_point(sys_days{year{y} / month{mo} / day{d}} + hours{h} + minutes{mi} + seconds{s});
    };
    CHECK(aiff_time_stamp(at(1904, 1, 1, 0, 0, 0)) == 0x00000000u);
    CHECK(aiff_time_stamp(at(1970, 1, 1, 0, 0, 0)) == 0x7C25B080u);   // 2,082,844,800: the published offset of the Macintosh epoch
    CHECK(aiff_time_stamp(at(2040, 2, 6, 6, 28, 14)) == 0xFFFFFFFEu);
    CHECK(aiff_time_stamp(at(2040, 2, 6, 6, 28, 15)) == 0xFFFFFFFFu);
    CHECK(aiff_time_stamp(at(2040, 2, 6, 6, 28, 16)) == 0xFFFFFFFFu);
    CHECK(aiff_time_stamp(at(2050, 1, 1, 0, 0, 0)) == 0xFFFFFFFFu);
    CHECK(aiff_time_stamp(at(1890, 1, 1, 0, 0, 0)) == 0u);   // before the epoch: the least stamp
}

TEST_CASE("aiff text changes: the keys of the text chunks, byte for byte", "[aiff-text-tags]") {
    for (const char* k : {"NAME", "AUTH", "(c) ", "ANNO", "COMT"}) CHECK(aiff_text_key(k));
    for (const char* k : {"(c)", "name", "ANN", "APPL", "", "NAME ", "(C) "}) CHECK_FALSE(aiff_text_key(k));
}

TEST_CASE("aiff text changes: the warnings tell the final state", "[aiff-text-tags]") {
    // two further ANNO: a set by key changes the first only
    const TextRun r1 = tt_open(tt_r1());
    const AiffTextBuilt anno = tt_build(r1, {set("ANNO", "z")});
    REQUIRE(anno.warnings.size() == 1);
    CHECK(anno.warnings[0] == "the run holds 1 further ANNO chunks: only the first was changed");
    // a later removal of the further ANNO of the same set takes the warning back (the lesson of 4b: the warnings are decided from the final replay)
    CHECK(tt_build(r1, {set("ANNO", "z"), rm({3, std::nullopt})}).warnings.empty());
    // a later field set that drops the further ANNO does too
    CHECK(tt_build(r1, {set("ANNO", "z"), fld(Field::Comment, "c")}).warnings.empty());
    // a removal of the chosen one first: the next ANNO is the first and nothing was left behind it
    CHECK(tt_build(r1, {rm({2, std::nullopt}), set("ANNO", "z")}).warnings.empty());

    // two comments: a set by key changes the first comment only
    const TextRun r2 = tt_open(tt_r2());
    const AiffTextBuilt comt = tt_build(r2, {set("COMT", "z")});
    REQUIRE(comt.warnings.size() == 1);
    CHECK(comt.warnings[0] == "the COMT chunk holds 1 further comments: only the first was changed");
    CHECK(tt_build(r2, {set("COMT", "z"), rm({1, 1})}).warnings.empty());
    CHECK(tt_build(r2, {set("COMT", "z"), fld(Field::Comment, "c")}).warnings.empty());
    // a warning is no warning for an unchanged run
    CHECK(tt_build(r1, {set("ANNO", "x")}).warnings.empty());
}

TEST_CASE("aiff text changes: a value set back to the stored text leaves the chunk as stored, bytes behind a NUL included (P2f)", "[aiff-text-tags]") {
    // ANNO "\0x": the text up to the NUL is empty; setting "" changes nothing and the stored bytes are copied
    const Bytes anno = tt_hex("414e4e4f00000002" "0078");
    const TextRun r = tt_open(anno);
    REQUIRE(r.tag != nullptr);
    const AiffTextBuilt same = tt_build(r, {set("ANNO", "")});
    CHECK(same.unchanged);
    CHECK(same.run == anno);
    CHECK_FALSE(tt_build(r, {set("ANNO", "q")}).unchanged);
    // NAME "abc\0zz" (6 bytes): "abc" is the text
    const TextRun n = tt_open(tt_hex(tt_vector("set_back_to_value_before_nul").input));
    CHECK(tt_build(n, {set("NAME", "abc")}).unchanged);
    CHECK(tt_build(n, {fld(Field::Title, "abc")}).unchanged);
    CHECK_FALSE(tt_build(n, {set("NAME", "abd")}).unchanged);
    CHECK_FALSE(tt_build(n, {set("NAME", "abcd")}).unchanged);
    // changed and set back in one set
    CHECK(tt_build(n, {set("NAME", "x"), set("NAME", "abc")}).unchanged);
    CHECK(tt_build(n, {set("NAME", "x"), set("NAME", "abc")}).run == tt_hex("4e414d4500000006616263007a7a"));
    // a comment: the stored text behind its NUL stays when its value is set back
    const Bytes comt = tt_hex("434f4d54" "00000010" "0001" "00000064" "0000" "0004" "6100" "7a7a" "0000");
    // numComments 1, stamp 100, marker 0, count 4: "a\0zz"; payload 2 + 8 + 4 = 14, plus two bytes behind the comment
    const TextRun c = tt_open(comt);
    REQUIRE(c.tag != nullptr);
    CHECK(tt_build(c, {set("COMT", "a")}).unchanged);
    CHECK(tt_build(c, {rep({0, 0}, "a")}).run == comt);
    CHECK_FALSE(tt_build(c, {rep({0, 0}, "b")}).unchanged);
}

TEST_CASE("aiff text changes: a COMT without a comment gets the comment of a set by key, never a second COMT (P2a)", "[aiff-text-tags]") {
    const Bytes empty = tt_hex(tt_vector("set_comt_into_empty").input);   // NAME t, COMT of no comment
    const TextRun r = tt_open(empty);
    REQUIRE(r.tag != nullptr);
    // the empty COMT is in the run and has no item
    REQUIRE(r.chunks.size() == 2);
    CHECK(r.chunks[1].id == "COMT");
    const AiffTextBuilt built = tt_build(r, {set("COMT", "z", 70)});
    CHECK(built.run == tt_hex(tt_vector("set_comt_into_empty").result));
    CHECK(built.ids == std::vector<std::string>{"NAME", "COMT"});
    CHECK_FALSE(built.unchanged);
    // the provisional ID names the comment for the next call
    CHECK(tt_build(r, {set("COMT", "z", 70), rep_id(70, "y")}).run == tt_hex("4e414d45000000017400434f4d540000000c0001e0a1b2c3000000017900"));
    // the last comment goes with its COMT (Q10), also one that a set made in a COMT that held none
    const AiffTextBuilt undone = tt_build(r, {set("COMT", "z", 70), rm_id(70)});
    CHECK_FALSE(undone.unchanged);
    CHECK(undone.ids == std::vector<std::string>{"NAME"});
    // two sets by key: the second finds the comment the first made
    CHECK(tt_build(r, {set("COMT", "z"), set("COMT", "y")}).run == tt_hex("4e414d45000000017400434f4d540000000c0001e0a1b2c3000000017900"));
    // an empty COMT that nothing touches is copied
    CHECK(tt_build(r, {fld(Field::Title, "t")}).unchanged);
    // appending needs an item: there is none
    CHECK(tt_status(r, {app({1, 0}, "x")}) == AG4_INTERNAL);
}

TEST_CASE("aiff text changes: an odd chunk without its pad byte at the end of the file (D1)", "[aiff-text-tags]") {
    // [COMM][SSND][NAME "abc"] and the pad byte of NAME cut off
    const Bytes name = tt_hex("4e414d45" "00000003" "616263" "00");
    const TextRun r = tt_open(name, true, true);
    REQUIRE(r.tag != nullptr);
    REQUIRE(r.chunks.size() == 1);
    CHECK(r.chunks[0].size == 3);
    CHECK(r.aiff->bytes().size() % 2 == 1);   // the file ends on the odd chunk
    // nothing changed: the run is copied as stored, and says so
    const AiffTextBuilt same = tt_build(r, {});
    CHECK(same.unchanged);
    CHECK(same.run == name);   // the run bytes carry the pad byte, the planner copies the stored range
    CHECK(tt_build(r, {set("NAME", "abc")}).unchanged);
    // a change: the run is written with its pad bytes
    CHECK(tt_build(r, {set("NAME", "abd")}).run == tt_hex("4e414d45" "00000003" "616264" "00"));
    CHECK(tt_build(r, {fld(Field::Artist, "xy")}).run == tt_hex("4e414d45" "00000003" "616263" "00" "41555448" "00000002" "7879"));
    CHECK(tt_build(r, {rm({0, std::nullopt})}).run.empty());

    // a COMT at the end: the last comment of odd count has no pad byte inside the payload and the chunk none behind it
    const Bytes comt = tt_hex("434f4d54" "0000000d" "0001" "00000001" "0000" "0003" "616263" "00");
    const TextRun c = tt_open(comt, true, true);
    REQUIRE(c.tag != nullptr);
    REQUIRE(c.chunks.size() == 1);
    CHECK(c.chunks[0].size == 13);
    CHECK(tt_build(c, {}).unchanged);
    CHECK(tt_build(c, {set("COMT", "abc")}).unchanged);
    // a new comment behind it: the stored one gets its pad byte (P2c), the chunk its own
    CHECK(tt_build(c, {app({0, 0}, "d")}).run ==
          tt_hex("434f4d54" "00000018" "0002" "00000001" "0000" "0003" "61626300" "e0a1b2c3" "0000" "0001" "6400"));
    CHECK(tt_build(c, {rep({0, 0}, "abd")}).run == tt_hex("434f4d54" "0000000e" "0001" "00000001" "0000" "0003" "616264" "00"));
}

TEST_CASE("aiff text changes: P6, the limits of the run", "[aiff-text-tags]") {
    const TextRun r1 = tt_open(tt_r1());
    Limits items;
    items.max_items_per_tag = 4;
    CHECK(tt_status(r1, {fld(Field::Title, "n")}, items) == AG4_OK);                // four chunks
    CHECK(tt_status(r1, {fld(Field::Copyright, "c")}, items) == AG4_LIMIT_EXCEEDED);   // a fifth
    CHECK(tt_status(r1, {fld(Field::Copyright, "c"), rm({3, std::nullopt})}, items) == AG4_OK);
    Limits size;
    size.max_tag_size = 20;
    CHECK(tt_status(r1, {fld(Field::Title, "n")}, size) == AG4_OK);
    const TextRun r2 = tt_open(tt_r2());
    CHECK(tt_status(r2, {app({1, 0}, "a long enough comment")}, size) == AG4_LIMIT_EXCEEDED);   // a new COMT payload above the limit
    CHECK(tt_status(r1, {set("ANNO", "this text is far above the limit")}, size) == AG4_LIMIT_EXCEEDED);

    // 65,535 comments are the most a COMT counts
    std::vector<rb::CommentSpec> many(65535);
    for (size_t i = 0; i < many.size(); ++i) many[i] = rb::CommentSpec{static_cast<uint32_t>(i), 0, ""};
    const Bytes file = rb::file(rb::Form::Aiff, {rb::comm(1, 4, 8, 8000), rb::comt(many), rb::ssnd(Bytes(4))});
    const Aiff a(file);
    const TagInstance* tag = a.text_tag();
    REQUIRE(tag != nullptr);
    REQUIRE(tag->items.size() == 65535);
    REQUIRE_FALSE(tag->damaged);
    std::vector<AiffRunChunk> chunks;
    for (const ParsedChunk& c : parse_form(a.bytes()).chunks)
        if (c.id == "COMT") chunks.push_back(AiffRunChunk{c.id, c.offset, c.size});
    const MemorySource src = a.source();
    ItemChange append;
    append.op = ItemOp::AppendText;
    append.target = tag->items.back().id;
    append.text = "x";
    Limits big;
    big.max_items_per_tag = 70000;
    big.max_tag_size = 4u * 1024 * 1024;
    ag4_status status = AG4_OK;
    try {
        (void)build_aiff_text_changes(tag, chunks, src, std::vector<TagChange>{append}, kStamp, big);
    } catch (const Failure& f) {
        status = f.status();
    }
    CHECK(status == AG4_LIMIT_EXCEEDED);
    // removing one first makes room for the append
    ItemChange remove;
    remove.op = ItemOp::Remove;
    remove.target = tag->items.front().id;
    CHECK(build_aiff_text_changes(tag, chunks, src, std::vector<TagChange>{remove, append}, kStamp, big).run.size() > 0);
}

TEST_CASE("aiff text changes: a damaged run is refused for a change", "[aiff-text-tags]") {
    // COMT: numComments 2 and one comment
    const Bytes damaged = tt_hex("434f4d54" "0000000c" "0002" "00000001" "0000" "0001" "6100");
    const TextRun r = tt_open(damaged);
    REQUIRE(r.tag != nullptr);
    REQUIRE(r.tag->damaged);
    CHECK(tt_status(r, {set("COMT", "b")}) == AG4_UNSUPPORTED);
    CHECK(tt_status(r, {fld(Field::Comment, "b")}) == AG4_UNSUPPORTED);
    CHECK(tt_status(r, {rm({0, 0})}) == AG4_UNSUPPORTED);
    CHECK(status_of([&] { return aiff_text_live(r.tag, r.chunks, tt_changes(r, {set("COMT", "b")})); }) == AG4_UNSUPPORTED);

    // no change: the damaged run is no refusal for the replay, it lists its chunks (the conditional refusal)
    const AiffTextLive none = aiff_text_live(r.tag, r.chunks, {});
    CHECK(none.chunk_ids == std::vector<std::string>{"COMT"});
    // the codec refuses a damaged run with a source, also for no change (rule 9: it can be removed, not changed), and before it reads a chunk that the file
    // clamps (a declared size past the end of the file)
    CHECK(tt_status(r, {}) == AG4_UNSUPPORTED);
    std::vector<AiffRunChunk> clamped = r.chunks;
    clamped[0].size += 100;
    const MemorySource src = r.aiff->source();
    CHECK(status_of([&] { return build_aiff_text_changes(r.tag, clamped, src, {}, kStamp, Limits{}); }) == AG4_UNSUPPORTED);
}

TEST_CASE("aiff text changes: the IDs of aiff_text_live are the chunk IDs the codec writes", "[aiff-text-tags]") {
    for (const TextCase& c : tt_cases()) {
        INFO(c.name);
        const TextRun r = tt_open(tt_hex(tt_vector(c.name).input));
        REQUIRE(r.tag != nullptr);
        CHECK(aiff_text_live(r.tag, r.chunks, tt_changes(r, c.steps)).chunk_ids == tt_build(r, c.steps).ids);
    }
    const TextRun r1 = tt_open(tt_r1());
    const TextRun r2 = tt_open(tt_r2());
    const std::vector<std::pair<const TextRun*, std::vector<TStep>>> multi = {
        {&r1, {set("COMT", "x", 77), rm_id(77)}},
        {&r1, {set("COMT", "x", 77), app({3, std::nullopt}, "w")}},
        {&r1, {fld(Field::Title, "u"), rep({0, std::nullopt}, "v")}},
        {&r1, {set("AUTH", "x", 78), fld_rm(Field::Artist), rm_id(78)}},
        {&r2, {rm({1, 0}), rm({1, 1}), set("AUTH", "a", 90), set("NAME", "n", 91)}},
        {&r2, {fld(Field::Comment, "v"), rm({1, 0})}},
    };
    for (const auto& [run, steps] : multi)
        CHECK(aiff_text_live(run->tag, run->chunks, tt_changes(*run, steps)).chunk_ids == tt_build(*run, steps).ids);
    const TextRun e = tt_open(tt_hex(tt_vector("set_comt_into_empty").input));
    const std::vector<TStep> into = {set("COMT", "z", 70), rm_id(70)};
    CHECK(aiff_text_live(e.tag, e.chunks, tt_changes(e, into)).chunk_ids == tt_build(e, into).ids);
}

TEST_CASE("aiff text changes: P3 through a COMT that a removal took with its last live comment", "[aiff-text-tags]") {
    const TextRun r = tt_open(tt_r2());   // NAME t, COMT c1 c2, ANNO x
    REQUIRE(r.tag != nullptr);
    // the Comment set keeps c1 and drops c2; removing c1 then takes the COMT with it: c2 is a dropped item in a chunk that is gone
    const std::vector<TStep> head = {fld(Field::Comment, "v"), rm({1, 0})};
    const AiffTextBuilt base = tt_build(r, head);
    CHECK(base.run == tt_hex("4e414d45000000017400"));
    CHECK(tt_status(r, {head[0], head[1], rep({1, 1}, "d")}) == AG4_UNSUPPORTED);
    CHECK(tt_status(r, {head[0], head[1], app({1, 1}, "d")}) == AG4_UNSUPPORTED);
    const AiffTextBuilt again = tt_build(r, {head[0], head[1], rm({1, 1})});
    CHECK(again.run == base.run);
    CHECK(again.ids == base.ids);
}

TEST_CASE("aiff text changes: bytes behind a COMT of no comment stay behind the new comment (P2a, P2b)", "[aiff-text-tags]") {
    // COMT: numComments 0, then 01 02 03; 5 bytes of payload and a pad byte
    const Bytes comt = tt_hex("434f4d54" "00000005" "0000010203" "00");
    const TextRun r = tt_open(comt);
    REQUIRE(r.tag != nullptr);
    REQUIRE_FALSE(r.tag->damaged);
    REQUIRE(r.chunks.size() == 1);
    // the payload of tools/check/riff_reference.py apply_aiff_text_changes: 0001 e0a1b2c3 0000 0001 7a00 010203 (15 bytes)
    const AiffTextBuilt built = tt_build(r, {set("COMT", "z")});
    CHECK(built.run == tt_hex("434f4d54" "0000000f" "0001e0a1b2c3000000017a00010203" "00"));
    CHECK(built.ids == std::vector<std::string>{"COMT"});
    CHECK_FALSE(built.unchanged);
    CHECK(tt_build(r, {}).unchanged);
}

TEST_CASE("aiff text changes: a run that does not match its tag is an internal error, not an empty value", "[aiff-text-tags]") {
    const TextRun r = tt_open(tt_r2());   // NAME t, COMT c1 c2, ANNO x
    REQUIRE(r.tag != nullptr);
    REQUIRE_FALSE(r.tag->damaged);
    REQUIRE(r.chunks.size() == 3);
    // a chunk that no item of the tag stands at
    std::vector<AiffRunChunk> stray = r.chunks;
    stray.push_back(AiffRunChunk{"AUTH", r.chunks[0].offset + 1, 1});
    CHECK(status_of([&] { return aiff_text_live(r.tag, stray, {}); }) == AG4_INTERNAL);
    const MemorySource src = r.aiff->source();
    CHECK(status_of([&] { return build_aiff_text_changes(r.tag, stray, src, {}, kStamp, Limits{}); }) == AG4_INTERNAL);
    // a comment of the tag that no COMT chunk of the run holds
    const std::vector<AiffRunChunk> no_comt = {r.chunks[0], r.chunks[2]};
    CHECK(status_of([&] { return aiff_text_live(r.tag, no_comt, {}); }) == AG4_INTERNAL);
    CHECK(status_of([&] { return build_aiff_text_changes(r.tag, no_comt, src, {}, kStamp, Limits{}); }) == AG4_INTERNAL);
    // the matching run is no error
    CHECK(status_of([&] { return aiff_text_live(r.tag, r.chunks, {}); }) == AG4_OK);
}

TEST_CASE("aiff text changes: the P3 message names the chunk of the item", "[aiff-text-tags]") {
    const TextRun r1 = tt_open(tt_r1());
    const TextRun r2 = tt_open(tt_r2());
    const auto message = [](const TextRun& r, const std::vector<TStep>& steps) {
        try {
            (void)tt_build(r, steps);
        } catch (const Failure& f) {
            return std::string(f.what());
        }
        return std::string();
    };
    CHECK(message(r1, {fld(Field::Comment, "c"), rep({3, std::nullopt}, "d")}).find("the ANNO item was removed by a field change in this set of changes: a text call cannot change it") !=
          std::string::npos);
    CHECK(message(r2, {fld(Field::Comment, "v"), app({1, 1}, "d")}).find("the COMT item was removed by a field change in this set of changes: a text call cannot change it") !=
          std::string::npos);
    CHECK(message(r1, {set("NAME", "x", 77), fld_rm(Field::Title), rep_id(77, "y")}).find("the NAME item was removed by a field change") != std::string::npos);
}

TEST_CASE("aiff text changes: a new run (no tag) and an empty result", "[aiff-text-tags]") {
    const TextRun none;
    const MemorySource src{std::span<const std::byte>()};
    const auto build = [&](const std::vector<TStep>& steps) {
        return build_aiff_text_changes(nullptr, {}, src, tt_changes(none, steps), kStamp, Limits{});
    };
    CHECK(build({fld(Field::Title, "ab")}).run == tt_hex("4e414d45" "00000002" "6162"));
    CHECK(build({fld(Field::Title, "abc"), set("COMT", "x")}).run == tt_hex("4e414d45" "00000003" "61626300" "434f4d54" "0000000c" "0001" "e0a1b2c3" "0000" "0001" "7800"));
    const AiffTextBuilt nothing = build({fld_rm(Field::Title)});
    CHECK(nothing.run.empty());
    CHECK(nothing.ids.empty());
    CHECK_FALSE(nothing.unchanged);
    CHECK_FALSE(build({}).unchanged);
    CHECK(build({fld(Field::Comment, "c")}).run == tt_hex("414e4e4f" "00000001" "6300"));
}

TEST_CASE("aiff text changes: aiff_text_live after a field set, a field removal and with an empty COMT", "[aiff-text-tags]") {
    const TextRun r = tt_open(tt_r2());   // NAME t, COMT c1 c2, ANNO x
    REQUIRE(r.tag != nullptr);
    const uint64_t name = tt_item(r, {0, std::nullopt}), c1 = tt_item(r, {1, 0}), c2 = tt_item(r, {1, 1}), anno = tt_item(r, {2, std::nullopt});

    const AiffTextLive plain = aiff_text_live(r.tag, r.chunks, {});
    REQUIRE(plain.entries.size() == 4);
    CHECK(plain.entries[0].key == "NAME");
    CHECK(plain.entries[0].ids == std::vector<uint64_t>{name});
    CHECK_FALSE(plain.entries[0].comment);
    CHECK(plain.entries[1].key == "COMT");
    CHECK(plain.entries[1].comment);
    CHECK(plain.entries[1].ids == std::vector<uint64_t>{c1});
    CHECK(plain.entries[2].ids == std::vector<uint64_t>{c2});
    CHECK(plain.entries[3].key == "ANNO");
    CHECK(plain.entries[3].ids == std::vector<uint64_t>{anno});
    CHECK(plain.chunk_ids == std::vector<std::string>{"NAME", "COMT", "ANNO"});

    // P1: the Comment set keeps the first comment and drops the others and the ANNO
    const AiffTextLive set_c = aiff_text_live(r.tag, r.chunks, tt_changes(r, {fld(Field::Comment, "v")}));
    REQUIRE(set_c.entries.size() == 4);
    CHECK_FALSE(set_c.entries[1].dropped);
    CHECK(set_c.entries[2].dropped);
    CHECK(set_c.entries[2].ids == std::vector<uint64_t>{c2});
    CHECK(set_c.entries[3].dropped);
    CHECK(set_c.chunk_ids == std::vector<std::string>{"NAME", "COMT"});

    // a field removal drops every comment and ANNO and the COMT with them
    const AiffTextLive rem = aiff_text_live(r.tag, r.chunks, tt_changes(r, {fld_rm(Field::Comment)}));
    REQUIRE(rem.entries.size() == 4);
    CHECK_FALSE(rem.entries[0].dropped);
    CHECK(rem.entries[1].dropped);
    CHECK(rem.entries[2].dropped);
    CHECK(rem.entries[3].dropped);
    CHECK(rem.chunk_ids == std::vector<std::string>{"NAME"});

    // an item removal takes the entry out, the last comment takes its chunk; a set by key that makes a chunk names it, one that finds an item adds its target
    const AiffTextLive items = aiff_text_live(r.tag, r.chunks, tt_changes(r, {rm({1, 0}), rm({1, 1}), set("AUTH", "a", 90), set("NAME", "n", 91)}));
    REQUIRE(items.entries.size() == 3);
    CHECK(items.entries[0].ids == (std::vector<uint64_t>{name, 91}));
    CHECK(items.entries[1].key == "ANNO");
    CHECK(items.entries[2].key == "AUTH");
    CHECK(items.entries[2].ids == std::vector<uint64_t>{90});
    CHECK(items.chunk_ids == std::vector<std::string>{"NAME", "ANNO", "AUTH"});

    // an empty COMT is in chunk_ids and has no entry
    const TextRun e = tt_open(tt_hex(tt_vector("set_comt_into_empty").input));
    const AiffTextLive empty = aiff_text_live(e.tag, e.chunks, {});
    REQUIRE(empty.entries.size() == 1);
    CHECK(empty.chunk_ids == std::vector<std::string>{"NAME", "COMT"});
    // a set by key into it makes the comment
    const AiffTextLive filled = aiff_text_live(e.tag, e.chunks, tt_changes(e, {set("COMT", "z", 70)}));
    REQUIRE(filled.entries.size() == 2);
    CHECK(filled.entries[1].comment);
    CHECK(filled.entries[1].ids == std::vector<uint64_t>{70});
    CHECK(filled.chunk_ids == std::vector<std::string>{"NAME", "COMT"});

    // a new run
    const AiffTextLive fresh = aiff_text_live(nullptr, {}, tt_changes(r, {fld(Field::Title, "t"), set("COMT", "x", 5)}));
    REQUIRE(fresh.entries.size() == 2);
    CHECK(fresh.entries[0].ids.empty());
    CHECK(fresh.entries[1].ids == std::vector<uint64_t>{5});
    CHECK(fresh.chunk_ids == std::vector<std::string>{"NAME", "COMT"});

    // the replay fails as the codec does for P3
    CHECK_THROWS_AS(aiff_text_live(r.tag, r.chunks, tt_changes(r, {fld(Field::Comment, "v"), rep({2, std::nullopt}, "d")})), Failure);
}

TEST_CASE("aiff text changes: provisional IDs, and a field set that rewrites an item keeps its ID", "[aiff-text-tags]") {
    const TextRun r = tt_open(tt_r1());
    // the new COMT is named by 77 for the next call: a removal of it leaves the run as it was
    CHECK(tt_build(r, {set("COMT", "x", 77), rm_id(77)}).unchanged);
    CHECK(tt_build(r, {set("COMT", "x", 77), app({3, std::nullopt}, "w")}).run.size() > tt_r1().size());
    // a SetText with a target that names a live item changes that one, whatever the key says
    ItemChange c;
    c.op = ItemOp::SetText;
    c.target = tt_item(r, {0, std::nullopt});
    c.key = "AUTH";
    c.text = "q";
    CHECK(build_aiff_text_changes(r.tag, r.chunks, r.aiff->source(), std::vector<TagChange>{c}, kStamp, Limits{}).run ==
          tt_hex("4e414d45000000017100" "41555448000000016100414e4e4f000000017800414e4e4f000000017900"));
    // a field set that rewrites the chunk keeps its ID
    CHECK(tt_build(r, {fld(Field::Title, "u"), rep({0, std::nullopt}, "v")}).run ==
          tt_hex("4e414d45000000017600" "41555448000000016100414e4e4f000000017800414e4e4f000000017900"));
    // an item this set made and a field removal dropped: a replace by its ID is refused (P3), a removal is nothing
    CHECK(tt_status(r, {set("NAME", "x", 77), fld_rm(Field::Title), rep_id(77, "y")}) == AG4_UNSUPPORTED);
    CHECK(tt_status(r, {set("AUTH", "x", 78), fld_rm(Field::Artist), rm_id(78)}) == AG4_OK);
}

// ---- pictures (step 5, P4, P18): the AIFF text chunks take no AddPicture; the call layer excludes it, the codec refuses it as an internal error

TEST_CASE("aiff text changes: an AddPicture is an internal error, a withdrawn one is skipped", "[aiff-text-tags][picture]") {
    const MemorySource src{std::span<const std::byte>()};
    ItemChange add;
    add.op = ItemOp::AddPicture;
    add.target = 100;
    add.key = "APIC";
    add.bytes = {std::byte{1}};
    add.picture.mime = "image/png";
    add.picture.format = ImageFormat::Png;
    try {
        (void)build_aiff_text_changes(nullptr, {}, src, std::vector<TagChange>{add}, kStamp, Limits{});
        FAIL("an AddPicture is refused");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INTERNAL);
        CHECK(std::string(f.what()) == "a picture cannot be written into this tag");
    }
    add.withdrawn = true;
    const AiffTextBuilt skipped = build_aiff_text_changes(nullptr, {}, src, std::vector<TagChange>{add}, kStamp, Limits{});
    CHECK(skipped.run.empty());
    // an existing run: refused, and with a withdrawn one the run is as it was
    const TextRun r = tt_open(tt_hex("4e414d45" "00000002" "6162"));
    const AiffTextBuilt same = build_aiff_text_changes(r.tag, r.chunks, r.aiff->source(), std::vector<TagChange>{add}, kStamp, Limits{});
    CHECK(same.unchanged);
    add.withdrawn = false;
    CHECK(status_of([&] { return build_aiff_text_changes(r.tag, r.chunks, r.aiff->source(), std::vector<TagChange>{add}, kStamp, Limits{}); }) == AG4_INTERNAL);
}

// ---- step 6d: a batch of the resolver in the replay (a run with changes per tag takes the field calls as batches, P2)

namespace {

// The text chunks of a file as (ID, payload) in file order.
std::vector<std::pair<std::string, Bytes>> text_chunks(const Bytes& file) {
    std::vector<std::pair<std::string, Bytes>> out;
    for (const ParsedChunk& c : parse_form(file).chunks)
        if (aiff_text_key(c.id)) out.emplace_back(c.id, aiffwrite::payload(file, c));
    return out;
}

std::vector<std::pair<std::string, Bytes>> text_chunks_of_run(const Bytes& run) {
    std::vector<std::pair<std::string, Bytes>> out;
    for (const rb::Chunk& c : tt_chunks_of(run)) out.emplace_back(c.id, c.payload);
    return out;
}

}  // namespace

// A batch alone in the replay writes the chunks the field path writes for a file of one run (plan_aiff_save, the wrapper whose text is the field path's change
// of 810ddd6): the same chunks with the same payloads, as the primary (`taken`) and as a secondary (its edits, a value the text cannot hold left out).
TEST_CASE("aiff text changes: a batch of the resolver alone writes the chunks of the field path, as the primary and as a secondary (6d)", "[aiff-text-tags][set-field]") {
    const std::vector<std::string> runs = {
        "4e414d45" "00000003" "4f6c6400",                                                      // NAME "Old"
        "4e414d45" "00000002" "6162" "41555448" "00000001" "7800" "414e4e4f" "00000002" "6e31", // NAME AUTH ANNO
        "414e4e4f" "00000000" "414e4e4f" "00000002" "6e32" "414e4e4f" "00000001" "6e00",      // ANNO "" ANNO "n2" ANNO "n"
        "434f4d54" "00000016" "0002" "00000007" "0000" "0001" "6300" "00000008" "0001" "0001" "6400",   // COMT with two comments
        "434f4d54" "00000002" "0000" "414e4e4f" "00000001" "6100",                            // COMT without a comment, ANNO "a"
        "28632920" "00000003" "6f6c6400" "434f4d54" "0000000c" "0001" "00000007" "0000" "0001" "6300",   // (c) COMT
    };
    std::vector<EditSet> sets(12);
    sets[0].set(Field::Title, "New title");
    sets[1].set(Field::Comment, "new comment");
    sets[2].remove(Field::Comment);
    sets[3].set(Field::Title, "");
    sets[4].set(Field::Artist, "A");
    sets[4].set(Field::Copyright, "c");
    sets[5].set(Field::Comment, "");
    sets[6].remove(Field::Title);
    sets[6].set(Field::Comment, "x");
    sets[7].set(Field::Copyright, "Copy");
    sets[7].remove(Field::Artist);
    sets[8].set(Field::Comment, "n2");
    sets[9].set(Field::Title, "Old");
    sets[10].set(Field::Comment, std::string(301, 'z'));
    sets[11].set(Field::Title, "T");
    sets[11].set(Field::Artist, "A");
    sets[11].set(Field::Comment, "C");
    int compared = 0;
    for (size_t k = 0; k < runs.size(); ++k)
        for (size_t s = 0; s < sets.size(); ++s) {
            INFO("run " << k << " set " << s);
            const TextRun r = tt_open(tt_hex(runs[k]));
            REQUIRE(r.tag);
            const MemorySource src = r.aiff->source();
            const WritePlan plan = plan_aiff_save(r.aiff->model(), src, sets[s], ConfigValues{});
            const Bytes saved = aiffwrite::apply_plan(plan, r.file);
            ResolvedBatch b;
            b.edits = sets[s];
            b.taken = sets[s];
            const AiffTextBuilt built = build_aiff_text_changes(r.tag, r.chunks, src, std::vector<TagChange>{b}, kStamp, Limits{});
            const auto expected = text_chunks(saved);
            CHECK(text_chunks_of_run(built.run) == expected);
            ++compared;
        }
    CHECK(compared == 72);
    // a secondary: a value the text cannot hold leaves its chunk (the field path's warning is the planner's), the others are written
    const TextRun r = tt_open(tt_hex(runs[1]));
    ResolvedBatch b;
    b.edits.set(Field::Title, "\xc3\x9c");
    b.edits.set(Field::Artist, "B");
    b.taken = b.edits;
    b.role = BatchRole::Secondary;
    const AiffTextBuilt built = build_aiff_text_changes(r.tag, r.chunks, r.aiff->source(), std::vector<TagChange>{b}, kStamp, Limits{});
    CHECK(text_chunks_of_run(built.run) ==
          (std::vector<std::pair<std::string, Bytes>>{{"NAME", tt_hex("6162")}, {"AUTH", tt_hex("42")}, {"ANNO", tt_hex("6e31")}}));
    // the primary writes `taken`: the edits and the values the resolver moved (E1)
    ResolvedBatch p;
    p.edits.set(Field::Artist, "B");
    p.taken = p.edits;
    p.taken.set(Field::Copyright, "moved");
    const AiffTextBuilt moved = build_aiff_text_changes(r.tag, r.chunks, r.aiff->source(), std::vector<TagChange>{p}, kStamp, Limits{});
    CHECK(text_chunks_of_run(moved.run) == (std::vector<std::pair<std::string, Bytes>>{
                                                {"NAME", tt_hex("6162")}, {"AUTH", tt_hex("42")}, {"ANNO", tt_hex("6e31")}, {"(c) ", tt_hex("6d6f766564")}}));
}
